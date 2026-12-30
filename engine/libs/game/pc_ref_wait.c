/* pc_ref_wait.c -- the main thread's wait for the draw thread: asleep until a fence is published, instead of usleep(5) polls.
 *
 * At the end of a frame the game asks the RSX' reference counter "are you there yet?" every 5 us. Those short sleeps are
 * spun (sys_timer.c), so where the frame waits for the draw thread the main thread kept a hardware thread busy with nothing:
 * 3 ms a frame in a heavy street. As in inFAMOUS 2 (wws_runner.c main_ref_wait) it polls for a short while as before, then
 * sleeps on the event cellGcmSys.c sets for everything that wait has to see: a fence published, a fence held back by the
 * pacing (then it polls), a vblank / flip handler to deliver. A 500 us timer is the safety net for anything else.
 *
 *   PS3_MAIN_WAIT=<us>   how long it polls first; 0 = always poll. Default 30 with 8 hardware threads or fewer, else 0
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "../../runtime/ppu/ppu_context.h"
#include "../../runtime/platform/win32_compat.h"
#include "../../runtime/platform/host_place.h"
#include "../../include/ps3emu/pc_wait_host.h"
#include "../../include/ps3emu/pc_stats.h"
#include "../../include/ps3emu/ps3_ftrace.h"
#include "../../include/ps3emu/ps3_framechain.h"

#if defined(_WIN32) || defined(__linux__)
#ifndef _WIN32
#include <immintrin.h>
#endif
extern int (*volatile g_ps3_usleep_hook)(ppu_context* ctx, uint64_t usec);      /* runtime/syscalls/sys_timer.c */
extern void cellGcm_main_wait_event(void* ev);
extern int cellGcm_ref_held(void);
extern int ps3_host_few_cpus(void);
extern void (*g_ps3_usleep_note)(unsigned lr, unsigned long long usec);         /* PS3_INPUT_PACE=2 measures this wait by its polls */

static uint32_t s_lo, s_bytes;                                /* the game's polling code */
static int (*s_next)(ppu_context*, uint64_t);                 /* who had the hook before */
static uint64_t s_poll_ns;
static HANDLE s_event, s_timer;                               /* the main thread's only */
static uint64_t *s_nSleeps, *s_nRung, *s_usSlept;

/* 1 = slept for the guest */
static int ref_wait(uint64_t usec)
{
    static uint64_t since, last;
    const uint64_t t = ps3_ft_now();
    if (t - last > 100000u) since = t;                        /* a new wait */
    last = t;
    if (cellGcm_ref_held()) return 0;
    if (t - since < s_poll_ns) {                              /* here, not in sys_timer.c: that gives the processor away, and with few of
                                                               * them it comes back a millisecond later instead of 5 us */
        while (ps3_ft_now() - t < usec * 1000u) _mm_pause();
        return 1;
    }
#ifdef _WIN32
    LARGE_INTEGER due; due.QuadPart = -5000;                  /* 500 us */
    if (!SetWaitableTimer(s_timer, &due, 0, NULL, NULL, FALSE)) return 0;
    HANDLE h[2] = { s_event, s_timer };
    if (WaitForMultipleObjects(2, h, FALSE, INFINITE) == WAIT_OBJECT_0) pc_stat_add(s_nRung, 1);
#else                                                         /* one wait with an end of its own: 1 ms, and there it is no more than that */
    if (WaitForSingleObject(s_event, 1) == WAIT_OBJECT_0) pc_stat_add(s_nRung, 1);
#endif
    last = ps3_ft_now();
    pc_stat_add(s_nSleeps, 1);
    pc_stat_add(s_usSlept, (last - t) / 1000);
    return 1;
}
static int on_usleep(ppu_context* c, uint64_t usec)
{
    /* the loop has no call in it: lr still is where the function's last call returned to */
    if (usec <= 10 && c->thread_id == 1 && (uint32_t)c->lr - s_lo < s_bytes) {
        ps3_fc_is_for(PS3_FC_RECORD, (uint32_t)c->lr);
        if (ref_wait(usec)) {
            if (g_ps3_usleep_note) g_ps3_usleep_note((unsigned)c->lr, 0);       /* the poll was longer than the guest asked for: until now */
            return 1;
        }
    }
    return s_next ? s_next(c, usec) : 0;
}

void pc_ref_wait_site(uint32_t lo, uint32_t hi)
{
    if (s_bytes) return;
    const char* e = getenv("PS3_MAIN_WAIT");
    const int us = e && *e ? atoi(e) : ps3_host_few_cpus() ? 30 : 0;
    if (us > 0) {
#ifdef _WIN32
        s_event = CreateEventW(NULL, FALSE, FALSE, NULL);
        s_timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
#else
        s_timer = s_event = CreateEventA(NULL, FALSE, FALSE, NULL);
#endif
    }
    if (!s_event || !s_timer) {
        fprintf(stderr, "[main-wait] off: the end of a frame polls for the draw thread all the time (PS3_MAIN_WAIT=%d)\n", us);
        return;
    }
    s_nSleeps = pc_stat_slot("Waits", "sleeps for the draw thread", "how often the main thread slept until the RSX was there", PC_STAT_COUNT);
    s_nRung = pc_stat_slot("Waits", "ended by the draw thread", "of these: not by the 500 us timer", PC_STAT_COUNT);
    s_usSlept = pc_stat_slot("Waits", "asleep for the draw thread", "time it was asleep instead of polling", PC_STAT_US);
    s_poll_ns = (uint64_t)us * 1000u;
    s_lo = lo;
    s_bytes = hi - lo;
    cellGcm_main_wait_event(s_event);
    s_next = g_ps3_usleep_hook;
    g_ps3_usleep_hook = on_usleep;
    fprintf(stderr, "[main-wait] the end of a frame polls for the draw thread for %d us, then sleeps until it is there (PS3_MAIN_WAIT)\n", us);
}
#else
void pc_ref_wait_site(uint32_t lo, uint32_t hi) { (void)lo; (void)hi; }      /* (no event there: it polls) */
#endif
