#include "sock.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32

#include <limits.h>

#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif

void hf_sock_startup(void)
{
    static int started;  // the main thread gets here before any network thread exists
    if (!started) {
        WSADATA w;
        started = WSAStartup(MAKEWORD(2, 2), &w) == 0;
    }
}

int hf_udp_socket(int family)
{
    hf_sock_startup();
    SOCKET s = socket(family, SOCK_DGRAM, 0);
    if (s == INVALID_SOCKET)
        return -1;
    // Without this, an ICMP "port unreachable" (no server there yet) makes a
    // later recv fail with WSAECONNRESET instead of just returning nothing.
    BOOL report = FALSE;
    DWORD bytes;
    WSAIoctl(s, SIO_UDP_CONNRESET, &report, sizeof report, NULL, 0, &bytes, NULL, NULL);
    u_long nonblocking = 1;
    if (s > INT_MAX || ioctlsocket(s, FIONBIO, &nonblocking) != 0) {
        closesocket(s);
        return -1;
    }
    return (int)s;
}

void hf_sock_close(int fd) { closesocket((SOCKET)fd); }

int hf_sock_poll(struct pollfd *p, unsigned n, int timeout_ms) { return WSAPoll(p, n, timeout_ms); }

int hf_sock_interrupted(void) { return WSAGetLastError() == WSAEINTR; }

const char *hf_sock_error(void)
{
    static _Thread_local char text[32];
    snprintf(text, sizeof text, "Winsock error %d", WSAGetLastError());
    return text;
}

int hf_wake_open(int wake[2])
{
    wake[0] = wake[1] = -1;
    int fd = hf_udp_socket(AF_INET);
    if (fd < 0)
        return -1;
    // Bound to a free port on 127.0.0.1 and connected to that same address,
    // so whatever it sends comes back to it.
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int len = sizeof a;
    if (bind((SOCKET)fd, (struct sockaddr *)&a, len) != 0 || getsockname((SOCKET)fd, (struct sockaddr *)&a, &len) != 0 ||
        connect((SOCKET)fd, (struct sockaddr *)&a, len) != 0) {
        hf_sock_close(fd);
        return -1;
    }
    wake[0] = wake[1] = fd;
    return 0;
}

void hf_wake_poke(const int wake[2])
{
    char b = 1;
    send((SOCKET)wake[1], &b, 1, 0);  // would block: a wake-up is already pending
}

void hf_wake_drain(const int wake[2])
{
    char buf[64];
    while (recv((SOCKET)wake[0], buf, sizeof buf, 0) > 0)
        ;
}

void hf_wake_close(int wake[2])
{
    if (wake[0] >= 0)
        hf_sock_close(wake[0]);
    wake[0] = wake[1] = -1;  // one socket for both ends
}

#else

#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

static int set_nonblocking(int fd) { return fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK); }

void hf_sock_startup(void) {}

int hf_udp_socket(int family)
{
    int fd = socket(family, SOCK_DGRAM, 0);
    if (fd < 0)
        return -1;
    if (set_nonblocking(fd) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

void hf_sock_close(int fd) { close(fd); }

int hf_sock_poll(struct pollfd *p, unsigned n, int timeout_ms) { return poll(p, n, timeout_ms); }

int hf_sock_interrupted(void) { return errno == EINTR; }

const char *hf_sock_error(void) { return strerror(errno); }

int hf_wake_open(int wake[2])
{
    if (pipe(wake) != 0) {
        wake[0] = wake[1] = -1;
        return -1;
    }
    for (int i = 0; i < 2; i++)
        set_nonblocking(wake[i]);
    return 0;
}

void hf_wake_poke(const int wake[2])
{
    uint8_t b = 1;
    ssize_t r = write(wake[1], &b, 1);  // EAGAIN: a wake-up is already pending
    (void)r;
}

void hf_wake_drain(const int wake[2])
{
    uint8_t buf[64];
    while (read(wake[0], buf, sizeof buf) > 0)
        ;
}

void hf_wake_close(int wake[2])
{
    for (int i = 0; i < 2; i++) {
        if (wake[i] >= 0)
            close(wake[i]);
        wake[i] = -1;
    }
}

#endif
