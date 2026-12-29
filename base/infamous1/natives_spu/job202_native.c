/* inFamous 1: job 202 (jobmod_2e6aac472eee_ec2c0, image 202), the crowd/mesh cull routine 0xF400, natively.
 *
 * 0xF400(r3 = triangle list, r4 = header quad {ntri, nvert, kept, ..}, r5 = transform block, r6 = optional
 * 4x4 matrix (r6 <= 0: identity), r7 = flags pointer, r8 = vertex output, r9 = >0: tail-call 0xFED8,
 * r10 = vertex input). Header word 0 = 0: returns at once.
 *   loop 1 (0xF620, software pipelined, 4 vertices a turn): each vertex (x, y, z) through the combined
 *     matrices -> {x/w - 1/64, y/w - 1/64, near mask, far mask} at r8 + 16 v (1/w: frest + fi + one Newton
 *     step); the vertex count is rounded up to 4 (the pad vertices are computed and stored too).
 *   the frame (r1 - 320: back chain, r80..r97, r0 at old sp + 16) is written as the SPU code saves it.
 *   loop 2 (0xF8C0 variant 1 / 0xFB10 variant 2, chosen by header byte 0 of r5: 1 or 5 = variant 2):
 *     each 8-byte triangle record (3 halfword vertex indices) is tested -- degenerate or sub-pixel,
 *     back-facing (unless the flag byte at r7 says two-sided), all three vertices near- or far-clipped,
 *     off screen -- and the kept ones are compacted in place at r3 (8 bytes each, written a quad at a
 *     time exactly as the SPU's shufb merge does, dropped records included); header word 2 = kept count.
 *   then `bi` to 0xFED8 (r9 > 0 and something kept) or back to the caller.
 * Handled here: variant 1 with r9 <= 0. Variant 2, the 0xFED8 tail and the odd cases (no vertices, an
 * interrupt pending, an unaligned stack) decline: the translated code runs.
 * Every float operation uses the helper the translated code uses (round toward zero, FTZ/DAZ: bit-exact);
 * the triangle records are read a chunk (4 records) ahead of the writes, as the pipelined loop reads them.
 * Validated with the job replay (work/inf1/jobrec/j202only, crowd202; PS3_JOBREC_RET=0x3258).
 *
 * PS3_NATIVE_J202=0: off; =check: compare with the translated code on every call (j202_check). PS3_NATIVE_J202_STATS=1: counts (taken / declined by reason) at each power of two
 * calls and every 2^16.
 * PS3_SPU_NATIVE=0: every rewrite off. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <x86intrin.h>

#include "spu_context.h"
#include "spu_helpers.h"

int spu_native_register(int image_id, uint32_t addr, int (*fn)(spu_context*));

#define J202_IMAGE 202

static int s_on = -1, s_stats, s_irq, s_check, s_tail, s_simd, s_simd8;
static __attribute__((noinline, cold)) int j202_init(void)
{
    const char* e = getenv("PS3_NATIVE_J202");
    const int on = !(e && e[0] == '0');
    s_check = e && e[0] == 'c';
    const char* s = getenv("PS3_NATIVE_J202_STATS");
    s_stats = s && s[0] == '1';
    const char* q = getenv("PS3_NATIVE_J202_IRQ");
    s_irq = q && q[0] == '1';
    const char* t = getenv("PS3_NATIVE_J202_TAIL");
    s_tail = !(t && t[0] == '0');
    const char* v = getenv("PS3_NATIVE_J202_SIMD");
    s_simd = !(v && v[0] == '0');
    const char* v8 = getenv("PS3_NATIVE_J202_SIMD8");
    s_simd8 = s_simd && !(v8 && v8[0] == '0');
    __atomic_store_n(&s_on, on, __ATOMIC_RELAXED);
    return on;
}
static inline int j202_on(void)
{
    int m = __atomic_load_n(&s_on, __ATOMIC_RELAXED);
    if (__builtin_expect(m < 0, 0)) m = j202_init();
    return m;
}

enum { ST_TAKEN, ST_EMPTY, ST_V2, ST_TAIL, ST_NOVERT, ST_IRQ, ST_SP, ST_OFF, ST_N };
static long s_count[ST_N];
static unsigned long long s_run_cyc;   /* PS3_NATIVE_J202_STATS: TSC cycles inside j202_run, all calls */
static __attribute__((noinline, cold)) void j202_stat(int k)
{
    static const char* name[ST_N] = { "taken", "empty", "variant2", "tail_FED8", "no_vertices", "irq", "sp", "off" };
    long n = __atomic_add_fetch(&s_count[k], 1, __ATOMIC_RELAXED);
    long tot = 0;
    for (int i = 0; i < ST_N; i++) tot += __atomic_load_n(&s_count[i], __ATOMIC_RELAXED);
    (void)n;
    if ((tot & (tot - 1)) == 0 || (tot & 0xFFFF) == 0) {
        fprintf(stderr, "[j202] %ld calls:", tot);
        for (int i = 0; i < ST_N; i++) fprintf(stderr, " %s %ld", name[i], __atomic_load_n(&s_count[i], __ATOMIC_RELAXED));
        fprintf(stderr, "; native %.0f Mcycles total\n", __atomic_load_n(&s_run_cyc, __ATOMIC_RELAXED) / 1e6);
    }
}
#define STAT(k) do { if (__builtin_expect(s_stats, 0)) j202_stat(k); } while (0)

static inline u128 V4(uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    u128 v; v._u32[0] = a; v._u32[1] = b; v._u32[2] = c; v._u32[3] = d; return v;
}
static inline u128 SPL(uint32_t a) { return V4(a, a, a, a); }
static inline u128 SELB(u128 a, u128 b, u128 m)   /* the SPU's selb: bits of b where m is set, else a */
{
    u128 r; for (int i = 0; i < 4; i++) r._u32[i] = (b._u32[i] & m._u32[i]) | (a._u32[i] & ~m._u32[i]); return r;
}
static inline u128 ANDC(u128 a, uint32_t m) { u128 r; for (int i = 0; i < 4; i++) r._u32[i] = a._u32[i] & ~m; return r; }
static inline u128 RD(spu_context* ctx, uint32_t a) { return spu_ls_read128(ctx, a & SPU_LS_MASK & ~15u); }
static inline void WR(spu_context* ctx, uint32_t a, u128 v) { spu_ls_write128(ctx, a & SPU_LS_MASK & ~15u, v); }

/* row R times the 4x4 matrix B (rows B[0..3]), lane j: ((R0 B0j + R1 B1j) + R2 B2j) + R3 B3j as fm/fma */
static inline u128 rowmul(u128 R, const u128* B)
{
    u128 t = spu_fm_lean(SPL(R._u32[0]), B[0]);
    t = spu_fma_lean(SPL(R._u32[1]), B[1], t);
    t = spu_fma_lean(SPL(R._u32[2]), B[2], t);
    return spu_fma_lean(SPL(R._u32[3]), B[3], t);
}
/* c3 + c0 x + c1 y + c2 z in the SPU's order (fma(c2, z, fma(c1, y, fma(c0, x, c3)))), 4 vertices a lane */
static inline u128 dot3(u128 c, u128 x, u128 y, u128 z)
{
    return spu_fma_lean(SPL(c._u32[2]), z, spu_fma_lean(SPL(c._u32[1]), y, spu_fma_lean(SPL(c._u32[0]), x, SPL(c._u32[3]))));
}

/* ---- loop 1: the vertices ---- */
static void j202_vertices(spu_context* ctx, uint32_t nv, uint32_t r5, uint32_t r6, uint32_t r8, uint32_t r10)
{
    const u128 H5 = RD(ctx, r5);
    const u128 A1 = RD(ctx, r5 + 16), A2 = RD(ctx, r5 + 32), A3 = RD(ctx, r5 + 48);
    const u128 Q = RD(ctx, r5 + 64), P = RD(ctx, r5 + 80);
    u128 B[4];
    for (int i = 0; i < 4; i++) {
        if ((int32_t)r6 > 0) B[i] = RD(ctx, r6 + 16u * i);
        else { B[i] = SPL(0); B[i]._u32[i] = 0x3F800000u; }
    }
    const uint32_t b0 = H5._u32[0] >> 24;
    const u128 k0 = spu_fa_lean(SPL(((b0 | 4u) == 5u) ? 0x3EA00000u : 0x3F000000u), SPL(b0 ? 0xBE80BE80u : 0u));
    const u128 kx = spu_fa_lean(k0, SPL(P._u32[1])), sx = spu_fa_lean(SPL(0), SPL(P._u32[0]));
    const u128 ky = spu_fa_lean(k0, SPL(P._u32[3])), sy = spu_fa_lean(SPL(0), SPL(P._u32[2]));
    const u128 W = rowmul(Q, B);
    const u128 Xc = spu_fma_lean(kx, W, spu_fm_lean(rowmul(A1, B), sx));
    const u128 Yc = spu_fma_lean(ky, W, spu_fm_lean(sy, rowmul(A2, B)));
    const u128 Zc = rowmul(A3, B);
    const u128 one = SPL(0x3F800000u), c64 = SPL(0x3C800000u);
    const uint32_t nblk = (nv + 3u) >> 2;
    for (uint32_t b = 0; b < nblk; b++) {
        const uint32_t in = r10 + 64u * b, out = r8 + 64u * b;
        const u128 v0 = RD(ctx, in), v1 = RD(ctx, in + 16), v2 = RD(ctx, in + 32), v3 = RD(ctx, in + 48);
        const u128 x = V4(v0._u32[0], v1._u32[0], v2._u32[0], v3._u32[0]);
        const u128 y = V4(v0._u32[1], v1._u32[1], v2._u32[1], v3._u32[1]);
        const u128 z = V4(v0._u32[2], v1._u32[2], v2._u32[2], v3._u32[2]);
        const u128 w = dot3(W, x, y, z);
        const u128 aw = ANDC(w, 0x80000000u);
        const u128 e = spu_fi(w, spu_frest(aw));
        const u128 rcp = spu_fma_lean(e, spu_fnms_lean(e, w, one), e);
        const u128 ox = spu_fms_lean(rcp, dot3(Xc, x, y, z), c64);
        const u128 oy = spu_fms_lean(dot3(Yc, x, y, z), rcp, c64);
        const u128 dz = dot3(Zc, x, y, z);
        u128 nw; for (int i = 0; i < 4; i++) nw._u32[i] = w._u32[i] | 0x80000000u;
        const u128 near = spu_fcgt_lean(nw, dz), far = spu_fcgt_lean(dz, aw);
        for (int k = 0; k < 4; k++)
            WR(ctx, out + 16u * k, V4(ox._u32[k], oy._u32[k], near._u32[k], far._u32[k]));
    }
}

/* ---- loop 2, variant 1: test and compact the triangles ---- */
static uint32_t j202_tris_v1(spu_context* ctx, uint32_t n, uint32_t r3, uint32_t r5, uint32_t r7, uint32_t r8)
{
    const u128 H5 = RD(ctx, r5);
    const uint32_t b0 = H5._u32[0] >> 24;
    const uint32_t smallmask = b0 ? 0xFFFFFFFFu : 0xFFFFFFFEu;
    const uint32_t flip = (int8_t)(H5._u32[0] >> 16) > 0 ? 0x80000000u : 0u;
    const u128 wv = spu_fs_lean(spu_csflt(SPL(H5._u32[2] & 0xFFFFu), 155), spu_csflt(SPL(H5._u32[2] >> 16), 155));
    const u128 hv = spu_fs_lean(spu_csflt(SPL(H5._u32[3] & 0xFFFFu), 155), spu_csflt(SPL(H5._u32[3] >> 16), 155));
    int twosided = 0;
    if ((int32_t)r7 > 0) twosided = (int8_t)(RD(ctx, r7)._u32[0] >> 24) > 0;
    const u128 eps23 = SPL(0x34000000u), eps46 = SPL(0x28800000u), pad = SPL(0x3D000000u);

    uint32_t out = 0;
    uint32_t a0 = 0, a1 = 0;   /* the first two words of the last quad written (the SPU's merge register) */
    const uint32_t nch = (n + 3u) >> 2;
    for (uint32_t c = 0; c < nch; c++) {
        const u128 q1 = RD(ctx, r3 + 32u * c), q2 = RD(ctx, r3 + 32u * c + 16u);
        uint32_t ia[4], ib[4], ic[4];
        {   /* quad 1: shlhi 4 (each halfword) */
            uint32_t s[4];
            for (int k = 0; k < 4; k++) {
                const uint32_t w = q1._u32[k];
                s[k] = ((w >> 16 << 4) & 0xFFFFu) << 16 | ((w << 4) & 0xFFFFu);
            }
            ia[0] = s[0] >> 16; ib[0] = s[0]; ic[0] = s[0] << 16 | s[1] >> 16;
            ia[1] = s[2] >> 16; ib[1] = s[2]; ic[1] = s[2] << 16 | s[3] >> 16;
        }
        {   /* quad 2: shlqbii 4 (the whole quad) */
            uint32_t s[4];
            for (int k = 0; k < 4; k++) s[k] = q2._u32[k] << 4 | (k < 3 ? q2._u32[k + 1] >> 28 : 0u);
            ia[2] = s[0] >> 16; ib[2] = s[0]; ic[2] = s[0] << 16 | s[1] >> 16;
            ia[3] = s[2] >> 16; ib[3] = s[2]; ic[3] = s[2] << 16 | s[3] >> 16;
        }
        u128 A[4], Bv[4], C[4];
        for (int k = 0; k < 4; k++) { A[k] = RD(ctx, r8 + ia[k]); Bv[k] = RD(ctx, r8 + ib[k]); C[k] = RD(ctx, r8 + ic[k]); }
#define LANE(arr, f) V4(arr[0]._u32[f], arr[1]._u32[f], arr[2]._u32[f], arr[3]._u32[f])
        const u128 ax = LANE(A, 0), ay = LANE(A, 1), bx = LANE(Bv, 0), by = LANE(Bv, 1), cx = LANE(C, 0), cy = LANE(C, 1);
#undef LANE
        const u128 d1 = spu_fs_lean(cy, ay), d2 = spu_fs_lean(by, ay), d3 = spu_fs_lean(cx, ax), d4 = spu_fs_lean(bx, ax);
        const u128 sum = spu_fa_lean(spu_fa_lean(ANDC(d1, 0x80000000u), ANDC(d2, 0x80000000u)),
                                     spu_fa_lean(ANDC(d3, 0x80000000u), ANDC(d4, 0x80000000u)));
        const u128 e = spu_fma_lean(sum, eps23, eps46);
        const u128 area = spu_fma_lean(d3, d2, spu_fnms_lean(d4, d1, e));
        const u128 gx = spu_fcgt_lean(ax, bx), gy = spu_fcgt_lean(ay, by);
        const u128 mx = SELB(bx, ax, gx), my = SELB(by, ay, gy);
        const u128 xmax = spu_fa_lean(SELB(mx, cx, spu_fcgt_lean(cx, mx)), pad);
        const u128 ymax = spu_fa_lean(SELB(my, cy, spu_fcgt_lean(cy, my)), pad);
        const u128 lx = SELB(ax, bx, gx), ly = SELB(ay, by, gy);
        const u128 xmin = SELB(cx, lx, spu_fcgt_lean(cx, lx)), ymin = SELB(cy, ly, spu_fcgt_lean(cy, ly));
        const u128 ixmax = spu_cflts(xmax, 172), ixmin = spu_cflts(xmin, 172);
        const u128 iymax = spu_cflts(ymax, 172), iymin = spu_cflts(ymin, 172);
        const u128 offx = spu_fcgt_lean(xmin, wv), offy = spu_fcgt_lean(ymin, hv);
        for (int k = 0; k < 4; k++) {
            const uint32_t eq = e._u32[k] == area._u32[k] ? 0xFFFFFFFFu : 0u;
            const uint32_t dx = ixmin._u32[k] - (ixmax._u32[k] & smallmask);
            const uint32_t dy = iymin._u32[k] - (iymax._u32[k] & smallmask);
            const uint32_t s0 = (eq | ~(dx & dy)) >> 24;
            const uint32_t s1 = twosided ? 0u : (area._u32[k] ^ flip) >> 24;
            const uint32_t na = A[k]._u32[2] >> 24, nb = Bv[k]._u32[2] >> 24, nc = C[k]._u32[2] >> 24;
            const uint32_t N = na << 24 | nb << 16 | nc << 8 | na;
            const uint32_t nm = (N - 1u > 0xFFFFFFFDu) ? 0xFFFFFFFFu : 0u;
            const uint32_t s2 = N == 0xFFFFFFFFu ? 0xFFu : 0u;
            const uint32_t s3 = (Bv[k]._u32[3] & A[k]._u32[3] & C[k]._u32[3]) >> 24;
            const uint32_t X = s0 << 24 | s1 << 16 | s2 << 8 | s3;
            const uint32_t Z = (xmax._u32[k] >> 24) << 24 | (ymax._u32[k] >> 24) << 16 |
                               (offx._u32[k] >> 24) << 8 | (offy._u32[k] >> 24);
            const uint32_t Y = ((nm | 0xFF00FFFFu) & X) | Z;
            const int keep = (Y & 0x80808080u) == 0 && 4u * c + (uint32_t)k < n;
            /* the merge: the record (8 bytes) and the first 8 bytes of the previous quad, written whole */
            const u128 src = k < 2 ? q1 : q2;
            const uint32_t w0 = src._u32[(k & 1) * 2], w1 = src._u32[(k & 1) * 2 + 1];
            const u128 qv = (out & 8u) ? V4(a0, a1, w0, w1) : V4(w0, w1, a0, a1);
            a0 = qv._u32[0]; a1 = qv._u32[1];
            WR(ctx, r3 + out, qv);
            if (keep) out += 8u;
        }
    }
    return out;
}

/* ---- the same two loops in host SIMD registers (the default; PS3_NATIVE_J202_SIMD=0 = the forms above) ----
 * Every float op is the helpers' RZ form (spu__xrz_*: the host op under the SPU thread's round-toward-zero +
 * FTZ + DAZ MXCSR, the +0 rule, the exact path for a lane at the range's edge), on __m128i instead of u128. */
#define XPS(x) _mm_castsi128_ps(x)
#define XSI(x) _mm_castps_si128(x)
static inline __m128i xbsw(__m128i v) { return _mm_shuffle_epi8(v, _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12)); }
static inline __m128i xld(const spu_context* ctx, uint32_t a) { return xbsw(_mm_loadu_si128((const __m128i*)(ctx->ls + (a & (SPU_LS_MASK & ~15u))))); }
static inline void xst(spu_context* ctx, uint32_t a, __m128i v) { _mm_storeu_si128((__m128i*)(ctx->ls + (a & (SPU_LS_MASK & ~15u))), xbsw(v)); }
static inline __m128i xfa(__m128i a, __m128i b)
{
    __m128 x = XPS(a); __asm__("" : "+x"(x));
    int ok; __m128i r = spu__xrz_out(XSI(_mm_add_ps(x, XPS(b))), &ok);
    if (__builtin_expect(!ok, 0)) r = spu__xv_fa_slow(a, b, 0);
    return r;
}
static inline __m128i xfs(__m128i a, __m128i b)
{
    __m128 x = XPS(a); __asm__("" : "+x"(x));
    int ok; __m128i r = spu__xrz_out(XSI(_mm_add_ps(x, XPS(_mm_xor_si128(b, _mm_set1_epi32((int)0x80000000u))))), &ok);
    if (__builtin_expect(!ok, 0)) r = spu__xv_fa_slow(a, b, 0x80000000u);
    return r;
}
static inline __m128i xfm(__m128i a, __m128i b)
{
    __m128 x = XPS(a); __asm__("" : "+x"(x));
    int ok; __m128i r = spu__xrz_out(XSI(_mm_mul_ps(x, XPS(b))), &ok);
    if (__builtin_expect(!ok, 0)) r = spu__xv_fm_slow(a, b);
    return r;
}
static inline __m128i xfma_(__m128i a, __m128i b, __m128i c, uint32_t negp, uint32_t negc)
{
    __m128 x = XPS(_mm_xor_si128(a, _mm_set1_epi32((int)negp))); __asm__("" : "+x"(x));
    const __m128 z = XPS(_mm_xor_si128(c, _mm_set1_epi32((int)negc)));
    int ok; __m128i r = spu__xrz_out(XSI(spu__xfma_rz(x, XPS(b), z)), &ok);
    if (__builtin_expect(!ok, 0)) r = spu__xv_fma_slow(a, b, c, negp, negc);
    return r;
}
#define xfma(a, b, c)  xfma_(a, b, c, 0, 0)
#define xfms(a, b, c)  xfma_(a, b, c, 0, 0x80000000u)
#define xfnms(a, b, c) xfma_(a, b, c, 0x80000000u, 0)
static inline __m128i xfcgt(__m128i a, __m128i b) { return _mm_cmpgt_epi32(spu__xln_key(a), spu__xln_key(b)); }
static inline __m128i xsel(__m128i a, __m128i b, __m128i m) { return _mm_or_si128(_mm_and_si128(m, b), _mm_andnot_si128(m, a)); }
static inline __m128i xspl(uint32_t v) { return _mm_set1_epi32((int)v); }
static inline __m128i xu(u128 v) { return spu__xl(v); }
static inline void xtr4(__m128i* a, __m128i* b, __m128i* c, __m128i* d)   /* 4x4 word transpose */
{
    const __m128i t0 = _mm_unpacklo_epi32(*a, *b), t1 = _mm_unpacklo_epi32(*c, *d);
    const __m128i t2 = _mm_unpackhi_epi32(*a, *b), t3 = _mm_unpackhi_epi32(*c, *d);
    *a = _mm_unpacklo_epi64(t0, t1); *b = _mm_unpackhi_epi64(t0, t1);
    *c = _mm_unpacklo_epi64(t2, t3); *d = _mm_unpackhi_epi64(t2, t3);
}
static inline __m128i xdot3(const __m128i* c, __m128i x, __m128i y, __m128i z)   /* c: the 4 splatted coefficients */
{
    return xfma(c[2], z, xfma(c[1], y, xfma(c[0], x, c[3])));
}

/* The same ops without the per-op range branch: the lanes whose result is not below FLT_MAX in magnitude
 * are OR-ed into *bad; a block with any redoes itself with the checked ops above (same bits either way). */
/* |s| >= FLT_MAX: spu__xrz_out redoes those too (an SPU result past FLT_MAX comes out as FLT_MAX in RZ) */
static inline __m128i xbad(__m128i s) { return _mm_cmpgt_epi32(_mm_and_si128(s, _mm_set1_epi32(0x7FFFFFFF)), _mm_set1_epi32(0x7F7FFFFE)); }
static inline __m128i ufa(__m128i a, __m128i b, __m128i* bad)
{
    __m128 x = XPS(a); __asm__("" : "+x"(x));
    const __m128i r = XSI(_mm_add_ps(x, XPS(b))); *bad = _mm_or_si128(*bad, xbad(r)); return spu__xflush(r);
}
static inline __m128i ufs(__m128i a, __m128i b, __m128i* bad)
{
    __m128 x = XPS(a); __asm__("" : "+x"(x));
    const __m128i r = XSI(_mm_sub_ps(x, XPS(b))); *bad = _mm_or_si128(*bad, xbad(r)); return spu__xflush(r);
}
static inline __m128i ufma_(__m128i a, __m128i b, __m128i c, uint32_t negp, uint32_t negc, __m128i* bad)
{
    __m128 x = XPS(_mm_xor_si128(a, _mm_set1_epi32((int)negp))); __asm__("" : "+x"(x));
    const __m128 z = XPS(_mm_xor_si128(c, _mm_set1_epi32((int)negc)));
    const __m128i r = XSI(spu__xfma_rz(x, XPS(b), z)); *bad = _mm_or_si128(*bad, xbad(r)); return spu__xflush(r);
}
/* frest, the four lanes at once (spu_frest's table and exponent rule) */
static inline __m128i xfrest(__m128i a)
{
    const __m128i e = _mm_and_si128(_mm_srli_epi32(a, 23), _mm_set1_epi32(0xFF));
    const __m128i idx = _mm_and_si128(_mm_srli_epi32(a, 18), _mm_set1_epi32(0x1F));
    const __m128i f = _mm_and_si128(_mm_i32gather_epi32((const int*)spu_frest_fraction_lut, idx, 4), _mm_set1_epi32(0x7FFFFF));
    __m128i re = _mm_sub_epi32(_mm_set1_epi32(253), e);
    re = _mm_andnot_si128(_mm_cmpgt_epi32(e, _mm_set1_epi32(252)), re);              /* exp >= 253 -> 0 */
    re = _mm_or_si128(re, _mm_and_si128(_mm_cmpeq_epi32(e, _mm_setzero_si128()), _mm_set1_epi32(255)));  /* exp 0 -> 255 */
    return _mm_or_si128(_mm_or_si128(_mm_and_si128(a, _mm_set1_epi32((int)0x80000000u)), _mm_slli_epi32(re, 23)), f);
}
static inline __m128i xfi(__m128i a, __m128i b) { return spu__xl(spu_fi(spu__xs(a), spu__xs(b))); }

/* one block of 4 vertices: x, y, z (lanes = vertices) -> the 4 output words of each, lanes = vertices */
#define VB_FMA(a, b, c)  (chk ? xfma(a, b, c) : ufma_(a, b, c, 0, 0, bad))
#define VB_FMS(a, b, c)  (chk ? xfms(a, b, c) : ufma_(a, b, c, 0, 0x80000000u, bad))
#define VB_FNMS(a, b, c) (chk ? xfnms(a, b, c) : ufma_(a, b, c, 0x80000000u, 0, bad))
#define VB_DOT(cf) VB_FMA(cf[2], z, VB_FMA(cf[1], y, VB_FMA(cf[0], x, cf[3])))
static inline __attribute__((always_inline)) void j202_vblock(__m128i x, __m128i y, __m128i z, const __m128i* cw, const __m128i* cx,
                                                              const __m128i* cy, const __m128i* cz, __m128i* o, int chk, __m128i* bad)
{
    const __m128i one = xspl(0x3F800000u), c64 = xspl(0x3C800000u), sgn = xspl(0x80000000u);
    const __m128i w = VB_DOT(cw);
    const __m128i aw = _mm_andnot_si128(sgn, w);
    const __m128i e = xfi(w, xfrest(aw));
    const __m128i rcp = VB_FMA(e, VB_FNMS(e, w, one), e);
    o[0] = VB_FMS(rcp, VB_DOT(cx), c64);
    o[1] = VB_FMS(VB_DOT(cy), rcp, c64);
    const __m128i dz = VB_DOT(cz);
    o[2] = xfcgt(_mm_or_si128(w, sgn), dz);
    o[3] = xfcgt(dz, aw);
}

/* ---- (2026-12-20) the vertex loop 8 lanes wide: two blocks of 4 vertices in one 256-bit register.
 * The same ops as j202_vblock lane for lane (the host op under the RZ MXCSR, the +0 rule, a block pair with
 * any lane at |r| >= FLT_MAX redone by the checked 128-bit path); frest and fi as xfrest / spu_fi. */
typedef __m256i Y8;
static inline Y8 y8s(uint32_t v) { return _mm256_set1_epi32((int)v); }
static inline Y8 y8flush(Y8 x) { return _mm256_andnot_si256(_mm256_cmpeq_epi32(_mm256_and_si256(x, y8s(0x7F800000u)), _mm256_setzero_si256()), x); }
static inline Y8 y8bad(Y8 s) { return _mm256_cmpgt_epi32(_mm256_and_si256(s, y8s(0x7FFFFFFFu)), y8s(0x7F7FFFFEu)); }
static inline Y8 y8fma_(Y8 a, Y8 b, Y8 c, uint32_t negp, uint32_t negc, Y8* bad)
{
    __m256 x = _mm256_castsi256_ps(_mm256_xor_si256(a, y8s(negp))); __asm__("" : "+x"(x));
    const __m256 z = _mm256_castsi256_ps(_mm256_xor_si256(c, y8s(negc)));
    const Y8 r = _mm256_castps_si256(_mm256_fmadd_ps(x, _mm256_castsi256_ps(b), z));
    *bad = _mm256_or_si256(*bad, y8bad(r));
    return y8flush(r);
}
static inline Y8 y8key(Y8 x) { const Y8 f = y8flush(x); return _mm256_xor_si256(f, _mm256_srli_epi32(_mm256_srai_epi32(f, 31), 1)); }
static inline Y8 y8fcgt(Y8 a, Y8 b) { return _mm256_cmpgt_epi32(y8key(a), y8key(b)); }
static inline Y8 y8frest(Y8 a)
{
    const Y8 e = _mm256_and_si256(_mm256_srli_epi32(a, 23), y8s(0xFF));
    const Y8 idx = _mm256_and_si256(_mm256_srli_epi32(a, 18), y8s(0x1F));
    /* the 32-entry table from registers (a gather is microcoded and slow on Zen/Zen+) */
    const Y8 t0 = _mm256_loadu_si256((const __m256i*)spu_frest_fraction_lut), t1 = _mm256_loadu_si256((const __m256i*)spu_frest_fraction_lut + 1);
    const Y8 t2 = _mm256_loadu_si256((const __m256i*)spu_frest_fraction_lut + 2), t3 = _mm256_loadu_si256((const __m256i*)spu_frest_fraction_lut + 3);
    const Y8 b3 = _mm256_slli_epi32(idx, 28), b4 = _mm256_slli_epi32(idx, 27);   /* idx bit 3 / bit 4 to the sign */
    const Y8 p01 = _mm256_castps_si256(_mm256_blendv_ps(_mm256_castsi256_ps(_mm256_permutevar8x32_epi32(t0, idx)),
                                                        _mm256_castsi256_ps(_mm256_permutevar8x32_epi32(t1, idx)), _mm256_castsi256_ps(b3)));
    const Y8 p23 = _mm256_castps_si256(_mm256_blendv_ps(_mm256_castsi256_ps(_mm256_permutevar8x32_epi32(t2, idx)),
                                                        _mm256_castsi256_ps(_mm256_permutevar8x32_epi32(t3, idx)), _mm256_castsi256_ps(b3)));
    const Y8 f = _mm256_and_si256(_mm256_castps_si256(_mm256_blendv_ps(_mm256_castsi256_ps(p01), _mm256_castsi256_ps(p23),
                                                                       _mm256_castsi256_ps(b4))), y8s(0x7FFFFF));
    Y8 re = _mm256_sub_epi32(y8s(253), e);
    re = _mm256_andnot_si256(_mm256_cmpgt_epi32(e, y8s(252)), re);
    re = _mm256_or_si256(re, _mm256_and_si256(_mm256_cmpeq_epi32(e, _mm256_setzero_si256()), y8s(255)));
    return _mm256_or_si256(_mm256_or_si256(_mm256_and_si256(a, y8s(0x80000000u)), _mm256_slli_epi32(re, 23)), f);
}
static inline Y8 y8fi(Y8 a, Y8 est)   /* spu_fi's x86 form, 8 lanes */
{
    const Y8 y = _mm256_and_si256(a, y8s(0x7FFFF));
    const Y8 hi = _mm256_slli_epi32(_mm256_and_si256(_mm256_srli_epi32(est, 10), y8s(0x1FFF)), 19);
    const Y8 p = _mm256_mullo_epi32(_mm256_and_si256(est, y8s(0x3FF)), y);
    const Y8 d = _mm256_sub_epi32(hi, p);
    const Y8 bias = y8s(0x80000000u);
    const Y8 brw = _mm256_cmpgt_epi32(_mm256_xor_si256(p, bias), _mm256_xor_si256(hi, bias));
    const Y8 frac = _mm256_and_si256(_mm256_blendv_epi8(_mm256_srli_epi32(d, 9), _mm256_srli_epi32(d, 8), brw), y8s(0x7FFFFF));
    const Y8 e = _mm256_and_si256(_mm256_srli_epi32(est, 23), y8s(0xFF));
    const Y8 e2 = _mm256_add_epi32(e, brw);
    const Y8 zero = _mm256_or_si256(_mm256_cmpeq_epi32(e, _mm256_setzero_si256()), _mm256_cmpeq_epi32(e2, _mm256_setzero_si256()));
    const Y8 res = _mm256_or_si256(_mm256_and_si256(est, bias), _mm256_or_si256(_mm256_slli_epi32(e2, 23), frac));
    return _mm256_andnot_si256(zero, res);
}
static inline void y8tr4(Y8* a, Y8* b, Y8* c, Y8* d)   /* 4x4 word transpose in each 128-bit half */
{
    const Y8 t0 = _mm256_unpacklo_epi32(*a, *b), t1 = _mm256_unpacklo_epi32(*c, *d);
    const Y8 t2 = _mm256_unpackhi_epi32(*a, *b), t3 = _mm256_unpackhi_epi32(*c, *d);
    *a = _mm256_unpacklo_epi64(t0, t1); *b = _mm256_unpackhi_epi64(t0, t1);
    *c = _mm256_unpacklo_epi64(t2, t3); *d = _mm256_unpackhi_epi64(t2, t3);
}
/* ---- (2026-12-27) what the triangle loop (j202_tris_f) takes from a vertex, made with it: a flag byte (1 near, 2 far,
 * 4 x + pad < 0, 8 y + pad < 0, 16 x > width, 32 y > height), the integer box words, x and y. */
#define J2_MAXV 4096u
static SPU_THREAD_LOCAL struct { __attribute__((aligned(32))) int32_t b[J2_MAXV + 8][4]; uint64_t xy[J2_MAXV + 8]; uint8_t f[J2_MAXV + 8]; } t_j2;
typedef struct { __m256 wv, hv; Y8 bad; int on; } J2S;
#define Y8P(v) _mm256_castsi256_ps(v)
#define Y8I(v) _mm256_castps_si256(v)
/* 8 vertices (two blocks); x, y as stored (no -0, no denormal) */
static inline __attribute__((always_inline)) void j2_side(J2S* s, uint32_t v, Y8 x, Y8 y, Y8 nr, Y8 fr)
{
    const Y8 am = y8s(0x7FFFFFFFu), lo = y8s(0x30800000u), hi = y8s(0x4E7FFFFFu), z = _mm256_setzero_si256();
    const Y8 ex = _mm256_and_si256(x, am), ey = _mm256_and_si256(y, am);
    /* each 0, or an exponent of -30..29 */
    s->bad = _mm256_or_si256(s->bad, _mm256_or_si256(_mm256_cmpgt_epi32(_mm256_max_epi32(ex, ey), hi),
                 _mm256_or_si256(_mm256_andnot_si256(_mm256_cmpeq_epi32(x, z), _mm256_cmpgt_epi32(lo, ex)), _mm256_andnot_si256(_mm256_cmpeq_epi32(y, z), _mm256_cmpgt_epi32(lo, ey)))));
    const __m256 pad = Y8P(y8s(0x3D000000u)), xp = _mm256_add_ps(Y8P(x), pad), yp = _mm256_add_ps(Y8P(y), pad);
    Y8 f = _mm256_or_si256(_mm256_and_si256(nr, y8s(1)), _mm256_and_si256(fr, y8s(2)));
    f = _mm256_or_si256(f, _mm256_or_si256(_mm256_slli_epi32(_mm256_srli_epi32(Y8I(xp), 31), 2), _mm256_slli_epi32(_mm256_srli_epi32(Y8I(yp), 31), 3)));
    f = _mm256_or_si256(f, _mm256_or_si256(_mm256_and_si256(Y8I(_mm256_cmp_ps(Y8P(x), s->wv, _CMP_GT_OQ)), y8s(16)), _mm256_and_si256(Y8I(_mm256_cmp_ps(Y8P(y), s->hv, _CMP_GT_OQ)), y8s(32))));
    __m128i f8 = _mm_packs_epi32(_mm256_castsi256_si128(f), _mm256_extracti128_si256(f, 1)); f8 = _mm_packus_epi16(f8, f8);
    _mm_storel_epi64((__m128i*)(t_j2.f + v), f8);
    const Y8 l = _mm256_unpacklo_epi32(x, y), h = _mm256_unpackhi_epi32(x, y);
    _mm_storeu_si128((__m128i*)(t_j2.xy + v), _mm256_castsi256_si128(l)); _mm_storeu_si128((__m128i*)(t_j2.xy + v + 2), _mm256_castsi256_si128(h));
    _mm_storeu_si128((__m128i*)(t_j2.xy + v + 4), _mm256_extracti128_si256(l, 1)); _mm_storeu_si128((__m128i*)(t_j2.xy + v + 6), _mm256_extracti128_si256(h, 1));
    /* cflts 172 = v * 2 (|v| < 2^30 + 1); {x + pad, y + pad, ~x, ~y} */
    const Y8 o1 = y8s(0xFFFFFFFFu);
    Y8 i0 = _mm256_cvttps_epi32(_mm256_add_ps(xp, xp)), i1 = _mm256_cvttps_epi32(_mm256_add_ps(yp, yp));
    Y8 i2 = _mm256_xor_si256(_mm256_cvttps_epi32(_mm256_add_ps(Y8P(x), Y8P(x))), o1), i3 = _mm256_xor_si256(_mm256_cvttps_epi32(_mm256_add_ps(Y8P(y), Y8P(y))), o1);
    y8tr4(&i0, &i1, &i2, &i3);
    _mm_store_si128((__m128i*)t_j2.b[v], _mm256_castsi256_si128(i0)); _mm_store_si128((__m128i*)t_j2.b[v + 1], _mm256_castsi256_si128(i1));
    _mm_store_si128((__m128i*)t_j2.b[v + 2], _mm256_castsi256_si128(i2)); _mm_store_si128((__m128i*)t_j2.b[v + 3], _mm256_castsi256_si128(i3));
    _mm_store_si128((__m128i*)t_j2.b[v + 4], _mm256_extracti128_si256(i0, 1)); _mm_store_si128((__m128i*)t_j2.b[v + 5], _mm256_extracti128_si256(i1, 1));
    _mm_store_si128((__m128i*)t_j2.b[v + 6], _mm256_extracti128_si256(i2, 1)); _mm_store_si128((__m128i*)t_j2.b[v + 7], _mm256_extracti128_si256(i3, 1));
}
#define Y8FMA(a, b, c)  y8fma_(a, b, c, 0, 0, &bad)
#define Y8FMS(a, b, c)  y8fma_(a, b, c, 0, 0x80000000u, &bad)
#define Y8FNMS(a, b, c) y8fma_(a, b, c, 0x80000000u, 0, &bad)
#define Y8DOT(cf) Y8FMA(cf[2], z, Y8FMA(cf[1], y, Y8FMA(cf[0], x, cf[3])))
/* blocks in, in+64 -> out, out+64; 0 = some lane needs the checked path (nothing written) */
static inline int j202_vblock8(spu_context* ctx, uint32_t in, uint32_t out, const Y8* cw, const Y8* cx, const Y8* cy, const Y8* cz, J2S* sd, uint32_t v0)
{
    Y8 x = _mm256_set_m128i(xld(ctx, in + 64), xld(ctx, in));
    Y8 y = _mm256_set_m128i(xld(ctx, in + 80), xld(ctx, in + 16));
    Y8 z = _mm256_set_m128i(xld(ctx, in + 96), xld(ctx, in + 32));
    Y8 t = _mm256_set_m128i(xld(ctx, in + 112), xld(ctx, in + 48));
    y8tr4(&x, &y, &z, &t);
    /* The host's FTZ | DAZ | toward-zero mode is the SPU's arithmetic but for the sign of a 0 and the end of the range: with
     * the coordinates below 2^40 (and the coefficients: sd->on is 0 or 1, else this is not called) the four sums stay below
     * 2^83, so only the reciprocal and the two results can reach it: those are checked, and the results' -0 cleared. */
    const Y8 am = y8s(0x7FFFFFFFu), one = y8s(0x3F800000u), c64 = y8s(0x3C800000u), sgn = y8s(0x80000000u);
    Y8 bad = _mm256_cmpgt_epi32(_mm256_max_epi32(_mm256_and_si256(x, am), _mm256_max_epi32(_mm256_and_si256(y, am), _mm256_and_si256(z, am))), y8s(0x53800000u));
#define L8(a, b, c) _mm256_fmadd_ps(a, b, c)
#define L8DOT(cf) L8(Y8P(cf[2]), Y8P(z), L8(Y8P(cf[1]), Y8P(y), L8(Y8P(cf[0]), Y8P(x), Y8P(cf[3]))))
    const __m256 wf = L8DOT(cw); const Y8 w = Y8I(wf);
    const Y8 aw = _mm256_and_si256(am, w);
    const Y8 ei = y8fi(w, y8frest(aw)); const __m256 e = Y8P(ei);
    const __m256 rcp = L8(e, _mm256_fnmadd_ps(e, wf, Y8P(one)), e);
    Y8 o0 = Y8I(_mm256_fmsub_ps(rcp, L8DOT(cx), Y8P(c64)));
    Y8 o1 = Y8I(_mm256_fmsub_ps(L8DOT(cy), rcp, Y8P(c64)));
    const __m256 dz = L8DOT(cz);
    bad = _mm256_or_si256(bad, _mm256_or_si256(y8bad(Y8I(rcp)), _mm256_or_si256(y8bad(o0), y8bad(o1))));
    bad = _mm256_or_si256(bad, y8bad(ei));
    o0 = y8flush(o0); o1 = y8flush(o1);
    Y8 o2 = Y8I(_mm256_cmp_ps(Y8P(_mm256_or_si256(w, sgn)), dz, _CMP_GT_OQ));
    Y8 o3 = Y8I(_mm256_cmp_ps(dz, Y8P(aw), _CMP_GT_OQ));
    if (__builtin_expect(!_mm256_testz_si256(bad, bad), 0)) return 0;
    if (sd->on) j2_side(sd, v0, o0, o1, o2, o3);
    y8tr4(&o0, &o1, &o2, &o3);
    xst(ctx, out, _mm256_castsi256_si128(o0)); xst(ctx, out + 16, _mm256_castsi256_si128(o1));
    xst(ctx, out + 32, _mm256_castsi256_si128(o2)); xst(ctx, out + 48, _mm256_castsi256_si128(o3));
    xst(ctx, out + 64, _mm256_extracti128_si256(o0, 1)); xst(ctx, out + 80, _mm256_extracti128_si256(o1, 1));
    xst(ctx, out + 96, _mm256_extracti128_si256(o2, 1)); xst(ctx, out + 112, _mm256_extracti128_si256(o3, 1));
    return 1;
}

static void j202_vertices_x(spu_context* ctx, uint32_t nv, uint32_t r5, uint32_t r6, uint32_t r8, uint32_t r10, J2S* sd)
{
    /* the coefficients, as j202_vertices makes them */
    const u128 H5 = RD(ctx, r5);
    const u128 A1 = RD(ctx, r5 + 16), A2 = RD(ctx, r5 + 32), A3 = RD(ctx, r5 + 48);
    const u128 Q = RD(ctx, r5 + 64), P = RD(ctx, r5 + 80);
    u128 B[4];
    for (int i = 0; i < 4; i++) {
        if ((int32_t)r6 > 0) B[i] = RD(ctx, r6 + 16u * i);
        else { B[i] = SPL(0); B[i]._u32[i] = 0x3F800000u; }
    }
    const uint32_t b0 = H5._u32[0] >> 24;
    const u128 k0 = spu_fa_lean(SPL(((b0 | 4u) == 5u) ? 0x3EA00000u : 0x3F000000u), SPL(b0 ? 0xBE80BE80u : 0u));
    const u128 kx = spu_fa_lean(k0, SPL(P._u32[1])), sx = spu_fa_lean(SPL(0), SPL(P._u32[0]));
    const u128 ky = spu_fa_lean(k0, SPL(P._u32[3])), sy = spu_fa_lean(SPL(0), SPL(P._u32[2]));
    const u128 W = rowmul(Q, B);
    const u128 Xc = spu_fma_lean(kx, W, spu_fm_lean(rowmul(A1, B), sx));
    const u128 Yc = spu_fma_lean(ky, W, spu_fm_lean(sy, rowmul(A2, B)));
    const u128 Zc = rowmul(A3, B);
    __m128i cw[4], cx[4], cy[4], cz[4];
    for (int i = 0; i < 4; i++) { cw[i] = xspl(W._u32[i]); cx[i] = xspl(Xc._u32[i]); cy[i] = xspl(Yc._u32[i]); cz[i] = xspl(Zc._u32[i]); }
    const uint32_t nblk = (nv + 3u) >> 2;
    uint32_t bp = 0;
    /* pairs of blocks, 8 lanes (PS3_NATIVE_J202_SIMD8=0 = 4 only) */
    if (s_simd8) {
        Y8 yw[4], yx[4], yy[4], yz[4];
        for (int i = 0; i < 4; i++) { yw[i] = _mm256_broadcastsi128_si256(cw[i]); yx[i] = _mm256_broadcastsi128_si256(cx[i]);
                                      yy[i] = _mm256_broadcastsi128_si256(cy[i]); yz[i] = _mm256_broadcastsi128_si256(cz[i]); }
        const uint32_t d = (r8 - r10) & SPU_LS_MASK;
        /* the 4-lane loop writes block b before it reads block b+1: reading the pair first is the same unless
         * out(b) lands on in(b+1), i.e. 0 < r8 - r10 < 128 (mod LS) */
        const int safe = d == 0 || d >= 128u; int small = 1;
        for (int i = 0; i < 4; i++) {   /* the coefficients below 2^40 */
            const uint32_t q[4] = { W._u32[i], Xc._u32[i], Yc._u32[i], Zc._u32[i] };
            for (int j = 0; j < 4; j++) small &= (q[j] & 0x7FFFFFFFu) < 0x53800000u;
        }
        if (safe && small)
            for (; bp + 2 <= nblk; bp += 2)
                if (!j202_vblock8(ctx, r10 + 64u * bp, r8 + 64u * bp, yw, yx, yy, yz, sd, 4u * bp)) break;
    }
    for (uint32_t b = bp; b < nblk; b++) {
        const uint32_t in = r10 + 64u * b, out = r8 + 64u * b;
        __m128i x = xld(ctx, in), y = xld(ctx, in + 16), z = xld(ctx, in + 32), t = xld(ctx, in + 48);
        xtr4(&x, &y, &z, &t);
        __m128i o[4], bad = _mm_setzero_si128();
        j202_vblock(x, y, z, cw, cx, cy, cz, o, 0, &bad);
        if (__builtin_expect(!_mm_testz_si128(bad, bad), 0)) j202_vblock(x, y, z, cw, cx, cy, cz, o, 1, &bad);
        if (sd->on) j2_side(sd, 4u * b, _mm256_broadcastsi128_si256(o[0]), _mm256_broadcastsi128_si256(o[1]), _mm256_broadcastsi128_si256(o[2]), _mm256_broadcastsi128_si256(o[3]));
        xtr4(&o[0], &o[1], &o[2], &o[3]);
        xst(ctx, out, o[0]); xst(ctx, out + 16, o[1]); xst(ctx, out + 32, o[2]); xst(ctx, out + 48, o[3]);
    }
}

#define TB_FA(a, b)  (chk ? xfa(a, b) : ufa(a, b, bad))
#define TB_FS(a, b)  (chk ? xfs(a, b) : ufs(a, b, bad))
static inline __attribute__((always_inline)) void j202_tblock(__m128i ax, __m128i ay, __m128i bx, __m128i by, __m128i cx, __m128i cy,
                                                              __m128i* E, __m128i* AREA, __m128i* XMAX, __m128i* YMAX,
                                                              __m128i* XMIN, __m128i* YMIN, int chk, __m128i* bad)
{
    const __m128i sgn = xspl(0x80000000u), eps23 = xspl(0x34000000u), eps46 = xspl(0x28800000u), pad = xspl(0x3D000000u);
    const __m128i d1 = TB_FS(cy, ay), d2 = TB_FS(by, ay), d3 = TB_FS(cx, ax), d4 = TB_FS(bx, ax);
    const __m128i sum = TB_FA(TB_FA(_mm_andnot_si128(sgn, d1), _mm_andnot_si128(sgn, d2)),
                              TB_FA(_mm_andnot_si128(sgn, d3), _mm_andnot_si128(sgn, d4)));
    const __m128i e = VB_FMA(sum, eps23, eps46);
    *E = e;
    *AREA = VB_FMA(d3, d2, VB_FNMS(d4, d1, e));
    const __m128i gx = xfcgt(ax, bx), gy = xfcgt(ay, by);
    const __m128i mx = xsel(bx, ax, gx), my = xsel(by, ay, gy);
    *XMAX = TB_FA(xsel(mx, cx, xfcgt(cx, mx)), pad);
    *YMAX = TB_FA(xsel(my, cy, xfcgt(cy, my)), pad);
    const __m128i lx = xsel(ax, bx, gx), ly = xsel(ay, by, gy);
    *XMIN = xsel(cx, lx, xfcgt(cx, lx)); *YMIN = xsel(cy, ly, xfcgt(cy, ly));
}

static uint32_t j202_tris_x(spu_context* ctx, uint32_t n, uint32_t r3, uint32_t r5, uint32_t r7, uint32_t r8, uint32_t c0, uint32_t out, uint32_t a0, uint32_t a1)
{
    const u128 H5 = RD(ctx, r5);
    const uint32_t b0 = H5._u32[0] >> 24;
    const __m128i smallmask = xspl(b0 ? 0xFFFFFFFFu : 0xFFFFFFFEu);
    const __m128i flip = xspl((int8_t)(H5._u32[0] >> 16) > 0 ? 0x80000000u : 0u);
    const __m128i wv = xu(spu_fs_lean(spu_csflt(SPL(H5._u32[2] & 0xFFFFu), 155), spu_csflt(SPL(H5._u32[2] >> 16), 155)));
    const __m128i hv = xu(spu_fs_lean(spu_csflt(SPL(H5._u32[3] & 0xFFFFu), 155), spu_csflt(SPL(H5._u32[3] >> 16), 155)));
    int twosided = 0;
    if ((int32_t)r7 > 0) twosided = (int8_t)(RD(ctx, r7)._u32[0] >> 24) > 0;
    const __m128i s1mask = xspl(twosided ? 0u : 0xFFFFFFFFu);
    const __m128i ones = xspl(0xFFFFFFFFu), ff = xspl(0xFFu);

    /* a0, a1: the first two words of the last quad written (the SPU's merge register) */
    const uint32_t nch = (n + 3u) >> 2;
    for (uint32_t c = c0; c < nch; c++) {
        const __m128i q1 = xld(ctx, r3 + 32u * c), q2 = xld(ctx, r3 + 32u * c + 16u);
        uint32_t ia[4], ib[4], ic[4];
        {   /* quad 1: shlhi 4 (each halfword) */
            const __m128i sv = _mm_slli_epi16(q1, 4);
            uint32_t s[4];
            _mm_storeu_si128((__m128i*)s, sv);
            ia[0] = s[0] >> 16; ib[0] = s[0]; ic[0] = s[0] << 16 | s[1] >> 16;
            ia[1] = s[2] >> 16; ib[1] = s[2]; ic[1] = s[2] << 16 | s[3] >> 16;
        }
        {   /* quad 2: shlqbii 4 (the whole quad) */
            uint32_t q[4], s[4];
            _mm_storeu_si128((__m128i*)q, q2);
            for (int k = 0; k < 4; k++) s[k] = q[k] << 4 | (k < 3 ? q[k + 1] >> 28 : 0u);
            ia[2] = s[0] >> 16; ib[2] = s[0]; ic[2] = s[0] << 16 | s[1] >> 16;
            ia[3] = s[2] >> 16; ib[3] = s[2]; ic[3] = s[2] << 16 | s[3] >> 16;
        }
        __m128i ax = xld(ctx, r8 + ia[0]), ay = xld(ctx, r8 + ia[1]), an = xld(ctx, r8 + ia[2]), af = xld(ctx, r8 + ia[3]);
        __m128i bx = xld(ctx, r8 + ib[0]), by = xld(ctx, r8 + ib[1]), bn = xld(ctx, r8 + ib[2]), bf = xld(ctx, r8 + ib[3]);
        __m128i cx = xld(ctx, r8 + ic[0]), cy = xld(ctx, r8 + ic[1]), cn = xld(ctx, r8 + ic[2]), cf = xld(ctx, r8 + ic[3]);
        xtr4(&ax, &ay, &an, &af); xtr4(&bx, &by, &bn, &bf); xtr4(&cx, &cy, &cn, &cf);
        __m128i e, area, xmax, ymax, xmin, ymin, bad = _mm_setzero_si128();
        j202_tblock(ax, ay, bx, by, cx, cy, &e, &area, &xmax, &ymax, &xmin, &ymin, 0, &bad);
        if (__builtin_expect(!_mm_testz_si128(bad, bad), 0))
            j202_tblock(ax, ay, bx, by, cx, cy, &e, &area, &xmax, &ymax, &xmin, &ymin, 1, &bad);
        const __m128i ixmax = xu(spu_cflts(spu__xs(xmax), 172)), ixmin = xu(spu_cflts(spu__xs(xmin), 172));
        const __m128i iymax = xu(spu_cflts(spu__xs(ymax), 172)), iymin = xu(spu_cflts(spu__xs(ymin), 172));
        const __m128i offx = xfcgt(xmin, wv), offy = xfcgt(ymin, hv);
        /* the reject word: four flag bytes, any with bit 7 set drops the triangle */
        const __m128i eq = _mm_cmpeq_epi32(e, area);
        const __m128i dx = _mm_sub_epi32(ixmin, _mm_and_si128(ixmax, smallmask));
        const __m128i dy = _mm_sub_epi32(iymin, _mm_and_si128(iymax, smallmask));
        const __m128i s0 = _mm_srli_epi32(_mm_or_si128(eq, _mm_xor_si128(_mm_and_si128(dx, dy), ones)), 24);
        const __m128i s1 = _mm_and_si128(_mm_srli_epi32(_mm_xor_si128(area, flip), 24), s1mask);
        const __m128i na = _mm_srli_epi32(an, 24), nb = _mm_srli_epi32(bn, 24), nc = _mm_srli_epi32(cn, 24);
        const __m128i N = _mm_or_si128(_mm_or_si128(_mm_slli_epi32(na, 24), _mm_slli_epi32(nb, 16)), _mm_or_si128(_mm_slli_epi32(nc, 8), na));
        const __m128i allnear = _mm_cmpeq_epi32(N, ones);
        const __m128i nm = _mm_or_si128(_mm_cmpeq_epi32(N, _mm_setzero_si128()), allnear);
        const __m128i s2 = _mm_and_si128(allnear, ff);
        const __m128i s3 = _mm_srli_epi32(_mm_and_si128(_mm_and_si128(bf, af), cf), 24);
        const __m128i X = _mm_or_si128(_mm_or_si128(_mm_slli_epi32(s0, 24), _mm_slli_epi32(s1, 16)), _mm_or_si128(_mm_slli_epi32(s2, 8), s3));
        const __m128i Z = _mm_or_si128(_mm_or_si128(_mm_slli_epi32(_mm_srli_epi32(xmax, 24), 24), _mm_slli_epi32(_mm_srli_epi32(ymax, 24), 16)),
                                       _mm_or_si128(_mm_slli_epi32(_mm_srli_epi32(offx, 24), 8), _mm_srli_epi32(offy, 24)));
        const __m128i Y = _mm_or_si128(_mm_and_si128(_mm_or_si128(nm, xspl(0xFF00FFFFu)), X), Z);
        const __m128i rej = _mm_cmpeq_epi32(_mm_and_si128(Y, xspl(0x80808080u)), _mm_setzero_si128());
        unsigned keep = (unsigned)_mm_movemask_ps(XPS(rej));
        if (4u * c + 4u > n) keep &= (1u << (n - 4u * c)) - 1u;
        uint32_t w[8];
        _mm_storeu_si128((__m128i*)w, q1); _mm_storeu_si128((__m128i*)(w + 4), q2);
        for (int k = 0; k < 4; k++) {
            /* the merge: the record (8 bytes) and the first 8 bytes of the previous quad, written whole */
            const uint32_t w0 = w[2 * k], w1 = w[2 * k + 1];
            const __m128i qv = (out & 8u) ? _mm_setr_epi32((int)a0, (int)a1, (int)w0, (int)w1)
                                          : _mm_setr_epi32((int)w0, (int)w1, (int)a0, (int)a1);
            if (out & 8u) { a0 = a0; a1 = a1; } else { a0 = w0; a1 = w1; }
            xst(ctx, r3 + out, qv);
            out += (keep >> k & 1u) * 8u;
        }
    }
    return out;
}

/* ---- (2026-12-27) the triangle loop by what is used of it: which triangles stay. Everything the reject word takes from
 * one vertex is worked out once per vertex: a flag byte (x + pad < 0, y + pad < 0, x > width, y > height, near, far: the
 * triangle goes when all three have one: the max / min it was made from are monotonic) and the integer bounds (max of
 * {x + pad, y + pad, ~x, ~y}, so one pmaxsd does the box). The area is only computed for the triangles that pass both.
 * Nothing is written before the checks are done; 0 = declined (an index past the vertices, a value at the end of the
 * float range, buffers that overlap): the loop above does the call. The last chunk is always the loop above's: it
 * leaves the partly written quad as the game's code does. PS3_NATIVE_J202_TRI=0 = off. */
/* The area test. No rounding guard per operation: j202_tris_f lets a call in only when every coordinate is 0 or
 * 2^-30 <= |v| < 2^30, so the differences are 0 or multiples of 2^-53 below 2^31, the products multiples of 2^-106 below
 * 2^62 and no result can be denormal or reach the end of the range; an exact 0 is +0 when rounding toward zero. */
static inline __attribute__((always_inline)) unsigned j2_area(__m128 ax, __m128 ay, __m128 bx, __m128 by, __m128 cx, __m128 cy, __m128i flip, __m128i s1on)
{
    const __m128 abs = XPS(xspl(0x7FFFFFFFu));
    const __m128 d1 = _mm_sub_ps(cy, ay), d2 = _mm_sub_ps(by, ay), d3 = _mm_sub_ps(cx, ax), d4 = _mm_sub_ps(bx, ax);
    const __m128 sum = _mm_add_ps(_mm_add_ps(_mm_and_ps(abs, d1), _mm_and_ps(abs, d2)), _mm_add_ps(_mm_and_ps(abs, d3), _mm_and_ps(abs, d4)));
    const __m128 e = spu__xfma_rz(sum, XPS(xspl(0x34000000u)), XPS(xspl(0x28800000u)));
    const __m128 area = spu__xfma_rz(d3, d2, spu__xfma_rz(_mm_xor_ps(d4, XPS(xspl(0x80000000u))), d1, e));
    return (unsigned)_mm_movemask_ps(XPS(_mm_or_si128(_mm_cmpeq_epi32(XSI(e), XSI(area)), _mm_and_si128(_mm_xor_si128(XSI(area), flip), s1on))));
}
static int s_tri = -1;
static int j202_tris_f(spu_context* ctx, uint32_t n, uint32_t nv, uint32_t r3, uint32_t r5, uint32_t r7, uint32_t r8, const J2S* sd, uint32_t* pout)
{
    const uint32_t nch = (n + 3u) >> 2, nt = 4u * (nch - 1u), nvb = (nv + 3u) & ~3u;
    if (!sd->on || !_mm256_testz_si256(sd->bad, sd->bad) || nch < 4u || nch > 2048u || nvb > J2_MAXV || ((r3 | r8) & 15u)) return 0;
    r3 &= SPU_LS_MASK; r8 &= SPU_LS_MASK;
    const uint32_t e3 = r3 + 32u * nch, e8 = r8 + 16u * nvb;
    if (e3 > SPU_LS_SIZE || e8 > SPU_LS_SIZE || (r3 < e8 && r8 < e3)) return 0;
    const u128 H5 = RD(ctx, r5);
    const uint32_t b0 = H5._u32[0] >> 24;
    /* the indices: every one a vertex of the call (which also keeps the top nibble the loop's shifts drop clear) */
    uint8_t* const tr = ctx->ls + r3;
    {
        const __m128i m3 = _mm_setr_epi8(1, 0, 3, 2, 5, 4, -1, -1, 9, 8, 11, 10, 13, 12, -1, -1);
        __m128i mx = _mm_setzero_si128();
        for (uint32_t i = 0; i < nt; i += 2) mx = _mm_max_epu16(mx, _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(tr + 8u * i)), m3));
        const __m128i lim = _mm_set1_epi16((short)(nvb - 1u));
        if (_mm_movemask_epi8(_mm_cmpeq_epi16(_mm_max_epu16(mx, lim), lim)) != 0xFFFF) return 0;
    }
    /* four triangles at a time: the flags, the box, the area; the records that stay move down */
    uint64_t wT; memcpy(&wT, tr + 8u * (nt - 1u), 8);
    uint32_t out = 0; unsigned lastk = 0;
    {
        const __m128i flip = xspl((int8_t)(H5._u32[0] >> 16) > 0 ? 0x80000000u : 0u);
        int twosided = 0;
        if ((int32_t)r7 > 0) twosided = (int8_t)(RD(ctx, r7)._u32[0] >> 24) > 0;
        const __m128i s1m = xspl(twosided ? 0u : 0x80000000u);
        const int sm = b0 ? -1 : -2; const __m128i S = _mm_setr_epi32(sm, sm, -1, -1);
        for (uint32_t i = 0; i < nt; i += 4) {
            uint64_t w[4]; memcpy(w, tr + 8u * i, 32);
#define J2_V(k, s) const uint32_t v##s##k = __builtin_bswap16((uint16_t)(w[k] >> (16 * s)))
            J2_V(0, 0); J2_V(0, 1); J2_V(0, 2); J2_V(1, 0); J2_V(1, 1); J2_V(1, 2); J2_V(2, 0); J2_V(2, 1); J2_V(2, 2); J2_V(3, 0); J2_V(3, 1); J2_V(3, 2);
#define J2_B(v) _mm_load_si128((const __m128i*)t_j2.b[v])
#define J2_M(k) _mm_max_epi32(_mm_max_epi32(J2_B(v0##k), J2_B(v1##k)), J2_B(v2##k))
            const __m128i m0 = J2_M(0), m1 = J2_M(1), m2 = J2_M(2), m3 = J2_M(3);
            /* {max x, max y} and {~min x, ~min y} of two triangles a register; min - max < 0 (32 bits, as the game's) */
            const __m128i S2 = _mm_unpacklo_epi64(S, S);
            const __m128i hi0 = _mm_and_si128(_mm_unpacklo_epi64(m0, m1), S2), hi1 = _mm_and_si128(_mm_unpacklo_epi64(m2, m3), S2);
            const __m128i nl0 = _mm_unpackhi_epi64(m0, m1), nl1 = _mm_unpackhi_epi64(m2, m3), o1 = xspl(0xFFFFFFFFu);
            const __m128 dA = XPS(_mm_sub_epi32(_mm_xor_si128(nl0, o1), hi0)), dB = XPS(_mm_sub_epi32(_mm_xor_si128(nl1, o1), hi1));
            const unsigned box = (unsigned)_mm_movemask_ps(_mm_and_ps(_mm_shuffle_ps(dA, dB, 0x88), _mm_shuffle_ps(dA, dB, 0xDD)));
#define J2_F(k) ((uint32_t)t_j2.f[v0##k] | (uint32_t)t_j2.f[v1##k] << 8 | (uint32_t)t_j2.f[v2##k] << 16)
            const __m128i f = _mm_setr_epi32((int)J2_F(0), (int)J2_F(1), (int)J2_F(2), (int)J2_F(3));
            const __m128i fa = _mm_and_si128(_mm_and_si128(f, _mm_srli_epi32(f, 8)), _mm_srli_epi32(f, 16));   /* low byte: a flag all three have */
            const unsigned fo = (unsigned)_mm_movemask_ps(XPS(_mm_cmpgt_epi32(fa, _mm_setzero_si128())));
            const __m128i s1on = _mm_and_si128(_mm_cmpeq_epi32(_mm_and_si128(f, xspl(0x010101u)), _mm_setzero_si128()), s1m);   /* no vertex near: the winding counts */
#define J2_XY(p, s, k, l) const __m128 p = XPS(_mm_unpacklo_epi64(_mm_loadl_epi64((const __m128i*)&t_j2.xy[v##s##k]), _mm_loadl_epi64((const __m128i*)&t_j2.xy[v##s##l])))
            J2_XY(A0, 0, 0, 1); J2_XY(A1, 0, 2, 3); J2_XY(B0, 1, 0, 1); J2_XY(B1, 1, 2, 3); J2_XY(C0, 2, 0, 1); J2_XY(C1, 2, 2, 3);
            const unsigned rej = j2_area(_mm_shuffle_ps(A0, A1, 0x88), _mm_shuffle_ps(A0, A1, 0xDD), _mm_shuffle_ps(B0, B1, 0x88), _mm_shuffle_ps(B0, B1, 0xDD),
                                         _mm_shuffle_ps(C0, C1, 0x88), _mm_shuffle_ps(C0, C1, 0xDD), flip, s1on);
            const unsigned kp = box & ~fo & ~rej;
            memcpy(tr + out, &w[0], 8); out += (kp << 3) & 8u; memcpy(tr + out, &w[1], 8); out += (kp << 2) & 8u;
            memcpy(tr + out, &w[2], 8); out += (kp << 1) & 8u; memcpy(tr + out, &w[3], 8); out += kp & 8u;
            lastk = kp & 8u;
        }
    }
    /* the merge register as the loop has it here, then its last chunk */
    uint64_t a = wT;
    if (out & 8u) memcpy(&a, tr + out - 8u, 8);
    else if (lastk) memcpy(&a, tr + out - 16u, 8);
    a = __builtin_bswap64(a);
    *pout = j202_tris_x(ctx, n, r3, r5, r7, r8, nch - 1u, out, (uint32_t)(a >> 32), (uint32_t)a);
    return 1;
}

typedef void (*j202_fn)(spu_context*);
j202_fn spu_lookup(uint32_t addr, int image_id);

static SPU_THREAD_LOCAL int t_checking;
static unsigned long long s_ph[4], s_phn[3];    /* check mode: cycles in vertices / triangles / 0xFED8; vertex, triangle, tail counts */
static void j202_run(spu_context* ctx)
{
    const unsigned long long p0 = t_checking || s_stats ? __rdtsc() : 0;
    const uint32_t sp = ctx->gpr[1]._u32[0];
    const uint32_t r3 = ctx->gpr[3]._u32[0], r4 = ctx->gpr[4]._u32[0], r5 = ctx->gpr[5]._u32[0];
    const uint32_t r6 = ctx->gpr[6]._u32[0], r7 = ctx->gpr[7]._u32[0], r8 = ctx->gpr[8]._u32[0];
    const uint32_t r10 = ctx->gpr[10]._u32[0];
    const u128 H = RD(ctx, r4);
    if (__builtin_expect(s_tri < 0, 0)) { const char* e = getenv("PS3_NATIVE_J202_TRI"); s_tri = !(e && *e == '0'); }
    J2S sd; sd.on = s_tri && H._u32[1] <= J2_MAXV; sd.bad = _mm256_setzero_si256();
    if (sd.on) {
        const u128 H5 = RD(ctx, r5);
        sd.wv = _mm256_broadcastss_ps(XPS(xu(spu_fs_lean(spu_csflt(SPL(H5._u32[2] & 0xFFFFu), 155), spu_csflt(SPL(H5._u32[2] >> 16), 155)))));
        sd.hv = _mm256_broadcastss_ps(XPS(xu(spu_fs_lean(spu_csflt(SPL(H5._u32[3] & 0xFFFFu), 155), spu_csflt(SPL(H5._u32[3] >> 16), 155)))));
    }
    if (s_simd) j202_vertices_x(ctx, H._u32[1], r5, r6, r8, r10, &sd);
    else j202_vertices(ctx, H._u32[1], r5, r6, r8, r10);
    const unsigned long long p1 = t_checking || s_stats ? __rdtsc() : 0;
    {   /* the frame, as 0xF7F8.. saves it */
        const uint32_t fr = sp - 320u;
        WR(ctx, fr, ctx->gpr[1]);
        WR(ctx, fr + 0x150u, ctx->gpr[0]);
        for (int i = 0; i < 18; i++) WR(ctx, fr + 0x20u + 16u * (uint32_t)i, ctx->gpr[80 + i]);
    }
    uint32_t out; static long s_fn[2];
    if (s_simd && j202_tris_f(ctx, H._u32[0], H._u32[1], r3, r5, r7, r8, &sd, &out)) { if (__builtin_expect(s_stats, 0)) __atomic_add_fetch(&s_fn[1], 1, __ATOMIC_RELAXED); }
    else { if (__builtin_expect(s_stats, 0)) __atomic_add_fetch(&s_fn[0], 1, __ATOMIC_RELAXED);
    out = s_simd ? j202_tris_x(ctx, H._u32[0], r3, r5, r7, r8, 0, 0, 0, 0) : j202_tris_v1(ctx, H._u32[0], r3, r5, r7, r8); }
    const unsigned long long p2 = t_checking || s_stats ? __rdtsc() : 0;
    if (__builtin_expect(s_stats, 0) && (s_fn[0] + s_fn[1]) % 1000 == 0 && s_phn[0])
        fprintf(stderr, "[j202t] new loop %ld, old %ld; vertices %.1f cycles each, triangles %.1f (avg %.0f, %.0f a call)\n", s_fn[1], s_fn[0],
                (double)s_ph[0] / s_phn[0], (double)s_ph[1] / s_phn[1], (double)s_phn[0] / (s_fn[0] + s_fn[1]), (double)s_phn[1] / (s_fn[0] + s_fn[1]));
    if (t_checking || s_stats) {
        __atomic_add_fetch(&s_ph[0], p1 - p0, __ATOMIC_RELAXED); __atomic_add_fetch(&s_ph[1], p2 - p1, __ATOMIC_RELAXED);
        __atomic_add_fetch(&s_phn[0], H._u32[1], __ATOMIC_RELAXED); __atomic_add_fetch(&s_phn[1], H._u32[0], __ATOMIC_RELAXED);
    }
    u128 h = H;
    h._u32[((r4 + 8u) >> 2) & 3u] = out >> 3;
    WR(ctx, r4, h);
    if ((int32_t)ctx->gpr[9]._u32[0] > 0 && (int32_t)(out >> 3) > 0) {
        /* `bi $r13` = 0xFED8 (the vertex reindex): the registers it reads, as 0xF400 leaves them */
        static j202_fn s_fed8;
        j202_fn f = __atomic_load_n(&s_fed8, __ATOMIC_ACQUIRE);
        if (!f) { f = spu_lookup(0xFED8u, J202_IMAGE); __atomic_store_n(&s_fed8, f, __ATOMIC_RELEASE); }
        const u128 r8q = ctx->gpr[8];
        u128 r16, r19;
        for (int i = 0; i < 4; i++) {
            r16._u32[i] = (H._u32[(i + 1) & 3] + 3u) & ~3u;
            r19._u32[i] = (r16._u32[i] << 4) + r8q._u32[i];
        }
        ctx->gpr[16] = r16; ctx->gpr[19] = r19;
        for (int i = 0; i < 4; i++) {
            ctx->gpr[10]._u32[i] = r19._u32[i] + 16u;
            ctx->gpr[20]._u32[i] = r19._u32[i] + 32u;
            ctx->gpr[21]._u32[i] = r19._u32[i] + 48u;
        }
        ctx->gpr[6] = SPL(out >> 3);
        ctx->gpr[12] = h;
        ctx->gpr[27] = SPL(1);
        ctx->gpr[29] = spu_ls_read128(ctx, 0x10F20u);
        ctx->gpr[40] = spu_ls_read128(ctx, 0x10B70u);
        ctx->gpr[41] = SPL(64);
        ctx->gpr[11] = SPL(0x10203u);
        ctx->pc = 0xFED8u;
        f(ctx);
        if (t_checking) { __atomic_add_fetch(&s_ph[2], __rdtsc() - p2, __ATOMIC_RELAXED); __atomic_add_fetch(&s_phn[2], 1, __ATOMIC_RELAXED); }
    }
}

/* PS3_NATIVE_J202=check: each call runs the rewrite and the translated 0xF400 (interrupts held off) on the
 * same state, compares the whole local store and r0, r1, r3, r80..r127, reports differences and keeps the
 * translated result. */
static long s_ck_n, s_ck_bad;
static unsigned long long s_ck_tn, s_ck_tr;   /* cycles: the rewrite, the translated code */
static __attribute__((noinline)) void j202_check(spu_context* ctx)
{
    static SPU_THREAD_LOCAL uint8_t *ls0, *lsn;
    if (!ls0) { ls0 = (uint8_t*)malloc(SPU_LS_SIZE); lsn = (uint8_t*)malloc(SPU_LS_SIZE); }
    u128 g0[128], gn[128];
    const uint32_t ie = ctx->int_enable, pc = ctx->pc;
    void (*tf)(spu_context*) = ctx->tramp_fn;
    memcpy(ls0, ctx->ls, SPU_LS_SIZE); memcpy(g0, ctx->gpr, sizeof g0);
    ctx->int_enable = 0;
    t_checking = 1;
    const unsigned long long c0 = __rdtsc();
    j202_run(ctx);
    const unsigned long long c1 = __rdtsc();
    t_checking = 0;
    memcpy(lsn, ctx->ls, SPU_LS_SIZE); memcpy(gn, ctx->gpr, sizeof gn);
    memcpy(ctx->ls, ls0, SPU_LS_SIZE); memcpy(ctx->gpr, g0, sizeof g0);
    j202_fn ref = spu_lookup(0xF400u, J202_IMAGE);
    if (!ref) { fprintf(stderr, "[j202-check] no translated 0xF400\n"); memcpy(ctx->ls, lsn, SPU_LS_SIZE); memcpy(ctx->gpr, gn, sizeof gn); return; }
    ctx->int_enable = 0; ctx->pc = pc;
    t_checking = 1;
    ctx->tramp_fn = 0;
    const unsigned long long c2 = __rdtsc();
    ref(ctx);
    {   /* the loops are entered by `bi $r58` and left by `bi $r13`: run the transfers until the return */
        const uint32_t ret = g0[0]._u32[0] & SPU_LS_MASK;
        int guard = 0;
        while (ctx->tramp_fn && (ctx->pc & SPU_LS_MASK) != ret && ++guard < 1000) {
            void (*f)(spu_context*) = ctx->tramp_fn;
            ctx->tramp_fn = 0;
            f(ctx);
        }
        if ((ctx->pc & SPU_LS_MASK) != ret)
            fprintf(stderr, "[j202-check] the translated 0xF400 ended at pc 0x%05X, not the return 0x%05X\n", ctx->pc & SPU_LS_MASK, ret);
    }
    const unsigned long long c3 = __rdtsc();
    t_checking = 0;
    ctx->int_enable = ie; ctx->pc = pc; ctx->tramp_fn = tf;
    __atomic_add_fetch(&s_ck_tn, c1 - c0, __ATOMIC_RELAXED);
    __atomic_add_fetch(&s_ck_tr, c3 - c2, __ATOMIC_RELAXED);
    const long n = __atomic_add_fetch(&s_ck_n, 1, __ATOMIC_RELAXED);
    int bad = 0;
    for (uint32_t a = 0; a < SPU_LS_SIZE; a += 16)
        if (memcmp(ctx->ls + a, lsn + a, 16)) {
            if (!bad && __atomic_load_n(&s_ck_bad, __ATOMIC_RELAXED) < 40) {
                fprintf(stderr, "[j202-check] call %ld: LS 0x%05X native", n, a);
                for (int i = 0; i < 16; i++) fprintf(stderr, "%s%02X", i % 4 ? "" : " ", lsn[a + i]);
                fprintf(stderr, " translated");
                for (int i = 0; i < 16; i++) fprintf(stderr, "%s%02X", i % 4 ? "" : " ", ctx->ls[a + i]);
                fprintf(stderr, " (r3=%05X r4=%05X r8=%05X r10=%05X sp=%05X)\n", g0[3]._u32[0], g0[4]._u32[0],
                        g0[8]._u32[0], g0[10]._u32[0], g0[1]._u32[0]);
            }
            bad++;
        }
    for (int r = 0; r < 128; r++)
        if ((r < 2 || r == 3 || r >= 80) && memcmp(&ctx->gpr[r], &gn[r], 16)) {
            if (__atomic_load_n(&s_ck_bad, __ATOMIC_RELAXED) < 40)
                fprintf(stderr, "[j202-check] call %ld: r%d native %08X translated %08X\n", n, r, gn[r]._u32[0], ctx->gpr[r]._u32[0]);
            bad++;
        }
    if (bad) __atomic_add_fetch(&s_ck_bad, 1, __ATOMIC_RELAXED);
    if ((n & (n - 1)) == 0 || (n & 0xFFF) == 0)
        fprintf(stderr, "[j202-check] %ld calls compared, %ld differ; cycles a call: rewrite %llu, translated %llu\n", n,
                __atomic_load_n(&s_ck_bad, __ATOMIC_RELAXED), __atomic_load_n(&s_ck_tn, __ATOMIC_RELAXED) / (unsigned long long)n,
                __atomic_load_n(&s_ck_tr, __ATOMIC_RELAXED) / (unsigned long long)n);
    if ((n & 0xFFFF) == 0)
        fprintf(stderr, "[j202-check] rewrite phases a call: vertices %llu (avg %llu verts), triangles %llu (avg %llu tris), 0xFED8 %llu (%llu calls)\n",
                s_ph[0] / n, s_phn[0] / n, s_ph[1] / n, s_phn[1] / n, s_ph[2] / n, s_phn[2]);
}

static int j202_cull(spu_context* ctx)
{
    if (t_checking) return 0;
    if (!j202_on()) { STAT(ST_OFF); return 0; }
    const uint32_t sp = ctx->gpr[1]._u32[0];
    const uint32_t r4 = ctx->gpr[4]._u32[0], r5 = ctx->gpr[5]._u32[0], r9 = ctx->gpr[9]._u32[0];
    const u128 H = RD(ctx, r4);
    const uint32_t n = H._u32[0], nv = H._u32[1];
    if (n == 0) { STAT(ST_EMPTY); return 1; }            /* biz $r12, $r0: nothing written */
    if (sp & 15u) { STAT(ST_SP); return 0; }
    if (nv == 0) { STAT(ST_NOVERT); return 0; }
    const uint32_t b0 = RD(ctx, r5)._u32[0] >> 24;
    if ((b0 | 4u) == 5u) { STAT(ST_V2); return 0; }
    if ((int32_t)r9 > 0) { if (s_tail) STAT(ST_TAIL); else { STAT(ST_TAIL); return 0; } }
    /* An interrupt pending (stall-and-notify, SPU_SN_DEFER): the translated loops count the delay down at
     * their branches and take it inside; run here it would be taken at the first branch after -- the same
     * data (the handler acks the job manager's own DMA list), another channel order. Rare in the game
     * (~1% of the calls), so it declines (the translated code keeps the timing); PS3_NATIVE_J202_IRQ=1
     * runs those too. */
    if (!s_irq && ctx->int_enable && !ctx->irq_saved && (spu_ev_get(ctx) & ctx->event_mask)) { STAT(ST_IRQ); return 0; }
    if (__builtin_expect(s_check, 0)) j202_check(ctx);
    else if (__builtin_expect(s_stats, 0)) {
        const unsigned long long t0 = __rdtsc();
        j202_run(ctx);
        __atomic_add_fetch(&s_run_cyc, __rdtsc() - t0, __ATOMIC_RELAXED);
    } else j202_run(ctx);
    STAT(ST_TAKEN);
    return 1;
}


/* ================================================================== 0xDC40 / 0xDC78: the vertex skinning
 * (2026-12-20) 0x9740 calls one of three entries by the stream layout ((r4 >> 16) & 7 = 1, 3, 7): 0xDC40 (positions
 * at r8), 0xDC60 (+ one direction stream, never seen in the game: left to the translated code), 0xDC78 (positions
 * at r8, two direction streams at r9 and r10). The translated loop is a software-pipelined state machine
 * (0xDC90..0xF3D4: a command byte per group of 4 vertices picks a handler through a jump table; all 128
 * registers). What it computes, worked out by a symbolic run of real calls (scratchpad sym2.py) and checked
 * here by PS3_NATIVE_J202SK=check:
 *   r7  command bytes, one per group of 4 vertices (low nibble): 6 = weighted, one bone for the 4 vertices a step
 *       (indexes from r5, a halfword each); 10 = weighted, a bone per vertex a step (quads of 4 halfwords from r6);
 *       4 = one bone, no weights (one r5 index); 0 = the matrix of the last 4 again; 2 = a bone per vertex, no
 *       weights (one r6 quad); 8, 12, 14 = the end. r4: a quad of 4 weights (lane = vertex) per weighted step.
 *   r3  the matrix palette: an index is bone*48 (+4: another step follows), a bone 3 rows of 4 floats; the
 *       address is r3 + the whole word the loop's rotqby makes (the halfword before it in the high half).
 *   A weighted group takes at least two steps (fm, then fma); after step k >= 1 its index (for 10: the quad's
 *   halfword 3) says whether another follows. In a quad halfwords 1, 0, 3, 2 are vertices 0, 1, 2, 3.
 *   M_j = sum_k w_k * B_k,j (the first a fm); position p: out_j = fma(M_j.y, y, fma(M_j.z, z, fma(x, M_j.x, M_j.w))),
 *   lane 3: out_2 (0xDC40, but its last group) or, of the group, X(v3), Y(v3), Y(v0), 0 (0xDC78; 0xDC40's last group);
 *   directions (0xDC78): r10 by M, r9 (normals) by the cofactors C_j = M_j+1 x M_j+2 (x = fnms(b.y, a.z, fm(a.y, b.z)), ..):
 *   d_j = fma(n.y, C_j.y, fma(n.x, C_j.x, fm(n.z, C_j.z))), s = fma(d_z,d_z, fma(d_y,d_y, fm(d_x,d_x))),
 *   out_j = fm(d_j, fi(s, frsqest(s))), lane 3 kept.
 * Results written in place, the frame 0xDC90 saves (r1 - 800: back chain, r80..r127, r0 at +0x330) written too;
 * r0, r1, r3, r80..r127 come back as they went in (r2, r4..r79 are scratch the caller does not read).
 * A call the scan does not model (odd command, misaligned index word, a group of 0 before a 4, overlapping
 * buffers, > SK_MAXG groups or > SK_MAXS steps, no groups) runs the translated code. */
#define SK_MAXG 1024
#define SK_MAXS 8192
enum { SKS_TAKEN, SKS_OFF, SKS_IRQ, SKS_CMD, SKS_IDX, SKS_OVL, SKS_BIG, SKS_EMPTY, SKS_SLOW, SKS_N };
static const char* const k_sks[SKS_N] = { "taken", "off", "irq", "command", "index", "overlap", "too big", "no groups", "slow groups" };
static int s_sk = -1, s_sk_check, s_sk_stats;
static long s_sks[SKS_N];
static unsigned long long s_sk_cyc, s_sk_vert;
static __attribute__((noinline, cold)) void sk_init(void)
{
    const char* v = getenv("PS3_NATIVE_J202SK");
    s_sk_check = v && !strcmp(v, "check");
    const char* st = getenv("PS3_NATIVE_J202_STATS");
    s_sk_stats = st && st[0] == '1';
    __atomic_store_n(&s_sk, !(v && v[0] == '0'), __ATOMIC_RELEASE);   /* on; PS3_NATIVE_J202SK=0 off (check: 1M calls, 0 differ) */
}
static __attribute__((noinline, cold)) void sk_stat(int k)
{
    const long n = __atomic_add_fetch(&s_sks[k], 1, __ATOMIC_RELAXED);
    if (k == SKS_TAKEN && (n & (n - 1)) == 0 && n >= 1024) {
        fprintf(stderr, "[j202sk] %ld taken;", n);
        for (int i = 1; i < SKS_N; i++) fprintf(stderr, " %s %ld", k_sks[i], s_sks[i]);
        if (s_sk_cyc) fprintf(stderr, "; native %.0f Mcycles, %.1f cycles a vertex", s_sk_cyc / 1e6, (double)s_sk_cyc / (double)(s_sk_vert ? s_sk_vert : 1));
        fprintf(stderr, "\n");
    }
}
#define SKSTAT(k) do { if (__builtin_expect(s_sk_stats, 0)) sk_stat(k); } while (0)

/* word k of rotqby(the quad at q, rot) */
static inline uint32_t sk_rqw(const spu_context* ctx, uint32_t q, uint32_t rot, int k)
{
    const uint8_t* b = ctx->ls + (q & SPU_LS_MASK & ~15u);
    uint32_t w = 0;
    for (int j = 0; j < 4; j++) w = w << 8 | b[(rot + 4u * (uint32_t)k + (uint32_t)j) & 15u];
    return w;
}
typedef struct { uint8_t type, nst; uint16_t pad; uint32_t first; } SkG;   /* type 1: one bone, 4: bone per vertex; nst 0 = no weights */
typedef struct { uint32_t a[4]; uint32_t w; } SkS;                       /* a step: bone addresses per vertex, the weight quad */
static SPU_THREAD_LOCAL SkG t_skg[SK_MAXG];
static SPU_THREAD_LOCAL SkS t_sks[SK_MAXS];

static inline int sk_ovl(uint32_t a0, uint32_t a1, uint32_t b0, uint32_t b1) { return a0 < b1 && b0 < a1; }

/* the scan: the groups and steps, or a decline reason (nothing written) */
static int sk_scan(spu_context* ctx, int v7, uint32_t* png, uint32_t* plo, uint32_t* phi)
{
    const uint32_t P = ctx->gpr[3]._u32[0], r4 = ctx->gpr[4]._u32[0], r5 = ctx->gpr[5]._u32[0], r6 = ctx->gpr[6]._u32[0];
    const uint32_t r7 = ctx->gpr[7]._u32[0];
    uint32_t p1 = r5, p4 = r6, pw = r4, ns = 0, g = 0;
    uint32_t blo = 0xFFFFFFFFu, bhi = 0;
    int prev = -1;
    for (;; g++) {
        const uint32_t c = ctx->ls[(r7 + g) & SPU_LS_MASK] & 15u;
        if (c == 8 || c == 12 || c == 14) break;
        if (c & 1u) return -SKS_CMD;
        if (g >= SK_MAXG) return -SKS_BIG;
        SkG* G = &t_skg[g];
        G->first = ns;
        if (c == 0) {                                   /* the last single-bone matrix again */
            if (prev != 0 && prev != 4) return -SKS_CMD;
            G->type = 1; G->nst = 0; G->first = t_skg[g - 1].first;
        } else if (c == 4 || c == 6) {
            const int wt = c == 6;
            for (int k = 0;; k++) {
                if (ns >= SK_MAXS) return -SKS_BIG;
                const uint32_t w = sk_rqw(ctx, p1, (p1 - 2u) & 15u, 0);
                if (wt && k >= 1 && (w & 3u)) return -SKS_IDX;
                const uint32_t a = (P + w) & SPU_LS_MASK & ~15u;
                t_sks[ns].a[0] = t_sks[ns].a[1] = t_sks[ns].a[2] = t_sks[ns].a[3] = a;
                t_sks[ns].w = pw;
                if (a < blo) blo = a; if (a > bhi) bhi = a;
                ns++; p1 += 2u;
                if (!wt) break;
                pw += 16u;
                if (k >= 1 && !(w & 4u)) break;
            }
            G->type = 1; G->nst = (uint8_t)(wt ? ns - G->first : 0);
            if (wt && ns - G->first > 255) return -SKS_BIG;
        } else if (c == 2 || c == 10) {
            const int wt = c == 10;
            for (int k = 0;; k++) {
                if (ns >= SK_MAXS) return -SKS_BIG;
                const uint32_t w0 = sk_rqw(ctx, p4, p4 & 15u, 0), w1 = sk_rqw(ctx, p4, p4 & 15u, 1);
                if (wt && k >= 1 && (w1 & 3u)) return -SKS_IDX;
                const uint32_t ws[4] = { w0, (w0 << 16) | (w0 >> 16), w1, (w1 << 16) | (w1 >> 16) };
                for (int v = 0; v < 4; v++) {
                    const uint32_t a = (P + ws[v]) & SPU_LS_MASK & ~15u;
                    t_sks[ns].a[v] = a;
                    if (a < blo) blo = a; if (a > bhi) bhi = a;
                }
                t_sks[ns].w = pw;
                ns++; p4 += 8u;
                if (!wt) break;
                pw += 16u;
                if (k >= 1 && !(w1 & 4u)) break;
            }
            G->type = 4; G->nst = (uint8_t)(wt ? ns - G->first : 0);
            if (wt && ns - G->first > 255) return -SKS_BIG;
        } else return -SKS_CMD;
        prev = (int)c;
    }
    if (g == 0) return -SKS_EMPTY;
    /* written: the outputs and the frame; read: everything else */
    const uint32_t sp = ctx->gpr[1]._u32[0];
    uint32_t wr[4][2]; int nwr = 0;
    wr[nwr][0] = ctx->gpr[8]._u32[0]; wr[nwr][1] = wr[nwr][0] + 64u * g; nwr++;
    if (v7) {
        wr[nwr][0] = ctx->gpr[9]._u32[0]; wr[nwr][1] = wr[nwr][0] + 64u * g; nwr++;
        wr[nwr][0] = ctx->gpr[10]._u32[0]; wr[nwr][1] = wr[nwr][0] + 64u * g; nwr++;
    }
    wr[nwr][0] = sp - 800u; wr[nwr][1] = sp + 32u; nwr++;
    const uint32_t rd[5][2] = {
        { r7 & ~15u, r7 + g + 16u }, { (r5 - 2u) & ~15u, p1 + 16u }, { r6 & ~15u, p4 + 16u }, { r4, pw + 16u }, { blo, bhi + 48u } };
    for (int i = 0; i < nwr; i++) {
        if ((wr[i][0] & 15u) || wr[i][1] > SPU_LS_SIZE || wr[i][0] > wr[i][1]) return -SKS_OVL;
        for (int j = i + 1; j < nwr; j++) if (sk_ovl(wr[i][0], wr[i][1], wr[j][0], wr[j][1])) return -SKS_OVL;
        for (int j = 0; j < 5; j++) {
            if (rd[j][1] > SPU_LS_SIZE + 16u || rd[j][0] > rd[j][1]) return -SKS_OVL;
            if (sk_ovl(wr[i][0], wr[i][1], rd[j][0], rd[j][1])) return -SKS_OVL;
        }
    }
    *png = g; *plo = blo; *phi = bhi + 48u;
    return 0;
}

static inline __m128i ufm(__m128i a, __m128i b, __m128i* bad)
{
    __m128 x = XPS(a); __asm__("" : "+x"(x));
    const __m128i r = XSI(_mm_mul_ps(x, XPS(b))); *bad = _mm_or_si128(*bad, xbad(r)); return spu__xflush(r);
}
static inline __m128i xfrsqest(__m128i a) { return spu__xl(spu_frsqest(spu__xs(a))); }
#define SK_FM(a, b)     (chk ? xfm(a, b) : ufm(a, b, bad))
#define SK_FMA(a, b, c) (chk ? xfma(a, b, c) : ufma_(a, b, c, 0, 0, bad))
#define SK_FNMS(a, b, c) (chk ? xfnms(a, b, c) : ufma_(a, b, c, 0x80000000u, 0, bad))
#define SK_FMS(a, b, c)  (chk ? xfms(a, b, c) : ufma_(a, b, c, 0, 0x80000000u, bad))
#define SPLATL(v, c) _mm_shuffle_epi32(v, (c) * 0x55)

/* one group: the 12 matrix vectors M[4j+c] (lanes = the 4 vertices) */
static inline __attribute__((always_inline)) void sk_matrix(const spu_context* ctx, const SkG* G, __m128i* M, int chk, __m128i* bad)
{
    const SkS* S = &t_sks[G->first];
    if (G->type == 1) {
        if (G->nst == 0) {
            for (int j = 0; j < 3; j++) {
                const __m128i B = xld(ctx, S->a[0] + 16u * (uint32_t)j);
                M[4 * j] = SPLATL(B, 0); M[4 * j + 1] = SPLATL(B, 1); M[4 * j + 2] = SPLATL(B, 2); M[4 * j + 3] = SPLATL(B, 3);
            }
            return;
        }
        for (int k = 0; k < G->nst; k++) {
            const __m128i w = xld(ctx, S[k].w);
            for (int j = 0; j < 3; j++) {
                const __m128i B = xld(ctx, S[k].a[0] + 16u * (uint32_t)j);
                const __m128i T[4] = { SPLATL(B, 0), SPLATL(B, 1), SPLATL(B, 2), SPLATL(B, 3) };
                for (int c = 0; c < 4; c++)
                    M[4 * j + c] = k ? SK_FMA(T[c], w, M[4 * j + c]) : SK_FM(T[c], w);
            }
        }
        return;
    }
    const int n = G->nst ? G->nst : 1;
    for (int k = 0; k < n; k++) {
        const __m128i w = G->nst ? xld(ctx, S[k].w) : _mm_setzero_si128();
        for (int j = 0; j < 3; j++) {
            __m128i t0 = xld(ctx, S[k].a[0] + 16u * (uint32_t)j), t1 = xld(ctx, S[k].a[1] + 16u * (uint32_t)j);
            __m128i t2 = xld(ctx, S[k].a[2] + 16u * (uint32_t)j), t3 = xld(ctx, S[k].a[3] + 16u * (uint32_t)j);
            xtr4(&t0, &t1, &t2, &t3);
            if (!G->nst) { M[4 * j] = t0; M[4 * j + 1] = t1; M[4 * j + 2] = t2; M[4 * j + 3] = t3; continue; }
            const __m128i T[4] = { t0, t1, t2, t3 };
            for (int c = 0; c < 4; c++) M[4 * j + c] = k ? SK_FMA(T[c], w, M[4 * j + c]) : SK_FM(T[c], w);
        }
    }
}
/* a group's outputs (o: V8, then for v7 V9 and V10, 4 quads each, vertex order, host lanes) */
static inline __attribute__((always_inline)) void sk_group(const spu_context* ctx, const SkG* G, uint32_t r8, uint32_t r9, uint32_t r10,
                                                           int v7, int last, __m128i* o, int chk, __m128i* bad)
{
    __m128i M[12];
    sk_matrix(ctx, G, M, chk, bad);
    {
        __m128i x = xld(ctx, r8), y = xld(ctx, r8 + 16u), z = xld(ctx, r8 + 32u), t = xld(ctx, r8 + 48u);
        xtr4(&x, &y, &z, &t);
        __m128i P[3];
        for (int j = 0; j < 3; j++) P[j] = SK_FMA(M[4 * j + 1], y, SK_FMA(M[4 * j + 2], z, SK_FMA(x, M[4 * j], M[4 * j + 3])));
        __m128i l3;
        if (!v7 && !last) l3 = P[2];
        else {
            l3 = _mm_srli_si128(_mm_unpackhi_epi32(P[0], P[1]), 8);           /* X(v3), Y(v3), 0, 0 */
            l3 = _mm_insert_epi32(l3, _mm_cvtsi128_si32(P[1]), 2);             /* Y(v0) */
        }
        __m128i a = P[0], b = P[1], c = P[2], d = l3;
        xtr4(&a, &b, &c, &d);
        o[0] = a; o[1] = b; o[2] = c; o[3] = d;
    }
    if (!v7) return;
    for (int s = 0; s < 2; s++) {
        const uint32_t base = s ? r10 : r9;
        __m128i x = xld(ctx, base), y = xld(ctx, base + 16u), z = xld(ctx, base + 32u), t = xld(ctx, base + 48u);
        xtr4(&x, &y, &z, &t);
        __m128i D[3];
        if (s == 0)   /* r9: normals, by the cofactor matrix (row j+1 x row j+2) */
            for (int j = 0; j < 3; j++) {
                const __m128i* A = &M[4 * ((j + 1) % 3)]; const __m128i* B = &M[4 * ((j + 2) % 3)];
                /* each component a product difference p - q; the unweighted groups' finishers round p and fuse q
                 * (fnms), the weighted ones' (0xE818) round q and fuse p (fms) for d0.z, d1.x, d1.y, d2.x, d2.y */
                const int wt = G->nst != 0 || G->type == 4;   /* commands 6, 10 and 2 */
                const int fx = wt && j != 0, fy = wt && j != 0, fz = wt && j == 0;
                const __m128i cx = fx ? SK_FMS(A[1], B[2], SK_FM(B[1], A[2])) : SK_FNMS(B[1], A[2], SK_FM(A[1], B[2]));
                const __m128i cy = fy ? SK_FMS(A[2], B[0], SK_FM(B[2], A[0])) : SK_FNMS(B[2], A[0], SK_FM(A[2], B[0]));
                const __m128i cz = fz ? SK_FMS(A[0], B[1], SK_FM(B[0], A[1])) : SK_FNMS(B[0], A[1], SK_FM(A[0], B[1]));
                D[j] = SK_FMA(y, cy, SK_FMA(cx, x, SK_FM(z, cz)));
            }
        else          /* r10: by the matrix */
            for (int j = 0; j < 3; j++) D[j] = SK_FMA(y, M[4 * j + 1], SK_FMA(x, M[4 * j], SK_FM(z, M[4 * j + 2])));
        const __m128i sq = SK_FMA(D[2], D[2], SK_FMA(D[1], D[1], SK_FM(D[0], D[0])));
        const __m128i r = xfi(sq, xfrsqest(sq));
        __m128i a = SK_FM(D[0], r), b = SK_FM(D[1], r), c = SK_FM(D[2], r), d = t;
        xtr4(&a, &b, &c, &d);
        o[4 + 4 * s] = a; o[5 + 4 * s] = b; o[6 + 4 * s] = c; o[7 + 4 * s] = d;
    }
}
/* ---- (2026-12-27) a group with the host's plain operations. SPU code runs with FTZ | DAZ | toward zero, the SPU's
 * arithmetic but for the sign of a 0 (cleared in what is stored) and the end of the float range, which bounds on the
 * inputs keep away: the palette's 3x3 words below 2^12 and its translations below 2^40 (checked once a call, when it is
 * copied in host byte order), at most 8 steps of weights below 2^5: |M| < 2^20 (translations 2^48); positions below 2^40,
 * directions below 2^5: every sum < 2^65, the length squared < 2^110, and it must be >= 2^-100. A group outside goes to
 * sk_group. PS3_NATIVE_J202SK_LEAN=0 = off. */
#define SK_PALQ 4096u
static SPU_THREAD_LOCAL __attribute__((aligned(64))) float t_skp[SK_PALQ][4];
static int s_sk_lean = -1;
static int sk_palette(const spu_context* ctx, uint32_t lo, uint32_t hi)   /* [lo, hi) */
{
    if (hi > SPU_LS_SIZE || hi <= lo || (hi - lo) / 16u > SK_PALQ || (hi - lo) % 48u) return 0;
    const __m128i lim = _mm_setr_epi32(0x45800000, 0x45800000, 0x45800000, 0x53800000), am = xspl(0x7FFFFFFFu);
    __m128i bad = _mm_setzero_si128();
    for (uint32_t i = 0; i < (hi - lo) / 16u; i++) {
        const __m128i v = xld(ctx, lo + 16u * i);
        bad = _mm_or_si128(bad, _mm_cmpgt_epi32(_mm_and_si128(v, am), lim));
        _mm_store_si128((__m128i*)t_skp[i], v);
    }
    return _mm_testz_si128(bad, bad);
}
static inline __m128i sk_rsqest(__m128i a)   /* frsqest, a > 0 and normal */
{
    const __m128i ix = _mm_and_si128(_mm_srli_epi32(a, 18), xspl(63));
    const uint64_t i0 = (uint64_t)_mm_cvtsi128_si64(ix), i1 = (uint64_t)_mm_extract_epi64(ix, 1);
    const __m128i f = _mm_unpacklo_epi64(
        _mm_insert_epi32(_mm_cvtsi32_si128((int)spu_frsqest_fraction_lut[(uint32_t)i0]), (int)spu_frsqest_fraction_lut[i0 >> 32], 1),
        _mm_insert_epi32(_mm_cvtsi32_si128((int)spu_frsqest_fraction_lut[(uint32_t)i1]), (int)spu_frsqest_fraction_lut[i1 >> 32], 1));
    const __m128i ex = _mm_srli_epi32(a, 23);
    return _mm_or_si128(_mm_slli_epi32(_mm_sub_epi32(xspl(190), _mm_srli_epi32(_mm_add_epi32(ex, xspl(1)), 1)), 23), f);
}
#define LFMA(a, b, c) _mm_fmadd_ps(a, b, c)
#define LFM(a, b) _mm_mul_ps(a, b)
#define LFMS(a, b, c) _mm_fmsub_ps(a, b, c)
#define LFNMS(a, b, c) _mm_fnmadd_ps(a, b, c)
#define LABS(m, v) (m) = _mm_max_epi32(m, _mm_and_si128(v, am))
/* 1 = done and stored */
static inline __attribute__((always_inline)) int sk_lean(spu_context* ctx, const SkG* G, uint32_t plo, uint32_t r8, uint32_t r9, uint32_t r10,
                                                         int v7, int last, int type, int wt0)
{
    const __m128i am = xspl(0x7FFFFFFFu);
    __m128i mu = _mm_setzero_si128(), mp = mu;   /* the largest weight / direction, position */
    __m128 M[12];
    const SkS* S = &t_sks[G->first]; const int n = wt0 ? G->nst : 1;
    if (n > 8) return 0;
    for (int k = 0; k < n; k++) {
        __m128i wi = _mm_setzero_si128();
        if (wt0) { wi = xld(ctx, S[k].w); LABS(mu, wi); }
        const __m128 w = XPS(wi);
        if (type == 1) {
            const float* b = t_skp[(S[k].a[0] - plo) >> 4];
            for (int j = 0; j < 12; j++) { const __m128 T = _mm_broadcast_ss(b + j); M[j] = !wt0 ? T : k ? LFMA(T, w, M[j]) : LFM(T, w); }
        } else {
            const float *b0 = t_skp[(S[k].a[0] - plo) >> 4], *b1 = t_skp[(S[k].a[1] - plo) >> 4], *b2 = t_skp[(S[k].a[2] - plo) >> 4], *b3 = t_skp[(S[k].a[3] - plo) >> 4];
            for (int j = 0; j < 12; j += 4) {
                __m128i t0 = _mm_load_si128((const __m128i*)(b0 + j)), t1 = _mm_load_si128((const __m128i*)(b1 + j));
                __m128i t2 = _mm_load_si128((const __m128i*)(b2 + j)), t3 = _mm_load_si128((const __m128i*)(b3 + j));
                xtr4(&t0, &t1, &t2, &t3);
                const __m128i T[4] = { t0, t1, t2, t3 };
                for (int c = 0; c < 4; c++) M[j + c] = !wt0 ? XPS(T[c]) : k ? LFMA(XPS(T[c]), w, M[j + c]) : LFM(XPS(T[c]), w);
            }
        }
    }
    __m128i o[12], small = _mm_setzero_si128();
    {
        __m128i xi = xld(ctx, r8), yi = xld(ctx, r8 + 16u), zi = xld(ctx, r8 + 32u), ti = xld(ctx, r8 + 48u);
        xtr4(&xi, &yi, &zi, &ti); LABS(mp, xi); LABS(mp, yi); LABS(mp, zi);
        const __m128 x = XPS(xi), y = XPS(yi), z = XPS(zi);
        __m128i P[3];
        for (int j = 0; j < 3; j++) P[j] = spu__xflush(XSI(LFMA(M[4 * j + 1], y, LFMA(M[4 * j + 2], z, LFMA(x, M[4 * j], M[4 * j + 3])))));
        __m128i l3;
        if (!v7 && !last) l3 = P[2];
        else { l3 = _mm_srli_si128(_mm_unpackhi_epi32(P[0], P[1]), 8); l3 = _mm_insert_epi32(l3, _mm_cvtsi128_si32(P[1]), 2); }
        xtr4(&P[0], &P[1], &P[2], &l3);
        o[0] = P[0]; o[1] = P[1]; o[2] = P[2]; o[3] = l3;
    }
    if (v7)
        for (int s = 0; s < 2; s++) {
            const uint32_t base = s ? r10 : r9;
            __m128i xi = xld(ctx, base), yi = xld(ctx, base + 16u), zi = xld(ctx, base + 32u), t = xld(ctx, base + 48u);
            xtr4(&xi, &yi, &zi, &t); LABS(mu, xi); LABS(mu, yi); LABS(mu, zi);
            const __m128 x = XPS(xi), y = XPS(yi), z = XPS(zi);
            __m128 D[3];
            if (s == 0)
                for (int j = 0; j < 3; j++) {   /* as in sk_group */
                    const __m128* A = &M[4 * ((j + 1) % 3)]; const __m128* B = &M[4 * ((j + 2) % 3)];
                    const int wt = wt0 || type == 4;
                    const int fx = wt && j != 0, fy = wt && j != 0, fz = wt && j == 0;
                    const __m128 cx = fx ? LFMS(A[1], B[2], LFM(B[1], A[2])) : LFNMS(B[1], A[2], LFM(A[1], B[2]));
                    const __m128 cy = fy ? LFMS(A[2], B[0], LFM(B[2], A[0])) : LFNMS(B[2], A[0], LFM(A[2], B[0]));
                    const __m128 cz = fz ? LFMS(A[0], B[1], LFM(B[0], A[1])) : LFNMS(B[0], A[1], LFM(A[0], B[1]));
                    D[j] = LFMA(y, cy, LFMA(cx, x, LFM(z, cz)));
                }
            else
                for (int j = 0; j < 3; j++) D[j] = LFMA(y, M[4 * j + 1], LFMA(x, M[4 * j], LFM(z, M[4 * j + 2])));
            const __m128i sq = XSI(LFMA(D[2], D[2], LFMA(D[1], D[1], LFM(D[0], D[0]))));
            small = _mm_or_si128(small, _mm_cmpgt_epi32(xspl(0x0D800000u), sq));
            const __m128 r = XPS(xfi(sq, sk_rsqest(sq)));
            __m128i a = spu__xflush(XSI(LFM(D[0], r))), b = spu__xflush(XSI(LFM(D[1], r))), c = spu__xflush(XSI(LFM(D[2], r)));
            xtr4(&a, &b, &c, &t);
            o[4 + 4 * s] = a; o[5 + 4 * s] = b; o[6 + 4 * s] = c; o[7 + 4 * s] = t;
        }
    const __m128i bad = _mm_or_si128(small, _mm_or_si128(_mm_cmpgt_epi32(mu, xspl(0x41FFFFFFu)), _mm_cmpgt_epi32(mp, xspl(0x537FFFFFu))));
    if (__builtin_expect(!_mm_testz_si128(bad, bad), 0)) return 0;
    for (uint32_t i = 0; i < 4; i++) xst(ctx, r8 + 16u * i, o[i]);
    if (v7) for (uint32_t i = 0; i < 4; i++) { xst(ctx, r9 + 16u * i, o[4 + i]); xst(ctx, r10 + 16u * i, o[8 + i]); }
    return 1;
}
static inline __attribute__((always_inline)) int sk_lean1(spu_context* ctx, const SkG* G, uint32_t plo, uint32_t a8, uint32_t a9, uint32_t a10, int v7, int last)
{
    if (G->type == 1) return G->nst ? sk_lean(ctx, G, plo, a8, a9, a10, v7, last, 1, 1) : sk_lean(ctx, G, plo, a8, a9, a10, v7, last, 1, 0);
    return G->nst ? sk_lean(ctx, G, plo, a8, a9, a10, v7, last, 4, 1) : sk_lean(ctx, G, plo, a8, a9, a10, v7, last, 4, 0);
}
static void sk_run(spu_context* ctx, int v7, uint32_t ng, uint32_t plo, uint32_t phi)
{
    const uint32_t sp = ctx->gpr[1]._u32[0];
    {   /* the frame 0xDC90 saves */
        const uint32_t fr = sp - 800u;
        WR(ctx, fr, ctx->gpr[1]);
        WR(ctx, fr + 0x330u, ctx->gpr[0]);
        for (int i = 0; i < 48; i++) WR(ctx, fr + 0x20u + 16u * (uint32_t)i, ctx->gpr[80 + i]);
    }
    const uint32_t r8 = ctx->gpr[8]._u32[0], r9 = ctx->gpr[9]._u32[0], r10 = ctx->gpr[10]._u32[0];
    long slow = 0, redo = 0;
    if (__builtin_expect(s_sk_lean < 0, 0)) { const char* e = getenv("PS3_NATIVE_J202SK_LEAN"); s_sk_lean = !(e && *e == '0'); }
    const int lean = s_sk_lean && sk_palette(ctx, plo, phi);
    for (uint32_t g = 0; g < ng; g++) {
        if (lean) {
            const uint32_t b8 = r8 + 64u * g, b9 = r9 + 64u * g, b10 = r10 + 64u * g;
            if (v7 ? sk_lean1(ctx, &t_skg[g], plo, b8, b9, b10, 1, 1) : sk_lean1(ctx, &t_skg[g], plo, b8, b9, b10, 0, g + 1 == ng)) continue;
        }
        redo++;
        __m128i o[12], bad = _mm_setzero_si128();
        const uint32_t a8 = r8 + 64u * g, a9 = r9 + 64u * g, a10 = r10 + 64u * g;
        const int last = g + 1 == ng;
        if (v7) sk_group(ctx, &t_skg[g], a8, a9, a10, 1, 1, o, 0, &bad);
        else sk_group(ctx, &t_skg[g], a8, a9, a10, 0, last, o, 0, &bad);
        if (__builtin_expect(!_mm_testz_si128(bad, bad), 0)) {
            slow++;
            if (v7) sk_group(ctx, &t_skg[g], a8, a9, a10, 1, 1, o, 1, &bad);
            else sk_group(ctx, &t_skg[g], a8, a9, a10, 0, last, o, 1, &bad);
        }
        for (int i = 0; i < 4; i++) xst(ctx, a8 + 16u * (uint32_t)i, o[i]);
        if (v7)
            for (int i = 0; i < 4; i++) { xst(ctx, a9 + 16u * (uint32_t)i, o[4 + i]); xst(ctx, a10 + 16u * (uint32_t)i, o[8 + i]); }
    }
    if (__builtin_expect(s_sk_stats, 0)) { static long nr, na, nc; __atomic_add_fetch(&nr, redo, __ATOMIC_RELAXED); __atomic_add_fetch(&na, ng, __ATOMIC_RELAXED);
        if (__atomic_add_fetch(&nc, 1, __ATOMIC_RELAXED) % 1000 == 0) fprintf(stderr, "[j202sk] groups %ld, by the guarded path %ld\n", na, nr); }
    if (slow && __builtin_expect(s_sk_stats, 0)) __atomic_add_fetch(&s_sks[SKS_SLOW], slow, __ATOMIC_RELAXED);
}

/* PS3_NATIVE_J202SK=check: the rewrite and the translated code on the same state, compared (LS; r0, r1, r3, r80..r127) */
static SPU_THREAD_LOCAL int t_skcheck;
static long s_skck_n, s_skck_bad;
static unsigned long long s_skck_tn, s_skck_tr;
static __attribute__((noinline)) void sk_check(spu_context* ctx, int v7, uint32_t ng, uint32_t entry, uint32_t plo, uint32_t phi)
{
    static SPU_THREAD_LOCAL uint8_t *ls0, *lsn;
    if (!ls0) { ls0 = (uint8_t*)malloc(SPU_LS_SIZE); lsn = (uint8_t*)malloc(SPU_LS_SIZE); }
    u128 g0[128], gn[128];
    const uint32_t ie = ctx->int_enable, pc = ctx->pc;
    void (*tf)(spu_context*) = ctx->tramp_fn;
    memcpy(ls0, ctx->ls, SPU_LS_SIZE); memcpy(g0, ctx->gpr, sizeof g0);
    const unsigned long long c0 = __rdtsc();
    sk_run(ctx, v7, ng, plo, phi);
    const unsigned long long c1 = __rdtsc();
    memcpy(lsn, ctx->ls, SPU_LS_SIZE); memcpy(gn, ctx->gpr, sizeof gn);
    memcpy(ctx->ls, ls0, SPU_LS_SIZE); memcpy(ctx->gpr, g0, sizeof g0);
    j202_fn ref = spu_lookup(entry, J202_IMAGE);
    if (!ref) { memcpy(ctx->ls, lsn, SPU_LS_SIZE); memcpy(ctx->gpr, gn, sizeof gn); return; }
    const uint32_t ret = g0[0]._u32[0] & SPU_LS_MASK;
    ctx->int_enable = 0; ctx->pc = entry; ctx->tramp_fn = 0;
    t_skcheck = 1;
    const unsigned long long c2 = __rdtsc();
    ref(ctx);
    int guard = 0;
    while (ctx->tramp_fn && (ctx->pc & SPU_LS_MASK) != ret && ++guard < 100000) {
        void (*f)(spu_context*) = ctx->tramp_fn;
        ctx->tramp_fn = 0;
        f(ctx);
    }
    const unsigned long long c3 = __rdtsc();
    t_skcheck = 0;
    if ((ctx->pc & SPU_LS_MASK) != ret)
        fprintf(stderr, "[j202sk-check] translated 0x%04X ended at pc 0x%05X, not 0x%05X\n", entry, ctx->pc & SPU_LS_MASK, ret);
    ctx->int_enable = ie; ctx->pc = pc; ctx->tramp_fn = tf;
    __atomic_add_fetch(&s_skck_tn, c1 - c0, __ATOMIC_RELAXED);
    __atomic_add_fetch(&s_skck_tr, c3 - c2, __ATOMIC_RELAXED);
    const long n = __atomic_add_fetch(&s_skck_n, 1, __ATOMIC_RELAXED);
    int bad = 0;
    for (uint32_t a = 0; a < SPU_LS_SIZE; a += 16)
        if (memcmp(ctx->ls + a, lsn + a, 16)) {
            if (bad < 4 && __atomic_load_n(&s_skck_bad, __ATOMIC_RELAXED) < 40) {
                fprintf(stderr, "[j202sk-check] call %ld (0x%04X, %u groups): LS 0x%05X native", n, entry, ng, a);
                for (int i = 0; i < 16; i++) fprintf(stderr, "%s%02X", i % 4 ? "" : " ", lsn[a + i]);
                fprintf(stderr, " translated");
                for (int i = 0; i < 16; i++) fprintf(stderr, "%s%02X", i % 4 ? "" : " ", ctx->ls[a + i]);
                fprintf(stderr, " (r3=%05X r4=%05X r5=%05X r6=%05X r7=%05X r8=%05X r9=%05X r10=%05X)\n", g0[3]._u32[0], g0[4]._u32[0],
                        g0[5]._u32[0], g0[6]._u32[0], g0[7]._u32[0], g0[8]._u32[0], g0[9]._u32[0], g0[10]._u32[0]);
            }
            bad++;
        }
    for (int r = 0; r < 128; r++)
        if ((r < 2 || r == 3 || r >= 80) && memcmp(&ctx->gpr[r], &gn[r], 16)) {
            if (__atomic_load_n(&s_skck_bad, __ATOMIC_RELAXED) < 40)
                fprintf(stderr, "[j202sk-check] call %ld: r%d native %08X translated %08X\n", n, r, gn[r]._u32[0], ctx->gpr[r]._u32[0]);
            bad++;
        }
    if (bad) {
        if (__atomic_add_fetch(&s_skck_bad, 1, __ATOMIC_RELAXED) <= 3) {   /* the entry state, for sym2.py */
            char path[256]; snprintf(path, sizeof path, "skbad_%04X_%ld.bin", entry, n);
            FILE* fp = fopen(path, "wb");
            if (fp) { fwrite(ls0, 1, SPU_LS_SIZE, fp); fwrite(g0, 16, 128, fp); fclose(fp); }
        }
    }
    if ((n & (n - 1)) == 0 && n >= 256)
        fprintf(stderr, "[j202sk-check] %ld calls compared, %ld differ; cycles a call: rewrite %llu, translated %llu\n", n,
                __atomic_load_n(&s_skck_bad, __ATOMIC_RELAXED), s_skck_tn / (unsigned long long)n, s_skck_tr / (unsigned long long)n);
}

static inline int sk_entry(spu_context* ctx, int v7, uint32_t entry)
{
    if (t_skcheck || t_checking) return 0;
    if (__builtin_expect(s_sk < 0, 0)) sk_init();
    if (!s_sk) { SKSTAT(SKS_OFF); return 0; }
    if (ctx->int_enable && !ctx->irq_saved && (spu_ev_get(ctx) & ctx->event_mask)) { SKSTAT(SKS_IRQ); return 0; }
    if (ctx->gpr[1]._u32[0] & 15u) { SKSTAT(SKS_OVL); return 0; }
    uint32_t ng = 0, plo = 0, phi = 0;
    const int e = sk_scan(ctx, v7, &ng, &plo, &phi);
    if (e) { SKSTAT(-e); return 0; }
    if (__builtin_expect(s_sk_check, 0)) sk_check(ctx, v7, ng, entry, plo, phi);
    else if (__builtin_expect(s_sk_stats, 0)) {
        const unsigned long long t0 = __rdtsc();
        sk_run(ctx, v7, ng, plo, phi);
        __atomic_add_fetch(&s_sk_cyc, __rdtsc() - t0, __ATOMIC_RELAXED);
        __atomic_add_fetch(&s_sk_vert, 4ull * ng, __ATOMIC_RELAXED);
    } else sk_run(ctx, v7, ng, plo, phi);
    SKSTAT(SKS_TAKEN);
    return 1;
}
static int j202_skin1(spu_context* ctx) { return sk_entry(ctx, 0, 0xDC40u); }
static int j202_skin7(spu_context* ctx) { return sk_entry(ctx, 1, 0xDC78u); }

__attribute__((constructor)) static void j202_register(void)
{
    spu_native_register(J202_IMAGE, 0xF400u, j202_cull);
    spu_native_register(J202_IMAGE, 0xDC40u, j202_skin1);
    spu_native_register(J202_IMAGE, 0xDC78u, j202_skin7);
}
