/* ps3_play_line.c without the game: what counts as play, the 1 % low, long frames and loading screens.
 *   clang -std=gnu17 -O2 -D_CRT_SECURE_NO_WARNINGS -Iengine/include engine/runtime/diag/tests/test_play_line.c -o t.exe && t.exe */
#include "../ps3_play_line.c"
#include <math.h>

static unsigned s_problems, s_sums;
void ps3_problem(const char* kind, const char* fmt, ...) { (void)kind; (void)fmt; s_problems++; }
void ps3_problems_minute(void) { s_sums++; }
int inf2_frame_loading(void) { return 0; }
int ps3_host_quitting(void) { return 0; }

static double s_now = 1000.0;
static void frames(int n, double ms, int loading) { while (n--) { s_now += ms; frame(s_now, loading, loading ? 0.0 : ms / 2.0); } }
static int s_bad;
static void is(int ok, const char* what) { printf("[%s] %s\n", ok ? "ok" : "FAIL", what); s_bad += !ok; }

int main(void)
{
    frames(200, 20.0, 1);
    is(!s_run.frames, "a loading screen does not count");
    frames(51, 20.0, 0);
    is(!s_run.frames, "nor does the first second after it");
    frames(980, 10.0, 0);
    frames(20, 25.0, 0);
    is(s_run.frames == 1000 && fabs(s_run.ms - 10300.0) < 1.0, "play counts");
    is(fabs(low_ms(&s_run) - 25.0) < 0.2, "the 1 % low");
    frames(1, 180.0, 0);
    frames(120, 10.0, 0);
    is(s_problems == 1 && s_run.over_50 == 1, "a long frame is a problem");
    frames(1, 700.0, 1);                                    /* no world for 700 ms, then it goes on: a frame */
    is(s_run.over_50 == 1, "a very long one waits for the next");
    frames(120, 10.0, 0);
    is(s_problems == 2 && s_run.over_50 == 2 && fabs(s_run.worst - 700.0) < 0.1, "and counts when the game goes on");
    frames(1, 200.0, 0);                                    /* the way into a loading screen */
    frames(1, 900.0, 1);
    frames(100, 20.0, 1);
    frames(200, 10.0, 0);
    is(s_problems == 2, "a loading screen's start is none");
    frames(7000, 10.0, 0);
    is(s_minute.frames < s_run.frames && s_sums >= 1, "a line after a minute of play");
    frames(1, 8.0 * 3600e3, 0);
    is(s_run.worst < 1000.0, "a PC that slept is no frame");
    printf(s_bad ? "%d failed\n" : "test_play_line: ok\n", s_bad);
    return s_bad != 0;
}
