/* pace_wait.h -- waiting for a point in time to within a few microseconds without being awake for it: the frame limiter's beat
 * (libs/input/cellPad.c) and the present's (libs/video/rsx_vulkan_backend.c).
 *
 * The high-resolution timer is set `lead` too early and the rest is spun away. It wakes a little late, how much depends on the PC
 * (mostly below 0.6 ms), so the lead is learned: up at once when a wake-up came later than expected, down slowly, never more than
 * 1 ms. 1,200 beats of 1/60 s beside a running game: a fixed 1 ms cost 4.2 % of a core and 99 in 100 beats were less than 21 us late,
 * the learned one 3.0 % and 23 us. With less in reserve (100 us, 1/64 a beat) it is 1 to 2 %, but one beat in a hundred is up to 0.4 ms late. */
#ifndef PS3EMU_PACE_WAIT_H
#define PS3EMU_PACE_WAIT_H
#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

typedef struct {
    void* timer;
    unsigned lead;                      /* us; 0 = nothing learned yet */
} pace_waiter;                          /* one for each thread that waits */

static inline void pace_wait_until(pace_waiter* w, unsigned long long (*now_us)(void), unsigned long long at)
{
    unsigned long long now;
#ifdef _WIN32
    if (!w->lead) w->lead = 1000;
    if (!w->timer) w->timer = CreateWaitableTimerExW(NULL, NULL, 0x00000002 /* HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
    while ((now = now_us()) < at) {
        const unsigned long long left = at - now;
        if (left > w->lead + 300u && w->timer) {
            LARGE_INTEGER due; due.QuadPart = -(LONGLONG)((left - w->lead) * 10);
            if (!SetWaitableTimer((HANDLE)w->timer, &due, 0, NULL, NULL, FALSE)) { Sleep(1); continue; }
            WaitForSingleObject((HANDLE)w->timer, 100);
            const unsigned long long woke = now_us(), due_at = at - w->lead, late = woke > due_at ? woke - due_at : 0;
            const unsigned want = late > 900 ? 1000 : (unsigned)late + 150;
            if (want > w->lead) w->lead = want; else w->lead -= (w->lead - want) / 256;
        } else {
            YieldProcessor();
        }
    }
#else
    (void)w;
    while ((now = now_us()) < at) {
        const unsigned long long left = at - now;
        if (left > 1000) { struct timespec ts = { 0, (long)((left - 500) * 1000) }; nanosleep(&ts, NULL); }
    }
#endif
}

/* The same without being awake at all: back within about a quarter of a millisecond of `at`, before or after (the timer goes off in
 * steps of half a millisecond). For a wait behind which something else keeps the exact beat. */
static inline void pace_wait_about(pace_waiter* w, unsigned long long (*now_us)(void), unsigned long long at)
{
    const unsigned long long now = now_us(), left = at > now ? at - now : 0;
    if (left <= 250u) return;
#ifdef _WIN32
    if (!w->timer) w->timer = CreateWaitableTimerExW(NULL, NULL, 0x00000002 /* HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
    LARGE_INTEGER due; due.QuadPart = -(LONGLONG)((left - 250u) * 10);
    if (w->timer && SetWaitableTimer((HANDLE)w->timer, &due, 0, NULL, NULL, FALSE)) WaitForSingleObject((HANDLE)w->timer, 100);
    else pace_wait_until(w, now_us, at);
#else
    pace_wait_until(w, now_us, at);
#endif
}
#endif
