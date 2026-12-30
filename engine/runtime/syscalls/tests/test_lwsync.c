/* test_lwsync.c -- light mutexes and light condition variables, the PC's way (sys_lwsync.c with PS3_PC_SYNC, pc_lwmutex.c) against
 * the way before, and under load with threads that stop at the worst places. Passes when
 *   - every result of a list of calls is the same with PS3_PC_SYNC=0 and 1, and the sleepers are served in the same, right order;
 *   - no signal is lost (it would hang: a watchdog ends the test), no update under a mutex is lost, what goes into a queue comes out
 *     once, and no mutex, count of waiters or signal is left behind.
 * test_lwsync_faults.py builds it with faults put in on purpose: each must be found.
 *   clang -O2 -D_CRT_SECURE_NO_WARNINGS -I ../../../include -I ../../ppu test_lwsync.c ../../../libs/system/pc_lwmutex.c
 *         ../../../libs/game/inf1_film_threads.c ../../diag/ps3_syncstats.c -lsynchronization -o t.exe && t.exe */
static void pause_here(void);
#define LWSYNC_HERE() pause_here()
#ifdef _WIN32                           /* (the engine's build has a clock of its own for this trace) */
#include <time.h>
#define CLOCK_MONOTONIC 1
static int clock_gettime(int which, struct timespec* t) { (void)which; return timespec_get(t, TIME_UTC) ? 0 : -1; }
#endif
#ifndef LWSYNC
#define LWSYNC "../sys_lwsync.c"
#endif
#include LWSYNC

#define NID_LOCK 0x1573DC3Fu
#define NID_UNLOCK 0x1BC200F4u
#define NID_SIGNAL 0xEF87A695u
#define NID_SIGNAL_ALL 0xE9A1BD84u
enum { THREADS = 10, FREE = 0xFFFFFFFF, HANDED_OVER = 0xFFFFFFFD, E_PERM = 0x80010009, E_BUSY = 0x8001000A, E_TIME = 0x8001000B };
#define TLS(t) (0x8000u + (uint32_t)(t) * 0x100u)
#define MUTEX(i) (0x1000u + (uint32_t)(i) * 0x20u)
#define COND(i) (0x2000u + (uint32_t)(i) * 0x10u)

int ppu_pc_locks(uint32_t nid, ppu_context* c);
int inf1_film_threads_idle(const ppu_context* c);

static uint8_t s_memory[0x100000] __attribute__((aligned(128)));
uint8_t* vm_base = s_memory;
static volatile long s_line;
int spu_coh_is_reserved(uint32_t a) { (void)a; return 0; }
uint64_t spu_lockline_mask_ea(uint32_t ea) { (void)ea; return 1; }
void spu_lockline_lock_mask(uint64_t m) { (void)m; while (__atomic_exchange_n(&s_line, 1, __ATOMIC_ACQUIRE)) YieldProcessor(); }
void spu_lockline_unlock_mask(uint64_t m) { (void)m; __atomic_store_n(&s_line, 0, __ATOMIC_RELEASE); }
void spu_coh_notify_write_from_ppu(uint32_t a) { (void)a; }
void ppu_store_coh_notify(uint32_t a, uint32_t n) { (void)a; (void)n; }
void ppu_lean_st32(uint32_t ea, uint32_t v) { __atomic_store_n((uint32_t*)(vm_base + ea), __builtin_bswap32(v), __ATOMIC_RELEASE); }
void ppu_lean_st64(uint32_t ea, uint64_t v) { __atomic_store_n((uint64_t*)(vm_base + ea), __builtin_bswap64(v), __ATOMIC_RELEASE); }
uint32_t prx_resolve_export(uint32_t nid) { return nid; }
unsigned long long ps3_ms_now(void) { return GetTickCount64(); }
int ps3_host_core_scarce(void) { return 1; }
uint64_t pc_stats_frames(void) { return 0; }
int32_t ppu_thread_priority_of(uint64_t tid) { return tid >= 50 ? (int32_t)(1000 + (tid * 7) % 5) : 1000; }     /* 50..: five different ones */
void ps3_lim_full(ps3_lim* l, const char* f, ...) { (void)l; (void)f; }
void ps3_lim_set(ps3_lim* l, long v) { (void)l; (void)v; }

static lv2_syscall_table s_table;
static uint64_t s_bad, s_syscalls;
static const char* volatile s_phase = "start";
#define CHECK(x) do { if (!(x)) { if (__atomic_fetch_add(&s_bad, 1, __ATOMIC_RELAXED) < 10) fprintf(stderr, "line %d (%s): %s\n", __LINE__, s_phase, #x); } } while (0)

void lv2_syscall(ppu_context* c)
{
    __atomic_add_fetch(&s_syscalls, 1, __ATOMIC_RELAXED);
    c->gpr[3] = (uint64_t)s_table.handlers[c->gpr[11]](c);
}
static int64_t sys(ppu_context* c, int num, uint64_t a, uint64_t b, uint64_t d, uint64_t e)
{
    c->gpr[3] = a; c->gpr[4] = b; c->gpr[5] = d; c->gpr[6] = e; c->gpr[11] = (uint64_t)num;
    lv2_syscall(c);
    return (int32_t)c->gpr[3];
}

/* ---- pauses ---- */
static int s_pauses;                    /* one of so many times a thread stops */
static __declspec(thread) uint32_t t_rand;
static uint32_t rnd(void) { t_rand = t_rand * 1664525u + 1013904223u; return t_rand >> 8; }
static void pause_here(void)
{
    if (!s_pauses || rnd() % (uint32_t)s_pauses) return;
    const uint32_t how = rnd() % 16;
    if (how == 0) Sleep(1);
    else if (how < 5) SwitchToThread();
    else for (uint32_t i = rnd() % 3000; i; i--) YieldProcessor();
}

/* ---- the library's side ---- */
static uint32_t ld(uint32_t ea) { return __builtin_bswap32(__atomic_load_n((uint32_t*)(vm_base + ea), __ATOMIC_ACQUIRE)); }
static void start_thread(ppu_context* c, int t)
{
    memset(c, 0, sizeof *c);
    c->gpr[13] = TLS(t) + 0x7030u;
    c->thread_id = (uint64_t)t;
    ppu_lean_st32(TLS(t) + 4, 0x100u + (uint32_t)t);
    t_rand = 12345u + (uint32_t)t * 7919u;
}
static uint32_t me(const ppu_context* c) { return 0x100u + (uint32_t)c->thread_id; }
static uint32_t call(ppu_context* c, uint32_t nid, uint32_t a, uint64_t b)
{
    c->gpr[3] = a; c->gpr[4] = b;
    return ppu_pc_locks(nid, c) ? (uint32_t)c->gpr[3] : 0xDEADu;
}
static uint32_t lock_(ppu_context* c, uint32_t m) { return call(c, NID_LOCK, m, 0); }
static uint32_t unlock_(ppu_context* c, uint32_t m) { return call(c, NID_UNLOCK, m, 0); }
static void waiting(uint32_t m, int d)
{
    uint64_t* const p = (uint64_t*)(vm_base + m);
    uint64_t was = __atomic_load_n(p, __ATOMIC_ACQUIRE);
    for (;;) {
        const uint64_t v = __builtin_bswap64(was);
        const uint64_t next = (v & 0xFFFFFFFF00000000ull) | (uint32_t)((uint32_t)v + (uint32_t)d);
        if (__atomic_compare_exchange_n(p, &was, __builtin_bswap64(next), 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return;
    }
}
/* sys_lwcond_signal of the library, for what the PC code leaves to it */
static void signal_(ppu_context* c, uint32_t cond, int library)
{
    const uint32_t m = ld(cond), id = ld(cond + 4), mid = ld(m + 0x10);
    pause_here();
    if (!library) { const uint32_t r = call(c, NID_SIGNAL, cond, 0); if (r != 0xDEADu) { CHECK(r == 0); return; } }
    if (ld(m) == me(c)) {
        waiting(m, 1);
        if (sys(c, 115, id, mid, 0xFFFFFFFFu, 1)) waiting(m, -1);
        return;
    }
    uint32_t want = __builtin_bswap32(FREE);
    if (!__atomic_compare_exchange_n((uint32_t*)(vm_base + m), &want, __builtin_bswap32(me(c)), 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        CHECK(sys(c, 115, id, mid, 0xFFFFFFFFu, 2) == 0);
        return;
    }
    waiting(m, 1);
    ppu_lean_st32(m, HANDED_OVER);
    const int64_t r = sys(c, 115, id, mid, 0xFFFFFFFFu, 3);
    if (r) {
        CHECK(r == (int32_t)CELL_ENOENT);
        waiting(m, -1);
        ppu_lean_st32(m, me(c));
        CHECK(unlock_(c, m) == 0);
    }
}
static void signal_all_(ppu_context* c, uint32_t cond)
{
    const uint32_t m = ld(cond), id = ld(cond + 4), mid = ld(m + 0x10);
    const uint32_t r = call(c, NID_SIGNAL_ALL, cond, 0);
    if (r != 0xDEADu) { CHECK(r == 0); return; }
    if (ld(m) == me(c)) {
        const int64_t n = sys(c, 116, id, mid, 1, 0);
        CHECK(n >= 0);
        if (n > 0) waiting(m, (int)n);
    } else CHECK(sys(c, 116, id, mid, 2, 0) >= 0);
}
static uint32_t wait_(ppu_context* c, uint32_t cond, uint64_t us)
{
    const uint32_t m = ld(cond), deep = ld(m + 0xC);
    CHECK(ld(m) == me(c));
    ppu_lean_st32(m + 0xC, 0);
    ppu_lean_st32(m, HANDED_OVER);
    const uint32_t r = (uint32_t)sys(c, 113, ld(cond + 4), ld(m + 0x10), us, 0);
    if (r == 0) {
        waiting(m, -1);
        CHECK(ld(m) == HANDED_OVER);
        ppu_lean_st32(m, me(c));
    } else {
        CHECK(r == E_BUSY || (us && r == E_TIME));
        CHECK(lock_(c, m) == 0);
    }
    ppu_lean_st32(m + 0xC, deep);
    return r == E_BUSY ? 0 : r;
}
static void new_mutex(ppu_context* c, int i, uint32_t protocol)
{
    ppu_lean_st32(MUTEX(i), FREE); ppu_lean_st32(MUTEX(i) + 4, 0);
    ppu_lean_st32(MUTEX(i) + 8, 0x10 | protocol); ppu_lean_st32(MUTEX(i) + 0xC, 0);
    CHECK(sys(c, 95, MUTEX(i) + 0x10, protocol, MUTEX(i), 0) == 0);
}
static void new_cond(ppu_context* c, int i, int mutex)
{
    ppu_lean_st32(COND(i), MUTEX(mutex));
    CHECK(sys(c, 111, COND(i) + 4, ld(MUTEX(mutex) + 0x10), COND(i), 0) == 0);
}
/* nothing is left behind, and both can be destroyed */
static void end_mutex(ppu_context* c, int i)
{
    const lwmutex* const m = find_mtx(ld(MUTEX(i) + 0x10));
    CHECK(m && !m->sq && m->lwcond_waiters == 0);
    if (ld(MUTEX(i)) == HANDED_OVER) CHECK(m->signaled == 1);     /* the last unlock went through the system with nobody there */
    else CHECK(ld(MUTEX(i)) == FREE && m->signaled == 0);
    CHECK(ld(MUTEX(i) + 4) == 0);
    CHECK(ld(MUTEX(i) + 0xC) == 0);
    if (m && m->lwcond_waiters == 0) CHECK(sys(c, 96, ld(MUTEX(i) + 0x10), 0, 0, 0) == 0);
}
static void end_cond(ppu_context* c, int i)
{
    const lwcond* const k = find_cnd(ld(COND(i) + 4));
    CHECK(k && !k->sq && k->lwmutex_waiters == 0);
    if (k && k->lwmutex_waiters == 0) CHECK(sys(c, 112, ld(COND(i) + 4), 0, 0, 0) == 0);
}

typedef void (*thread_fn)(ppu_context* c, int t);
typedef struct { thread_fn fn; int t; } start;
static DWORD WINAPI entry(LPVOID p)
{
    const start s = *(start*)p;
    ppu_context c;
    start_thread(&c, s.t);
    s.fn(&c, s.t);
    return 0;
}
static HANDLE s_thread[32];
static start s_start[32];
static void go(int k, thread_fn fn, int t) { s_start[k].fn = fn; s_start[k].t = t; s_thread[k] = CreateThread(NULL, 0, entry, &s_start[k], 0, NULL); }
static void join(int n) { for (int k = 0; k < n; k++) { WaitForSingleObject(s_thread[k], INFINITE); CloseHandle(s_thread[k]); } }
static int length(waiter* const* q) { AcquireSRWLockExclusive(&s_lock); int n = 0; for (const waiter* w = *q; w; w = w->next) n++; ReleaseSRWLockExclusive(&s_lock); return n; }

/* ---- 1. results and order, before and now ---- */
static int64_t s_result[2][256];
static int s_results;
#define RESULT(x) (s_result[side][s_results++] = (int64_t)(x))
static int s_order_at, s_served[32];
static void sleeper_mutex(ppu_context* c, int t) { CHECK(lock_(c, MUTEX(0)) == 0); s_served[s_order_at++] = t; CHECK(unlock_(c, MUTEX(0)) == 0); }
static void sleeper_cond(ppu_context* c, int t) { CHECK(lock_(c, MUTEX(0)) == 0); CHECK(wait_(c, COND(0), 0) == 0); s_served[s_order_at++] = t; CHECK(unlock_(c, MUTEX(0)) == 0); }
static void sleeper_raw(ppu_context* c, int t)       /* only the system's half: mode 2 ends in EBUSY */
{
    s_served[t % 32] = (int)sys(c, 113, ld(COND(0) + 4), ld(MUTEX(0) + 0x10), 0, 0);
}
static void ringer(ppu_context* c, int t)            /* calls a sleeper for nothing, as Windows may do: it has to sleep on */
{
    (void)c; (void)t;
    const lwmutex* const m = find_mtx(ld(MUTEX(0) + 0x10));
    for (int i = 0; i < 30; i++) {
        AcquireSRWLockExclusive(&s_lock);
        if (m->sq) { if (s_pc) WakeByAddressSingle((PVOID)&m->sq->woken); else WakeConditionVariable(&m->sq->cv); }
        ReleaseSRWLockExclusive(&s_lock);
        Sleep(1);
    }
}
static int64_t served(int n) { int64_t v = 0; for (int i = 0; i < n; i++) v = v * 11 + (s_served[i] - 50); return v; }
/* who comes first: the lowest number of ppu_thread_priority_of, the oldest among equals */
static int64_t expected(int n, int fifo)
{
    int left[16], out[16];
    for (int i = 0; i < n; i++) left[i] = 50 + i;
    for (int i = 0; i < n; i++) {
        int best = -1;
        for (int k = 0; k < n; k++)
            if (left[k] && (best < 0 || (!fifo && ppu_thread_priority_of((uint64_t)left[k]) < ppu_thread_priority_of((uint64_t)left[best])))) best = k;
        out[i] = left[best]; left[best] = 0;
    }
    int64_t v = 0;
    for (int i = 0; i < n; i++) v = v * 11 + (out[i] - 50);
    return v;
}
static void rules(int side, uint32_t protocol)
{
    ppu_context c;
    start_thread(&c, 1);
    new_mutex(&c, 0, protocol);
    new_cond(&c, 0, 0);
    const uint32_t mid = ld(MUTEX(0) + 0x10), cid = ld(COND(0) + 4);
    lwmutex* const m = find_mtx(mid);
    lwcond* const k = find_cnd(cid);
    /* nobody waits */
    for (uint32_t mode = 0; mode <= 4; mode++) {
        RESULT(sys(&c, 115, cid, mid, 0xFFFFFFFFu, mode));
        RESULT(sys(&c, 115, cid, mid, 77, mode));               /* a named thread that does not wait */
        RESULT(sys(&c, 115, cid + 1, mid, 0xFFFFFFFFu, mode));  /* no such condition */
        RESULT(sys(&c, 115, cid, mid + 1, 0xFFFFFFFFu, mode));  /* no such mutex */
        RESULT(sys(&c, 116, cid, mid, mode, 0));
        RESULT(sys(&c, 116, cid + 1, mid, mode, 0));
        RESULT(sys(&c, 116, cid, mid + 1, mode, 0));
    }
    RESULT(sys(&c, 95, 0x3000, 7, 0, 0));
    RESULT(sys(&c, 113, cid + 1, mid, 1000, 0));
    RESULT(sys(&c, 113, cid, mid + 1, 1000, 0));
    RESULT(sys(&c, 97, mid + 1, 0, 0, 0));
    RESULT(sys(&c, 98, mid + 1, 0, 0, 0));
    RESULT(sys(&c, 99, mid + 1, 0, 0, 0));
    /* time limits */
    RESULT(sys(&c, 99, mid, 0, 0, 0));                          /* nothing left there: busy */
    LARGE_INTEGER f, a, b;
    QueryPerformanceFrequency(&f); QueryPerformanceCounter(&a);
    RESULT(sys(&c, 97, mid, 20000, 0, 0));
    QueryPerformanceCounter(&b);
    double ms = (double)(b.QuadPart - a.QuadPart) * 1e3 / (double)f.QuadPart;
    CHECK(ms >= 19.9 && ms < 300);
    go(0, ringer, 40);
    QueryPerformanceCounter(&a);
    RESULT(sys(&c, 97, mid, 25000, 0, 0));
    QueryPerformanceCounter(&b);
    join(1);
    ms = (double)(b.QuadPart - a.QuadPart) * 1e3 / (double)f.QuadPart;
    CHECK(ms >= 24.9 && ms < 300);
    RESULT(sys(&c, 98, mid, 0, 0, 0));                          /* leaves a signal .. */
    RESULT(sys(&c, 97, mid, 20000, 0, 0));                      /* .. that the next one takes */
    RESULT(sys(&c, 117, mid, 0, 0, 0));
    RESULT(sys(&c, 99, mid, 0, 0, 0));
    RESULT(sys(&c, 97, mid, 20000, 0, 0));
    CHECK(lock_(&c, MUTEX(0)) == 0);
    CHECK(lock_(&c, MUTEX(0)) == 0);                            /* recursive */
    RESULT(wait_(&c, COND(0), 5000));
    RESULT(ld(MUTEX(0) + 0xC));
    RESULT(unlock_(&c, MUTEX(0))); RESULT(unlock_(&c, MUTEX(0))); RESULT(unlock_(&c, MUTEX(0)));
    /* the order: eight threads queue one after the other */
    CHECK(lock_(&c, MUTEX(0)) == 0);
    s_order_at = 0;
    for (int i = 0; i < 8; i++) { go(i, sleeper_mutex, 50 + i); while (length(&m->sq) != i + 1) Sleep(0); }
    RESULT(sys(&c, 96, mid, 0, 0, 0));                          /* a mutex with sleepers cannot go */
    CHECK(unlock_(&c, MUTEX(0)) == 0);
    join(8);
    RESULT(served(8));
    CHECK(served(8) == expected(8, protocol == SYNC_FIFO));
    for (int way = 0; way < 4; way++) {
        s_order_at = 0;
        for (int i = 0; i < 8; i++) { go(i, sleeper_cond, 50 + i); while (length(&k->sq) != i + 1) Sleep(0); }
        RESULT(sys(&c, 112, cid, 0, 0, 0));
        if (way == 0) for (int i = 0; i < 8; i++) { signal_(&c, COND(0), 0); while (s_order_at != i + 1 || ld(MUTEX(0)) != FREE) Sleep(0); }
        else {
            CHECK(lock_(&c, MUTEX(0)) == 0);
            if (way == 3) signal_all_(&c, COND(0));
            else for (int i = 0; i < 8; i++) signal_(&c, COND(0), way == 2);
            CHECK(length(&k->sq) == 0 && length(&m->sq) == 8 && s_order_at == 0);     /* all moved, none runs into the mutex */
            CHECK(unlock_(&c, MUTEX(0)) == 0);
        }
        join(8);
        RESULT(served(8));
        CHECK(served(8) == expected(8, protocol == SYNC_FIFO));
    }
    /* mode 2 of the system: awake at once, with EBUSY; one by one, by name, and all */
    for (int i = 0; i < 6; i++) { go(i, sleeper_raw, 50 + i); while (length(&k->sq) != i + 1) Sleep(0); }
    RESULT(sys(&c, 115, cid, mid, 53, 2));
    RESULT(sys(&c, 115, cid, mid, 53, 2));
    RESULT(sys(&c, 115, cid, mid, 0xFFFFFFFFu, 2));
    RESULT(sys(&c, 116, cid, mid, 2, 0));
    join(6);
    for (int i = 0; i < 6; i++) RESULT(s_served[50 % 32 + i]);
    m->signaled = 0;                                            /* six waits have given the mutex back that nobody had */
    end_cond(&c, 0);
    end_mutex(&c, 0);
}

/* ---- 2. under load ---- */
enum { ROOM = 4 };
static int s_rounds, s_timed;
static struct { int n; uint64_t in, out, left; } s_queue[2];   /* only touched under its mutex */
static volatile LONG s_makers;
/* makers fill two small queues, takers empty them: conditions "not empty" and "not full" on one mutex each */
static void maker(ppu_context* c, int t)
{
    for (int n = 0; n < s_rounds; n++) {
        const int q = (int)(rnd() & 1), deep = rnd() % 4 == 0;
        CHECK(lock_(c, MUTEX(q)) == 0);
        if (deep) CHECK(lock_(c, MUTEX(q)) == 0);
        while (s_queue[q].n == ROOM) wait_(c, COND(2 * q + 1), s_timed ? 300 + rnd() % 1500 : 0);
        CHECK(ld(MUTEX(q)) == me(c) && ld(MUTEX(q) + 0xC) == (uint32_t)deep);
        s_queue[q].n++;
        s_queue[q].in += (uint64_t)(n + 1) * (uint64_t)(t + 1);
        const int held = rnd() & 1;
        if (held) signal_(c, COND(2 * q), rnd() % 4 == 0);
        if (deep) CHECK(unlock_(c, MUTEX(q)) == 0);
        s_queue[q].left += (uint64_t)(n + 1) * (uint64_t)(t + 1);
        CHECK(unlock_(c, MUTEX(q)) == 0);
        if (!held) signal_(c, COND(2 * q), rnd() % 4 == 0);
        pause_here();
    }
    if (!InterlockedDecrement(&s_makers))
        for (int q = 0; q < 2; q++) {
            CHECK(lock_(c, MUTEX(q)) == 0);
            if (q) signal_all_(c, COND(2 * q));
            CHECK(unlock_(c, MUTEX(q)) == 0);
            if (!q) signal_all_(c, COND(2 * q));
        }
}
static void taker(ppu_context* c, int t)
{
    const int q = t & 1;
    for (;;) {
        CHECK(lock_(c, MUTEX(q)) == 0);
        while (!s_queue[q].n && s_makers) wait_(c, COND(2 * q), s_timed ? 300 + rnd() % 1500 : 0);
        if (!s_queue[q].n) { CHECK(unlock_(c, MUTEX(q)) == 0); return; }
        s_queue[q].n--;
        s_queue[q].out++;
        CHECK(ld(MUTEX(q)) == me(c));
        signal_(c, COND(2 * q + 1), rnd() % 4 == 0);
        CHECK(unlock_(c, MUTEX(q)) == 0);
        pause_here();
    }
}
static void load_run(const char* name, int rounds, int timed, int pauses, int spin, uint32_t protocol)
{
    ppu_context c;
    start_thread(&c, 0);
    s_phase = name; s_rounds = rounds; s_timed = timed; s_pauses = pauses; s_makers = THREADS / 2;
    LARGE_INTEGER f, a, b;
    QueryPerformanceFrequency(&f);
    s_spin_ticks = (uint64_t)spin * (uint64_t)f.QuadPart / 1000000u;
    memset(s_queue, 0, sizeof s_queue);
    for (int q = 0; q < 2; q++) { new_mutex(&c, q, protocol); new_cond(&c, 2 * q, q); new_cond(&c, 2 * q + 1, q); }
    const uint64_t before = s_syscalls;
    QueryPerformanceCounter(&a);
    for (int k = 0; k < THREADS; k++) go(k, k < THREADS / 2 ? maker : taker, k + 1);
    join(THREADS);
    QueryPerformanceCounter(&b);
    s_pauses = 0;
    uint64_t in = 0, left = 0, out = 0, want = 0;
    for (int q = 0; q < 2; q++) { in += s_queue[q].in; left += s_queue[q].left; out += s_queue[q].out; CHECK(s_queue[q].n == 0); }
    for (int t = 1; t <= THREADS / 2; t++) want += (uint64_t)(t + 1) * (uint64_t)rounds * (uint64_t)(rounds + 1) / 2;
    CHECK(in == want && left == want);
    CHECK(out == (uint64_t)rounds * (THREADS / 2));
    for (int k = 0; k < 4; k++) end_cond(&c, k);
    for (int q = 0; q < 2; q++) end_mutex(&c, q);
    printf("%-46s %7.0f ms, %.2f system calls an item\n", name, (double)(b.QuadPart - a.QuadPart) * 1e3 / (double)f.QuadPart, (double)(s_syscalls - before) / (double)(rounds * (THREADS / 2)));
}
/* two threads hand one turn to and fro: each signal lost is the end */
static int s_turn;
static void player(ppu_context* c, int t)
{
    for (int n = 0; n < s_rounds; n++) {
        CHECK(lock_(c, MUTEX(0)) == 0);
        while (s_turn != t) wait_(c, COND(t), 0);
        s_turn = !t;
        if (n & 1) { signal_(c, COND(!t), 0); CHECK(unlock_(c, MUTEX(0)) == 0); }
        else { CHECK(unlock_(c, MUTEX(0)) == 0); signal_(c, COND(!t), 0); }
    }
}
static void pair_run(const char* name, int rounds, int pauses, int spin)
{
    ppu_context c;
    start_thread(&c, 2);
    LARGE_INTEGER f, a, b;
    QueryPerformanceFrequency(&f);
    s_phase = name; s_rounds = rounds; s_turn = 0; s_pauses = pauses;
    s_spin_ticks = (uint64_t)spin * (uint64_t)f.QuadPart / 1000000u;
    new_mutex(&c, 0, SYNC_PRIORITY); new_cond(&c, 0, 0); new_cond(&c, 1, 0);
    QueryPerformanceCounter(&a);
    go(0, player, 0); go(1, player, 1);
    join(2);
    QueryPerformanceCounter(&b);
    s_pauses = 0;
    end_cond(&c, 0); end_cond(&c, 1); end_mutex(&c, 0);
    printf("%-46s %7.0f ms, %.2f us a turn\n", name, (double)(b.QuadPart - a.QuadPart) * 1e3 / (double)f.QuadPart, (double)(b.QuadPart - a.QuadPart) * 1e6 / (double)f.QuadPart / (2.0 * rounds));
}

/* ---- 3. which signals of the film manager's step are left out ---- */
static void films(void)
{
    enum { TOC = 0x40000, A = 0x41000 + 32092, B = 0x60000, MANAGER = 0x50000, FILM = 0x70000 };
    ppu_context c;
    s_phase = "films";
    start_thread(&c, 1);
    c.gpr[2] = TOC + 32092; c.gpr[24] = MANAGER;
    ppu_lean_st32(TOC, A);
    ppu_lean_st32(A - 32560, B);
    const uint32_t states[4] = { 1, 2, 4, 0 };
    for (int i = 0; i < 4; i++) ppu_lean_st32(B + 768 + 4 * (uint32_t)i, states[i]);
    ppu_lean_st32(MANAGER + 0x80, MANAGER); ppu_lean_st32(MANAGER + 0x90, MANAGER);
    t_rand = 99;
    int left_out = 0;
    for (int n = 0; n < 200000; n++) {
        int film = 0, loader = 0, player_ = 0;
        const int may = (int)(rnd() & 1);
        vm_base[MANAGER + 0x3B] = (uint8_t)may;
        for (uint32_t s = 0; s < 5; s++) {
            const int many = rnd() % 3 ? 0 : (int)(rnd() % 4);
            uint32_t at = MANAGER + 0x50 + 8 * s;
            for (int i = 0; i < many; i++) {
                const uint32_t f = FILM + 0x100u * (uint32_t)film++;
                const int stops = rnd() % 6 == 0, plays = rnd() % 4 == 0;
                ppu_lean_st32(at, f);
                ppu_lean_st32(f + 0x54, stops ? 1u << (rnd() % 32) : 0);
                vm_base[f + 0x2C] = (uint8_t)plays;
                at = f + 0x14;
                if ((s == 1 || s == 2) && stops) loader = 1;
                if (s == 1 && plays) player_ = 1;
            }
            ppu_lean_st32(at, 0);
            if ((s == 4 || s == 0) && many) loader = 1;
            if (s == 3 && many && may) loader = 1;
        }
        c.lr = 0x00188090; CHECK(inf1_film_threads_idle(&c) == !loader);
        c.lr = 0x0018809C; CHECK(inf1_film_threads_idle(&c) == !player_);
        c.lr = 0x00188000; CHECK(inf1_film_threads_idle(&c) == 0);      /* any other signal stays */
        left_out += !loader;
    }
    CHECK(left_out > 1000);
    ppu_lean_st32(MANAGER + 0x90, 0);
    c.lr = 0x0018809C; CHECK(inf1_film_threads_idle(&c) == 0);
}

static DWORD WINAPI watchdog(LPVOID p)
{
    (void)p;
    const char* at = s_phase;
    for (int same = 0;; ) {
        Sleep(100);
        same = at == s_phase ? same + 1 : 0;
        at = s_phase;
        if (same > 120) { fprintf(stderr, "FAILED: hangs in \"%s\" (a wake-up is lost)\n", at); fflush(stderr); TerminateProcess(GetCurrentProcess(), 2); }
    }
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    CreateThread(NULL, 0, watchdog, NULL, 0, NULL);
    /* Both ways are off for a player until they have been played; what is tested here is what they do when they are on */
    _putenv_s("PS3_PC_SYNC", ""); _putenv_s("PS3_PC_SYNC_SPIN_US", "");
    sys_lwsync_register(&s_table);
    CHECK(s_pc == 0 && s_spin_ticks == 0);
    _putenv_s("PS3_PC_SYNC", "1"); _putenv_s("PS3_PC_FILM_CALLS", "1");
    sys_lwsync_register(&s_table);
    CHECK(s_pc == 1 && s_spin_ticks == 0);
    for (uint32_t protocol = SYNC_FIFO; protocol <= SYNC_PRIORITY; protocol++) {
        int n[2];
        for (int side = 0; side < 2; side++) {
            s_phase = side ? "rules, now" : "rules, before";
            s_pc = side; s_results = 0;
            rules(side, protocol);
            n[side] = s_results;
        }
        CHECK(n[0] == n[1]);
        for (int i = 0; i < n[0]; i++)
            if (s_result[0][i] != s_result[1][i]) { CHECK(!"the same result"); fprintf(stderr, "  result %d: before %llX, now %llX\n", i, (long long)s_result[0][i], (long long)s_result[1][i]); }
        printf("protocol %u: %d results, before and now\n", protocol, n[0]);
    }
    films();
    s_pc = 0; pair_run("a turn to and fro, as before", 20000, 0, 0);
    s_pc = 1; pair_run("a turn to and fro, now", 20000, 0, 0);
    pair_run("a turn to and fro, now, with pauses", 1500, 6, 0);
    pair_run("a turn to and fro, now, pauses and a look", 1500, 6, 6);
    s_pc = 0; load_run("queues, as before", 12000, 0, 0, 0, SYNC_PRIORITY);
    s_pc = 1; load_run("queues, now", 12000, 0, 0, 0, SYNC_PRIORITY);
    load_run("queues, now, with pauses", 500, 0, 6, 0, SYNC_PRIORITY);
    load_run("queues, now, first in first out, pauses", 500, 0, 6, 0, SYNC_FIFO);
    load_run("queues, now, pauses and a look", 500, 0, 6, 6, SYNC_PRIORITY);
    load_run("queues, now, time limits and pauses", 400, 1, 3, 0, SYNC_PRIORITY);
    ps3_sync_begin();
    load_run("queues, now, counted (PS3_SYNC_STATS)", 5000, 0, 0, 0, SYNC_PRIORITY);
    s_phase = "end";
    if (s_bad) { fprintf(stderr, "FAILED: %llu checks\n", (unsigned long long)s_bad); return 1; }
    printf("passed\n");
    return 0;
}
