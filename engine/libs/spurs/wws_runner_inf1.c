/* wws_runner_inf1.c -- inFamous 1's native job runner: the WWS job lists' jobs on a host thread pool, completed
 * through the same guest words the game's waits read. Title side of wws_native.c (whose policy module layout
 * wws_pm() finds for inFamous 1 on its own). Off unless PS3_NATIVE_JOBS1 is set.
 *
 * inFamous 1 uses the WWS job-list layer of the library (absent from inFamous 2) over the same primitives as
 * inFamous 2's manager (engine/libs/spurs/wws_runner.c): a list is a handle h (the game keeps it at obj+0x24):
 *   h+0x00 the control block (128-aligned; its first line is the control line: +8 active array, +0x40+16*a the
 *          completion quad of array a: u16 +0 high water, +2 finished prefix, +4..+0xE six per-SPU words),
 *   h+0x04 the SPURS instance, h+0x08 the workload id,
 *   h+0x20 the list's one array writer (array index 3): +0 base, +4 capacity, +8 write index, +20 sequence byte.
 * Entries (8 bytes): (len<<16 | type) : desc. type 1 = a job, 2 = a barrier on the u16 cell at desc, 3 = nothing,
 * 4 = a marker (an array switch: never seen in a one-array list; claimed as 3 with a warning).
 *   0x41D510 flush(h, n)      = cellSpursReadyCountStore(spurs, wid, n): HOOKED, an owned list never reaches SPURS
 *   0x41FC38 list wait(h)     = until token test(h, 3, u16[h+0x2A] = the write index) says done: HOOKED, the waiter
 *                               runs the list's queued jobs itself
 *   0x41D028 token test(h, a, t) = min(quad +2, +4..+0xE) >= t: HOOKED, a "not yet" first claims and runs one
 *                               queued job of the list (the game polls it with usleep)
 * The PPU hooks need the lift's hook slots: base/infamous1/cheats/hooks.txt (rebuild_inf1.py PORT_CHEATS).
 *
 * The anim job list (2026-12-24) is a RING of four arrays under one handle (0x3F3A40's manager): writers at
 * h+0x20+20*a (no sequence byte), quads ctrl+0x40+16*a, the active array u32[ctrl+8]; a full array ends in a type 4
 * marker whose desc is the next array: its claim sets u32[ctrl+8] and u32[ctrl+0xC] -= 1 (as wws_runner.c). Here it is
 * four list1, one per array, claimed in ring order under the first one's ring_lock. PS3_JOBS1_RING=0 leaves it to SPURS.
 *
 * Switches: PS3_NATIVE_JOBS1=0|1|<modules>  (unset/0 = off; 1 = every list; "202,205" = lists whose first job is one
 *           of them), PS3_NATIVE_JOBS1_THREADS=<n> (pool, default 4), PS3_NATIVE_JOBS1_STATS=1 (a line per 10 s),
 *           PS3_NATIVE_JOBS1_LOG=1 (lists as they are first seen). */
#include "ps3emu/ps3_ftrace.h"
#include "wws_native.h"
#include "../../runtime/spu/spu_context.h"
#include "../../runtime/ppu/ppu_context.h"
#include "../../runtime/platform/win32_compat.h"
#include "../../include/ps3emu/ppu_hooks.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#define CPU_PAUSE() _mm_pause()
#else
#define CPU_PAUSE() ((void)0)
#endif

extern uint8_t* vm_base;
extern int spu_overlay_match_sig(const uint8_t hdr[16]);
extern void spurs_kernel_notify(uint32_t ea);

#define H1_FLUSH      0x0041D510u
#define H1_LIST_WAIT  0x0041FC38u
#define H1_TOKEN_TEST 0x0041D028u
#define ARRAY_IDX     3u
#define W_OFF         0x20u          /* the writer, from h */

static inline uint32_t G32(uint32_t ea)
{
    const uint8_t* p = vm_base + ea;
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static inline uint32_t G16(uint32_t ea) { const uint8_t* p = vm_base + ea; return ((uint32_t)p[0] << 8) | p[1]; }
static inline uint32_t G8(uint32_t ea) { return vm_base[ea]; }

static uint64_t now_ns(void)
{
    static double s_scale;
    LARGE_INTEGER c;
    if (!s_scale) { LARGE_INTEGER f; QueryPerformanceFrequency(&f); s_scale = 1e9 / (double)f.QuadPart; }
    QueryPerformanceCounter(&c);
    return (uint64_t)((double)c.QuadPart * s_scale);
}

/* ---- configuration ------------------------------------------------------------------------- */
static int s_on, s_all, s_threads = 4, s_stats, s_log;
static unsigned char s_mod_on[256];
static int env_int(const char* n, int dflt) { const char* e = getenv(n); return e && *e ? atoi(e) : dflt; }

/* ---- lists ---------------------------------------------------------------------------------- */
#define MAX_LISTS 128
#define SLOT_MAX  4096
typedef struct list1 {
    uint32_t h, ctrl, wid, spurs, base;
    uint32_t arr;                      /* its array index: ARRAY_IDX, or 0..3 in a ring */
    struct list1* head;                /* a ring: its array 0 (else NULL), whose sub[] / ring_lock hold for all four */
    struct list1* sub[4];
    SRWLOCK ring_lock;                 /* before any of the four `lock`s */
    int owned, module;
    SRWLOCK lock;
    uint32_t gen;                      /* bumped at every reset: a job of an older generation publishes nothing */
    uint32_t seq, claimed, k;
    uint32_t blocked_cell;
    uint64_t blocked_since;
    volatile long running;             /* queued or running */
    volatile long waiters;             /* PPU threads in wait_token on it now (2026-12-20: its jobs go first) */
    volatile uint64_t polled;          /* rdtsc of the last token test that found it unfinished */
    uint8_t done[SLOT_MAX];
} list1;
static list1* s_list[MAX_LISTS];
static volatile long s_nlist;
static SRWLOCK s_list_lock = SRWLOCK_INIT;

static list1* list_find(uint32_t h)
{
    const long n = __atomic_load_n(&s_nlist, __ATOMIC_ACQUIRE);
    for (long i = 0; i < n; i++) if (s_list[i]->h == h) return s_list[i];
    return NULL;
}
static list1* owned(uint32_t h) { list1* l = list_find(h); return l && l->owned ? l : NULL; }

static int module_of_desc(uint32_t desc, uint32_t len)
{
    for (uint32_t o = 0; o + 8 <= len; o += 8) {
        const uint32_t F = G32(desc + o), D = G32(desc + o + 4);
        const uint32_t cmd = (F >> 9) & 7;
        if (cmd == 5) break;
        /* (2026-12-24) the code is the first DMA, into any set (202, 215: set 0; the others: their last set) */
        if (cmd != 2 || !(F & 0x8000u)) continue;
        return spu_overlay_match_sig(vm_base + (D & ~15u));
    }
    return 0;
}

static inline uint32_t wr_of(const list1* l) { return l->h + W_OFF + (l->head ? 20u * l->arr : 0); }
static inline uint32_t seq_of(const list1* l) { return l->head ? 0 : G8(l->h + W_OFF + 20); }

/* the anim job manager (0x4015D8: u32[u32[u32[TOC-0x7950]-0x7FF8]]) is the one ring list */
static int is_ring(uint32_t h)
{
    static int on = -1;
    if (on < 0) on = env_int("PS3_JOBS1_RING", 1);
    if (!on || !s_all) return 0;
    const uint32_t a = G32(0x0078BFC0u - 0x7950u), b = a ? G32(a - 0x7FF8u) : 0;
    return b && G32(b) == h && (G32(h) & 127) == 0 && G32(h) && G32(G32(h) + 8) < 4;
}
static list1* ring_new(uint32_t h)     /* caller holds s_list_lock */
{
    list1* s[4];
    for (uint32_t a = 0; a < 4; a++) {
        list1* l = s[a] = (list1*)calloc(1, sizeof *l);
        l->h = h; l->arr = a; l->head = s[0];
        InitializeSRWLock(&l->lock); InitializeSRWLock(&l->ring_lock);
        l->ctrl = G32(h); l->spurs = G32(h + 4); l->wid = G32(h + 8); l->base = G32(wr_of(l));
        l->seq = 0x100; l->owned = 1;
    }
    memcpy(s[0]->sub, s, sizeof s);
    for (int a = 0; a < 4; a++) s_list[s_nlist + a] = s[a];
    __atomic_store_n(&s_nlist, s_nlist + 4, __ATOMIC_RELEASE);
    fprintf(stderr, "[jobs1] list %08X (ctrl %08X, wid %u): a ring of 4 arrays (%u entries each), active %u: native runner\n",
            h, s[0]->ctrl, s[0]->wid, G32(h + 0xB8), G32(s[0]->ctrl + 8));
    return s[0];
}

static list1* list_get(uint32_t h)
{
    list1* l = list_find(h);
    if (l) return l;
    AcquireSRWLockExclusive(&s_list_lock);
    l = list_find(h);
    if (!l && s_nlist + 4 <= MAX_LISTS && is_ring(h)) l = ring_new(h);
    if (!l && s_nlist < MAX_LISTS) {
        l = (list1*)calloc(1, sizeof *l);
        l->h = h; l->arr = ARRAY_IDX;
        InitializeSRWLock(&l->lock);
        l->ctrl = G32(h); l->spurs = G32(h + 4); l->wid = G32(h + 8); l->base = G32(h + W_OFF);
        l->seq = 0x100;
        const uint32_t widx = G32(h + W_OFF + 8);
        for (uint32_t i = 0; i < widx && i < 64 && !l->module; i++) {
            const uint32_t hi = G32(l->base + 8 * i), lo = G32(l->base + 8 * i + 4);
            if ((hi & 0xFFFF) == 1) l->module = module_of_desc(lo, (hi >> 16) & 511);
        }
        const int layout_ok = (l->ctrl & 127) == 0 && l->ctrl && G32(l->ctrl + 8) == ARRAY_IDX;
        l->owned = layout_ok && (s_all || (l->module >= 200 && l->module < 256 && s_mod_on[l->module]));
        s_list[s_nlist] = l;
        __atomic_store_n(&s_nlist, s_nlist + 1, __ATOMIC_RELEASE);
        if (s_log || !layout_ok)
            fprintf(stderr, "[jobs1] list %08X (ctrl %08X, wid %u, first job module %d)%s: %s\n", h, l->ctrl, l->wid,
                    l->module, layout_ok ? "" : " NOT the expected one-array layout", l->owned ? "native runner" : "SPURS");
    }
    ReleaseSRWLockExclusive(&s_list_lock);
    return l;
}

/* ---- the job queue (all lists, FIFO) and the pool ----------------------------------------------- */
typedef struct qjob { list1* l; uint32_t gen, index, hi, lo; int module; } qjob;
#define QCAP (1u << 15)
static qjob s_q[QCAP];
static uint32_t s_qh, s_qt;
static SRWLOCK s_qlock = SRWLOCK_INIT;
static CONDITION_VARIABLE s_qcv = CONDITION_VARIABLE_INIT;
static volatile long s_sleepers;
static volatile long s_idle;          /* pool threads with no job (spinning or asleep) */
static int s_prio = 1;                /* PS3_JOBS1_PRIO: 0 = plain FIFO; 1 = jobs of waited lists first, wid mask s_low last */
static unsigned s_low = 0;            /* PS3_JOBS1_LOW: wids whose jobs go last (hex mask; default none: 2 = wid 1 helped light scenes but
                                         * moved the wait onto wid 1 in crowds, where the pool is saturated) */
static int s_help = -1;               /* PS3_NATIVE_JOBS1_HELP: 1 = PPU waiters run jobs even with pool threads idle */

static volatile uint64_t s_mod_ns[256];
static volatile uint64_t s_wmod_ns[256], s_wmod_n[256];
static volatile uint64_t s_wid_ns[16], s_wid_n[16], s_wid_max[16]; static volatile int s_wid_maxmod[16];
static volatile uint64_t s_wmax_ns; static volatile uint32_t s_wmax_h; static volatile int s_wmax_mod;   /* waits by the waited list's first module (2026-12-20) */
static volatile uint64_t s_jobs, s_help_jobs, s_mod_jobs[256], s_busy_ns, s_wait_ns, s_waits, s_cells, s_wakes;

static void q_push_locked_list(const qjob* j)    /* caller holds the list lock (claim order); takes the queue lock */
{
    AcquireSRWLockExclusive(&s_qlock);
    if (s_qt - s_qh >= QCAP) { fprintf(stderr, "[jobs1] FATAL: job queue full\n"); fflush(stderr); abort(); }
    s_q[s_qt++ % QCAP] = *j;
    ReleaseSRWLockExclusive(&s_qlock);
}
/* several jobs of one claim under one lock (PS3_JOBS1_WAKE_CHAIN) */
static void q_push_many(const qjob* j, uint32_t n)
{
    if (!n) return;
    AcquireSRWLockExclusive(&s_qlock);
    if (s_qt - s_qh + n > QCAP) { fprintf(stderr, "[jobs1] FATAL: job queue full\n"); fflush(stderr); abort(); }
    for (uint32_t i = 0; i < n; i++) s_q[s_qt++ % QCAP] = j[i];
    ReleaseSRWLockExclusive(&s_qlock);
}
/* PS3_JOBS1_WAKE_CHAIN=1 (2026-12-27): whoever adds jobs wakes at most one pool thread, and none while one is awake and
 * looking (it tests the queue under the lock before it sleeps); a pool thread that took a job and left more wakes the next. */
static int s_chain;
static void q_wake(uint32_t n)
{
    if (!n || !__atomic_load_n(&s_sleepers, __ATOMIC_ACQUIRE)) return;
    if (s_chain) {
        if (__atomic_load_n(&s_idle, __ATOMIC_ACQUIRE) - __atomic_load_n(&s_sleepers, __ATOMIC_ACQUIRE) <= 0) WakeConditionVariable(&s_qcv);
        return;
    }
    if (n == 1) WakeConditionVariable(&s_qcv); else WakeAllConditionVariable(&s_qcv);
}
/* the oldest job (l == NULL) or the oldest job of list l */
static inline int list_hot(const list1* l)
{
    if (__atomic_load_n(&l->waiters, __ATOMIC_RELAXED) > 0) return 1;
    const uint64_t p = __atomic_load_n(&l->polled, __ATOMIC_RELAXED);
    return p && __rdtsc() - p < 4000000ull;        /* a token test in the last ~1 ms */
}
static int q_pop(list1* l, qjob* out)
{
    int got = 0;
    AcquireSRWLockExclusive(&s_qlock);
    if (!l && s_prio) {
        /* the pool's pick: the oldest job of a list a PPU thread waits on; else the oldest not in s_low; else the oldest */
        uint32_t best = 0; int brank = 3, scanned = 0;
        for (uint32_t i = s_qh; i != s_qt && scanned < 1024; i++, scanned++) {
            const qjob* j = &s_q[i % QCAP];
            if (!j->l) continue;
            const int rank = list_hot(j->l) ? 0 : ((s_low >> (j->l->wid & 31)) & 1) ? 2 : 1;
            if (rank < brank) { brank = rank; best = i; if (rank == 0) break; }
        }
        if (brank < 3) {
            qjob* j = &s_q[best % QCAP];
            *out = *j; j->l = NULL; got = 1;
        }
        while (s_qh != s_qt && !s_q[s_qh % QCAP].l) s_qh++;
        ReleaseSRWLockExclusive(&s_qlock);
        return got;
    }
    for (uint32_t i = s_qh; i != s_qt; i++) {
        qjob* j = &s_q[i % QCAP];
        if (!j->l) { if (i == s_qh) s_qh++; continue; }          /* taken out of order earlier */
        if (l && j->l != l) continue;
        *out = *j; j->l = NULL; got = 1;
        if (i == s_qh) s_qh++;
        break;
    }
    while (s_qh != s_qt && !s_q[s_qh % QCAP].l) s_qh++;
    ReleaseSRWLockExclusive(&s_qlock);
    return got;
}

/* SPU numbers: a running job owns one (job modules may keep per-SPU data by it) */
static void tt_report(void);
static volatile long s_spu_tokens = 0xFF;
/* (2026-12-24) Six numbers for the pool plus a helping PPU thread: the seventh runner spun here with a job in its hands.
 * Numbers 6 and 7 exist only for jobs proven not to depend on it: PS3_JOBS1_HINUM=<modules> (default 202,205,220; 0 = none).
 * Proof: 608 recorded jobs, PS3_JOBREPLAY_API=native + PS3_JOBREPLAY_SPU_SHIFT=1/3/5, same output bit for bit. */
static unsigned char s_hinum[256];
static volatile long long s_tokwait_ns, s_tokwaits;
/* PS3_JOBS1_NUMFREE=1: a proven job that finds no free number runs as number 7 without owning it (its output does not depend
 * on the number), so more than 8 can run. PS3_JOBS1_SPIN: a pool thread's pauses before it sleeps. */
static int s_numfree, s_spin = 2000;
#define SPU_NUM_SHARED 32u
static uint32_t spu_take(int hi)
{
    for (;;) {
        long t = __atomic_load_n(&s_spu_tokens, __ATOMIC_ACQUIRE);
        const unsigned can = (unsigned)t & (hi ? 0xFFu : 0x3Fu);
        if (can) {
            const uint32_t b = hi ? 31u - (uint32_t)__builtin_clz(can) : (uint32_t)__builtin_ctz(can);   /* 6, 7 first: the low ones for the others */
            if (__atomic_compare_exchange_n(&s_spu_tokens, &t, t & ~(1L << b), 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return b;
        } else if (hi && s_numfree) return SPU_NUM_SHARED;
        else SwitchToThread();
    }
}
/* PS3_JOBS1_TOKFIRST (1): a helping PPU thread takes a job only when a number is free, so it never holds a job it cannot run */
static int s_tokfirst = 1;
static inline int tok_free(void) { return !s_tokfirst || (__atomic_load_n(&s_spu_tokens, __ATOMIC_ACQUIRE) & (s_hinum[202] ? 0xFF : 0x3F)) != 0; }
static volatile long s_runners, s_rmax, s_twmod[256], s_twfree[9], s_twrun[24];   /* stats: who waits for a number, and with how many free / running */
static uint32_t spu_take_timed(int hi, int module)
{
    if (!s_stats || (hi && s_numfree) || (__atomic_load_n(&s_spu_tokens, __ATOMIC_ACQUIRE) & (hi ? 0xFF : 0x3F))) return spu_take(hi);
    const uint64_t t0 = now_ns();
    __atomic_add_fetch(&s_twmod[module & 255], 1, __ATOMIC_RELAXED);
    __atomic_add_fetch(&s_twfree[__builtin_popcountl(__atomic_load_n(&s_spu_tokens, __ATOMIC_RELAXED) & 0xFF)], 1, __ATOMIC_RELAXED);
    { const long rn = __atomic_load_n(&s_runners, __ATOMIC_RELAXED); __atomic_add_fetch(&s_twrun[rn < 0 ? 0 : rn > 23 ? 23 : rn], 1, __ATOMIC_RELAXED); }
    const uint32_t b = spu_take(hi);
    __atomic_add_fetch(&s_tokwait_ns, (long long)(now_ns() - t0), __ATOMIC_RELAXED);
    __atomic_add_fetch(&s_tokwaits, 1, __ATOMIC_RELAXED);
    return b;
}
static void spu_give(uint32_t b) { if (b == SPU_NUM_SHARED) return; __atomic_fetch_or(&s_spu_tokens, 1L << b, __ATOMIC_ACQ_REL); }

/* ---- claim and publish ----------------------------------------------------------------------- */
typedef struct pub_arg { uint32_t off, k; } pub_arg;
static void pub_fn(uint8_t* line, void* a)
{
    const pub_arg* p = (const pub_arg*)a;
    uint8_t* q = line + p->off;
    const uint32_t h0 = ((uint32_t)q[0] << 8) | q[1];
    if (p->k > h0) { q[0] = (uint8_t)(p->k >> 8); q[1] = (uint8_t)p->k; }
    q[2] = (uint8_t)(p->k >> 8); q[3] = (uint8_t)p->k;
}
static uint32_t quad_of(const list1* l) { return l->ctrl + 0x40 + 16 * l->arr; }
static void advance_locked(list1* l)
{
    uint32_t k = l->k;
    while (k < l->claimed && l->done[k]) k++;
    if (k == l->k) return;
    l->k = k;
    pub_arg a = { quad_of(l) & 127u, k };
    __atomic_thread_fence(__ATOMIC_RELEASE);          /* the jobs' outputs before the word */
    wws_line_update(quad_of(l), pub_fn, &a);
}
static uint32_t words_min(const list1* l)
{
    const uint32_t q = quad_of(l);
    uint32_t v = G16(q + 2);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    for (uint32_t o = 4; o <= 0xE; o += 2) { const uint32_t x = G16(q + o); if (x < v) v = x; }
    return v;
}

/* the game reset the list (0x41F158: quad words and the writer's index / sequence byte), or re-created it */
static void reset_check_locked(list1* l)
{
    const uint32_t ctrl = G32(l->h), base = G32(wr_of(l)), seq = seq_of(l);
    const uint32_t widx = G32(wr_of(l) + 8);
    if (ctrl == l->ctrl && base == l->base && seq == l->seq && widx >= l->claimed && G16(quad_of(l) + 2) == l->k) return;
    if (l->seq != 0x100 && l->k != l->claimed)
        fprintf(stderr, "[jobs1] WARN: list %08X reset with %u of %u claimed entries unfinished\n", l->h,
                l->claimed - l->k, l->claimed);
    l->ctrl = ctrl; l->base = base; l->seq = seq;
    l->wid = G32(l->h + 8); l->spurs = G32(l->h + 4);
    l->gen++;
    l->claimed = l->k = 0;
    l->blocked_cell = 0;
    memset(l->done, 0, sizeof l->done);
    uint32_t w = G16(quad_of(l) + 2);                  /* entries the game already reads as finished stay so */
    if (w > widx) w = widx;
    if (w > SLOT_MAX) w = SLOT_MAX;
    if (w) { memset(l->done, 1, w); l->claimed = l->k = w; }
}

/* returns the array a ring's marker switched to, else -1 */
static int claim_locked(list1* l)
{
    int next = -1;
    reset_check_locked(l);
    const uint32_t base = l->base, widx = G32(wr_of(l) + 8);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    uint32_t pushed = 0, nb = 0;
    qjob batch[32];
    while (l->claimed < widx) {
        const uint32_t i = l->claimed;
        if (i >= SLOT_MAX) { fprintf(stderr, "[jobs1] FATAL: list %08X longer than %u\n", l->h, SLOT_MAX); fflush(stderr); abort(); }
        const uint32_t hi = G32(base + 8 * i), lo = G32(base + 8 * i + 4);
        const uint32_t type = hi & 0xFFFF;
        if (type == 0) break;                          /* not written yet */
        if (type == 1 && !((hi >> 16) & 511)) break;   /* a job whose length the game has not written yet (seen:
                                                          00000001 then 00600001, 2026-12-05) */
        if (type == 2) {                               /* barrier */
            if (G16(lo) != 0) {
                if (l->blocked_cell != lo) l->blocked_since = GetTickCount64();
                l->blocked_cell = lo;
                break;
            }
            l->blocked_cell = 0;
            l->done[i] = 1; l->claimed++;
            continue;
        }
        if (type == 4 && l->head) { l->done[i] = 1; l->claimed++; next = (int)(lo & 3); break; }
        if (type == 1) {
            qjob j = { l, l->gen, i, hi, lo, module_of_desc(lo, (hi >> 16) & 511) };
            __atomic_add_fetch(&l->running, 1, __ATOMIC_ACQ_REL);
            if (!s_chain) q_push_locked_list(&j);
            else { batch[nb++] = j; if (nb == 32) { q_push_many(batch, nb); nb = 0; } }
            pushed++;
        } else {
            static volatile long s_w;
            if (type != 3 && __atomic_add_fetch(&s_w, 1, __ATOMIC_RELAXED) <= 8)
                fprintf(stderr, "[jobs1] WARN: list %08X entry %u = %08X:%08X (type %u claimed as 3)\n", l->h, i, hi, lo, type);
            l->done[i] = 1;
        }
        l->claimed++;
    }
    q_push_many(batch, nb);
    advance_locked(l);
    q_wake(pushed);
    return next;
}
static void marker_fn(uint8_t* line, void* a)          /* the claim of a marker: active array, version */
{
    const uint32_t v = (((uint32_t)line[12] << 24) | ((uint32_t)line[13] << 16) | ((uint32_t)line[14] << 8) | line[15]) - 1;
    const uint32_t s = *(const uint32_t*)a;
    line[8] = line[9] = line[10] = 0; line[11] = (uint8_t)s;
    line[12] = (uint8_t)(v >> 24); line[13] = (uint8_t)(v >> 16); line[14] = (uint8_t)(v >> 8); line[15] = (uint8_t)v;
}
static void claim(list1* l)
{
    if (l->head) {
        list1* const h = l->head;
        AcquireSRWLockExclusive(&h->ring_lock);
        for (int turn = 0; turn < 8; turn++) {
            list1* s = h->sub[G32(h->ctrl + 8) & 3];
            AcquireSRWLockExclusive(&s->lock);
            const int next = claim_locked(s);
            ReleaseSRWLockExclusive(&s->lock);
            if (next < 0) break;
            uint32_t slot = (uint32_t)next;
            wws_line_update(h->ctrl, marker_fn, &slot);
        }
        ReleaseSRWLockExclusive(&h->ring_lock);
        return;
    }
    AcquireSRWLockExclusive(&l->lock);
    claim_locked(l);
    ReleaseSRWLockExclusive(&l->lock);
}

/* a dependency cell reached 0: owned lists stopped at it go on; a list SPURS runs is woken as the policy module did */
static void cell_opened(uint32_t cell, const list1* from)
{
    __atomic_add_fetch(&s_cells, 1, __ATOMIC_RELAXED);
    const uint32_t wid = G8(cell + 2), count = G8(cell + 3);
    int wid_owned = 0;
    const long n = __atomic_load_n(&s_nlist, __ATOMIC_ACQUIRE);
    for (long i = 0; i < n; i++) {
        list1* l = s_list[i];
        if (!l->owned) continue;
        if (l->wid == wid && l->spurs == from->spurs) wid_owned = 1;
        if (l->blocked_cell == cell) claim(l);
    }
    if (!wid_owned && count && wid < 16 && from->spurs) {
        __atomic_store_n(vm_base + from->spurs + wid, (uint8_t)count, __ATOMIC_SEQ_CST);
        spurs_kernel_notify(from->spurs);
        __atomic_add_fetch(&s_wakes, 1, __ATOMIC_RELAXED);
    }
}

/* ---- running a job ---------------------------------------------------------------------------- */
static SPU_THREAD_LOCAL wws_worker* t_worker;
/* (bench only) PS3_DBG_JOBSCALE=<module>:<percent>[+<module>:<percent>..]: every job of the module takes that much longer (a
 * spin after it, before its result is published): how much of the frame hangs on it. Module 0 = all. Unset: one test. */
static int s_jscale_on; static short s_jscale[256];
static void jscale_init(void)
{
    const char* e = getenv("PS3_DBG_JOBSCALE");
    while (e && *e) {
        const int m = atoi(e); const char* c = strchr(e, ':'); if (!c) break;
        const int pc = atoi(c + 1);
        for (int i = 0; i < 256; i++) if (!m || i == m) s_jscale[i] = (short)pc;
        s_jscale_on = 1; e = strchr(c, '+'); if (e) e++;
    }
}
/* PS3_FTRACE timeline (tools/inf1_testes/ftl.py): kind 30 = a job (who = pool thread, 100 = a waiting PPU thread; a = module |
 * wid << 8, b = list), 20 = a PPU wait for a list (a = wid, b = list), 24 = a list flushed (same) */
static SPU_THREAD_LOCAL int t_pool_no;   /* 0 = not a pool thread */
SPU_THREAD_LOCAL uint32_t t_inf1_job;   /* the job this thread runs: 1 << 16 | wid << 8 | module (PS3_MLOOP_INPUTS) */
static void run_one(const qjob* q)
{
    list1* l = q->l;
    t_inf1_job = 0x10000u | (l->wid & 15u) << 8 | (q->module & 255u);
    const uint64_t ft0 = PS3_FT_ON() ? ps3_ft_now() : 0;
    if (!t_worker) t_worker = wws_worker_create(0);
    const uint32_t pair = l->base + 8 * (q->index ^ 1);
    wws_job j = { l->ctrl, l->arr, q->index, q->hi, q->lo, G32(pair), G32(pair + 4), l->wid, l->spurs };
    if (s_stats) { const long rn = __atomic_add_fetch(&s_runners, 1, __ATOMIC_ACQ_REL); if (rn > s_rmax) s_rmax = rn; }
    const uint32_t spu = spu_take_timed(s_hinum[q->module & 255], q->module);
    wws_worker_set_spu_num(t_worker, spu == SPU_NUM_SHARED ? 7u : spu);
    const uint64_t t0 = s_stats ? now_ns() : 0;
    wws_result r;
    const uint64_t js0 = __builtin_expect(s_jscale_on, 0) ? __rdtsc() : 0;
    wws_native_run(t_worker, &j, &r);
    if (js0) { const uint64_t e = __rdtsc(), d = (e - js0) * (uint64_t)s_jscale[r.module & 255] / 100u; while (__rdtsc() - e < d) CPU_PAUSE(); }
    spu_give(spu);
    if (s_stats) __atomic_sub_fetch(&s_runners, 1, __ATOMIC_ACQ_REL);
    if (s_stats) { const uint64_t d = now_ns() - t0; __atomic_add_fetch(&s_busy_ns, d, __ATOMIC_RELAXED);
                   __atomic_add_fetch(&s_mod_ns[r.module & 255], d, __ATOMIC_RELAXED);
                   const int w = (int)(l->wid & 15);
                   __atomic_add_fetch(&s_wid_ns[w], d, __ATOMIC_RELAXED); __atomic_add_fetch(&s_wid_n[w], 1, __ATOMIC_RELAXED);
                   if (d > s_wid_max[w]) { s_wid_max[w] = d; s_wid_maxmod[w] = r.module; } }
    if (!r.ok && r.why && !strcmp(r.why, "bad entry")) {
        /* a job entry with a command-list length of 0 (seen once on a save load, 2026-12-05): the policy module would
         * DMA 0 bytes and run whatever command list its LS still held. Diagnose it, count it as done, go on. */
        static volatile long s_bad;
        const long nb = __atomic_add_fetch(&s_bad, 1, __ATOMIC_RELAXED);
        if (nb <= 8) {
            const uint32_t e = l->base + 8 * q->index;
            fprintf(stderr, "[jobs1] WARN: bad entry #%ld: list %08X #%u queued %08X:%08X, now %08X:%08X; writer base %08X "
                    "(list base %08X) idx %u seq %02X; claimed %u k %u gen %u/%u; neighbours:",
                    nb, l->h, q->index, q->hi, q->lo, G32(e), G32(e + 4), G32(l->h + W_OFF), l->base,
                    G32(l->h + W_OFF + 8), G8(l->h + W_OFF + 20), l->claimed, l->k, q->gen, l->gen);
            for (int d = -3; d <= 3; d++) {
                const int64_t i = (int64_t)q->index + d;
                if (i >= 0) fprintf(stderr, " [%lld]%08X:%08X", (long long)i, G32(l->base + 8 * (uint32_t)i), G32(l->base + 8 * (uint32_t)i + 4));
            }
            fprintf(stderr, "; desc:");
            for (uint32_t o = 0; o < 32; o += 4) fprintf(stderr, " %08X", G32(q->lo + o));
            fprintf(stderr, "\n");
            fflush(stderr);
        }
        r.ok = 1;
    }
    if (!r.ok) {
        fprintf(stderr, "[jobs1] FATAL: job of list %08X #%u (desc %08X, module %d) not run: %s (set PS3_NATIVE_JOBS1=0)\n",
                l->h, q->index, q->lo, r.module, r.why ? r.why : "?");
        fflush(stderr);
        abort();
    }
    if (ft0) ps3_ft_span(PS3_FT_POOL_JOB, t_pool_no ? (uint32_t)t_pool_no : 100u, (uint32_t)(r.module & 255) | (l->wid & 15) << 8, l->h, ft0, ps3_ft_now());
    t_inf1_job = 0;
    __atomic_add_fetch(&s_mod_jobs[r.module & 255], 1, __ATOMIC_RELAXED);
    __atomic_add_fetch(&s_jobs, 1, __ATOMIC_RELAXED);
    AcquireSRWLockExclusive(&l->lock);
    if (q->gen == l->gen && q->index < SLOT_MAX) { l->done[q->index] = 1; advance_locked(l); }
    __atomic_sub_fetch(&l->running, 1, __ATOMIC_ACQ_REL);
    ReleaseSRWLockExclusive(&l->lock);
    for (uint32_t d = 0; d < r.n_deps; d++)
        if (wws_cell_dec(r.dep_ea[d]) == 1) cell_opened(r.dep_ea[d], l);
    claim(l);                                          /* as the policy module: a finished job claims the next */
}

static DWORD WINAPI pool_main(LPVOID arg)
{
    t_pool_no = (int)(intptr_t)arg;
    for (;;) {
        qjob q;
        if (q_pop(NULL, &q)) {
            if (s_chain && __atomic_load_n(&s_qh, __ATOMIC_RELAXED) != __atomic_load_n(&s_qt, __ATOMIC_RELAXED)) q_wake(1);
            run_one(&q); continue;
        }
        __atomic_add_fetch(&s_idle, 1, __ATOMIC_ACQ_REL);
        int spin;
        for (spin = 0; spin < s_spin; spin++) { CPU_PAUSE(); if (__atomic_load_n(&s_qh, __ATOMIC_RELAXED) != __atomic_load_n(&s_qt, __ATOMIC_RELAXED)) break; }
        if (spin < s_spin) { __atomic_sub_fetch(&s_idle, 1, __ATOMIC_ACQ_REL); continue; }
        AcquireSRWLockExclusive(&s_qlock);
        if (s_qh == s_qt) {
            __atomic_add_fetch(&s_sleepers, 1, __ATOMIC_ACQ_REL);
            const BOOL woke = SleepConditionVariableSRW(&s_qcv, &s_qlock, 2, 0);
            __atomic_sub_fetch(&s_sleepers, 1, __ATOMIC_ACQ_REL);
            ReleaseSRWLockExclusive(&s_qlock);
            __atomic_sub_fetch(&s_idle, 1, __ATOMIC_ACQ_REL);
            if (!woke) {                               /* a quiet 2 ms: a cell a SPURS job opened may unblock a list */
                const long n = __atomic_load_n(&s_nlist, __ATOMIC_ACQUIRE);
                for (long i = 0; i < n; i++) if (s_list[i]->owned && s_list[i]->blocked_cell) claim(s_list[i]);
            }
        } else { ReleaseSRWLockExclusive(&s_qlock); __atomic_sub_fetch(&s_idle, 1, __ATOMIC_ACQ_REL); }
    }
    return 0;
}

static DWORD WINAPI stats_main(LPVOID arg)
{
    (void)arg;
    uint64_t j0 = 0, h0 = 0, b0 = 0, w0 = 0, n0 = 0;
    for (;;) {
        Sleep(10000);
        const uint64_t j = s_jobs, h = s_help_jobs, b = s_busy_ns, w = s_wait_ns, n = s_waits;
        char mods[512]; int mp = 0;
        for (int m = 200; m < 256; m++)
            if (s_mod_jobs[m]) mp += snprintf(mods + mp, sizeof mods - mp, " %d:%llu", m, (unsigned long long)s_mod_jobs[m]);
        fprintf(stderr, "[jobs1] 10 s: %llu jobs (%llu run by waiters), busy %.0f ms, waits %llu (%.0f ms); cells %llu, "
                "SPURS wakes %llu; total per module:%s\n", (unsigned long long)(j - j0), (unsigned long long)(h - h0),
                (b - b0) / 1e6, (unsigned long long)(n - n0), (w - w0) / 1e6, (unsigned long long)s_cells,
                (unsigned long long)s_wakes, mods);
        {   const long long tn = __atomic_exchange_n(&s_tokwait_ns, 0, __ATOMIC_RELAXED), tc = __atomic_exchange_n(&s_tokwaits, 0, __ATOMIC_RELAXED);
            fprintf(stderr, "[jobs1] waits for an SPU number (10 s): %lld, %.0f ms", tc, tn / 1e6);
            fprintf(stderr, "; most runners %ld; free then:", __atomic_exchange_n(&s_rmax, 0, __ATOMIC_RELAXED));
            for (int i = 0; i < 9; i++) { const long c = __atomic_exchange_n(&s_twfree[i], 0, __ATOMIC_RELAXED); if (c) fprintf(stderr, " %d:%ld", i, c); }
            fprintf(stderr, "; running then:");
            for (int i = 0; i < 24; i++) { const long c = __atomic_exchange_n(&s_twrun[i], 0, __ATOMIC_RELAXED); if (c) fprintf(stderr, " %d:%ld", i, c); }
            fprintf(stderr, "; module:");
            for (int i = 0; i < 256; i++) { const long c = __atomic_exchange_n(&s_twmod[i], 0, __ATOMIC_RELAXED); if (c) fprintf(stderr, " %d:%ld", i, c); }
            fprintf(stderr, "\n"); }
        const uint64_t b0x = b0;
        j0 = j; h0 = h; b0 = b; w0 = w; n0 = n;
        {   /* the last 10 s per module, heaviest first: ms busy, jobs, us per job; and the code loads */
            static uint64_t pj[256], pn[256];
            uint64_t dj[256], dn[256]; int ord[256], no = 0;
            for (int m = 0; m < 256; m++) { dj[m] = s_mod_jobs[m] - pj[m]; dn[m] = s_mod_ns[m] - pn[m]; pj[m] += dj[m]; pn[m] += dn[m]; if (dj[m]) ord[no++] = m; }
            for (int a = 0; a < no; a++) for (int b2 = a + 1; b2 < no; b2++) if (dn[ord[b2]] > dn[ord[a]]) { const int t = ord[a]; ord[a] = ord[b2]; ord[b2] = t; }
            char line[1024]; int lp = 0;
            for (int a = 0; a < no && lp < 900; a++)
                lp += snprintf(line + lp, sizeof line - lp, " %d:%.0fms/%llu(%.0fus)", ord[a], dn[ord[a]] / 1e6,
                               (unsigned long long)dj[ord[a]], dn[ord[a]] / 1e3 / (double)dj[ord[a]]);
            uint64_t nj = 0, reuse = 0, loads = 0; wws_native_stats(&nj, &reuse, &loads);
            {   extern void wws_native_time_stats(uint64_t*, uint64_t*, uint64_t*, uint64_t*, uint64_t*);
                static uint64_t p[5]; uint64_t v[5];
                wws_native_time_stats(&v[0], &v[1], &v[2], &v[3], &v[4]);
                fprintf(stderr, "[jobs1] time (10 s): staging %.0f ms, job %.0f ms (of it lifted API calls %.0f ms, %llu calls), retire %.0f ms"
                        "; run_one total %.0f ms\n", (v[0] - p[0]) / 1e6, (v[1] - p[1]) / 1e6, (v[2] - p[2]) / 1e6,
                        (unsigned long long)(v[4] - p[4]), (v[3] - p[3]) / 1e6, (double)(b - b0x) / 1e6);
                memcpy(p, v, sizeof p);
            }
            fprintf(stderr, "[jobs1] per module (10 s):%s | code reuse %llu, loads %llu\n", line,
                    (unsigned long long)reuse, (unsigned long long)loads);
            {   static uint64_t pw[256], pc[256]; char wl[1024]; int wp = 0;
                for (int m = 0; m < 256 && wp < 900; m++) {
                    const uint64_t dw = s_wmod_ns[m] - pw[m], dc = s_wmod_n[m] - pc[m]; pw[m] += dw; pc[m] += dc;
                    if (dc) wp += snprintf(wl + wp, sizeof wl - wp, " wid%d:%.0fms/%llu(%.0fus)", m, dw / 1e6, (unsigned long long)dc, dw / 1e3 / (double)dc);
                }
                fprintf(stderr, "[jobs1] waits by wid (10 s):%s; longest %.2f ms on list %08X (module %d)\n", wp ? wl : " none",
                        s_wmax_ns / 1e6, s_wmax_h, s_wmax_mod);
                s_wmax_ns = 0;
                tt_report();
                static uint64_t pn2[16], pc2[16]; char jl[1024]; int jp = 0;
                for (int w = 0; w < 16 && jp < 900; w++) {
                    const uint64_t dn = s_wid_ns[w] - pn2[w], dc = s_wid_n[w] - pc2[w]; pn2[w] += dn; pc2[w] += dc;
                    if (dc) jp += snprintf(jl + jp, sizeof jl - jp, " wid%d:%.0fms/%llu jobs, max %.2fms(mod %d)", w, dn / 1e6,
                                           (unsigned long long)dc, s_wid_max[w] / 1e6, s_wid_maxmod[w]);
                    s_wid_max[w] = 0;
                }
                fprintf(stderr, "[jobs1] job time by wid (10 s):%s\n", jl);
            }
        }
    }
    return 0;
}

static volatile long s_started;
static void pool_start(void)
{
    if (__atomic_exchange_n(&s_started, 1, __ATOMIC_ACQ_REL)) return;
    jscale_init();
    for (int i = 0; i < s_threads; i++) CreateThread(NULL, 1u << 20, pool_main, (void*)(intptr_t)(i + 1), 0, NULL);
    if (s_stats) CreateThread(NULL, 1u << 16, stats_main, NULL, 0, NULL);
    fprintf(stderr, "[jobs1] native job runner (inFamous 1): %d pool threads, lists: %s\n", s_threads,
            s_all ? "all" : getenv("PS3_NATIVE_JOBS1"));
}

/* a waiter runs a queued job of the list it waits on */
static int help_one(list1* l)
{
    /* a PPU thread running a job (up to ~1 ms) is game time lost: only when no pool thread is free to take it
     * (2026-12-05 crowd sample: the main thread ran jobs ~20% of its time while the pool sat ~55% idle) */
    if (!s_help && __atomic_load_n(&s_idle, __ATOMIC_ACQUIRE) > 0) { q_wake(1); return 0; }
    qjob q;
    if (!tok_free() || !q_pop(l, &q)) return 0;
    run_one(&q);
    __atomic_add_fetch(&s_help_jobs, 1, __ATOMIC_RELAXED);
    return 1;
}
static void wait_token(list1* l, uint32_t tok)
{
    if (words_min(l) >= tok) return;
    const uint64_t t0 = s_stats ? now_ns() : 0;
    const uint64_t ft0 = PS3_FT_ON() ? ps3_ft_now() : 0;
    const uint64_t w0 = GetTickCount64();
    uint64_t next_warn = 2000;
    __atomic_add_fetch(&l->waiters, 1, __ATOMIC_ACQ_REL);
    claim(l);
    for (unsigned spin = 0; words_min(l) < tok; spin++) {
        if (help_one(l)) { spin = 0; continue; }
        if (spin < 4000) CPU_PAUSE();
        else if (spin < 4200) SwitchToThread();
        else {
            Sleep(0);
            if ((spin & 255) == 0) {
                claim(l);
                const uint64_t waited = GetTickCount64() - w0;
                if (waited >= next_warn) {
                    next_warn *= 2;
                    fprintf(stderr, "[jobs1] WARN stalled wait: list %08X (module %d) wants %u for %llu ms: words min %u, "
                            "claimed %u, prefix %u, widx %u, running %ld, barrier cell %08X = %u\n", l->h, l->module, tok,
                            (unsigned long long)waited, words_min(l), l->claimed, l->k, G32(l->h + W_OFF + 8),
                            (long)l->running, l->blocked_cell, l->blocked_cell ? G16(l->blocked_cell) : 0);
                    fflush(stderr);
                }
            }
        }
    }
    __atomic_sub_fetch(&l->waiters, 1, __ATOMIC_ACQ_REL);
    if (ft0) ps3_ft_span(20, 100u, l->wid, l->h, ft0, ps3_ft_now());
    if (s_stats) {
        const uint64_t dt = now_ns() - t0;
        __atomic_add_fetch(&s_wait_ns, dt, __ATOMIC_RELAXED); __atomic_add_fetch(&s_waits, 1, __ATOMIC_RELAXED);
        __atomic_add_fetch(&s_wmod_ns[l->wid & 255], dt, __ATOMIC_RELAXED); __atomic_add_fetch(&s_wmod_n[l->wid & 255], 1, __ATOMIC_RELAXED);
        if (dt > s_wmax_ns) { s_wmax_ns = dt; s_wmax_h = l->h; s_wmax_mod = l->module; }
    }
}

/* ---- the hooks ------------------------------------------------------------------------------- */
/* 0x41D510 flush(r3 h, r4 count) = cellSpursReadyCountStore(u32[h+4], u32[h+8], count) */
static void hook_flush(ppu_context* ctx, ppu_hook_body body)
{
    list1* l = list_get((uint32_t)ctx->gpr[3]);
    if (!l || !l->owned) { ppu_hook_call(ctx, body); return; }
    pool_start();
    if (PS3_FT_ON()) { const uint64_t t = ps3_ft_now(); ps3_ft_span(24, 100u, l->wid, l->h, t, t); }
    claim(l);
    ctx->gpr[3] = 0;                                   /* CELL_OK */
}
/* 0x41FC38 list wait(r3 h): every written entry done; then the original (its test passes at once) */
static void hook_list_wait(ppu_context* ctx, ppu_hook_body body)
{
    list1* l = owned((uint32_t)ctx->gpr[3]);
    if (l && !l->head) wait_token(l, G16((uint32_t)ctx->gpr[3] + 0x2A));
    ppu_hook_call(ctx, body);
}
/* inf1_dlogic.c: the world tick has nothing to do but wait for list h (the anim jobs: 0x3F3A40 reads the list's words
 * itself, so neither the token test nor the list wait sees it). Marks the list as waited on (the pool takes its jobs
 * first) and runs one queued job of it here. Returns 1 if it ran one. */
int wws_runner1_idle_help(uint32_t h)
{
    list1* l = owned(h);
    if (!l) return 0;
    if (l->head) l = l->head->sub[G32(l->ctrl + 8) & 3];
    __atomic_store_n(&l->polled, __rdtsc(), __ATOMIC_RELAXED);
    if (!__atomic_load_n(&l->running, __ATOMIC_RELAXED)) return 0;
    qjob q;
    if (!tok_free() || !q_pop(l, &q)) return 0;
    run_one(&q);
    __atomic_add_fetch(&s_help_jobs, 1, __ATOMIC_RELAXED);
    return 1;
}
/* inf1_mloop.c: what the game queued on list h goes to the pool now (its flush comes later) */
int wws_runner1_claim(uint32_t h) { list1* l = owned(h); if (!l) return 0; claim(l); return 1; }
/* stats: the token tests that said "not yet", by the game code that asked (0x2CFFE0's caller when it is the one) and workload: how
 * long from the first "not yet" to done, and what the job was doing at the first one (claimed and running / not claimed) */
static struct { uint32_t lr, wid; volatile long long ns, n, polls, helped, unclaimed; int module; } s_tt[24];
static SPU_THREAD_LOCAL struct { uint64_t t0; int slot; uint32_t h, tok; } t_tt;
static void tt_note(ppu_context* ctx, list1* l, int waiting, int helped, int claimed)
{
    const uint32_t h = (uint32_t)ctx->gpr[3], tok = (uint32_t)ctx->gpr[5] & 0xFFFFu;
    if (!waiting) {
        if (t_tt.t0 && t_tt.h == h && t_tt.tok == tok) __atomic_add_fetch(&s_tt[t_tt.slot].ns, (long long)(now_ns() - t_tt.t0), __ATOMIC_RELAXED);
        if (t_tt.h == h && t_tt.tok == tok) t_tt.t0 = 0;
        return;
    }
    if (!t_tt.t0 || t_tt.h != h || t_tt.tok != tok) {
        uint32_t lr = (uint32_t)ctx->lr; if (lr == 0x002D0054u) lr = G32((uint32_t)ctx->gpr[1] + 0x80u + 0x14u);
        int i = 0; for (; i < 23; i++) { if (s_tt[i].lr == lr && s_tt[i].wid == l->wid) break; if (!s_tt[i].lr) { s_tt[i].lr = lr; s_tt[i].wid = l->wid; break; } }
        t_tt.t0 = now_ns(); t_tt.slot = i; t_tt.h = h; t_tt.tok = tok;
        s_tt[i].module = l->module; __atomic_add_fetch(&s_tt[i].n, 1, __ATOMIC_RELAXED);
        if (!claimed) __atomic_add_fetch(&s_tt[i].unclaimed, 1, __ATOMIC_RELAXED);
    }
    __atomic_add_fetch(&s_tt[t_tt.slot].polls, 1, __ATOMIC_RELAXED); if (helped) __atomic_add_fetch(&s_tt[t_tt.slot].helped, 1, __ATOMIC_RELAXED);
}
static void tt_report(void)
{
    fprintf(stderr, "[jobs1] token waits (10 s):");
    for (int i = 0; i < 24; i++) { const long long n = __atomic_exchange_n(&s_tt[i].n, 0, __ATOMIC_RELAXED), ns = __atomic_exchange_n(&s_tt[i].ns, 0, __ATOMIC_RELAXED);
        const long long p = __atomic_exchange_n(&s_tt[i].polls, 0, __ATOMIC_RELAXED), hl = __atomic_exchange_n(&s_tt[i].helped, 0, __ATOMIC_RELAXED), u = __atomic_exchange_n(&s_tt[i].unclaimed, 0, __ATOMIC_RELAXED);
        if (n) fprintf(stderr, " | lr %06X wid%u mod %d: %.0f ms, %lld waits, %lld polls, %lld helped, %lld unclaimed", s_tt[i].lr, s_tt[i].wid, s_tt[i].module, ns / 1e6, n, p, hl, u); }
    fputc('\n', stderr);
}
/* 0x41D028 token test(r3 h, r4 array, r5 token) -> r3 = done */
static void hook_token_test(ppu_context* ctx, ppu_hook_body body)
{
    list1* l = owned((uint32_t)ctx->gpr[3]);
    if (l && (uint32_t)ctx->gpr[4] == l->arr && words_min(l) < ((uint32_t)ctx->gpr[5] & 0xFFFF)) {
        __atomic_store_n(&l->polled, __rdtsc(), __ATOMIC_RELAXED);
        const uint32_t was = l->claimed;
        claim(l);
        const int hl = help_one(l);
        if (s_stats) tt_note(ctx, l, 1, hl, (int16_t)(was - (uint32_t)ctx->gpr[5]) >= 0);
    }
    if (s_stats && l && t_tt.t0) {                     /* the game's own test may be the one that says done */
        const uint64_t h = ctx->gpr[3], tok = ctx->gpr[5];
        ppu_hook_call(ctx, body);
        if (ctx->gpr[3] & 0xFF) { const uint64_t a = ctx->gpr[3], b = ctx->gpr[5]; ctx->gpr[3] = h; ctx->gpr[5] = tok; tt_note(ctx, l, 0, 0, 0); ctx->gpr[3] = a; ctx->gpr[5] = b; }
        return;
    }
    ppu_hook_call(ctx, body);
}

/* ---- PS3_JOBS1_WAITSTAT=1: diagnostics only (the runner stays off) ----------------------------------------
 * Which job lists the PPU waits for: wall time inside the list wait 0x41FC38 and the number of token tests
 * 0x41D028 that said "not yet", per (SPURS instance u32[h+4], workload u32[h+8]); a line every 10 s. */
#define WS_N 32
static struct { uint32_t spurs, wid; volatile long long wait_ns, waits, polls, busy;
                /* LISTDUMP: waits that met a closed barrier: sum wait start -> barrier open, open -> done; flush -> wait */
                volatile long long bw, bopen_ns, bafter_ns, bstuck, gap_ns, gaps, dumps; } s_ws[WS_N];
static int s_waitstat, s_ldump;
static uint64_t s_ws_t0;
static int ws_slot(uint32_t spurs, uint32_t wid)
{
    for (int i = 0; i < WS_N; i++) {
        if (s_ws[i].spurs == spurs && s_ws[i].wid == wid) return i;
        if (!s_ws[i].spurs && __sync_bool_compare_and_swap(&s_ws[i].spurs, 0, spurs)) { s_ws[i].wid = wid; return i; }
    }
    return WS_N - 1;
}
static void ws_report(void)
{
    const uint64_t t = now_ns();
    if (!s_ws_t0) { s_ws_t0 = t; return; }
    if (t - s_ws_t0 < 10000000000ull) return;
    const double sec = (t - s_ws_t0) / 1e9;
    s_ws_t0 = t;
    for (int i = 0; i < WS_N; i++) {
        if (!s_ws[i].spurs) continue;
        const long long w = __atomic_exchange_n(&s_ws[i].wait_ns, 0, __ATOMIC_RELAXED);
        const long long n = __atomic_exchange_n(&s_ws[i].waits, 0, __ATOMIC_RELAXED);
        const long long p = __atomic_exchange_n(&s_ws[i].polls, 0, __ATOMIC_RELAXED);
        const long long b = __atomic_exchange_n(&s_ws[i].busy, 0, __ATOMIC_RELAXED);
        if (!n && !p) continue;
        fprintf(stderr, "[waitstat] spurs 0x%08X wid %2u: list waits %6lld, %7.1f ms/s waiting (%.3f ms each); token tests %8lld, not done %8lld\n",
                s_ws[i].spurs, s_ws[i].wid, n, w / 1e6 / sec, n ? w / 1e6 / n : 0.0, p, b);
        {
            const long long bw = __atomic_exchange_n(&s_ws[i].bw, 0, __ATOMIC_RELAXED);
            const long long bo = __atomic_exchange_n(&s_ws[i].bopen_ns, 0, __ATOMIC_RELAXED);
            const long long ba = __atomic_exchange_n(&s_ws[i].bafter_ns, 0, __ATOMIC_RELAXED);
            const long long bs = __atomic_exchange_n(&s_ws[i].bstuck, 0, __ATOMIC_RELAXED);
            const long long g = __atomic_exchange_n(&s_ws[i].gap_ns, 0, __ATOMIC_RELAXED);
            const long long gn = __atomic_exchange_n(&s_ws[i].gaps, 0, __ATOMIC_RELAXED);
            if (s_ldump && n)
                fprintf(stderr, "[listdump] spurs 0x%08X wid %2u: %lld of %lld waits met a closed barrier: %.3f ms to open, then %.3f ms "
                        "to done (%lld never seen open); last flush -> wait %.3f ms\n", s_ws[i].spurs, s_ws[i].wid, bw, n,
                        bw ? bo / 1e6 / bw : 0.0, bw ? ba / 1e6 / bw : 0.0, bs, gn ? g / 1e6 / gn : 0.0);
        }
    }
    fflush(stderr);
}
/* ---- PS3_JOBS1_LISTDUMP=1 (with PS3_JOBS1_WAITSTAT=1): what a waited list holds and what its barriers wait for.
 * The flush hook notes, for every job of the flushed list, the dependency cells its kReqDepDec commands (cmd 4)
 * decrement (cell -> producing list / workload / module). A list wait notes the list's closed barriers (type-2
 * entries whose u16 cell is not 0), the token tests inside the wait see when each opens; a slow wait is dumped. */
#define CM_N 512
static struct { uint32_t cell, h, spurs, wid; int module; } s_cm[CM_N];
static SRWLOCK s_cm_lock = SRWLOCK_INIT;
#define FL_N 64
static struct { uint32_t h; volatile uint64_t t; } s_fl[FL_N];
static int cm_find(uint32_t cell)
{
    for (int k = 0; k < CM_N; k++) if (s_cm[k].cell == cell) return k;
    return -1;
}
static void cm_note(uint32_t cell, uint32_t h, int module)
{
    AcquireSRWLockExclusive(&s_cm_lock);
    int k = cm_find(cell);
    if (k < 0) for (k = 0; k < CM_N && s_cm[k].cell; k++) {}
    if (k < CM_N) { s_cm[k].cell = cell; s_cm[k].h = h; s_cm[k].spurs = G32(h + 4); s_cm[k].wid = G32(h + 8); s_cm[k].module = module; }
    ReleaseSRWLockExclusive(&s_cm_lock);
}
static int desc_deps(uint32_t desc, uint32_t len, uint32_t* out, int max)
{
    int n = 0;
    for (uint32_t o = 0; o + 8 <= len && o < 4096; o += 8) {
        const uint32_t F = G32(desc + o), D = G32(desc + o + 4), cmd = (F >> 9) & 7;
        if (cmd == 4 && n < max) out[n++] = D;
        if (cmd == 5) break;
    }
    return n;
}
static void hook_flush_stat(ppu_context* ctx, ppu_hook_body body)
{
    const uint32_t h = (uint32_t)ctx->gpr[3];
    const uint32_t base = G32(h + W_OFF), widx = G32(h + W_OFF + 8);
    for (uint32_t e = 0; e < widx && e < 512; e++) {
        const uint32_t hi = G32(base + 8 * e), lo = G32(base + 8 * e + 4);
        if ((hi & 0xFFFF) != 1) continue;
        uint32_t d[8]; const int nd = desc_deps(lo, (hi >> 16) & 511, d, 8);
        if (!nd) continue;
        const int m = module_of_desc(lo, (hi >> 16) & 511);
        for (int k = 0; k < nd; k++) if (cm_find(d[k]) < 0 || s_cm[cm_find(d[k])].h != h) cm_note(d[k], h, m);
    }
    for (int k = 0; k < FL_N; k++) {
        if (s_fl[k].h == h) { s_fl[k].t = now_ns(); break; }
        if (!s_fl[k].h && __sync_bool_compare_and_swap(&s_fl[k].h, 0, h)) { s_fl[k].t = now_ns(); break; }
    }
    ppu_hook_call(ctx, body);
}
static SPU_THREAD_LOCAL uint32_t t_wh, t_ncell, t_cells[8];
static SPU_THREAD_LOCAL uint64_t t_open[8];
static void ldump_poll(uint32_t h)
{
    if (t_wh != h) return;
    for (uint32_t k = 0; k < t_ncell; k++) if (!t_open[k] && G16(t_cells[k]) == 0) t_open[k] = now_ns();
}
static int ldump_text(uint32_t h, char* buf, int cap)
{
    const uint32_t base = G32(h + W_OFF), widx = G32(h + W_OFF + 8), spurs = G32(h + 4), wid = G32(h + 8);
    int p = snprintf(buf, cap, "[listdump] list %08X spurs %08X wid %u: widx %u, quad +2 %u, ready %u, contention %u; entries:",
                     h, spurs, wid, widx, G16(G32(h) + 0x40 + 16 * ARRAY_IDX + 2), wid < 16 ? G8(spurs + wid) : 0,
                     wid < 16 ? G8(spurs + 0x20 + wid) : 0);
    for (uint32_t e = 0; e < widx && e < 24 && p < cap - 200; e++) {
        const uint32_t hi = G32(base + 8 * e), lo = G32(base + 8 * e + 4), type = hi & 0xFFFF;
        if (type == 1) {
            uint32_t d[4]; const int nd = desc_deps(lo, (hi >> 16) & 511, d, 4);
            p += snprintf(buf + p, cap - p, " [%u]job %d", e, module_of_desc(lo, (hi >> 16) & 511));
            for (int k = 0; k < nd; k++) p += snprintf(buf + p, cap - p, " dec %08X", d[k]);
        } else if (type == 2) {
            const int k = cm_find(lo);
            p += snprintf(buf + p, cap - p, " [%u]BARRIER cell %08X = %u (wakes wid %u x%u)", e, lo, G16(lo), G8(lo + 2), G8(lo + 3));
            if (k >= 0) p += snprintf(buf + p, cap - p, " <- list %08X spurs %08X wid %u job %d", s_cm[k].h, s_cm[k].spurs, s_cm[k].wid, s_cm[k].module);
            else p += snprintf(buf + p, cap - p, " <- producer unknown");
        } else p += snprintf(buf + p, cap - p, " [%u]type %u %08X:%08X", e, type, hi, lo);
    }
    return p;
}
static void hook_list_wait_stat(ppu_context* ctx, ppu_hook_body body)
{
    const uint32_t h = (uint32_t)ctx->gpr[3];
    const int i = ws_slot(G32(h + 4), G32(h + 8));
    char dump[2048]; dump[0] = 0;
    if (s_ldump) {
        t_ncell = 0;
        const uint32_t base = G32(h + W_OFF), widx = G32(h + W_OFF + 8);
        for (uint32_t e = 0; e < widx && e < 512 && t_ncell < 8; e++) {
            const uint32_t hi = G32(base + 8 * e), lo = G32(base + 8 * e + 4);
            if ((hi & 0xFFFF) == 2 && G16(lo) != 0) { t_cells[t_ncell] = lo; t_open[t_ncell++] = 0; }
        }
        t_wh = h;
        ldump_text(h, dump, sizeof dump);
        for (int k = 0; k < FL_N; k++) if (s_fl[k].h == h) {
            __atomic_add_fetch(&s_ws[i].gap_ns, (long long)(now_ns() - s_fl[k].t), __ATOMIC_RELAXED);
            __atomic_add_fetch(&s_ws[i].gaps, 1, __ATOMIC_RELAXED);
            break;
        }
    }
    const uint64_t t = now_ns();
    ppu_hook_call(ctx, body);
    const uint64_t t1 = now_ns();
    __atomic_add_fetch(&s_ws[i].wait_ns, (long long)(t1 - t), __ATOMIC_RELAXED);
    __atomic_add_fetch(&s_ws[i].waits, 1, __ATOMIC_RELAXED);
    if (s_ldump) {
        t_wh = 0;
        if (t_ncell) {
            uint64_t op = 0; int stuck = 0;
            for (uint32_t k = 0; k < t_ncell; k++) { if (!t_open[k]) stuck = 1; else if (t_open[k] > op) op = t_open[k]; }
            if (stuck) __atomic_add_fetch(&s_ws[i].bstuck, 1, __ATOMIC_RELAXED);
            else {
                __atomic_add_fetch(&s_ws[i].bw, 1, __ATOMIC_RELAXED);
                __atomic_add_fetch(&s_ws[i].bopen_ns, (long long)(op - t), __ATOMIC_RELAXED);
                __atomic_add_fetch(&s_ws[i].bafter_ns, (long long)(t1 - op), __ATOMIC_RELAXED);
            }
        }
        if (t1 - t > 2000000 && __atomic_add_fetch(&s_ws[i].dumps, 1, __ATOMIC_RELAXED) % 200 == 1) {
            fprintf(stderr, "%s | waited %.3f ms, %u closed barrier(s)", dump, (t1 - t) / 1e6, t_ncell);
            for (uint32_t k = 0; k < t_ncell; k++)
                fprintf(stderr, " %08X opened %s%.3f ms", t_cells[k], t_open[k] ? "+" : "never ", t_open[k] ? (t_open[k] - t) / 1e6 : 0.0);
            fprintf(stderr, "\n");
            fflush(stderr);
        }
    }
    ws_report();
}
/* PPU-wait boost (spurs_kernel.c kselect): a "not yet" marks the list's workload as waited for */
extern volatile uint32_t g_spurs_wait_inst;
extern volatile uint64_t g_spurs_wait_tsc[16];
static int s_boost_on = 1;
static inline void boost_mark(uint32_t h)
{
    const uint32_t wid = G32(h + 8);
    if (wid < 16) { g_spurs_wait_inst = G32(h + 4); g_spurs_wait_tsc[wid] = __rdtsc(); }
}
static void hook_token_test_boost(ppu_context* ctx, ppu_hook_body body)
{
    const uint32_t h = (uint32_t)ctx->gpr[3];
    ppu_hook_call(ctx, body);
    if (!(uint32_t)ctx->gpr[3]) boost_mark(h);
}
static void hook_token_test_stat(ppu_context* ctx, ppu_hook_body body)
{
    const uint32_t h = (uint32_t)ctx->gpr[3];
    const int i = ws_slot(G32(h + 4), G32(h + 8));
    ppu_hook_call(ctx, body);
    if (s_ldump) ldump_poll(h);
    __atomic_add_fetch(&s_ws[i].polls, 1, __ATOMIC_RELAXED);
    if (!(uint32_t)ctx->gpr[3]) { __atomic_add_fetch(&s_ws[i].busy, 1, __ATOMIC_RELAXED); if (s_boost_on) boost_mark(h); }
}

void wws_runner1_link(void) {}

void inf1_dlogic_install(void);   /* libs/game/inf1_dlogic.c */
void inf1_mloop_install(void);    /* libs/game/inf1_mloop.c */
__attribute__((constructor)) static void wws_runner1_ctor(void)
{
    inf1_dlogic_install();
    inf1_mloop_install();
    const char* e = getenv("PS3_NATIVE_JOBS1");
    s_boost_on = env_int("PS3_PPU_WAIT_BOOST", 1);
    if ((!e || !*e || !strcmp(e, "0")) && env_int("PS3_JOBS1_WAITSTAT", 0)) {
        s_waitstat = 1;
        ppu_hook_set(H1_LIST_WAIT, hook_list_wait_stat);
        ppu_hook_set(H1_TOKEN_TEST, hook_token_test_stat);
        s_ldump = env_int("PS3_JOBS1_LISTDUMP", 0);
        if (s_ldump) ppu_hook_set(H1_FLUSH, hook_flush_stat);
        fprintf(stderr, "[waitstat] on: PPU waits per SPURS instance / workload, every 10 s%s\n", s_ldump ? " (+ list dumps)" : "");
        return;
    }
    if (!e || !*e || !strcmp(e, "0")) {
        if (s_boost_on) {
            ppu_hook_set(H1_TOKEN_TEST, hook_token_test_boost);
            fprintf(stderr, "[spurs] PPU-wait boost on (PS3_PPU_WAIT_BOOST=0: off)\n");
        }
        return;
    }
    s_on = 1;
    s_all = !strcmp(e, "1");
    if (!s_all) for (const char* p = e; *p;) { char* q; const long v = strtol(p, &q, 10); if (q == p) { p++; continue; } if (v >= 0 && v < 256) s_mod_on[v] = 1; p = q; }
    s_threads = env_int("PS3_NATIVE_JOBS1_THREADS", 4);
    if (s_threads < 1) s_threads = 1;
    if (s_threads > 16) s_threads = 16;
    s_stats = env_int("PS3_NATIVE_JOBS1_STATS", 0);
    s_log = env_int("PS3_NATIVE_JOBS1_LOG", 0);
    s_help = env_int("PS3_NATIVE_JOBS1_HELP", 0);
    s_prio = env_int("PS3_JOBS1_PRIO", 1);
    s_chain = env_int("PS3_JOBS1_WAKE_CHAIN", 0);
    s_tokfirst = env_int("PS3_JOBS1_TOKFIRST", 1);
    s_numfree = env_int("PS3_JOBS1_NUMFREE", 0);
    s_spin = env_int("PS3_JOBS1_SPIN", 2000);
    { const char* ns = getenv("PS3_JOBS1_HINUM"); if (!ns || !*ns) ns = "202,205,220";
      for (const char* p = ns; p && *p;) { char* q; const long v = strtol(p, &q, 10); if (q == p) { p++; continue; } if (v >= 0 && v < 256) s_hinum[v] = 1; p = q; } }
    { const char* lw = getenv("PS3_JOBS1_LOW"); if (lw && *lw) s_low = (unsigned)strtoul(lw, NULL, 16); }
    ppu_hook_set(H1_FLUSH, hook_flush);
    ppu_hook_set(H1_LIST_WAIT, hook_list_wait);
    ppu_hook_set(H1_TOKEN_TEST, hook_token_test);
}

/* after main: the lift's slots are registered by now */
void wws_runner1_check(void)
{
    if (!s_on) return;
    if (!ppu_hook_exists(H1_FLUSH) || !ppu_hook_exists(H1_LIST_WAIT) || !ppu_hook_exists(H1_TOKEN_TEST)) {
        fprintf(stderr, "[jobs1] FATAL: PS3_NATIVE_JOBS1 is on but the game module has no hook slot at 0x%X/0x%X/0x%X "
                "(lift with base/infamous1/cheats: rebuild_inf1.py PORT_CHEATS=1)\n", H1_FLUSH, H1_LIST_WAIT, H1_TOKEN_TEST);
        fflush(stderr);
        exit(3);
    }
}
