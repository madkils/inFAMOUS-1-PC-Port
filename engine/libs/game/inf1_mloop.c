/*
 * inf1_mloop.c -- inFamous 1 (BCES00609): the main loop 0x192C90, step by step (2026-12-25).
 *
 * One turn: 0x24B2B0 builds the scene and queues its SPU jobs, 0xB20D0 / 0x1164E8 / 0x2CEFD8 wait for them and hand the
 * draws to the RSX, 0xBEE78 .. end the frame, then the game's logic up to the next world tick 0x287058.
 * PS3_FTRACE: a span of kind 39 per step (a = its guest address), for tools/inf1_testes/ftl.py.
 * PS3_MLOOP_CHECK=1: which steps move a cursor the end of the frame uses (GCM commands, frame allocators, job lists), a line
 * per 600 frames.
 * PS3_MLOOP_INPUTS=1: does the logic change anything the frame's jobs read (the check for PS3_MLOOP_ORDER).
 * PS3_MLOOP_SPANS=1 sets the hooks (else none is set: no cost).
 */
#include "../../runtime/ppu/ppu_context.h"
#include "../../include/ps3emu/ppu_hooks.h"
#include "../../include/ps3emu/ps3_ftrace.h"
#include <stdio.h>
#include <stdlib.h>

#define TOC 0x0078BFC0u
extern uint8_t* vm_base;
static inline uint32_t R32(uint32_t ea) { uint32_t v; __builtin_memcpy(&v, vm_base + ea, 4); return __builtin_bswap32(v); }

/* ---- the check: cursors before / after each step ---- */
enum { C_GCM, C_FA1, C_FA2, C_FA3, C_L0, C_N = C_L0 + 16 };
static int s_chk; static long s_frames;
static struct { uint32_t fn; long n[C_N]; } s_c[64];
static void cursors(uint32_t* o)
{
    const uint32_t g = R32(TOC - 0x7E80u), m = R32(TOC - 0x7D98u) ? 0 : 0; (void)m;
    o[C_GCM] = R32(R32(R32(g - 0x7FECu)) + 8);
    const uint32_t fa = R32(g - 0x7FF4u); o[C_FA1] = R32(fa + 4) ^ R32(fa + 0x202Cu) * 3u;
    extern uint32_t g_inf1_fa; o[C_FA2] = g_inf1_fa ? R32(g_inf1_fa + 0xC) : 0; o[C_FA3] = g_inf1_fa ? R32(g_inf1_fa + 0x1C) : 0;
    /* the registered job lists (0x2CF0B0's walk): write index of the ring */
    uint32_t p = R32(R32(TOC - 0x7B98u) - 0x8000u); int k = 0;
    for (int i = C_L0; i < C_N; i++) o[i] = 0;
    for (uint32_t e = R32(p); e && k < 16; e = R32(e + 0x70), k++) o[C_L0 + k] = R32(e + 0x24u + 0x20u + 8u);
}
uint32_t g_inf1_fa;   /* the loop's own pair of frame allocators (0x21A080's r3) */
static void chk_note(uint32_t fn, const uint32_t* a, const uint32_t* b)
{
    int i; for (i = 0; i < 63 && s_c[i].fn && s_c[i].fn != fn; i++) {}
    s_c[i].fn = fn;
    for (int k = 0; k < C_N; k++) if (a[k] != b[k]) s_c[i].n[k]++;
    if (fn == 0x24B2B0u && ++s_frames % 600 == 0) {
        fprintf(stderr, "[mloop] %ld frames; frames in which a step moved: gcm / frame alloc 1 2 3 / job lists\n", s_frames);
        for (i = 0; i < 64 && s_c[i].fn; i++) { int any = 0; for (int k = 0; k < C_N; k++) any |= s_c[i].n[k] != 0; if (!any) continue;
            fprintf(stderr, "[mloop]   %06X:", s_c[i].fn); for (int k = 0; k < C_N; k++) fprintf(stderr, " %ld", s_c[i].n[k]); fprintf(stderr, "\n"); }
    }
}

/* ---- the frame's view of the scene ----
 * While the logic overlaps the frame's jobs (lists 1 and 5..9), their GETs must see the scene as it was when 0x24B2B0 ended.
 * The scene node pools (two of 0x914E80, ~140 KB each: made 0x24FFE0, dropped 0x251BD0, moved 0x2527A8) are copied when
 * the window opens; the few loose bytes other functions write are noted, old value first, before the write (view_note). A
 * GET copies the live bytes, then this puts the old ones over them: whatever the logic wrote before or during the copy was
 * published here earlier (x86 store order), so the job never sees it. */
extern void (*g_spu_get_probe)(uint32_t, uint8_t*, uint32_t, uint32_t);
extern __thread uint32_t t_inf1_job;
enum { VW_POOLS = 16, VW_CHUNKS = 512, VW_BYTES = 8 << 20, VW_NOTES = 512 };
static uint32_t s_vw_pool[VW_POOLS]; static int s_vw_np;
static struct { uint32_t ea, size, off; } s_vw_c[VW_CHUNKS]; static int s_vw_nc;
static struct { uint32_t ea, size; uint8_t b[16]; } s_vw_n[VW_NOTES]; static volatile int s_vw_nn;
static uint8_t* s_vw_b; static uint8_t* s_vw_pg;   /* a byte per 4 KB page: 1 = a pool chunk, 2 = a note there */
static long s_w1_n;
static uint32_t s_vw_mark[VW_NOTES]; static int s_vw_nm; static volatile int s_vw_on; static long s_vw_max;
/* PS3_MLOOP_JOBS=1: only list 1 (job 202) counts as the frame's jobs: 0xB20D0 stays in its place, so 5..9 are done before the logic */
static int s_only1;
static inline int frame_job(void) { const uint32_t j = t_inf1_job, w = j >> 8 & 15; return j && (w == 1 || (!s_only1 && w >= 5 && w <= 9)); }
static void view_apply(uint32_t ea, uint8_t* ls, uint32_t size)
{
    uint8_t m = 0; for (uint32_t g = ea >> 12; g <= (ea + size - 1) >> 12; g++) m |= __atomic_load_n(&s_vw_pg[g], __ATOMIC_ACQUIRE);
    if (!m) return;
    if (m & 2) for (int i = __atomic_load_n(&s_vw_nn, __ATOMIC_ACQUIRE) - 1; i >= 0; i--) {   /* the oldest value last */
        const uint32_t a = s_vw_n[i].ea, z = a + s_vw_n[i].size;
        for (uint32_t x = a > ea ? a : ea; x < z && x < ea + size; x++) ls[x - ea] = s_vw_n[i].b[x - a]; }
    if (m & 1) for (int i = 0; i < s_vw_nc; i++) {
        const uint32_t a = s_vw_c[i].ea, lo = a > ea ? a : ea, z = a + s_vw_c[i].size, hi = z < ea + size ? z : ea + size;
        if (lo < hi) __builtin_memcpy(ls + (lo - ea), s_vw_b + s_vw_c[i].off + (lo - a), hi - lo); }
}
static void view_get(uint32_t ea, uint8_t* ls, uint32_t lsa, uint32_t size)
{
    (void)lsa;
    if (__atomic_load_n(&s_vw_on, __ATOMIC_ACQUIRE) && size && frame_job()) view_apply(ea, ls, size);
}
static int view_pool_known(uint32_t p) { for (int i = 0; i < s_vw_np; i++) if (s_vw_pool[i] == p) return 1; return 0; }
static void view_pool_add(uint32_t p)
{
    if (view_pool_known(p) || s_vw_np >= VW_POOLS || R32(p + 0x18) != 0x2400u || R32(p + 4) - 1u >= 256u) return;
    s_vw_pool[s_vw_np++] = p;
    fprintf(stderr, "[mloop] scene node pool %08X: %u chunks of %u bytes\n", p, R32(p + 4), R32(p + 0x18));
}
static int view_open(void)   /* 0 = cannot (too much): the frame keeps the old order */
{
    uint32_t off = 0; int n = 0;
    for (int i = 0; i < s_vw_nm; i++) s_vw_pg[s_vw_mark[i]] &= (uint8_t)~2; s_vw_nm = 0; s_vw_nn = 0;
    for (int i = 0; i < s_vw_nc; i++) for (uint32_t g = s_vw_c[i].ea >> 12; g <= (s_vw_c[i].ea + s_vw_c[i].size - 1) >> 12; g++) s_vw_pg[g] = 0;
    s_vw_nc = 0;
    for (int i = 0; i < s_vw_np; i++) {
        const uint32_t tb = R32(s_vw_pool[i]), k = R32(s_vw_pool[i] + 4), z = R32(s_vw_pool[i] + 0x18);
        if (!tb || !k) continue;
        if (k > VW_CHUNKS || z > 0x40000u || n + (int)k > VW_CHUNKS || (uint64_t)off + (uint64_t)k * z > VW_BYTES) return 0;
        for (uint32_t q = 0; q < k; q++) { const uint32_t ea = R32(tb + 4 * q); if (!ea) continue;
            __builtin_memcpy(s_vw_b + off, vm_base + ea, z); s_vw_c[n].ea = ea; s_vw_c[n].size = z; s_vw_c[n].off = off; off += z; n++;
            for (uint32_t g = ea >> 12; g <= (ea + z - 1) >> 12; g++) s_vw_pg[g] |= 1; }
    }
    s_vw_nc = n; if (off > s_vw_max) s_vw_max = off;
    __atomic_store_n(&s_vw_on, 1, __ATOMIC_RELEASE);
    return 1;
}
static void view_close(void) { __atomic_store_n(&s_vw_on, 0, __ATOMIC_RELEASE); }
static int view_note(uint32_t ea, uint32_t size)   /* main, before the write; 0 = no room */
{
    const int i = s_vw_nn; if (i >= VW_NOTES || size > 16 || s_vw_nm + 2 > VW_NOTES) return 0;
    for (int k = 0; k < i; k++) if (s_vw_n[k].ea == ea && s_vw_n[k].size == size) return 1;
    s_vw_n[i].ea = ea; s_vw_n[i].size = size; __builtin_memcpy(s_vw_n[i].b, vm_base + ea, size);
    __atomic_store_n(&s_vw_nn, i + 1, __ATOMIC_RELEASE);
    for (uint32_t g = ea >> 12; g <= (ea + size - 1) >> 12; g++) if (!(s_vw_pg[g] & 2)) { s_vw_mark[s_vw_nm++] = g; __atomic_or_fetch(&s_vw_pg[g], 2, __ATOMIC_RELEASE); }
    return 1;
}
/* a writer is about to run inside the window: 1 = the view covers what it writes */
static int view_covers(uint32_t fn, const ppu_context* c)
{
    const uint32_t r3 = (uint32_t)c->gpr[3], r5 = (uint32_t)c->gpr[5];
    switch (fn) {
    case 0x251BD0: return s_vw_np >= 2;   /* r3 = the scene object: its nodes are in the two pools */
    case 0x24FFE0: if (view_pool_known(r3)) return 1; view_pool_add(r3); return 0;
    case 0x2527A8: { const int k = view_pool_known(r3 + 0xC) && view_pool_known(r3 + 0x44); if (!k) { view_pool_add(r3 + 0xC); view_pool_add(r3 + 0x44); } return k; }
    case 0x253AC8: return (vm_base[r5] & 0x20) || view_note(r5, 1);
    case 0x389BB0: return view_note(r3, 6);
    }
    return 0;
}

/* ---- PS3_MLOOP_ORDER=1: the logic first, the end of the frame after it (2026-12-25) ----
 * After 0x24B2B0 the game waits ~4.3 ms for the frame's SPU jobs, submits, flips, and only then runs ~3-4 ms of logic with
 * the job threads idle. Here the end of the frame (0xB20D0 .. 0xBEFF8, eleven calls of the loop) is noted and runs right
 * before the world tick, on the same thread; the logic between overlaps the jobs. Job list 0, which the logic pushes to, is
 * waited for and reset at its old place. Only in a steady run of gameplay frames; any call of one of the eleven from
 * elsewhere runs what is noted first. */
static int s_order, s_steady, s_tick_seen, s_nq; static long s_ord_frames, s_ord_odd, s_ord_ev;
static struct { ppu_hook_body body; uint32_t fn, lr; uint64_t r3, r4; } s_q[16];
static uint64_t s_loop_sp; static uint32_t s_world; static uint8_t s_world38;
extern void ppu_lean_st32(uint32_t ea, uint32_t v);
void* ps3_module_ppu_fn(uint32_t guest_addr);
static ppu_context s_save;
static void call_2CF028(ppu_context* c, uint32_t e)   /* one job list: wait for it, empty its ring */
{
    static ppu_hook_body f; if (!f) f = (ppu_hook_body)ps3_module_ppu_fn(0x2CF028u);
    if (!f) { fprintf(stderr, "[mloop] FATAL: no function 0x2CF028\n"); abort(); }
    __builtin_memcpy(&s_save, c, sizeof s_save);
    c->gpr[2] = TOC; c->gpr[3] = e; c->lr = 0x2CF104u;
    ppu_hook_call(c, f);
    __builtin_memcpy(c, &s_save, sizeof s_save);
}
static uint32_t list0(void)
{
    for (uint32_t e = R32(R32(R32(TOC - 0x7B98u) - 0x8000u)); e; e = R32(e + 0x70)) if (R32(e + 0x24u + 8u) == 0) return e;
    return 0;
}
void inf1_mloop_flush(ppu_context* c)
{
    if (!s_nq || c->thread_id != 1) return;
    const int n = s_nq; s_nq = 0;
    const uint64_t t0 = PS3_FT_ON() ? ps3_ft_now() : 0;
    __builtin_memcpy(&s_save, c, sizeof s_save);
    const uint8_t now38 = vm_base[s_world + 0x38];
    vm_base[s_world + 0x38] = s_world38;
    for (int i = 0; i < n; i++) {
        c->gpr[2] = TOC; c->gpr[3] = s_q[i].r3; c->gpr[4] = s_q[i].r4; c->lr = s_q[i].lr; c->gpr[1] = s_loop_sp - 0x80000u;   /* half a megabyte below the loop's frame: r1 is not written back to the context at every call, so here it can be an outer frame's */
        if (s_q[i].fn == 0x21A080u) vm_base[s_world + 0x38] = now38;
        uint32_t l0 = 0, on = 0;
        if (s_q[i].fn == 0x2CF0B0u && (l0 = list0()) && (on = R32(l0 + 0x18))) ppu_lean_st32(l0 + 0x18, 0);   /* reset already */
        ppu_hook_call(c, s_q[i].body);
        if (on) ppu_lean_st32(l0 + 0x18, on);
    }
    __builtin_memcpy(c, &s_save, sizeof s_save);
    view_close();   /* the frame's jobs are done */
    if (t0) ps3_ft_span(40, 1, (uint32_t)n, 0, t0, ps3_ft_now());
}
/* ---- PS3_MLOOP_INPUTS=1 (with the order off): is anything the frame's jobs read changed by the logic? ----
 * Every GET of the jobs of lists 1 and 5..9 is noted; at the frame's end (all of them are done) the bytes are copied, and at
 * the next world tick compared: a difference is data the logic writes after the jobs, which PS3_MLOOP_ORDER would let them see. */
enum { INP_MAX = 400000, INP_BYTES = 64 << 20, INP_KEYS = 4096 };
static int s_inp, s_inp_have; static volatile long s_inp_n; static long s_inp_frames, s_inp_bad, s_inp_over;
static struct { uint32_t ea, size, lsa, job, off; } *s_in; static uint8_t* s_in_b;
static struct { uint32_t job, lsa, page; long n; uint32_t ea, a, b; long frame; } s_ik[INP_KEYS];
static void inp_get(uint32_t ea, uint8_t* ls, uint32_t lsa, uint32_t size)
{
    const uint32_t j = t_inf1_job; (void)ls;
    if (!frame_job() || !size) return;
    const long i = __atomic_fetch_add(&s_inp_n, 1, __ATOMIC_RELAXED);
    if (i < INP_MAX) { s_in[i].ea = ea; s_in[i].size = size; s_in[i].lsa = lsa; s_in[i].job = j; }
}
static void inp_snap(void)
{
    uint32_t o = 0; long n = s_inp_n; if (n > INP_MAX) { n = INP_MAX; s_inp_over++; }
    for (long i = 0; i < n; i++) { if (o + s_in[i].size > INP_BYTES) { s_inp_over++; s_inp_n = i; break; }
        __builtin_memcpy(s_in_b + o, vm_base + s_in[i].ea, s_in[i].size); s_in[i].off = o; o += s_in[i].size; }
    if (s_inp_n > INP_MAX) s_inp_n = INP_MAX;
    s_inp_have = 1;
}
static void inp_pools(void)   /* did anything but the logic write the node pools since 0xB20D0's entry (s_vw_*: copied there)? */
{
    static long n, bad; n++; int b = 0;
    if (!s_vw_on) return;
    for (int i = 0; i < s_vw_nc; i++) if (__builtin_memcmp(s_vw_b + s_vw_c[i].off, vm_base + s_vw_c[i].ea, s_vw_c[i].size)) b++;
    bad += b != 0;
    if (n % 400 == 0) fprintf(stderr, "[inputs] %ld frames, %ld in which the end of the frame or its jobs wrote a node pool (%d chunks)\n", n, bad, s_vw_nc);
}
static void inp_compare(void)
{
    if (!s_inp_have) { if (s_inp != 3) s_inp_n = 0; return; }
    s_inp_have = 0; s_inp_frames++;
    int bad = 0;
    for (long i = 0; i < s_inp_n; i++) {
        const uint8_t *a = s_in_b + s_in[i].off, *b = vm_base + s_in[i].ea; static uint8_t seen[0x10000];
        if (s_vw_on && s_in[i].size <= sizeof seen) { __builtin_memcpy(seen, b, s_in[i].size); view_apply(s_in[i].ea, seen, s_in[i].size); b = seen; }   /* what a job would get now */
        if (!__builtin_memcmp(a, b, s_in[i].size)) continue;
        bad = 1;
        for (uint32_t k = 0; k + 4 <= s_in[i].size; k += 4) if (__builtin_memcmp(a + k, b + k, 4)) {
            const uint32_t lsa = s_in[i].lsa & ~0x7Fu, pg = (s_in[i].ea + k) >> 12; int q = 0;
            for (; q < INP_KEYS - 1 && s_ik[q].n; q++) if (s_ik[q].job == s_in[i].job && s_ik[q].lsa == lsa && s_ik[q].page == pg) break;
            s_ik[q].job = s_in[i].job; s_ik[q].lsa = lsa; s_ik[q].page = pg; s_ik[q].n++; s_ik[q].ea = s_in[i].ea + k; s_ik[q].frame = s_inp_frames;
            __builtin_memcpy(&s_ik[q].a, a + k, 4); __builtin_memcpy(&s_ik[q].b, b + k, 4);
        }
    }
    s_inp_bad += bad; view_close();
    if (s_inp_frames % 200 == 0) {   /* how many 4 KB pages each job type reads in one frame */
        static uint32_t bm[1 << 15];
        for (int m = 200; m < 224; m++) {
            long pages = 0, gets = 0, bytes = 0; __builtin_memset(bm, 0, sizeof bm);
            for (long i = 0; i < s_inp_n; i++) if ((s_in[i].job & 255) == (uint32_t)m) { gets++; bytes += s_in[i].size;
                for (uint32_t g = s_in[i].ea >> 12; g <= (s_in[i].ea + s_in[i].size - 1) >> 12; g++) if (!(bm[g >> 5] >> (g & 31) & 1)) { bm[g >> 5] |= 1u << (g & 31); pages++; } }
            if (gets) fprintf(stderr, "[inpages] f%ld job %d: %ld GETs, %ld KB, %ld pages\n", s_inp_frames, m, gets, bytes >> 10, pages);
        }
    }
    if (s_inp_frames % 400 == 0) {
        if (s_only1) fprintf(stderr, "[inputs] %ld frames ended early by a writer\n", s_w1_n);
        fprintf(stderr, "[inputs] %ld frames, %ld with a changed input, %ld cut short; %ld GETs in the last\n", s_inp_frames, s_inp_bad, s_inp_over, (long)s_inp_n);
        for (int q = 0; q < INP_KEYS && s_ik[q].n; q++)
            fprintf(stderr, "[inputs]  wid %u mod %u LS %05X words %ld last frame %ld ea %08X: %08X -> %08X\n", s_ik[q].job >> 8 & 15, s_ik[q].job & 255, s_ik[q].lsa,
                    s_ik[q].n, s_ik[q].frame, s_ik[q].ea, __builtin_bswap32(s_ik[q].a), __builtin_bswap32(s_ik[q].b));
        __builtin_memset(s_ik, 0, sizeof s_ik);
    }
    s_inp_n = 0;
}
/* PS3_MLOOP_INPUTS=2: who writes there. The pages the jobs read are read-only from the frame's end to 0x3033F8; a write
 * faults once per page and frame, and its call stack is kept (host addresses; the module's base is printed). */
#ifdef _WIN32
#include <windows.h>
enum { WF_MAX = 4096 };
static struct { uint32_t ea, fn, tid; int n; void* st[14]; } s_wf[WF_MAX]; static volatile long s_wf_n; static volatile int s_wf_on;
static uint32_t s_wf_bm[1 << 15]; static volatile uint32_t s_wf_fn;
static LONG CALLBACK wf_veh(EXCEPTION_POINTERS* x)
{
    const EXCEPTION_RECORD* e = x->ExceptionRecord;
    if (e->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || e->ExceptionInformation[0] != 1) return EXCEPTION_CONTINUE_SEARCH;
    const uint64_t d = (uint64_t)e->ExceptionInformation[1] - (uint64_t)vm_base;
    if (d >> 32 || !(s_wf_bm[d >> 17] >> (d >> 12 & 31) & 1)) return EXCEPTION_CONTINUE_SEARCH;
    DWORD o; VirtualProtect(vm_base + (d & ~0xFFFull), 0x1000, PAGE_READWRITE, &o);
    if (s_wf_on) {
        const long i = InterlockedIncrement(&s_wf_n) - 1;
        if (i < WF_MAX) { s_wf[i].ea = (uint32_t)d; s_wf[i].fn = s_wf_fn; s_wf[i].tid = GetCurrentThreadId();
            CONTEXT k = *x->ContextRecord; int n = 0;
            while (n < 14 && k.Rip) { s_wf[i].st[n++] = (void*)k.Rip; DWORD64 b; PRUNTIME_FUNCTION f = RtlLookupFunctionEntry(k.Rip, &b, 0); if (!f) break;
                void* h; DWORD64 ef; RtlVirtualUnwind(0, b, k.Rip, f, &k, &h, &ef, 0); }
            s_wf[i].n = n; }
    }
    return EXCEPTION_CONTINUE_EXECUTION;
}
static void wf_arm(void)
{
    static int in; if (!in) { in = 1; AddVectoredExceptionHandler(1, wf_veh); }
    __builtin_memset(s_wf_bm, 0, sizeof s_wf_bm);
    for (long i = 0; i < s_inp_n; i++) for (uint32_t g = s_in[i].ea >> 12; g <= (s_in[i].ea + s_in[i].size - 1) >> 12; g++) s_wf_bm[g >> 5] |= 1u << (g & 31);
    s_wf_n = 0; s_wf_on = 1;
    DWORD o; for (uint32_t g = 0; g < 1u << 20; g++) if (s_wf_bm[g >> 5] >> (g & 31) & 1) VirtualProtect(vm_base + ((uint64_t)g << 12), 0x1000, PAGE_READONLY, &o);
}
static void wf_disarm(void)
{
    if (!s_wf_on) return;
    s_wf_on = 0; DWORD o;
    for (uint32_t g = 0; g < 1u << 20; g++) if (s_wf_bm[g >> 5] >> (g & 31) & 1) VirtualProtect(vm_base + ((uint64_t)g << 12), 0x1000, PAGE_READWRITE, &o);
    static int hdr; if (!hdr) { hdr = 1; fprintf(stderr, "[wfault] module %p main tid %lu\n", (void*)GetModuleHandleA("Infamous2Game.dll"), GetCurrentThreadId()); }
    for (long w = 0; w < s_wf_n && w < WF_MAX; w++) {
        uint32_t job = 0; for (long i = 0; i < s_inp_n && !job; i++) if (s_wf[w].ea - s_in[i].ea < s_in[i].size) job = s_in[i].job;
        if (!job) continue;   /* the same page, but not read */
        fprintf(stderr, "[wfault] f%ld step %06X tid %u job %u ea %08X:", s_inp_frames, s_wf[w].fn, s_wf[w].tid, job & 255, s_wf[w].ea);
        for (int k = 0; k < s_wf[w].n; k++) fprintf(stderr, " %p", s_wf[w].st[k]);
        fprintf(stderr, "\n");
    }
}
#endif
/* which step of the logic changes them, by 64 KB block (one frame in 8) */
static struct { uint32_t fn, blk, mods; long n, fr; } s_is[2048];
static void inp_step(uint32_t fn)
{
    if (!s_inp_have || s_inp_frames % 8 || s_inp >= 2) return;
    for (long i = 0; i < s_inp_n; i++) {
        uint8_t *a = s_in_b + s_in[i].off, *b = vm_base + s_in[i].ea;
        if (!__builtin_memcmp(a, b, s_in[i].size)) continue;
        for (uint32_t k = 0; k + 4 <= s_in[i].size; k += 4) if (__builtin_memcmp(a + k, b + k, 4)) {
            const uint32_t blk = (s_in[i].ea + k) >> 16; int q = 0;
            for (; q < 2047 && s_is[q].n; q++) if (s_is[q].fn == fn && s_is[q].blk == blk) break;
            if (fn == 0x306370u || fn == 0x3243F8u) { static int pr; if (pr < 400) { pr++; fprintf(stderr, "[inword] %06X f%ld job %u LS %05X ea %08X+%X: %08X -> %08X\n", fn, s_inp_frames, s_in[i].job & 255, s_in[i].lsa, s_in[i].ea, k, __builtin_bswap32(*(uint32_t*)(a + k)), __builtin_bswap32(*(uint32_t*)(b + k))); } }
            s_is[q].fn = fn; s_is[q].blk = blk; s_is[q].n++; if (s_is[q].mods < (s_in[i].job & 255)) s_is[q].mods = s_in[i].job & 255;
            if (s_is[q].fr != s_inp_frames + 1) s_is[q].fr = s_inp_frames + 1;
        }
        __builtin_memcpy(a, b, s_in[i].size);
    }
    if (fn == 0x3033F8u && s_inp_frames % 400 == 392)
        for (int q = 0; q < 2048 && s_is[q].n; q++) fprintf(stderr, "[instep] %06X block %04X0000 words %ld job %u\n", s_is[q].fn, s_is[q].blk, s_is[q].n, s_is[q].mods);
}
void inf1_mloop_tick(ppu_context* c)   /* the world tick's entry (inf1_dlogic.c) */
{
    if (s_inp == 2) wf_disarm();
    if (s_inp && (uint32_t)c->lr == 0x192F4Cu) inp_compare();
    inf1_mloop_flush(c);
    if ((uint32_t)c->lr == 0x192F4Cu) s_tick_seen = 1;
}
static uint32_t loop_lr(uint32_t fn)
{
    switch (fn) { case 0xB20D0: return 0x192D88; case 0x1164E8: return 0x192D94; case 0x2CEFD8: return 0x192DA0;
        case 0x24EC70: return 0x192DAC; case 0xBEE78: return 0x192DBC; case 0x21A020: return 0x192DC8; case 0x21A080: return 0x192DF0;
        case 0x2CF0B0: return 0x192DF8; case 0x2CEFA0: return 0x192E04; case 0x2C2520: return 0x192E10; case 0xBEFF8: return 0x192E20; }
    return 0;
}
int wws_runner1_claim(uint32_t h);   /* wws_runner_inf1.c: what list h has queued goes to the pool now */
/* 1 = noted for later */
static int defer(ppu_context* c, uint32_t fn, ppu_hook_body body)
{
    if (c->thread_id != 1) return 0;
    if (fn == 0x24B2B0u) { s_steady = s_tick_seen ? s_steady + 1 : 0; s_tick_seen = 0; s_world = (uint32_t)c->gpr[3]; s_loop_sp = c->gpr[1]; }
    if (fn == 0x24EDA8u || fn == 0x21D4B0u || fn == 0x3033F8u) { inf1_mloop_flush(c); return 0; }
    const uint32_t want = loop_lr(fn);
    if (!want) return 0;
    if ((uint32_t)c->lr != want) { if (s_nq && !((fn == 0x2CEFA0u || fn == 0x2CEFD8u) && (uint32_t)c->gpr[3] == list0())) { s_ord_odd++; if (s_ord_odd <= 20) fprintf(stderr, "[mloop] %06X called from %08X with the frame's end pending: run first\n", fn, (uint32_t)c->lr); inf1_mloop_flush(c); } return 0; }
    if (s_only1 && fn == 0xB20D0u) return 0;
    if (fn == (s_only1 ? 0x1164E8u : 0xB20D0u)) { if (s_nq || s_steady < 60 || (!s_only1 && !view_open())) return 0; if (s_only1) wws_runner1_claim(0x008E3898u); s_world38 = vm_base[s_world + 0x38]; s_ord_frames++; }
    else if (!s_nq) return 0;
    s_q[s_nq].body = body; s_q[s_nq].fn = fn; s_q[s_nq].lr = want; s_q[s_nq].r3 = c->gpr[3]; s_q[s_nq].r4 = c->gpr[4]; s_nq++;
    if (fn == 0xBEFF8u) {
        const uint32_t l0 = list0();
        if (l0 && R32(l0 + 0x18)) call_2CF028(c, l0);
        if (s_ord_frames % 3000 == 1) fprintf(stderr, "[mloop] the frame's end after the logic: %ld frames, %ld ended early by a scene write, %ld odd calls\n", s_ord_frames, s_ord_ev, s_ord_odd);
    }
    return 1;
}

#define STEPS(X) X(24EDA8) X(10DBE8) X(219FF8) X(2C0388) X(24B2B0) X(B20D0) X(1164E8) X(2CEFD8) X(24EC70) X(BEE78) X(21A020) \
    X(55D06C) X(21A080) X(2CF0B0) X(2CEFA0) X(2C2520) X(BEFF8) X(78AA0) X(153A20) X(164408) X(1037A8) X(9D0D8) X(12FD88) \
    X(27B4E0) X(345488) X(77F60) X(18B070) X(306370) X(DAE80) X(D7AB8) X(3243F8) X(EAEF8) X(E3718) X(3033F8) X(21D4B0) \
    X(3248E0) X(4844F8) X(1167C4)
/* The only functions of the logic seen writing what the frame's jobs read (PS3_MLOOP_INPUTS=2, the street route): scene nodes
 * made 0x24FFE0 / dropped 0x251BD0 / moved 0x2527A8, and four more. The noted end of the frame runs before any of them, and
 * before the step 0x3033F8, which moves every object. PS3_MLOOP_INPUTS=3 ends its comparison there too: it must find nothing. */
#define WRITERS(X) X(24FFE0) X(251BD0) X(2527A8) X(253AC8) X(389BB0) X(16FC88) X(1136B0)
static void ev_count(uint32_t fn, uint32_t a, uint32_t b)
{
    static struct { uint32_t fn, a; long n; } t[256]; static long all; int q = 0;
    for (; q < 255 && t[q].n; q++) if (t[q].fn == fn && t[q].a == a) break;
    t[q].fn = fn; t[q].a = a; t[q].n++; (void)b;
    { static int d; if (getenv("PS3_MLOOP_EV") && (fn == 0x24FFE0u || fn == 0x2527A8u || fn == 0x251BD0u) && d < 12) { d++; const uint32_t tb = R32(a + 0xC);
        fprintf(stderr, "[evp] %06X pool %08X:", fn, a); for (int i = 0; i < 12; i++) fprintf(stderr, " %08X", R32(a + 4u * (uint32_t)i));
        fprintf(stderr, " r4 %08X chunks:", b); for (int i = 0; i < 48 && tb; i++) fprintf(stderr, " %08X", R32(tb + 4u * (uint32_t)i)); fprintf(stderr, "\n"); } }
    if (++all % 800 == 0 && getenv("PS3_MLOOP_EV")) for (q = 0; q < 256 && t[q].n; q++) if (t[q].n > 8) fprintf(stderr, "[ev] %06X r3 %08X first %ld\n", t[q].fn, t[q].a, t[q].n);
}
#define WHOOK(a) static void w_##a(ppu_context* c, ppu_hook_body body) {                      \
        if (c->thread_id == 1) { if (s_nq || (s_inp == 3 && s_inp_have)) ev_count(0x##a, (uint32_t)c->gpr[3], (uint32_t)c->gpr[4]); if ((s_nq || (s_inp == 3 && s_inp_have)) && !view_covers(0x##a, c)) { if (s_nq) { s_ord_ev++; inf1_mloop_flush(c); } else inp_compare(); } } \
        ppu_hook_call(c, body); }
WRITERS(WHOOK)
/* PS3_MLOOP_JOBS=1: the only functions seen writing what job 202 reads between 0xBEFF8 and the world tick (PS3_MLOOP_INPUTS=2, 29/12:
 * 31 writes in 26 of ~2000 frames; objects made and dropped). The noted end of the frame runs before any of them. */
#define WRITERS1(X) X(16FC88) X(1136B0) X(332EB0) X(332380) X(9D5A8)
#define W1HOOK(a) static void w1_##a(ppu_context* c, ppu_hook_body body) { \
        if (c->thread_id == 1) { if (s_nq) { s_ord_ev++; inf1_mloop_flush(c); } if (s_inp && s_inp_have) { s_w1_n++; inp_compare(); } } \
        ppu_hook_call(c, body); }
WRITERS1(W1HOOK)
#define HOOK(a) static void h_##a(ppu_context* c, ppu_hook_body body) {                       \
        if (s_order && defer(c, 0x##a, body)) return;                                            \
        const uint64_t t0 = PS3_FT_ON() ? ps3_ft_now() : 0; const uint32_t lr = (uint32_t)c->lr; \
        uint32_t k0[C_N], k1[C_N]; const int ck = s_chk && c->thread_id == 1;                   \
        if (0x##a == 0x21A080 && c->thread_id == 1) g_inf1_fa = (uint32_t)c->gpr[3];             \
        if (ck) cursors(k0);                                                                     \
        if (0x##a == 0xB20D0 && s_inp == 3 && c->thread_id == 1) view_open();                    \
        if (s_inp == 2 && c->thread_id == 1) { s_wf_fn = 0x##a; if (0x##a == 0x3033F8) wf_disarm(); } \
        if (0x##a == 0x3033F8 && s_inp == 3 && c->thread_id == 1 && s_inp_have) inp_compare();  \
        ppu_hook_call(c, body);                                                                 \
        if (0x##a == 0xBEFF8 && s_inp && lr == 0x192E20u) { if (s_inp == 3) inp_pools(); inp_snap(); if (s_inp == 2) wf_arm(); else if (s_inp == 3) view_open(); }                            \
        else if (s_inp && (lr >> 12) == 0x192 && c->thread_id == 1) inp_step(0x##a);              \
        if (ck) { cursors(k1); chk_note(0x##a, k0, k1); }                                       \
        if (t0) ps3_ft_span(39, (uint32_t)c->thread_id, 0x##a, lr, t0, ps3_ft_now()); }
STEPS(HOOK)

void inf1_mloop_install(void)
{
    const char* e = getenv("PS3_MLOOP_SPANS");
    const char* k = getenv("PS3_MLOOP_CHECK"); s_chk = k && k[0] == '1';
    const char* o = getenv("PS3_MLOOP_ORDER"); s_order = o && o[0] == '1';
    if (s_order) fprintf(stderr, "[mloop] order: the frame's end after the logic\n");
    { const char* j1 = getenv("PS3_MLOOP_JOBS"); s_only1 = j1 && j1[0] == '1'; }
    const char* in = getenv("PS3_MLOOP_INPUTS"); s_inp = in && !s_order ? atoi(in) : 0;
    if (s_inp) { s_in = calloc(INP_MAX, sizeof *s_in); s_in_b = malloc(INP_BYTES); if (!s_in || !s_in_b) s_inp = 0; else g_spu_get_probe = inp_get; }
    if (!s_chk && !s_order && !s_inp && (!e || e[0] != '1')) return;
#define SET(a) ppu_hook_set(0x##a, h_##a);
    if (s_order || s_inp == 3) { s_vw_b = malloc(VW_BYTES); s_vw_pg = calloc(1u << 20, 1); if (!s_vw_b || !s_vw_pg) { s_order = 0; s_inp = 0; return; } }
    if (s_order && !s_only1) g_spu_get_probe = view_get;
    STEPS(SET)
#define WSET(a) ppu_hook_set(0x##a, w_##a);
    if ((s_order && !s_only1) || s_inp == 3) { WRITERS(WSET) }
#define W1SET(a) ppu_hook_set(0x##a, w1_##a);
    { const char* pr = getenv("PS3_MLOOP_GUARD"); if (s_only1 && s_inp != 2 && s_inp != 3 && !(pr && pr[0] == '0')) { WRITERS1(W1SET) } }
}
