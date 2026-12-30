/* ps3_play_line.c -- the game's speed in the log (ps3emu/ps3_play_line.h). A frame costs a few additions; the rest is once a minute.
 *
 * A frame counts when the world was drawn before it and after it. The world's own sign goes out after 250 ms without one, so a frame
 * that long looks like a loading screen when it ends: it waits for the next frame, which says whether the game went on. */
#include "ps3emu/inf2_frame.h"
#include "ps3emu/ps3_ftrace.h"
#include "ps3emu/ps3_play_line.h"
#include "ps3emu/ps3_problems.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#else
#  include <sys/resource.h>
#  include <unistd.h>
#endif

int ps3_host_quitting(void);            /* libs/system/cellSysutil.c: the game is being closed, its frames mean nothing any more */

enum { FINE = 500, STEPS = 1000 };      /* 0.1 ms steps below 50 ms, 2 ms steps up to a second */
typedef struct {
    unsigned frames, over_50, card_frames;
    double ms, worst, card_ms, card_of_ms;
    unsigned step[STEPS];
} span_t;
static span_t s_minute, s_run;
static double s_cpu_from, s_cpu_since, s_run_cpu_from, s_run_since;       /* the processor's seconds so far, and when that was read (ms) */
static double s_last, s_play_from;       /* the frame before; since when the world is drawn, 0 = a loading screen */
static double s_waiting, s_waiting_card; /* a frame that waits for the next one (s_waits) */
static double s_sum_at;
static int s_waits, s_ended;

/* the processor time of the whole program in seconds, over all its threads; and how many threads the processor has */
static double cpu_seconds(void)
{
#ifdef _WIN32
    FILETIME made, ended, k, u;
    if (!GetProcessTimes(GetCurrentProcess(), &made, &ended, &k, &u)) return 0.0;
    return ((double)(((unsigned long long)k.dwHighDateTime << 32) | k.dwLowDateTime) + (double)(((unsigned long long)u.dwHighDateTime << 32) | u.dwLowDateTime)) / 1e7;
#else
    struct rusage r;
    if (getrusage(RUSAGE_SELF, &r)) return 0.0;
    return (double)(r.ru_utime.tv_sec + r.ru_stime.tv_sec) + (double)(r.ru_utime.tv_usec + r.ru_stime.tv_usec) / 1e6;
#endif
}
static int cpu_threads(void)
{
#ifdef _WIN32
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    return si.dwNumberOfProcessors ? (int)si.dwNumberOfProcessors : 1;
#else
    const long n = sysconf(_SC_NPROCESSORS_ONLN);
    return n > 0 ? (int)n : 1;
#endif
}

static void add(span_t* s, double ms, double card_ms)
{
    const int i = ms < 50.0 ? (int)(ms * 10.0) : FINE + (int)((ms - 50.0) / 2.0);
    s->step[i < 0 ? 0 : i < STEPS ? i : STEPS - 1]++;
    s->frames++;
    s->ms += ms;
    if (ms > s->worst) s->worst = ms;
    s->over_50 += ms > 50.0;
    if (card_ms > 0.0) { s->card_frames++; s->card_ms += card_ms; s->card_of_ms += ms; }
}
/* the frame that 99 of 100 are not longer than */
static double low_ms(const span_t* s)
{
    unsigned left = s->frames / 100u;
    for (int i = STEPS - 1; i >= 0; i--) {
        if (s->step[i] > left) return i < FINE ? (i + 0.5) / 10.0 : i < STEPS - 1 ? 50.0 + (i - FINE) * 2.0 + 1.0 : s->worst;
        left -= s->step[i];
    }
    return s->worst;
}
static void say(const char* what, const span_t* s, double cpu_from, double since, double now)
{
    char cpu[48] = "", card[48] = "";
    const double wall = (now - since) / 1000.0, used = cpu_seconds() - cpu_from;
    if (wall > 0.5 && used > 0.0) snprintf(cpu, sizeof cpu, ", processor %.0f %%", 100.0 * used / wall / cpu_threads());
    if (s->card_frames * 2u > s->frames) snprintf(card, sizeof card, ", card %.0f %%", 100.0 * s->card_ms / s->card_of_ms > 100.0 ? 100.0 : 100.0 * s->card_ms / s->card_of_ms);
    fprintf(stderr, "[port] %s%.0f s: average %.1f fps, 1 %% low %.0f, worst frame %.1f ms, %u frame%s over 50 ms%s%s\n",
            what, s->ms / 1000.0, s->frames * 1000.0 / s->ms, 1000.0 / low_ms(s), s->worst, s->over_50, s->over_50 == 1 ? "" : "s", cpu, card);
}

static void at_end(void)
{
    __atomic_store_n(&s_ended, 1, __ATOMIC_RELEASE);
    if (s_run.frames < 60u) return;
    if (s_minute.ms > 5000.0 && s_minute.frames != s_run.frames) say("the last ", &s_minute, s_cpu_from, s_cpu_since, s_last);
    say("all of the play, ", &s_run, s_run_cpu_from, s_run_since, s_last);
}

static double s_long[16], s_long_at;     /* frames over 100 ms, until it is known that they were not the start of a loading screen */
static int s_longs;

static void count(double now, double ms, double card_ms)
{
    if (!s_run.frames) { s_run_cpu_from = cpu_seconds(); s_run_since = now; atexit(at_end); }
    if (!s_minute.frames) { s_cpu_from = cpu_seconds(); s_cpu_since = now; }
    add(&s_minute, ms, card_ms);
    add(&s_run, ms, card_ms);
    if (ms > 100.0 && s_longs < 16) { if (!s_longs) s_long_at = now; s_long[s_longs++] = ms; }
    if (s_minute.ms < 60000.0) return;
    say("", &s_minute, s_cpu_from, s_cpu_since, now);
    memset(&s_minute, 0, sizeof s_minute);
}

static void frame(double now, int loading, double card_ms)
{
    const double ms = now - s_last;
    const int first = s_last <= 0.0;
    if (__atomic_load_n(&s_ended, __ATOMIC_ACQUIRE)) return;
    s_last = now;
    if (first) { s_sum_at = now; return; }
    /* the first second after a loading screen belongs to it; more than a minute: the PC slept */
    const int counts = s_play_from > 0.0 && now - ms - s_play_from >= 1000.0 && ms < 60000.0;
    if (!loading) {
        if (s_waits && s_waiting > 0.0) count(now, s_waiting, s_waiting_card);
        if (!(s_play_from > 0.0)) s_play_from = now;
        if (counts) count(now, ms, card_ms);
        s_waits = 0;
        if (s_longs && now - s_long_at >= 1000.0) {
            for (int i = 0; i < s_longs; i++) ps3_problem("long frame", "%.0f ms in play", s_long[i]);
            s_longs = 0;
        }
    } else if (s_play_from > 0.0 && !s_waits) {
        s_waits = 1;
        s_waiting = counts ? ms : 0.0;
        s_waiting_card = card_ms;
    } else {
        s_play_from = 0.0;
        s_waits = s_longs = 0;
    }
    if (now - s_sum_at >= 60000.0) { s_sum_at = now; ps3_problems_minute(); }
}

void ps3_play_line_frame(double card_ms) { frame((double)ps3_ft_now() / 1e6, inf2_frame_loading() || ps3_host_quitting(), card_ms); }
