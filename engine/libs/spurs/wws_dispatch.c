/* wws_dispatch.c -- the SPU side of the WWS job manager on PC threads (PS3_NATIVE_JOBS=1), for a title that has no
 * runner of its own (wws_runner.c is inFAMOUS 2's: it hooks that game's PPU functions).
 *
 * On the PS3 a job manager is a SPURS workload: the SPURS kernel on each SPU picks a workload, loads the policy module
 * "Wws_Job", and that program claims entries of the manager's job list, runs them and publishes that they are done. The
 * game adds entries, stores the workload's readyCount (the number of SPUs it wants) and reads the manager's words and
 * the workload's readyCount and contention to know when all is done.
 *
 * Here the translated SPURS kernel and the translated policy module do not run for such a workload. Pool threads do
 * their part on the same words in guest memory, so the game's PPU code needs no change and no hook:
 *
 *   the game's three calls that see the difference are answered here (wws_dispatch_import): ReadyCountStore keeps the
 *   count on the host and wakes the pool, GetWorkloadInfo gets the host's counts, ShutdownWorkload waits for the pool.
 *
 * The manager's control line (128 bytes, big-endian), with u16 c, P0..P5 per list s = 0..3:
 *   +0x00 policy module EA   +0x04 its size   +0x08 the active list   +0x0C version (-1 at each switch of the list)
 *   +0x10+4s  0 = one producer, 1 = several     +0x20+4s capacity - 1     +0x30+4s the list's EA
 *   +0x40+16s u16 h0 (a hint: entries known), u16 c (entries claimed), u16 P[6] (per SPU number: the lowest entry it has
 *             not finished, 0xFFFF = none). The game takes min(c, P0..P5) as "all before this are done".
 * A list entry (u64): type in bits 32..47, the descriptor's length in bits 48..56, flags in bits 60..63, EA in the low
 * word. Types: 0 end, 1 job, 2 barrier (passes when the u16 at EA is 0), 3 nothing, 4 go on in list EA.
 * A dependency cell: u16 count, u8 workload, u8 SPUs: the job that takes the count to 0 stores that workload's
 * readyCount.
 *
 * All of it is read from the policy module of inFAMOUS (LS 0x2418 claim, 0x3038 the claim with the readyCount
 * handshake, 0x3320 retire, 0x25D0 dependency cell, 0x3688 / 0x35E0 readyCount swap and compare-and-swap). 1,306 claims
 * recorded from the running game give the same control line under the rule in claim_fn.
 *
 * What is kept: entries are claimed in list order under the line's lock, barriers and cells work on the guest's words,
 * a pool thread has one SPU number and no two have the same (P[] and per-SPU memory of the jobs depend on it), a
 * workload never has more threads than its max contention, workloads are chosen by the SPURS kernel's rule. The module's
 * loading of the next job during a job (its interrupts) is not needed, a load is a copy.
 *
 * What a job costs besides its work. A job with PC code (natives/spu/njob.h) runs on the game's memory: its descriptor is
 * compared with the last ones of its form (wws_desc.h), the addresses are put in and the function is called: no local store, no
 * copy of the command list, no code module. Only when there is none, or it declines, the translated job is staged (wws_native.c).
 * Jobs that take a few microseconds are claimed up to BATCH at once: one update of the line instead of one each.
 *
 * Who wakes whom. A call that wakes a thread costs its caller 1 to 100 us, and the sleeper is there 20 to 80 us later: more than most
 * jobs take. So:
 *   - A thread that is through with its list "looks" (idle, LOOKING) until it has a job again or sleeps. Whoever publishes work
 *     while somebody looks, or is on the way (ONWAY), wakes nobody: that one will see it. A thread that has found a job and so
 *     stops looking checks whether there is work left for another one, and only then wakes it (pass_on). So a burst of the game's
 *     thread costs it one wake-up, not one a job. It wakes a second one only when the burst has become longer than that thread's
 *     way and the calls (a_burst): what a call costs is measured, too, 1 us on a fast processor with nothing to do, 50 us and more
 *     where every core has work. The same when the first one should long have been here: no core is free for it (stuck).
 *   - A thread wakes another one for the rest of its list only when it could not start the last of it itself before the other
 *     one is there. How long that takes is measured (lat), how long the jobs take is known from their module (est).
 *   - A job that opens a cell wakes nobody: its thread is about to look for work itself. It does if it finds more in its own list.
 *   - The game's thread wakes nobody either if a thread in the same list is through with its short job in a few us. Should it take
 *     longer after all, the wake-up is owed, and the game's thread pays it when it waits (wait_hook). Then it also wakes more
 *     threads if there is work for them before the entry it waits for (call_more): it has nothing better to do.
 *   - The count that comes after its entry is already taken is cleared by the one who stores it (clear_ready), not by a thread that is
 *     woken to find nothing.
 *   - Waiting awake (one thread, up to 100 us) is worth it only where work comes that soon. That depends on which workload was
 *     the last one, and it is the same frame after frame: each has a score (pays), and without one the thread sleeps at once.
 * No wake-up is lost: who publishes stores the work, moves seq, then reads idle; who goes to sleep has read seq before it
 * looked, changes idle, then reads seq again. One of the two sees the other. A sleep ends after NET_MS all the same; one that finds
 * work then is counted and told ("late": should stay 0). All this is PS3_NATIVE_JOBS_WAKE=1. With 2 the game's thread also wakes nobody
 * for less work than a wake-up is worth, or for jobs it is about to wait for and then runs itself (put_off).
 *
 * The default is still 0, every new job wakes a thread: on four slow cores that drew up to 10 % more frames than 1, although 1
 * waits less. A model of the game's bursts shows why fewer calls need not be more frames there: where every core has work, a woken thread
 * gets one late or takes the one of the thread that woke it, and of three on their way one is there sooner than a single one. The
 * statistics say how long the calls hold up the game's threads in either way.
 *
 * PS3_PC_WAKES=1 (unset: only s_sure below, as fewer calls have not shown a gain yet; 0 = as before), for the 0 of the above: a job wakes nobody while a woken thread is on its way (unless it is
 * stuck, or the burst is long), nor while a thread in the same list is through in a few us. A thread that takes a job wakes the next one if
 * there is more (pass_on). Once the game's thread waits for its jobs it calls for more hands itself (hands): then the call holds up nothing.
 * Nothing is lost by a call left out. Whoever publishes stores the work, moves seq and then reads idle. ONWAY there means that the woken
 * thread has not taken itself off yet; it does so with a locked operation and looks for work after it, so it finds this work. in_wid there
 * means the same of a thread in the list: it looks at the list again, and at all of them once it has left (leave is a locked operation
 * behind the store of in_wid). And ONWAY is never wrong, because a call moves seq once more (s_sure): a thread that was called between
 * its last look at seq and its sleep does not fall asleep. tests/test_wakes.c looks for lost ones.
 * What it does not cure: on four slow cores one call in some forty holds up the main thread for 0.6 to 0.9 ms, and those are nearly all of the
 * time. It is not the woken thread's boost: main ranks above the job threads there, which wait for a core more often than they run.
 *
 * Unknown things are met before anything is changed: the descriptor is checked before its entry is claimed. Then the
 * workload goes back to SPURS (hand_back): no new thread enters, the last one out gives SPURS the workload's max
 * contention and readyCount, and from then on every call goes to the library. While a workload runs here its max
 * contention in the SPURS instance is 0, so SPURS cannot start it as well.
 *
 * A thread of the game that waits for jobs runs those itself that are PC code (help, PS3_NATIVE_JOBS_HELP): it is awake already,
 * and its core would do nothing.
 *
 * The game also has loops that ask without a pause whether the SPUs have left. Whoever does that sleeps until a pool thread leaves
 * (still_busy, PS3_NATIVE_JOBS_ASK), or the loop would hold the core that thread needs. */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "../../include/ps3emu/ps3_title.h"
#include "wws_native.h"
#include "wws_njob.h"
#include "wws_desc.h"
#include "wws_dispatch.h"
#include "spurs_instance.h"
#include "../../runtime/spu/spu_context.h"
#include "../../runtime/spu/spu_coherency.h"
#include "../../runtime/spu/spu_jobrec.h"
#include "../../runtime/ppu/ppu_context.h"
#include "../../runtime/platform/win32_compat.h"
#include "../../runtime/platform/host_place.h"
#include "../../include/ps3emu/ps3_framechain.h"
#include "../../include/ps3emu/ps3_hitchcatch.h"
#include "../../include/ps3emu/pc_wait_host.h"
#include "../../include/ps3emu/pc_stats.h"
#include "../../include/ps3emu/ps3_ftrace.h"
#ifndef _WIN32
#include "../../runtime/platform/msvc_compat.h"   /* _aligned_malloc */
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#include <x86intrin.h>
#define CPU_PAUSE() _mm_pause()
#else
#define CPU_PAUSE() ((void)0)
#endif

#if defined(_WIN32) && defined(_MSC_VER)
#pragma comment(lib, "synchronization.lib")   /* WaitOnAddress */
#endif

/* -1 = the switch has not been read yet, 0 = off */
int g_wws_dispatch = -1;

#if PS3_TITLE_INF2
int  wws_dispatch_import(uint32_t nid, struct ppu_context* c) { (void)nid; (void)c; g_wws_dispatch = 0; return 0; }
void wws_dispatch_after(uint32_t nid, uint32_t spurs, uint32_t wid, uint32_t info) { (void)nid; (void)spurs; (void)wid; (void)info; }
#else

extern uint8_t* vm_base;
extern int  spu_overlay_match_sig(const uint8_t hdr[16]);
extern void ppu_lean_st64(uint32_t ea, uint64_t v);
extern void wws_native_verify_stats(uint64_t* verified, uint64_t* bad, uint64_t* moved);
extern uint32_t g_ps3_host_main_tid;                   /* host_place.c */
extern uint32_t* const g_spu_line_waiters;             /* threads of the game asleep until a line changes (spu_coherency.c) */

/* ---- guest memory, big-endian ---------------------------------------------------------------- */
static inline uint32_t P32(const uint8_t* p) { return __builtin_bswap32(__atomic_load_n((const uint32_t*)p, __ATOMIC_ACQUIRE)); }
static inline uint32_t P16(const uint8_t* p) { return __builtin_bswap16(__atomic_load_n((const uint16_t*)p, __ATOMIC_ACQUIRE)); }
static inline uint64_t P64(const uint8_t* p) { return __builtin_bswap64(__atomic_load_n((const uint64_t*)p, __ATOMIC_ACQUIRE)); }
static inline void S32(uint8_t* p, uint32_t v) { __atomic_store_n((uint32_t*)p, __builtin_bswap32(v), __ATOMIC_RELEASE); }
static inline void S16(uint8_t* p, uint32_t v) { __atomic_store_n((uint16_t*)p, __builtin_bswap16((uint16_t)v), __ATOMIC_RELEASE); }
static inline void S16_fence(uint8_t* p, uint32_t v) { (void)__atomic_exchange_n((uint16_t*)p, __builtin_bswap16((uint16_t)v), __ATOMIC_SEQ_CST); }
static inline uint32_t G32(uint32_t ea) { return P32(vm_base + ea); }
static inline uint32_t G16(uint32_t ea) { return P16(vm_base + ea); }
static inline uint32_t G8(uint32_t ea) { return __atomic_load_n(vm_base + ea, __ATOMIC_RELAXED); }

static inline uint64_t tsc(void)
{
#if defined(__x86_64__) || defined(_M_X64)
    return __rdtsc();
#else
    LARGE_INTEGER c; QueryPerformanceCounter(&c); return (uint64_t)c.QuadPart;
#endif
}
static double s_tsc_us = 3000.0;                       /* TSC ticks a microsecond, measured at the start */
static uint64_t us_ticks(uint32_t us) { return (uint64_t)((double)us * s_tsc_us); }

/* ---- the workloads --------------------------------------------------------------------------- */
#define WKL SPURS_MAX_WKL
enum {
    W_NEW = 0,       /* not looked at yet */
    W_NATIVE,        /* the pool runs it */
    W_LEAVING,       /* being handed back to SPURS: threads leave, none enters */
    W_CLOSING,       /* the game shuts it down: the same */
    W_SPURS,         /* SPURS runs it (another policy module, or handed back) */
    W_CLOSED,        /* shut down */
};
/* one word per workload (pool.word): readyCount | threads inside << 8 | state << 16. All 16 share one cache line: a pool
 * thread that looks for work reads that line only. */
#define READY(v)   ((v) & 0xFFu)
#define INSIDE(v)  (((v) >> 8) & 0xFFu)
#define STATE(v)   ((v) >> 16)
#define PACK(st, in, r) (((uint32_t)(st) << 16) | ((uint32_t)(in) << 8) | (uint32_t)(r))

typedef struct wl {
    uint32_t ctrl;           /* the manager's control line */
    uint32_t maxc;           /* the workload's max contention (0 in the SPURS instance while it runs here) */
    uint32_t uneven;         /* some SPU number may not run it (priority 0): a wake must reach the right thread */
    const char* why;         /* why SPURS runs it */
} wl;
static SRWLOCK s_lock = SRWLOCK_INIT;      /* looking at a new workload or instance, starting a pool */

#define THR_MAX 8
#define WSET_MAX 8
struct thr;
/* why a thread was woken .. */
enum { WK_GAME, WK_CELL, WK_MORE, WK_OTHER, WK_AWAY, WK_OWED, WK_WAIT, WK_WATCH, WK_ALL, WK_N };
/* .. and why none was although there was work */
enum { SV_LOOKING, SV_ONWAY, SV_BUSY, SV_SOON, SV_SELF, SV_SHORT, SV_CLEARED, SV_PUT_OFF, SV_N };
/* A SPURS instance and the threads that do its SPUs' work. inFAMOUS has two with job managers: the game's (five SPUs) and
 * the sound's (one SPU of its own, so that the game's jobs never hold it up); each gets its threads. */
typedef struct pool {
    volatile uint32_t word[WKL] __attribute__((aligned(64)));
    volatile uint32_t seq __attribute__((aligned(64)));           /* changes whenever work is published; the sleepers' address */
    volatile uint32_t idle;                                       /* see ASLEEP */
    volatile long     spinners;
    volatile uint32_t free_num;                                   /* SPU numbers no thread has */
    volatile uint32_t askers;                                     /* threads of the game asleep until a workload is empty: see still_busy */
    volatile uint32_t lat;                                        /* ticks from a wake-up until the thread is there, on average */
    volatile uint32_t cost;                                       /* ticks a call that wakes one holds up its caller, on average */
    volatile uint32_t mean;                                       /* ticks a job takes, on average of late */
    volatile uint32_t held;                                       /* jobs of the game since the last wake-up that woke nobody because one was on its way */
    volatile uint64_t woke_at;                                    /* the last one */
    volatile uint8_t  pays[WKL];                                  /* waiting awake after this workload: see idle_wait */
    /* PS3_NATIVE_JOBS_WAKE=2, see put_off */
    volatile uint8_t  waited[WKL];                                /* does the game wait right after it has started jobs in this workload? 0 to 12 */
    volatile uint8_t  translated[WKL];                            /* its last job had no PC code */
    volatile uint32_t takes[WKL];                                 /* ticks a job of this workload takes, on average of late */
    volatile uint64_t gave[WKL];                                  /* when the game started the last one; 0 = it has waited since */
    /* a line of its own: every call of the game reads it, and a thread of the game that waits does again and again */
    volatile uint64_t owed __attribute__((aligned(64)));          /* work nobody was woken for: see owe. 0 = none */
    volatile uint64_t owed_work;                                  /* ticks it takes, by what was put off since the last wake-up */
    wl       wl[WKL] __attribute__((aligned(64)));
    uint32_t spurs;          /* the SPURS instance the workloads are of, 0 = none yet */
    uint32_t nspus;
    volatile int mixed;      /* a workload of this policy module runs at SPURS: see guest_kicks */
    struct thr* thr[THR_MAX];
    int      threads, started;
    long     spin_max;       /* so many threads wait awake at once: see s_spin_max */
    volatile uint64_t n_handed __attribute__((aligned(64))), n_foreign, n_kick, n_ask_wake, n_late, n_wake[WK_N], n_saved[SV_N];
    volatile uint64_t called[2], n_called[2], n_long[2];          /* wake-ups by a job thread, by a thread of the game: ticks they held it up, how many, how many for more than 50 us */
    volatile uint64_t main_called, main_n, main_long;             /* the same for the main thread alone */
    volatile uint64_t n_came, n_vain;                             /* woken threads that came, and those of them that found nothing to do */
} pool;
#define POOLS 2
static pool s_pool[POOLS];

static inline uint32_t word(pool* const P, uint32_t wid) { return __atomic_load_n(&P->word[wid], __ATOMIC_SEQ_CST); }
static inline int word_cas(pool* const P, uint32_t wid, uint32_t* was, uint32_t to)
{
    return __atomic_compare_exchange_n(&P->word[wid], was, to, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}

/* ---- the pool: sleep and wake ---------------------------------------------------------------- */
#define BATCH 4              /* entries a claim may take at once */
#define AHEAD 8              /* entries a thread looks at before the claim */
typedef struct look_t {      /* an entry of the list, looked at before it is claimed */
    uint64_t e;
    uint32_t ea;
    int      module, direct; /* direct: there is PC code for it */
    uint32_t est;            /* ticks it takes, by its module's last ones */
    const char* bad;         /* its descriptor holds something unknown; NULL = no */
} look_t;
typedef struct claim_t {
    uint32_t num;            /* the thread's SPU number */
    int      retire;         /* a finished entry's list, to be published in the same update; -1 = none */
    uint32_t max;            /* it takes so many at once at most */
    uint32_t row, below;     /* a waiting thread of the game: only entries before `below` of the list whose numbers are at `row`; below 0 = any */
    look_t   ahead[AHEAD];   /* the next entries that can be taken, */
    uint32_t n_ahead, take;  /* how many, and how many of them in one claim */
    uint32_t beyond;         /* 1, 2: one or more entries behind them */
    uint64_t alone;          /* ticks until this thread would start the last of them if nobody came */
    const char* bad;         /* the answer CL_BAD */
    /* the claimed jobs: n entries from index on */
    uint32_t slot, index, n, lo;
    struct { uint32_t hi, lo, pair_hi, pair_lo; int module, direct; } job[BATCH];
    uint64_t work;           /* ticks they take together */
    int      more;           /* there are others behind them */
} claim_t;
/* Waits awake that ended with work are counted by their length in us: the report says from it what another limit would cost and save */
enum { AWAKE_STEPS = 6 };
static const double s_awake_us[AWAKE_STEPS - 1] = { 5, 10, 20, 30, 50 };
typedef struct thr {
    /* read by whoever publishes work (soon_free), written once a claim */
    volatile uint64_t until __attribute__((aligned(64)));         /* it is through with what it has claimed about then */
    volatile uint32_t in_wid;
    /* its own */
    pool*    in __attribute__((aligned(64)));
    uint32_t idx, num;       /* its place among all threads here (for the diagnostics), its SPU number */
    int      last;           /* the workload it was in */
    uint32_t seen;           /* P->seq before its last look around */
    int      looking;        /* it is counted in LOOKING */
    int      opened;         /* it opened a cell and has woken nobody for that */
    int      spun_for;       /* 1 + the workload after which it waited awake and saw something; 0 = no such wait */
    int      watched;        /* it was the watch, and has just looked for nothing */
    int      rung;           /* it was woken and has found no job since */
    int      net;            /* its sleep ended without anybody waking it, and nothing was published since .. */
    uint32_t net_seen;       /* .. P->seq was this */
    wws_worker* w[WSET_MAX];
    int      mod[WSET_MAX];
    uint32_t age[WSET_MAX], clock;
    int      cur;
    struct { uint32_t ea; int module; uint64_t a, b; } code[16];   /* code_module's answers */
    uint32_t est[256];       /* ticks a job of this module takes: the longest of late */
    /* counters, written by the thread only */
    uint64_t jobs, busy, enters, sleeps, empty, away;     /* empty = entered and found nothing; away = left for a more urgent one */
    uint64_t spun, in_vain, passed;                       /* ticks waited awake, ticks of the empty visits; passed = looked first and stayed out */
    uint64_t spins, spins_vain, spun_vain, unspun;        /* waits awake, those that ended with nothing, their ticks; unspun = slept at once instead */
    uint64_t awake_n[AWAKE_STEPS], awake_t[AWAKE_STEPS];  /* those that ended with work, by how long they took (s_awake_us) */
    uint64_t batched;                                     /* jobs that were claimed along with another one */
    uint64_t mod_n[256], mod_t[256], pc_n[256], pc_t[256];         /* pc: run by PC code */
    wws_njob nj;
    wws_shapes shapes;
} __attribute__((aligned(64))) thr;
static int s_lscache = 4, s_stats_sec = 30, s_stats_all;
static uint64_t s_tsc0, s_wait_ticks, s_spin_ticks, s_poll_ticks, s_batch_ticks, s_soon_ticks, s_grace_ticks, s_long_ticks, s_lat_least, s_lat_most, s_call_long, s_stuck_ticks;
/* So many threads wait awake at once; the others sleep right away. One is enough: it takes the next job without a call into
 * the system, and it wakes the others when there is more. Counted over 65 s of two places held at 60 frames a second:
 * 96 and 100 processor seconds with one, 96 and 105 with two, 107 and 113 with all of them; without a limit on the frames
 * 243 and 239 instead of 296 and 288 for no fewer frames. A pool of one thread never does: nobody shares its work. */
static long s_spin_max = 1;
static int s_look_first = 1;
static int s_lean;                                                /* PS3_NATIVE_JOBS_WAKE=1 or 2; 0, the default: every new job wakes a thread */
static int s_put_off;                                             /* PS3_NATIVE_JOBS_WAKE=2: see put_off */
static int s_fewer;                                               /* PS3_PC_WAKES: see the top */
static int s_sure;                                                /* not PS3_PC_WAKES=0: a call also reaches a thread that is only about to sleep: see wake */
static SPU_THREAD_LOCAL int t_pool;                               /* 1 on a job thread */
static uint64_t *s_nAsked, *s_usAsked, *s_nWoken, *s_usAwake;
static int s_ask_sleeps = 1;                                      /* PS3_NATIVE_JOBS_ASK=0: still_busy off */
/* pool.idle, the threads without a job:
 *   ASLEEP   asleep, and nobody has woken them yet
 *   ONWAY    woken, and they have not run since. Whoever wakes one moves it over at once, so a thread is woken once a sleep: on a
 *            busy processor it may take long until it runs, and every job started meanwhile used to wake it again
 *   LOOKING  awake and looking for a job
 * A returning thread takes itself off ONWAY, or off ASLEEP (it came back by itself). So ASLEEP is never smaller than the number of
 * threads that really sleep, and 0 there means that all of them are on their way. */
#define ONE_ASLEEP   1u
#define ONE_ONWAY    0x100u
#define ONE_LOOKING  0x10000u
#define ASLEEP(v)  ((v) & 0xFFu)
#define ONWAY(v)   (((v) >> 8) & 0xFFu)
#define LOOKING(v) ((v) >> 16)
#ifndef WWS_NET_MS
#define WWS_NET_MS 50                                             /* (the test takes minutes: there a lost wake-up has to show) */
#endif
enum { NET_MS = WWS_NET_MS, WATCH_MS = 2 };
#ifndef WWS_HERE
#define WWS_HERE() ((void)0)                                      /* where the order of two steps counts: the test waits here at random */
#endif

static inline void count(volatile uint64_t* n) { __atomic_add_fetch(n, 1, __ATOMIC_RELAXED); }
/* Work lies there that nobody was woken for: pool.owed = when somebody has to be, at the latest (time << 17), whether it was put off
 * (OWED_PUT) or left to a thread that is as good as free, and a bit for each workload it is in. */
#define OWED_PUT       0x10000u
#define OWED_WIDS(o)   ((uint32_t)(o) & 0xFFFFu)
#define OWED_AT(o)     ((o) >> 17)
static inline uint64_t owed_time(uint64_t t) { return (t - s_tsc0) >> 4; }
static void owe(pool* const P, uint32_t wid, uint64_t at, int put)
{
    uint64_t o = __atomic_load_n(&P->owed, __ATOMIC_RELAXED), to;
    do {
        uint64_t t = owed_time(at);
        if (put && OWED_WIDS(o) && OWED_AT(o) < t) t = OWED_AT(o);           /* the first one's time holds */
        to = t << 17 | (put ? OWED_PUT : 0) | ((uint32_t)o & 0x1FFFFu) | 1u << wid;
    } while (!__atomic_compare_exchange_n(&P->owed, &o, to, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED));
}
/* somebody has come for the jobs of this workload */
static void owed_done(pool* const P, uint32_t wid)
{
    uint64_t o = __atomic_load_n(&P->owed, __ATOMIC_RELAXED);
    while (OWED_WIDS(o) >> wid & 1)
        if (__atomic_compare_exchange_n(&P->owed, &o, OWED_WIDS(o) == 1u << wid ? 0 : o & ~(1ull << wid), 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED)) return;
}
/* A thread that works in workload wid and is through in a moment takes the next entry before anybody else could be there. */
static int soon_free(pool* const P, uint32_t wid)
{
    const uint64_t now = tsc();
    const int n = __atomic_load_n(&P->threads, __ATOMIC_ACQUIRE);
    for (int i = 0; i < n; i++) {
        const thr* const t = P->thr[i];
        if (__atomic_load_n(&t->in_wid, __ATOMIC_ACQUIRE) != wid) continue;
        const uint64_t u = __atomic_load_n(&t->until, __ATOMIC_ACQUIRE);
        if (u >= now && u - now <= s_soon_ticks) {
            owe(P, wid, u + s_grace_ticks, 0);
            return 1;
        }
    }
    return 0;
}
/* A thread was woken and is still not here, long after it should be: it waits for a core, and that may take milliseconds. Another one
 * may find one at once. */
static inline int stuck(pool* const P) { const uint64_t at = __atomic_load_n(&P->woke_at, __ATOMIC_ACQUIRE), now = tsc(); return now > at && now - at >= s_stuck_ticks; }
/* The game starts one job after the other and the thread it woke is still on its way. Another one now, or leave that to the first? By now
 * they are work for longer than a thread takes to get here and four such calls take: another one. (Where a call costs its caller 1 us that is
 * after some five short jobs, where it costs 50 us, on few cores that all have work, hardly ever.) */
static int a_burst(pool* const P, int wid, uint32_t v)
{
    if (wid < 0 || INSIDE(word(P, (uint32_t)wid)) + ONWAY(v) >= P->wl[wid].maxc) return 0;
    const uint64_t n = __atomic_add_fetch(&P->held, 1, __ATOMIC_RELAXED);
    return n * __atomic_load_n(&P->mean, __ATOMIC_RELAXED) >= __atomic_load_n(&P->lat, __ATOMIC_RELAXED) + 4ull * __atomic_load_n(&P->cost, __ATOMIC_RELAXED);
}
static void average(volatile uint32_t* to, uint64_t d, uint32_t n)
{
    const uint32_t was = __atomic_load_n(to, __ATOMIC_RELAXED);
    if (d > s_lat_most) d = s_lat_most;
    __atomic_store_n(to, (uint32_t)(was + d / n - was / n), __ATOMIC_RELAXED);
}
/* Another thread is worth its wake-up when this one, alone, would start the last job later than this: the other one has to get here first,
 * and halves what is left then, which must be more than the call costs. */
static inline uint64_t worth_a_wake(pool* const P) { return (uint64_t)__atomic_load_n(&P->lat, __ATOMIC_RELAXED) + 2ull * __atomic_load_n(&P->cost, __ATOMIC_RELAXED); }
/* PS3_NATIVE_JOBS_WAKE=2. The game has started a job and all sleep, or work elsewhere. Nobody is woken as long as what lies there takes less
 * time than a wake-up, or if the game is about to wait for it: it has done so after nearly all of the last ones in this workload, and
 * runs them itself then (help). Only PC code: a translated job is not run by a thread of the game.
 * Nothing is left lying: the first of these wakes somebody when it finds the time over, or enough work:
 *   the next job the game starts, any call of the game into a library (wws_dispatch_import), its wait (wait_hook, still_busy), a job
 *   thread that is through with something, and the first thread of the pool, which looks every WATCH_MS when it sleeps. */
static thr* s_guest;
static int put_off(pool* const P, uint32_t wid)
{
    const thr* const g = __atomic_load_n(&s_guest, __ATOMIC_ACQUIRE);
    if (!g || g->in != P || __atomic_load_n(&P->translated[wid], __ATOMIC_RELAXED)) return 0;
    const uint64_t now = tsc(), o = __atomic_load_n(&P->owed, __ATOMIC_RELAXED), worth = worth_a_wake(P);
    const uint64_t sum = __atomic_add_fetch(&P->owed_work, __atomic_load_n(&P->takes[wid], __ATOMIC_RELAXED), __ATOMIC_RELAXED);
    const int waits = __atomic_load_n(&P->waited[wid], __ATOMIC_RELAXED) >= 6;
    if ((OWED_WIDS(o) && owed_time(now) >= OWED_AT(o)) || sum >= (waits ? 8 * worth : worth)) return 0;
    owe(P, wid, now + (waits ? s_wait_ticks : worth), 1);
    return 1;
}
/* Something to do was published before this call: `n` more threads are wanted for it (WAKE_ALL: every sleeper, because not every
 * thread may do it). A thread that looks sees P->seq. wid: the workload, if a thread in there may do as well; -1 = no. */
#define WAKE_ALL 0xFFu
static void wake(pool* const P, uint32_t n, int why, int wid)
{
    if (PS3_FC_ON()) __atomic_store_n(&g_ps3_fc.work, ps3_fc_stamp(), __ATOMIC_RELEASE);
    WWS_HERE();
    __atomic_add_fetch(&P->seq, 1, __ATOMIC_SEQ_CST);
    WWS_HERE();
    uint32_t v = __atomic_load_n(&P->idle, __ATOMIC_SEQ_CST), k;
    WWS_HERE();
    const int first = n != WAKE_ALL && why != WK_WAIT;         /* (WK_WAIT: call_more has counted who comes) */
    for (int asked = 0;;) {
        if (first && LOOKING(v)) { count(&P->n_saved[SV_LOOKING]); return; }
        if (first && (s_lean || s_fewer) && ONWAY(v) && !(ASLEEP(v) && (stuck(P) || (why == WK_GAME && a_burst(P, wid, v))))) { count(&P->n_saved[SV_ONWAY]); return; }
        if (!ASLEEP(v)) { count(&P->n_saved[SV_BUSY]); return; }          /* all work, or come */
        if (wid >= 0 && !asked) {
            asked = 1;
            if (soon_free(P, (uint32_t)wid)) { count(&P->n_saved[SV_SOON]); return; }
            if (s_put_off && why == WK_GAME && !ONWAY(v) && put_off(P, (uint32_t)wid)) { count(&P->n_saved[SV_PUT_OFF]); return; }
        }
        k = ASLEEP(v) < n ? ASLEEP(v) : n;
        if (__atomic_compare_exchange_n(&P->idle, &v, v - k * ONE_ASLEEP + k * ONE_ONWAY, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) break;
    }
    const uint64_t t0 = tsc();
    const uint32_t called = k;
    __atomic_store_n(&P->woke_at, t0, __ATOMIC_RELEASE);
    __atomic_store_n(&P->held, 0, __ATOMIC_RELAXED);
    if (__atomic_load_n(&P->owed, __ATOMIC_RELAXED)) __atomic_store_n(&P->owed, 0, __ATOMIC_RELAXED);
    if (s_put_off) __atomic_store_n(&P->owed_work, 0, __ATOMIC_RELAXED);
    __atomic_add_fetch(&P->n_wake[n == WAKE_ALL ? WK_ALL : why], k, __ATOMIC_RELAXED);
    pc_stat_add(s_nWoken, k);
    if (PS3_FC_ON()) __atomic_store_n(&g_ps3_fc.bell, ps3_fc_stamp(), __ATOMIC_RELEASE);
    WWS_HERE();
    /* One of them may only be about to sleep, on a number it read after this work was published: then the call reaches nobody, it sleeps
     * all the same, and stays counted as on its way. So the number changes with the call, too. */
    if (s_sure) __atomic_add_fetch(&P->seq, 1, __ATOMIC_SEQ_CST);
    WWS_HERE();
    if (n == WAKE_ALL) WakeByAddressAll((PVOID)&P->seq);
    else while (k--) WakeByAddressSingle((PVOID)&P->seq);
    const uint64_t d = tsc() - t0;
    const int g = !t_pool;
    average(&P->cost, d / called, 8);
    __atomic_add_fetch(&P->called[g], d, __ATOMIC_RELAXED); count(&P->n_called[g]);
    if (d > s_call_long) count(&P->n_long[g]);
    if (g && GetCurrentThreadId() == g_ps3_host_main_tid) {
        __atomic_add_fetch(&P->main_called, d, __ATOMIC_RELAXED); count(&P->main_n);
        if (d > s_call_long) count(&P->main_long);
    }
}
/* The work nobody was woken for: is it time? now: it is, whatever the clock says */
static void pay(pool* const P, int now)
{
    uint64_t o = __atomic_load_n(&P->owed, __ATOMIC_RELAXED);
    if (!o || (!now && owed_time(tsc()) < OWED_AT(o)) || !__atomic_compare_exchange_n(&P->owed, &o, 0, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED)) return;
    wake(P, 1, WK_OWED, -1);
}
/* The thread looks for a job from here on: work that is published now needs nobody else. What it reads after this is new enough. */
static void look_on(pool* const P, thr* t)
{
    if (s_lean && !t->looking) { t->looking = 1; __atomic_add_fetch(&P->idle, ONE_LOOKING, __ATOMIC_SEQ_CST); }
    t->seen = __atomic_load_n(&P->seq, __ATOMIC_SEQ_CST);
}
static void score(pool* const P, uint32_t wid, int hit)
{
    const int s = __atomic_load_n(&P->pays[wid], __ATOMIC_RELAXED), to = hit ? (s > 9 ? 12 : s + 3) : s ? s - 1 : 0;
    if (to != s) __atomic_store_n(&P->pays[wid], (uint8_t)to, __ATOMIC_RELAXED);
}
/* It has a job, and no longer looks: whoever publishes work now has to wake somebody. 1 = it was looking */
static int look_off(pool* const P, thr* t)
{
    if (t->spun_for) { score(P, (uint32_t)t->spun_for - 1, 1); t->spun_for = 0; }
    if (t->net && t->seen != t->net_seen) t->net = 0;
    if (t->net) {
        t->net = 0;
        count(&P->n_late);
        if (__atomic_load_n(&P->n_late, __ATOMIC_RELAXED) <= 4)
            fprintf(stderr, "[jobs] thread %u found work that nobody had woken it for (PS3_NATIVE_JOBS_WAKE=0 = the old way)\n", t->idx);
    }
    if (!t->looking) return 0;
    t->looking = 0;
    __atomic_sub_fetch(&P->idle, ONE_LOOKING, __ATOMIC_SEQ_CST);
    return 1;
}
/* Nothing to do. Wait awake if that is worth it here, then sleep until somebody publishes work.
 *
 * pays: after each workload, 3 up when work came within the time a thread waits awake, 1 down when it did not, 0 to 12. From 3 on it
 * waits: that is, where at least one wait in four ends with work. (A wait in vain costs 100 us of one core; one that is not made costs
 * the game's thread a call into the system and the job some 50 us.) A thread that slept at once learns the same from when it was woken. */
static void idle_wait(pool* const P, thr* t)
{
    const uint32_t seen = t->seen, after = t->last >= 0 ? (uint32_t)t->last : 0;
    if (t->spun_for) { score(P, (uint32_t)t->spun_for - 1, 0); t->spun_for = 0; }       /* it saw something, and others were faster */
    if (t->rung) { t->rung = 0; count(&P->n_vain); }
    t->net = 0;
    const uint64_t from = tsc();
    const int watch = s_put_off && t == P->thr[0], worth = !t->watched && (!s_lean || __atomic_load_n(&P->pays[after], __ATOMIC_RELAXED) >= 3);
    const int was_watch = t->watched;
    t->watched = 0;
    long others = __atomic_load_n(&P->spinners, __ATOMIC_SEQ_CST);
    const int first = others < P->spin_max;
    if (worth) while (others < P->spin_max && !__atomic_compare_exchange_n(&P->spinners, &others, others + 1, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {}
    ps3_fc_begin_awake(PS3_FC_JOBS, 1);
    if (worth && others < P->spin_max) {
        if (!s_lean) __atomic_add_fetch(&P->idle, ONE_LOOKING, __ATOMIC_SEQ_CST);
        const uint64_t end = from + s_spin_ticks;
        for (unsigned n = 1; __atomic_load_n(&P->seq, __ATOMIC_SEQ_CST) == seen; n++) {
            CPU_PAUSE();
            if (!(n & 15) && tsc() >= end) break;
        }
        __atomic_sub_fetch(&P->spinners, 1, __ATOMIC_SEQ_CST);
        if (!s_lean) __atomic_sub_fetch(&P->idle, ONE_LOOKING, __ATOMIC_SEQ_CST);
        const uint64_t d = tsc() - from;
        t->spins++; t->spun += d;
        pc_stat_add(s_usAwake, (uint64_t)((double)d / s_tsc_us));
        if (__atomic_load_n(&P->seq, __ATOMIC_SEQ_CST) != seen) {
            const double us = (double)d / s_tsc_us;
            int k = 0;
            while (k < AWAKE_STEPS - 1 && us > s_awake_us[k]) k++;
            t->awake_n[k]++; t->awake_t[k] += d;
            if (PS3_FC_ON()) ps3_fc_end_(g_ps3_fc.work);
            if (s_lean) t->spun_for = 1 + (int)after;
            return;
        }
        t->spins_vain++; t->spun_vain += d;
        if (s_lean) score(P, after, 0);
    } else if (first && !worth && !was_watch) t->unspun++;
    if (__atomic_load_n(&P->seq, __ATOMIC_SEQ_CST) != seen) { if (PS3_FC_ON()) ps3_fc_end_(g_ps3_fc.work); return; }
    WWS_HERE();
    __atomic_add_fetch(&P->idle, t->looking ? ONE_ASLEEP - ONE_LOOKING : ONE_ASLEEP, __ATOMIC_SEQ_CST);      /* (one step: never neither) */
    BOOL rung = 1;
    int slept = 0;
    WWS_HERE();
    if (__atomic_load_n(&P->seq, __ATOMIC_SEQ_CST) == seen) {
        uint32_t was = seen;
        t->sleeps++;
        slept = 1;
        ps3_fc_sleeps();
        WWS_HERE();
        rung = WaitOnAddress((volatile VOID*)&P->seq, &was, sizeof was, P->mixed ? 1 : watch ? WATCH_MS : NET_MS);
    }
    if (PS3_FC_ON()) ps3_fc_end_(slept && rung ? g_ps3_fc.bell : g_ps3_fc.work);
    WWS_HERE();
    const uint32_t up = t->looking ? ONE_LOOKING : 0;
    uint32_t v = __atomic_load_n(&P->idle, __ATOMIC_SEQ_CST);
    while (!__atomic_compare_exchange_n(&P->idle, &v, v - (ONWAY(v) ? ONE_ONWAY : ONE_ASLEEP) + up, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {}
    if (!slept) return;
    if (!rung && watch) {                              /* it only looks: is there something nobody has been woken for? */
        const uint64_t o = __atomic_load_n(&P->owed, __ATOMIC_SEQ_CST);
        if (!o) t->watched = 1;
        else { count(&P->n_wake[WK_WATCH]); return; }
    }
    if (!rung && !P->mixed && s_lean && !watch && __atomic_load_n(&P->seq, __ATOMIC_SEQ_CST) == seen) { t->net = 1; t->net_seen = seen; }
    if (!rung || !ONWAY(v)) return;
    t->rung = 1; count(&P->n_came);
    const uint64_t at = __atomic_load_n(&P->woke_at, __ATOMIC_ACQUIRE), now = tsc();
    if (now > at) {                                    /* how long does it take to be there? */
        average(&P->lat, now - at > s_lat_least ? now - at : s_lat_least, 8);
    }
    if (first && !worth && !was_watch && at > from) score(P, after, at - from <= s_spin_ticks);
}

/* ---- the SPURS instance's own words of a workload -------------------------------------------- */
typedef struct { uint32_t wid, ready, maxc; int ok; } inst_arg;
/* take: only an idle workload, with nothing asked for and no SPU in it or on its way */
static int inst_take_fn(uint8_t* L, void* av)
{
    inst_arg* a = (inst_arg*)av;
    a->maxc = L[SPURS_WKL_MAXCONT + a->wid] & 15u;
    a->ok = a->maxc && !L[SPURS_WKL_READY1 + a->wid] && !(L[SPURS_WKL_CURCONT + a->wid] & 15u) &&
            !(L[SPURS_WKL_PENDCONT + a->wid] & 15u);
    if (a->ok) L[SPURS_WKL_MAXCONT + a->wid] &= 0xF0u;
    return a->ok;
}
static int inst_give_fn(uint8_t* L, void* av)
{
    const inst_arg* a = (const inst_arg*)av;
    L[SPURS_WKL_MAXCONT + a->wid] = (uint8_t)((L[SPURS_WKL_MAXCONT + a->wid] & 0xF0u) | a->maxc);
    L[SPURS_WKL_READY1 + a->wid] = (uint8_t)a->ready;
    return 1;
}
static void inst_give(pool* const P, uint32_t wid, uint32_t ready)
{
    inst_arg a = { wid, ready, P->wl[wid].maxc, 0 };
    wws_line_try(P->spurs, inst_give_fn, &a);
}
static int inst_ready_fn(uint8_t* L, void* av)
{
    const inst_arg* a = (const inst_arg*)av;
    L[SPURS_WKL_READY1 + a->wid] = (uint8_t)a->ready;
    return 1;
}
static int inst_unready_fn(uint8_t* L, void* av)
{
    inst_arg* a = (inst_arg*)av;
    a->ready = L[SPURS_WKL_READY1 + a->wid];
    if (!a->ready) return 0;
    L[SPURS_WKL_READY1 + a->wid] = 0;
    return 1;
}

/* ---- a new workload: is it a job manager, and is it as expected? ------------------------------- */
static void pool_start(pool* const P);
static int s_image_ok = -1;
static int image_ok(void)       /* the policy module in memory is the build this file was read from */
{
    if (s_image_ok < 0) {
        uint64_t h = 0xCBF29CE484222325ull;
        for (uint32_t i = 0; i < WWS_PM_SIZE; i++) h = (h ^ vm_base[WWS_PM_EA + i]) * 0x100000001B3ull;
        s_image_ok = g_wws_pm.fnv && h == g_wws_pm.fnv;
        if (!s_image_ok)
            fprintf(stderr, "[jobs] the job manager's SPU program at %08X is not the known one (%016llX, known %016llX): "
                    "SPURS runs the jobs\n", WWS_PM_EA, (unsigned long long)h, (unsigned long long)g_wws_pm.fnv);
    }
    return s_image_ok;
}
static inline uint32_t info_ea(uint32_t spurs, uint32_t wid) { return spurs + SPURS_WKL_INFO1 + SPURS_WKL_INFO_SZ * wid; }
static int is_manager(uint32_t spurs, uint32_t wid)
{
    const uint32_t i = info_ea(spurs, wid);
    return !G32(i) && G32(i + 4) == WWS_PM_EA;
}
/* s_lock held, the state is W_NEW. Returns the state it has now. */
static uint32_t look_at(pool* const P, uint32_t wid)
{
    wl* w = &P->wl[wid];
    if (!(G32(P->spurs + SPURS_WKL_ENABLED) & (0x80000000u >> wid)) || G8(P->spurs + SPURS_WKL_STATE1 + wid) != WKL_STATE_RUNNABLE)
        return W_NEW;                                  /* the library answers with its error */
    const char* why = NULL;
    const uint32_t ctrl = G32(info_ea(P->spurs, wid) + 12);
    if (!is_manager(P->spurs, wid)) {
        __atomic_store_n(&P->word[wid], PACK(W_SPURS, 0, 0), __ATOMIC_SEQ_CST);   /* a taskset or another module: never ours */
        w->why = "another policy module";
        __atomic_add_fetch(&P->n_foreign, 1, __ATOMIC_RELAXED);
        fprintf(stderr, "[jobs] workload %u: another policy module (%08X), SPURS runs it\n", wid, G32(info_ea(P->spurs, wid) + 4));
        return W_SPURS;
    }
    if (!image_ok()) why = "unknown build of the job manager";
    else if (!ctrl || (ctrl & 127) || G32(ctrl) != WWS_PM_EA || G32(ctrl + 4) != WWS_PM_SIZE || G32(ctrl + 8) > 3)
        why = "the control line is not a job manager's";
    if (!why) {
        w->uneven = 0;
        uint32_t any = 0;
        for (uint32_t k = 0; k < P->nspus; k++) {
            if (G8(info_ea(P->spurs, wid) + 0x18 + k)) any = 1; else w->uneven = 1;
        }
        inst_arg a = { wid, 0, 0, 0 };
        if (!any) why = "no SPU may run it";
        else if (!wws_line_try(P->spurs, inst_take_fn, &a)) why = "SPURS has already started it";
        else w->maxc = a.maxc;
    }
    w->ctrl = ctrl;
    w->why = why;
    if (why) {
        __atomic_add_fetch(&P->n_handed, 1, __ATOMIC_RELAXED);
        P->mixed = 1;
        __atomic_store_n(&P->word[wid], PACK(W_SPURS, 0, 0), __ATOMIC_SEQ_CST);
        wake(P, WAKE_ALL, WK_ALL, -1);                    /* sleepers look at the instance from now on (guest_kicks) */
        fprintf(stderr, "[jobs] workload %u (manager %08X) stays with SPURS: %s\n", wid, ctrl, why);
        return W_SPURS;
    }
    spu_coh_reserve(NULL, ctrl);      /* the PPU's plain stores to this line take its lock from now on */
    pool_start(P);
    __atomic_store_n(&P->word[wid], PACK(W_NATIVE, 0, 0), __ATOMIC_SEQ_CST);
    fprintf(stderr, "[jobs] workload %u: job manager %08X, up to %u threads, priorities %02X %02X %02X %02X %02X %02X: native\n",
            wid, ctrl, w->maxc, G8(info_ea(P->spurs, wid) + 0x18), G8(info_ea(P->spurs, wid) + 0x19), G8(info_ea(P->spurs, wid) + 0x1A),
            G8(info_ea(P->spurs, wid) + 0x1B), G8(info_ea(P->spurs, wid) + 0x1C), G8(info_ea(P->spurs, wid) + 0x1D));
    return W_NATIVE;
}

/* Is there nothing to take in the active list? The game asks for as many SPUs as the workload may have for every entry it
 * adds, so with one entry all threads used to go in, and all but one came out with nothing. A thread that sees nothing
 * stays out if another one is inside: that one looks again before it leaves. Nothing is missed: the game adds the entry
 * first and stores the count then, which changes P->seq, and the caller read P->seq before this look. */
static int nothing_there(const wl* w)
{
    const uint8_t* const L = vm_base + w->ctrl;
    const uint32_t s = P32(L + 8);
    if (s > 3) return 0;
    const uint64_t e = P64(vm_base + P32(L + 0x30 + 4 * s) + 8 * P16(L + 0x42 + 16 * s));
    const uint32_t type = (uint32_t)(e >> 32) & 0xFFFFu;
    return !type || (type == 2 && G16((uint32_t)e));          /* the end, or a barrier that is still closed */
}
/* the policy module's ReadyCountSwap(wid, 0) and ReadyCountCompareAndSwap(wid, 0, was) of its claim */
static uint32_t ready_take(pool* const P, uint32_t wid)
{
    return READY(__atomic_fetch_and(&P->word[wid], ~0xFFu, __ATOMIC_SEQ_CST));
}
static void ready_put_back(pool* const P, uint32_t wid, uint32_t was)
{
    uint32_t v = word(P, wid);
    while (!READY(v)) if (word_cas(P, wid, &v, v | was)) {
        /* whoever looked while the count was 0 looks again; if nobody does, the caller sees to it (pass_on) */
        if (s_lean) __atomic_add_fetch(&P->seq, 1, __ATOMIC_SEQ_CST);
        else wake(P, 1, WK_AWAY, -1);
        return;
    }
}
/* a thread of the game sleeps until the workload is empty */
static void tell_askers(pool* const P, uint32_t wid)
{
    if (!__atomic_load_n(&P->askers, __ATOMIC_SEQ_CST)) return;
    count(&P->n_ask_wake);
    WakeByAddressAll((PVOID)&P->word[wid]);
}
/* Nothing is there: take the count back, as the thread would that came for it. 0 = there is something after all */
static int clear_ready(pool* const P, uint32_t wid)
{
    const wl* const w = &P->wl[wid];
    if (!nothing_there(w)) return 0;
    const uint32_t was = ready_take(P, wid);
    if (!nothing_there(w)) { if (was) ready_put_back(P, wid, was); return 0; }
    if (was) count(&P->n_saved[SV_CLEARED]);
    if (!(word(P, wid) & 0xFFFFu)) tell_askers(P, wid);
    return 1;
}
/* workload wid wants `count` SPUs. why: WK_GAME, or WK_CELL when a thread of this pool opened a cell and looks for work next.
 * 1 = kept here; 0 = it is SPURS's (nothing done) */
static int ready_store(pool* const P, uint32_t wid, uint32_t n, int why)
{
    uint32_t v = word(P, wid);
    for (;;) {
        const uint32_t st = STATE(v);
        if (st == W_NEW) {
            AcquireSRWLockExclusive(&s_lock);
            v = word(P, wid);
            const uint32_t now = STATE(v) == W_NEW ? look_at(P, wid) : STATE(v);
            ReleaseSRWLockExclusive(&s_lock);
            if (now == W_NEW) return 0;
            v = word(P, wid);
            continue;
        }
        if (st != W_NATIVE && st != W_LEAVING) return 0;
        if (word_cas(P, wid, &v, (v & ~0xFFu) | n)) break;
    }
    if (!n || STATE(v) != W_NATIVE) return 1;
    if (P->wl[wid].uneven) wake(P, WAKE_ALL, why, -1);
    else if (!s_lean) wake(P, 1, why, s_fewer ? (int)wid : -1);
    else if (clear_ready(P, wid)) {}
    else if (why == WK_CELL) {
        count(&P->n_saved[SV_SELF]);
        __atomic_add_fetch(&P->seq, 1, __ATOMIC_SEQ_CST);
    } else {
        if (s_put_off && why == WK_GAME) {
            const uint64_t now = tsc(), was = __atomic_load_n(&P->gave[wid], __ATOMIC_RELAXED);
            const int k = __atomic_load_n(&P->waited[wid], __ATOMIC_RELAXED);
            if (was && now - was > s_wait_ticks && k) __atomic_store_n(&P->waited[wid], (uint8_t)(k - 1), __ATOMIC_RELAXED);
            __atomic_store_n(&P->gave[wid], now, __ATOMIC_RELAXED);
        }
        wake(P, 1, why, (int)wid);
    }
    return 1;
}
/* A workload of this module that runs at SPURS may open a cell whose workload runs here: the SPU then stores the
 * readyCount in the SPURS instance (where max contention 0 keeps SPURS away from it). Only then (P->mixed) the pool looks
 * there, at least once a millisecond. */
static void guest_kicks(pool* const P)
{
    for (uint32_t wid = 0; wid < WKL; wid++) {
        if (STATE(word(P, wid)) != W_NATIVE || !G8(P->spurs + SPURS_WKL_READY1 + wid)) continue;
        inst_arg a = { wid, 0, 0, 0 };
        if (wws_line_try(P->spurs, inst_unready_fn, &a)) (void)ready_store(P, wid, a.ready, WK_OTHER);
    }
}

/* ---- the choice of a workload: the SPURS kernel's rule ----------------------------------------- */
/* May one more thread go into workload wid? v: its word, in: the threads inside that count. *ready: the SPUs it asks for */
static inline int room_in(pool* const P, uint32_t wid, uint32_t v, uint32_t in, uint32_t* ready)
{
    if (STATE(v) != W_NATIVE || !READY(v) || in >= P->wl[wid].maxc) return 0;
    *ready = READY(v) < P->nspus ? READY(v) : P->nspus;
    uint32_t idle = G8(P->spurs + SPURS_WKL_IDLE2 + wid);
    if (idle > P->nspus) idle = P->nspus;
    return *ready + idle > in;
}
/* cur = the workload the thread is in (it is not counted there), -1 = none. *others: more than one has work. */
static int best(pool* const P, thr* t, int cur, int* others, int* barred)
{
    int b = -1, n = 0;
    uint32_t bw = 0;
    *barred = 0;
    for (uint32_t wid = 0; wid < WKL; wid++) {
        const uint32_t v = __atomic_load_n(&P->word[wid], __ATOMIC_SEQ_CST);
        const uint32_t in = INSIDE(v) - ((int)wid == cur);
        uint32_t ready;
        if (!room_in(P, wid, v, in, &ready)) continue;
        if (in && s_look_first && nothing_there(&P->wl[wid])) { t->passed++; continue; }
        if (!in && s_lean && (int)wid != cur && clear_ready(P, wid)) continue;
        const uint32_t prio = G8(info_ea(P->spurs, wid) + 0x18 + t->num);
        if (!prio) { *barred = 1; continue; }
        const uint32_t minc = G8(P->spurs + SPURS_WKL_MINCONT + wid) & 15u;
        const uint32_t weight = (ready > in ? 0x8000u : 0) | (((16u - (prio & 15u)) & 0x7Fu) << 8) |
                                ((int)wid == t->last ? 0x80u : 0) | (in && minc > in ? 0x40u : 0) | (((8u - in) & 15u) << 2) | 1u;
        n++;
        if (weight > bw) { bw = weight; b = (int)wid; }
    }
    *others = n > 1;
    return b;
}
/* is there work for one more thread in another workload than cur? */
static int other_work(pool* const P, uint32_t cur, int* wid_uneven)
{
    for (uint32_t wid = 0; wid < WKL; wid++) {
        const uint32_t v = __atomic_load_n(&P->word[wid], __ATOMIC_SEQ_CST);
        uint32_t ready;
        if (wid == cur || !room_in(P, wid, v, INSIDE(v), &ready) || nothing_there(&P->wl[wid])) continue;
        *wid_uneven = P->wl[wid].uneven != 0;
        return 1;
    }
    return 0;
}
/* a workload has work, but not for this thread's SPU number: take a number nobody has that may (then best() finds it) */
static int renumber(pool* const P, thr* t)
{
    for (uint32_t wid = 0; wid < WKL; wid++) {
        const uint32_t v = word(P, wid);
        if (STATE(v) != W_NATIVE || !READY(v) || INSIDE(v) >= P->wl[wid].maxc || READY(v) <= INSIDE(v) ||
            G8(info_ea(P->spurs, wid) + 0x18 + t->num)) continue;
        for (uint32_t k = 0; k < P->nspus; k++) {
            uint32_t f = __atomic_load_n(&P->free_num, __ATOMIC_SEQ_CST);
            if (!(f & (1u << k)) || !G8(info_ea(P->spurs, wid) + 0x18 + k)) continue;
            if (!__atomic_compare_exchange_n(&P->free_num, &f, (f & ~(1u << k)) | (1u << t->num), 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
                return 1;                              /* somebody else changed it: look again */
            t->num = k;
            return 1;
        }
    }
    return 0;
}
static int enter(pool* const P, thr* t)
{
    for (;;) {
        int others, barred;
        const int wid = best(P, t, -1, &others, &barred);
        if (wid < 0) {
            if (barred && renumber(P, t)) continue;
            return -1;
        }
        uint32_t v = word(P, (uint32_t)wid);
        if (STATE(v) != W_NATIVE || !READY(v) || INSIDE(v) >= P->wl[wid].maxc) continue;
        if (!word_cas(P, (uint32_t)wid, &v, v + 0x100u)) continue;
        t->last = wid;
        t->enters++;
        if (others && !s_lean) wake(P, 1, WK_OTHER, -1);
        return wid;
    }
}
/* away: it leaves for a more urgent workload although this one may have work: somebody else should come. (It looks next itself and
 * then sees to that in pass_on; whoever stayed out because the workload was full looks again.) */
static void leave(pool* const P, uint32_t wid, int away)
{
    uint32_t v = word(P, wid);
    for (;;) {
        if (STATE(v) == W_LEAVING && INSIDE(v) == 1) {     /* the last one: SPURS takes over with the count as it is now */
            inst_give(P, wid, READY(v));
            if (!word_cas(P, wid, &v, PACK(W_SPURS, 0, 0))) continue;   /* the game stored another count: that one, then */
            fprintf(stderr, "[jobs] workload %u (manager %08X) now runs at SPURS\n", wid, P->wl[wid].ctrl);
            return;
        }
        if (word_cas(P, wid, &v, v - 0x100u)) break;
    }
    /* the game asks until nobody is in it and nobody wanted: only then the answer is another one */
    if (!s_lean || !((v - 0x100u) & 0xFFFFu) || STATE(v) != W_NATIVE) tell_askers(P, wid);
    if (!away || !READY(v)) return;
    if (s_lean) __atomic_add_fetch(&P->seq, 1, __ATOMIC_SEQ_CST);
    else wake(P, P->wl[wid].uneven ? WAKE_ALL : 1, WK_AWAY, -1);
}
static void hand_back(pool* const P, uint32_t wid, const char* why, uint32_t desc)
{
    uint32_t v = word(P, wid);
    while (STATE(v) == W_NATIVE)
        if (word_cas(P, wid, &v, (v & 0xFFFFu) | (W_LEAVING << 16))) {
            P->wl[wid].why = why;
            __atomic_add_fetch(&P->n_handed, 1, __ATOMIC_RELAXED);
            P->mixed = 1;
            fprintf(stderr, "[jobs] workload %u (manager %08X) handed back to SPURS: %s (descriptor %08X)\n",
                    wid, P->wl[wid].ctrl, why, desc);
            fflush(stderr);
            wake(P, WAKE_ALL, WK_ALL, -1);                /* sleepers look at the instance from now on (guest_kicks) */
            return;
        }
}

/* ---- a job's descriptor, before its entry is claimed ------------------------------------------- */
/* the job module at `ea` (its first 16 bytes name it), 0 = unknown */
static int code_module(thr* t, uint32_t ea)
{
    uint64_t a, b;
    memcpy(&a, vm_base + ea, 8); memcpy(&b, vm_base + ea + 8, 8);
    const uint32_t k = (ea >> 7) & 15;
    if (t->code[k].ea == ea && t->code[k].a == a && t->code[k].b == b) return t->code[k].module;
    const int m = spu_overlay_match_sig(vm_base + ea);
    t->code[k].ea = ea; t->code[k].a = a; t->code[k].b = b; t->code[k].module = m;
    return m;
}
/* The entry's descriptor: which module, is there PC code for it, how long will it take; bad: something in it is not known */
static void look_desc(thr* t, look_t* q)
{
    const uint32_t lo = (uint32_t)q->e, len = (uint32_t)(q->e >> 48) & 511;
    q->module = 0; q->direct = 0; q->est = 0;
    if (!len || !lo || (lo & 15)) { q->bad = "a list entry of unknown form"; return; }
    const uint8_t* const d = vm_base + lo;
    const wws_shape* const s = wws_shape_of(&t->shapes, d, len);
    if ((q->bad = s->bad) != NULL) return;
    const int m = code_module(t, wws_shape_code(s, d));
    if (m < 200 || m > 255) { q->bad = "the job's code is no known job module"; return; }
    int check = 0;
    q->module = m;
    q->direct = !s->not_direct && wws_njob_direct(m, &check) && !check;
    q->est = t->est[m] ? t->est[m] : (uint32_t)s_long_ticks;       /* not met yet: nobody waits for it to end soon */
}

/* ---- claim and retire ------------------------------------------------------------------------- */
enum { CL_NONE, CL_JOB, CL_LOOK, CL_BAD };
/* Look at the next entries without the lock: the claim takes only what was looked at. One job is always looked at, more of them until
 * they take as long as there is a use for: until another thread is worth its wake-up if one sleeps, else what one claim may hold. */
static void look(pool* const P, thr* t, const wl* w, claim_t* a)
{
    const uint8_t* const L = vm_base + w->ctrl;
    const uint32_t s = P32(L + 8), had = a->n_ahead;
    look_t* const q = a->ahead;
    a->n_ahead = 0; a->take = 0; a->beyond = 0; a->alone = 0;
    if (s > 3) return;
    uint32_t at = P32(L + 0x30 + 4 * s) + 8 * P16(L + 0x42 + 16 * s), kept = 0;
    uint64_t e = P64(vm_base + at);
    for (int k = 0; k < 16; k++, at += 8, e = P64(vm_base + at)) {       /* the claim passes open barriers and empty entries */
        const uint32_t type = (uint32_t)(e >> 32) & 0xFFFFu;
        if (type != 3 && !(type == 2 && !G16((uint32_t)e))) break;
    }
    if (had && at >= q[0].ea && (at - q[0].ea) / 8 < had) {       /* looked at before the last claim */
        const uint32_t gone = (at - q[0].ea) / 8;
        kept = had - gone;
        if (gone) memmove(q, q + gone, kept * sizeof *q);
    }
    const uint32_t v = __atomic_load_n(&P->idle, __ATOMIC_RELAXED);
    const uint64_t need = !s_lean ? 1 : a->below ? 3 * worth_a_wake(P) : ASLEEP(v) && !ONWAY(v) && LOOKING(v) <= (uint32_t)t->looking ? worth_a_wake(P) : s_batch_ticks;
    uint64_t sum = 0, before = 0;
    uint32_t n = 0;
    while (n < AHEAD && sum < need && ((uint32_t)(e >> 32) & 0xFFFFu) == 1) {
        if (n >= kept || q[n].e != e || q[n].ea != at) { q[n].e = e; q[n].ea = at; look_desc(t, &q[n]); }
        n++;
        at += 8; e = P64(vm_base + at);
        if (q[n - 1].bad) break;
        before = sum; sum += q[n - 1].est;
    }
    a->n_ahead = n;
    if (!n) return;
    const uint32_t type = (uint32_t)(e >> 32) & 0xFFFFu;
    if (type && !(type == 2 && G16((uint32_t)e))) a->beyond = type == 1 && (P32(vm_base + at + 8) & 0xFFFFu) == 1 ? 2 : 1;
    a->alone = a->beyond ? sum : before;
    if (a->beyond == 2 && a->alone < need && !q[n - 1].bad)       /* a long list of short jobs: the rest is taken to be like these */
        for (uint32_t k = 0; k < 64 && a->alone < need && ((uint32_t)(e >> 32) & 0xFFFFu) == 1; k++) {
            a->alone += sum / n;
            at += 8; e = P64(vm_base + at);
        }
    uint64_t together = 0;
    uint32_t k = 0;
    while (k < n && k < a->max && !q[k].bad && (together += q[k].est) <= s_batch_ticks) k++;
    a->take = k ? k : 1;
}
typedef struct { claim_t* a; int res; } claim_arg;
/* On the control line, its lock held. The order of the two stores of a claim matters to the game's plain reads: it reads
 * c first and then P[] (0x41CF98), so P goes in before c. Several jobs at once: P is the first of them, and goes up with each that
 * is done (step). */
static int claim_fn(uint8_t* L, void* av)
{
    claim_arg* const q = (claim_arg*)av;
    claim_t* const a = q->a;
    int changed = 0;
    if (a->retire >= 0) {
        S16(L + 0x44 + 16 * a->retire + 2 * a->num, 0xFFFF);
        a->retire = -1;
        changed = 1;
    }
    q->res = CL_LOOK;                                  /* after 256 entries without a job: let go of the line, come again */
    for (int n = 0; n < 256; n++) {
        const uint32_t s = P32(L + 8);
        if (s > 3) { a->bad = "the active list is not 0..3"; q->res = CL_BAD; break; }
        uint8_t* const quad = L + 0x40 + 16 * s;
        const uint32_t hc = P32(quad), c = hc & 0xFFFFu, h0 = hc >> 16;
        if (a->below && (a->row != 0x40 + 16 * s || c >= a->below)) { q->res = CL_NONE; break; }
        const uint32_t ea = P32(L + 0x30 + 4 * s) + 8 * c;
        const uint64_t e = P64(vm_base + ea);
        const uint32_t type = (uint32_t)(e >> 32) & 0xFFFFu, lo = (uint32_t)e;
        if (!type) { q->res = CL_NONE; break; }
        if (type == 1) {
            if (!a->n_ahead || a->ahead[0].e != e || a->ahead[0].ea != ea) { q->res = CL_LOOK; break; }
            if (a->ahead[0].bad) { a->bad = a->ahead[0].bad; a->lo = lo; q->res = CL_BAD; break; }
            uint32_t k = 1;
            while (k < a->take && c + k < 0xFFF0u && P64(vm_base + ea + 8 * k) == a->ahead[k].e) k++;
            for (uint32_t i = 0; i < k; i++) {
                const uint64_t pair = P64(vm_base + ((ea + 8 * i) ^ 8u));
                a->job[i].hi = (uint32_t)(a->ahead[i].e >> 32); a->job[i].lo = (uint32_t)a->ahead[i].e;
                a->job[i].pair_hi = (uint32_t)(pair >> 32); a->job[i].pair_lo = (uint32_t)pair;
                a->job[i].module = a->ahead[i].module; a->job[i].direct = a->ahead[i].direct;
            }
            const uint32_t to = (c + k) & 0xFFFFu;
            uint8_t* const p = quad + 4 + 2 * a->num;
            if (c < P16(p)) S16(p, c);
            S32(quad, ((to > h0 ? to : h0) << 16) | to);
            a->slot = s; a->index = c; a->n = k;
            q->res = CL_JOB;
            return 1;
        }
        if (type > 4) { a->bad = "a list entry of unknown type"; a->lo = lo; q->res = CL_BAD; break; }
        if (type == 2 && G16(lo)) { q->res = CL_NONE; break; }   /* a barrier that is still closed */
        const uint32_t to = (c + 1) & 0xFFFFu;
        S32(quad, ((to > h0 ? to : h0) << 16) | to);
        changed = 1;
        if (type == 4) {                               /* the list goes on in another one */
            S32(L + 8, lo);
            S32(L + 12, P32(L + 12) - 1);
        }
    }
    return changed;
}
static int claim(pool* const P, thr* t, const wl* w, claim_t* a)
{
    a->num = t->num; a->bad = NULL; a->lo = 0;
    for (;;) {
        look(P, t, w, a);                              /* the descriptors are checked before the line is taken */
        claim_arg q = { a, CL_NONE };
        wws_line_try(w->ctrl, claim_fn, &q);
        if (q.res == CL_LOOK) continue;
        if (q.res != CL_JOB) return q.res;
        a->work = 0;
        for (uint32_t i = 0; i < a->n; i++) a->work += a->ahead[i].est;
        a->more = a->n_ahead > a->n || a->beyond;
        return CL_JOB;
    }
}
/* job `at` of list `slot` is the lowest one the thread has not finished now; 0xFFFF: none */
typedef struct { uint32_t off, at; } retire_arg;
static int retire_fn(uint8_t* L, void* av) { S16(L + ((const retire_arg*)av)->off, ((const retire_arg*)av)->at); return 1; }
static void done_to(const wl* w, const claim_t* a, uint32_t slot, uint32_t at)
{
    retire_arg r = { 0x44u + 16u * slot + 2u * a->num, at };
    wws_line_try(w->ctrl, retire_fn, &r);
}
static void retire(const wl* w, claim_t* a)
{
    if (a->retire < 0) return;
    done_to(w, a, (uint32_t)a->retire, 0xFFFF);
    a->retire = -1;
}
/* Between two jobs of one claim. Nobody else writes this number, so a plain store does, as long as no thread of the game sleeps on a line:
 * it is woken by the update of the line only. (The store, then the look at the sleepers; the sleeper counts itself in, then looks at
 * the line: one of the two sees the other.) */
static void step(const wl* w, const claim_t* a, uint32_t at)
{
    S16_fence(vm_base + w->ctrl + 0x44u + 16u * a->slot + 2u * a->num, at);
    if (__atomic_load_n(g_spu_line_waiters, __ATOMIC_SEQ_CST)) done_to(w, a, a->slot, at);
}

typedef struct { uint32_t off, was, wid, count; } cell_t;
/* the count goes down by one, whatever other threads do to the word meanwhile */
static void cell_count(uint8_t* p, cell_t* c)
{
    uint32_t was = __atomic_load_n((uint32_t*)(void*)p, __ATOMIC_RELAXED), v;
    do {
        v = __builtin_bswap32(was);
        WWS_HERE();
    } while (!__atomic_compare_exchange_n((uint32_t*)(void*)p, &was, __builtin_bswap32(v - 0x10000u), 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED));
    c->was = v >> 16; c->wid = v >> 8 & 255u; c->count = v & 255u;
}
static int cell_fn(uint8_t* L, void* av)
{
    cell_t* c = (cell_t*)av;
    uint8_t* p = L + c->off;
    if (!(c->off & 3u)) { cell_count(p, c); return 1; }            /* (a thread that did not see the line's mark yet swaps without the lock) */
    c->was = P16(p); c->wid = p[2]; c->count = p[3];
    S16(p, c->was - 1);
    return 1;
}
/* PS3_PC_CELLS (default 1): a cell is counted down with one compare-and-swap of its word (count, workload, SPUs), and its line is not marked
 * as reserved. Marked, it stayed so for good, and these cells lie in the queue of a picture's jobs, beside the words the game stores for
 * every job it hands in: each of those stores then took the line's lock, a full fence and a walk over everybody who may hold a reservation.
 * What the lock was for: no store of the game's may fall between the read and the write of the count. The swap has that by itself: it fails
 * if any of the four bytes has changed, and it writes no others.
 * A line that somebody else has reserved (a translated SPU program, a lwarx of the game's) still goes the long way, which takes that
 * reservation away. Reserved between the look and the swap: whoever reserves marks the line, passes a barrier in every thread and reads
 * it then (coh_mark_line). So either it has read the new count, or the second look here sees the mark. While SPURS runs a workload of this
 * kind itself (mixed) its translated programs count cells down, too: then it is done as before.
 * 0 = as before: the line's lock, and the line is marked. */
static int s_cells = 1;
static int cell_swap(uint32_t ea, cell_t* c)
{
    if ((ea & 3u) || spu_coh_is_reserved(ea)) return 0;
    cell_count(vm_base + ea, c);
    if (__builtin_expect(spu_coh_is_reserved(ea), 0)) {
        const uint64_t m = spu_lockline_mask_ea(ea);
        spu_lockline_lock_mask(m);
        spu_coh_notify_write(ea);
        spu_lockline_unlock_mask(m);
    }
    return 1;
}
/* t: the thread that runs the job and looks for work next; NULL = it does something else, a thread has to be woken */
static void cell_dec(pool* const P, thr* t, uint32_t ea)
{
    cell_t c = { ea & 127u, 0, 0, 0 };
    const int marked = !s_cells || P->mixed;
    if (marked) spu_coh_reserve(NULL, ea);             /* the PPU's own updates of it take the line's lock (once a line) */
    if (marked || !cell_swap(ea, &c)) wws_line_try(ea, cell_fn, &c);
    if (c.was != 1 || (!c.count && !g_wws_pm.dep_kick_zero)) return;
    const uint32_t wid = c.wid & 15u;                  /* open: its workload has work */
    count(&P->n_kick);
    if (s_lean && t) t->opened = 1;
    if (ready_store(P, wid, c.count, s_lean && t ? WK_CELL : WK_GAME)) return;
    inst_arg a = { wid, c.count, 0, 0 };
    wws_line_try(P->spurs, inst_ready_fn, &a);
}

/* ---- a pool thread ----------------------------------------------------------------------------- */
/* A translated job needs a local store. A thread keeps a few, one per job module it ran last, so a module's code stays loaded (as in
 * wws_runner.c, wset_pick). Which one runs a job never changes what the job writes. The first job that needs one makes it. */
static wws_worker* worker_for(thr* t, int module)
{
    int i = -1;
    for (int k = 0; k < s_lscache; k++) if (t->mod[k] == module) { i = k; break; }
    if (i < 0) {
        i = 0;
        for (int k = 1; k < s_lscache; k++) if (t->age[k] < t->age[i]) i = k;
    }
    if (i != t->cur) wws_worker_park(t->w[t->cur]);
    t->cur = i; t->mod[i] = module; t->age[i] = ++t->clock;
    if (!t->w[i]) t->w[i] = wws_worker_create(t->num);
    if (wws_worker_spu_num(t->w[i]) != t->num) wws_worker_set_spu_num(t->w[i], t->num);
    return t->w[i];
}
static volatile int s_mod_now[POOLS * THR_MAX];                /* the module each thread runs, for the hitch catcher */
/* PC code for the job, on the game's memory. 1 = done, 2 = checked: the translated job has run, too; 0 = the translated job has to run */
static int run_direct(thr* t, int module, const wws_job* j, wws_result* r)
{
    int check = 0;
    const wws_nmod* const m = wws_njob_direct(module, &check);
    if (!m) return 0;
    const uint8_t* const d = vm_base + j->desc_ea;
    const wws_shape* const s = wws_shape_of(&t->shapes, d, (j->entry_hi >> 16) & 511);
    if (s->bad || s->not_direct || code_module(t, wws_shape_code(s, d)) != module) return 0;
    wws_njob* const nj = &t->nj;
    wws_shape_fill(s, d, nj);
    nj->module = module; nj->job = j; nj->spu = t->num;
    return wws_njob_run(m, nj, check ? worker_for(t, module) : NULL, r);
}
/* A job that stopped half-way: it was claimed, so it counts as done, and what it would have made is missing (an effect, a draw list).
 * One kind cannot be left out: a job that has opened a cell before and did not get as far as to name it now. Whoever waits behind
 * the cell would wait for ever, and a game that stands still says less than one that ends with a report. PS3_JOB_LEFT_OUT=0: the game
 * ends at the first one (for tests). */
static volatile uint8_t s_opens[256];                          /* modules whose jobs have opened cells */
static volatile uint32_t s_left_out;
static __attribute__((noinline, cold)) void left_out(thr* t, int m, const wws_job* j, wws_result* r)
{
    const char* const e = getenv("PS3_JOB_LEFT_OUT");
    const int ends = (e && *e == '0') || (!r->n_deps && s_opens[m]);
    const uint32_t n = __atomic_add_fetch(&s_left_out, 1, __ATOMIC_RELAXED);
    if (ends || n <= 8 || !(n & (n - 1)))
        fprintf(stderr, "[jobs] %s: manager %08X list %u entry %u (descriptor %08X, module %d) stopped half-way: %s (no. %u)\n", ends ? "FATAL" : "LEFT OUT",
                j->ctrl_ea, j->slot, j->index, j->desc_ea, m, r->why ? r->why : "?", n);
    fflush(stderr);
    if (ends) abort();
    wws_worker_reset(t->w[t->cur]);
}
static void run_job(pool* const P, thr* t, uint32_t wid, const claim_t* a, uint32_t k, wws_result* r)
{
    const uint64_t t0 = tsc(), ft = PS3_FT_ON() ? ps3_ft_now() : 0;
    const int m = a->job[k].module;
    const wws_job j = { P->wl[wid].ctrl, a->slot, a->index + k, a->job[k].hi, a->job[k].lo, a->job[k].pair_hi, a->job[k].pair_lo, wid, P->spurs };
    s_mod_now[t->idx] = m;
    if (PS3_FC_ON()) ps3_fc_job_soon_();
    const int direct = run_direct(t, m, &j, r);
    if (!direct) wws_native_run(worker_for(t, m), &j, r);
    s_mod_now[t->idx] = -1;
    if (PS3_FC_ON()) ps3_fc_job_((uint32_t)m, t0);
    if (ft) ps3_ft_span(PS3_FT_SPU_JOB, t->num, (uint32_t)m, P->wl[wid].ctrl, ft, ps3_ft_now());
    if (!r->ok) left_out(t, m, &j, r);
    else if (r->n_deps && !s_opens[m]) s_opens[m] = 1;
    const uint64_t d = tsc() - t0;
    t->jobs++; t->busy += d;
    t->mod_n[m]++; t->mod_t[m] += d;
    if (direct == 1) { t->pc_n[m]++; t->pc_t[m] += d; }
    /* the longest of late: at once when one takes longer, a sixteenth of the way back when not. The first jobs of a module say little */
    const uint32_t v = d < s_long_ticks ? (uint32_t)d : (uint32_t)s_long_ticks, was = t->est[m];
    t->est[m] = v >= was ? v + 1 : was - (was - v) / 16;
}
/* The jobs of one claim, in the list's order. */
static void run_claim(pool* const P, thr* t, uint32_t wid, claim_t* a, int looks)
{
    const wl* const w = &P->wl[wid];
    __atomic_store_n(&t->in_wid, wid, __ATOMIC_RELAXED);
    __atomic_store_n(&t->until, tsc() + a->work, __ATOMIC_RELEASE);
    for (uint32_t k = 0; k < a->n; k++) {
        const int last = k + 1 == a->n;
        const uint32_t next = last ? 0xFFFFu : a->index + k + 1;
        wws_result res;
        run_job(P, t, wid, a, k, &res);
        if (res.n_deps) {                              /* done first, then its cells: as the module does */
            done_to(w, a, a->slot, next);
            for (uint32_t c = 0; c < res.n_deps; c++) cell_dec(P, last && looks ? t : NULL, res.dep_ea[c]);
        } else if (last) a->retire = (int)a->slot;     /* with its next claim */
        else step(w, a, next);
    }
    t->batched += a->n - 1;
}
/* It has claimed work and is about to do it. Is there more, for another thread? (Whoever published it while this one was looking has
 * woken nobody, and this one has woken nobody for the cells it opened.) */
static void pass_on(pool* const P, thr* t, uint32_t wid, const claim_t* a)
{
    const wl* const w = &P->wl[wid];
    uint32_t x = word(P, wid);
    t->rung = 0;
    if (!s_lean) {                                     /* another entry, and room for another thread */
        if (s_fewer) owed_done(P, wid);
        if (a->more && READY(x) && INSIDE(x) < w->maxc && ASLEEP(__atomic_load_n(&P->idle, __ATOMIC_RELAXED))) wake(P, w->uneven ? WAKE_ALL : 1, WK_MORE, -1);
        return;
    }
    owed_done(P, wid);                                 /* that thread, or another one, has come for it */
    if (s_put_off) {
        const int tr = !a->job[0].direct;
        if (__atomic_load_n(&P->translated[wid], __ATOMIC_RELAXED) != tr) __atomic_store_n(&P->translated[wid], (uint8_t)tr, __ATOMIC_RELAXED);
        if (!__atomic_load_n(&P->owed, __ATOMIC_RELAXED) && __atomic_load_n(&P->owed_work, __ATOMIC_RELAXED)) __atomic_store_n(&P->owed_work, 0, __ATOMIC_RELAXED);
    }
    const int around = look_off(P, t) | t->opened;
    t->opened = 0;
    const uint32_t v = __atomic_load_n(&P->idle, __ATOMIC_SEQ_CST);
    if (!ASLEEP(v) || LOOKING(v) || (ONWAY(v) && !stuck(P))) return;     /* all have work and look when it is done, or one sees it anyway */
    uint32_t ready;
    if (a->more || (around && !nothing_there(w))) {    /* (an entry that came since its look: it would start that after all it has claimed) */
        x = word(P, wid);
        if (room_in(P, wid, x, INSIDE(x), &ready)) {
            if ((a->more ? a->alone : a->work) >= worth_a_wake(P)) {
                wake(P, w->uneven ? WAKE_ALL : a->beyond > 1 && INSIDE(x) + 1 < w->maxc ? 2 : 1, WK_MORE, -1);
                return;
            }
            count(&P->n_saved[SV_SHORT]);
        }
    }
    int uneven = 0;
    if (around && other_work(P, wid, &uneven)) wake(P, uneven ? WAKE_ALL : 1, WK_OTHER, -1);
}
static void serve(pool* const P, thr* t, uint32_t wid)
{
    const wl* const w = &P->wl[wid];
    claim_t a;
    a.retire = -1; a.num = t->num; a.n_ahead = 0; a.row = a.below = 0; a.max = s_lean ? BATCH : 1;
    const uint64_t came = tsc(), before = t->jobs, busy = t->busy;
    uint64_t poll_at = came + s_poll_ticks;
    int away = 0;
    while (STATE(word(P, wid)) == W_NATIVE) {
        int r = claim(P, t, w, &a);
        if (r == CL_NONE) {
            /* the module's handshake: say that nobody is needed, look again, and take it back if there was something.
             * The game adds the entry first and stores the count then, so nothing is missed. */
            look_on(P, t);
            WWS_HERE();
            const uint32_t was = ready_take(P, wid);
            WWS_HERE();
            if (s_lean && nothing_there(w)) break;
            r = claim(P, t, w, &a);
            if (r == CL_NONE) break;
            if (was) ready_put_back(P, wid, was);
        }
        if (r == CL_BAD) { hand_back(P, wid, a.bad, a.lo); break; }
        pass_on(P, t, wid, &a);
        run_claim(P, t, wid, &a, 1);
        if (tsc() >= poll_at) {                        /* the module asks SPURS about every 0x3000 timebase ticks */
            int others, barred;
            if (P->mixed) guest_kicks(P);
            const int b = best(P, t, (int)wid, &others, &barred);
            if (b >= 0 && b != (int)wid) { away = 1; break; }
            poll_at = tsc() + s_poll_ticks;
        }
    }
    retire(w, &a);
    WWS_HERE();
    __atomic_store_n(&t->in_wid, ~0u, __ATOMIC_RELEASE);
    WWS_HERE();
    if (t->jobs == before) { t->empty++; t->in_vain += tsc() - came; }
    else {
        average(&P->mean, (t->busy - busy) / (t->jobs - before), 8);
        if (s_put_off) average(&P->takes[wid], (t->busy - busy) / (t->jobs - before), 8);
    }
    if (away) t->away++;
    leave(P, wid, away);
}
/* ---- a thread of the game that waits for jobs runs some itself ----------------------------------- */
/* PS3_NATIVE_JOBS_HELP=1: those it waits for, 2: any when there is none of them to take, 0: it sleeps (as on the PS3, where the
 * SPUs had cores of their own). Not set: those it waits for, if they are PC code (a translated job brings its local store into this
 * core's cache, and measured nothing was won with it). It takes an SPU number none of the pool's threads has, so there is no help when
 * the pool has as many threads as the instance has SPUs. One job a call; the wait looks at its counters after each (pc_line_wait.c). */
static volatile uint32_t s_guest_in;                           /* a waiting thread has it */
static int s_help, s_help_direct;
/* Whoever starts jobs wakes one thread, and that one the next: so its own work is not held up by the calls. Now it waits for them, and
 * a call costs nothing that matters: is there enough before its entry for more threads than those that come? */
static void call_more(pool* const P, uint32_t wid, const claim_t* a, uint32_t left)
{
    const uint32_t v = __atomic_load_n(&P->idle, __ATOMIC_SEQ_CST), coming = (stuck(P) ? 0 : ONWAY(v)) + LOOKING(v), x = word(P, wid);
    uint32_t ready;
    if (!ASLEEP(v) || coming >= left || !room_in(P, wid, x, INSIDE(x) + coming, &ready) ||
        a->alone < (coming ? coming : 1u) * (uint64_t)__atomic_load_n(&P->lat, __ATOMIC_RELAXED)) return;
    wake(P, P->wl[wid].uneven ? WAKE_ALL : 1, WK_WAIT, -1);
}
static int run_one(pool* const P, uint32_t wid, uint32_t row, uint32_t below)
{
    thr* const t = s_guest;
    const wl* const w = &P->wl[wid];
    uint32_t v = word(P, wid), ready;
    if (!room_in(P, wid, v, INSIDE(v), &ready) || nothing_there(w) || !G8(info_ea(P->spurs, wid) + 0x18 + t->num)) return 0;
    if (below) {                                       /* a look without the lock; claim_fn decides */
        const uint8_t* const L = vm_base + w->ctrl;
        const uint32_t s = P32(L + 8);
        if (s > 3 || row != 0x40 + 16 * s || P16(L + row + 2) >= below) return 0;
    }
    claim_t a;
    a.retire = -1; a.num = t->num; a.n_ahead = 0; a.row = row; a.below = below; a.max = 1;
    if (s_help_direct || s_lean) {
        look(P, t, w, &a);
        const uint32_t c = P16(vm_base + w->ctrl + row + 2);
        if (s_lean && c < below && a.n_ahead) call_more(P, wid, &a, below - c);
        if (s_help_direct && (!a.n_ahead || !a.ahead[0].direct)) return 0;
    }
    if (!word_cas(P, wid, &v, v + 0x100u)) return 0;
    const int r = claim(P, t, w, &a);
    if (r == CL_BAD) hand_back(P, wid, a.bad, a.lo);
    if (r == CL_JOB) {
        pass_on(P, t, wid, &a);
        run_claim(P, t, wid, &a, 0);
    }
    retire(w, &a);
    /* Whoever found the workload full, or trusted the one inside to look again, stayed away: call somebody if there is more and nobody
     * else is in it. (This thread may come again, but only as long as it waits.) If there is nothing, the count goes, too: the game
     * waits for that. */
    leave(P, wid, 0);
    if (STATE(word(P, wid)) == W_NATIVE && !clear_ready(P, wid)) {
        v = word(P, wid);
        if (STATE(v) == W_NATIVE && READY(v) && (!s_lean || !INSIDE(v))) wake(P, w->uneven ? WAKE_ALL : 1, WK_AWAY, -1);
    }
    return r == CL_JOB;
}
static int help(uint32_t row, uint32_t target, int taken)
{
    const uint32_t line = row & ~127u;
    thr* const t = s_guest;
    pool* const P = t->in;
    if (P->mixed || (taken && s_help < 2) || __atomic_load_n(&s_guest_in, __ATOMIC_RELAXED) || __atomic_exchange_n(&s_guest_in, 1u, __ATOMIC_ACQUIRE)) return 0;
    int did = 0;
    if (!taken)
        for (uint32_t wid = 0; wid < WKL && !did; wid++)
            if (P->wl[wid].ctrl == line && STATE(word(P, wid)) == W_NATIVE) { did = run_one(P, wid, row & 127u, target); break; }
    if (!did && s_help >= 2) {
        int others, barred;
        const int wid = best(P, t, -1, &others, &barred);
        if (wid >= 0) did = run_one(P, (uint32_t)wid, 0, 0);
    }
    __atomic_store_n(&s_guest_in, 0u, __ATOMIC_RELEASE);
    return did;
}
/* PS3_PC_WAKES: the game's thread has started its jobs with few calls. Now it waits for them, and a call holds up nothing: are there more
 * jobs before the one it waits for than a single thread should do? One call, and the next one only when that thread is late. */
static void hands(uint32_t row, uint32_t target)
{
    for (int i = 0; i < POOLS; i++) {
        pool* const P = &s_pool[i];
        if (!__atomic_load_n(&P->threads, __ATOMIC_ACQUIRE)) continue;
        const uint32_t v = __atomic_load_n(&P->idle, __ATOMIC_SEQ_CST);
        if (!ASLEEP(v) || LOOKING(v) || (ONWAY(v) && !stuck(P))) continue;
        for (uint32_t wid = 0; wid < WKL; wid++) {
            const wl* const w = &P->wl[wid];
            const uint32_t x = word(P, wid);
            uint32_t ready;
            if (w->ctrl != (row & ~127u) || STATE(x) != W_NATIVE) continue;
            const uint32_t next = G16(row + 2);        /* the next job to be taken */
            if (next < target && room_in(P, wid, x, INSIDE(x), &ready) && !nothing_there(w) &&
                (uint64_t)(target - next) * __atomic_load_n(&P->mean, __ATOMIC_RELAXED) >= worth_a_wake(P))
                wake(P, w->uneven ? WAKE_ALL : 1, WK_WAIT, -1);
            return;
        }
    }
}
/* Called again and again by a thread of the game that waits for jobs (pc_line_wait.c), about every quarter of a microsecond until it
 * sleeps, 10 us or more after it began. A wake-up that was left out because a thread was as good as free is made up for here if that
 * thread still has not come: s_soon_ticks and s_grace_ticks together are less than those 10 us. */
static int wait_hook(uint32_t row, uint32_t target, int taken)
{
    for (int i = 0; i < POOLS; i++) pay(&s_pool[i], 0);
    if (s_fewer && !taken) hands(row, target);
    thr* const t = __atomic_load_n(&s_guest, __ATOMIC_ACQUIRE);
    if (!t) return 0;
    pool* const P = t->in;
    if (s_put_off)
        for (uint32_t wid = 0; wid < WKL; wid++) {
            if (P->wl[wid].ctrl != (row & ~127u) || STATE(word(P, wid)) != W_NATIVE) continue;
            const uint64_t gave = __atomic_load_n(&P->gave[wid], __ATOMIC_RELAXED);
            if (gave && tsc() - gave <= s_wait_ticks) {
                const int k = __atomic_load_n(&P->waited[wid], __ATOMIC_RELAXED);
                __atomic_store_n(&P->waited[wid], (uint8_t)(k > 9 ? 12 : k + 3), __ATOMIC_RELAXED);
            }
            if (gave) __atomic_store_n(&P->gave[wid], 0, __ATOMIC_RELAXED);
            const uint64_t o = __atomic_load_n(&P->owed, __ATOMIC_RELAXED);
            if (o & OWED_PUT && OWED_WIDS(o) & ~(1u << wid)) pay(P, 1);          /* it cannot do both */
            break;
        }
    if (help(row, target, taken)) return 1;
    if (__atomic_load_n(&P->owed, __ATOMIC_RELAXED) & OWED_PUT) pay(P, 1);       /* it is about to sleep, and cannot do it itself */
    return 0;
}

static DWORD WINAPI pool_main(LPVOID arg)
{
    thr* const t = (thr*)arg;
    pool* const P = t->in;
    ps3_host_place_self(PS3_PLACE_JOB);
    t_pool = 1;
    ps3_fc_here(PS3_FC_JOB0 + (int)t->idx);
    {
        static volatile int zero[POOLS * THR_MAX];
        static volatile uint32_t pc0[POOLS * THR_MAX];
        static ps3_hc_spu_view v[POOLS * THR_MAX];
        s_mod_now[t->idx] = -1;
        v[t->idx].ovl = &s_mod_now[t->idx]; v[t->idx].img = &zero[t->idx]; v[t->idx].pc = &pc0[t->idx]; v[t->idx].policy = &zero[t->idx];
        char nm[24]; snprintf(nm, sizeof nm, "jobpool %u", t->idx);
        ps3_hc_thread_begin(PS3_HC_SPU, 0x900u + t->idx, nm, &v[t->idx]);
    }
    for (;;) {
        look_on(P, t);
        if (P->mixed) guest_kicks(P);
        const int wid = enter(P, t);
        WWS_HERE();
        if (wid >= 0) serve(P, t, (uint32_t)wid);
        else idle_wait(P, t);
    }
    return 0;
}

/* ---- counters -------------------------------------------------------------------------------- */
static uint64_t sum_of(const volatile uint64_t* n, int k) { uint64_t s = 0; while (k--) s += n[k]; return s; }
static void print_counters(pool* const P, const char* when)
{
    static char line[4096];
    static struct { uint64_t frames, jobs, wake[WK_N], saved[SV_N], ask, sleeps, spins, vain, spun, unspun, batched, called[2], n_called[2], n_long[2], awake_n[AWAKE_STEPS], awake_t[AWAKE_STEPS]; } was[POOLS];
    uint64_t jobs = 0, busy = 0, enters = 0, sleeps = 0, empty = 0, away = 0, spun = 0, vain = 0, passed = 0, mn[256] = { 0 }, mt[256] = { 0 }, bad = 0, ver = 0, moved = 0;
    uint64_t spins = 0, spins_vain = 0, spun_vain = 0, unspun = 0, batched = 0, forms = 0, pn[256] = { 0 }, pt[256] = { 0 }, pc = 0;
    uint64_t awake_n[AWAKE_STEPS] = { 0 }, awake_t[AWAKE_STEPS] = { 0 };
    for (int i = 0; i <= P->threads; i++) {
        const thr* t = i < P->threads ? P->thr[i] : s_guest && s_guest->in == P ? s_guest : NULL;
        if (!t) continue;
        for (int m = 200; m < 256; m++) { mn[m] += t->mod_n[m]; mt[m] += t->mod_t[m]; pn[m] += t->pc_n[m]; pt[m] += t->pc_t[m]; pc += t->pc_n[m]; }
        forms += t->shapes.made;
        if (t == s_guest) continue;
        jobs += t->jobs; busy += t->busy; enters += t->enters; sleeps += t->sleeps; empty += t->empty; away += t->away;
        spun += t->spun; vain += t->in_vain; passed += t->passed;
        spins += t->spins; spins_vain += t->spins_vain; spun_vain += t->spun_vain; unspun += t->unspun; batched += t->batched;
        for (int k = 0; k < AWAKE_STEPS; k++) { awake_n[k] += t->awake_n[k]; awake_t[k] += t->awake_t[k]; }
    }
    if (s_guest && s_guest->in == P && s_guest->jobs)
        fprintf(stderr, "[jobs] %08X %s: the game's waiting thread ran %llu jobs itself, %.0f ms of job time (PS3_NATIVE_JOBS_HELP)\n", P->spurs, when,
                (unsigned long long)s_guest->jobs, (double)s_guest->busy / s_tsc_us / 1e3);
    wws_native_verify_stats(&ver, &bad, &moved);
    fprintf(stderr, "[jobs] %08X %s: %llu jobs run native, %.0f ms of job time on %d threads, entered a workload %llu times (%llu found nothing, %llu left for a more urgent one), slept %llu, "
            "woken %llu, cells opened %llu; workloads kept by or handed back to SPURS %llu, of other modules %llu\n", P->spurs, when,
            (unsigned long long)jobs, (double)busy / s_tsc_us / 1e3, P->threads, (unsigned long long)enters,
            (unsigned long long)empty, (unsigned long long)away, (unsigned long long)sleeps,
            (unsigned long long)sum_of(P->n_wake, WK_N), (unsigned long long)P->n_kick, (unsigned long long)P->n_handed, (unsigned long long)P->n_foreign);
    fprintf(stderr, "[jobs] waited awake %.0f ms (at most %ld at once), %llu times, %llu of them in vain (%.0f ms), slept at once instead %llu times; empty visits %.0f ms, looked first and stayed out %llu times\n",
            (double)spun / s_tsc_us / 1e3, P->spin_max, (unsigned long long)spins, (unsigned long long)spins_vain, (double)spun_vain / s_tsc_us / 1e3, (unsigned long long)unspun,
            (double)vain / s_tsc_us / 1e3, (unsigned long long)passed);
    {   /* the same for each frame drawn since the last time, by what it was for */
        const int i = (int)(P - s_pool);
        const uint64_t frames = pc_stats_frames();
        const double f = frames > was[i].frames ? (double)(frames - was[i].frames) : 0.0;
        uint64_t wk[WK_N], sv[SV_N]; double w[WK_N], s[SV_N], all = 0;
        for (int k = 0; k < WK_N; k++) { wk[k] = P->n_wake[k]; w[k] = f ? (double)(wk[k] - was[i].wake[k]) / f : 0; all += w[k]; was[i].wake[k] = wk[k]; }
        for (int k = 0; k < SV_N; k++) { sv[k] = P->n_saved[k]; s[k] = f ? (double)(sv[k] - was[i].saved[k]) / f : 0; was[i].saved[k] = sv[k]; }
        const uint64_t ask = P->n_ask_wake;
        if (f)
            fprintf(stderr, "[jobs] a frame (%.0f of them): %.0f jobs, %.1f threads woken (by the game's new jobs %.1f, by opened cells %.1f, for the rest of a list %.1f, for another list %.1f, "
                    "left behind %.1f, made up for %.1f, by the game's thread while it waits %.1f, by the first thread's look %.1f, all at once %.1f), %.1f sleeps, %.1f waits awake (%.1f in vain, %.0f us in all, %.1f left out), %.1f calls for a thread that asked whether the SPUs left\n",
                    f, (double)(jobs - was[i].jobs) / f, all, w[WK_GAME], w[WK_CELL], w[WK_MORE], w[WK_OTHER], w[WK_AWAY], w[WK_OWED], w[WK_WAIT], w[WK_WATCH], w[WK_ALL], (double)(sleeps - was[i].sleeps) / f,
                    (double)(spins - was[i].spins) / f, (double)(spins_vain - was[i].vain) / f, (double)(spun - was[i].spun) / s_tsc_us / f, (double)(unspun - was[i].unspun) / f, (double)(ask - was[i].ask) / f);
        if (f && spins != was[i].spins) {                  /* what another limit than PS3_NATIVE_JOBS_POOL_SPIN_US would have cost and saved */
            double n[AWAKE_STEPS], us[AWAKE_STEPS], short_us = 0, longer = 0;
            for (int k = 0; k < AWAKE_STEPS; k++) {
                n[k] = (double)(awake_n[k] - was[i].awake_n[k]) / f; us[k] = (double)(awake_t[k] - was[i].awake_t[k]) / s_tsc_us / f;
                longer += n[k];
            }
            fprintf(stderr, "[jobs] a frame, waits awake that ended with work, by how long they took:");
            for (int k = 0; k < AWAKE_STEPS; k++) fprintf(stderr, k < AWAKE_STEPS - 1 ? " up to %.0f us %.1f," : " longer %.1f", k < AWAKE_STEPS - 1 ? s_awake_us[k] : n[k], n[k]);
            fprintf(stderr, ". With another limit, awake in all and sleeps more:");
            for (int k = 0; k < AWAKE_STEPS - 1; k++) {
                longer -= n[k]; short_us += us[k];
                fprintf(stderr, "%s %.0f us: %.0f us, %.1f", k ? ";" : "", s_awake_us[k], short_us + (longer + (double)(spins_vain - was[i].vain) / f) * s_awake_us[k], longer);
            }
            fputc('\n', stderr);
        }
        for (int k = 0; k < AWAKE_STEPS; k++) { was[i].awake_n[k] = awake_n[k]; was[i].awake_t[k] = awake_t[k]; }
        if (f) {
            double c[2], n[2], l[2];
            for (int g = 0; g < 2; g++) {
                const uint64_t a = P->called[g], b = P->n_called[g], d = P->n_long[g];
                c[g] = (double)(a - was[i].called[g]) / s_tsc_us / f; n[g] = (double)(b - was[i].n_called[g]) / f; l[g] = (double)(d - was[i].n_long[g]) / f;
                was[i].called[g] = a; was[i].n_called[g] = b; was[i].n_long[g] = d;
            }
            fprintf(stderr, "[jobs] a frame, what the calls that wake held up: the game's threads %.0f us (%.1f calls, %.2f of them longer than 50 us), job threads %.0f us (%.1f, %.2f)\n", c[1], n[1], l[1], c[0], n[0], l[0]);
        }
        if (f && s_lean)
            fprintf(stderr, "[jobs] a frame, nobody woken: one was looking %.1f, one was on its way %.1f, all had work %.1f, one was about to be free %.1f, the thread that opened a cell looks itself %.1f, the rest of the "
                    "list was short %.1f, already done %.1f, put off %.1f; %.1f jobs claimed along with another; a thread is there %.0f us after its wake-up, which holds up the caller for %.1f us; late %llu (more than a few: something is wrong)\n",
                    s[SV_LOOKING], s[SV_ONWAY], s[SV_BUSY], s[SV_SOON], s[SV_SELF], s[SV_SHORT], s[SV_CLEARED], s[SV_PUT_OFF], (double)(batched - was[i].batched) / f, (double)P->lat / s_tsc_us, (double)P->cost / s_tsc_us, (unsigned long long)P->n_late);
        was[i].frames = frames; was[i].jobs = jobs; was[i].ask = ask; was[i].sleeps = sleeps; was[i].spins = spins; was[i].vain = spins_vain; was[i].spun = spun; was[i].unspun = unspun;
        was[i].batched = batched;
    }
    if (ver) fprintf(stderr, "[jobs] PS3_NATIVE_JOBS_VERIFY: %llu compared with the job manager's own code, %llu different; %llu more read main memory that was being written\n",
                     (unsigned long long)ver, (unsigned long long)bad, (unsigned long long)moved);
    if (s_stats_all) {
        int o = 0;
        line[0] = 0;
        for (int m = 200; m < 256 && o < (int)sizeof line - 48; m++)
            if (mn[m]) o += snprintf(line + o, sizeof line - (size_t)o, " %d:%llux%.1fus", m, (unsigned long long)mn[m],
                                     (double)mt[m] / s_tsc_us / (double)mn[m]);
        fprintf(stderr, "[jobs] per module:%s\n", line);
    }
    {   /* the modules with PC code: how many jobs it did, and why it did not do the others */
        int o = 0;
        line[0] = 0;
        for (int m = 200; m < 256 && o < (int)sizeof line - 1000; m++) {
            int check = 0;
            const wws_nmod* const nm = mn[m] ? wws_njob_direct(m, &check) : NULL;
            if (!nm && !pn[m]) continue;
            char note[800];
            wws_njob_note(m, note, (int)sizeof note);
            o += snprintf(line + o, sizeof line - (size_t)o, "%s %d %.40s %llu of %llu", o ? ";" : "", m, nm ? nm->name : "(off now)", (unsigned long long)pn[m], (unsigned long long)mn[m]);
            if (pn[m]) o += snprintf(line + o, sizeof line - (size_t)o, " in %.1f us", (double)pt[m] / s_tsc_us / (double)pn[m]);
            o += snprintf(line + o, sizeof line - (size_t)o, "%s", note);
        }
        if (o) fprintf(stderr, "[jobs] by PC code %llu of %llu jobs, %llu forms of descriptors read:%s\n", (unsigned long long)pc,
                       (unsigned long long)(jobs + (s_guest && s_guest->in == P ? s_guest->jobs : 0)), (unsigned long long)forms, line);
    }
    for (uint32_t wid = 0; wid < WKL; wid++)
        if (P->wl[wid].why && STATE(word(P, wid)) == W_SPURS && is_manager(P->spurs, wid))
            fprintf(stderr, "[jobs] workload %u is SPURS's: %s\n", wid, P->wl[wid].why);
    fflush(stderr);
}
/* With PS3_FRAME_LOG: what the main thread's calls cost, every 10 s, for all pools together */
static void print_wakes(void)
{
    static uint64_t was[7];
    uint64_t now[7] = { pc_stats_frames() };
    for (int i = 0; i < POOLS; i++) {
        const pool* const P = &s_pool[i];
        now[1] += P->main_n; now[2] += P->main_called; now[3] += P->main_long; now[4] += P->n_came; now[5] += P->n_vain; now[6] += P->n_saved[SV_ONWAY] + P->n_saved[SV_SOON];
    }
    const double f = now[0] > was[0] ? (double)(now[0] - was[0]) : 0.0;
#define A_FRAME(k) ((double)(now[k] - was[k]) / f)
    if (f) fprintf(stderr, "[wakes] a picture (%.0f of them): the main thread woke a job thread %.1f times, held up for %.0f us by it (%.2f calls over 50 us); woken by anybody and there %.1f, "
                   "%.1f of them found nothing; calls left out %.1f\n", f, A_FRAME(1), A_FRAME(2) / s_tsc_us, A_FRAME(3), A_FRAME(4), A_FRAME(5), A_FRAME(6));
#undef A_FRAME
    memcpy(was, now, sizeof was);
}
static DWORD WINAPI stats_main(LPVOID arg)
{
    const int wakes = arg != NULL, step = wakes ? 10 : s_stats_sec;
    for (int s = step;; s += step) {
        Sleep((DWORD)step * 1000u);
        if (wakes) print_wakes();
        if (s_stats_sec > 0 && s >= s_stats_sec) {
            s = 0;
            for (int i = 0; i < POOLS; i++) if (__atomic_load_n(&s_pool[i].threads, __ATOMIC_ACQUIRE)) print_counters(&s_pool[i], "so far");
        }
    }
    return 0;
}

/* ---- start ------------------------------------------------------------------------------------- */
static int env_int(const char* n, int d) { const char* e = getenv(n); return e && *e ? atoi(e) : d; }
/* s_lock held, the instance is known */
static void pool_start(pool* const P)
{
    static int once;
    if (P->started) return;
    P->started = 1;
    int n = env_int("PS3_NATIVE_JOBS_THREADS", 0);
    if (n <= 0) {
        /* Measured with this game: six fast cores: three draw as much as four without a limit and more than five, and cost 6 % less at 60;
         * four fast cores with eight threads: four draw 9 % more than three; four cores without: two are too few beside the main thread's waits */
        const int cpus = ps3_host_cpus(), cores = ps3_host_cores();
        n = cores < 4 ? 2 : cpus >= 8 && cpus > cores && ps3_host_fast_cores() < 6 ? 4 : 3;
    }
    if (n < 2) n = 2;
    if (n > THR_MAX) n = THR_MAX;
    if (n > (int)P->nspus) n = (int)P->nspus;          /* a thread needs an SPU number of its own */
    P->free_num = ((1u << P->nspus) - 1u) & ~((1u << n) - 1u);
    if (!once) {
        once = 1;
        s_spin_ticks = us_ticks((uint32_t)env_int("PS3_NATIVE_JOBS_POOL_SPIN_US", 100));
        s_poll_ticks = us_ticks(154);
        s_lean = env_int("PS3_NATIVE_JOBS_WAKE", 0);
        s_put_off = s_lean > 1; s_lean = s_lean != 0;
        s_cells = env_int("PS3_PC_CELLS", 1) != 0;
        { const int way = env_int("PS3_PC_WAKES", 2); s_sure = way != 0; s_fewer = !s_lean && way == 1; }
        s_tsc0 = tsc(); s_wait_ticks = us_ticks(30); s_call_long = us_ticks(50); s_stuck_ticks = us_ticks(25);
        s_long_ticks = us_ticks(1000);
        s_batch_ticks = us_ticks(10);
        s_soon_ticks = us_ticks(6); s_grace_ticks = us_ticks(2);       /* together below the 10 us a thread of the game waits awake: see wait_hook */
        s_lat_least = us_ticks(8); s_lat_most = us_ticks(80);
        { const int k = env_int("PS3_NATIVE_JOBS_SPINNERS", 1); s_spin_max = k > 0 && k < THR_MAX ? k : THR_MAX; }
        s_look_first = env_int("PS3_NATIVE_JOBS_LOOK", 1) != 0;
        s_nAsked = pc_stat_slot("Waits", "sleeps until SPUs left", "the game asked again and again whether a workload is empty: it slept until a job thread left", PC_STAT_COUNT);
        s_usAsked = pc_stat_slot("Waits", "asleep until SPUs left", "time it was asleep instead of asking", PC_STAT_US);
        s_ask_sleeps = env_int("PS3_NATIVE_JOBS_ASK", 1) != 0;
        s_nWoken = pc_stat_slot("SPU jobs", "threads woken", "a job thread was asleep and got a call to come", PC_STAT_COUNT);
        s_usAwake = pc_stat_slot("SPU jobs", "waited awake", "a job thread had nothing to do and waited without sleeping", PC_STAT_US);
        s_lscache = env_int("PS3_NATIVE_JOBS_LSCACHE", 4);
        if (s_lscache < 1) s_lscache = 1;
        if (s_lscache > WSET_MAX) s_lscache = WSET_MAX;
        wws_native_api_register();                     /* before any thread makes its local stores */
        wws_njob_say();
        const char* e = getenv("PS3_NATIVE_JOBS_STATS");   /* <s>: the period, with the modules; 0 = no counters */
        if (e && *e) { s_stats_sec = atoi(e); s_stats_all = 1; }
        const char* const log = getenv("PS3_FRAME_LOG");
        if (s_stats_sec > 0 || (log && *log)) CreateThread(NULL, 1u << 16, stats_main, log && *log ? (LPVOID)1 : NULL, 0, NULL);
    }
    P->spin_max = n > 1 ? s_spin_max : 0;
    P->lat = (uint32_t)us_ticks(40); P->cost = (uint32_t)us_ticks(5); P->mean = (uint32_t)us_ticks(5);
    for (uint32_t k = 0; k < WKL; k++) { P->pays[k] = 6; P->takes[k] = (uint32_t)s_lat_most; }
    for (int i = 0; i < n; i++) {
        thr* t = (thr*)_aligned_malloc(sizeof(thr), 64);
        if (!t) { fprintf(stderr, "[jobs] out of memory\n"); abort(); }
        memset(t, 0, sizeof *t);
        t->in = P;
        t->last = -1; t->in_wid = ~0u;
        t->num = (uint32_t)i;
        t->idx = (uint32_t)(P - s_pool) * THR_MAX + (uint32_t)i;
        P->thr[i] = t;
    }
    s_help = env_int("PS3_NATIVE_JOBS_HELP", -1);
    s_help_direct = s_help < 0;
    if (s_help < 0) s_help = s_lean;
    if (s_help && !s_guest && P->nspus > 1 && P->free_num) {        /* the game's instance: the sound's has one SPU */
        thr* t = (thr*)_aligned_malloc(sizeof(thr), 64);
        if (t) {
            memset(t, 0, sizeof *t);
            t->in = P;
            t->num = 31u - (uint32_t)__builtin_clz(P->free_num);
            t->idx = (uint32_t)(P - s_pool) * THR_MAX + THR_MAX - 1;
            t->last = -1;
            P->free_num &= ~(1u << t->num);
            s_mod_now[t->idx] = -1;
            fprintf(stderr, "[jobs] a thread that waits for jobs runs %s itself, as SPU %u (PS3_NATIVE_JOBS_HELP=%d)\n",
                    s_help >= 2 ? "some" : s_help_direct ? "those that are PC code" : "those", t->num, s_help_direct ? -1 : s_help);
            __atomic_store_n(&s_guest, t, __ATOMIC_RELEASE);
        }
    }
    __atomic_store_n(&P->threads, n, __ATOMIC_RELEASE);
    for (int i = 0; i < n; i++) CreateThread(NULL, 1u << 20, pool_main, P->thr[i], 0, NULL);
    if (s_lean || s_guest || s_fewer) __atomic_store_n(&g_pc_wait_help, wait_hook, __ATOMIC_RELEASE);
    fprintf(stderr, "[jobs] native dispatcher: %d thread%s as SPU 0..%d of %u (SPURS instance %08X), policy module %08X, "
            "%d local stores a thread; %s\n", n, n > 1 ? "s" : "", n - 1, P->nspus, P->spurs, WWS_PM_EA, s_lscache,
            s_lean ? "a thread is woken only for work nobody else gets to in time" : s_fewer ? "a new job wakes a thread unless one is about to come (PS3_PC_WAKES)"
                   : "every new job wakes a thread (PS3_NATIVE_JOBS_WAKE=0)");
}
static int read_switch(void)
{
    const char* e = getenv("PS3_NATIVE_JOBS");
    const int on = !(e && *e) || (e[0] == '1' && !e[1]);   /* the default; 0 = SPURS */
    if (on && !g_wws_pm.fnv) {
        fprintf(stderr, "[jobs] this title's job manager is not described (titles/<id>.json), SPURS runs the jobs\n");
        return 0;
    }
    if (on && (g_spu_jobrec_mode & (SPU_JOBREC_RECORD | SPU_JOBREC_STATS))) {   /* it listens where the translated module calls a job */
        fprintf(stderr, "[jobs] jobs are recorded or counted (PS3_JOBREC, PS3_JOBSTAT): the translated SPURS runs them\n");
        return 0;
    }
    if (on) {
        LARGE_INTEGER f, a, b;
        QueryPerformanceFrequency(&f); QueryPerformanceCounter(&a);
        const uint64_t t0 = tsc();
        do { CPU_PAUSE(); QueryPerformanceCounter(&b); } while ((b.QuadPart - a.QuadPart) * 1000 < f.QuadPart * 2);   /* 2 ms */
        s_tsc_us = (double)(tsc() - t0) / ((double)(b.QuadPart - a.QuadPart) * 1e6 / (double)f.QuadPart);
        if (s_tsc_us < 1.0) s_tsc_us = 1.0;
    }
    fprintf(stderr, "[jobs] the game's SPU jobs: %s\n", on ? "native dispatcher (PS3_NATIVE_JOBS=0 = the translated SPURS)"
                                                           : "the translated SPURS (PS3_NATIVE_JOBS=0)");
    return on;
}

/* ---- the game's calls ---------------------------------------------------------------------------- */
#define NID_READY_STORE 0xF843818Du   /* ReadyCountStore(spurs, wid, count) */
#define NID_INFO        0x4E153E3Eu   /* GetWorkloadInfo(spurs, wid, info) */
#define NID_SHUTDOWN    0x98D5B343u   /* ShutdownWorkload(spurs, wid) */
#define NID_REMOVE      0x57E4DEC3u   /* RemoveWorkload(spurs, wid) */
#define NID_PRIORITIES  0x80A29E27u   /* SetPriorities(spurs, wid, table) */
#define NID_ADD         0xC0158D8Bu   /* AddWorkloadWithAttribute(spurs, &wid, attribute) */

/* The pool of this SPURS instance, NULL = SPURS runs it. A new instance with a job manager gets a pool nobody has, or one
 * whose instance is over (no workload of it runs here) and had as many SPUs, so that the threads fit. */
static pool* pool_find(uint32_t spurs)
{
    for (int i = 0; i < POOLS; i++) if (spurs && spurs == __atomic_load_n(&s_pool[i].spurs, __ATOMIC_ACQUIRE)) return &s_pool[i];
    return NULL;
}
static pool* pool_of(uint32_t spurs, uint32_t wid)
{
    static int one = -1;                               /* PS3_NATIVE_JOBS_SOUND=0: only the first instance, as before */
    pool* got = pool_find(spurs);
    if (got || !spurs || (spurs & 127) || !is_manager(spurs, wid)) return got;
    AcquireSRWLockExclusive(&s_lock);
    if (one < 0) { const char* e = getenv("PS3_NATIVE_JOBS_SOUND"); one = e && *e == '0'; }
    const uint32_t n = G8(spurs + SPURS_NSPUS) & 15u;
    got = pool_find(spurs);
    for (int i = 0; !got && i < (one ? 1 : POOLS); i++) {
        pool* const P = &s_pool[i];
        int ok = n && n <= 6 && (!P->started || n == P->nspus);    /* P[] has six places */
        for (uint32_t k = 0; k < WKL; k++) {
            const uint32_t st = STATE(word(P, k));
            if (st == W_NATIVE || st == W_LEAVING || st == W_CLOSING) ok = 0;
        }
        if (!ok) continue;
        for (uint32_t k = 0; k < WKL; k++) __atomic_store_n(&P->word[k], PACK(W_NEW, 0, 0), __ATOMIC_SEQ_CST);
        P->nspus = n;
        __atomic_store_n(&P->spurs, spurs, __ATOMIC_SEQ_CST);
        got = P;
    }
    ReleaseSRWLockExclusive(&s_lock);
    return got;
}
/* the game ends a workload: nobody of the pool is in it when the library is told */
static void close_down(pool* const P, uint32_t wid)
{
    uint32_t v = word(P, wid);
    while (STATE(v) == W_NATIVE) if (word_cas(P, wid, &v, (v & 0xFFFFu) | (W_CLOSING << 16))) { v = word(P, wid); break; }
    const uint32_t st = STATE(v);
    if (st != W_CLOSING && st != W_LEAVING) return;
    while (INSIDE(word(P, wid))) Sleep(0);
    if (st == W_CLOSING) {
        inst_give(P, wid, READY(word(P, wid)));
        __atomic_store_n(&P->word[wid], PACK(W_CLOSED, 0, 0), __ATOMIC_SEQ_CST);
    }
}
int wws_dispatch_import(uint32_t nid, struct ppu_context* c)
{
    if (s_put_off) for (int i = 0; i < POOLS; i++) pay(&s_pool[i], 0);          /* (any call: see put_off) */
    if (nid == NID_ADD) return 2;                      /* the library first; what it says: wws_dispatch_after */
    if (nid != NID_READY_STORE && nid != NID_INFO && nid != NID_SHUTDOWN && nid != NID_REMOVE && nid != NID_PRIORITIES) return 0;
    if (g_wws_dispatch < 0) {
        AcquireSRWLockExclusive(&s_lock);
        if (g_wws_dispatch < 0) __atomic_store_n(&g_wws_dispatch, read_switch(), __ATOMIC_SEQ_CST);
        ReleaseSRWLockExclusive(&s_lock);
    }
    if (!g_wws_dispatch) return 0;
    const uint32_t spurs = (uint32_t)c->gpr[3], wid = (uint32_t)c->gpr[4];
    if (wid >= WKL) return 0;
    if (nid == NID_READY_STORE) {
        const uint32_t count = (uint32_t)c->gpr[5];
        pool* const P = count > 0xFF ? NULL : pool_of(spurs, wid);
        if (!P || G8(spurs + SPURS_WKL_STATE1 + wid) != WKL_STATE_RUNNABLE) return 0;
        {   /* the instance was made anew without ending its workloads: the number is another manager's now */
            uint32_t v = word(P, wid);
            if (STATE(v) == W_NATIVE && !INSIDE(v) && ((G8(spurs + SPURS_WKL_MAXCONT + wid) & 15u) || !is_manager(spurs, wid) ||
                                                       G32(info_ea(spurs, wid) + 12) != P->wl[wid].ctrl))
                (void)word_cas(P, wid, &v, PACK(W_NEW, 0, 0));
        }
        if (!ready_store(P, wid, count, WK_GAME)) return 0;
        ppu_lean_st64((uint32_t)c->gpr[1] + 0x28u, c->gpr[2]);   /* an import leaves the caller's table of contents there */
        c->gpr[3] = 0;
        return 1;
    }
    pool* const P = pool_find(spurs);
    if (!P) return 0;
    if (nid == NID_SHUTDOWN) { close_down(P, wid); return 0; }
    if (nid == NID_REMOVE) {                           /* the number may come back as another workload */
        const uint32_t st = STATE(word(P, wid));
        if (st == W_CLOSED || st == W_SPURS) {
            P->wl[wid].why = NULL;
            __atomic_store_n(&P->word[wid], PACK(W_NEW, 0, 0), __ATOMIC_SEQ_CST);
        }
        return 0;
    }
    const uint32_t st = STATE(word(P, wid));
    return st == W_NATIVE || st == W_LEAVING || st == W_CLOSING ? 2 : 0;   /* the library first, then wws_dispatch_after */
}
/* "Have the SPUs left?" The game asks that in loops that never sleep (0041DC00, and 0041D3E0 between two passes over all objects).
 * On the PS3 the SPUs run meanwhile. Here a job thread may wait for the very core the loop runs on, and the main thread has the higher
 * priority: on four cores such a loop held it for a whole time slice, 31 ms, several times a second. So whoever asks again
 * at once and hears the same sleeps until a thread leaves; the first answers are free, most often it is on its way out. */
static uint32_t still_busy(pool* const P, uint32_t wid, uint32_t v)
{
    static SPU_THREAD_LOCAL struct { const pool* in; uint32_t wid, times; uint64_t at; } t;
    uint64_t now = tsc();
    if (t.in != P || t.wid != wid || now - t.at > us_ticks(30)) { t.in = P; t.wid = wid; t.times = 0; }
    if (++t.times > 4) {
        const uint64_t end = now + us_ticks(5);
        uint32_t w = v;
        while (w == v && tsc() < end) { CPU_PAUSE(); w = word(P, wid); }
        if (w == v) {
            __atomic_add_fetch(&P->askers, 1, __ATOMIC_SEQ_CST);
            if (s_put_off) pay(P, 1);
            if ((w = word(P, wid)) == v) {
                const uint64_t ft = PS3_FT_ON() ? ps3_ft_now() : 0;
                ps3_fc_begin(PS3_FC_JOBS, 3);
                WaitOnAddress((volatile VOID*)&P->word[wid], &v, sizeof v, 1);
                ps3_fc_end();
                w = word(P, wid);
                if (ft) ps3_ft_span(PS3_FT_MAIN_WAIT, 3, P->wl[wid].ctrl, wid, ft, ps3_ft_now());
                pc_stat_add(s_nAsked, 1);
                pc_stat_add(s_usAsked, (uint64_t)((double)(tsc() - now) / s_tsc_us));
            }
            __atomic_sub_fetch(&P->askers, 1, __ATOMIC_SEQ_CST);
        }
        v = w;
        now = tsc();
    }
    t.at = now;
    return v;
}
void wws_dispatch_after(uint32_t nid, uint32_t spurs, uint32_t wid, uint32_t info)
{
    if (nid == NID_ADD) {                              /* no number was free. A game that does not look at the answer waits for ever */
        if (wid && G32(wid) >= WKL)
            fprintf(stderr, "[jobs] NO WORKLOAD LEFT: SPURS instance %08X has %u of %u in use, the new job manager's jobs will never run\n",
                    spurs, (unsigned)__builtin_popcount(G32(spurs + SPURS_WKL_ENABLED) >> 16), WKL);
        return;
    }
    pool* const P = pool_find(spurs);
    if (!P) return;
    if (nid == NID_PRIORITIES) {
        uint32_t uneven = 0;
        for (uint32_t k = 0; k < P->nspus; k++) if (!G8(info_ea(P->spurs, wid) + 0x18 + k)) uneven = 1;
        P->wl[wid].uneven = uneven;
        wake(P, WAKE_ALL, WK_ALL, -1);
        return;
    }
    if (nid != NID_INFO || !info) return;
    /* +0x20 contention, +0x21 min, +0x22 max contention, +0x23 readyCount. One read of the word: "nobody wanted and
     * nobody inside" is one moment, after the last thread's last store. */
    uint32_t v = word(P, wid);
    if (s_ask_sleeps && STATE(v) == W_NATIVE && (INSIDE(v) || READY(v))) v = still_busy(P, wid, v);
    if (STATE(v) != W_NATIVE && STATE(v) != W_LEAVING && STATE(v) != W_CLOSING) return;
    vm_base[info + 0x20] = (uint8_t)(vm_base[info + 0x20] + INSIDE(v));
    vm_base[info + 0x22] = (uint8_t)P->wl[wid].maxc;
    vm_base[info + 0x23] = (uint8_t)READY(v);
}
#endif
