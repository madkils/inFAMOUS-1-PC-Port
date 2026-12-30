/* pc_line_wait.c -- a thread sleeps until a job manager's counters say that its jobs are done (pc_wait_host.h).
 *
 *   PS3_PC_WAITS=0             off: the game's own polling loops run (default 1)
 *   PS3_PC_WAIT_SPIN_US=<us>   how long a wait spins before it sleeps. Default 20 with 8 hardware threads or fewer (the core is
 *                              worth more to the jobs), else 300 (a job takes 0.1 to 0.8 ms: no wake-up in the way of a frame).
 *                              5000 = it only spins (to compare)
 *   PS3_PC_WAIT_POLLS=<n>      a loop of the game with usleep(1) in it goes round so often before it waits here. Default 0 with 8
 *                              hardware threads or fewer, else as many as the microseconds above
 *
 * With 100 us or more a sleeper is woken early, when an SPU takes the last job it waits for, and spins while that one runs.
 *
 * Why no wake-up is lost. The counters change in one place, under the line's stripe lock; every such change goes through
 * ppu_resv_clear (spu_coherency.c), translated SPURS and PC runner alike. There:
 *     writer:  line stored; full fence; reads g_spu_line_waiters, then who waits for this line
 *     sleeper: says who it is and counts itself in; full fence; reads the line
 * One of the two sees the other: either the sleeper finds the new counters and does not sleep, or the writer finds the sleeper,
 * evaluates the counters it has just stored and moves `bell`. WaitOnAddress does not sleep on a bell that has moved. The wake
 * call itself waits until the writer has dropped its stripes, so nobody queues behind it. A sleep still ends after 2 ms; one
 * that had to end that way is counted and reported ("late wake-ups": 0, but for a writer that lost its processor in between).
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <x86intrin.h>

#include "../../runtime/platform/win32_compat.h"
#include "../../runtime/platform/host_place.h"
#include "../../include/ps3emu/pc_wait_host.h"
#include "../../include/ps3emu/pc_stats.h"
#include "../../include/ps3emu/ps3_ftrace.h"
#include "../../include/ps3emu/ps3_framechain.h"

#ifdef _MSC_VER
#pragma comment(lib, "synchronization.lib")
#endif

extern uint8_t* vm_base;
extern int ps3_host_few_cpus(void);
extern void ppu_gcm_pump(void);                               /* cellGcmSys.c: runs pending vblank / flip handlers */
extern void (*volatile g_gcm_wake_hook)(void);                /* cellGcmSys.c: there is one to run */
/* spu_coherency.c */
extern uint32_t* const g_spu_line_waiters;
extern uint32_t (*volatile g_spu_line_note)(uint32_t line);
extern void (*volatile g_spu_line_wake)(uint32_t who);

int (*volatile g_pc_wait_help)(uint32_t row, uint32_t target, int taken);

enum { WAITERS = 4, NET_MS = 2, EARLY_US = 100, MOST_US = 5000, UNTAKEN_NS = 10000 };
enum { NOT_YET, DONE, TAKEN };

typedef struct {
    uint32_t used;                                            /* a thread has it */
    uint32_t line;                                            /* the guest line it sleeps for; 0 = none */
    uint32_t row, target, early, polled;                      /* fixed while `line` is set */
    uint32_t seen;                                            /* the bell when it went to sleep */
    volatile uint32_t bell;                                   /* the word it sleeps on */
    char pad[32];
} waiter;
static waiter s_waiter[WAITERS] __attribute__((aligned(64)));
static uint32_t s_polled;                                     /* how many of them want the handlers' calls */

static uint64_t s_spin_ns;
static int s_early;
static uint64_t *s_nSleeps, *s_usSlept, *s_nLate;

/* a counter: read once, in this order (the next job to be taken first: 0041D028) */
static inline uint32_t counter(uint32_t a) { return __builtin_bswap16(__atomic_load_n((const uint16_t*)(vm_base + a), __ATOMIC_ACQUIRE)); }
static inline int taken(uint32_t row, uint32_t target) { return counter(row + 2) >= target; }
static inline int look(uint32_t row, uint32_t target, uint32_t early)
{
    if (!taken(row, target)) return NOT_YET;
    for (uint32_t k = 4; k < 16; k += 2)
        if (counter(row + k) < target) return early ? TAKEN : NOT_YET;
    return DONE;
}

/* ---- the writer's side ---- */
/* `line` was stored, its stripe is held: who has to be woken? (a bit for each) */
static uint32_t note(uint32_t line)
{
    uint32_t who = 0;
    for (int i = 0; i < WAITERS; i++) {
        waiter* const w = &s_waiter[i];
        if (__atomic_load_n(&w->line, __ATOMIC_ACQUIRE) != line) continue;
        if (__atomic_load_n(&w->bell, __ATOMIC_ACQUIRE) != w->seen) continue;      /* woken already */
        if (look(w->row, w->target, w->early) == NOT_YET) continue;
        __atomic_fetch_add(&w->bell, 1u, __ATOMIC_SEQ_CST);
        who |= 1u << i;
    }
    return who;
}
static void wake(uint32_t who)
{
    ps3_fc_ring(PS3_FC_MAIN);
    for (int i = 0; i < WAITERS; i++)
        if (who >> i & 1) WakeByAddressAll((PVOID)&s_waiter[i].bell);
}
/* a handler waits to be run (any thread) */
static void handler_pending(void)
{
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (__builtin_expect(!__atomic_load_n(&s_polled, __ATOMIC_RELAXED), 1)) return;
    for (int i = 0; i < WAITERS; i++) {
        waiter* const w = &s_waiter[i];
        if (!__atomic_load_n(&w->line, __ATOMIC_ACQUIRE) || !w->polled) continue;
        __atomic_fetch_add(&w->bell, 1u, __ATOMIC_SEQ_CST);
        WakeByAddressAll((PVOID)&w->bell);
    }
}

/* ---- the waiting side ---- */
static int asleep(uint32_t row, uint32_t target, uint32_t early, uint32_t polled)
{
    waiter* w = NULL;
    for (int i = 0; i < WAITERS && !w; i++) {
        uint32_t none = 0;
        if (__atomic_compare_exchange_n(&s_waiter[i].used, &none, 1u, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) w = &s_waiter[i];
    }
    if (!w) return NOT_YET;                                   /* more sleepers than places: this one polls */
    const uint32_t seen = __atomic_load_n(&w->bell, __ATOMIC_ACQUIRE);
    w->row = row; w->target = target; w->early = early; w->polled = polled; w->seen = seen;
    __atomic_store_n(&w->line, row & ~127u, __ATOMIC_SEQ_CST);
    if (polled) __atomic_fetch_add(&s_polled, 1u, __ATOMIC_SEQ_CST);
    __atomic_fetch_add(g_spu_line_waiters, 1u, __ATOMIC_SEQ_CST);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (polled) ppu_gcm_pump();                               /* what came before anyone could ring for it */
    int r = look(row, target, early);
    if (r == NOT_YET) {
        const uint64_t t0 = ps3_ft_now();
        uint32_t was = seen;
        ps3_fc_sleeps();
        const BOOL rung = WaitOnAddress(&w->bell, &was, sizeof was, NET_MS);
        r = look(row, target, early);
        pc_stat_add(s_nSleeps, 1);
        pc_stat_add(s_usSlept, (ps3_ft_now() - t0) / 1000);
        if (!rung && r != NOT_YET) {                          /* the 2 ms ended it: is the writer just about to ring? */
            for (int k = 0; k < 2000 && __atomic_load_n(&w->bell, __ATOMIC_ACQUIRE) == seen; k++) _mm_pause();
            if (__atomic_load_n(&w->bell, __ATOMIC_ACQUIRE) == seen) {
                static uint32_t told;
                pc_stat_add(s_nLate, 1);
                if (__atomic_fetch_add(&told, 1u, __ATOMIC_RELAXED) < 8)
                    fprintf(stderr, "[pc-waits] nobody woke the wait for the counters at %08X (%u or more): PS3_PC_WAITS=0 polls\n", row, target);
            }
        }
    }
    __atomic_store_n(&w->line, 0u, __ATOMIC_SEQ_CST);
    __atomic_fetch_sub(g_spu_line_waiters, 1u, __ATOMIC_SEQ_CST);
    if (polled) __atomic_fetch_sub(&s_polled, 1u, __ATOMIC_SEQ_CST);
    __atomic_store_n(&w->used, 0u, __ATOMIC_RELEASE);
    return r;
}

/* about a quarter of a microsecond on any processor (a pause is 10 to 140 cycles): each look takes the line away from the SPUs */
static inline void breathe(void)
{
    const uint64_t t0 = __rdtsc();
    do _mm_pause(); while (__rdtsc() - t0 < 900);
}

static int wait_for(uint32_t row, uint32_t target, uint32_t flags)
{
    int now = look(row, target, 1);
    if (now == DONE) return 1;
    uint64_t t = ps3_ft_now();
    uint64_t until = t + ((flags & (PC_WAIT_POLLED | PC_WAIT_SPIN)) == PC_WAIT_POLLED ? 0 : s_early && now != TAKEN ? UNTAKEN_NS : s_spin_ns);
    for (;;) {
        int (*const help)(uint32_t, uint32_t, int) = g_pc_wait_help;
        const int helped = help && help(row, target, now == TAKEN);
        if (!helped) breathe();
        const int was = now;
        if ((now = look(row, target, 1)) == DONE) return 1;
        t = ps3_ft_now();
        if (helped) { until = t + s_spin_ns; continue; }      /* a job's time later: the wait begins anew */
        if (s_early && now == TAKEN && was != TAKEN) until = t + s_spin_ns;      /* it runs now */
        if (t < until) continue;
        now = asleep(row, target, s_early && now != TAKEN, flags & PC_WAIT_POLLED);
        if (now == DONE) return 1;
        if (now == NOT_YET) return 0;
        until = ps3_ft_now() + s_spin_ns;
    }
}
static int counters_wait(uint32_t row, uint32_t target, uint32_t flags)
{
    if (!PS3_FT_ON() && !PS3_FC_ON()) return wait_for(row, target, flags);
    const uint64_t from = ps3_ft_now();
    ps3_fc_begin_awake(PS3_FC_JOBS, flags >> 8);
    const int r = wait_for(row, target, flags);
    ps3_fc_end();
    ps3_ft_span(PS3_FT_MAIN_WAIT, 1, flags >> 8, target, from, ps3_ft_now());
    return r;
}

/* ---- installed when the game module asks for the table ---- */
static pc_wait_host s_table;
static void set_on(int on) { s_table.on = on != 0; }

const pc_wait_host* pc_wait_host_table(void)
{
    if (s_table.size) return &s_table;                        /* (the module's constructors: one thread) */
    const char *on = getenv("PS3_PC_WAITS"), *us = getenv("PS3_PC_WAIT_SPIN_US");
    int spin = us && *us ? atoi(us) : ps3_host_few_cpus() ? 20 : 300;
    if (spin < 0) spin = 0;
    if (spin > MOST_US) spin = MOST_US;
    s_spin_ns = (uint64_t)spin * 1000u;
    s_early = spin >= EARLY_US && spin < MOST_US;
    s_nSleeps = pc_stat_slot("Waits", "sleeps for jobs", "how often a thread slept until its SPU jobs were done", PC_STAT_COUNT);
    s_usSlept = pc_stat_slot("Waits", "asleep for jobs", "time it was asleep instead of asking", PC_STAT_US);
    s_nLate = pc_stat_slot("Waits", "late wake-ups", "sleeps that only the 2 ms limit ended: should stay 0", PC_STAT_COUNT);
    g_spu_line_note = note;
    g_spu_line_wake = wake;
    g_gcm_wake_hook = handler_pending;
    s_table.spin_us = (uint32_t)spin;
    /* A usleep(1) gives the processor away (sys_timer.c). With few of them somebody takes it, and it comes back at the system's next
     * tick: a millisecond on average, up to 20 times before the wait that is woken in time. So there: that wait at once. */
    const char *const polls = getenv("PS3_PC_WAIT_POLLS");
    s_table.polls = polls && *polls ? (uint32_t)atoi(polls) : ps3_host_few_cpus() ? 0u : (uint32_t)spin;
    s_table.counters = counters_wait;
    s_table.fence_site = pc_ref_wait_site;
    s_table.on = !(on && on[0] == '0');
    pc_switch_add("PS3_PC_WAITS", "Main thread", "waits for SPU jobs sleep instead of asking in a loop", (int)s_table.on, set_on);
    s_table.size = sizeof s_table;
    fprintf(stderr, "[pc-waits] waits for SPU jobs %s (PS3_PC_WAITS), %d us of spinning first%s, the game's own polls before it: %u (PS3_PC_WAIT_POLLS)\n",
            s_table.on ? "sleep" : "poll", spin, s_early ? ", woken while the last job runs" : "", s_table.polls);
    return &s_table;
}
