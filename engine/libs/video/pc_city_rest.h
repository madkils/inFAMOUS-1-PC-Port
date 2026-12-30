/* pc_city_rest.h -- the registry's worker sleeps until something is handed to it (pc_city_src_inf1.c).
 *
 * No wake is lost: the worker says that it is about to sleep, THEN looks once more whether something is there; whoever hands something in puts it
 * there, THEN looks whether the worker sleeps. One of the two sees the other. At worst a signal is left over, and one sleep ends early.
 * And no sleep is longer than `ms`: the guard has its rounds to make. Tested by tests/test_city_rest.c. */
#ifndef PC_CITY_REST_H
#define PC_CITY_REST_H
#include <stdint.h>
#ifdef _WIN32
#include <windows.h>
typedef struct { HANDLE bell; uint32_t asleep; } city_rest;
static inline int  city_rest_begin(city_rest* r) { if (!r->bell) r->bell = CreateEventW(NULL, FALSE, FALSE, NULL); return r->bell != NULL; }
static inline void city_rest_ring(city_rest* r) { SetEvent(r->bell); }
static inline int  city_rest_listen(city_rest* r, uint32_t ms) { return WaitForSingleObject(r->bell, ms) == WAIT_OBJECT_0; }
#else
#include <pthread.h>
#include <time.h>
typedef struct { pthread_mutex_t m; pthread_cond_t c; int rung; uint32_t asleep; } city_rest;   /* zero = as PTHREAD_.._INITIALIZER here */
static inline int  city_rest_begin(city_rest* r) { return !pthread_mutex_init(&r->m, NULL) && !pthread_cond_init(&r->c, NULL); }
static inline void city_rest_ring(city_rest* r) { pthread_mutex_lock(&r->m); r->rung = 1; pthread_cond_signal(&r->c); pthread_mutex_unlock(&r->m); }
static inline int  city_rest_listen(city_rest* r, uint32_t ms)
{
    struct timespec t; clock_gettime(CLOCK_REALTIME, &t);
    t.tv_nsec += (long)(ms % 1000u) * 1000000L; t.tv_sec += ms / 1000u + t.tv_nsec / 1000000000L; t.tv_nsec %= 1000000000L;
    pthread_mutex_lock(&r->m);
    while (!r->rung && !pthread_cond_timedwait(&r->c, &r->m, &t)) {}
    const int rung = r->rung; r->rung = 0;
    pthread_mutex_unlock(&r->m);
    return rung;
}
#endif
/* the worker, after city_rest_begin: at most ms, not at all when there is something. 1 = it was woken */
static inline int city_rest_wait(city_rest* r, uint32_t ms, int (*news)(void))
{
    __atomic_store_n(&r->asleep, 1u, __ATOMIC_SEQ_CST);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    const int woken = news() || city_rest_listen(r, ms);
    __atomic_store_n(&r->asleep, 0u, __ATOMIC_SEQ_CST);
    return woken;
}
/* any thread, after it has put something there. A call into the system only when the worker sleeps, and once a sleep */
static inline void city_rest_wake(city_rest* r)
{
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (__atomic_load_n(&r->asleep, __ATOMIC_RELAXED) && __atomic_exchange_n(&r->asleep, 0u, __ATOMIC_SEQ_CST)) city_rest_ring(r);
}

/* How long next? Something was done or is on its way: REST_SHORT, as ever, and for REST_CALM more. Then as long as allowed */
enum { REST_SHORT = 5, REST_CALM = 100 };               /* ms */
static inline uint32_t city_rest_ms(uint64_t* busy_at, uint64_t now, int busy, uint32_t longest)   /* now, busy_at: us */
{
    if (busy) *busy_at = now;
    return longest <= REST_SHORT || now - *busy_at < REST_CALM * 1000ull ? REST_SHORT : longest;
}
/* what is owed for the time since the last round, in rounds of REST_SHORT: 1 at least, and not much more than the longest sleep brings */
static inline double city_rest_rounds(uint64_t us)
{
    const double n = (double)us / (REST_SHORT * 1000.0);
    return n < 1.0 ? 1.0 : n > 20.0 ? 20.0 : n;
}
#endif
