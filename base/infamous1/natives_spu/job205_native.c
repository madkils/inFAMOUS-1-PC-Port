/* inFamous 1: job 205 (jobmod_50f371dc382d_e3d90, image 205), the object-visibility command, natively.
 *
 * Job 205 interprets a command stream (dispatch 0x4D70, jump table 0x4D9C). Its hottest command, 0x5334
 * (and its twin 0x53B4), tests one object against the visibility tree:
 *   0x7AE0  decode(out=r3, cmd=r4): the object's quantized box (3 signed bytes of centre and 3 unsigned
 *           bytes of half-size, each group with its own shift) -> {min, max} at out
 *   0x7598  xform(out=r3, box=r4, M=r5): the box through the 4x4 matrix rows M[0..3] -> world {min, max}
 *   0x4778  visible(tree=r3, box=r4) -> r3 = 0/1: four frustum planes first (any plane with the whole box
 *           behind it = invisible), then a walk of a plane tree (32-byte nodes: plane, then the "behind"
 *           and "next" links in 32-byte units); a straddled node with a "behind" link pushes it on a word
 *           stack in the frame (sp-0x120+32), a box wholly behind follows the "behind" link or pops.
 * They are SPU-ABI functions (bi $r0), hooked at their entries (natives.txt). Each does its float work with
 * the same helpers the translated code uses (round toward zero, FTZ/DAZ: bit-exact), keeps everything in
 * host registers and leaves the local store exactly as the SPU code does (outputs, 4778's back chain and
 * its stack words) and the ABI-visible registers r0, r1, r3, r80..r127 as it does.
 * Validated with the job replay (work/inf1/jobrec/j205; PS3_JOBREC_RET=0x3258).
 *
 * PS3_NATIVE_J205=0: off (the translated code). =<mask>: bit 0 decode, bit 1 xform, bit 2 visible,
 * bit 3 the matrix command 0x55B0, bit 4 the whole command loop, bit 5 the list machine around it (default 63). PS3_SPU_NATIVE=0: every rewrite off.
 *
 * (2026-12-24) PS3_SHADOW_CULL=<texels> (0 = off, the game's own picture): in a SHADOW view (flag 2 of the view:
 * an orthographic light camera) an object whose box is smaller than that many texels of the
 * 1024-texel map across is not drawn into the map. PS3_SHADOW_CULL_MINW=<units>: only maps at least that wide (the
 * far ones). PS3_J205_SHSTAT=1: per map width, how many boxes fall under each size. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "spu_context.h"
#include "spu_helpers.h"
#include <immintrin.h>

int spu_native_register(int image_id, uint32_t addr, int (*fn)(spu_context*));

#define J205_IMAGE 205

static int s_mask = -1;
static __attribute__((noinline, cold)) int j205_mask_init(void)
{
    const char* e = getenv("PS3_NATIVE_J205");
    int m = e && *e ? (int)strtol(e, 0, 0) : 63;
    if (e && e[0] == '1' && e[1] == 0) m = 63;
    e = getenv("PS3_SPU_NATIVE"); if (e && e[0] == '0') m = 0;
    __atomic_store_n(&s_mask, m, __ATOMIC_RELAXED);
    return m;
}
static inline int j205_on(int bit)
{
    int m = __atomic_load_n(&s_mask, __ATOMIC_RELAXED);
    if (__builtin_expect(m < 0, 0)) m = j205_mask_init();
    return (m >> bit) & 1;
}

static inline u128 V4(uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    u128 v; v._u32[0] = a; v._u32[1] = b; v._u32[2] = c; v._u32[3] = d; return v;
}
static inline u128 SPL(uint32_t a) { return V4(a, a, a, a); }
static inline uint8_t LSB(spu_context* ctx, uint32_t a) { return ctx->ls[a & SPU_LS_MASK]; }
/* the SPU's selb: bits of b where m is set, else a */
static inline u128 SELB(u128 a, u128 b, u128 m)
{
    u128 r; for (int i = 0; i < 4; i++) r._u32[i] = (b._u32[i] & m._u32[i]) | (a._u32[i] & ~m._u32[i]); return r;
}
static inline u128 SPLAT(u128 v, int lane) { return SPL(v._u32[lane]); }

/* ---- 0x7AE0: decode the quantized box ---- */
static int j205_decode(spu_context* ctx)
{
    if (!j205_on(0)) return 0;
    const uint32_t out = ctx->gpr[3]._u32[0], in = ctx->gpr[4]._u32[0];
    const uint32_t s0 = LSB(ctx, in + 0), s1 = LSB(ctx, in + 4);
    const u128 sh0 = SPL(s0), sh1 = SPL(s1);
    const u128 cx = spu_csflt(spu_shl(SPL((uint32_t)(int32_t)(int8_t)LSB(ctx, in + 1)), sh0), 155);
    const u128 cy = spu_csflt(spu_shl(SPL((uint32_t)(int32_t)(int8_t)LSB(ctx, in + 2)), sh0), 155);
    const u128 cz = spu_csflt(spu_shl(SPL((uint32_t)(int32_t)(int8_t)LSB(ctx, in + 3)), sh0), 155);
    const u128 ex = spu_csflt(spu_shl(SPL(LSB(ctx, in + 5)), sh1), 155);
    const u128 ey = spu_csflt(spu_shl(SPL(LSB(ctx, in + 6)), sh1), 155);
    const u128 ez = spu_csflt(spu_shl(SPL(LSB(ctx, in + 7)), sh1), 155);
    /* the SPU builds (x, y, z, z) with cwd masks off the 16-byte-aligned stack pointer */
    if (ctx->gpr[1]._u32[0] & 15u) return 0;
    const u128 c = V4(cx._u32[0], cy._u32[0], cz._u32[0], cz._u32[0]);
    const u128 e = V4(ex._u32[0], ey._u32[0], ez._u32[0], ez._u32[0]);
    spu_ls_write128(ctx, out + 0x10, spu_fa_lean(c, e));
    spu_ls_write128(ctx, out, spu_fs_lean(c, e));
    return 1;
}

/* ---- 0x7598: box through the matrix ---- */
static int j205_xform(spu_context* ctx)
{
    if (!j205_on(1)) return 0;
    const uint32_t out = ctx->gpr[3]._u32[0], box = ctx->gpr[4]._u32[0], m = ctx->gpr[5]._u32[0];
    const u128 one = SPL(0x3F800000u), half = SPL(0x3F000000u), w = V4(0, 0, 0, 0xFFFFFFFFu);
    const u128 bmax = spu_ls_read128(ctx, box + 0x10), bmin = spu_ls_read128(ctx, box);
    const u128 M0 = spu_ls_read128(ctx, m), M1 = spu_ls_read128(ctx, m + 0x10);
    const u128 M2 = spu_ls_read128(ctx, m + 0x20), M3 = spu_ls_read128(ctx, m + 0x30);
    const u128 c = spu_fm_lean(spu_fa_lean(SELB(bmin, one, w), SELB(bmax, one, w)), half);
    const u128 e = spu_fs_lean(bmax, c);
    const u128 c1 = SELB(c, one, w);
    u128 A0, A1, A2;
    for (int i = 0; i < 4; i++) {
        A0._u32[i] = M0._u32[i] & 0x7FFFFFFFu; A1._u32[i] = M1._u32[i] & 0x7FFFFFFFu; A2._u32[i] = M2._u32[i] & 0x7FFFFFFFu;
    }
    const u128 t = spu_fma_lean(M2, SPLAT(c1, 2), spu_fma_lean(M1, SPLAT(c1, 1), spu_fm_lean(M0, SPLAT(c1, 0))));
    const u128 ctr = spu_fa_lean(t, M3);
    const u128 ext = spu_fma_lean(SPLAT(e, 2), A2, spu_fma_lean(SPLAT(e, 0), A0, spu_fm_lean(SPLAT(e, 1), A1)));
    spu_ls_write128(ctx, out + 0x10, spu_fa_lean(ctr, ext));
    spu_ls_write128(ctx, out, spu_fs_lean(ctr, ext));
    return 1;
}

/* ---- 0x4778: the box against the frustum planes and the plane tree ---- */
static inline uint32_t sum3(u128 v)   /* lane 0 of (v0 + v1) + v2, as the SPU's splat adds */
{
    return spu_fa_lean(spu_fa_lean(SPL(v._u32[0]), SPL(v._u32[1])), SPL(v._u32[2]))._u32[0];
}
static inline int fgt(uint32_t a, uint32_t b) { return spu_fcgt_lean(SPL(a), SPL(b))._u32[0] != 0; }

/* ---- small casters in the shadow maps ---- */
/* (2026-12-29) The two near maps (1200 to 8000 units wide) never lose more than those under 256 texels: with none left in
 * the nearest one the game showed that whole band in shadow, on and off from frame to frame ("FPS maximo" blinked). The far map's width goes from
 * 17500 to 52000 with the camera's tilt alone, so its limit is measured on a fixed width: a caster no longer comes and
 * goes as the camera turns. */
#define SH_NEAR_W 10000.0f
#define SH_NEAR_MAX 256.0f
#define SH_FAR_W  32000.0f
static float s_sh_texels = -1.0f, s_sh_minw; static int s_sh_stat;
static float sh_num(const char* e)   /* "2" or "2.5" (the module has no atof) */
{
    char* p = 0; float v = (float)strtol(e, &p, 10), k = 0.1f;
    if (p && *p == '.') for (p++; *p >= '0' && *p <= '9'; p++, k *= 0.1f) v += (float)(*p - '0') * k;
    return v;
}
static __attribute__((noinline, cold)) void sh_init(void)
{
    const char* e = getenv("PS3_SHADOW_CULL"); const char* w = getenv("PS3_SHADOW_CULL_MINW");
    const char* s = getenv("PS3_J205_SHSTAT");
    s_sh_minw = w && *w ? sh_num(w) : 0.0f;
    s_sh_stat = s && *s && *s != '0';
    float t = e && *e ? sh_num(e) : 0.0f;
    if (!(t >= 0.0f)) t = 0.0f;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    s_sh_texels = t;
}
static inline float F32(uint32_t v) { float f; memcpy(&f, &v, 4); return f; }
/* the width between two planes facing each other (unit normals n and -n), or 0 when they are not */
static inline float sh_pair(const u128* a, const u128* b)
{
    const float ax = F32(a->_u32[0]), ay = F32(a->_u32[1]), az = F32(a->_u32[2]);
    const float bx = F32(b->_u32[0]), by = F32(b->_u32[1]), bz = F32(b->_u32[2]);
    if (fabsf(ax + bx) + fabsf(ay + by) + fabsf(az + bz) > 0.002f) return 0.0f;
    return -(F32(a->_u32[3]) + F32(b->_u32[3]));
}
#define SH_VIEWS 24
static struct { uint32_t key; float w0, w1, eye[3]; uint32_t mask, flags; long n, h[8]; } s_shv[SH_VIEWS];
static long s_sh_calls;
static __attribute__((noinline, cold)) void sh_stat(spu_context* ctx, float w0, float w1, float ext)
{
    const uint32_t v = ctx->gpr[87]._u32[0];
    const uint32_t mask = spu_ls_read128(ctx, v + 0x10)._u32[0], flags = spu_ls_read128(ctx, v + 0x20)._u32[2];
    const u128 eye = spu_ls_read128(ctx, v);
    const uint32_t key = 1u + (uint32_t)(int)(w0 / 2000.0f);
    for (int i = 0; i < SH_VIEWS; i++) {
        uint32_t k = __atomic_load_n(&s_shv[i].key, __ATOMIC_ACQUIRE);
        if (!k && __atomic_compare_exchange_n(&s_shv[i].key, &k, key, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            s_shv[i].w0 = w0; s_shv[i].w1 = w1; s_shv[i].mask = mask; s_shv[i].flags = flags;
            for (int j = 0; j < 3; j++) s_shv[i].eye[j] = F32(eye._u32[j]);
            k = key;
        }
        if (k != key) continue;
        const float t = w0 > 0.0f ? ext * 1024.0f / w0 : 1e9f;
        const int b = t < 1 ? 0 : t < 2 ? 1 : t < 3 ? 2 : t < 4 ? 3 : t < 6 ? 4 : t < 8 ? 5 : t < 16 ? 6 : 7;
        __atomic_add_fetch(&s_shv[i].h[b], 1, __ATOMIC_RELAXED);
        __atomic_add_fetch(&s_shv[i].n, 1, __ATOMIC_RELAXED);
        break;
    }
    if (__atomic_add_fetch(&s_sh_calls, 1, __ATOMIC_RELAXED) % 2000000 == 0)
        for (int i = 0; i < SH_VIEWS; i++) {
            const long n = __atomic_exchange_n(&s_shv[i].n, 0, __ATOMIC_RELAXED);
            long h[8]; for (int j = 0; j < 8; j++) h[j] = __atomic_exchange_n(&s_shv[i].h[j], 0, __ATOMIC_RELAXED);
            if (n > 1000)
                fprintf(stderr, "[shstat] view %.1f x %.1f eye %.0f %.0f %.0f mask %08X flags %08X: %ld visible boxes; texels <1 %ld <2 %ld <3 %ld <4 %ld <6 %ld <8 %ld <16 %ld more %ld\n",
                        s_shv[i].w0, s_shv[i].w1, s_shv[i].eye[0], s_shv[i].eye[1], s_shv[i].eye[2], s_shv[i].mask, s_shv[i].flags,
                        n, h[0], h[1], h[2], h[3], h[4], h[5], h[6], h[7]);
        }
}
/* The light camera's extent: a shadow view (flag 2 of the view's word +0x28) is a chain of planes, the volume that can
 * throw a shadow into this map; its widest pair of facing planes is the map's width. 0 = none found. Kept per thread
 * while the first planes stay the same (one view per job). */
static float sh_width(spu_context* ctx, const u128* pl)
{
    static _Thread_local u128 t_pl[4]; static _Thread_local float t_w = -1.0f;
    if (t_w >= 0.0f && !memcmp(t_pl, pl, sizeof t_pl)) return t_w;
    u128 q[12]; int n = 0; uint32_t node = ctx->gpr[3]._u32[0];
    while (n < 12) {
        const u128 l = spu_ls_read128(ctx, node + 0x10);
        q[n++] = spu_ls_read128(ctx, node);
        if (l._u32[0] || !l._u32[1]) break;
        node += l._u32[1] << 5;
    }
    float w = 0.0f;
    for (int i = 0; i < n; i++) for (int j = i + 1; j < n; j++) { const float v = sh_pair(&q[i], &q[j]); if (v > w) w = v; }
    memcpy(t_pl, pl, sizeof t_pl); t_w = w;
    return w;
}
/* 1 = leave this box (inside the four planes) out of the shadow map */
static inline int sh_small(spu_context* ctx, const u128* pl, u128 bmin, u128 bmax)
{
    const float lim = s_sh_texels;
    if (__builtin_expect(!s_sh_stat, 1) && !(lim > 0.0f)) return 0;
    if (!(spu_ls_read128(ctx, ctx->gpr[87]._u32[0] + 0x20)._u32[2] & 2u)) return 0;
    const float w = sh_width(ctx, pl);
    const float dx = F32(bmax._u32[0]) - F32(bmin._u32[0]), dy = F32(bmax._u32[1]) - F32(bmin._u32[1]);
    const float dz = F32(bmax._u32[2]) - F32(bmin._u32[2]);
    const float ext = sqrtf(dx * dx + dy * dy + dz * dz);   /* the diagonal: at least the size seen from any side */
    if (s_sh_stat) sh_stat(ctx, w, 0.0f, ext);
    return lim > 0.0f && w > 0.0f && w >= s_sh_minw &&
           ext * 1024.0f < (w >= SH_NEAR_W ? lim * SH_FAR_W : (lim < SH_NEAR_MAX ? lim : SH_NEAR_MAX) * w);
}

/* PS3_SCREEN_CULL=<milliradians> (0 = off): in a view that is not a shadow view (flag 2 clear), a box whose diagonal seen
 * from the eye (the view's first quad) is under that angle is not drawn. 1 pixel of 720 lines is ~1.3 mrad. */
static float s_sc_lim = -1.0f; static int s_sc_blink;
/* The menu's two distances, live. The settings table of ps3_settings.h is the engine's: this module has its own copy, so
 * the menu cannot call in here. It puts the value in the environment (one CRT for both), read again now and then:
 *   PS3RECOMP_DETAIL_DISTANCE  low 60, normal 25, high 10, ultra 0 mrad = the game's own picture (unset: high)
 *   PS3RECOMP_SHADOW_LOD       "Far shadow detail": 1 = every caster as on PS3, more = those under 32 texels left out
 * PS3_SCREEN_CULL / PS3_SHADOW_CULL win when set (tests). */
static void cull_put(float* where, float v, const char* what)
{
    float old; __atomic_load(where, &old, __ATOMIC_RELAXED);
    if (old == v) return;
    __atomic_store(where, &v, __ATOMIC_RELEASE);
    fprintf(stderr, "[detail] %s: %.0f\n", what, (double)(what[0] == 'o' ? v * 1000.0f : v));
}
/* the engine's getenv; copied at once (a value caught while the menu replaces it is put right at the next poll) */
static int cull_env(const char* name, char b[16])
{
    const char* e = getenv(name); int i = 0;
    for (; e && i < 15 && e[i]; i++) b[i] = e[i];
    b[i] = 0;
    return i;
}
static __attribute__((noinline, cold)) void cull_poll(void)
{
    char b[16];
    s_sc_blink = cull_env("PS3_SCREEN_CULL_BLINK", b) && b[0] == '1';
    if (!cull_env("PS3_SCREEN_CULL", b)) {
        cull_env("PS3RECOMP_DETAIL_DISTANCE", b);
        cull_put(&s_sc_lim, !strcmp(b, "low") ? 0.060f : !strcmp(b, "normal") ? 0.025f : !strcmp(b, "ultra") ? 0.0f
                 : b[0] >= '0' && b[0] <= '9' ? sh_num(b) * 0.001f : 0.010f,
                 "objects not drawn under (mrad)");
    } else cull_put(&s_sc_lim, sh_num(b) * 0.001f, "objects not drawn under (mrad)");
    if (!cull_env("PS3_SHADOW_CULL", b)) {
        cull_env("PS3RECOMP_SHADOW_LOD", b);
        const float v = sh_num(b);   /* over 20: that many texels (the menu's presets) */
        cull_put(&s_sh_texels, v > 20.0f ? v : v > 1.0f ? 32.0f : 0.0f, "casters left out of the shadow maps under (texels)");
    }
}
static inline int sc_small(spu_context* ctx, u128 bmin, u128 bmax)
{
    if (!(s_sc_lim > 0.0f)) return 0;
    const uint32_t view = ctx->gpr[87]._u32[0];
    if (spu_ls_read128(ctx, view + 0x20)._u32[2] & 2u) return 0;
    const u128 eye = spu_ls_read128(ctx, view);
    float d2 = 0.0f, e2 = 0.0f;
    for (int k = 0; k < 3; k++) {
        const float lo = F32(bmin._u32[k]), hi = F32(bmax._u32[k]), e = F32(eye._u32[k]);
        const float d = e < lo ? lo - e : e > hi ? e - hi : 0.0f;
        d2 += d * d; e2 += (hi - lo) * (hi - lo);
    }
    const int cut = e2 < s_sc_lim * s_sc_lim * d2;
    if (__builtin_expect(s_sc_blink > 0, 0)) {   /* PS3_SCREEN_CULL_BLINK=1 (test): one second with the cut, one without; and the size of what goes */
        static int said; const uint32_t sec = (uint32_t)(__builtin_ia32_rdtsc() / 3400000000ull);
        if (cut && said < 400 && !(__builtin_ia32_rdtsc() & 0x3FF)) { said++;
            fprintf(stderr, "[cull-size] %.2f %.2f %.2f at %.1f\n", F32(bmax._u32[0]) - F32(bmin._u32[0]), F32(bmax._u32[1]) - F32(bmin._u32[1]), F32(bmax._u32[2]) - F32(bmin._u32[2]), sqrtf(d2)); }
        { static uint32_t last; if (last != sec) { last = sec; fprintf(stderr, "[cull-blink] %s\n", sec & 1u ? "off" : "on"); } }
        if (sec & 1u) return 0;
    }
    return cut;
}

static int j205_visible(spu_context* ctx)
{
    if (!j205_on(2)) return 0;
    const uint32_t sp = ctx->gpr[1]._u32[0];
    if (sp & 15u) return 0;
    const uint32_t fr = sp - 0x120u;                       /* the frame: back chain, then the word stack at +32 */
    const uint32_t box = ctx->gpr[4]._u32[0];
    const u128 one = SPL(0x3F800000u), w = V4(0, 0, 0, 0xFFFFFFFFu), zero = SPL(0);
    const u128 bmax = SELB(spu_ls_read128(ctx, box + 0x10), one, w);
    const u128 bmin = SELB(spu_ls_read128(ctx, box), one, w);
    spu_ls_write128(ctx, fr, ctx->gpr[1]);

    /* the four frustum planes: a chain linked by word 1 of each node's second quad */
    uint32_t node = ctx->gpr[3]._u32[0];
    int out = 0;
    u128 pl[4];
    for (int k = 0; k < 4; k++) {
        const u128 p = pl[k] = spu_ls_read128(ctx, node);
        const u128 a = spu_fm_lean(p, bmin), b = spu_fm_lean(p, bmax);
        const u128 hi = SELB(b, a, spu_fcgt_lean(a, b));    /* per lane the larger product */
        out |= fgt(p._u32[3], sum3(hi));
        node += spu_ls_read128(ctx, node + 0x10)._u32[1] << 5;
    }
    uint32_t r3 = 0;
    if (__builtin_expect(s_sh_texels < 0.0f, 0)) { sh_init(); cull_poll(); }
    { static _Thread_local uint32_t t_n; if (__builtin_expect(!(++t_n & 4095u), 0)) cull_poll(); }
    if (!out && !sh_small(ctx, pl, bmin, bmax) && !sc_small(ctx, bmin, bmax)) {
        uint32_t depth = 0, stack[64];
        long guard = 0;
        for (;;) {
            if (++guard > 4000000) return 0;               /* a malformed tree: let the SPU code walk it */
            const u128 p = spu_ls_read128(ctx, node);
            const u128 a = spu_fm_lean(p, bmin), b = spu_fm_lean(p, bmax);
            const u128 gt = spu_fcgt_lean(a, b);
            const u128 lo = SELB(a, b, gt), hi = SELB(b, a, gt);
            const u128 d = SPL(p._u32[3]);
            const uint32_t dmin = spu_fs_lean(SPL(sum3(lo)), d)._u32[0];
            const uint32_t dmax = spu_fs_lean(SPL(sum3(hi)), d)._u32[0];
            const u128 links = spu_ls_read128(ctx, node + 0x10);
            if (fgt(dmin, 0)) {                              /* wholly in front: next */
            next:
                if (!links._u32[1]) { r3 = 1; break; }
                node += links._u32[1] << 5;
                continue;
            }
            if (fgt(0, dmax)) {                              /* wholly behind: the behind link, or pop */
                if (links._u32[0]) { node += links._u32[0] << 5; continue; }
                if (!depth) { r3 = 0; break; }
                depth--;
                node = depth < 64 ? stack[depth] : 0;
                if (depth >= 64) {                           /* deeper than the frame: read it back as the SPU does */
                    const uint32_t q = fr + 32 + 4 * depth;
                    node = spu_ls_read128(ctx, q & ~15u)._u32[(q >> 2) & 3];
                }
                continue;
            }
            /* straddles: push the behind side (if any), go on with the next */
            if (!links._u32[0]) goto next;
            {
                const uint32_t v = node + (links._u32[0] << 5);
                const uint32_t q = fr + 32 + 4 * depth;
                u128 s = spu_ls_read128(ctx, q & ~15u);
                s._u32[(q >> 2) & 3] = v;
                spu_ls_write128(ctx, q & ~15u, s);
                if (depth < 64) stack[depth] = v;
                depth++;
            }
            goto next;
        }
    }
    (void)zero;
    ctx->gpr[3] = SPL(r3);
    return 1;
}

/* ---- command 0x55B0 (continues at 0x4DF8): an object matrix ----
 * The 72-byte command at r82 holds a 4x3 matrix as unaligned words (rows at +24, +36, +48, translation at
 * +60). It goes through the current matrix (stack sp+0xA0..0xD0); if word +8 is nonzero, a 20-byte record
 * (r91 + 20n) and the 64-byte matrix (r91 + 0x1E10 + 64n) are written and the count at LS 0x8370 goes up.
 * Not an ABI function: the dispatch loop's registers it leaves (r3, r80, r81, r82, r83, r85, r86, r97) are
 * set as the SPU code leaves them. */
static inline u128 LQROT(spu_context* ctx, uint32_t a)   /* lqd of a's quad, rotqby by a: the word at a in slot 0 */
{
    const uint32_t q = a & ~15u & SPU_LS_MASK;
    uint32_t w[4];
    for (int k = 0; k < 4; k++) {
        uint32_t v = 0;
        for (int i = 0; i < 4; i++) v = v << 8 | ctx->ls[q + ((a + 4 * k + i) & 15u)];
        w[k] = v;
    }
    return V4(w[0], w[1], w[2], w[3]);
}
static inline void STB(spu_context* ctx, uint32_t q, uint32_t pos, uint8_t v) { ctx->ls[((q & ~15u) + (pos & 15u)) & SPU_LS_MASK] = v; }

static int j205_matrix(spu_context* ctx)
{
    if (!j205_on(3)) return 0;
    const uint32_t sp = ctx->gpr[1]._u32[0];
    if (sp & 15u) return 0;
    /* An interrupt pending: the translated code's two branches (0x5868, 0x4DF8) each count down the
     * stall-and-notify delay (spu_take_interrupt); one native step would move where it is taken. */
    if (ctx->int_enable && !ctx->irq_saved && (spu_ev_get(ctx) & ctx->event_mask)) return 0;
    const u128 r82 = ctx->gpr[82];
    const uint32_t c = r82._u32[0];
#define W(o) (LQROT(ctx, c + (o))._u32[0])
    const u128 one = SPL(0x3F800000u);
    const u128 T = V4(W(60), W(64), W(68), 0x3F800000u);
    const u128 A = V4(W(24), W(28), W(32), 0), B = V4(W(36), W(40), W(44), 0), C = V4(W(48), W(52), W(56), 0);
    const u128 m0 = spu_ls_read128(ctx, sp + 0xA0), m1 = spu_ls_read128(ctx, sp + 0xB0);
    const u128 m2 = spu_ls_read128(ctx, sp + 0xC0), m3 = spu_ls_read128(ctx, sp + 0xD0);
    const u128 Tp = spu_fa_lean(spu_fma_lean(m2, SPLAT(T, 2), spu_fma_lean(m1, SPLAT(T, 1), spu_fm_lean(m0, SPLAT(T, 0)))), m3);
    const u128 Ap = spu_fma_lean(m2, SPLAT(A, 2), spu_fma_lean(m1, SPLAT(A, 1), spu_fm_lean(m0, SPLAT(A, 0))));
    const u128 Bp = spu_fma_lean(m2, SPLAT(B, 2), spu_fma_lean(m1, SPLAT(B, 1), spu_fm_lean(m0, SPLAT(B, 0))));
    const u128 Cp = spu_fma_lean(m2, SPLAT(C, 2), spu_fma_lean(m1, SPLAT(C, 1), spu_fm_lean(m0, SPLAT(C, 0))));
    const uint32_t flag = W(8);
    ctx->gpr[3] = LQROT(ctx, c + 52);
    if (!flag) {
        ctx->gpr[80] = V4(0, 0, 0, 0xFFFFFFFFu);
        ctx->gpr[81] = one;
        ctx->gpr[83] = V4(W(24), W(28), 0, 0);
        ctx->gpr[85] = spu_ls_read128(ctx, c + 44);
        ctx->gpr[86] = V4(r82._u32[0] + 44, r82._u32[1] + 44, r82._u32[2] + 44, r82._u32[3] + 44);
        ctx->gpr[97] = spu_ls_read128(ctx, c + 32);
    } else {
        const uint32_t w4 = W(4), w12 = W(12), w16 = W(16), w20 = W(20);
        const u128 cnt = spu_ls_read128(ctx, 0x8370);
        const uint32_t n = cnt._u32[0], r91 = ctx->gpr[91]._u32[0];
        const uint32_t e = n * 16u + n * 4u + r91, e4 = e + 4;
        ctx->gpr[80] = spu_ls_read128(ctx, e4 + 0x10);
        {   /* chd r81, r55, 0 */
            u128 m; uint8_t b[16]; const uint32_t p = e4 & 0xEu;
            for (int i = 0; i < 16; i++) b[i] = (uint8_t)(0x10 + i);
            b[p] = 0x02; b[p + 1] = 0x03;
            for (int k = 0; k < 4; k++) m._u32[k] = (uint32_t)b[4 * k] << 24 | b[4 * k + 1] << 16 | b[4 * k + 2] << 8 | b[4 * k + 3];
            ctx->gpr[81] = m;
        }
        u128 r86, r85, r83;
        for (int k = 0; k < 4; k++) { r86._u32[k] = cnt._u32[k] << 4; r85._u32[k] = cnt._u32[k] << 2; r83._u32[k] = r85._u32[k] + r86._u32[k]; }
        ctx->gpr[83] = r83; ctx->gpr[85] = r85; ctx->gpr[86] = r86; ctx->gpr[97] = cnt;
        /* the record, in the SPU code's order (each a read-modify-write of one quad) */
        { const uint32_t p = e4 & 0xEu; STB(ctx, e4 + 0x10, p, (uint8_t)(flag >> 8)); STB(ctx, e4 + 0x10, p + 1, (uint8_t)flag); }
#define STW(qa, pa, v) do { const uint32_t _p = (pa) & 0xCu; for (int _i = 0; _i < 4; _i++) STB(ctx, (qa), _p + _i, (uint8_t)((v) >> (24 - 8 * _i))); } while (0)
        STW(e + 0x10, e4 + 12, w4);
        STW(e + 4, e + 4, w12);
        STW(e4 + 4, e4 + 4, w16);
        STW(e4 + 8, e4 + 8, w20);
#undef STW
        STB(ctx, e4 + 18, e4 + 2, (uint8_t)ctx->gpr[90]._u32[0]);
        u128 c2 = spu_ls_read128(ctx, 0x8370);
        const uint32_t n2 = c2._u32[0];
        c2._u32[0] = n2 + 1;
        spu_ls_write128(ctx, 0x8370, c2);
        const uint32_t mo = n2 * 64u + 0x1E10u + r91;
        spu_ls_write128(ctx, mo, Ap);
        spu_ls_write128(ctx, mo + 0x30, Tp);
        spu_ls_write128(ctx, mo + 0x10, Bp);
        spu_ls_write128(ctx, mo + 0x20, Cp);
    }
#undef W
    ctx->gpr[82] = V4(r82._u32[0] + 72, r82._u32[1] + 72, r82._u32[2] + 72, r82._u32[3] + 72);
    return 1;
}

/* ---- the command loop itself (dispatch 0x4DF8..0x4D70) ----
 * One call runs every command from r82 up to the end of the list (r84), or up to the first one left to the translated
 * code: 0x5A58 (command 10), a full draw list (command 7 past 1792 entries), an interrupt pending, a very deep tree.
 * Between commands nothing goes back to the register file; what the loop changes is r82, r89, r98, the draw list, the
 * records at r91 and their count at LS 0x8370. The stack scratch of the translated handlers (box copies, the frames of
 * 7AE0/7598/4778/4030) is not written: declared dead. The commands (byte 0 = type, byte 1 = level of detail, big endian):
 *   0 jump: += u16(2)                          1 box: invisible -> += 12 + u16(2), else 12
 *   2 box: visible and u16(2) -> record        3 distance: too far -> += 12 + u16(8), else 12
 *   4 record, 16 bytes; distance               5 record, 24 bytes; distance, else the far one (16, 20)
 *   6 the same by a bit of r106 (byte 22)      7 draw list entry (r89), 8 bytes, by the mask r102
 *   11 record with its own matrix, 72 bytes    12 record, 20 bytes; distance to a float centre
 *   13 record, 28 bytes; distance, else far    14 the same by a bit of r106 (byte 26)
 *   8, 9, 15.. skipped by the size table at LS 0x8030
 * PS3_NATIVE_J205 bit 4. */
extern void spu_native_dead_ls(uint32_t lo, uint32_t hi);

typedef struct { u128 x, y, z, w; uint32_t node; } j205_planes;   /* four frustum planes, one lane each, and the tree after them */

#define V2I(v) _mm_loadu_si128((const __m128i*)(v)._u8)
static inline u128 I2V(__m128i a) { u128 r; _mm_storeu_si128((__m128i*)r._u8, a); return r; }
#define SPLv(v, l) I2V(_mm_shuffle_epi32(V2I(v), (l) * 0x55))
static inline u128 SELm(u128 a, u128 b, u128 m) { return I2V(_mm_blendv_epi8(V2I(a), V2I(b), V2I(m))); }   /* m: whole lanes */
static inline uint32_t B32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
static inline uint32_t B16(const uint8_t* p) { uint16_t v; memcpy(&v, p, 2); return __builtin_bswap16(v); }
static inline void P32(uint8_t* p, uint32_t v) { v = __builtin_bswap32(v); memcpy(p, &v, 4); }
static inline void P16(uint8_t* p, uint32_t v) { const uint16_t h = __builtin_bswap16((uint16_t)v); memcpy(p, &h, 2); }

/* 1 visible, 0 not, -1 left to the translated code */
static inline int j205_vis(spu_context* ctx, const j205_planes* P, u128 bmin, u128 bmax)
{
    const u128 ax = spu_fm_lean(P->x, SPLv(bmin, 0)), bx = spu_fm_lean(P->x, SPLv(bmax, 0));
    const u128 ay = spu_fm_lean(P->y, SPLv(bmin, 1)), by = spu_fm_lean(P->y, SPLv(bmax, 1));
    const u128 az = spu_fm_lean(P->z, SPLv(bmin, 2)), bz = spu_fm_lean(P->z, SPLv(bmax, 2));
    const u128 hx = SELm(bx, ax, spu_fcgt_lean(ax, bx)), hy = SELm(by, ay, spu_fcgt_lean(ay, by));
    const u128 hz = SELm(bz, az, spu_fcgt_lean(az, bz));
    const u128 far4 = spu_fcgt_lean(P->w, spu_fa_lean(spu_fa_lean(hx, hy), hz));
    if (_mm_movemask_epi8(V2I(far4))) return 0;
    { static _Thread_local uint32_t t_n; if (__builtin_expect(!(++t_n & 4095u), 0)) cull_poll(); }
    if (__builtin_expect(s_sh_stat || s_sh_texels > 0.0f, 0)) {
        u128 pl[4]; uint32_t n = ctx->gpr[108]._u32[0];
        for (int k = 0; k < 4; k++) { pl[k] = spu_ls_read128(ctx, n); n += spu_ls_read128(ctx, n + 0x10)._u32[1] << 5; }
        const u128 r3 = ctx->gpr[3]; ctx->gpr[3] = ctx->gpr[108];      /* sh_width reads the tree from r3 */
        const int sm = sh_small(ctx, pl, bmin, bmax); ctx->gpr[3] = r3;
        if (sm) return 0;
    }
    if (sc_small(ctx, bmin, bmax)) return 0;
    uint32_t node = P->node, depth = 0, stack[64]; long guard = 0;
    const u128 zero = I2V(_mm_setzero_si128());
    for (;;) {
        const u128 p = spu_ls_read128(ctx, node), a = spu_fm_lean(p, bmin), b = spu_fm_lean(p, bmax);
        const u128 gt = spu_fcgt_lean(a, b);
        const __m128i lo = V2I(SELm(a, b, gt)), hi = V2I(SELm(b, a, gt));
        const __m128i xy = _mm_unpacklo_epi32(lo, hi);
        const __m128i zz = _mm_unpacklo_epi64(_mm_unpackhi_epi32(lo, hi), _mm_setzero_si128());
        const __m128i yy = _mm_unpackhi_epi64(xy, _mm_setzero_si128()), xx = _mm_unpacklo_epi64(xy, _mm_setzero_si128());
        const u128 d = spu_fs_lean(spu_fa_lean(spu_fa_lean(I2V(xx), I2V(yy)), I2V(zz)), SPLv(p, 3));   /* lane 0 nearest, lane 1 farthest */
        const uint8_t* l = &SPU_LS_BASE(ctx)[(node + 0x10) & (SPU_LS_MASK & ~15u)];
        const uint32_t behind = B32(l), next = B32(l + 4);
        if (__builtin_expect(++guard > 100000, 0)) return -1;
        if (!(_mm_movemask_epi8(V2I(spu_fcgt_lean(d, zero))) & 1)) {               /* not wholly in front */
            if (_mm_movemask_epi8(V2I(spu_fcgt_lean(zero, d))) & 0x10) {           /* wholly behind */
                if (behind) { node += behind << 5; continue; }
                if (!depth) return 0;
                node = stack[--depth]; continue;
            }
            if (behind) { if (depth >= 64) return -1; stack[depth++] = node + (behind << 5); }
        }
        if (!next) return 1;
        node += next << 5;
    }
}

static int j205_loop(spu_context* ctx, j205_planes* PP, int* havep)
{
    if (!j205_on(4)) return 0;
    const uint32_t start = ctx->gpr[82]._u32[0], end = ctx->gpr[84]._u32[0], sp = ctx->gpr[1]._u32[0];
    const uint32_t base = ctx->gpr[91]._u32[0], view = ctx->gpr[87]._u32[0] & SPU_LS_MASK;
    if (start >= end || (start & 3) || (sp & 15) || (base & 3) || (view & 15) || (ctx->gpr[89]._u32[0] & 15)) return 0;
    if (end > SPU_LS_SIZE || base > 0x30000u || sp > SPU_LS_SIZE - 0x100u || view > SPU_LS_SIZE - 0x800u) return 0;
    if (__builtin_expect(s_sh_texels < 0.0f, 0)) { sh_init(); cull_poll(); }
    uint8_t* const ls = SPU_LS_BASE(ctx);
    const uint32_t lod = ctx->gpr[90]._u32[0] & 255u;
    const u128 one = SPL(0x3F800000u), w = V4(0, 0, 0, 0xFFFFFFFFu), eye = ctx->gpr[99], half = SPL(0x3F000000u);
    const u128 M0 = spu_ls_read128(ctx, sp + 0xA0), M1 = spu_ls_read128(ctx, sp + 0xB0);
    const u128 M2 = spu_ls_read128(ctx, sp + 0xC0), M3 = spu_ls_read128(ctx, sp + 0xD0);
    const __m128i absm = _mm_set1_epi32(0x7FFFFFFF);
    const u128 A0 = I2V(_mm_and_si128(V2I(M0), absm)), A1 = I2V(_mm_and_si128(V2I(M1), absm)), A2 = I2V(_mm_and_si128(V2I(M2), absm));
    const u128 zscale = SELB(one, SPL(B32(ls + view + 0x64)), V4(0, 0, 0xFFFFFFFFu, 0));
    const uint32_t r92 = ctx->gpr[92]._u32[0], r93 = ctx->gpr[93]._u32[0], r94 = ctx->gpr[94]._u32[0], r102 = ctx->gpr[102]._u32[0];
    uint32_t c = start, n = B32(ls + 0x8370), r89 = ctx->gpr[89]._u32[0], r98 = ctx->gpr[98]._u32[0];
    const uint32_t n0 = n;

#define REC(cnt, word, a, b_, c_, lodb) uint8_t* const e = ls + base + 20u * n; \
        P32(e + 4, (a)); P32(e + 8, (b_)); P32(e + 12, (c_)); P32(e + 16, (word)); P16(e + 20, (cnt)); e[22] = (uint8_t)(lodb)
#define EMIT(cnt, word, lodb) do { const uint32_t _k = (cnt); if (_k) { \
        if (__builtin_expect(n >= 2048u, 0)) goto out; \
        REC(_k, (word), r92, r93, r94, (lodb)); memcpy(ls + base + 0x1E10u + 64u * n, ls + sp + 0xA0, 64); n++; } } while (0)
    /* the centre through the matrix, its distance from the eye (z scaled) against the level's radius */
#define NEAR(ctr) (__extension__({ const u128 _c = (ctr); \
        const u128 _p = spu_fa_lean(spu_fma_lean(M2, SPLv(_c, 2), spu_fma_lean(M1, SPLv(_c, 1), spu_fm_lean(M0, SPLv(_c, 0)))), M3); \
        u128 _d = spu_fs_lean(_p, eye); _d = SELm(_d, spu_fm_lean(_d, zscale), V4(0, 0, 0xFFFFFFFFu, 0)); \
        const u128 _q = spu_fm_lean(_d, _d); \
        const u128 _s = spu_fa_lean(spu_fa_lean(_q, SPLv(_q, 1)), SPLv(_q, 2)); \
        const u128 _r = SPL(B32(ls + ((view + 72u + 4u * cmd[1]) & SPU_LS_MASK))); \
        _mm_movemask_epi8(V2I(spu_fcgt_lean(spu_fm_lean(_r, _r), _s))) & 1; }))
#define CTR16() spu_fm_lean(I2V(_mm_castps_si128(_mm_cvtepi32_ps(_mm_setr_epi32((int16_t)B16(cmd + 2), (int16_t)B16(cmd + 4), (int16_t)B16(cmd + 6), 0)))), SPL(0x40800000u))
#define CTRF() V4(B32(cmd + 8), B32(cmd + 12), B32(cmd + 16), B32(cmd + 16))
#define BIT106(v) ((ctx->gpr[106]._u32[3 - (((v) >> 5) & 3)] >> ((v) & 31)) & 1u)

    while (c < end) {
        if (__builtin_expect(ctx->int_enable != 0 && !ctx->irq_saved && (spu_ev_get(ctx) & ctx->event_mask) != 0, 0)) break;
        const uint8_t* const cmd = ls + c;
        const uint32_t op = cmd[0], far_ = lod > cmd[1];
        switch (op) {
        case 0: c += B16(cmd + 2); break;
        case 1: case 2: {
            if (!*havep) {
                uint32_t q = ctx->gpr[108]._u32[0]; __m128 t[4]; j205_planes P;
                for (int k = 0; k < 4; k++) { t[k] = _mm_castsi128_ps(V2I(spu_ls_read128(ctx, q))); q += B32(ls + ((q + 0x14) & SPU_LS_MASK)) << 5; }
                _MM_TRANSPOSE4_PS(t[0], t[1], t[2], t[3]);
                P.x = I2V(_mm_castps_si128(t[0])); P.y = I2V(_mm_castps_si128(t[1]));
                P.z = I2V(_mm_castps_si128(t[2])); P.w = I2V(_mm_castps_si128(t[3])); P.node = q; *PP = P; *havep = 1;
            }
            /* 7AE0: the box: shift, 3 signed bytes of centre; shift, 3 unsigned bytes of half-size */
            const __m128i raw = _mm_loadl_epi64((const __m128i*)(cmd + 4));
            const __m128i ci = _mm_srai_epi32(_mm_shuffle_epi8(raw, _mm_setr_epi8(-1,-1,-1,1, -1,-1,-1,2, -1,-1,-1,3, -1,-1,-1,3)), 24);
            const __m128i ei = _mm_shuffle_epi8(raw, _mm_setr_epi8(5,-1,-1,-1, 6,-1,-1,-1, 7,-1,-1,-1, 7,-1,-1,-1));
            const u128 bc = I2V(_mm_castps_si128(_mm_cvtepi32_ps(_mm_sll_epi32(ci, _mm_cvtsi32_si128(cmd[4] & 63)))));
            const u128 be = I2V(_mm_castps_si128(_mm_cvtepi32_ps(_mm_sll_epi32(ei, _mm_cvtsi32_si128(cmd[8] & 63)))));
            const u128 mx = spu_fa_lean(bc, be), mn = spu_fs_lean(bc, be);
            /* 7598: through the matrix */
            const u128 ctr = spu_fm_lean(spu_fa_lean(mn, mx), half), ext = spu_fs_lean(mx, ctr);
            const u128 t = spu_fa_lean(spu_fma_lean(M2, SPLv(ctr, 2), spu_fma_lean(M1, SPLv(ctr, 1), spu_fm_lean(M0, SPLv(ctr, 0)))), M3);
            const u128 x = spu_fma_lean(SPLv(ext, 2), A2, spu_fma_lean(SPLv(ext, 0), A0, spu_fm_lean(SPLv(ext, 1), A1)));
            const int v = j205_vis(ctx, PP, SELm(spu_fs_lean(t, x), one, w), SELm(spu_fa_lean(t, x), one, w));
            if (__builtin_expect(v < 0, 0)) goto out;
            if (op == 1) { c += v ? 12u : 12u + B16(cmd + 2); break; }
            if (v) EMIT(B16(cmd + 2), B32(cmd + 12), lod);
            c += 16; break; }
        case 3: c += far_ && !NEAR(CTR16()) ? 12u + B16(cmd + 8) : 12u; break;
        case 4:
            if (!far_) EMIT(B16(cmd + 8), B32(cmd + 12), lod);
            else if (NEAR(CTR16())) EMIT(B16(cmd + 8), B32(cmd + 12), cmd[1]);
            c += 16; break;
        case 6: if (!BIT106(cmd[22])) { EMIT(B16(cmd + 20), B32(cmd + 16), lod); c += 24; break; }   /* fall through */
        case 5:
            if (!far_) EMIT(B16(cmd + 8), B32(cmd + 12), lod);
            else if (NEAR(CTR16())) EMIT(B16(cmd + 8), B32(cmd + 12), cmd[1]);
            else EMIT(B16(cmd + 20), B32(cmd + 16), lod);
            c += 24; break;
        case 7: {
            const uint32_t m = (uint32_t)ls[(c & ~15u) + ((c + 15u) & 15u)] << 24 | (uint32_t)cmd[0] << 16 | (uint32_t)cmd[1] << 8 | cmd[2];
            if ((m >> 5) & r102) {
                if (r98 + 1u > 1792u) goto out;                  /* full: the translated code flushes it */
                uint8_t* const q = ls + (r89 & SPU_LS_MASK);
                q[0] = cmd[1]; P32(q + 4, B32(cmd + 4));
                P32(q + 8, r93 + (B16(cmd + 2) & 0x1FFFu) * B16(ls + view + 0x44)); P32(q + 12, r94);
                r89 += 16; r98++;
            }
            c += 8; break; }
        case 11: {
            const uint32_t k = B32(cmd + 8);
            if (k) {
                if (__builtin_expect(n >= 2048u, 0)) goto out;
                const __m128i bs = _mm_setr_epi8(3,2,1,0, 7,6,5,4, 11,10,9,8, -1,-1,-1,-1);
                const __m128i xyz = _mm_setr_epi32(-1, -1, -1, 0);
                uint8_t* const mo = ls + base + 0x1E10u + 64u * n;
                for (int r = 0; r < 4; r++) {
                    const u128 a = I2V(_mm_and_si128(_mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(cmd + 24 + 12 * r)), bs), xyz));
                    u128 o = spu_fma_lean(M2, SPLv(a, 2), spu_fma_lean(M1, SPLv(a, 1), spu_fm_lean(M0, SPLv(a, 0))));
                    if (r == 3) o = spu_fa_lean(o, M3);
                    spu_ls_write128(ctx, (uint32_t)(mo - ls) + 16u * r, o);
                }
                REC(k, B32(cmd + 4), B32(cmd + 12), B32(cmd + 16), B32(cmd + 20), lod); n++;
            }
            c += 72; break; }
        case 12:
            if (!far_) EMIT(B16(cmd + 2), B32(cmd + 4), lod);
            else if (B16(cmd + 2) && NEAR(CTRF())) EMIT(B16(cmd + 2), B32(cmd + 4), cmd[1]);
            c += 20; break;
        case 14: if (!BIT106(cmd[26])) { EMIT(B16(cmd + 24), B32(cmd + 20), lod); c += 28; break; }   /* fall through */
        case 13:
            if (!far_) EMIT(B16(cmd + 2), B32(cmd + 4), lod);
            else if (NEAR(CTRF())) EMIT(B16(cmd + 2), B32(cmd + 4), cmd[1]);
            else EMIT(B16(cmd + 24), B32(cmd + 20), lod);
            c += 28; break;
        case 10: goto out;
        default: { const uint32_t k = B32(ls + 0x8030 + 4 * op); if (!k) goto out; c += k; } break;
        }
    }
out:
    if (c == start) return 0;
    if (n != n0) P32(ls + 0x8370, n);
    ctx->gpr[82]._u32[0] = c; ctx->gpr[89]._u32[0] = r89; ctx->gpr[98]._u32[0] = r98;
    spu_native_dead_ls(sp > 0x800u ? sp - 0x800u : 0, sp + 0xA0u);
    return 1;
}
#undef REC
#undef EMIT
#undef NEAR
#undef CTR16
#undef CTRF
#undef BIT106

/* The list machine around it (0x4E00..0x5028): the records are a stack (count at LS 0x8370); two list slots in the frame
 * (sp+0xE0 + 96 * r95: the matrix, +0x40 {a, b, c, LS buffer}, +0x50 {size, tag, level byte}) so that the next list is
 * fetched while one is walked. Same transfers and waits, in the same order, through the same channel calls. Returns to
 * the translated code at the end (nothing fetched, no record left), at a command the loop leaves, or for an interrupt.
 * PS3_NATIVE_J205 bit 5. */
static inline int j205_irq(spu_context* ctx) { return ctx->int_enable != 0 && !ctx->irq_saved && (spu_ev_get(ctx) & ctx->event_mask) != 0; }
static inline void j205_fetch(spu_context* ctx, uint8_t* ls, uint32_t slot, uint32_t n)   /* record n (popped) into a slot + its GET */
{
    const uint8_t* const e = ls + 0x8370u + 20u * n; uint8_t* const q = ls + slot;
    const uint32_t cnt = B16(e + 20);
    P32(ls + 0x8370, n);
    memcpy(q, ls + 0x8370u + 0x1E10u + 64u * n, 64);
    memcpy(q + 0x40, e + 4, 12); P32(q + 0x50, cnt); q[0x58] = e[22];
    ctx->pc = 0x70E0; ctx->int_enable = 0;
    spu_wrch(ctx, MFC_LSA, SPL(B32(q + 0x4C)));
    spu_wrch(ctx, MFC_EAL, SPL(B32(e + 16)));
    spu_wrch(ctx, MFC_Size, SPL((cnt + 15u) & 0x1FFF0u));
    spu_wrch(ctx, MFC_TagID, SPL(B32(q + 0x54)));
    spu_wrch(ctx, MFC_Cmd, SPL(64));
    ctx->int_enable = 1;
}
/* called by the region code at the heads of 0x4D60 and 0x4DF8 (spu_regions.py loop=...), registers in and out as named there */
u128 j205_walk(spu_context* ctx);
u128 j205_walk(spu_context* ctx)
{
    j205_planes P; int havep = 0;
    uint8_t* const ls = SPU_LS_BASE(ctx);
    const uint32_t sp = ctx->gpr[1]._u32[0];
    const int lists = j205_on(5) && !(sp & 15u) && sp < SPU_LS_SIZE - 0x400u && ctx->gpr[91]._u32[0] == 0x8370u;
    for (;;) {
        if (ctx->gpr[82]._u32[0] < ctx->gpr[84]._u32[0]) {
            j205_loop(ctx, &P, &havep);
            if (ctx->gpr[82]._u32[0] < ctx->gpr[84]._u32[0]) break;
        }
        if (!lists || j205_irq(ctx)) break;
        uint32_t s95 = ctx->gpr[95]._u32[0], n = B32(ls + 0x8370);
        if (s95 > 1u) break;
        const uint32_t slot = sp + 0xE0u + 96u * s95;
        if (!(ctx->gpr[105]._u32[0] & 255u)) {          /* nothing fetched ahead */
            if (!n) break;
            j205_fetch(ctx, ls, slot, --n);
        }
        ctx->gpr[105] = SPL(0);
        if (n) { j205_fetch(ctx, ls, sp + 0xE0u + 96u * (1u - s95), --n); ctx->gpr[105] = SPL(1); }
        const uint8_t* const q = ls + slot;
        memcpy(ls + sp + 0xA0u, q, 64);
        ctx->gpr[92] = SPL(B32(q + 0x40)); ctx->gpr[93] = SPL(B32(q + 0x44)); ctx->gpr[94] = SPL(B32(q + 0x48));
        ctx->gpr[90] = SPL(q[0x58]);
        const uint32_t mask = 1u << (B32(q + 0x54) & 31u);
        ctx->pc = 0x5010;
        for (;;) {
            ctx->int_enable = 0;
            spu_wrch(ctx, MFC_WrTagMask, SPL(mask));
            spu_wrch(ctx, MFC_WrTagUpdate, SPL(1));
            const u128 st = spu_rdch(ctx, MFC_RdTagStat);
            ctx->int_enable = 1;
            if (st._u32[0] == mask) break;
        }
        const uint32_t c = B32(q + 0x4C);
        ctx->gpr[82] = SPL(c); ctx->gpr[84] = SPL(c + B32(q + 0x50)); ctx->gpr[95] = SPL(1u - s95);
    }
    return ctx->gpr[82];
}

__attribute__((constructor)) static void j205_register(void)
{
    spu_native_register(J205_IMAGE, 0x55B0u, j205_matrix);
    spu_native_register(J205_IMAGE, 0x7AE0u, j205_decode);
    spu_native_register(J205_IMAGE, 0x7598u, j205_xform);
    spu_native_register(J205_IMAGE, 0x4778u, j205_visible);
}
