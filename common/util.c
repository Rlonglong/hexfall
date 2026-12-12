#include "util.h"

#include <stdarg.h>
#include <stdio.h>
#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#else
#include <time.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <sys/random.h>
#endif
#endif

// What comes from the system: a monotonic clock, entropy, the time of day.
// Session tokens and the cookie key are entropy: guessable values there would
// let anybody take over a player, so there is no fallback if it fails.

#ifdef _WIN32

uint64_t hf_now_us(void)
{
    static LARGE_INTEGER freq;  // fixed at boot, so two threads racing to read it agree
    LARGE_INTEGER t;
    if (!freq.QuadPart)
        QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t);
    uint64_t f = (uint64_t)freq.QuadPart, c = (uint64_t)t.QuadPart;
    return c / f * 1000000u + c % f * 1000000u / f;
}

int hf_random_secret(void *buf, size_t n)
{
    return n <= 256 && BCryptGenRandom(NULL, buf, (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0 ? 0 : -1;
}

static uint64_t process_id(void) { return GetCurrentProcessId(); }

static void clock_text(char *out, size_t cap)
{
    SYSTEMTIME t;
    GetLocalTime(&t);
    snprintf(out, cap, "%02d:%02d:%02d.%03d", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
}

#else

uint64_t hf_now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

int hf_random_secret(void *buf, size_t n) { return n <= 256 && getentropy(buf, n) == 0 ? 0 : -1; }

static uint64_t process_id(void) { return (uint64_t)getpid(); }

static void clock_text(char *out, size_t cap)
{
    struct timespec ts;
    struct tm tm;
    clock_gettime(CLOCK_REALTIME, &ts);
    localtime_r(&ts.tv_sec, &tm);
    snprintf(out, cap, "%02d:%02d:%02d.%03ld", tm.tm_hour, tm.tm_min, tm.tm_sec, ts.tv_nsec / 1000000);
}

#endif

uint64_t hf_now_ms(void) { return hf_now_us() / 1000u; }

static _Thread_local uint64_t rng_state;  // one generator per thread, no sharing

double hf_random01(void)
{
    if (rng_state == 0) {
        uint64_t seed;
        if (hf_random_secret(&seed, sizeof seed) != 0)
            seed = hf_now_us() ^ (process_id() << 32);  // gameplay and fault injection only: need not be secret
        rng_state = seed | 1;
    }
    // xorshift64*
    rng_state ^= rng_state >> 12;
    rng_state ^= rng_state << 25;
    rng_state ^= rng_state >> 27;
    uint64_t r = rng_state * 0x2545F4914F6CDD1Dull;
    return (double)(r >> 11) * (1.0 / 9007199254740992.0);
}

void hf_log(const char *fmt, ...)
{
    char now[32];
    clock_text(now, sizeof now);
    fprintf(stderr, "%s ", now);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}
