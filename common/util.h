#ifndef HF_UTIL_H
#define HF_UTIL_H

#include <stdint.h>

uint64_t hf_now_us(void);      // monotonic clock
uint64_t hf_now_ms(void);
#include <stddef.h>
int hf_random_secret(void *buf, size_t n);  // OS entropy, n <= 256; 0, or -1 if there is none (never a weaker fallback)
double hf_random01(void);      // fast per-thread PRNG in [0, 1), for gameplay and fault injection

void hf_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

// Windows hands main() its arguments, and getenv() its values, in the ANSI
// code page (Big5 on a Traditional Chinese system), which mangles a name
// like 小明. These give them in UTF-8, as every other system does, and point
// the console at UTF-8 for the log. Elsewhere they change nothing.
void hf_utf8_args(int *argc, char ***argv);
const char *hf_getenv_utf8(const char *name);  // NULL if unset

#endif
