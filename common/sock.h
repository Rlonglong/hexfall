#ifndef HF_SOCK_H
#define HF_SOCK_H

///////////////////////////////////////////////////////////////////////////////////
// UDP sockets on Windows and everywhere else: Winsock there, BSD sockets here,
// behind a few calls. Only network code includes this, because on Windows it
// brings in windows.h, whose names (Rectangle, DrawText, CloseWindow) clash
// with raylib's.
//
//     A socket is an int on both. Winsock's SOCKET is wider, but its values are
//     small handles, and hf_udp_socket refuses one that would not fit.
///////////////////////////////////////////////////////////////////////////////////

#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601  // Windows 7: WSAPoll and struct pollfd
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/types.h>
#endif

void hf_sock_startup(void);       // WSAStartup on Windows, nothing elsewhere; call before the first thread
int hf_udp_socket(int family);    // a non-blocking UDP socket, or -1
void hf_sock_close(int fd);
int hf_sock_poll(struct pollfd *p, unsigned n, int timeout_ms);
int hf_sock_interrupted(void);    // the call that just failed was cut short by a signal: try again
const char *hf_sock_error(void);  // why the call that just failed did, as text

// Lets one thread wake another that waits in hf_sock_poll on wake[0]: a pipe,
// or on Windows, where poll takes sockets only, a socket that sends to itself.
// Poking and draining never block.
int hf_wake_open(int wake[2]);
void hf_wake_poke(const int wake[2]);
void hf_wake_drain(const int wake[2]);
void hf_wake_close(int wake[2]);

#endif
