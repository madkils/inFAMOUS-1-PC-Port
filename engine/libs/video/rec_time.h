/*
 * What the thread that turns the game's draws into Vulkan commands does with its time, by the kind of work, each kind without
 * what it calls of another kind: PS3RECOMP_RSX_SPLIT_STATS=1, a table of us and times a picture every five seconds
 * (rsx_split.c). Off: one compare at each mark.
 *
 * RT_SCOPE(kind) at the top of a function or block: from here to its end is that kind's time. Only that one thread is timed
 * (g_rec_time.tid); the same code run by another one is not.
 */
#ifndef REC_TIME_H
#define REC_TIME_H

enum { RT_WAIT, RT_STATE, RT_EVENT, RT_ACT, RT_FLIP, RT_LIST, RT_COMPILE, RT_DRAW, RT_BATCH, RT_DATA, RT_WHOLE, RT_BODY, RT_ENGINE,
       RT_TEX, RT_PIPE, RT_VERTEX, RT_CAPTURE, RT_CITY, RT_KINDS };

#ifdef _WIN32
#include <intrin.h>
typedef struct { unsigned long tid; int cur; unsigned long long t, ticks[RT_KINDS], n[RT_KINDS]; } rec_time;
__declspec(selectany) rec_time g_rec_time = { 0 };          /* one for every file that has a mark, and for tests without rsx_split.c */

static inline int rt_in(int kind)
{
    if (__builtin_expect(g_rec_time.tid == 0ul, 1) || g_rec_time.tid != __readgsdword(0x48)) return -1;      /* (the thread's number) */
    const unsigned long long t = __rdtsc();
    const int was = g_rec_time.cur;
    g_rec_time.ticks[was] += t - g_rec_time.t; g_rec_time.t = t;
    g_rec_time.cur = kind; g_rec_time.n[kind]++;
    return was;
}
static inline void rt_out(const int* was)
{
    if (__builtin_expect(*was < 0, 1)) return;
    const unsigned long long t = __rdtsc();
    g_rec_time.ticks[g_rec_time.cur] += t - g_rec_time.t; g_rec_time.t = t;
    g_rec_time.cur = *was;
}
#define RT_SCOPE(kind) __attribute__((cleanup(rt_out), unused)) const int rt_was = rt_in(kind)
#else
#define RT_SCOPE(kind) ((void)0)
#endif

#endif
