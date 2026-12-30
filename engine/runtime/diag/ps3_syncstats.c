/* ps3_syncstats.c -- PS3_SYNC_STATS=1: see ps3_syncstats.h.
 *
 * A row is {what, object, place in the game}; the rows stand in a table that is only added to, without a lock. Read it with the
 * "sys_ppu_thread_create tid=.. name=.." lines of the same log: they say which thread a number is (1 = the main thread). */
#include "ps3emu/ps3_syncstats.h"
#include "ps3emu/pc_stats.h"
#include "../platform/win32_compat.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int g_ps3_sync_on;

enum { ROWS = 2048, SHOWN = 70, EVERY_S = 30, LONG_US = 50 };
typedef struct { uint64_t key, n, waited, woke, ticks, longest, over, by, to; } row;
static row s_row[ROWS];
static uint64_t s_lost, s_next, s_first_picture, s_hz;
#if defined(_WIN32)
static __declspec(thread) uint64_t t_to;                /* the threads the call under way has let go on */
static __declspec(thread) uint32_t t_woke;
#else
static __thread uint64_t t_to;
static __thread uint32_t t_woke;
#endif

uint64_t ps3_sync_clock(void)
{
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (uint64_t)t.QuadPart;
}
void ps3_sync_woke(uint32_t tid) { t_woke++; t_to |= 1ull << (tid & 63u); }

static const char* name_of(uint32_t what)
{
    switch (what) {
    case PS3_SYNC_LOCK: return "light mutex, lock";
    case PS3_SYNC_SIGNAL: return "light cond, signal (no system call)";
    case PS3_SYNC_SIGNAL_ALL: return "light cond, signal all (no system call)";
    case PS3_SYNC_NEEDLESS: return "light cond, signal left out: nothing to do";
    case 43: return "yield"; case 44: return "join"; case 47: return "set priority"; case 48: return "get priority";
    case 90: return "semaphore, create"; case 92: return "semaphore, wait"; case 93: return "semaphore, try"; case 94: return "semaphore, post";
    case 97: return "light mutex, asleep for it"; case 98: return "light mutex, handed over"; case 99: return "light mutex, try";
    case 102: return "mutex, lock"; case 103: return "mutex, try"; case 104: return "mutex, unlock";
    case 107: return "cond, wait"; case 108: return "cond, signal"; case 109: return "cond, signal all";
    case 113: return "light cond, wait"; case 115: return "light cond, signal"; case 116: return "light cond, signal all";
    case 130: return "event queue, wait"; case 131: return "event queue, try"; case 138: return "event port, send";
    case 141: return "usleep"; case 142: return "sleep";
    default: return "system call";
    }
}
/* only these take an object; the others' first number is no name */
static int has_object(uint32_t what) { return what >= PS3_SYNC_LOCK || (what >= 82 && what <= 138) || what == 141; }

static int by_count(const void* a, const void* b)
{
    const row *x = (const row*)a, *y = (const row*)b;
    return x->n < y->n ? 1 : x->n > y->n ? -1 : 0;
}
static void threads_text(char* out, size_t room, uint64_t mask)
{
    size_t at = 0;
    int left = 0;
    out[0] = 0;
    for (int i = 0; i < 64; i++)
        if (mask >> i & 1) {
            if (at + 8 < room) at += (size_t)snprintf(out + at, room - at, "%s%d", at ? "," : "", i);
            else left++;
        }
    if (left && at + 4 < room) snprintf(out + at, room - at, "..");
    if (!mask) snprintf(out, room, "-");
}
static void say(const char* when)
{
    static row copy[ROWS];
    const uint64_t now = pc_stats_frames();
    const double pictures = now > s_first_picture ? (double)(now - s_first_picture) : 1.0, us = 1e6 / (double)s_hz;
    int rows = 0;
    for (int i = 0; i < ROWS; i++) if (__atomic_load_n(&s_row[i].key, __ATOMIC_ACQUIRE)) copy[rows++] = s_row[i];
    qsort(copy, (size_t)rows, sizeof copy[0], by_count);
    uint64_t ticks = 0, n = 0;
    for (int i = 0; i < rows; i++) if ((copy[i].by & 2) && (copy[i].key >> 54) != 0) { n += copy[i].n; ticks += copy[i].ticks; }
    fprintf(stderr, "[sync] ===== %s: %.0f pictures, %d places (%llu calls had no room); places the main thread uses: %.1f calls and %.1f us a picture\n",
            when, pictures, rows, (unsigned long long)s_lost, (double)n / pictures, (double)ticks * us / pictures);
    fprintf(stderr, "[sync]  a picture | had to wait | woke | us each | longest | over %d us, all | object   from     | by threads > threads it woke | what\n", LONG_US);
    for (int i = 0; i < rows && i < SHOWN; i++) {
        const row* const r = &copy[i];
        const uint32_t what = (uint32_t)(r->key >> 54), object = (uint32_t)(r->key >> 22), from = (uint32_t)(r->key & 0x3FFFFFu) << 2;
        char by[64], to[64], number[16] = "";
        threads_text(by, sizeof by, r->by);
        threads_text(to, sizeof to, r->to);
        if (what < PS3_SYNC_LOCK) snprintf(number, sizeof number, " (%u)", what);
        fprintf(stderr, "[sync] %10.2f | %11.3f | %4.2f | %7.2f | %7.0f | %16llu | %08X %08X | %s > %s | %s%s\n", (double)r->n / pictures, (double)r->waited / pictures,
                (double)r->woke / pictures, (double)r->ticks * us / (double)r->n, (double)r->longest * us, (unsigned long long)r->over, object, from, by, to, name_of(what), number);
    }
}
static void say_end(void) { say("at the end"); }

void ps3_sync_note(uint32_t what, uint32_t object, uint32_t lr, uint32_t tid, uint64_t from, int waited)
{
    const uint64_t now = ps3_sync_clock(), d = from ? now - from : 0;
    const uint32_t woke = t_woke;
    const uint64_t to = t_to;
    t_woke = 0; t_to = 0;
    if (!has_object(what)) object = 0;
    /* 10 bits what, 32 the object, 22 the place (its words; the libraries at 30000000 fold onto the game's low addresses) */
    const uint64_t key = (uint64_t)what << 54 | (uint64_t)object << 22 | (lr >> 2 & 0x3FFFFFu);
    uint32_t at = (uint32_t)((key ^ key >> 29) * 0x9E3779B97F4A7C15ull >> 53);
    row* r = NULL;
    for (int k = 0; k < 64 && !r; k++, at = (at + 1) % ROWS) {
        uint64_t was = __atomic_load_n(&s_row[at].key, __ATOMIC_ACQUIRE);
        if (!was && __atomic_compare_exchange_n(&s_row[at].key, &was, key, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) was = key;
        if (was == key) r = &s_row[at];
    }
    if (!r) { __atomic_add_fetch(&s_lost, 1, __ATOMIC_RELAXED); return; }
    __atomic_add_fetch(&r->n, 1, __ATOMIC_RELAXED);
    if (waited) __atomic_add_fetch(&r->waited, 1, __ATOMIC_RELAXED);
    if (woke) { __atomic_add_fetch(&r->woke, woke, __ATOMIC_RELAXED); __atomic_or_fetch(&r->to, to, __ATOMIC_RELAXED); }
    if (d) {
        __atomic_add_fetch(&r->ticks, d, __ATOMIC_RELAXED);
        if (d > __atomic_load_n(&r->longest, __ATOMIC_RELAXED)) __atomic_store_n(&r->longest, d, __ATOMIC_RELAXED);
        if (d * 1000000u > (uint64_t)LONG_US * s_hz) __atomic_add_fetch(&r->over, 1, __ATOMIC_RELAXED);
    }
    if (!(__atomic_load_n(&r->by, __ATOMIC_RELAXED) >> (tid & 63u) & 1u)) __atomic_or_fetch(&r->by, 1ull << (tid & 63u), __ATOMIC_RELAXED);
    uint64_t next = __atomic_load_n(&s_next, __ATOMIC_RELAXED);
    if (now > next && __atomic_compare_exchange_n(&s_next, &next, now + EVERY_S * s_hz, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) say("so far");
}

/* Called before the game's first instruction */
void ps3_sync_begin(void)
{
    const char* const e = getenv("PS3_SYNC_STATS");
    LARGE_INTEGER f;
    if (!e || !*e || *e == '0') return;
    QueryPerformanceFrequency(&f);
    s_hz = (uint64_t)f.QuadPart;
    s_first_picture = pc_stats_frames();
    s_next = ps3_sync_clock() + EVERY_S * s_hz;
    atexit(say_end);
    __atomic_store_n(&g_ps3_sync_on, 1, __ATOMIC_RELEASE);
}
