/* test_city_rest.c -- the city worker's sleep (../pc_city_rest.h): no wake is lost, a calm city is looked at seldom, the guard's rounds go by time.
 * Every sleep here may last 20 seconds: one lost wake and the test stands still, and says so. Run it with test_city_rest_win.py. */
#include "../pc_city_rest.h"
#include <stdio.h>
#include <stdlib.h>

static city_rest R;
static uint32_t s_in, s_out, s_done, s_slept, s_late;
static int64_t s_put_at, s_hz;
static int64_t now(void) { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
static int news(void) { return __atomic_load_n(&s_in, __ATOMIC_SEQ_CST) != s_out; }
static DWORD WINAPI worker(LPVOID a)
{
    (void)a;
    while (!__atomic_load_n(&s_done, __ATOMIC_ACQUIRE)) {
        const uint32_t in = __atomic_load_n(&s_in, __ATOMIC_ACQUIRE);
        if (in != s_out && now() - __atomic_load_n(&s_put_at, __ATOMIC_ACQUIRE) > 10 * s_hz) s_late++;
        __atomic_store_n(&s_out, in, __ATOMIC_RELEASE);
        for (volatile int k = rand() % 60; k > 0; k--) {}
        s_slept += !city_rest_wait(&R, 20000, news);
    }
    return 0;
}
int main(void)
{
    int bad = 0;
    LARGE_INTEGER f; QueryPerformanceFrequency(&f); s_hz = f.QuadPart;
    city_rest_begin(&R);
    HANDLE h = CreateThread(NULL, 0, worker, NULL, 0, NULL);
    srand(5);
    enum { TIMES = 300000 };
    uint32_t waited = 0, slept = 0;
    const int64_t t0 = now();
    for (uint32_t i = 1; i <= TIMES && !bad; i++) {
        __atomic_store_n(&s_put_at, now(), __ATOMIC_RELEASE);
        __atomic_store_n(&s_in, i, __ATOMIC_RELEASE);
        slept += __atomic_load_n(&R.asleep, __ATOMIC_RELAXED);
        city_rest_wake(&R);
        if (i % 3u) {                                   /* mostly: the next one when this one is done, about when the worker falls asleep */
            for (uint32_t k = 0; __atomic_load_n(&s_out, __ATOMIC_ACQUIRE) != i; k++) {
                if (k < 2000u) { YieldProcessor(); continue; }
                if (now() - t0 > 60 * s_hz) { bad = 1; break; }
                SwitchToThread(); waited++;
            }
            for (volatile int k = rand() % 80; k > 0; k--) {}
            if (i % 8u == 0u) for (volatile int k = 3000 + rand() % 6000; k > 0; k--) {}         /* (it really sleeps by then) */
        }
    }
    if (bad || s_late) printf("a wake was LOST (%u late)\n", s_late);
    __atomic_store_n(&s_done, 1, __ATOMIC_RELEASE); __atomic_store_n(&s_in, TIMES + 1u, __ATOMIC_RELEASE); city_rest_wake(&R);
    if (WaitForSingleObject(h, 5000) != WAIT_OBJECT_0) { printf("the worker does not end\n"); bad = 1; }
    if (s_slept) { printf("%u sleeps went to their end\n", s_slept); bad = 1; }
    printf("%d things handed in, %u of them while it slept or was about to, %.1f s: every one was seen\n", TIMES, slept, (double)(now() - t0) / (double)s_hz);
    if (slept < TIMES / 50) { printf("it hardly ever slept: nothing was tested\n"); bad = 1; }

    /* a calm city, simulated for 100 s: rounds a second, and what the guard does */
    for (int longest = 5; longest <= 40; longest += 35) {
        uint64_t t = 0, busy = 0, at = 0; uint32_t n = 0; double owed = 0.0;
        while (t < 100000000u) {
            const int work = t / 1000000u % 50u == 20u;  /* a second of work now and then */
            owed += city_rest_rounds(t - at); at = t; n++;
            t += 1000u * city_rest_ms(&busy, t, work, (uint32_t)longest) + 300u;
        }
        printf("sleeps up to %d ms: %.1f rounds a second, the guard's work %.2f of what it was\n", longest, n / 100.0, owed / (100.0 * 1000.0 / 5.3));
        if (longest == 40 ? n > 100u * 32u : n < 100u * 185u) { printf("not the number of rounds that was meant\n"); bad = 1; }
        if (owed < 100.0 * 200.0 * 0.99 || owed > 100.0 * 200.0 * 1.01) { printf("the guard's rounds do not go by time: %.0f\n", owed); bad = 1; }
    }
    printf(bad || s_late ? "FAILED\n" : "all good\n");
    return bad || s_late;
}
