/* test_coh_quick.c -- is a reservation ever kept although its line was stored into? (spu_coherency.c, PS3_COH_QUICK)
 *
 *   test_coh_quick.exe [seconds] [threads] [seed]      PS3_COH_QUICK=0: the old way, which has to pass as well
 *   test_coh_quick.exe bench                           what a store into such a line costs, with as many threads and SPUs known as in the game
 *
 * Every thread is by turns a thread of the game (lwarx, a look at the rest of the line, stwcx.; plain stores, also into the line it has
 * reserved itself) and an SPU (GETLLAR as in spu_channels.c, then PUTLLC, a wait for the lost reservation, or a DMA PUT into its own line).
 * There are few lines, and most share a stripe of the lock and a flag. What has to hold, looked at with the line's stripe held, so exactly:
 *   - a reservation still valid: every word others may write is what its owner read when it reserved. Else a stwcx. or a PUTLLC would succeed
 *     on old values, and an SPU that waits for the loss would sleep for good
 *   - an SPU's reservation gone, and not by itself: its event is there
 *   - a line read without the lock is never half old, half new; nothing is lost that is counted under the lock
 *   - a sleeper that counts itself and then reads the line hears of every store after that
 * Half of the time threads pause at random where the order of two steps counts (COH_HERE), half of the time they run at full speed: a missing
 * fence shows only there. Build: clang-cl /O2 /MT -march=x86-64-v2 -I engine/include -I engine/runtime/spu -I engine/runtime/ppu */
#define _CRT_SECURE_NO_WARNINGS
#include <stdint.h>
#include <intrin.h>
static void pause_here(void);
#define COH_HERE() pause_here()
#define PS3_MV_DEF(type, name, dims, init) type name dims init;
#ifndef COH_SOURCE
#define COH_SOURCE "../spu_coherency.c"
#endif
#include COH_SOURCE
#include <string.h>

/* ---- stand-ins ---- */
static uint8_t* mem;
uint8_t* vm_base;
volatile int g_spu_jobrec_mode; int g_dm1_on;
void spu_ch_wake(spu_context* c) { (void)c; }
void spu_ch_wake_sync(spu_context* c) { (void)c; }
void ps3_lim_set(ps3_lim* l, long v) { (void)l; (void)v; }
void ps3_lim_full(ps3_lim* l, const char* f, ...) { (void)l; (void)f; printf("a table is full\n"); exit(2); }

enum { LINES = 6, THREADS = 12, W_CAS = 0, W_OWN = 1, W_COUNT = 29, W_PAIR = 30, WORDS = 32 };      /* the words of a line; W_OWN + thread */
static uint32_t s_line[LINES];
static volatile long s_stop, s_pauses, s_bad;
static struct { volatile long n; char pad[60]; } s_noted[LINES];
typedef struct { uint32_t rnd, id; uint64_t rounds, kept, lost, stores, walks, swaps, puts; uint32_t pair, own[LINES]; uint64_t counted[LINES]; char pad[64]; } me_t;
static me_t s_me[THREADS];
static __declspec(thread) me_t* me;
static uint32_t rnd(uint32_t n) { uint32_t x = me->rnd; x ^= x << 13; x ^= x >> 17; x ^= x << 5; me->rnd = x; return x % n; }
static void burn(uint32_t ticks) { const uint64_t end = __rdtsc() + ticks; while (__rdtsc() < end) _mm_pause(); }
static void pause_here(void)
{
    if (!me || !s_pauses) return;
    const uint32_t x = rnd(256);
    if (x < 16) burn(rnd(x ? 6000u : 200000u));
}
static void wrong(const char* what, uint32_t l, int word, uint32_t was, uint32_t is)
{
    if (_InterlockedIncrement(&s_bad) <= 4) printf("WRONG: %s (thread %u, line %u, word %d: read %u, now %u)\n", what, me->id, l, word, was, is);
    s_stop = 1;
}
#define AT(l, w) ((volatile uint32_t*)(void*)(mem + s_line[l]))[w]
static uint32_t line_note(uint32_t line) { for (int l = 0; l < LINES; l++) if (s_line[l] == line) _InterlockedIncrement(&s_noted[l].n); return 0; }
static void line_wake(uint32_t who) { (void)who; }

/* the stores a line gets, its stripe held: one that is counted, one in two halves, the thread's own word */
static void stores(uint32_t l)
{
    const uint32_t x = me->id << 24 | (++me->pair & 0xFFFFFFu);
    AT(l, W_PAIR) = x;
    AT(l, W_COUNT) = AT(l, W_COUNT) + 1; me->counted[l]++;
    AT(l, W_OWN + me->id) = ++me->own[l];
    AT(l, W_PAIR + 1) = x;
    me->stores++;
}
static void game_store(uint32_t l)
{
    const uint64_t m = spu_lockline_mask_ea(s_line[l]);
    spu_lockline_lock_mask(m);
    if (rnd(2)) stores(l);
    else { AT(l, W_OWN + me->id) = ++me->own[l]; me->stores++; }
    spu_coh_notify_write_from_ppu(s_line[l] + 4 * (W_OWN + me->id));
    spu_lockline_unlock_mask(m);
}
/* -1 = all words but this thread's own are as they were */
static int differs(uint32_t l, const uint32_t* was) { for (int w = 0; w < WORDS; w++) if (w != W_OWN + (int)me->id && AT(l, w) != was[w]) return w; return -1; }

static void as_thread(void)
{
    const uint32_t l = rnd(LINES), ea = s_line[l];
    if (rnd(3) == 0) { game_store(l); return; }
    uint32_t was[WORDS];
    const uint32_t old = AT(l, W_CAS);
    spu_coh_ppu_reserve(ea);
    for (int w = 0; w < WORDS; w++) was[w] = AT(l, w);
    was[W_CAS] = old;
    for (uint32_t k = rnd(3); k; k--) {
        if (rnd(4) == 0) {                                  /* its own stores leave its reservation alone, in this line and in the others */
            const uint32_t to = rnd(2) ? l : rnd(LINES);
            if (to != l) game_store(to);
            else {
                const uint64_t m = spu_lockline_mask_ea(ea);
                spu_lockline_lock_mask(m);
                AT(l, W_OWN + me->id) = ++me->own[l]; me->stores++;
                spu_coh_notify_write_from_ppu(ea);
                spu_lockline_unlock_mask(m);
            }
        } else if (s_pauses) burn(rnd(3000));
    }
    const uint64_t m = spu_lockline_mask_ea(ea);
    spu_lockline_lock_mask(m);
    if (spu_coh_ppu_holds(ea)) {
        const int w = differs(l, was);
        if (w > W_CAS) wrong("a thread's reservation was kept", l, w, was[w], AT(l, w));
        me->kept++;
        const int ok = _InterlockedCompareExchange((volatile long*)&AT(l, W_CAS), (long)(old + 1), (long)old) == (long)old;
        spu_coh_ppu_drop();
        if (ok) { me->swaps++; spu_coh_notify_write_from_ppu(ea); }
    } else { me->lost++; spu_coh_ppu_drop(); }
    spu_lockline_unlock_mask(m);
}

static void as_spu(spu_context* c)
{
    const uint32_t l = rnd(LINES), ea = s_line[l];
    uint32_t was[WORDS];
    spu_ev_ack(c, SPU_EVENT_LR);
    /* GETLLAR, as spu_channels.c has it */
    SPU_RESV_DROP(c);
    spu_coh_reserve(c, ea);
    for (;;) {
        const uint32_t q = spu_lockline_read_begin(ea);
        for (int w = 0; w < WORDS; w++) was[w] = AT(l, w);
        if (!spu_lockline_read_valid(ea, q)) continue;
        if (was[W_PAIR] != was[W_PAIR + 1]) wrong("a line half old, half new", l, W_PAIR, was[W_PAIR], was[W_PAIR + 1]);
        SPU_RESV_SET(c, ea, 1);
        spu_coh_published(ea);
        if (spu_lockline_read_valid(ea, q) || !SPU_RESV_VALID(c)) break;
        if (s_stop) return;
    }
    const uint32_t then = rnd(4);
    const uint64_t m = spu_lockline_mask_ea(ea);
    if (then == 0) {                                        /* a DMA PUT into the line it has reserved: its own reservation stays */
        spu_lockline_lock_mask(m);
        AT(l, W_OWN + me->id) = ++me->own[l]; me->stores++;
        spu_coh_notify_write_except(ea, c);
        spu_lockline_unlock_mask(m);
    }
    if (then == 1 && rnd(4) == 0) game_store(rnd(LINES));   /* the thread behind it stores somewhere: takes this reservation away if it is the line */
    for (uint32_t looks = then == 3 ? 1 + rnd(20) : 1; looks; looks--) {
        if (s_pauses || looks > 1) burn(rnd(4000));
        spu_lockline_lock_mask(m);
        const int valid = SPU_RESV_VALID(c);
        if (valid) {
            const int w = differs(l, was);
            if (w >= 0) wrong("an SPU's reservation was kept", l, w, was[w], AT(l, w));
        } else if (!(spu_ev_get(c) & SPU_EVENT_LR)) wrong("an SPU lost its reservation and was not told", l, 0, 0, 0);
        if (!valid) { me->lost++; spu_lockline_unlock_mask(m); return; }
        if (looks == 1) {                                   /* PUTLLC */
            me->kept++; me->puts++;
            stores(l);
            SPU_RESV_DROP(c);
            spu_coh_notify_write(ea);
        }
        spu_lockline_unlock_mask(m);
    }
}
/* pc_line_wait.c's half: count itself, full fence, read the line; from then on each change has to be told */
static void as_sleeper(void)
{
    const uint32_t l = rnd(LINES);
    const uint64_t m = spu_lockline_mask_ea(s_line[l]);
    __atomic_fetch_add(g_spu_line_waiters, 1u, __ATOMIC_SEQ_CST);
    const long told = s_noted[l].n;
    const uint32_t x = AT(l, W_COUNT);
    burn(rnd(3000));
    spu_lockline_lock_mask(m);
    if (AT(l, W_COUNT) != x && s_noted[l].n == told) wrong("a sleeper was not told", l, W_COUNT, x, AT(l, W_COUNT));
    spu_lockline_unlock_mask(m);
    __atomic_fetch_sub(g_spu_line_waiters, 1u, __ATOMIC_SEQ_CST);
}
static DWORD WINAPI thread(void* a)
{
    me = &s_me[(intptr_t)a];
    spu_context* const c = (spu_context*)_aligned_malloc(sizeof(spu_context), 64);
    memset(c, 0, sizeof *c);
    while (!s_stop) {
        const uint32_t what = rnd(64);
        if (what < 31) as_thread();
        else if (what < 61) as_spu(c);
        else if (what == 61) as_sleeper();
        else if (what == 62) { if (rnd(8) == 0) spu_coh_unregister(c); }      /* a job is over: its context goes, the next one comes */
        else if (rnd(64) == 0) spu_coh_ppu_thread_exit();                     /* its slot goes to whoever comes next */
        me->rounds++;
    }
    spu_coh_unregister(c);
    spu_coh_ppu_thread_exit();
    _aligned_free(c);
    return 0;
}
/* 16 threads of the game and 12 SPUs have reserved once; `busy` = two of them go on reserving lines elsewhere */
static volatile long s_ready;
static DWORD WINAPI known(void* a)
{
    const intptr_t i = (intptr_t)a;
    spu_context* const c = (spu_context*)_aligned_malloc(sizeof(spu_context), 64);
    memset(c, 0, sizeof *c);
    spu_coh_ppu_reserve(0x200000 + 128 * (uint32_t)i); spu_coh_ppu_drop();
    if (i < 12) { spu_coh_reserve(c, 0x210000 + 128 * (uint32_t)i); SPU_RESV_SET(c, 0x210000 + 128 * (uint32_t)i, 1); spu_coh_published(0x210000 + 128 * (uint32_t)i); }
    _InterlockedIncrement(&s_ready);
    while (!s_stop)
        if (i < 2 && s_pauses) {
            spu_coh_ppu_reserve(0x200000 + 128 * (uint32_t)i); spu_coh_ppu_drop();
            SPU_RESV_DROP(c); SPU_RESV_SET(c, 0x210000 + 128 * (uint32_t)i, 1); spu_coh_published(0x210000 + 128 * (uint32_t)i);
            for (int k = 0; k < 20; k++) _mm_pause();
        } else Sleep(1);
    return 0;
}
static int bench(void)
{
    const uint32_t ea = 0x4000;
    LARGE_INTEGER f, a, b; QueryPerformanceFrequency(&f);
    spu_coh_reserve(NULL, ea);
    for (int i = 0; i < 16; i++) CreateThread(NULL, 0, known, (void*)(intptr_t)i, 0, NULL);
    while (s_ready < 16) Sleep(1);
    for (int busy = 0; busy < 2; busy++) {
        s_pauses = busy; Sleep(20);
        double best = 1e9, swap = 1e9;
        for (int r = 0; r < 20; r++) {
            QueryPerformanceCounter(&a);
            for (uint32_t i = 0; i < 100000; i++) {
                const uint64_t m = spu_lockline_mask_ea(ea);
                spu_lockline_lock_mask(m);
                *(volatile uint32_t*)(void*)(mem + ea) = i;
                spu_coh_notify_write_from_ppu(ea);
                spu_lockline_unlock_mask(m);
            }
            QueryPerformanceCounter(&b);
            double ns = (double)(b.QuadPart - a.QuadPart) * 1e9 / (double)f.QuadPart / 100000; if (ns < best) best = ns;
            QueryPerformanceCounter(&a);
            for (uint32_t i = 0; i < 100000; i++) {
                spu_coh_ppu_reserve(ea);
                const uint64_t m = spu_lockline_mask_ea(ea);
                spu_lockline_lock_mask(m);
                const int ok = spu_coh_ppu_holds(ea) && _InterlockedCompareExchange((volatile long*)(void*)(mem + ea), 1, 1) >= 0;
                spu_coh_ppu_drop();
                if (ok) spu_coh_notify_write_from_ppu(ea);
                spu_lockline_unlock_mask(m);
            }
            QueryPerformanceCounter(&b);
            ns = (double)(b.QuadPart - a.QuadPart) * 1e9 / (double)f.QuadPart / 100000; if (ns < swap) swap = ns;
        }
        printf("%s: a store %.1f ns, a lwarx with its stwcx. %.1f ns\n", busy ? "two others reserve all the time" : "the others are quiet", best, swap);
    }
    s_stop = 1;
    return 0;
}
int main(int argc, char** argv)
{
    if (argc > 1 && !strcmp(argv[1], "bench")) { mem = vm_base = (uint8_t*)calloc(1, 4u << 20); return bench(); }
    const double seconds = argc > 1 ? atof(argv[1]) : 10;
    int n = argc > 2 ? atoi(argv[2]) : 6;
    const uint32_t seed = argc > 3 ? (uint32_t)atoi(argv[3]) : 1;
    if (n < 2) n = 2;
    if (n > THREADS) n = THREADS;
    setvbuf(stdout, NULL, _IONBF, 0);
    mem = vm_base = (uint8_t*)_aligned_malloc(64u << 20, 4096);
    memset(mem, 0, 64u << 20);
    /* three lines with one flag, one with another flag of the same stripe, two elsewhere */
    s_line[0] = 0x4000;
    int have = 1;
    #define FLAG(ea) ((ea) >> 13 & 63u)                    /* (said once more here, so that a fault in coh_want does not choose the lines) */
    for (uint32_t ea = 0x4080; have < 3; ea += 128) if (ll_stripe_of(ea) == ll_stripe_of(s_line[0]) && FLAG(ea) == FLAG(s_line[0])) s_line[have++] = ea;
    for (uint32_t ea = 0x4080; have < 4; ea += 128) if (ll_stripe_of(ea) == ll_stripe_of(s_line[0]) && FLAG(ea) != FLAG(s_line[0])) s_line[have++] = ea;
    s_line[4] = 0x4080; s_line[5] = 0x100000;
    for (int l = 0; l < LINES; l++) spu_coh_reserve(NULL, s_line[l]);          /* marked: every store goes the long way */
    g_spu_line_note = line_note; g_spu_line_wake = line_wake;
    HANDLE h[THREADS];
    for (int i = 0; i < n; i++) { s_me[i].rnd = (seed * 7919u + (uint32_t)i * 104729u) | 1u; s_me[i].id = (uint32_t)i; }
    for (int i = 0; i < n; i++) h[i] = CreateThread(NULL, 0, thread, (void*)(intptr_t)i, 0, NULL);
    const ULONGLONG t0 = GetTickCount64();
    while (!s_stop && (double)(GetTickCount64() - t0) < seconds * 1000) { Sleep(20); s_pauses = !s_pauses; }
    s_stop = 1;
    if (WaitForMultipleObjects((DWORD)n, h, TRUE, 10000) != WAIT_OBJECT_0) { printf("WRONG: a thread hangs\n"); return 1; }
    me = &s_me[0];
    me_t all; memset(&all, 0, sizeof all);
    for (int i = 0; i < n; i++) {
        all.rounds += s_me[i].rounds; all.kept += s_me[i].kept; all.lost += s_me[i].lost; all.stores += s_me[i].stores; all.swaps += s_me[i].swaps; all.puts += s_me[i].puts;
        for (int l = 0; l < LINES; l++) all.counted[l] += s_me[i].counted[l];
    }
    for (int l = 0; l < LINES; l++) if ((uint32_t)all.counted[l] != AT(l, W_COUNT)) wrong("something counted under the lock was lost", (uint32_t)l, W_COUNT, (uint32_t)all.counted[l], AT(l, W_COUNT));
    printf("%d threads, %.2f million rounds: %.2f million stores, %.2f million reservations kept to the end, %.2f million taken away, %.2f million swaps, %.2f million PUTLLC: %s\n",
           n, all.rounds / 1e6, all.stores / 1e6, all.kept / 1e6, all.lost / 1e6, all.swaps / 1e6, all.puts / 1e6, s_bad ? "WRONG" : "ok");
    return s_bad != 0;
}
