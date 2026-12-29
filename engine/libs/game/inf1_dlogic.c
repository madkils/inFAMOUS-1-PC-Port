/*
 * inf1_dlogic.c -- inFamous 1 (BCES00609): the world tick on the main PPU thread as native code (2026-12-24).
 * The inFamous 1 counterpart of inf2_dlogic.c's D_TICK (0x0032E030 there); hook slots: base/infamous1/hooks_inf1.txt.
 *
 *   0x00287058  world tick(r3 world, r4 flag): per entity list (world + 47992 + 20*i) the parent-before-child order
 *               (a DFS with a virtual getParent, vt+0xC, per entity), then the tick loop (vt+8 per entity, retried until
 *               every entity says 1 = done -- inFAMOUS 2: 2 -- children after their parents).
 * The same calls into the game, in the same order with the same arguments, and the same bytes in guest memory (its frame
 * and scratch arrays included; an entity's +4 index is stored only when it changes).
 *
 *   PS3_D1_TICK=0|1     the native tick (default 1)
 *   PS3_D1_HELP=0|1     while a whole pass of the tick loop finished nothing (every entity left waits for its anim job), the
 *                       loop runs a queued job of the anim list on this thread and marks the list as waited on
 *                       (wws_runner_inf1.c wws_runner1_idle_help), else pauses between passes (default 1)
 *   PS3_D1_CHECK=1      the game's own tick runs; at its list copy (0x4BCBB8 from 0x287424) the native order is computed
 *                       from the same list and compared with the game's arrays
 *   PS3_D1_STATS=<s>    a counters line every <s> seconds (default 0 = never)
 *   PS3_D1_TIMING=1     the time split of that line (rdtsc around every tick call)
 */
#include "../../runtime/ppu/ppu_context.h"
#include "../../include/ps3emu/ppu_hooks.h"
#include "../../include/ps3emu/ps3_ftrace.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#endif
#if defined(__x86_64__) || defined(_M_X64)
#include <x86intrin.h>
#define DL_HAVE_TSC 1
#endif

extern uint8_t* vm_base;
void ps3_indirect_call(ppu_context* ctx);
void* ps3_module_ppu_fn(uint32_t guest_addr);
void ppu_lean_st8(uint32_t ea, uint8_t v);
void ppu_lean_st32(uint32_t ea, uint32_t v);
void ppu_lean_st64(uint32_t ea, uint64_t v);

#define TOC 0x0078BFC0u
#define TICK_FN 0x00287058u
#define COPY_FN 0x004BCBB8u
#define COPY_LR 0x00287424u
#define LISTS   47992u          /* world -> the two entity lists, 20 bytes each: +4 items, +8 count */
#define DONE    1               /* what a finished entity's tick returns */

/* ---- guest memory (big-endian). A store is the lean lift's own store (vm_write32_mm, PPU_ST_PMAP):
 * the page-map byte 1 = a plain store and its re-check, else the careful store out of line (the SPU
 * reservation protocol, the null page, the TOC watch) ---- */
extern unsigned char g_ppu_st_pmap[1u << 20];   /* (the engine: ps3_module_vars.h makes it the module's copy) */
void ppu_store_pm_recheck(uint32_t ea, uint32_t n);
typedef uint64_t __attribute__((aligned(1))) dl_u64u;
typedef uint32_t __attribute__((aligned(1))) dl_u32u;
static inline uint32_t R32(uint32_t ea) { return __builtin_bswap32(*(volatile const dl_u32u*)(vm_base + ea)); }
static inline uint32_t R8(uint32_t ea) { return *(volatile const uint8_t*)(vm_base + ea); }
static inline int pm_fast(uint32_t ea) { return __atomic_load_n(&g_ppu_st_pmap[ea >> 12], __ATOMIC_RELAXED) == 1u; }
static inline void W32(uint32_t ea, uint32_t v)
{
    if (__builtin_expect(pm_fast(ea), 1)) {
        *(volatile dl_u32u*)(vm_base + ea) = __builtin_bswap32(v);
        __atomic_signal_fence(__ATOMIC_SEQ_CST);
        if (__builtin_expect(!pm_fast(ea), 0)) ppu_store_pm_recheck(ea, 4);
        return;
    }
    ppu_lean_st32(ea, v);
}
static inline void W8(uint32_t ea, uint32_t v)
{
    if (__builtin_expect(pm_fast(ea), 1)) {
        *(volatile uint8_t*)(vm_base + ea) = (uint8_t)v;
        __atomic_signal_fence(__ATOMIC_SEQ_CST);
        if (__builtin_expect(!pm_fast(ea), 0)) ppu_store_pm_recheck(ea, 1);
        return;
    }
    ppu_lean_st8(ea, (uint8_t)v);
}
static inline void W64(uint32_t ea, uint64_t v)
{
    if (__builtin_expect(pm_fast(ea), 1)) {
        *(volatile dl_u64u*)(vm_base + ea) = __builtin_bswap64(v);
        __atomic_signal_fence(__ATOMIC_SEQ_CST);
        if (__builtin_expect(!pm_fast(ea), 0)) ppu_store_pm_recheck(ea, 8);
        return;
    }
    ppu_lean_st64(ea, v);
}

/* ---- clock --------------------------------------------------------------------------------------- */
static double s_tsc_ns = 0.0;   /* ns per tick */
#ifndef _WIN32
static inline uint64_t mono_ns(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec; }
#endif
#ifdef DL_HAVE_TSC
static inline uint64_t tsc(void) { return __rdtsc(); }
#else
static inline uint64_t tsc(void) { return mono_ns(); }   /* (no TSC: nanoseconds) */
#endif
static void tsc_calibrate(void)
{
#if defined(_WIN32)
    LARGE_INTEGER f, a, b; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&a);
    const uint64_t t0 = tsc();
    do { QueryPerformanceCounter(&b); } while ((double)(b.QuadPart - a.QuadPart) / (double)f.QuadPart < 0.02);
    const uint64_t t1 = tsc();
    s_tsc_ns = ((double)(b.QuadPart - a.QuadPart) * 1e9 / (double)f.QuadPart) / (double)(t1 - t0);
#elif defined(DL_HAVE_TSC)
    const uint64_t a = mono_ns(), t0 = tsc();
    uint64_t b;
    do { b = mono_ns(); } while (b - a < 20000000ull);
    s_tsc_ns = (double)(b - a) / (double)(tsc() - t0);
#else
    s_tsc_ns = 1.0;
#endif
}

static int s_delay_us, s_tick, s_chk, s_stats_s, s_timing, s_help;
extern int wws_runner1_idle_help(uint32_t h);
static volatile uint64_t s_help_n;             /* anim jobs run by the waiting tick loop */
static int env_num(const char* n, int dflt) { const char* e = getenv(n); return e && *e ? atoi(e) : dflt; }

/* ---- calling the game ---- */
typedef void (*gfn)(ppu_context*);
static gfn gfn_get(uint32_t a)
{
    gfn f = (gfn)ps3_module_ppu_fn(a);
    if (!f) { fprintf(stderr, "[dlogic1] FATAL: the game module has no function at 0x%08X\n", a); fflush(stderr); abort(); }
    return f;
}
#define GFN_DECL(name, a) static gfn name(void) { static gfn f; if (!f) f = gfn_get(a); return f; }
GFN_DECL(F_BF150, 0x000BF150u)
GFN_DECL(F_401698, 0x00401698u)
GFN_DECL(F_362588, 0x00362588u)
GFN_DECL(F_362820, 0x00362820u)
GFN_DECL(F_4BCBB8, 0x004BCBB8u)
GFN_DECL(F_4A0FA0, 0x004A0FA0u)
GFN_DECL(F_4BCC58, 0x004BCC58u)
GFN_DECL(F_401660, 0x00401660u)
GFN_DECL(F_401628, 0x00401628u)
GFN_DECL(F_6C9A0, 0x0006C9A0u)
GFN_DECL(F_209DD8, 0x00209DD8u)
GFN_DECL(F_20AB18, 0x0020AB18u)
GFN_DECL(F_B3688, 0x000B3688u)
GFN_DECL(F_264DD8, 0x00264DD8u)
GFN_DECL(F_181498, 0x00181498u)
GFN_DECL(F_354D88, 0x00354D88u)
GFN_DECL(F_114250, 0x00114250u)
GFN_DECL(F_202E98, 0x00202E98u)
/* a direct call (bl): TOC in r2, the return address the game's call site has */
static inline void gcall(ppu_context* c, gfn f, uint32_t lr)
{
    c->gpr[2] = TOC;
    c->lr = lr;
    ppu_hook_call(c, (ppu_hook_body)f);
}
/* a virtual call through a function descriptor (bctrl): r2 from the descriptor, TOC again after. An EBOOT
 * target is called directly (what the lift's inline dispatch ppu_icall_inl does on a hit), through a small
 * per-thread cache of code address -> lifted function; anything else goes the engine's way. */
#define VC_SLOTS 1024
static _Thread_local struct { uint32_t code; gfn fn; } s_vc[VC_SLOTS];
static inline void gvcall(ppu_context* c, uint32_t desc, uint32_t lr)
{
    const uint32_t code = R32(desc);
    c->ctr = code;
    c->gpr[2] = R32(desc + 4);
    c->lr = lr;
    gfn f = 0;
    if (code && code < 0x30000000u) {
        const uint32_t k = (code >> 2) & (VC_SLOTS - 1);
        if (s_vc[k].code == code) f = s_vc[k].fn;
        else if ((f = (gfn)ps3_module_ppu_fn(code)) != 0) { s_vc[k].code = code; s_vc[k].fn = f; }
    }
    if (f) ppu_hook_call(c, (ppu_hook_body)f); else ps3_indirect_call(c);
    c->gpr[2] = TOC;
}

/* ---- counters ---- */
typedef struct {
    volatile uint64_t frames, items, passes, ticks, notdone, idle_passes, gp_native, gp_guest;
    volatile uint64_t t_total, t_order, t_loop, t_calls, t_idle, chk_lists, chk_bad, chk_anom;
} dstats;
static dstats S;
static int s_bad_logged;
static void first_warn(const char* what, uint32_t a, uint32_t b)
{
    static uint32_t seen[64]; static int n;
    for (int i = 0; i < n; i++) if (seen[i] == a) return;
    if (n < 64) seen[n++] = a;
    fprintf(stderr, "[dlogic1] FIRST OCCURRENCE: %s (0x%08X, 0x%08X)\n", what, a, b);
}

/* getParent (vt+0xC): a plain field load (lwz r3,d(r3); blr) is read directly, anything else is the game's call */
#define GP_SLOTS 256
static struct { uint32_t vt; int32_t d; } s_gp[GP_SLOTS];
static uint32_t get_parent(ppu_context* c, uint32_t obj)
{
    const uint32_t vt = R32(obj), k = (vt >> 3) & (GP_SLOTS - 1);
    if (s_gp[k].vt != vt) {
        const uint32_t code = R32(R32(vt + 0xC));
        int32_t d = INT32_MIN;
        if (code && code < 0x30000000u && (R32(code) & 0xFFFF0000u) == 0x80630000u && R32(code + 4) == 0x4E800020u)
            d = (int16_t)(R32(code) & 0xFFFF);
        else first_warn("getParent is not a plain field load (called)", code, vt);
        s_gp[k].vt = vt; s_gp[k].d = d;
    }
    if (s_gp[k].d != INT32_MIN) { S.gp_native++; return R32(obj + (uint32_t)s_gp[k].d); }
    S.gp_guest++;
    c->gpr[3] = obj;
    gvcall(c, R32(vt + 0xC), 0x00287344u);
    return (uint32_t)c->gpr[3];
}

/* which ticks the loop calls and how often they say "not done": per tick function */
#define TH_SLOTS 512
static struct { uint32_t code; uint64_t calls, not1, t; } s_th[TH_SLOTS];
static void th_note(uint32_t code, int notdone, uint64_t dt)
{
    uint32_t k = (code >> 2) % TH_SLOTS;
    for (int i = 0; i < 16; i++, k = (k + 1) % TH_SLOTS) {
        if (!s_th[k].code) s_th[k].code = code;
        if (s_th[k].code == code) { s_th[k].calls++; s_th[k].not1 += (uint64_t)notdone; s_th[k].t += dt; return; }
    }
}

/* ---- pose reuse (PS3_D1_POSE) ----
 * An animated entity's tick (0x4BBFA8 -> 0x27FDF0 -> 0x0285A0) runs in two halves: with the component's in-flight byte
 * (+0x694) 0 it advances the animation (a virtual call of the pose object at +0x614), builds and submits its pose job
 * (0x0282C8) and answers "not done"; with the byte 1 it asks for the job (0x4015D8 on the handle at +0x684) and, once it
 * is done, goes on. The pose object keeps two buffers and swaps them at the submission only, so a frame without one keeps
 * the pose of the last. Here such a frame: the advance is made and the rest of 0x27FDF0 (its half after "done") runs here at
 * once. (The game's own test cannot be asked about last frame's job: the tokens start again every frame.) At most two
 * frames in a row for one component. */
#define POSE_FN 0x004BBFA8u
#define PS_SLOTS 4096
static int s_pose; static uint32_t s_pose_frame; static volatile uint64_t s_pose_skip, s_pose_run;
static struct { uint32_t a, frame; } s_ps[PS_SLOTS];
/* PS3_D1_POSE=1: only for entities the drawn frame's camera does not see (rsx_draw_engine.c publishes it; it is a frame or
 * two old, so the view is taken wider and everything near counts as seen); 2 = for all (a measurement). No camera for
 * PS_CAM_OLD ticks (a movie, a menu): no reuse. PS3_D1_POSE_LOG=1: where the reused ones are. */
#define PS_CAM_OLD 4
#define PS_NEAR 1000.0f
#define PS_WIDE 1.35f
#define PS_FAR 2500.0f
#define PS_TINY 8000.0f
extern float g_inf1_cam[14]; extern volatile uint32_t g_inf1_cam_seq;
static float s_cam_v[14]; static uint32_t s_cam_q, s_cam_f; static int s_pose_log;
static inline float RF(uint32_t ea) { const uint32_t w = R32(ea); float f; memcpy(&f, &w, 4); return f; }
static void pose_camera(void)
{
    const uint32_t q = __atomic_load_n(&g_inf1_cam_seq, __ATOMIC_ACQUIRE);
    if ((q & 1u) || q == s_cam_q) return;
    float v[14]; memcpy(v, g_inf1_cam, sizeof v);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (g_inf1_cam_seq != q) return;
    memcpy(s_cam_v, v, sizeof v); s_cam_q = q; s_cam_f = s_pose_frame;
}
/* how many ticks in a row may keep the pose: 0 = seen */
static uint32_t pose_seen(const float p[3])
{
    const float* c = s_cam_v; const float d[3] = { p[0] - c[11], p[1] - c[12], p[2] - c[13] };
    const float x = d[0] * c[2] + d[1] * c[3] + d[2] * c[4];
    float y = d[0] * c[5] + d[1] * c[6] + d[2] * c[7], z = d[0] * c[8] + d[1] * c[9] + d[2] * c[10];
    if (y < 0) y = -y;
    if (z < 0) z = -z;
    const float w = (x > 0 ? x : 0) * PS_WIDE;
    if (x < -PS_NEAR || y > w * c[0] + PS_NEAR || z > w * c[1] + PS_NEAR)      /* out of view (a NaN counts as seen) */
        return d[0] * d[0] + d[1] * d[1] + d[2] * d[2] > PS_FAR * PS_FAR ? 2u : 1u;
    return x > PS_TINY ? 1u : 0u;                                             /* in view, a figure of ~25 pixels */
}
/* 1 = the tick was made here (done), 0 = the game's tick is to run */
static int pose_reuse(ppu_context* c, uint32_t item)
{
    const uint32_t e = item - 0xA0u;
    if (R32(e + 0x258) != 0) return 0;
    const uint32_t a = R32(e + 0x160);
    if (!a || R8(a + 0x694) != 0 || R32(a + 0x628) != 2) return 0;
    const uint32_t o = R32(a + 0x614);
    float pos[3] = { 0, 0, 0 }; uint32_t keep = 1;
    if (s_pose == 1) {
        if (s_pose_frame - s_cam_f > PS_CAM_OLD) return 0;
        const uint32_t m = o + 0x190u + 0x60u * (R32(o + 0x188) & 1u);   /* the pose object's current matrix */
        pos[0] = RF(m + 0x30); pos[1] = RF(m + 0x34); pos[2] = RF(m + 0x38);
        keep = pose_seen(pos);
        if (!keep) return 0;
    }
    uint32_t k = (a >> 4) * 2654435761u >> 20; int i = 0;
    for (; i < 32 && s_ps[k].a && s_ps[k].a != a; i++) k = (k + 1) % PS_SLOTS;
    if (i == 32) return 0;
    if (s_ps[k].a != a || s_pose_frame - s_ps[k].frame > keep) {   /* new, or its pose is as old as it may be: a job now */
        s_ps[k].a = a; s_ps[k].frame = s_pose_frame; s_pose_run++;
        return 0;
    }
    if (s_pose_log && s_pose_frame % 600u < 2u)
        fprintf(stderr, "[pose] f %u ent %08X vt %08X obj vt %08X at %.0f %.0f %.0f | eye %.0f %.0f %.0f fwd %.2f %.2f %.2f\n", s_pose_frame, e, R32(e), R32(o),
                pos[0], pos[1], pos[2], s_cam_v[11], s_cam_v[12], s_cam_v[13], s_cam_v[2], s_cam_v[3], s_cam_v[4]);
    c->gpr[3] = o; gvcall(c, R32(R32(o) + 0x8C), 0x00028634u);
    c->gpr[3] = e; gcall(c, F_354D88(), 0x0027FEB4u);
    uint32_t q = e;
    while (q && R8(q + 0x58) == 0) q = R32(q + 0x1C);
    if (!q) {
        c->gpr[3] = R32(e + 0x11C); gcall(c, F_114250(), 0x0027FED8u);
        c->gpr[3] = e + 0x120u; gcall(c, F_202E98(), 0x0027FEE8u);
    }
    c->gpr[3] = DONE;
    s_pose_skip++;
    return 1;
}

/* ---- pose builds on their own thread (PS3_D1_PW) ----
 * The last part of 0x0282C8 (the pose request of an animated entity) builds the anim job from the blend tree (0x3F6FB8, ~100 us
 * each) and submits it (0x401570). Everything it writes belongs to the pose library, and nothing else enters that part of it during
 * the ticks; the entity itself only asks later whether its job is done (0x4015D8). So inside our tick loop the two calls become one
 * item of a FIFO run by pc-pose, on its own guest stack with a copy of the caller's frame (the request's struct and matrix are in it),
 * and the question is answered "not yet" until the queue is empty. Shared with main, and locked while the thread is used: the pose
 * allocator (0x3FF4E8 allocate, 0x3FED18 grow, 0x3FFC10 free: its table's entries) and the job manager's counters (0x401570 / 0x4015D8).
 * The queue is empty whenever the tick loop is left.
 *   PS3_D1_PW=0|1       (default 0)
 *   PS3_D1_PW_CHECK=1   items wait until main has nothing else to do, then the component and its animation nodes are compared with
 *                       a copy taken at the request: says what main changed under a waiting build */
#define PW_N 64
#define PW_FRAME 0x140u
#define PW_NODE 0x1ACu          /* the check's copy: the 0x60-byte node (in the component's own pool), then 0x14C bytes of the animation object it names (what lies behind the smallest kind is another heap block) */
static inline uint32_t pw_at(uint32_t node, uint32_t o);
#define PW_NODES 24
typedef struct { ppu_context c; uint8_t frame[PW_FRAME]; uint32_t sp, handle, comp; uint32_t nn, node[PW_NODES]; uint8_t (*img)[PW_NODE]; uint8_t cimg[0xA0]; } pw_item;
static pw_item* s_pwq; static ppu_context s_pwctx; static uint32_t s_pw_top;
static volatile uint32_t s_pw_put, s_pw_get, s_pw_sleeping, s_pw_go; static uint32_t s_pw_csr;
static int s_pw, s_pw_chk, s_pw_on, s_pw_stash; static ppu_context* s_pw_main;
static ppu_hook_body s_pw_build, s_pw_submit;
static volatile uint32_t s_pw_jm, s_pw_al; static _Thread_local int t_pw_al;
static volatile uint64_t s_pw_n, s_pw_ns, s_pw_drain_ns, s_pw_chk_n, s_pw_chk_bad;
extern PPU_THREAD_LOCAL ppu_context* g_active_ctx;
uint32_t sys_ppu_thread_alloc_stack(uint32_t size);
void ppu_resv_register(ppu_context* c);
void ps3_host_name_self(const char* nm);
#ifdef DL_HAVE_TSC
#define PW_PAUSE() _mm_pause()
#else
#define PW_PAUSE() ((void)0)
#endif
#ifdef _WIN32
static HANDLE s_pw_ev;
static void pw_wake(void) { SetEvent(s_pw_ev); }
static void pw_sleep(void) { WaitForSingleObject(s_pw_ev, 100); }
#else
static pthread_mutex_t s_pw_m = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t s_pw_c = PTHREAD_COND_INITIALIZER; static int s_pw_sig;
static void pw_wake(void) { pthread_mutex_lock(&s_pw_m); s_pw_sig = 1; pthread_cond_signal(&s_pw_c); pthread_mutex_unlock(&s_pw_m); }
static void pw_sleep(void) { pthread_mutex_lock(&s_pw_m); while (!s_pw_sig) pthread_cond_wait(&s_pw_c, &s_pw_m); s_pw_sig = 0; pthread_mutex_unlock(&s_pw_m); }
#endif
static inline int pw_try(volatile uint32_t* l) { return !__atomic_load_n(l, __ATOMIC_RELAXED) && !__atomic_exchange_n(l, 1u, __ATOMIC_ACQUIRE); }
static inline void pw_lock(volatile uint32_t* l) { while (!pw_try(l)) PW_PAUSE(); }
static inline void pw_unlock(volatile uint32_t* l) { __atomic_store_n(l, 0u, __ATOMIC_RELEASE); }

static inline uint32_t pw_at(uint32_t node, uint32_t o) { if (o < 0x60u) return node + o; const uint32_t a = R32(node); return a >= 0x10000u && a < 0xC0000000u ? a + o - 0x60u : node; }
static void pw_copy(uint8_t* to, uint32_t node) { memcpy(to, vm_base + node, 0x60); memcpy(to + 0x60, vm_base + pw_at(node, 0x60u), PW_NODE - 0x60u); }
static void pw_snapshot(pw_item* it)
{
    if (!it->img) it->img = malloc(PW_NODES * PW_NODE);
    memcpy(it->cimg, vm_base + it->comp + 0x600u, 0xA0); it->nn = 0;
    for (uint32_t n = R32(it->comp + 0x618u); n && it->nn < PW_NODES && it->img; n = R32(n + 8)) { it->node[it->nn] = n; pw_copy(it->img[it->nn++], n); }
}
static void pw_compare(pw_item* it)
{
    static int said; s_pw_chk_n++; int bad = 0;
    for (uint32_t o = 0; o < 0xA0u; o += 4) {
        if (o == 0x28 || o >= 0x84) continue;          /* +628 and the handle/in-flight byte: 0x0285A0's own, after the request */
        if (memcmp(it->cimg + o, vm_base + it->comp + 0x600u + o, 4)) { bad = 1; if (said < 40) { said++; fprintf(stderr, "[pw] CHANGED while waiting: component %08X +%X\n", it->comp, 0x600u + o); } }
    }
    for (uint32_t k = 0; k < it->nn; k++) for (uint32_t o = 0; o < PW_NODE; o += 4)
        if (memcmp(it->img[k] + o, vm_base + pw_at(it->node[k], o), 4)) { uint32_t was; memcpy(&was, it->img[k] + o, 4); bad = 1;
            if (said < 40) { said++; fprintf(stderr, "[pw] CHANGED while waiting: node %u/%u %08X (vt %08X) +%X: %08X -> %08X\n", k, it->nn, it->node[k], R32(it->node[k]), o, __builtin_bswap32(was), R32(pw_at(it->node[k], o))); } }
    s_pw_chk_bad += (uint64_t)bad;
}
void ppu_guard_page(uint32_t ea);   /* ppu_loader.cpp */
/* (check) after a tick on main with the builds held back: did it change something a waiting build reads? */
static void pw_blame(uint32_t code, uint32_t item, uint32_t put0)
{
    static uint32_t said;
    if (s_pw_go || said > 24) return;
    for (uint32_t g = s_pw_get; g != put0; g++) {
        pw_item* it = &s_pwq[g % PW_N];
        for (uint32_t k = 0; k < it->nn; k++) for (uint32_t o = 0; o < PW_NODE; o += 4) if (memcmp(it->img[k] + o, vm_base + pw_at(it->node[k], o), 4)) {
            if (said++ < 24) fprintf(stderr, "[pw] BLAME tick %06X of item %08X (entity vt %08X) changed node %u %08X +%X of component %08X (its own %08X), waiting %u\n", code, item, R32(item), k, it->node[k], o,
                                     it->comp, R32(item - 0xA0u + 0x160u), put0 - s_pw_get);
            memcpy(it->img[k] + o, vm_base + pw_at(it->node[k], o), 4);
            static int armed; if (s_pw_chk == 2 && !armed) { armed = 1; fprintf(stderr, "[pw] watching %08X\n", it->node[k] + o); ppu_guard_page(it->node[k] + o); } }
    }
}
static inline int pw_mine(ppu_context* c) { return s_pw_on && c == s_pw_main; }
static inline int pw_on_pose(void) { return g_active_ctx == &s_pwctx; }
/* PS3_D1_PW_STAT=1 (diagnostic, works with PS3_D1_PW=0 too): does the pose allocator run out, does a build give up? */
static int s_pw_stat; static uint64_t s_al_n[16], s_al_0[16], s_al_b[16], s_bl_n, s_bl_err; static uint32_t s_bl_code[8], s_al_big[16], s_qmax;
static void pw_built(uint32_t r)
{
    __atomic_add_fetch(&s_bl_n, 1, __ATOMIC_RELAXED); if (!r) return;
    __atomic_add_fetch(&s_bl_err, 1, __ATOMIC_RELAXED);
    for (int i = 0; i < 8; i++) if (!s_bl_code[i] || s_bl_code[i] == r) { s_bl_code[i] = r; break; }
}
/* The blend tree 0x026970 makes on main is ONE block of the pose allocator (class 9) that grows in place, node by node, into the free
 * space right behind it (0x3FE770). Whatever pc-pose took from that space meanwhile stopped the growth for good: 0x026970 gave up and
 * 0x0282C8 put the character into the still pose -- the frozen / wrongly walking people of 27/12 (29/12: 219,571 of 1,315,072 node requests
 * refused on the street, none without pc-pose). So pc-pose leaves the allocator alone while a tree is open: from main's class 7 allocation
 * (0x4013C0, begin) to its release (0x4012C8, end).
 *   PS3_D1_PW_TREE=0    without it (to compare) */
static int s_pw_tree = 1; static volatile uint32_t s_tree; static uint64_t s_tw_n, s_tw_ns, s_tree_esc;
static void pw_al_lock(void)          /* pc-pose or main, on the outermost allocator call */
{
    if (pw_on_pose()) {
        uint64_t t0 = 0;
        for (;;) {
            pw_lock(&s_pw_al);
            if (!s_tree) break;
            pw_unlock(&s_pw_al); if (!t0) t0 = tsc();
            while (__atomic_load_n(&s_tree, __ATOMIC_ACQUIRE)) PW_PAUSE();
        }
        if (t0) { s_tw_n++; s_tw_ns += tsc() - t0; }
    } else pw_lock(&s_pw_al);
    t_pw_al = 1;
}
static inline void pw_al_unlock(void) { t_pw_al = 0; pw_unlock(&s_pw_al); }
static void pw_tree_drop(void) { if (s_tree) { s_tree_esc++; __atomic_store_n(&s_tree, 0, __ATOMIC_RELEASE); } }   /* main is about to wait for pc-pose (never seen with a tree open) */
/* 0x3FF4E8(allocator, size, alignment, class) */
static void hook_pose_get(ppu_context* c, ppu_hook_body body)
{
    const uint32_t n = (uint32_t)c->gpr[4], k = (uint32_t)c->gpr[6] < 15u ? (uint32_t)c->gpr[6] : 15u;
    const int own = !s_pw_on || t_pw_al, mine = !own && s_pw_tree && c == s_pw_main;
    if (!own) pw_al_lock();
    ppu_hook_call(c, body);
    if (mine && k == 7u && (uint32_t)c->gpr[3]) __atomic_store_n(&s_tree, 1, __ATOMIC_RELEASE);
    if (__builtin_expect(s_pw_stat, 0)) { s_al_n[k]++; s_al_b[k] += n; if (n > s_al_big[k]) s_al_big[k] = n; if (!(uint32_t)c->gpr[3]) s_al_0[k]++; }
    if (!own) pw_al_unlock();
}
/* 0x3FED18(allocator, block, class) */
static void hook_pose_put(ppu_context* c, ppu_hook_body body)
{
    const uint32_t k = (uint32_t)c->gpr[5]; const int own = !s_pw_on || t_pw_al, mine = !own && c == s_pw_main;
    if (!own) pw_al_lock();
    ppu_hook_call(c, body);
    if (mine && k == 7u) __atomic_store_n(&s_tree, 0, __ATOMIC_RELEASE);
    if (!own) pw_al_unlock();
}
static void pw_stat_line(void)
{
    fprintf(stderr, "[pw-stat] PW=%d builds %llu, gave up %llu (codes", s_pw, (unsigned long long)s_bl_n, (unsigned long long)s_bl_err);
    for (int i = 0; i < 8 && s_bl_code[i]; i++) fprintf(stderr, " %08X", s_bl_code[i]);
    fprintf(stderr, "), queue max %u | allocator class:calls/refused/largest", s_qmax);
    for (int i = 0; i < 16; i++) if (s_al_n[i]) fprintf(stderr, " %d:%llu/%llu/%u", i, (unsigned long long)s_al_n[i], (unsigned long long)s_al_0[i], s_al_big[i]);
    fprintf(stderr, " | pc-pose waited for an open tree %llu times, %.1f us each; dropped %llu\n", (unsigned long long)s_tw_n, s_tw_n ? (double)s_tw_ns * s_tsc_ns / 1e3 / (double)s_tw_n : 0.0, (unsigned long long)s_tree_esc);
}
static void pw_run(pw_item* it)
{
    const uint64_t t0 = tsc(); ppu_context* c = &s_pwctx;
    const uint64_t tid = c->thread_id;
    memcpy(c, &it->c, sizeof *c); c->thread_id = tid; c->reserve_addr = 0x100000000ull;
    const uint32_t sp = s_pw_top - PW_FRAME - 0x100u;
    memcpy(vm_base + sp, it->frame, PW_FRAME);
    for (uint32_t o = 0x70u; o < 0xB0u; o += 4) { const uint32_t v = R32(sp + o); if (v - it->sp < PW_FRAME) *(dl_u32u*)(vm_base + sp + o) = __builtin_bswap32(v - it->sp + sp); }
#ifdef DL_HAVE_TSC
    _mm_setcsr(s_pw_csr);
#endif
    g_active_ctx = c;
    c->gpr[1] = sp; c->gpr[2] = TOC; c->gpr[4] = c->gpr[4] - it->sp + sp; c->lr = 0x00028544u;
    ppu_hook_call(c, s_pw_build);
    if (s_pw_stat) pw_built((uint32_t)c->gpr[3]);
    pw_lock(&s_pw_jm);
    c->gpr[1] = sp; c->gpr[2] = TOC; c->gpr[3] = it->handle; c->gpr[4] = 1; c->lr = 0x00028554u;
    ppu_hook_call(c, s_pw_submit);
    pw_unlock(&s_pw_jm);
    s_pw_n++; s_pw_ns += tsc() - t0;
}
static void pw_loop(void)
{
    ps3_host_name_self("pc-pose");
    for (;;) {
        const uint32_t g = s_pw_get;
        if (__atomic_load_n(&s_pw_put, __ATOMIC_ACQUIRE) != g && (!s_pw_chk || __atomic_load_n(&s_pw_go, __ATOMIC_ACQUIRE))) {
            if (s_pw_chk) {   /* what changed since the last look is main's doing; what this build itself changes is taken over into the copies */
                const uint32_t put = __atomic_load_n(&s_pw_put, __ATOMIC_ACQUIRE);
                for (uint32_t k = g; k != put; k++) pw_compare(&s_pwq[k % PW_N]);
                pw_run(&s_pwq[g % PW_N]);
                for (uint32_t k = g + 1; k != put; k++) pw_snapshot(&s_pwq[k % PW_N]);
                if (g + 1 == __atomic_load_n(&s_pw_put, __ATOMIC_ACQUIRE)) __atomic_store_n(&s_pw_go, 0, __ATOMIC_RELEASE);
            } else pw_run(&s_pwq[g % PW_N]);
            __atomic_store_n(&s_pw_get, g + 1, __ATOMIC_RELEASE);
            continue;
        }
        if (__atomic_load_n(&s_pw_on, __ATOMIC_ACQUIRE)) { PW_PAUSE(); continue; }     /* main is in the tick loop: stay awake */
        __atomic_store_n(&s_pw_sleeping, 1, __ATOMIC_SEQ_CST);
        if (!__atomic_load_n(&s_pw_on, __ATOMIC_SEQ_CST)) pw_sleep();
        __atomic_store_n(&s_pw_sleeping, 0, __ATOMIC_SEQ_CST);
    }
}
#ifdef _WIN32
static DWORD WINAPI pw_main(LPVOID a) { (void)a; ULONG g = 256 * 1024; SetThreadStackGuarantee(&g); pw_loop(); return 0; }
#else
static void* pw_main(void* a) { (void)a; pw_loop(); return NULL; }
#endif
static void pw_enter(ppu_context* c)
{
    if (!s_pwq) {
        s_pwq = calloc(PW_N, sizeof *s_pwq); if (!s_pwq) { s_pw = 0; return; }
        memcpy(&s_pwctx, c, sizeof s_pwctx); s_pwctx.thread_id = 0x7FFF0F11ull; s_pwctx.reserve_addr = 0x100000000ull;
        s_pw_top = (sys_ppu_thread_alloc_stack(0x40000u) - 0x100u) & ~0x7Fu;
        ppu_resv_register(&s_pwctx);
#ifdef DL_HAVE_TSC
        s_pw_csr = _mm_getcsr();
#endif
#ifdef _WIN32
        s_pw_ev = CreateEventA(NULL, FALSE, FALSE, NULL);
        HANDLE h = CreateThread(NULL, 1u << 20, pw_main, NULL, 0, NULL); if (h) { SetThreadPriority(h, THREAD_PRIORITY_ABOVE_NORMAL); CloseHandle(h); } else { s_pw = 0; return; }
#else
        pthread_t t; if (pthread_create(&t, NULL, pw_main, NULL) != 0) { s_pw = 0; return; } pthread_detach(t);
#endif
        for (uint32_t k = 0; k < 2; k++) {   /* the pose allocators' tables: every entry that changes them has to be locked (hook_pose_alloc) */
            const uint32_t o = R32(R32(R32(TOC - 0x7954u) - (k ? 0x8000u : 0x7FFCu))), vt = o ? R32(o) : 0;
            fprintf(stderr, "[dlogic1] pose allocator %u %08X table %08X:", k, o, vt); for (uint32_t i = 0; vt && i < 10; i++) { const uint32_t d = R32(vt + 4 * i); fprintf(stderr, " %08X", d >= 0x10000u && d < 0x30000000u ? R32(d) : d); } fputc('\n', stderr);
        }
        fprintf(stderr, "[dlogic1] pose builds on pc-pose%s (stack %08X)\n", s_pw_chk ? " (check)" : "", s_pw_top);
    }
    s_pw_main = c; __atomic_store_n(&s_pw_go, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&s_pw_on, 1, __ATOMIC_SEQ_CST);
    if (__atomic_load_n(&s_pw_sleeping, __ATOMIC_SEQ_CST)) pw_wake();
}
/* The entity's tick calls 0x23B00(component) right after the request: it looks at the animation nodes AS THE BUILD LEFT THEM and says
 * whether the component goes on animating (component +0x628: 2 = yes, else one less; 0x0282C8 builds a pose only at 2). Under a waiting
 * build it saw the nodes of before: 1 instead of 2, and the character fell into the still pose, froze, jumped (28/12, the owner saw it;
 * the check above looks for main's writes, not for what it reads too early). So the answer is made again on main when the queue is empty,
 * before the first "is it done" of the tick is answered: no entity has gone on from its request by then.
 *   PS3_D1_PW_FIX=0     without it (to compare) */
#define PW_FIXN 512u
static uint32_t s_pw_fix[PW_FIXN], s_pw_fixn; static int s_pw_fixon = 1;
static uint64_t s_pw_fix_n, s_pw_fix_2, s_pw_fix_1;
static void pw_refix(void)
{
    const uint32_t g = R32(TOC - 0x7F98u), tab = R32(g - 0x8000u), zero = R32(g - 0x7FFCu);
    float fz; memcpy(&fz, &zero, 4);
    for (uint32_t i = 0; i < s_pw_fixn; i++) {
        const uint32_t m = s_pw_fix[i], a = R32(m + 0x610u), st = R32(m + 0x628u);
        const int32_t lim = (int32_t)R32(tab + (a && vm_base[a + 0x1Cu] ? 0x24u : 4u));
        int go = 0; uint32_t k = 0;
        for (uint32_t n = R32(m + 0x618u); n && k < 4096u && !go; n = R32(n + 8), k++) {
            if (!(vm_base[n + 0x10u] & 0x20u) && RF(n + 0x38u) != fz) go = 1;
            else if ((int32_t)R32(n + 0x1Cu) >= lim) go = 1;
        }
        s_pw_fix_n++;
        if (go && st == 1u) { s_pw_fix_2++; if (s_pw_fixon) W32(m + 0x628u, 2u); }
        else if (!go && st == 2u) s_pw_fix_1++;      /* one build more than the game's, or somebody else asked for it: left */
    }
    s_pw_fixn = 0;
}
static void pw_leave(void)
{
    if (!s_pw_on) return;
    pw_tree_drop();
    if (__atomic_load_n(&s_pw_get, __ATOMIC_ACQUIRE) != s_pw_put) {
        const uint64_t t0 = tsc();
        while (__atomic_load_n(&s_pw_get, __ATOMIC_ACQUIRE) != s_pw_put) { __atomic_store_n(&s_pw_go, 1, __ATOMIC_RELEASE); PW_PAUSE(); }
        s_pw_drain_ns += tsc() - t0;
    }
    if (s_pw_fixn) pw_refix();
    __atomic_store_n(&s_pw_on, 0, __ATOMIC_SEQ_CST);
}
/* 0x3F6FB8 from 0x028540 on main in the tick loop: kept, with the caller's frame */
static void hook_pose_build(ppu_context* c, ppu_hook_body body)
{
    if (!pw_mine(c) || (uint32_t)c->lr != 0x00028544u) { ppu_hook_call(c, body); if (s_pw_stat) pw_built((uint32_t)c->gpr[3]); return; }
    pw_tree_drop();
    if (s_pw_stat) { const uint32_t q = s_pw_put - __atomic_load_n(&s_pw_get, __ATOMIC_ACQUIRE) + 1u; if (q > s_qmax) s_qmax = q; }
    while (s_pw_put - __atomic_load_n(&s_pw_get, __ATOMIC_ACQUIRE) >= PW_N) { __atomic_store_n(&s_pw_go, 1, __ATOMIC_RELEASE); PW_PAUSE(); }
    pw_item* it = &s_pwq[s_pw_put % PW_N];
    memcpy(&it->c, c, sizeof it->c); it->sp = (uint32_t)c->gpr[1]; it->handle = (uint32_t)c->gpr[3]; it->comp = it->handle - 0x684u;
    memcpy(it->frame, vm_base + it->sp, PW_FRAME);
    if (s_pw_chk) pw_snapshot(it);
    if (s_pw_fixn == PW_FIXN) {   /* (never seen) */
        while (__atomic_load_n(&s_pw_get, __ATOMIC_ACQUIRE) != s_pw_put) { __atomic_store_n(&s_pw_go, 1, __ATOMIC_RELEASE); PW_PAUSE(); }
        pw_refix();
    }
    s_pw_fix[s_pw_fixn++] = it->comp;
    s_pw_build = body; s_pw_stash = 1;
    c->gpr[3] = 0;
}
static void hook_pose_submit(ppu_context* c, ppu_hook_body body)
{
    if (!pw_mine(c) || !s_pw_stash) { ppu_hook_call(c, body); return; }
    s_pw_submit = body; s_pw_stash = 0;
    __atomic_store_n(&s_pw_put, s_pw_put + 1, __ATOMIC_RELEASE);
}
/* 0x4015D8(handle) -> is its job done? */
static void hook_pose_poll(ppu_context* c, ppu_hook_body body)
{
    if (!pw_mine(c)) { ppu_hook_call(c, body); return; }
    /* no entity is finished while a build is waiting or running: finishing runs its nodes' own code, which a build may be reading */
    if (__atomic_load_n(&s_pw_get, __ATOMIC_ACQUIRE) != s_pw_put) { c->gpr[3] = 0; return; }
    if (s_pw_fixn) pw_refix();
    if (!pw_try(&s_pw_jm)) { c->gpr[3] = 0; return; }
    ppu_hook_call(c, body);
    pw_unlock(&s_pw_jm);
}
/* 0x2CFF0(node, ..): an entity's tick gives a target to a node of ANOTHER entity's animation (what it holds: hands on it). The game had
 * built the other's pose by then if its request came first, and the build reads the node's flag: so the builds up to that one first */
static volatile uint64_t s_pw_tg_n, s_pw_tg_ns;
static void hook_node_target(ppu_context* c, ppu_hook_body body)
{
    if (pw_mine(c) && __atomic_load_n(&s_pw_get, __ATOMIC_ACQUIRE) != s_pw_put) {
        pw_tree_drop();
        const uint32_t node = (uint32_t)c->gpr[3];
        for (uint32_t k = s_pw_put; k != __atomic_load_n(&s_pw_get, __ATOMIC_ACQUIRE); k--) {
            uint32_t n = R32(s_pwq[(k - 1) % PW_N].comp + 0x618u), i = 0;
            for (; n && i < 256 && n != node; i++) n = R32(n + 8);
            if (n && n == node) {
                const uint64_t t0 = tsc();
                while ((int32_t)(__atomic_load_n(&s_pw_get, __ATOMIC_ACQUIRE) - k) < 0) { if (s_pw_chk) __atomic_store_n(&s_pw_go, 1, __ATOMIC_RELEASE); PW_PAUSE(); }
                s_pw_tg_n++; s_pw_tg_ns += tsc() - t0;
                break;
            }
        }
        if (s_pw_chk) __atomic_store_n(&s_pw_go, 0, __ATOMIC_RELEASE);
    }
    ppu_hook_call(c, body);
}
static void hook_pose_alloc(ppu_context* c, ppu_hook_body body)
{
    if (!s_pw_on || t_pw_al) { ppu_hook_call(c, body); return; }
    pw_al_lock();
    ppu_hook_call(c, body);
    pw_al_unlock();
}

/* phase 1 + 2 of one list (the code from 0x2870F4 to 0x287604), exactly as the game does it in its
 * frame at sp (the same scratch arrays, the same header words, the same calls) */
static void tick_list(ppu_context* c, uint32_t L, int32_t n, uint32_t sp)
{
    const uint32_t alloc0 = R32(R32(TOC - 0x7C08u) - 0x8000u);
    c->gpr[3] = alloc0; gcall(c, F_362588(), 0x0028713Cu);           /* push */
    const uint32_t al = alloc0;
    const uint32_t n4 = (uint32_t)n << 2;
    /* v61: the parent's new position per output slot ("order") */
    W32(sp + 0x10C, 0); W32(sp + 0x7C, 0); W32(sp + 0x80, 0); W32(sp + 0x108, 1); W32(sp + 0x84, 5);
    W32(sp + 0x88, (uint32_t)n); W32(sp + 0x110, al); W32(sp + 0x118, 16); W32(sp + 0x114, n4);
    W64(sp + 0x28, TOC);
    c->gpr[3] = al; c->gpr[4] = sp + 0x114; gvcall(c, R32(R32(al)), 0x00287194u);
    W32(sp + 0x7C, (uint32_t)c->gpr[3]);
    c->gpr[3] = alloc0; gcall(c, F_362588(), 0x002871A4u);           /* push */
    /* v73: each entity's new position ("pos"), -1 = not placed */
    W32(sp + 0xCC, 1); W32(sp + 0xD0, 0); W32(sp + 0xAC, 0); W32(sp + 0xB0, 0); W32(sp + 0xB4, 5);
    W32(sp + 0xB8, (uint32_t)n); W32(sp + 0xD4, al); W32(sp + 0xDC, 16); W32(sp + 0xD8, n4);
    c->gpr[3] = al; c->gpr[4] = sp + 0xD8; gvcall(c, R32(R32(al)), 0x002871F4u);
    W32(sp + 0xAC, (uint32_t)c->gpr[3]);
    W32(sp + 0x78, 0xFFFFFFFFu);
    if (n > 0) {   /* 0x4BCB70(&v73, n, &-1) */
        const uint32_t p = R32(sp + 0xAC), cnt = R32(sp + 0xB0), v = R32(sp + 0x78);
        for (int32_t k = 0; k < n; k++) W32(p + 4 * (cnt + (uint32_t)k), v);
        W32(sp + 0xB0, cnt + (uint32_t)n);
    }
    /* v69: the output list */
    W32(sp + 0xF4, 1); W32(sp + 0xF8, 0); W32(sp + 0x9C, 0); W32(sp + 0xA0, 0); W32(sp + 0x100, n4);
    W32(sp + 0xA4, 5); W32(sp + 0xA8, (uint32_t)n); W32(sp + 0xFC, al); W32(sp + 0x104, 16);
    c->gpr[3] = al; c->gpr[4] = sp + 0x100; gvcall(c, R32(R32(al)), 0x00287264u);
    W32(sp + 0x9C, (uint32_t)c->gpr[3]);
    /* v65: the DFS stack (32 entries; the game never grows it) */
    W32(sp + 0x98, 0x20); W32(sp + 0xE4, 0); W32(sp + 0xE0, 1); W32(sp + 0x8C, 0); W32(sp + 0x94, 5);
    W32(sp + 0xF0, 16); W32(sp + 0xEC, 0x80); W32(sp + 0x90, 0); W32(sp + 0xE8, al);
    c->gpr[3] = al; c->gpr[4] = sp + 0xEC; gvcall(c, R32(R32(al)), 0x002872C4u);
    W32(sp + 0x8C, (uint32_t)c->gpr[3]);

    const uint64_t t1 = tsc();
    if (n > 0) {
        const uint32_t P = R32(sp + 0xAC), O = R32(sp + 0x7C), U = R32(sp + 0x9C), Sk = R32(sp + 0x8C);
        /* the frame words the loop keeps in memory: 0x74 i, 0x80 order count, 0x90 stack count, 0xA0 out count */
        uint32_t i_ = R32(sp + 0x74), oc = R32(sp + 0x80), sc = R32(sp + 0x90), uc = R32(sp + 0xA0);
        int32_t r23 = 0;
        for (;;) {
            const uint32_t items = R32(L + 4);
            const uint32_t item = R32(items + 4 * (uint32_t)r23);
            if (item == 0 || (int32_t)R32(P + 4 * (uint32_t)r23) >= 0) {
                r23++;
                if (n == r23) break;
                continue;
            }
            int32_t v21 = -1;
            i_ = (uint32_t)r23;
            uint32_t cur = item;
            for (;;) {
                const uint32_t parent = get_parent(c, cur);
                if (parent == 0) break;
                const uint32_t pidx = R32(parent + 4);
                v21 = (int32_t)R32(P + 4 * pidx);
                if (v21 >= 0) break;
                /* 0x46E048: i already on the stack? (a cycle) */
                int found = -1;
                for (uint32_t k = 0; k < sc; k++) if (R32(Sk + 4 * k) == i_) { found = (int)k; break; }
                if (found >= 0) {
                    const uint32_t top = R32(Sk + 4 * sc - 4);
                    sc = sc - 1;
                    i_ = top;
                    v21 = (int32_t)R32(P + 4 * R32(Sk + 4 * sc - 4));
                    S.chk_anom++;
                    first_warn("TICK: a parent cycle in an entity list", L, i_);
                    break;
                }
                if (sc >= 32) first_warn("TICK: parent chain deeper than the game's 32-entry stack", L, sc);
                W32(Sk + 4 * sc, i_);
                sc++;
                i_ = pidx;
                cur = parent;
            }
            if (sc != 0) {
                const uint32_t its = R32(L + 4);
                do {
                    W32(P + 4 * i_, oc);
                    W32(O + 4 * oc, (uint32_t)v21);
                    v21 = (int32_t)oc;
                    oc++;
                    const uint32_t top = R32(Sk + 4 * sc - 4);
                    const uint32_t val = R32(its + 4 * i_);
                    sc--;
                    W32(U + 4 * uc, val);
                    uc++;
                    i_ = top;
                } while (sc != 0);
            }
            {
                const uint32_t its = R32(L + 4);
                r23++;
                W32(P + 4 * i_, oc);
                W32(O + 4 * oc, (uint32_t)v21);
                oc++;
                W32(U + 4 * uc, R32(its + 4 * i_));
                uc++;
            }
            if (n == r23) break;
        }
        W32(sp + 0x74, i_); W32(sp + 0x80, oc); W32(sp + 0x90, sc); W32(sp + 0xA0, uc);
    }
    c->gpr[3] = L + 4; c->gpr[4] = sp + 0x9C; gcall(c, F_4BCBB8(), 0x00287424u);   /* the list = the output */
    {   /* each entity's +4 = its index (only stores that change something) */
        const uint32_t p = R32(L + 4);
        for (uint32_t k = 0; (int32_t)R32(L + 8) > (int32_t)k; k++) {
            const uint32_t it = R32(p + 4 * k);
            if (R32(it + 4) != k) W32(it + 4, k);
        }
    }
    S.t_order += tsc() - t1;
    c->gpr[3] = sp + 0x8C; gcall(c, F_4A0FA0(), 0x0028748Cu);
    c->gpr[3] = sp + 0x9C; gcall(c, F_4BCC58(), 0x00287498u);
    c->gpr[3] = sp + 0xAC; gcall(c, F_4A0FA0(), 0x002874A4u);
    c->gpr[3] = alloc0; gcall(c, F_362820(), 0x002874B0u);           /* pop */

    /* phase 2: the ticks */
    const int32_t n2 = (int32_t)R32(L + 8);
    W32(sp + 0x11C, 1); W32(sp + 0xC4, 5); W32(sp + 0x120, 0); W32(sp + 0x124, al); W32(sp + 0x12C, 16);
    W32(sp + 0xBC, 0); W32(sp + 0xC0, 0); W32(sp + 0xC8, (uint32_t)n2); W32(sp + 0x128, (uint32_t)n2);
    c->gpr[3] = al; c->gpr[4] = sp + 0x128; gvcall(c, R32(R32(al)), 0x00287514u);
    W32(sp + 0xBC, (uint32_t)c->gpr[3]);
    W8(sp + 0x70, 0);
    if (n2 > 0) {   /* 0x4A1068(&v74, n2, &0) */
        const uint32_t cnt = R32(sp + 0xC0), p = R32(sp + 0xBC), v = R8(sp + 0x70);
        for (int32_t k = 0; k < n2; k++) W8(p + cnt + (uint32_t)k, v);
        W32(sp + 0xC0, cnt + (uint32_t)n2);
    }
    const uint64_t t2 = tsc();
    uint64_t tcalls = 0;
    if (n2 > 0) {
        const uint32_t F = R32(sp + 0xBC), O = R32(sp + 0x7C);
        int32_t lo = 0x7FFFFFFF, hi = -1, k = 0, end = n2;
        uint32_t done_pass = 0, npass = 0;
        uint64_t tpass = t2;
        S.passes++;
        for (;;) {
            if (R8(F + (uint32_t)k) != 0) { k++; goto chk; }
            {
                const int32_t p = (int32_t)R32(O + 4 * (uint32_t)k);
                const uint32_t item = R32(R32(L + 4) + 4 * (uint32_t)k);
                if (p >= 0 && R8(F + (uint32_t)p) == 0) goto postpone;
                const uint32_t desc = R32(R32(item) + 8);
                const uint64_t tc = s_timing ? tsc() : 0;
                if (!(s_pose && R32(desc) == POSE_FN && pose_reuse(c, item))) {
                    c->gpr[3] = item;
                    const uint32_t put0 = s_pw_put;
                    gvcall(c, desc, 0x0028771Cu);
                    if (__builtin_expect(s_pw_chk && s_pw_on, 0)) pw_blame(R32(desc), item, put0);
                }
                const uint64_t dtc = s_timing ? tsc() - tc : 0;
                tcalls += dtc;
                const int32_t res = (int32_t)(uint32_t)c->gpr[3];
                S.ticks++;
                if (s_stats_s > 0) th_note(R32(desc), res != DONE, dtc);
                if (res == DONE) { W8(F + (uint32_t)k, DONE); k++; done_pass++; goto chk; }
                S.notdone++;
                if (lo > k) lo = k;
            }
        postpone:
            { const int32_t k1 = k + 1; if (!(hi > k1)) hi = k1; k = k1; }
        chk:
            if (end > k) continue;
            {   /* a pass ends: one in which nothing finished is waiting (for the anim jobs) */
                if (npass != 0 && done_pass == 0) S.idle_passes++;
                if (s_timing) {
                    const uint64_t tn = tsc();
                    if (npass != 0 && done_pass == 0) S.t_idle += tn - tpass;
                    tpass = tn;
                }
                if (s_pw_on && done_pass == 0) __atomic_store_n(&s_pw_go, 1, __ATOMIC_RELEASE);
                if (s_help && done_pass == 0) {   /* the anim job manager (0x4015D8): its list handle is its first member */
                    if (wws_runner1_idle_help(R32(R32(R32(TOC - 0x7950u) - 0x7FF8u)))) s_help_n++;
#ifdef DL_HAVE_TSC
                    else for (int q = 0; q < 8; q++) _mm_pause();
#endif
                }
                done_pass = 0; npass++;
            }
            if (!(lo < hi)) break;
            k = lo; end = hi; lo = 0x7FFFFFFF; hi = -1;
            S.passes++;
        }
    }
    S.t_loop += tsc() - t2;
    S.t_calls += tcalls;
    S.items += (uint32_t)(n2 > 0 ? n2 : 0);
    c->gpr[3] = sp + 0xBC; gcall(c, F_4A0FA0(), 0x002875ECu);
    c->gpr[3] = sp + 0x7C; gcall(c, F_4A0FA0(), 0x002875F8u);
    c->gpr[3] = alloc0; gcall(c, F_362820(), 0x00287604u);           /* pop */
}

static void tick_native(ppu_context* c)
{
    s_pose_frame++;
    if (s_pose == 1) pose_camera();
    const uint64_t t0 = tsc();
    const uint32_t a1 = (uint32_t)c->gpr[3], w = a1 + 48036u, g = R32(TOC - 0x7C08u);
    const int flag = (c->gpr[4] & 0xFF) != 0;
    const uint64_t r1 = c->gpr[1], lr = c->lr;
    const uint32_t sp = (uint32_t)r1 - 0x1C0u;
    /* the game's frame: back chain, callee-saved registers, CR and LR in the caller's slots */
    W64(sp, r1);
    for (int r = 14; r <= 31; r++) W64(sp + 0x130 + 8 * (uint32_t)(r - 14), c->gpr[r]);
    W32((uint32_t)r1 + 8, c->cr);
    W64((uint32_t)r1 + 0x10, lr);
    c->gpr[1] = sp;
    c->gpr[3] = R32(g - 0x7FE4u); gcall(c, F_BF150(), 0x002870D0u);
    gcall(c, F_401698(), 0x002870D8u);
    if (flag) {
        c->gpr[3] = w;  gcall(c, F_20AB18(), 0x00287834u);
        c->gpr[3] = a1; gcall(c, F_6C9A0(), 0x00287840u);
        c->gpr[3] = R32(g - 0x7FE0u); gcall(c, F_181498(), 0x0028784Cu);
    }
    for (uint32_t i = flag ? 0 : 1; i <= 1; i++) {
        const uint32_t L = a1 + LISTS + 20 * i;
        const int32_t n = (int32_t)R32(L + 8);
        if (n != 0) {
            if (s_pw) pw_enter(c);
            tick_list(c, L, n, sp);
            pw_leave();
        }
    }
    gcall(c, F_401660(), 0x00287614u);
    gcall(c, F_401628(), 0x0028761Cu);
    c->gpr[3] = a1; gcall(c, F_6C9A0(), 0x00287628u);
    if (flag) {
        c->gpr[3] = w; c->gpr[4] = 1; gcall(c, F_209DD8(), 0x0028764Cu);
        c->gpr[3] = w;  gcall(c, F_20AB18(), 0x00287658u);
        c->gpr[3] = a1; gcall(c, F_6C9A0(), 0x00287664u);
        c->gpr[3] = w; c->gpr[4] = 6; gcall(c, F_209DD8(), 0x00287674u);
        c->gpr[3] = a1 + 65536u - 17176u; gcall(c, F_B3688(), 0x00287688u);
        c->gpr[3] = a1 + 65536u - 17088u; gcall(c, F_264DD8(), 0x00287694u);
    }
    c->gpr[1] = r1;
    c->gpr[2] = TOC;
    c->lr = lr;
    S.t_total += tsc() - t0;
}

void inf1_mloop_tick(ppu_context* c);   /* inf1_mloop.c */
static void hook_tick(ppu_context* c, ppu_hook_body body)
{
    inf1_mloop_tick(c);
    S.frames++;
    if (__builtin_expect(s_delay_us > 0, 0)) {   /* PS3_D1_DELAY_US=<n>: a measurement: main made n us slower per frame (is it what limits the frame rate?) */
        if (s_tsc_ns <= 0.0) tsc_calibrate();
        const uint64_t t0 = tsc(), d = (uint64_t)((double)s_delay_us * 1000.0 / s_tsc_ns);
        while (tsc() - t0 < d) PW_PAUSE();
    }
    if (s_tick && !s_chk) {
        const uint64_t ft0 = PS3_FT_ON() ? ps3_ft_now() : 0;
        tick_native(c);
        if (ft0) ps3_ft_span(26, 100u, 0, 0, ft0, ps3_ft_now());   /* PS3_FTRACE: the world tick */
        return;
    }
    const uint64_t t0 = tsc();
    ppu_hook_call(c, body);
    S.t_total += tsc() - t0;
}

/* ---- TICK check: the game's phase-1 arrays at its array_copy_resize(L+4, &out) call vs a native
 * (independent, host-array) parent-before-child order of the same list ---- */
static void hook_copy_resize(ppu_context* c, ppu_hook_body body)
{
    if ((uint32_t)c->lr != COPY_LR) { ppu_hook_call(c, body); return; }
    const uint32_t L = (uint32_t)c->gpr[3] - 4, uh = (uint32_t)c->gpr[4], sp = (uint32_t)c->gpr[1];
    static ppu_context saved;          /* the getParent calls below use the registers: the call's own back after */
    memcpy(&saved, c, sizeof saved);
    const int32_t n = (int32_t)R32(L + 8);
    const uint32_t items = R32(L + 4);
    S.chk_lists++;
    if (n > 0 && n < 65536) {
        int32_t* pos = (int32_t*)malloc(sizeof(int32_t) * (size_t)n * 3 + 8);
        int32_t* ord = pos + n; uint32_t* out = (uint32_t*)(ord + n);
        int32_t* stk = (int32_t*)malloc(sizeof(int32_t) * (size_t)n + 8);
        for (int32_t k = 0; k < n; k++) pos[k] = -1;
        int32_t oc = 0, anomaly = 0;
        for (int32_t i = 0; i < n && !anomaly; i++) {
            const uint32_t it = R32(items + 4 * (uint32_t)i);
            if (!it || pos[i] >= 0) continue;
            /* walk up to a placed ancestor or a root */
            int32_t sn = 0, cur = i, par = -1;
            uint32_t o = it;
            for (;;) {
                const uint32_t p = get_parent(c, o);
                if (!p) break;
                const uint32_t pi = R32(p + 4);
                if (pi >= (uint32_t)n) { anomaly = 1; break; }
                if (pos[pi] >= 0) { par = pos[pi]; break; }
                for (int32_t q = 0; q < sn; q++) if (stk[q] == cur) anomaly = 1;
                if (anomaly || sn >= n) { anomaly = 1; break; }
                stk[sn++] = cur;
                cur = (int32_t)pi; o = p;
            }
            if (anomaly) break;
            /* emit from the top ancestor down */
            pos[cur] = oc; ord[oc] = par; out[oc] = R32(items + 4 * (uint32_t)cur); par = oc; oc++;
            while (sn > 0) { const int32_t x = stk[--sn]; pos[x] = oc; ord[oc] = par; out[oc] = R32(items + 4 * (uint32_t)x); par = oc; oc++; }
        }
        if (anomaly) {
            S.chk_anom++;
            first_warn("TICK check: list with an out-of-range parent index or a cycle (not compared)", L, (uint32_t)n);
        } else {
            const uint32_t gu = R32(uh), guc = R32(uh + 4), go = R32(sp + 0x7C), gp = R32(sp + 0xAC);
            int bad = (int32_t)guc != oc;
            int at = -1;
            for (int32_t k = 0; k < oc && !bad; k++)
                if (R32(gu + 4 * (uint32_t)k) != out[k] || (int32_t)R32(go + 4 * (uint32_t)k) != ord[k]) { bad = 1; at = k; }
            for (int32_t k = 0; k < n && !bad; k++)
                if ((int32_t)R32(gp + 4 * (uint32_t)k) != pos[k]) { bad = 1; at = 100000 + k; }
            if (bad) {
                S.chk_bad++;
                if (s_bad_logged++ < 20)
                    fprintf(stderr, "[dlogic1] TICK MISMATCH list 0x%08X n %d: game out %u native %d, first difference at %d\n",
                            L, n, guc, oc, at);
            }
        }
        free(stk); free(pos);
    }
    memcpy(c, &saved, sizeof saved);
    ppu_hook_call(c, body);
}

/* ---- the counters line ---- */
static void stats_loop(void)
{
    dstats last; memset(&last, 0, sizeof last);
    uint64_t last_help = 0;
    for (int nl = 1;; nl++) {
#ifdef _WIN32
        Sleep((DWORD)s_stats_s * 1000);
#else
        sleep((unsigned)s_stats_s);
#endif
        dstats now; memcpy(&now, (const void*)&S, sizeof now);
        const double f = (double)(now.frames - last.frames);
        if (f <= 0) { last = now; continue; }
#define PF(x) ((double)(now.x - last.x) / f)
#define US(x) ((double)(now.x - last.x) * s_tsc_ns / 1e3 / f)
        fprintf(stderr, "[dlogic1] %.0f calls/s, %s: per call %.0f items, %.1f passes (%.1f with nothing finished), %.0f ticks (%.0f not done), "
                        "getParent %.0f read / %.1f called | us: all %.1f, order %.1f, tick loop %.1f, in the game's ticks %.1f, idle passes %.1f"
                        " | %.1f jobs helped | check: %.1f lists, %llu bad, %llu anomalies\n",
                f / s_stats_s, s_chk ? "check" : s_tick ? "native" : "game", PF(items), PF(passes), PF(idle_passes), PF(ticks), PF(notdone),
                PF(gp_native), PF(gp_guest), US(t_total), US(t_order), US(t_loop), US(t_calls), US(t_idle), (double)(s_help_n - last_help) / f, PF(chk_lists),
                (unsigned long long)now.chk_bad, (unsigned long long)now.chk_anom);
#undef PF
#undef US
        if (nl % 3 == 0) {
            fprintf(stderr, "[dlogic1] ticks by function since start (calls/not done):");
            uint32_t used[12]; int m = 0;
            for (; m < 12; m++) {
                int best = -1;
                for (int k = 0; k < TH_SLOTS; k++) {
                    int skip = !s_th[k].code; for (int q = 0; q < m; q++) skip |= used[q] == s_th[k].code;
                    if (!skip && (best < 0 || s_th[k].not1 > s_th[best].not1 || (s_th[k].not1 == s_th[best].not1 && s_th[k].calls > s_th[best].calls))) best = k;
                }
                if (best < 0) break;
                used[m] = s_th[best].code;
                fprintf(stderr, " %06X %llu/%llu %.0fus/f", s_th[best].code, (unsigned long long)s_th[best].calls, (unsigned long long)s_th[best].not1,
                        (double)s_th[best].t * s_tsc_ns / 1000.0 / (double)(now.frames ? now.frames : 1));
            }
            fprintf(stderr, " | poses: %llu jobs, %llu reused", (unsigned long long)s_pose_run, (unsigned long long)s_pose_skip);
            const double fr = now.frames ? (double)now.frames : 1.0;
            if (s_pw) fprintf(stderr, " | pc-pose: %.1f builds, %.0f us, drain %.1f us, targets %.2f: %.1f us per frame; check %llu, %llu changed", (double)s_pw_n / fr, (double)s_pw_ns * s_tsc_ns / 1e3 / fr,
                              (double)s_pw_drain_ns * s_tsc_ns / 1e3 / fr, (double)s_pw_tg_n / fr, (double)s_pw_tg_ns * s_tsc_ns / 1e3 / fr, (unsigned long long)s_pw_chk_n, (unsigned long long)s_pw_chk_bad);
            if (s_pw) fprintf(stderr, " | go-on %llu: %llu read too early, %llu extra", (unsigned long long)s_pw_fix_n, (unsigned long long)s_pw_fix_2, (unsigned long long)s_pw_fix_1);
            fputc('\n', stderr);
            if (s_pw_stat) pw_stat_line();
        }
        last = now; last_help = s_help_n;
    }
}
#ifdef _WIN32
static DWORD WINAPI stats_main(LPVOID arg) { (void)arg; stats_loop(); return 0; }
#else
static void* stats_main(void* arg) { (void)arg; stats_loop(); return NULL; }
#endif

/* called from wws_runner_inf1.c's constructor */
void inf1_dlogic_install(void)
{
    s_chk = env_num("PS3_D1_CHECK", 0);
    s_tick = env_num("PS3_D1_TICK", 1);
    s_stats_s = env_num("PS3_D1_STATS", 0);
    s_help = env_num("PS3_D1_HELP", 1);
    s_pose = env_num("PS3_D1_POSE", 0);
    s_delay_us = env_num("PS3_D1_DELAY_US", 0);
    s_pose_log = env_num("PS3_D1_POSE_LOG", 0);
    s_timing = env_num("PS3_D1_TIMING", 0);
    if (s_tick || s_chk || s_stats_s > 0) ppu_hook_set(TICK_FN, hook_tick);
    if (s_chk) ppu_hook_set(COPY_FN, hook_copy_resize);
    s_pw = env_num("PS3_D1_PW", 0) && s_tick && !s_chk; s_pw_chk = env_num("PS3_D1_PW_CHECK", 0); s_pw_fixon = env_num("PS3_D1_PW_FIX", 1);
    s_pw_stat = env_num("PS3_D1_PW_STAT", 0); s_pw_tree = env_num("PS3_D1_PW_TREE", 1);
    if (s_pw || s_pw_stat) {
        ppu_hook_set(0x003F6FB8u, hook_pose_build); ppu_hook_set(0x00401570u, hook_pose_submit); ppu_hook_set(0x004015D8u, hook_pose_poll);
        ppu_hook_set(0x003FF4E8u, hook_pose_get); ppu_hook_set(0x003FFC10u, hook_pose_alloc); ppu_hook_set(0x003FED18u, hook_pose_put); ppu_hook_set(0x003FE3A0u, hook_pose_alloc); ppu_hook_set(0x0002CFF0u, hook_node_target);
    }
    fprintf(stderr, "[dlogic1] world tick: %s (PS3_D1_TICK=0: the game's)\n", s_chk ? "check" : s_tick ? "native" : "the game's");
    if (s_stats_s > 0) {
        tsc_calibrate();
#ifdef _WIN32
        CreateThread(NULL, 1u << 16, stats_main, NULL, 0, NULL);
#else
        pthread_t t;
        if (pthread_create(&t, NULL, stats_main, NULL) == 0) pthread_detach(t);
#endif
    }
}
