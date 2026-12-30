/* ps3_framechain -- what does a frame wait for? PS3_FRAME_CHAIN=1 (off by default), one table in the log.
 *
 * A picture is made by several threads that hand it on to each other: the game's main thread and its job threads write the
 * commands, the command reader reads them, the recording thread turns them into Vulkan calls, the driver's thread passes those to
 * the driver, the card draws. A profile says how busy each one is. It does not say which of them the next picture waits for:
 * making a thread faster that others do not wait for brings nothing.
 *
 * So each of these threads notes every wait (from, to, for whom, and its own processor time at both ends), whoever ends such a wait
 * notes when, and each picture's present is a mark. engine/runtime/diag/ps3_framechain.c then goes back from each picture to
 * the one before it: the thread that presented was at work until here, before that it waited; whoever ended that wait was at work
 * until then, before that it waited, and so on. The pieces of that way add up to the length of the frame exactly, and only
 * what lies on it can make the frame shorter.
 *
 * Header-only on this side, as ps3_ftrace.h: the hooked files are also compiled alone by self-contained tests. Off: a load and a
 * branch at each place. On: two reads of the thread's processor time (some 0.3 us) at a wait that is longer than 1.5 us. */
#ifndef PS3EMU_PS3_FRAMECHAIN_H
#define PS3EMU_PS3_FRAMECHAIN_H

#include <stdint.h>

/* the threads */
enum { PS3_FC_MAIN, PS3_FC_READER, PS3_FC_RECORD, PS3_FC_DRIVER, PS3_FC_JOB0, PS3_FC_THREADS = PS3_FC_JOB0 + 8, PS3_FC_NOBODY = 15,
/* what else can be waited for */
       PS3_FC_JOBS = 16,         /* some job thread: the one whose job ended last */
       PS3_FC_CARD,              /* the graphics card has not drawn an earlier frame yet */
       PS3_FC_WINDOW,            /* the window system: the next picture of the window, vkQueuePresentKHR */
       PS3_FC_LIMIT,             /* the frame cap's beat */
       PS3_FC_SYSTEM,            /* any other call into the console's system */
       PS3_FC_ROLES };
/* `what` says which wait it is: the caller's return address in the game, a line of the file that waits (| PS3_FC_LINE), or 1, 2, 3 .. */
enum { PS3_FC_LINE = 0x40000000 };

#if defined(_WIN32) && (defined(__x86_64__) || defined(_M_X64))
#include <windows.h>
#include <intrin.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct { uint64_t t0, t1, c0, c1, rung; uint32_t what, on; } ps3_fc_wait;    /* t: rdtsc; c: the thread's processor time */
typedef struct { uint64_t t0, t1; uint32_t module, own; } ps3_fc_job;
typedef struct { uint64_t t; uint32_t role, world; } ps3_fc_mark;
enum { PS3_FC_WAITS = 32768, PS3_FC_JOBS_KEPT = 65536, PS3_FC_MARKS = 4096 };        /* powers of two: rings, read every 60 ms */

typedef struct {
    ps3_fc_wait* w;
    ps3_fc_job* j;
    uint64_t t0, c0;                                    /* the wait it is in */
    uint32_t what, on, open, nw, nj;
    uint8_t pad[64];
    uint64_t rung;                                      /* (time << 4 | thread) of the last "go on" for this one; written by others */
    uint8_t pad2[56];
} ps3_fc_thread;
typedef struct {
    int on;
    uint32_t tid[PS3_FC_THREADS];
    uint64_t world;                                     /* the game's clock runs since (0 = it stands) */
    ps3_fc_thread t[PS3_FC_THREADS];
    ps3_fc_mark mark[PS3_FC_MARKS];
    uint32_t n_marks;
    uint8_t pad[64];
    uint64_t work, bell;                                /* the last job made ready, and the last wake-up of a job thread, as `rung` */
} ps3_fc_state;

#if defined(_MSC_VER)
__declspec(selectany) ps3_fc_state g_ps3_fc = { 0 };
#else
__attribute__((weak)) ps3_fc_state g_ps3_fc = { 0 };
#endif
#define PS3_FC_ON() __builtin_expect(__atomic_load_n(&g_ps3_fc.on, __ATOMIC_RELAXED), 0)

static inline int ps3_fc_who(void)
{
    const uint32_t id = GetCurrentThreadId();
    for (int i = 0; i < PS3_FC_THREADS; i++) if (__atomic_load_n(&g_ps3_fc.tid[i], __ATOMIC_RELAXED) == id) return i;
    return PS3_FC_NOBODY;
}
static inline uint64_t ps3_fc_cycles(void) { ULONG64 c = 0; QueryThreadCycleTime(GetCurrentThread(), &c); return c; }
static inline uint64_t ps3_fc_stamp(void) { return __rdtsc() << 4 | (unsigned)ps3_fc_who(); }

/* this thread is that one */
static inline void ps3_fc_here(int role)
{
    if (PS3_FC_ON() && role < PS3_FC_THREADS) __atomic_store_n(&g_ps3_fc.tid[role], GetCurrentThreadId(), __ATOMIC_RELEASE);
}
/* A wait begins. awake: it looks for a while before it sleeps (ps3_fc_sleeps says when), so a short one costs nothing more */
static inline void ps3_fc_begin_(int on, uint32_t what, int awake)
{
    const int me = ps3_fc_who();
    if (me >= PS3_FC_THREADS) return;
    ps3_fc_thread* const t = &g_ps3_fc.t[me];
    if (t->open++) return;                              /* inside of another: that one counts */
    t->on = (uint32_t)on; t->what = what;
    t->c0 = awake ? 0 : ps3_fc_cycles();
    t->t0 = __rdtsc();
}
static inline void ps3_fc_sleeps_(void)
{
    const int me = ps3_fc_who();
    if (me >= PS3_FC_THREADS) return;
    ps3_fc_thread* const t = &g_ps3_fc.t[me];
    if (t->open == 1 && !t->c0) { const uint64_t c = ps3_fc_cycles(); t->c0 = c - (__rdtsc() - t->t0); }
}
static inline void ps3_fc_put_(ps3_fc_thread* t, uint64_t rung)
{
    enum { LEAST = 4500 };                              /* cycles: 1.5 us at 3 GHz */
    const uint64_t t1 = __rdtsc();
    if (t1 - t->t0 < LEAST) return;
    const uint64_t c1 = ps3_fc_cycles();
    const uint32_t n = t->nw;
    ps3_fc_wait* w = &t->w[(n - 1u) & (PS3_FC_WAITS - 1u)];
    if (n && w->on == t->on && w->what == t->what && t->t0 - w->t1 < LEAST) { w->t1 = t1; w->c1 = c1; w->rung = rung; return; }     /* it asks again and again */
    w = &t->w[n & (PS3_FC_WAITS - 1u)];
    w->t0 = t->t0; w->t1 = t1; w->c0 = t->c0 ? t->c0 : c1 - (t1 - t->t0); w->c1 = c1; w->rung = rung; w->what = t->what; w->on = t->on;
    __atomic_store_n(&t->nw, n + 1u, __ATOMIC_RELEASE);
}
static inline void ps3_fc_end_(uint64_t rung)
{
    const int me = ps3_fc_who();
    if (me >= PS3_FC_THREADS) return;
    ps3_fc_thread* const t = &g_ps3_fc.t[me];
    if (!t->open || --t->open) return;
    ps3_fc_put_(t, rung ? rung : __atomic_load_n(&t->rung, __ATOMIC_ACQUIRE));
}
/* a job ran on this thread. A thread of the game that waits for jobs runs some itself: its wait is then two */
static inline void ps3_fc_job_(uint32_t module, uint64_t t0)
{
    const int me = ps3_fc_who();
    if (me >= PS3_FC_THREADS) return;
    ps3_fc_thread* const t = &g_ps3_fc.t[me];
    ps3_fc_job* const j = &t->j[t->nj & (PS3_FC_JOBS_KEPT - 1u)];
    j->t0 = t0; j->t1 = __rdtsc(); j->module = module; j->own = 0;
    __atomic_store_n(&t->nj, t->nj + 1u, __ATOMIC_RELEASE);
    if (t->open) {
        t->t0 = j->t1;
        t->c0 = ps3_fc_cycles();
    }
}
static inline void ps3_fc_job_soon_(void)               /* before it: ends the first part */
{
    const int me = ps3_fc_who();
    if (me < PS3_FC_THREADS && g_ps3_fc.t[me].open) ps3_fc_put_(&g_ps3_fc.t[me], 0);
}

#define ps3_fc_begin(on, what)        do { if (PS3_FC_ON()) ps3_fc_begin_((on), (what), 0); } while (0)
#define ps3_fc_begin_awake(on, what)  do { if (PS3_FC_ON()) ps3_fc_begin_((on), (what), 1); } while (0)
#define ps3_fc_sleeps()               do { if (PS3_FC_ON()) ps3_fc_sleeps_(); } while (0)
#define ps3_fc_end()                  do { if (PS3_FC_ON()) ps3_fc_end_(0); } while (0)
/* that thread may go on: what it waits for is there. Before the call that wakes it */
#define ps3_fc_ring(role)             do { if (PS3_FC_ON()) __atomic_store_n(&g_ps3_fc.t[role].rung, ps3_fc_stamp(), __ATOMIC_RELEASE); } while (0)
/* the wait this thread is in is one for `role` */
static inline void ps3_fc_is_for(int role, uint32_t what)
{
    if (!PS3_FC_ON()) return;
    const int me = ps3_fc_who();
    if (me < PS3_FC_THREADS && g_ps3_fc.t[me].open) { g_ps3_fc.t[me].on = (uint32_t)role; g_ps3_fc.t[me].what = what; }
}
/* a picture has gone to the window */
static inline void ps3_fc_picture(void)
{
    if (!PS3_FC_ON()) return;
    const uint32_t n = g_ps3_fc.n_marks;                /* (one thread at a time: the one the swapchain belongs to) */
    ps3_fc_mark* const m = &g_ps3_fc.mark[n & (PS3_FC_MARKS - 1u)];
    const uint64_t s = ps3_fc_stamp(), w = __atomic_load_n(&g_ps3_fc.world, __ATOMIC_RELAXED);
    m->t = s >> 4; m->role = (uint32_t)(s & 15u); m->world = !w ? 0 : (s >> 4) - w > 9000000000ull ? 2 : 1;      /* 2: for 3 s and longer */
    __atomic_store_n(&g_ps3_fc.n_marks, n + 1u, __ATOMIC_RELEASE);
}
/* the main thread begins a frame; goes: the world's clock runs */
static inline void ps3_fc_main_frame(int goes)
{
    if (!PS3_FC_ON()) return;
    ps3_fc_here(PS3_FC_MAIN);
    if (!goes) __atomic_store_n(&g_ps3_fc.world, 0u, __ATOMIC_RELAXED);
    else if (!g_ps3_fc.world) __atomic_store_n(&g_ps3_fc.world, __rdtsc(), __ATOMIC_RELAXED);
}

void ps3_fc_start(void);                                /* before the threads: reads the switch */

#ifdef __cplusplus
}
#endif
#else
/* not on this system: nothing is noted. What the callers write in their own hand, behind PS3_FC_ON(), still has to have a name */
typedef struct { uint64_t work, bell; } ps3_fc_state;
static ps3_fc_state g_ps3_fc __attribute__((unused));
static inline uint64_t ps3_fc_stamp(void) { return 0; }
#define PS3_FC_ON() 0
#define ps3_fc_here(role)             ((void)0)
#define ps3_fc_begin(on, what)        ((void)0)
#define ps3_fc_begin_awake(on, what)  ((void)0)
#define ps3_fc_sleeps()               ((void)0)
#define ps3_fc_end()                  ((void)0)
#define ps3_fc_end_(rung)             ((void)0)
#define ps3_fc_ring(role)             ((void)0)
#define ps3_fc_job_(module, t0)       ((void)0)
#define ps3_fc_job_soon_()            ((void)0)
#define ps3_fc_is_for(role, what)     ((void)0)
#define ps3_fc_picture()              ((void)0)
#define ps3_fc_main_frame(goes)       ((void)0)
#define ps3_fc_start()                ((void)0)
#endif
#endif
