/* wws_native.c -- the WWS job manager's per-job work in host C (Track B1). See wws_native.h.
 *
 * Read from the lifted policy module (work/port/spu/wwsjob_pm_at_008E5B00, disassembly of the image at
 * guest 0x8E5B00) and kept to its local-store formats, so the job module sees the local store it sees
 * under the policy module, and the C API below answers exactly what the module's API answers:
 *
 *   LS 0x0000        interrupt vector word (never taken here: the context's event mask is 0)
 *   LS 0x01C0/0x1D0  the kernel words the module copies into the job context
 *   LS 0x0A00..3880  the policy module image itself (its API table at 0x1360, data tables)
 *   LS 0x0C00        the job's command list (desc, `len` bytes); the job's parameters follow RunJob
 *   LS 0x0DF0        buffer sets: [3 job slots][16] u32 {firstPage, pagesPerBuf, reserved<<7|numBufs, firstBuf}
 *   LS 0x0EB0        buffers: [3][32] u64 {E0: free<<31|share<<30|wifd<<29|handed<<28|used<<27|tag<<22|size16<<8|stamp,
 *                                        E1: EA&~15 | set}
 *   LS 0x11B0        logical -> physical buffer map: [3][32] u8 (0xFF = none)
 *   LS 0x1230/0x1250/0x1270  page masks (256 LS pages of 1 KB, MSB first): used / shareable / reserved
 *   LS 0x1290        DMA tag mask (bit t = tag t taken; tags 0..7 belong to the manager)
 *   LS 0x12A0..0x1300 load / run / store slot state, LS 0x1330.. the job context the job's r3 points at:
 *                    +0 {spuNum, 0x1F, 0, spurs}, +0x10 {wid<<16|index, ...}, +0x20 the parameter pointer,
 *                    +0x30.. the API: +0x34 get buffer, +0x3C alloc tag, +0x40 free tag, +0x44 load next job
 *   LS 0x1440        in-flight records: [3] {ctrl|slot, end buffer<<16|shareable, index, deps} + 4 dep EAs
 *   LS 0x3E000       the module's stack canary 0x71077345; the job's stack pointer is 0x3F990
 *
 * Differences that are not visible to a job: one job at a time per worker (the module pipelines load /
 * run / store of three), so a double-buffered set always gets physical buffer 0, DMA tags start at 31 for
 * every job, and the next job is never claimed from inside LoadNextJob. A shareable buffer (the job code,
 * 218's rig) is kept between two jobs of a worker exactly when the module would keep it: same EA, same
 * pages, the new size not larger. */
#include "wws_native.h"
#include "../../runtime/spu/spu_context.h"
#include "../../runtime/spu/spu_coherency.h"
#include "../../runtime/spu/spu_jobrec.h"
#ifndef _WIN32
#include "../../runtime/platform/msvc_compat.h"   /* _aligned_malloc */
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern uint8_t* vm_base;
extern u128 spu_rdch(spu_context* ctx, uint32_t channel);
extern void spu_wrch(spu_context* ctx, uint32_t channel, u128 value);
extern void spu_indirect_branch(spu_context* ctx);
extern void spu_drain_call(spu_context* ctx, uint32_t return_pc);
extern int  spu_run_with_halt(void (*entry)(spu_context*), spu_context* ctx);
extern void spu_begin_image(int image_id);
extern void spu_register_function(uint32_t addr, void (*fn)(spu_context*));
extern void (*g_spu_line_commit_hook)(uint32_t line);
extern int  spu_overlay_match_sig(const uint8_t hdr[16]);
extern void (*spu_find_function(int image_id, uint32_t addr))(spu_context*);

/* inFAMOUS 2's build of the policy module (work/port/spu/wwsjob_pm_at_008E5B00, image 3 of its spu_workloads.c) */
wws_pm_layout g_wws_pm = {
    0x008E5B00u, 0x2E80u, 3, 0x3218u, 0x1AE8u,
    { 0x1670u, 0x2EB0u, 0x16E0u, 0x1738u, 0x1740u, 0x1760u, 0x1A58u, 0x1A78u, 0x19F8u }, 0, 0
};
void wws_pm_layout_set(const wws_pm_layout* l) { g_wws_pm = *l; }
#define WWS_PM_IMAGE (g_wws_pm.image)

/* ---- local store, big-endian ------------------------------------------------------------- */
static inline uint32_t L32(const spu_context* c, uint32_t a)
{
    const uint8_t* p = c->ls + (a & SPU_LS_MASK);
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static inline void W32(spu_context* c, uint32_t a, uint32_t v)
{
    uint8_t* p = c->ls + (a & SPU_LS_MASK);
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}
static inline void W16(spu_context* c, uint32_t a, uint32_t v)
{
    uint8_t* p = c->ls + (a & SPU_LS_MASK);
    p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v;
}
static inline void WQ(spu_context* c, uint32_t a, uint32_t w0, uint32_t w1, uint32_t w2, uint32_t w3)
{
    W32(c, a, w0); W32(c, a + 4, w1); W32(c, a + 8, w2); W32(c, a + 12, w3);
}
static inline void WSPLAT(spu_context* c, uint32_t a, uint32_t v) { WQ(c, a, v, v, v, v); }
static inline u128 U(uint32_t w0) { u128 v; memset(&v, 0, sizeof v); v._u32[0] = w0; return v; }
static inline void WR(spu_context* c, uint32_t ch, uint32_t v) { spu_wrch(c, ch, U(v)); }
static inline uint32_t SHL(uint32_t v, uint32_t n) { n &= 0x3F; return n < 32 ? v << n : 0; }   /* SPU shl */

enum {
    LS_CMDS = 0xC00, LS_SETS = 0xDF0, LS_BUFS = 0xEB0, LS_MAP = 0x11B0,
    LS_PG_USED = 0x1230, LS_PG_SHARE = 0x1250, LS_PG_RES = 0x1270, LS_TAGS = 0x1290,
    LS_LOADSTATE = 0x12A0, LS_JOBSTATE = 0x12B0, LS_CLAIMSLOT = 0x12C0, LS_LOADSLOT = 0x12D0,
    LS_RUNSLOT = 0x12E0, LS_STORESLOT = 0x12F0, LS_PREVSLOT = 0x1300, LS_SETPTR = 0x1310,
    LS_CODE = 0x1320, LS_JOBCTX = 0x1330, LS_JOBCTX1 = 0x1340, LS_PARAMS = 0x1350,
    LS_AUDIT = 0x1390, LS_RECCOPY = 0x13A0, LS_NEXTBUF = 0x13B0, LS_FREEBUFS = 0x13C0,
    LS_R4 = 0x13D0, LS_JOBCNT = 0x13E0, LS_CTRL = 0x13F0, LS_WID = 0x1400,
    LS_CLAIM_C = 0x1410, LS_CLAIM_E = 0x1420, LS_CLAIM_S = 0x1430, LS_REC = 0x1440,
    LS_STACK_TOP = 0x3F990, LS_CANARY = 0x3E000,
};

/* ---- page masks: 256 pages, page p = bit (7 - p%8) of byte p/8 ----------------------------- */
typedef struct { uint8_t b[32]; } pgmask;
/* (jw1, 2026-12-01) PS3_WWS_PGMASK_LEAN (default 1; 0 = the byte loops below, as before): the page masks a whole word
 * at a time. pg_range set its bits one page at a time (up to 256 iterations: a buffer set's pages), and the other three
 * walked 32 bytes with ctx->ls reloaded at every byte (a uint8_t store may alias it): ~60 % of wws_native_run's time,
 * ~1.2 us of every lifted job (agent jw1's profile). The lean forms write / test the same bytes: pg_range fills the bytes
 * the page range covers whole with 0xFF and the partial first / last byte with the same MSB-first bits; pg_or / pg_clr /
 * pg_overlap do the same OR / AND-NOT / test on four 8-byte words of the same 32 bytes. Read once. */
static int s_pgmask_lean = -1;
static __attribute__((noinline, cold)) int pgmask_lean_init(void)
{
    const char* e = getenv("PS3_WWS_PGMASK_LEAN");
    const int on = e && e[0] == '1'; /* native/all 2026-12-12: default off (PR #188 job path; the open route stuck in a cutscene with it on) */
    fprintf(stderr, "[wws] the runner's page masks word-wise (PS3_WWS_PGMASK_LEAN): %s\n", on ? "on" : "off");
    __atomic_store_n(&s_pgmask_lean, on, __ATOMIC_RELAXED);
    return on;
}
static inline int pgmask_lean(void)
{
    const int v = __atomic_load_n(&s_pgmask_lean, __ATOMIC_RELAXED);
    return __builtin_expect(v >= 0, 1) ? v : pgmask_lean_init();
}
static void pg_range(pgmask* m, uint32_t first, uint32_t n)
{
    memset(m, 0, sizeof *m);
    if (pgmask_lean()) {
        const uint32_t hi = first + n < 256u ? first + n : 256u;   /* pages [first, hi); first + n cannot wrap (both < 2^16) */
        if (first >= hi) return;
        const uint32_t b0 = first >> 3, b1 = (hi - 1u) >> 3;
        const uint8_t fm = (uint8_t)(0xFFu >> (first & 7)), lm = (uint8_t)(0xFFu << (7 - ((hi - 1u) & 7)));
        if (b0 == b1) { m->b[b0] = (uint8_t)(fm & lm); return; }
        m->b[b0] = fm;
        if (b1 > b0 + 1) memset(&m->b[b0 + 1], 0xFF, b1 - b0 - 1);
        m->b[b1] = lm;
        return;
    }
    for (uint32_t p = first; p < first + n && p < 256; p++) m->b[p >> 3] |= (uint8_t)(0x80u >> (p & 7));
}
static int pg_overlap(const spu_context* c, uint32_t at, const pgmask* m)
{
    if (pgmask_lean()) {
        uint64_t a[4], b[4];
        memcpy(a, c->ls + at, 32); memcpy(b, m->b, 32);
        return ((a[0] & b[0]) | (a[1] & b[1]) | (a[2] & b[2]) | (a[3] & b[3])) != 0;
    }
    for (int i = 0; i < 32; i++) if (c->ls[at + i] & m->b[i]) return 1;
    return 0;
}
static void pg_or(spu_context* c, uint32_t at, const pgmask* m)
{
    if (pgmask_lean()) {
        uint8_t* p = c->ls + at;
        uint64_t a[4], b[4];
        memcpy(a, p, 32); memcpy(b, m->b, 32);
        a[0] |= b[0]; a[1] |= b[1]; a[2] |= b[2]; a[3] |= b[3];
        memcpy(p, a, 32);
        return;
    }
    for (int i = 0; i < 32; i++) c->ls[at + i] |= m->b[i];
}
static void pg_clr(spu_context* c, uint32_t at, const pgmask* m)
{
    if (pgmask_lean()) {
        uint8_t* p = c->ls + at;
        uint64_t a[4], b[4];
        memcpy(a, p, 32); memcpy(b, m->b, 32);
        a[0] &= ~b[0]; a[1] &= ~b[1]; a[2] &= ~b[2]; a[3] &= ~b[3];
        memcpy(p, a, 32);
        return;
    }
    for (int i = 0; i < 32; i++) c->ls[at + i] &= (uint8_t)~m->b[i];
}

/* ---- the worker ---------------------------------------------------------------------------- */
typedef struct cached_buf {   /* a shareable buffer the previous job of this worker left in its local store */
    uint32_t ea, size16, first_page, ppb, valid;
} cached_buf;

struct wws_worker {
    spu_context* ctx;
    spu_context* vctx;         /* PS3_NATIVE_JOBS_VERIFY: the lifted policy module stages the same job here */
    uint8_t* vfirst;           /* and what it staged right before: main memory another thread writes meanwhile is no difference */
    uint32_t spu_num;
    uint32_t pm_loaded;
    uint32_t job_count;        /* LS_JOBCNT */
    cached_buf cache[16];      /* by buffer set */
};

static volatile uint64_t s_jobs, s_reuse, s_loads, s_verified, s_verify_bad, s_verify_moved;
static int s_verify = -1;
void wws_native_verify_stats(uint64_t* verified, uint64_t* bad, uint64_t* moved) { *verified = s_verified; *bad = s_verify_bad; *moved = s_verify_moved; }
void wws_native_stats(uint64_t* jobs, uint64_t* code_reuse, uint64_t* code_loads)
{
    if (jobs) *jobs = s_jobs;
    if (code_reuse) *code_reuse = s_reuse;
    if (code_loads) *code_loads = s_loads;
}

void wws_native_api_register(void);

wws_worker* wws_worker_create(uint32_t spu_num)
{
    wws_native_api_register();
    wws_worker* w = (wws_worker*)calloc(1, sizeof *w);
    spu_context* c = (spu_context*)_aligned_malloc(sizeof(spu_context), 64);
    if (!w || !c) { fprintf(stderr, "[wws] out of memory\n"); abort(); }
    spu_context_init(c, 0x7000u + spu_num);
    c->image_id = WWS_NATIVE_IMAGE;
    c->policy_mode = 0;
    c->event_mask = 0;                    /* no interrupts: every DMA here completes at once */
    w->ctx = c;
    w->spu_num = spu_num;
    return w;
}
void wws_worker_set_spu_num(wws_worker* w, uint32_t spu_num) { w->spu_num = spu_num; }
uint32_t wws_worker_spu_num(const wws_worker* w) { return w->spu_num; }
struct spu_context* wws_worker_ctx(wws_worker* w) { return w->ctx; }
void wws_worker_park(wws_worker* w)
{
    if (w && spu_coh_registered(w->ctx)) spu_coh_unregister(w->ctx);   /* no job runs on it: no live reservation */
}

/* Its last job stopped half-way: the next one finds the local store as on a new worker (tags, kept buffers, no reservation). */
void wws_worker_reset(wws_worker* w)
{
    if (!w) return;
    wws_worker_park(w);
    w->pm_loaded = 0;
    memset(w->cache, 0, sizeof w->cache);
}

/* What the policy module's start (0x2B60) leaves in the local store that a job can see. */
static void pm_template(wws_worker* w)
{
    spu_context* c = w->ctx;
    memcpy(c->ls + 0xA00, vm_base + WWS_PM_EA, WWS_PM_SIZE);
    WSPLAT(c, 0x0, 0x30014580u);                       /* the interrupt vector the module plants */
    WSPLAT(c, LS_CANARY, 0x71077345u);
    WSPLAT(c, LS_CLAIMSLOT, 0);
    WSPLAT(c, LS_PREVSLOT, 2);
    WSPLAT(c, 0x14A0, 0);
    WSPLAT(c, 0xD80, 0xB00); WSPLAT(c, 0xDD0, 0); WSPLAT(c, 0xDC0, 0); WSPLAT(c, 0xD90, 0); WSPLAT(c, 0xDB0, 0);
    WSPLAT(c, LS_STORESLOT, 0xFFFFFFFFu);
    WSPLAT(c, LS_RUNSLOT, 0xFFFFFFFFu);
    w->pm_loaded = 1;
}

/* ---- DMA through the context's MFC (the engine's own semantics: lists, overlay notes) ---- */
/* (dm1, 2026-11-25) PS3_WWS_DMA_LEAN (default 1; 0 = every channel access through spu_wrch / spu_rdch, as before):
 * the staging DMAs' channel accesses the way the lifted code makes them (spu_helpers.h spu_wrch_inl / spu_rdch_inl,
 * under the same conditions: the inline stores published by spu_wrch, the fast channels on, the recorder off) --
 * the parameter channels as context-field stores, MFC_Cmd through spu_wrch_cmd_fast, MFC_WrTagUpdate through
 * spu_wrch_tagupd_fast, MFC_RdTagStat as the context field -- instead of six out-of-line spu_wrch calls (the u128
 * through memory, its gates and channel switch) a DMA: 85 % of all spu_wrch calls on the street (~14 k a frame).
 * Each form does what spu_wrch does for that channel under those conditions. */
extern void spu_wrch_cmd_fast(spu_context* ctx, uint32_t cmd);
extern void spu_wrch_tagupd_fast(spu_context* ctx, uint32_t v);
static int s_wws_dma_lean = -1;
static __attribute__((noinline, cold)) int wws_dma_lean_init(void)
{
    const char* e = getenv("PS3_WWS_DMA_LEAN");
    const int on = e && e[0] == '1'; /* native/all 2026-12-12: default off (PR #188 job path; the open route stuck in a cutscene with it on) */
    fprintf(stderr, "[wws] the staging DMAs' channel accesses inline (PS3_WWS_DMA_LEAN): %s\n", on ? "on" : "off");
    __atomic_store_n(&s_wws_dma_lean, on, __ATOMIC_RELAXED);
    return on;
}
static inline int wws_dma_lean(void)
{
    const int v = __atomic_load_n(&s_wws_dma_lean, __ATOMIC_RELAXED);
    return __builtin_expect(v >= 0, 1) ? v : wws_dma_lean_init();
}
/* a parameter channel (LSA, EAH, EAL, Size, TagID, WrTagMask) */
static inline __attribute__((always_inline)) void WRP(spu_context* c, uint32_t ch, uint32_t v)
{
    if (wws_dma_lean() && __builtin_expect(g_spu_wrch_inline > 0 && !g_spu_jobrec_mode, 1)) {
        switch (ch) {
        case MFC_LSA:       c->mfc_lsa = v; return;
        case MFC_EAH:       c->mfc_eah = v; return;
        case MFC_EAL:       c->mfc_eal = v; return;
        case MFC_Size:      c->mfc_size = v; return;
        case MFC_TagID:     c->mfc_tag = v & 0x1F; return;
        case MFC_WrTagMask: c->mfc_tag_mask = v; return;
        default: break;
        }
    }
    WR(c, ch, v);
}
static inline __attribute__((always_inline)) void WRC(spu_context* c, uint32_t cmd)
{
    if (wws_dma_lean() && __builtin_expect(g_spu_fastch > 0 && !g_spu_jobrec_mode, 1)) { spu_wrch_cmd_fast(c, cmd); return; }
    WR(c, MFC_Cmd, cmd);
}
static void dma(spu_context* c, uint32_t lsa, uint32_t ea, uint32_t size, uint32_t tag, uint32_t cmd)
{
    WRP(c, MFC_LSA, lsa);
    WRP(c, MFC_EAH, 0);
    WRP(c, MFC_EAL, ea);
    WRP(c, MFC_Size, size);
    WRP(c, MFC_TagID, tag);
    WRC(c, cmd);
}
static void dma_wait(spu_context* c, uint32_t tag_mask)
{
    WRP(c, MFC_WrTagMask, tag_mask);
    if (wws_dma_lean() && __builtin_expect(g_spu_fastch > 0 && !g_spu_jobrec_mode, 1)) spu_wrch_tagupd_fast(c, 2);
    else WR(c, MFC_WrTagUpdate, 2);
    if (wws_dma_lean() && __builtin_expect(g_spu_rdch_inline > 0 && !g_spu_jobrec_mode, 1)) (void)c->mfc_tag_status;
    else (void)spu_rdch(c, MFC_RdTagStat);
}
static void dma_wait_all(spu_context* c) { dma_wait(c, 0xFFFFFFFFu); }

/* ---- the command list (0x1AE8 and its handlers), for ONE job in load slot `L` -------------- */
typedef struct stage_state {
    uint32_t L, prev, code_lsa, params, set_ptr, done;
    uint32_t code_key;           /* the set << 5 | buffer that RunJob names: the job's code. Its set differs by title and
                                  * module (inFAMOUS 2: 0; inFAMOUS: 0, 2 or 3, and set 0 is then the job's data) */
    const char* why;
} stage_state;

/* 0x1B50 kReserveBufSet */
static int cmd_reserve(wws_worker* w, stage_state* st, uint32_t F, uint32_t D)
{
    spu_context* c = w->ctx;
    const uint32_t set = (F >> 5) & 15;
    const uint32_t first = D >> 24, ppb = (D >> 16) & 0xFF, nb = (D >> 8) & 0xFF;
    const uint32_t next = L32(c, LS_NEXTBUF), freeb = L32(c, LS_FREEBUFS);
    pgmask m; pg_range(&m, first, ppb * nb);
    if (pg_overlap(c, LS_PG_RES, &m)) { st->why = "ReserveBufSet: pages already reserved"; return 0; }
    if (nb > freeb) { st->why = "ReserveBufSet: out of buffers"; return 0; }
    pg_or(c, LS_PG_RES, &m);
    W32(c, LS_SETS + st->L * 64 + set * 4, (D & 0xFFFFFF00u) | 0x8000u | (next & 0xFF));
    for (uint32_t i = 0; i < nb; i++) {                /* each buffer: free, owned by this set */
        W32(c, LS_BUFS + (next + i) * 8, 0x80000000u);
        W32(c, LS_BUFS + (next + i) * 8 + 4, set);
    }
    WSPLAT(c, LS_NEXTBUF, next + nb);
    WSPLAT(c, LS_FREEBUFS, freeb - nb);
    return 1;
}

/* PS3_NATIVE_JOBS_VERIFY: where the job's buffers came from, to name the memory behind a difference */
static SPU_THREAD_LOCAL struct { uint32_t lsa, bytes, d, list; } t_loads[32];
static SPU_THREAD_LOCAL uint32_t t_loads_n;
static uint32_t be32p(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
static uint32_t came_from(const spu_context* c, uint32_t at)        /* main memory behind a local store address; 0: not from a load */
{
    for (uint32_t i = 0; i < t_loads_n; i++) {
        uint32_t lsa = t_loads[i].lsa;
        if (!t_loads[i].list) { if (at >= lsa && at < lsa + t_loads[i].bytes) return (t_loads[i].d & ~15u) + (at - lsa); continue; }
        for (uint32_t e = 0; e + 8 <= t_loads[i].bytes; e += 8) {
            const uint32_t n = be32p(vm_base + (t_loads[i].d & ~15u) + e) & 0x7FFFu, ea = be32p(vm_base + (t_loads[i].d & ~15u) + e + 4);
            lsa += (ea - lsa) & 15u;
            if (at >= lsa && at < lsa + n) return ea + (at - lsa);
            lsa = (lsa + n + 15u) & ~15u;
        }
    }
    (void)c;
    return 0;
}
/* the DMAs of a buffer's load: a list (fetched to the end of the buffer's pages, then gathered) or 16 KB pieces */
static void load_buffer(spu_context* c, uint32_t F, uint32_t D, uint32_t page, uint32_t ppb, uint32_t tag)
{
    const uint32_t lsa = page << 10, bytes = ((F >> 18) & 0x3FFF) << 4;
    if (s_verify > 0 && t_loads_n < 32) { t_loads[t_loads_n].lsa = lsa; t_loads[t_loads_n].bytes = bytes; t_loads[t_loads_n].d = D; t_loads[t_loads_n++].list = F & 0x4000u; }
    if (F & 0x4000u) {
        const uint32_t lls = ((page + ppb) << 10) - bytes - ((D & 7) << 4);
        dma(c, lls, D & ~15u, bytes, tag, 0x40);
        WRP(c, MFC_LSA, lsa);
        WRP(c, MFC_EAL, lls);
        WRC(c, 0x45);                                  /* GETLB (size and tag as above) */
        return;
    }
    uint32_t left = bytes, at = lsa, ea = D & ~15u;
    for (;;) {                                         /* 16 KB pieces, as the module issues them */
        const uint32_t n = left < 16384u ? left : 16384u;
        dma(c, at, ea, n, tag, 0x40);
        at += n; ea += n; left -= n;
        if (n < 16384u) break;
    }
}

/* 0x1C28 kUseBuffer (the paths this game's descriptors use: load / list load / no load, shareable) */
static int cmd_use(wws_worker* w, stage_state* st, uint32_t F, uint32_t D)
{
    spu_context* c = w->ctx;
    const uint32_t set = (F >> 5) & 15, lb = F & 31;
    if (F & 0x10000u) { st->why = "UseBuffer: the 'already placed' form"; return 0; }
    const uint32_t S = L32(c, LS_SETS + st->L * 64 + set * 4);
    if (!S) { st->why = "UseBuffer: set not reserved"; return 0; }
    const uint32_t first = S >> 24, ppb = (S >> 16) & 0xFF, nb = (S >> 8) & 0x7F, fbi = S & 0xFF;
    /* the least recently used free physical buffer: in a fresh row, the first free one */
    uint32_t p = 0xFF;
    for (uint32_t j = 0; j < nb; j++) if (L32(c, LS_BUFS + (fbi + j) * 8) & 0x80000000u) { p = j; break; }
    if (p == 0xFF) { st->why = "UseBuffer: no free buffer"; return 0; }
    const uint32_t page = first + ppb * p, ent = LS_BUFS + (fbi + p) * 8;
    const uint32_t size16 = (F >> 18) & 0x3FFF;
    const uint32_t e1 = (D & ~15u) | (L32(c, ent + 4) & 15);
    uint32_t e_size16 = size16;   /* a reused buffer keeps the size it was loaded with */
    if (F & 0x8000u) {
        const uint32_t tag = 1;                        /* kLoadJob_readBuffers */
        const uint32_t lsa = page << 10;
        cached_buf* cb = &w->cache[set];
        const int share = (F & 0x2000u) != 0;
        if (share && !(F & 0x4000u) && cb->valid && cb->ea == (D & ~15u) && cb->first_page == first &&
            cb->ppb == ppb && size16 <= cb->size16 && p == 0 &&
            /* the job's code never changes. Any other shared buffer is the game's data (218's rig): a worker
             * now keeps one module's store for minutes (PS3_NATIVE_JOBS_LSCACHE), and level streaming may have put another
             * rig at the same address, so the bytes decide */
            ((F & 0x1FFu) == st->code_key || memcmp(c->ls + lsa, vm_base + (D & ~15u), (size_t)cb->size16 << 4) == 0)) {
            __atomic_add_fetch(&s_reuse, 1, __ATOMIC_RELAXED);   /* the module's shareable reuse: no load */
            e_size16 = cb->size16;
        } else {
            cb->valid = 0;
            load_buffer(c, F, D, page, ppb, tag);
            if ((F & 0x1FFu) == st->code_key && !(F & 0x4000u)) __atomic_add_fetch(&s_loads, 1, __ATOMIC_RELAXED);
            if (share && !(F & 0x4000u)) {
                cb->ea = D & ~15u; cb->size16 = size16; cb->first_page = first; cb->ppb = ppb; cb->valid = (p == 0);
            }
        }
    } else {
        w->cache[set].valid = 0;                       /* the pages hold something else now */
    }
    /* any cached buffer of ANOTHER set whose pages this buffer covers is gone */
    for (uint32_t k = 0; k < 16; k++) {
        cached_buf* o = &w->cache[k];
        if (k == set || !o->valid) continue;
        if (o->first_page < page + ppb && page < o->first_page + o->ppb) o->valid = 0;
    }
    const uint32_t e0 = 0x08000000u | ((F & 0x3000u) << 17) | (e_size16 << 8) | (w->job_count & 0xFF);
    W32(c, ent, e0);
    W32(c, ent + 4, e1);
    c->ls[LS_MAP + fbi + lb] = (uint8_t)p;
    pgmask m; pg_range(&m, page, ppb);
    pg_or(c, LS_PG_USED, &m);
    if (F & 0x3000u) {
        pg_or(c, LS_PG_SHARE, &m);
        const uint32_t r = LS_REC + st->L * 32;
        W32(c, r + 4, L32(c, r + 4) | 0xFFFFu);
    }
    return 1;
}

/* 0x2158 kUnreserveBufSets */
static int cmd_unreserve(wws_worker* w, stage_state* st, uint32_t F, uint32_t D)
{
    spu_context* c = w->ctx;
    (void)F;
    for (uint32_t k = 0; k < 16; k++) {
        if (!(D & (1u << k))) continue;
        const uint32_t a = LS_SETS + st->L * 64 + k * 4, S = L32(c, a);
        const uint32_t first = S >> 24, ppb = (S >> 16) & 0xFF, nb = (S >> 8) & 0x7F;
        W32(c, a, S & ~0x8000u);
        pgmask m; pg_range(&m, first, nb * ppb);
        pg_clr(c, LS_PG_RES, &m);
    }
    return 1;
}

/* 0x21F8 kReqDepDec */
static int cmd_depdec(wws_worker* w, stage_state* st, uint32_t F, uint32_t D)
{
    spu_context* c = w->ctx;
    (void)F;
    const uint32_t r = LS_REC + st->L * 32, n = L32(c, r + 12);
    if (n >= 4) { st->why = "ReqDepDec: more than 4"; return 0; }
    W32(c, r + 16 + n * 4, D);
    W32(c, r + 12, n + 1);
    return 1;
}

/* 0x2244 kRunJob (its own set/buffer fields name the code buffer) */
static int cmd_run(wws_worker* w, stage_state* st, uint32_t F, uint32_t next_ptr)
{
    spu_context* c = w->ctx;
    const uint32_t set = (F >> 5) & 15, lb = F & 31;
    const uint32_t sa = LS_SETS + st->L * 64 + set * 4, S = L32(c, sa);
    const uint32_t first = S >> 24, ppb = (S >> 16) & 0xFF, fbi = S & 0xFF;
    const uint32_t p = c->ls[LS_MAP + fbi + lb];
    if (p == 0xFF) { st->why = "RunJob: code buffer not in use"; return 0; }
    st->code_lsa = (first + ppb * p) << 10;
    st->params = next_ptr + (next_ptr & 8);
    st->set_ptr = sa;
    return 1;
}

static int stage_commands(wws_worker* w, stage_state* st, uint32_t len)
{
    spu_context* c = w->ctx;
    st->code_key = 0xFFFFFFFFu;
    for (uint32_t ptr = LS_CMDS; ptr + 8 <= LS_CMDS + len; ptr += 8) {
        const uint32_t F = L32(c, ptr);
        if (((F >> 9) & 7) == 5) { st->code_key = F & 0x1FFu; break; }
    }
    for (uint32_t ptr = LS_CMDS; ptr + 8 <= LS_CMDS + len; ptr += 8) {
        const uint32_t F = L32(c, ptr), D = L32(c, ptr + 4);
        if (!F) continue;
        const uint32_t cmd = (F >> 9) & 7;
        int ok = 1;
        switch (cmd) {
        case 1: ok = cmd_reserve(w, st, F, D); break;
        case 2: ok = cmd_use(w, st, F, D); break;
        case 3: ok = cmd_unreserve(w, st, F, D); break;
        case 4: ok = cmd_depdec(w, st, F, D); break;
        case 5:
            ok = cmd_run(w, st, F, ptr + 8);
            if (ok) { st->done = 1; return 1; }        /* RunJob stays in place, the parameters follow it */
            break;
        default: st->why = "command list ends without RunJob"; return 0;
        }
        if (!ok) return 0;
        W32(c, ptr, 0); W32(c, ptr + 4, 0);           /* an executed command is zeroed */
    }
    st->why = "no RunJob in the command list";
    return 0;
}

/* ---- PS3_NATIVE_JOBS_VERIFY: the policy module's own command executor as the reference ------------ */
static SPU_THREAD_LOCAL uint32_t t_verify_pc;   /* the module's function to run */
static void pm_exec_driver(spu_context* c)
{
    void (*fn)(spu_context*) = spu_find_function(WWS_PM_IMAGE, t_verify_pc);
    c->gpr[0] = U(0x3FF00u);
    c->pc = t_verify_pc;
    c->host_depth++;
    fn(c);
    spu_drain_call(c, 0x3FF00u);
    c->host_depth--;
    c->tramp_fn = 0;
}
/* compare what the job can see: its pages, the buffer tables, the job context words. NULL = equal */
/* code_set: the set of the code buffer, which may be a reused one that its jobs wrote in; -1 = compare it too */
/* first: the same staged a moment earlier, or NULL. A byte of a job page that is another one there was being written: counted in *moved */
static const char* verify_compare(const wws_worker* w, int code_set, uint32_t* at, const uint8_t* first, uint32_t* moved)
{
    const spu_context* v = w->vctx;
    const spu_context* c = w->ctx;
    static const struct { uint32_t lo, hi; const char* what; } R[] = {
        { 0x4000, LS_CANARY, "job pages" }, { LS_SETS, LS_SETS + 64, "buffer sets" },
        { LS_BUFS, LS_BUFS + 256, "buffers" }, { LS_MAP, LS_MAP + 32, "buffer map" },
        { LS_PG_USED, LS_PG_USED + 32, "used pages" }, { LS_PG_SHARE, LS_PG_SHARE + 32, "shareable pages" },
        { LS_PG_RES, LS_PG_RES + 32, "reserved pages" }, { LS_REC, LS_REC + 32, "record" },
        { LS_CODE, LS_CODE + 4, "code address" }, { LS_PARAMS, LS_PARAMS + 4, "parameter pointer" },
    };
    for (size_t i = 0; i < sizeof R / sizeof R[0]; i++)
        for (uint32_t a = R[i].lo; a < R[i].hi; a++) {
            if (code_set >= 0 && a >= 0x4000 && w->cache[code_set].valid && (a >> 10) >= w->cache[code_set].first_page &&
                (a >> 10) < w->cache[code_set].first_page + w->cache[code_set].ppb) continue;   /* a reused code buffer */
            if (c->ls[a] == v->ls[a]) continue;
            if (first && !i && first[a] != v->ls[a]) { ++*moved; continue; }
            *at = a;
            return R[i].what;
        }
    return NULL;
}
static int verify_run(spu_context* v, const stage_state* st)
{
    v->gpr[3] = U(st->prev); v->gpr[4] = U(st->L); v->gpr[5] = U(LS_CMDS);
    v->gpr[1] = U(LS_STACK_TOP);
    v->image_id = WWS_PM_IMAGE; v->policy_mode = 1; v->event_mask = 0; v->int_enable = 0;
    t_verify_pc = g_wws_pm.executor;
    return spu_run_with_halt(pm_exec_driver, v) || v->gpr[3]._u32[0] != 1;
}
/* before the C version stages: the policy module does, from the same state, and its result is kept */
static void verify_before(wws_worker* w, const stage_state* st)
{
    if (!spu_find_function(WWS_PM_IMAGE, g_wws_pm.executor)) { s_verify = 0; return; }
    if (!w->vfirst && !(w->vfirst = (uint8_t*)malloc(SPU_LS_SIZE))) { s_verify = 0; return; }
    memcpy(w->vctx->ls, w->ctx->ls, SPU_LS_SIZE);
    verify_run(w->vctx, st);
    memcpy(w->vfirst, w->vctx->ls, SPU_LS_SIZE);
    memcpy(w->vctx->ls, w->ctx->ls, SPU_LS_SIZE);
}
static void verify_stage(wws_worker* w, const stage_state* st, const wws_job* j)
{
    spu_context* v = w->vctx;
    spu_context* c = w->ctx;
    uint32_t at = 0, moved = 0;
    const char* bad = verify_run(v, st) ? "the policy module did not finish the commands" : verify_compare(w, (int)(st->code_key >> 5), &at, w->vfirst, &moved);
    __atomic_add_fetch(&s_verified, 1, __ATOMIC_RELAXED);
    if (moved) __atomic_add_fetch(&s_verify_moved, 1, __ATOMIC_RELAXED);
    if (bad) {
        const uint64_t n = __atomic_add_fetch(&s_verify_bad, 1, __ATOMIC_RELAXED);
        if (n <= 20)
            fprintf(stderr, "[wws] VERIFY: job %08X:%u #%u desc %08X: %s differ at LS 0x%05X (native %02X, policy module %02X)\n",
                    j->ctrl_ea, j->slot, j->index, j->desc_ea, bad, at, c->ls[at], v->ls[at]);
        const uint32_t ea = n <= 20 && at >= 0x4000u && at < LS_CANARY ? came_from(c, at) : 0;
        if (ea) {                                       /* is somebody writing there? */
            const uint32_t line = ea & ~15u;
            uint8_t was[16]; uint32_t changes = 0;
            memcpy(was, vm_base + line, 16);
            fprintf(stderr, "[wws] VERIFY:   from main memory %08X; the 16 bytes round it, native / before / after / now:", ea);
            for (int q = 0; q < 4; q++) {
                const uint8_t* const b = q == 0 ? c->ls + (at - (ea & 15u)) : q == 1 ? w->vfirst + (at - (ea & 15u)) : q == 2 ? v->ls + (at - (ea & 15u)) : was;
                fputs(q ? " / " : " ", stderr);
                for (int k = 0; k < 16; k++) fprintf(stderr, "%02X", b[k]);
            }
            for (uint32_t k = 0; k < 200000u; k++) if (memcmp(was, vm_base + line, 16)) { changes++; memcpy(was, vm_base + line, 16); }
            fprintf(stderr, "; written %u times while looking 200,000 times\n", changes);
        }
    }
}

/* The same for a call of the module's API that changes the tables (ExecuteCommands, FreeLogicalBuffer(s)): `_in` takes
 * the state before the C version runs, `_out` runs the module's own function on it and compares. */
static int verify_api_in(wws_worker* w, int k)
{
    if (s_verify != 1 || !w || !w->vctx || !spu_find_function(WWS_PM_IMAGE, g_wws_pm.api[k])) return 0;
    memcpy(w->vctx->ls, w->ctx->ls, SPU_LS_SIZE);
    for (int r = 1; r < 128; r++) w->vctx->gpr[r] = w->ctx->gpr[r];
    return 1;
}
static void verify_api_out(wws_worker* w, int k)
{
    spu_context* v = w->vctx;
    v->image_id = WWS_PM_IMAGE; v->policy_mode = 1; v->event_mask = 0; v->int_enable = 0;
    t_verify_pc = g_wws_pm.api[k];
    pm_exec_driver(v);
    uint32_t at = 0;
    const char* bad = v->gpr[1]._u32[0] != w->ctx->gpr[1]._u32[0] ? "stack pointers" : verify_compare(w, -1, &at, NULL, NULL);
    __atomic_add_fetch(&s_verified, 1, __ATOMIC_RELAXED);
    if (bad) {
        const uint64_t n = __atomic_add_fetch(&s_verify_bad, 1, __ATOMIC_RELAXED);
        if (n <= 20)
            fprintf(stderr, "[wws] VERIFY: job module %d, API call +0x%X: %s differ at LS 0x%05X (native %02X, policy module %02X)\n",
                    w->ctx->resident_ovl, 0x30 + 4 * k, bad, at, w->ctx->ls[at], v->ls[at]);
    }
}

/* ---- run one job --------------------------------------------------------------------------- */
static SPU_THREAD_LOCAL wws_worker* t_job_worker;   /* the worker whose job runs on this thread now */
void spu_halt(spu_context* ctx);                    /* runtime/spu/spu_channels.c */
static SPU_THREAD_LOCAL const char* t_api_why;      /* why its own command could not be done (api_fatal) */
/* the dependency cells the job in slot L has named */
static void deps_out(spu_context* c, uint32_t L, wws_result* out)
{
    const uint32_t r = LS_REC + L * 32, n = L32(c, r + 12);
    out->n_deps = n > 4 ? 4 : n;
    for (uint32_t k = 0; k < out->n_deps; k++) out->dep_ea[k] = L32(c, r + 16 + 4 * k);
}
static void job_driver(spu_context* c)
{
    const uint32_t entry = c->gpr[5]._u32[0];
    c->gpr[0] = U(WWS_JOB_RET_LS);
    c->int_enable = 1;
    c->pc = entry;
    c->host_depth++;
    spu_indirect_branch(c);
    spu_drain_call(c, WWS_JOB_RET_LS);
    c->host_depth--;
    c->tramp_fn = 0;
}

void wws_native_run(wws_worker* w, const wws_job* j, wws_result* out)
{
    spu_context* c = w->ctx;
    memset(out, 0, sizeof *out);
    if (!w->pm_loaded) pm_template(w);
    const uint32_t L = 0, prev = 2;
    stage_state st; memset(&st, 0, sizeof st); st.L = L; st.prev = prev;
    w->job_count++;
    /* the kernel words and the claim (0x2FB8): record, fresh rows for the load slot */
    WQ(c, 0x1C0, 0, j->spurs_ea, w->spu_num, 0x1F);
    WQ(c, 0x1D0, 0, WWS_PM_EA, 0, j->wid);
    WQ(c, LS_JOBCTX, w->spu_num, 0x1F, 0, j->spurs_ea);
    WQ(c, LS_WID, j->wid, 0, WWS_PM_EA, 0);
    WQ(c, LS_CTRL, j->ctrl_ea, 0, WWS_PM_EA, 0);
    WQ(c, LS_CLAIM_E, j->entry_hi, j->desc_ea, j->pair_hi, j->pair_lo);
    WQ(c, LS_CLAIM_C, j->index, 0, 0, 0);
    WQ(c, LS_CLAIM_S, j->slot, 0, 0, 0);
    WSPLAT(c, LS_LOADSLOT, L);
    WSPLAT(c, LS_CLAIMSLOT, (L + 1) % 3);
    WSPLAT(c, LS_NEXTBUF, L * 32);
    WSPLAT(c, LS_FREEBUFS, 32);
    WSPLAT(c, LS_JOBCNT, w->job_count);
    WQ(c, LS_REC + L * 32, j->ctrl_ea | j->slot, 0, j->index, 0);
    WQ(c, LS_REC + L * 32 + 16, 0, 0, 0, 0);
    memset(c->ls + LS_SETS + L * 64, 0, 64);
    memset(c->ls + LS_BUFS + L * 256, 0, 256);
    memset(c->ls + LS_MAP + L * 32, 0xFF, 32);
    memset(c->ls + LS_SETS + prev * 64, 0, 64);        /* no previous job to share buffers with */
    memset(c->ls + LS_BUFS + prev * 256, 0, 256);
    memset(c->ls + LS_MAP + prev * 32, 0xFF, 32);
    /* page masks: the manager's own pages (0..15 and the stack 248..255) */
    {
        pgmask base; memset(&base, 0, sizeof base);
        base.b[0] = base.b[1] = 0xFF; base.b[31] = 0xFF;
        memcpy(c->ls + LS_PG_USED, base.b, 32);
        memset(c->ls + LS_PG_SHARE, 0, 32);
        memcpy(c->ls + LS_PG_RES, base.b, 32);
    }
    WQ(c, LS_LOADSTATE, j->entry_hi, j->desc_ea, j->pair_hi, j->pair_lo);   /* kReadCommands */
    /* the command list */
    const uint32_t len = (j->entry_hi >> 16) & 511;
    if (!len || len > 0x400 || (j->desc_ea & 15)) { out->why = "bad entry"; return; }
    dma(c, LS_CMDS, j->desc_ea, len, 0, 0x40);
    WQ(c, LS_LOADSTATE, 2, 0, 0, 0);                   /* kExecuteCommands */
    if (s_verify < 0) { const char* e = getenv("PS3_NATIVE_JOBS_VERIFY"); s_verify = e && *e == '1'; }
    if (s_verify) {
        if (!w->vctx) {
            w->vctx = (spu_context*)_aligned_malloc(sizeof(spu_context), 64);
            spu_context_init(w->vctx, c->spu_id + 0x100);
        }
        verify_before(w, &st);
        t_loads_n = 0;
    }
    if (!stage_commands(w, &st, len)) { out->why = st.why; return; }
    WSPLAT(c, LS_SETPTR, st.set_ptr);
    WQ(c, LS_CODE, st.code_lsa, 0, 0, 0);
    WSPLAT(c, LS_PARAMS, st.params);
    if (s_verify) verify_stage(w, &st, j);
    for (int k = 0; k < 4; k++) W32(c, LS_R4 + 4 * k, L32(c, LS_CLAIM_E + 4 * k) >> 28);
    dma_wait_all(c);
    /* ChangeLoadToRunJob (0x3148) */
    WSPLAT(c, LS_JOBSTATE, 1);
    WSPLAT(c, LS_LOADSLOT, 0xFFFFFFFFu);
    WSPLAT(c, LS_RUNSLOT, L);
    WQ(c, LS_LOADSTATE, 0, 0xFFFFFFFFu, 0, 0);
    memcpy(c->ls + LS_AUDIT, c->ls + 0xDC0, 16);
    memcpy(c->ls + LS_RECCOPY, c->ls + LS_REC + L * 32, 16);
    {
        const uint32_t r = LS_REC + L * 32;
        WQ(c, LS_JOBCTX1, (j->wid << 16) | L32(c, r + 8), L32(c, r + 12),
           ((WWS_PM_EA << 16) | (WWS_PM_EA >> 16)) | L32(c, r), L32(c, r + 4));
    }
    const uint32_t entry = st.code_lsa + L32(c, st.code_lsa + 0x10);
    {
        const int ovl = spu_overlay_match_sig(c->ls + st.code_lsa);
        if (ovl >= 200 && ovl != c->resident_ovl) { c->resident_ovl = ovl; c->ib_gen++; }
        else if (ovl < 200) c->resident_ovl = 0;
    }
    out->module = c->resident_ovl;
    if (c->resident_ovl < 200) { out->why = "the job code is no known job module"; return; }
    /* the registers the job reads (and the ones the module leaves there for it) */
    c->gpr[1]._u32[0] = LS_STACK_TOP; c->gpr[1]._u32[1] = 0x1980; c->gpr[1]._u32[2] = 0; c->gpr[1]._u32[3] = 0;
    c->gpr[2]._u32[0] = 0x00010405u; c->gpr[2]._u32[1] = 0x08090C0Du; c->gpr[2]._u32[2] = 0x00010405u; c->gpr[2]._u32[3] = 0x08090C0Du;
    for (int k = 0; k < 4; k++) c->gpr[3]._u32[k] = LS_JOBCTX;
    for (int k = 0; k < 4; k++) c->gpr[4]._u32[k] = L32(c, LS_R4 + 4 * k);
    c->gpr[5] = U(entry);
    c->stop_code = 0;
    c->status = SPU_STATUS_RUNNING;
    t_job_worker = w;
    const int halted = spu_run_with_halt(job_driver, c);
    t_job_worker = NULL;
    if (halted || (c->pc & SPU_LS_MASK) != WWS_JOB_RET_LS) {
        out->why = t_api_why ? t_api_why : "the job did not return";
        t_api_why = NULL;
        deps_out(c, L, out);                           /* the cells it had named by then: others wait for them */
        return;
    }
    dma_wait_all(c);                                   /* the job's own PUTs */
    /* the job is done (0x3230): unreserve what is still reserved, retire its buffers (0x32E8) */
    WSPLAT(c, LS_RUNSLOT, 0xFFFFFFFFu);
    WSPLAT(c, LS_PREVSLOT, L);
    WSPLAT(c, LS_JOBSTATE, 0);
    for (uint32_t k = 0; k < 16; k++) {
        const uint32_t a = LS_SETS + L * 64 + k * 4, S = L32(c, a);
        if (!(S & 0x8000u)) continue;
        W32(c, a, S & ~0x8000u);
        pgmask m; pg_range(&m, S >> 24, ((S >> 8) & 0x7F) * ((S >> 16) & 0xFF));
        pg_clr(c, LS_PG_RES, &m);
    }
    for (uint32_t i = L * 32; i < L * 32 + 32; i++) {
        const uint32_t e0 = L32(c, LS_BUFS + i * 8);
        const uint32_t tag = (e0 >> 22) & 31;
        if ((e0 & 0x80000000u) || !(e0 & 0x08000000u) || !tag) continue;
        for (int k = 0; k < 4; k++) W32(c, LS_TAGS + 4 * k, L32(c, LS_TAGS + 4 * k) & ~SHL(1, tag));
    }
    WSPLAT(c, LS_STORESLOT, 0xFFFFFFFFu);
    deps_out(c, L, out);
    __atomic_add_fetch(&s_jobs, 1, __ATOMIC_RELAXED);
    out->ok = 1;
}

/* the local-store address of set `set`'s buffer after the last run (load slot 0, the only one the runner uses) */
uint32_t wws_worker_buffer_ls(wws_worker* w, uint32_t set)
{
    if (!w || set >= 16) return 0;
    spu_context* c = w->ctx;
    const uint32_t S = L32(c, LS_SETS + set * 4);
    if (!S) return 0;
    const uint32_t first = S >> 24, ppb = (S >> 16) & 0xFF, fbi = S & 0xFF;
    const uint32_t p = c->ls[LS_MAP + fbi];
    if (p == 0xFF) return 0;
    return ((first + ppb * p) & 0xFF) << 10;
}

/* ---- guest lock-line updates (as a successful PUTLLC) ---------------------------------------- */
void wws_line_update(uint32_t ea, void (*fn)(uint8_t* line, void* arg), void* arg)
{
    const uint32_t line = ea & ~127u;
    const uint64_t m = spu_lockline_mask_ea(line);
    spu_lockline_lock_mask(m);
    fn(vm_base + line, arg);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    spu_coh_notify_write(line);
    spu_lockline_unlock_mask(m);
    if (g_spu_line_commit_hook) g_spu_line_commit_hook(line);
}
int wws_line_try(uint32_t ea, int (*fn)(uint8_t* line, void* arg), void* arg)
{
    const uint32_t line = ea & ~127u;
    const uint64_t m = spu_lockline_mask_ea(line);
    spu_lockline_lock_mask(m);
    const int changed = fn(vm_base + line, arg);
    if (changed) {
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        spu_coh_notify_write(line);
    }
    spu_lockline_unlock_mask(m);
    if (changed && g_spu_line_commit_hook) g_spu_line_commit_hook(line);
    return changed;
}
typedef struct { uint32_t off, old; } cell_arg;
static void cell_dec_fn(uint8_t* line, void* a)
{
    cell_arg* ca = (cell_arg*)a;
    uint8_t* p = line + ca->off;
    const uint32_t v = ((uint32_t)p[0] << 8) | p[1];
    ca->old = v;
    const uint32_t n = (v - 1) & 0xFFFF;
    p[0] = (uint8_t)(n >> 8); p[1] = (uint8_t)n;
}
uint32_t wws_cell_dec(uint32_t cell)
{
    cell_arg a = { cell & 127u, 0 };
    wws_line_update(cell, cell_dec_fn, &a);
    return a.old;
}

/* ---- the job-manager API the job calls (LS 0x1360.. table), in C on the same tables ---------- */
void spu_jobrec_api_note(spu_context* ctx, uint32_t api_pc, int exit);   /* spu_jobrec.c: PS3_JOBREPLAY_API=native */
int  spu_jobrec_api_lifted(spu_context* ctx, uint32_t api_pc);           /* ...: 1 = the module's own function answered */
#define API_IN(c, k)  do { if (__builtin_expect(g_spu_jobrec_mode != 0, 0)) spu_jobrec_api_note((c), g_wws_pm.api[k], 0); } while (0)
#define API_OUT(c, k) do { if (__builtin_expect(g_spu_jobrec_mode != 0, 0)) spu_jobrec_api_note((c), g_wws_pm.api[k], 1); } while (0)
static inline void api_ret(spu_context* c)
{
    c->pc = c->gpr[0]._u32[0];
    if (c->host_depth == 0) c->tramp_fn = spu_indirect_branch;
}

/* 0x2860: the highest free tag of each lane of the tag mask (lane 0 is the one used) */
static uint32_t tag_alloc(spu_context* c, uint32_t lanes[4])
{
    for (int k = 0; k < 4; k++) {            /* t = 31 - clz(~m); m |= 1 << t (SPU shl: a full lane stays) */
        const uint32_t m = L32(c, LS_TAGS + 4 * k);
        const uint32_t t = 31u - (uint32_t)(~m ? __builtin_clz(~m) : 32);
        lanes[k] = t;
        W32(c, LS_TAGS + 4 * k, m | SHL(1, t));
    }
    return lanes[0];
}

/* +0x34 (0x2EB0) GetBufferInfo(r4 set, r5 buffer, r6 allocate a tag): r3 = {set<<24|buf<<16|tag,
 * page<<24|pagesPerBuf<<8, EA, size} */
static void get_buffer_info(spu_context* c, uint32_t set, uint32_t buf, uint32_t f, uint32_t r[4])
{
    const uint32_t slot = L32(c, LS_RUNSLOT);
    const uint32_t S = L32(c, (LS_SETS + slot * 64 + set * 4) & SPU_LS_MASK);
    const uint32_t first = S >> 24, ppb = (S >> 16) & 0xFF, fbi = S & 0xFF;
    const uint32_t p = c->ls[(LS_MAP + fbi + buf) & SPU_LS_MASK];
    const uint32_t page = ((ppb & 0xFFFF) * (p & 0xFFFF) + first) & 0xFF;   /* mpya */
    uint32_t ent = (LS_BUFS + (fbi + p) * 8) & SPU_LS_MASK;
    uint32_t e0 = L32(c, ent), e1 = L32(c, ent + 4);
    if (e0 & 0x10000000u) {                            /* handed to the job being loaded: its row */
        const uint32_t ls2 = L32(c, LS_LOADSLOT);
        const uint32_t S2 = L32(c, LS_SETS + ls2 * 64 + set * 4);
        ent = LS_BUFS + ((S2 & 0xFF) + p) * 8;
        e0 = L32(c, ent); e1 = L32(c, ent + 4);
    }
    uint32_t tag = (e0 >> 22) & 31;
    if (f && !tag) {
        uint32_t lanes[4];
        tag = tag_alloc(c, lanes);
        e0 |= (tag & 31) << 22;
        W32(c, ent, e0);
    }
    r[0] = ((set & 0xFF) << 24) | ((buf & 0xFF) << 16) | (tag & 0xFFFF);
    r[1] = (page << 24) | ((ppb & 0xFF) << 8);
    r[2] = e1 & ~15u;
    r[3] = ((e0 >> 8) & 0x3FFF) << 4;
}
static void api_get_buffer(spu_context* c)
{
    uint32_t r[4];
    API_IN(c, WWS_API_BUFFER);
    get_buffer_info(c, c->gpr[4]._u32[0], c->gpr[5]._u32[0], c->gpr[6]._u32[0], r);
    for (int k = 0; k < 4; k++) c->gpr[3]._u32[k] = r[k];
    API_OUT(c, WWS_API_BUFFER);
    api_ret(c);
}

/* +0x38 (0x16E0) GetBufferInfos(r3 -> n quads {set, buf, allocate}, r4 n): each quad replaced by the answer */
static void api_get_buffers(spu_context* c)
{
    API_IN(c, WWS_API_BUFFERS);
    uint32_t at = c->gpr[3]._u32[0], n = c->gpr[4]._u32[0];
    do {
        uint32_t r[4];
        get_buffer_info(c, L32(c, at), L32(c, at + 4), L32(c, at + 8), r);
        WQ(c, at, r[0], r[1], r[2], r[3]);
        for (int k = 0; k < 4; k++) c->gpr[3]._u32[k] = r[k];
        at += 16;
    } while (--n);
    API_OUT(c, WWS_API_BUFFERS);
    api_ret(c);
}

/* +0x3C (0x1738) AllocTag: r3 = tag */
static void api_alloc_tag(spu_context* c)
{
    uint32_t lanes[4];
    API_IN(c, WWS_API_ALLOCTAG);
    tag_alloc(c, lanes);
    for (int k = 0; k < 4; k++) c->gpr[3]._u32[k] = lanes[k];
    API_OUT(c, WWS_API_ALLOCTAG);
    api_ret(c);
}

/* +0x40 (0x1740) FreeTag(r3) */
static void api_free_tag(spu_context* c)
{
    API_IN(c, WWS_API_FREETAG);
    for (int k = 0; k < 4; k++)
        W32(c, LS_TAGS + 4 * k, L32(c, LS_TAGS + 4 * k) & ~SHL(1, c->gpr[3]._u32[k]));
    API_OUT(c, WWS_API_FREETAG);
    api_ret(c);
}

/* +0x44 (0x1760) LoadNextJob: the job is done with its inputs. One job per worker: nothing to load;
 * the record's end-of-buffers index is set as the module sets it; r3 = the load state (none). */
static void api_load_next_job(spu_context* c)
{
    API_IN(c, WWS_API_LOADNEXT);
    WSPLAT(c, LS_JOBSTATE, 2);
    const uint32_t r = LS_REC + L32(c, LS_RUNSLOT) * 32;
    W16(c, r + 4, L32(c, LS_NEXTBUF) & 0xFFFF);
    for (int k = 0; k < 4; k++) c->gpr[3]._u32[k] = L32(c, LS_LOADSTATE + 4 * k);
    API_OUT(c, WWS_API_LOADNEXT);
    api_ret(c);
}

/* A running job's own commands. inFAMOUS 2's jobs never call these three (work/native/TRACK_B1.md); in inFAMOUS the jobs
 * 202 (ExecuteCommands and FreeLogicalBuffer) and 209 (ExecuteCommands) do, to load data they only learn of while they
 * run. Read from inFAMOUS's module: executor 0x1B78, use 0x1CB8, free 0x2EE0 + 0x2E78. */
/* It cannot be done: the job ends here (wws_native_run says why, the dispatcher leaves it out). Only a replay has nobody to go back to. */
static __attribute__((noinline, noreturn, cold)) void api_fatal(spu_context* c, const char* what)
{
    if (t_job_worker && t_job_worker->ctx == c && !g_spu_jobrec_mode) {
        t_api_why = what;
        c->status = SPU_STATUS_STOPPED_BY_HALT;
        spu_halt(c);
        t_api_why = NULL;
    }
    fprintf(stderr, "[wws] FATAL: job module %d, ExecuteCommands: %s (set PS3_NATIVE_JOBS=0)\n", c->resident_ovl, what);
    fflush(stderr);
    abort();
}
/* the pages [page, page + n) hold something else now: no kept buffer may be reused from them */
static void cache_drop(wws_worker* w, uint32_t page, uint32_t n)
{
    if (w)
        for (uint32_t k = 0; k < 16; k++) {
            cached_buf* o = &w->cache[k];
            if (o->valid && o->first_page < page + n && page < o->first_page + o->ppb) o->valid = 0;
        }
}
/* kUseBuffer in the slot of the running job. There is no job before it to share a buffer with (the C version runs one
 * job at a time), so it always loads. Of the set's free buffers whose pages nothing uses it takes the one with the
 * highest score, the first of equals: 0x20000000 when its pages were never shareable, 0x10000000 and the age 0xFF for
 * all. The load has DMA tag 2 (staging: 1). */
static int exec_use(wws_worker* w, stage_state* st, uint32_t F, uint32_t D)
{
    spu_context* c = w->ctx;
    const uint32_t set = (F >> 5) & 15, lb = F & 31;
    if (F & 0x10000u) { st->why = "UseBuffer: the 'already placed' form"; return 0; }
    const uint32_t S = L32(c, LS_SETS + st->L * 64 + set * 4);
    if (!S) { st->why = "UseBuffer: set not reserved"; return 0; }
    const uint32_t first = S >> 24, ppb = (S >> 16) & 0xFF, nb = (S >> 8) & 0x7F, fbi = S & 0xFF;
    uint32_t best = 0, p = 0;
    for (uint32_t j = 0; j < nb; j++) {
        if (!(L32(c, LS_BUFS + (fbi + j) * 8) & 0x80000000u)) continue;
        pgmask m; pg_range(&m, first + ppb * j, ppb);
        if (pg_overlap(c, LS_PG_USED, &m)) continue;
        const uint32_t score = (pg_overlap(c, LS_PG_SHARE, &m) ? 0u : 0x20000000u) | 0x100000FFu;
        if (score > best) { best = score; p = j; }
    }
    if (!best) { st->why = "UseBuffer: no free buffer"; return 0; }
    const uint32_t page = first + ppb * p, ent = LS_BUFS + (fbi + p) * 8;
    cache_drop(w, page, ppb);
    if (F & 0x8000u) load_buffer(c, F, D, page, ppb, 2);
    W32(c, ent, 0x08000000u | ((F & 0x3000u) << 17) | (((F >> 18) & 0x3FFF) << 8) | (L32(c, LS_JOBCNT) & 0xFF));
    W32(c, ent + 4, (D & ~15u) | (L32(c, ent + 4) & 15));
    c->ls[LS_MAP + fbi + lb] = (uint8_t)p;
    pgmask m; pg_range(&m, page, ppb);
    pg_or(c, LS_PG_USED, &m);
    if (F & 0x3000u) {
        pg_or(c, LS_PG_SHARE, &m);
        const uint32_t r = LS_REC + st->L * 32;
        W32(c, r + 4, L32(c, r + 4) | 0xFFFFu);
    } else {
        pg_clr(c, LS_PG_SHARE, &m);
    }
    return 1;
}
/* +0x30 ExecuteCommands(r3 = the list in local store, on the job's stack): until a command 0, 6 or 7. The module runs
 * the list again until everything had room, because the jobs before and after this one may hold the pages; here nothing
 * else holds any, so what does not fit now never will. */
static void api_exec(spu_context* c)
{
    if (__builtin_expect(g_spu_jobrec_mode != 0, 0) && spu_jobrec_api_lifted(c, g_wws_pm.api[WWS_API_EXEC])) return;
    wws_worker* w = t_job_worker, none;
    if (!w || w->ctx != c) {                           /* the replay of a job recorded under the runner */
        memset(&none, 0, sizeof none);
        none.ctx = c;
        w = &none;
    }
    const int v = verify_api_in(w, WWS_API_EXEC);
    stage_state st; memset(&st, 0, sizeof st);
    st.L = L32(c, LS_RUNSLOT);
    uint32_t ptr = c->gpr[3]._u32[0] & SPU_LS_MASK & ~7u;
    for (int n = 0;; n++, ptr += 8) {
        if (n == 1024 || ptr + 8 > SPU_LS_SIZE) api_fatal(c, "the command list has no end");
        const uint32_t F = L32(c, ptr), D = L32(c, ptr + 4);
        if (!F) continue;
        const uint32_t cmd = (F >> 9) & 7;
        if (cmd == 0 || cmd >= 6) break;
        int ok = 0;
        switch (cmd) {
        case 1: ok = cmd_reserve(w, &st, F, D); break;
        case 2: ok = exec_use(w, &st, F, D); break;
        case 3: ok = cmd_unreserve(w, &st, F, D); break;
        case 4: ok = cmd_depdec(w, &st, F, D); break;
        default: st.why = "RunJob inside a job"; break;
        }
        if (!ok) api_fatal(c, st.why);
        W32(c, ptr, 0); W32(c, ptr + 4, 0);
    }
    dma_wait(c, 1u << 2);
    if (v) verify_api_out(w, WWS_API_EXEC);
    c->gpr[3] = U(0xFFFFFFFFu);                        /* its last tag-status compare */
    api_ret(c);
}

/* +0x48 FreeLogicalBuffer(r4 set, r5 buffer), +0x4C FreeLogicalBuffers(r3 -> n u16 {set, buffer}, r4 n): the buffer's
 * entry is cleared (neither free nor in use), its DMA tag and its pages are given back */
static void free_buffer(spu_context* c, uint32_t set, uint32_t buf)
{
    const uint32_t slot = L32(c, LS_RUNSLOT);
    const uint32_t S = L32(c, (LS_SETS + slot * 64 + set * 4) & SPU_LS_MASK);
    const uint32_t first = S >> 24, ppb = (S >> 16) & 0xFF, fbi = S & 0xFF;
    const uint32_t p = c->ls[(LS_MAP + fbi + buf) & SPU_LS_MASK];
    const uint32_t ent = (LS_BUFS + (fbi + p) * 8) & SPU_LS_MASK, e0 = L32(c, ent), tag = (e0 >> 22) & 31;
    if (tag) dma_wait(c, SHL(1, tag));
    W32(c, ent, 0); W32(c, ent + 4, 0);
    if (tag && !(e0 & 0x40000000u))
        for (int k = 0; k < 4; k++) W32(c, LS_TAGS + 4 * k, L32(c, LS_TAGS + 4 * k) & ~SHL(1, tag));
    const uint32_t page = (first + ppb * p) & 0xFFFF;
    pgmask m; pg_range(&m, page, ppb);
    pg_clr(c, LS_PG_USED, &m);
    cache_drop(t_job_worker, page, ppb);
}
static void api_free_buffer(spu_context* c)
{
    if (__builtin_expect(g_spu_jobrec_mode != 0, 0) && spu_jobrec_api_lifted(c, g_wws_pm.api[WWS_API_FREEBUF])) return;
    const int v = verify_api_in(t_job_worker, WWS_API_FREEBUF);
    free_buffer(c, c->gpr[4]._u32[0], c->gpr[5]._u32[0]);
    if (v) verify_api_out(t_job_worker, WWS_API_FREEBUF);
    for (int k = 0; k < 4; k++) c->gpr[3]._u32[k] = 0xFFFFFFFFu;
    api_ret(c);
}
static void api_free_buffers(spu_context* c)
{
    if (__builtin_expect(g_spu_jobrec_mode != 0, 0) && spu_jobrec_api_lifted(c, g_wws_pm.api[WWS_API_FREEBUFS])) return;
    const int v = verify_api_in(t_job_worker, WWS_API_FREEBUFS);
    uint32_t at = c->gpr[3]._u32[0], n = c->gpr[4]._u32[0];
    do {
        free_buffer(c, c->ls[at & SPU_LS_MASK], c->ls[(at + 1) & SPU_LS_MASK]);
        at += 2;
    } while (--n);
    if (v) verify_api_out(t_job_worker, WWS_API_FREEBUFS);
    for (int k = 0; k < 4; k++) c->gpr[3]._u32[k] = 0xFFFFFFFFu;
    api_ret(c);
}

/* +0x50: the module's check of its own tables: returns at once while the word at LS 0xDC0 is 0, and it always is here */
static void api_audit(spu_context* c) { api_ret(c); }

void wws_native_api_register(void)
{
    extern void wws_runner_link(void);
    wws_runner_link();                 /* keeps libs/spurs/wws_runner.c (its constructor) in the link */
    static volatile long once = 0;
    if (__atomic_exchange_n(&once, 1, __ATOMIC_ACQ_REL)) return;
    spu_begin_image(WWS_NATIVE_IMAGE);
    static void (*const fn[WWS_API_N])(spu_context*) = {
        api_exec, api_get_buffer, api_get_buffers, api_alloc_tag, api_free_tag, api_load_next_job,
        api_free_buffer, api_free_buffers, api_audit
    };
    for (int k = 0; k < WWS_API_N; k++) spu_register_function(g_wws_pm.api[k], fn[k]);
    spu_begin_image(0);
}

