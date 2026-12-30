/* ps3_problems.c -- what went wrong in this run, by kind (ps3emu/ps3_problems.h says how it is used).
 *
 * A table that is only ever added to: a kind gets its place under a lock that is held for a string copy, and is found again
 * without it. So a crash report can read the table whatever the other threads were doing. */
#include "ps3emu/ps3_problems.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
static unsigned long long clock_ms(void) { return GetTickCount64(); }
static void give_way(void) { SwitchToThread(); }
#else
#  include <sched.h>
#  include <time.h>
static unsigned long long clock_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (unsigned long long)t.tv_sec * 1000u + (unsigned long long)t.tv_nsec / 1000000u;
}
static void give_way(void) { sched_yield(); }
#endif

enum { KINDS = 40, IN_LOG = 3 };

typedef struct {
    char name[32];
    char first[240];                    /* the first one's text, there once has_first is set */
    int  has_first;
    unsigned long long n, first_ms, last_ms;
} kind_t;
static kind_t s_kind[KINDS];
static int s_kinds;                     /* how many have a name */
static int s_adding;                    /* the lock */
static unsigned long long s_all, s_printed;
static unsigned long long s_t0;

static unsigned long long up_ms(void)
{
    const unsigned long long now = clock_ms();
    unsigned long long t0 = __atomic_load_n(&s_t0, __ATOMIC_RELAXED);
    if (!t0) {                          /* before main */
        __atomic_compare_exchange_n(&s_t0, &t0, now, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
        t0 = __atomic_load_n(&s_t0, __ATOMIC_RELAXED);
    }
    return now > t0 ? now - t0 : 0;
}

static kind_t* find(const char* name)
{
    const int n = __atomic_load_n(&s_kinds, __ATOMIC_ACQUIRE);
    for (int i = 0; i < n; i++) if (!strncmp(s_kind[i].name, name, sizeof s_kind[i].name - 1)) return &s_kind[i];
    return NULL;
}
static kind_t* place_of(const char* name)
{
    kind_t* k = find(name);
    if (k) return k;
    while (__atomic_exchange_n(&s_adding, 1, __ATOMIC_ACQUIRE)) give_way();
    k = find(name);
    if (!k) {
        const int n = s_kinds;
        if (n == KINDS) k = &s_kind[KINDS - 1];
        else {
            k = &s_kind[n];
            snprintf(k->name, sizeof k->name, "%s", n == KINDS - 1 ? "other" : name);
            __atomic_store_n(&s_kinds, n + 1, __ATOMIC_RELEASE);
        }
    }
    __atomic_store_n(&s_adding, 0, __ATOMIC_RELEASE);
    return k;
}

void ps3_problem(const char* kind, const char* fmt, ...)
{
    kind_t* const k = place_of(kind);
    const unsigned long long t = up_ms();
    const unsigned long long before = __atomic_fetch_add(&k->n, 1, __ATOMIC_RELAXED);
    __atomic_store_n(&k->last_ms, t, __ATOMIC_RELAXED);
    __atomic_fetch_add(&s_all, 1, __ATOMIC_RELAXED);
    if (before >= IN_LOG) return;

    char text[sizeof k->first];
    va_list ap;
    va_start(ap, fmt);
    if (vsnprintf(text, sizeof text, fmt, ap) < 0) text[0] = 0;
    va_end(ap);
    size_t n = strlen(text);
    while (n && (unsigned char)text[n - 1] <= ' ') text[--n] = 0;
    for (size_t i = 0; i < n; i++) if ((unsigned char)text[i] < ' ') text[i] = ' ';       /* one line */
    if (!before) {
        memcpy(k->first, text, n + 1);
        k->first_ms = t;
        __atomic_store_n(&k->has_first, 1, __ATOMIC_RELEASE);
    }
    fprintf(stderr, "[problem] %s: %s%s\n", k->name, text, before == IN_LOG - 1 ? " (more of this kind are only counted)" : "");
}

static void clock_text(char out[24], unsigned long long ms)
{
    const unsigned long long s = ms / 1000u;
    snprintf(out, 24, "%llu:%02u:%02u", s / 3600u, (unsigned)(s / 60u % 60u), (unsigned)(s % 60u));
}
/* line i of the sum; 0 = there is none */
static int sum_line(int i, char* to, size_t size)
{
    const int n = __atomic_load_n(&s_kinds, __ATOMIC_ACQUIRE);
    char a[24], b[24];
    if (!n) {
        if (i) return 0;
        snprintf(to, size, "[problems] none\n");
        return 1;
    }
    if (!i) {
        clock_text(a, up_ms());
        snprintf(to, size, "[problems] %d kind%s after %s:\n", n, n == 1 ? "" : "s", a);
        return 1;
    }
    if (i > n) return 0;
    const kind_t* const k = &s_kind[i - 1];
    const int has = __atomic_load_n(&k->has_first, __ATOMIC_ACQUIRE);
    clock_text(a, has ? k->first_ms : 0);
    clock_text(b, __atomic_load_n(&k->last_ms, __ATOMIC_RELAXED));
    snprintf(to, size, "[problems]   %s: %llu, first at %s, last at %s: %s\n", k->name, __atomic_load_n(&k->n, __ATOMIC_RELAXED), a, b, has ? k->first : "?");
    return 1;
}

int ps3_problems_text(char* to, int size)
{
    int at = 0;
    char line[400];
    if (size > 0) to[0] = 0;
    for (int i = 0; sum_line(i, line, sizeof line); i++) {
        const int n = (int)strlen(line);
        if (at + n >= size) break;
        memcpy(to + at, line, (size_t)n + 1);
        at += n;
    }
    return at;
}
void ps3_problems_print(void)
{
    char line[400];
    __atomic_store_n(&s_printed, __atomic_load_n(&s_all, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
    for (int i = 0; sum_line(i, line, sizeof line); i++) fputs(line, stderr);
}
void ps3_problems_minute(void)
{
    if (__atomic_load_n(&s_all, __ATOMIC_RELAXED) != __atomic_load_n(&s_printed, __ATOMIC_RELAXED)) ps3_problems_print();
}
unsigned long long ps3_problems_count(void) { return __atomic_load_n(&s_all, __ATOMIC_RELAXED); }
double ps3_problems_seconds(void) { return (double)up_ms() / 1000.0; }

void ps3_problems_start(void)
{
    static int once;
    if (__atomic_exchange_n(&once, 1, __ATOMIC_RELAXED)) return;
    (void)up_ms();
    atexit(ps3_problems_print);         /* among the last handlers to run, as this is called first: what goes wrong while the game ends is in it */
}
