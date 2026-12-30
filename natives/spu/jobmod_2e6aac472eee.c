/* The geometry job: skinned and culled meshes for the RSX (entry 0x102C0, module base 0x4000).
 *
 * WHAT THE JOB DOES
 * It runs a small command stream (loop at 0x5F28, one handler per opcode, table at 0x10530): unpack vertices, indices and
 * bone matrices, skin positions / normals / tangents, throw away the triangles that are not seen, pack what is left and send
 * it to the vertex, index and command buffers the RSX reads. It touches no picture.
 *
 * WHAT THIS FILE REPLACES
 *   0x47F8  the job's start, from where the job manager has given it its memory (j2e6aac_stream.h).
 *   0x5E90  the loop over the commands. It calls these handlers as plain C functions:
 *           0x7548 mesh, 0x6EF8 counts, 0x7460 layouts, 0x7300 view, 0x9500 streams of the skinning, 0x90C0 bones (same file);
 *           0x7A38 unpack an attribute, 0x7E08 / 0x7E00 unpack triangles, 0x6628 pack a vertex stream (j2e6aac_vertex.h);
 *           0x9740 the skinning (this file, j2e6aac_skin.h); 0x8788 / 0x8780 the triangle tests, without and with the list of
 *           the vertices still in use (j2e6aac_tris.h).
 *   0x9740, 0xF400 (the triangle tests), 0x9800 (pack the indices) also when translated code calls them.
 * In the game most pieces do not come here at all: skin_direct (j2e6aac_gpu.h) sends them to the graphics card from main memory, with
 * PS3_PC_GPUSKIN on. What it hands back is started as before.
 * With the translated code stay: the output of the indices (0x6E40, but for 0x9800: it is the first to write, so it always has
 * to ask the job manager for the output buffer), the wait for the DMA and the end of the job (0x7F88, 0x80F0), the job
 * manager; and what the game was not seen to use: packed indices, other vertex formats, callbacks, the 8x8 sample table
 * (0x11090), a second output buffer.
 *
 * THE SKINNING
 * Vertices come in groups of four, as 16-byte (x, y, z, w) per vertex, each attribute in its own array, changed in place.
 * A byte per group says where its matrices come from:
 *     0  the ones of the group before
 *     2  a bone per vertex, weight 1
 *     4  one bone for the group, weight 1
 *     6  two or more influences; the four vertices share the bones, each has its own weights
 *    10  two or more influences; bones and weights per vertex
 *     8, 12, 14  the end
 * Three more streams are read as the groups ask for them: bones per group (one halfword), bones per vertex (four halfwords,
 * vertices 1 0 3 2) and weights (four floats per influence). A bone is its matrix's offset in the palette (3 rows of 16
 * bytes); bit 2 of an influence's (last) halfword says that another one follows.
 * Normals go through the cofactors of the blended matrix and tangents through the matrix; both are made unit length.
 *
 * The SPU code is one long software pipeline with a jump per group: it loads a group ahead and stores one behind, and the
 * first store of garbage is overwritten by the next. Here a group is read, computed and written before the next.
 *
 * THE TRIANGLE TESTS
 * Every vertex is projected once: x and y on the screen, and whether it is in front of the near or behind the far plane.
 * A triangle (8 bytes: three 16-bit indices and a word nobody looks at) is dropped if it is
 *     off the screen on one side; all in front of the near plane or all behind the far plane; without area; between the
 *     sample points; or turned away (not tested if the near plane cuts it, as x and y mean nothing then).
 * What is left moves up in place.
 *
 * NUMBERS
 * SPU floats: round toward zero, no denormals, no infinity; a multiply-add rounds once. The SPU threads run the host's SSE
 * that way too. Without a fused instruction a chain of multiply-adds stays in double: the product of two floats is exact
 * there, and cutting the sum to 24 bits gives the single rounding of the SPU. That holds while nothing leaves the ordinary
 * range, so every group carries a few running maxima, tested once at its end; a group that fails is computed again with
 * the exact helpers. Same formulas both times (j2e6aac_skin.h).
 */
#include "native.h"

#define FORCE_INLINE static inline __attribute__((always_inline))
#define COLD         static __attribute__((noinline, cold))
#define UNLIKELY(x)  __builtin_expect(!!(x), 0)

#define LS_SIZE 0x40000u

enum { SKIN_P = 1, SKIN_PN = 3, SKIN_PNT = 7 };   /* what a command skins: (first word >> 16) & 7 */
enum { SKIN_SAME = 0, SKIN_BONE_EACH = 2, SKIN_ONE_BONE = 4, SKIN_BLEND_SHARED = 6, SKIN_END = 8, SKIN_BLEND = 10 };
#define SKIN_MORE 4

typedef struct { uint32_t rigid, idx, wgt; } skin_cursor;   /* local-store addresses: bones per group, per vertex, weights */

typedef struct {
    uint8_t*    ls;
    uint32_t    palette, kinds;
    uint32_t    pos, nrm, tan;
    skin_cursor start;
} skin_in;

typedef struct { __m128 v[3], w; } skin_soa;   /* x, y, z of four vertices as host floats; w as it lies in memory */

/* Do [a, a + na) and [b, b + nb) have nothing in common? */
FORCE_INLINE int apart(uint32_t a, uint32_t na, uint32_t b, uint32_t nb) { return !nb || a + na <= b || b + nb <= a; }
FORCE_INLINE uint32_t be16(const uint8_t* p) { return (uint32_t)p[0] << 8 | p[1]; }
FORCE_INLINE __m128 bswap_ps(__m128 v) { return _mm_castsi128_ps(_mm_shuffle_epi8(_mm_castps_si128(v), NATIVE_BSWAP)); }
FORCE_INLINE __m128 quad_ps(const uint8_t* ls, uint32_t a) { return bswap_ps(_mm_loadu_ps((const float*)(const void*)(ls + (a & 0x3FFF0u)))); }

/* ---- range checks ------------------------------------------------------------------------------------------------
 * Running unsigned maxima of values shifted left by one (no sign). Limits are the largest value still good. */
typedef struct {
    __m128i result;   /* floats that are a final result: below FLT_MAX */
    __m128i input;    /* floats read from memory: below 2^31, so that no sum or product of them can overflow on the way */
    __m128i wide;     /* high halves of doubles that are blended matrix elements: below 2^31 for the same reason */
    __m128i tiny;     /* high halves of doubles, minus that of 2^-126: a result below it would be 0 on the SPU. 0 itself is
                         the largest value allowed */
} skin_check;

#define CHECK_RESULT 0xFEFFFFFDu
#define CHECK_INPUT  0x9DFFFFFFu
#define CHECK_WIDE   0x83BFFFFFu
#define CHECK_TINY   0x8FE00000u

FORCE_INLINE __m128i below(__m128i max, uint32_t limit)
{
    const __m128i l = _mm_set1_epi32((int)limit);
    return _mm_cmpeq_epi32(_mm_max_epu32(max, l), l);
}
FORCE_INLINE int check_ok(const skin_check* k)
{
    const __m128i a = _mm_and_si128(below(k->result, CHECK_RESULT), below(k->input, CHECK_INPUT));
    const __m128i b = _mm_and_si128(below(k->wide, CHECK_WIDE), below(k->tiny, CHECK_TINY));
    return _mm_movemask_epi8(_mm_and_si128(a, b)) == 0xFFFF;
}
FORCE_INLINE void note(__m128i* max, __m128 v)
{
    const __m128i i = _mm_castps_si128(v);
    *max = _mm_max_epu32(*max, _mm_add_epi32(i, i));
}
/* a zero is +0 on the SPU (x + 0 is +0 for x = -0) */
FORCE_INLINE __m128 result(__m128 v, skin_check* k)
{
    v = _mm_add_ps(v, _mm_setzero_ps());
    note(&k->result, v);
    return v;
}

/* The SPU's fi step: t = the estimate's table entry (13 bits of base, 10 bits of slope), x = the operand, e = the estimate's
 * exponent (2..254). */
FORCE_INLINE __m128 interpolate(__m128i t, __m128i x, __m128i e)
{
    const __m128i base = _mm_slli_epi32(_mm_and_si128(t, _mm_set1_epi32(0x7FFC00)), 9);
    const __m128i drop = _mm_mullo_epi32(_mm_and_si128(t, _mm_set1_epi32(0x3FF)), _mm_and_si128(x, _mm_set1_epi32(0x7FFFF)));
    const __m128i d = _mm_sub_epi32(base, drop);
    const __m128i whole = _mm_cmpeq_epi32(_mm_max_epu32(base, drop), base);   /* still 1.something: no shift needed */
    const __m128i frac = _mm_blendv_epi8(_mm_sub_epi32(_mm_srli_epi32(d, 8), _mm_set1_epi32(0x1000000)),
                                         _mm_srli_epi32(d, 9), whole);
    return _mm_castsi128_ps(_mm_add_epi32(_mm_slli_epi32(e, 23), frac));
}
FORCE_INLINE __m128i lookup(const uint32_t* table, __m128i i)
{
    uint32_t n[4];
    _mm_storeu_si128((__m128i*)n, i);
    return _mm_setr_epi32((int)table[n[0]], (int)table[n[1]], (int)table[n[2]], (int)table[n[3]]);
}

/* frsqest + fi: 1 / sqrt(x), for x in the ordinary range (x = 0 fails the check) */
FORCE_INLINE __m128 rsqrt_spu(__m128 x, skin_check* k)
{
    const __m128i i = _mm_castps_si128(x);
    const __m128i exp = _mm_srli_epi32(_mm_add_epi32(i, i), 24);
    k->result = _mm_max_epu32(k->result, _mm_cmpeq_epi32(exp, _mm_setzero_si128()));
    const __m128i t = lookup(spu_frsqest_fraction_lut, _mm_and_si128(_mm_srli_epi32(i, 18), _mm_set1_epi32(63)));
    return interpolate(t, i, _mm_sub_epi32(_mm_set1_epi32(190), _mm_srli_epi32(_mm_add_epi32(exp, _mm_set1_epi32(1)), 1)));
}

/* frest + fi: 1 / |x|, for x in the ordinary range (0 and 2^125 upwards fail the check) */
FORCE_INLINE __m128 recip_spu(__m128 x, skin_check* k)
{
    const __m128i i = _mm_castps_si128(x);
    const __m128i exp = _mm_srli_epi32(_mm_add_epi32(i, i), 24);
    k->result = _mm_max_epu32(k->result, _mm_or_si128(_mm_cmpeq_epi32(exp, _mm_setzero_si128()),
                                                      _mm_cmpgt_epi32(exp, _mm_set1_epi32(251))));
    const __m128i t = lookup(spu_frest_fraction_lut, _mm_and_si128(_mm_srli_epi32(i, 18), _mm_set1_epi32(31)));
    return interpolate(t, i, _mm_sub_epi32(_mm_set1_epi32(253), exp));
}

/* ---- the fast way ------------------------------------------------------------------------------------------------- */
#if defined(__FMA__)
/* A fused multiply-add of the host, in this mode, is the SPU's while the result is in range; every result is checked. */
FORCE_INLINE __m128 f_note(__m128 r, skin_check* k) { note(&k->result, r); return r; }
FORCE_INLINE __m128 f_yzx(__m128 v) { return _mm_shuffle_ps(v, v, _MM_SHUFFLE(3, 0, 2, 1)); }

#define SK(name) fast_##name
#define V __m128
#define V_CHK skin_check
#define V_PS(x) (x)
#define V_SPLAT(x, l) _mm_shuffle_ps((x), (x), (l) * 0x55)
#define V_LANE(x, l) _mm_shuffle_ps((x), (x), (l) * 0x55)
#define V_XYZ(x) _mm_insert_ps((x), (x), 1 << 3)
#define V_YZX(x) f_yzx(x)
#define V_TR4(a, b, c, d, o0, o1, o2, o3) \
    do { __m128 _a = (a), _b = (b), _c = (c), _d = (d); _MM_TRANSPOSE4_PS(_a, _b, _c, _d); o0 = _a; o1 = _b; o2 = _c; o3 = _d; } while (0)
#define V_FM(a, b, k) f_note(_mm_mul_ps((a), (b)), (k))
#define V_FMA(a, b, c, k) f_note(_mm_fmadd_ps((a), (b), (c)), (k))
#define V_FMS(a, b, c, k) f_note(_mm_fmsub_ps((a), (b), (c)), (k))
#define V_FNMS(a, b, c, k) f_note(_mm_fnmadd_ps((a), (b), (c)), (k))
#define V_FM_B V_FM
#define V_FMA_B V_FMA
#define V_OUT_FM(a, b, k) result(_mm_mul_ps((a), (b)), (k))
#define V_OUT_FMA(a, b, c, k) result(_mm_fmadd_ps((a), (b), (c)), (k))
#define V_OUT_FMS(a, b, c, k) result(_mm_fmsub_ps((a), (b), (c)), (k))
#define V_INPUT(x, k) ((void)0)
#define V_RSQRT(x, k) rsqrt_spu((x), (k))
#define V_RECIP(x, k) recip_spu((x), (k))
#define V_F(x) (x)
#define V_GT(a, b) _mm_cmpgt_ps((a), (b))
#include "j2e6aac_skin.h"
#include "j2e6aac_cull.h"
FORCE_INLINE __m128 fast_float(__m128 v) { return _mm_add_ps(v, _mm_setzero_ps()); }

#else
/* No fused multiply-add: four lanes as two pairs of doubles. Each value is a float's (24 significant bits). */
typedef struct { __m128d lo, hi; } vd;

FORCE_INLINE vd d_ps(__m128 x) { return (vd){ _mm_cvtps_pd(x), _mm_cvtps_pd(_mm_movehl_ps(x, x)) }; }
FORCE_INLINE vd d_both(__m128d x) { return (vd){ x, x }; }
FORCE_INLINE vd d_lane(vd x, const int l)
{
    const __m128d h = l < 2 ? x.lo : x.hi;
    return d_both(l & 1 ? _mm_unpackhi_pd(h, h) : _mm_unpacklo_pd(h, h));
}
FORCE_INLINE vd d_yzx(vd v) { return (vd){ _mm_shuffle_pd(v.lo, v.hi, 1), _mm_shuffle_pd(v.lo, v.hi, 2) }; }
FORCE_INLINE __m128d d_cut(__m128d x) { return _mm_and_pd(x, _mm_castsi128_pd(_mm_set1_epi64x(~0x1FFFFFFFll))); }
FORCE_INLINE __m128i d_high(vd r)   /* the high halves, without the sign */
{
    const __m128i h = _mm_castps_si128(_mm_shuffle_ps(_mm_castpd_ps(r.lo), _mm_castpd_ps(r.hi), _MM_SHUFFLE(3, 1, 3, 1)));
    return _mm_add_epi32(h, h);
}
FORCE_INLINE vd d_value(__m128d lo, __m128d hi, const int blend, skin_check* k)
{
    const vd r = { d_cut(lo), d_cut(hi) };
    const __m128i h = d_high(r);
    k->tiny = _mm_max_epu32(k->tiny, _mm_sub_epi32(h, _mm_set1_epi32(0x70200000)));
    if (blend) k->wide = _mm_max_epu32(k->wide, h);
    return r;
}
FORCE_INLINE __m128 d_float(__m128d lo, __m128d hi) { return _mm_movelh_ps(_mm_cvtpd_ps(lo), _mm_cvtpd_ps(hi)); }

FORCE_INLINE vd d_fm(vd a, vd b, const int blend, skin_check* k)
{
    return d_value(_mm_mul_pd(a.lo, b.lo), _mm_mul_pd(a.hi, b.hi), blend, k);
}
FORCE_INLINE vd d_fma(vd a, vd b, vd c, const int blend, skin_check* k)
{
    return d_value(_mm_add_pd(_mm_mul_pd(a.lo, b.lo), c.lo), _mm_add_pd(_mm_mul_pd(a.hi, b.hi), c.hi), blend, k);
}
FORCE_INLINE vd d_fms(vd a, vd b, vd c, skin_check* k)
{
    return d_value(_mm_sub_pd(_mm_mul_pd(a.lo, b.lo), c.lo), _mm_sub_pd(_mm_mul_pd(a.hi, b.hi), c.hi), 0, k);
}
FORCE_INLINE vd d_fnms(vd a, vd b, vd c, skin_check* k)
{
    return d_value(_mm_sub_pd(c.lo, _mm_mul_pd(a.lo, b.lo)), _mm_sub_pd(c.hi, _mm_mul_pd(a.hi, b.hi)), 0, k);
}
FORCE_INLINE __m128 d_out_fm(vd a, vd b, skin_check* k)
{
    return result(d_float(_mm_mul_pd(a.lo, b.lo), _mm_mul_pd(a.hi, b.hi)), k);
}
FORCE_INLINE __m128 d_out_fma(vd a, vd b, vd c, skin_check* k)
{
    return result(d_float(_mm_add_pd(_mm_mul_pd(a.lo, b.lo), c.lo), _mm_add_pd(_mm_mul_pd(a.hi, b.hi), c.hi)), k);
}

FORCE_INLINE __m128 d_out_fms(vd a, vd b, vd c, skin_check* k)
{
    return result(d_float(_mm_sub_pd(_mm_mul_pd(a.lo, b.lo), c.lo), _mm_sub_pd(_mm_mul_pd(a.hi, b.hi), c.hi)), k);
}

#define SK(name) fast_##name
#define V vd
#define V_CHK skin_check
#define V_PS(x) d_ps(x)
#define V_SPLAT(x, l) d_both(_mm_cvtps_pd(_mm_shuffle_ps((x), (x), (l) * 0x55)))
#define V_LANE(x, l) d_lane((x), (l))
#define V_XYZ(x) d_ps(_mm_insert_ps((x), (x), 1 << 3))
#define V_YZX(x) d_yzx(x)
#define V_TR4(a, b, c, d, o0, o1, o2, o3)                                                                              \
    do {                                                                                                               \
        const vd _a = (a), _b = (b), _c = (c), _d = (d);                                                               \
        o0 = (vd){ _mm_unpacklo_pd(_a.lo, _b.lo), _mm_unpacklo_pd(_c.lo, _d.lo) };                                     \
        o1 = (vd){ _mm_unpackhi_pd(_a.lo, _b.lo), _mm_unpackhi_pd(_c.lo, _d.lo) };                                     \
        o2 = (vd){ _mm_unpacklo_pd(_a.hi, _b.hi), _mm_unpacklo_pd(_c.hi, _d.hi) };                                     \
        o3 = (vd){ _mm_unpackhi_pd(_a.hi, _b.hi), _mm_unpackhi_pd(_c.hi, _d.hi) };                                     \
    } while (0)
#define V_FM(a, b, k) d_fm((a), (b), 0, (k))
#define V_FMA(a, b, c, k) d_fma((a), (b), (c), 0, (k))
#define V_FMS(a, b, c, k) d_fms((a), (b), (c), (k))
#define V_FNMS(a, b, c, k) d_fnms((a), (b), (c), (k))
#define V_FM_B(a, b, k) d_fm((a), (b), 1, (k))
#define V_FMA_B(a, b, c, k) d_fma((a), (b), (c), 1, (k))
#define V_OUT_FM(a, b, k) d_out_fm((a), (b), (k))
#define V_OUT_FMA(a, b, c, k) d_out_fma((a), (b), (c), (k))
#define V_OUT_FMS(a, b, c, k) d_out_fms((a), (b), (c), (k))
#define V_INPUT(x, k) note(&(k)->input, (x))
#define V_RSQRT(x, k) rsqrt_spu((x), (k))
#define V_RECIP(x, k) recip_spu((x), (k))
#define V_F(x) d_float((x).lo, (x).hi)
#define V_GT(a, b) _mm_cmpgt_ps((a), (b))
#include "j2e6aac_skin.h"
#include "j2e6aac_cull.h"
FORCE_INLINE __m128 fast_float(vd v) { return _mm_add_ps(d_float(v.lo, v.hi), _mm_setzero_ps()); }
#endif

/* ---- the exact way: the helpers the translated code uses ---------------------------------------------------------- */
FORCE_INLINE u128 x_ps(__m128 v) { u128 r; _mm_storeu_si128((__m128i*)r._u8, _mm_castps_si128(v)); return r; }
FORCE_INLINE __m128 x_out(u128 v) { return _mm_castsi128_ps(_mm_loadu_si128((const __m128i*)v._u8)); }
FORCE_INLINE u128 x_shuf(u128 v, const int a, const int b, const int c, const int d)
{
    u128 r;
    r._u32[0] = v._u32[a]; r._u32[1] = v._u32[b]; r._u32[2] = v._u32[c]; r._u32[3] = v._u32[d];
    return r;
}

#define SK(name) exact_##name
#define V u128
#define V_CHK int
#define V_PS(x) x_ps(x)
#define V_SPLAT(x, l) x_shuf(x_ps(x), (l), (l), (l), (l))
#define V_LANE(x, l) x_shuf((x), (l), (l), (l), (l))
#define V_XYZ(x) x_ps(_mm_insert_ps((x), (x), 1 << 3))
#define V_YZX(x) x_shuf((x), 1, 2, 0, 3)
#define V_TR4(a, b, c, d, o0, o1, o2, o3)                                                                              \
    do {                                                                                                               \
        __m128 _a = x_out(a), _b = x_out(b), _c = x_out(c), _d = x_out(d);                                             \
        _MM_TRANSPOSE4_PS(_a, _b, _c, _d);                                                                             \
        o0 = x_ps(_a); o1 = x_ps(_b); o2 = x_ps(_c); o3 = x_ps(_d);                                                    \
    } while (0)
#define V_FM(a, b, k) spu_fm_lean((a), (b))
#define V_FMA(a, b, c, k) spu_fma_lean((a), (b), (c))
#define V_FMS(a, b, c, k) spu_fms_lean((a), (b), (c))
#define V_FNMS(a, b, c, k) spu_fnms_lean((a), (b), (c))
#define V_FM_B V_FM
#define V_FMA_B V_FMA
#define V_OUT_FM(a, b, k) x_out(spu_fm_lean((a), (b)))
#define V_OUT_FMA(a, b, c, k) x_out(spu_fma_lean((a), (b), (c)))
#define V_INPUT(x, k) ((void)0)
#define V_RSQRT(x, k) x_out(spu_fi(x_ps(x), spu_frsqest(x_ps(x))))
#define V_OUT_FMS(a, b, c, k) x_out(spu_fms_lean((a), (b), (c)))
#define V_RECIP(x, k) x_out(spu_fi(x_ps(x), spu_frest(x_ps(_mm_andnot_ps(_mm_set1_ps(-0.0f), (x))))))
#define V_F(x) x_out(x)
#define V_GT(a, b) x_out(spu_fcgt_lean(x_ps(a), x_ps(b)))
#include "j2e6aac_skin.h"
#include "j2e6aac_cull.h"

/* ---- the skinning loop -------------------------------------------------------------------------------------------- */
FORCE_INLINE void load_group(const uint8_t* p, skin_soa* s)
{
    __m128 a = _mm_loadu_ps((const float*)(const void*)p), b = _mm_loadu_ps((const float*)(const void*)(p + 16));
    __m128 c = _mm_loadu_ps((const float*)(const void*)(p + 32)), d = _mm_loadu_ps((const float*)(const void*)(p + 48));
    _MM_TRANSPOSE4_PS(a, b, c, d);
    s->v[0] = bswap_ps(a); s->v[1] = bswap_ps(b); s->v[2] = bswap_ps(c); s->w = d;
}

/* w: big-endian, as it goes to memory */
FORCE_INLINE void store_group(uint8_t* p, __m128 x, __m128 y, __m128 z, __m128 w)
{
    x = bswap_ps(x); y = bswap_ps(y); z = bswap_ps(z);
    _MM_TRANSPOSE4_PS(x, y, z, w);
    _mm_storeu_ps((float*)(void*)p, x); _mm_storeu_ps((float*)(void*)(p + 16), y);
    _mm_storeu_ps((float*)(void*)(p + 32), z); _mm_storeu_ps((float*)(void*)(p + 48), w);
}

/* A group outside the ordinary range, or one that uses the matrices of such a group. */
COLD void group_exact(const skin_in* in, int mode, int kind, skin_cursor* cur, exact_mat* M, const skin_soa* p, const skin_soa* n,
                      const skin_soa* t, __m128 out[9])
{
    int k = 0;
    if (kind != SKIN_SAME) exact_matrices(in, mode, kind, cur, M, &k);
    exact_transform(M, mode, kind != SKIN_SAME && kind != SKIN_ONE_BONE, p, n, t, out, &k);
}

COLD void exact_from_fast(const fast_mat* f, int mode, exact_mat* x)
{
    for (int r = 0; r < 3; r++) for (int c = 0; c < 4; c++) x->m[r][c] = x_ps(fast_float(f->m[r][c]));
    if (mode != SKIN_P) for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) x->c[r][c] = x_ps(fast_float(f->c[r][c]));
}

FORCE_INLINE void skin_groups(const skin_in* in, const int mode, unsigned groups)
{
    fast_mat M;
    exact_mat X;
    int in_exact = 0;   /* the last matrices read are in X, not in M */
    skin_cursor cur = in->start;
    uint8_t* const pos = in->ls + in->pos;
    uint8_t* const nrm = in->ls + in->nrm;
    uint8_t* const tan = in->ls + in->tan;

    for (unsigned g = 0; g < groups; g++) {
        const int kind = in->ls[in->kinds + g] & 15;
        const skin_cursor before = cur;
        skin_soa p, n, t;
        __m128 out[9];
        load_group(pos + 64u * g, &p);
        if (mode != SKIN_P) load_group(nrm + 64u * g, &n);
        if (mode == SKIN_PNT) load_group(tan + 64u * g, &t);

        int ok = 0;
        if (kind != SKIN_SAME || !in_exact) {
            const __m128i z = _mm_setzero_si128();
            skin_check k = { z, z, z, z };
            if (kind != SKIN_SAME) fast_matrices(in, mode, kind, &cur, &M, &k);
            fast_transform(&M, mode, kind != SKIN_SAME && kind != SKIN_ONE_BONE, &p, &n, &t, out, &k);
            ok = check_ok(&k);
        }
        if (UNLIKELY(!ok)) {
            cur = before;
            if (kind == SKIN_SAME && !in_exact) exact_from_fast(&M, mode, &X);
            group_exact(in, mode, kind, &cur, &X, &p, &n, &t, out);
            if (kind != SKIN_SAME) in_exact = 1;
        } else if (kind != SKIN_SAME) in_exact = 0;

        /* The fourth word of a position means nothing; it is what the SPU's shuffles leave there. */
        __m128 w;
        if (mode == SKIN_P && g + 1 < groups) w = out[2];
        else {
            const __m128 hi = _mm_unpackhi_ps(out[0], out[1]);                     /* x2 y2 x3 y3 */
            w = _mm_shuffle_ps(hi, out[1], _MM_SHUFFLE(0, 0, 3, 2));               /* x3 y3 y0 .  */
            w = _mm_insert_ps(w, w, 1 << 3);                                       /* x3 y3 y0 0  */
        }
        store_group(pos + 64u * g, out[0], out[1], out[2], bswap_ps(w));
        if (mode != SKIN_P) store_group(nrm + 64u * g, out[3], out[4], out[5], n.w);
        if (mode == SKIN_PNT) store_group(tan + 64u * g, out[6], out[7], out[8], t.w);
    }
}

static __attribute__((noinline)) void skin_p(const skin_in* in, unsigned groups)   { skin_groups(in, SKIN_P, groups); }
static __attribute__((noinline)) void skin_pn(const skin_in* in, unsigned groups)  { skin_groups(in, SKIN_PN, groups); }
static __attribute__((noinline)) void skin_pnt(const skin_in* in, unsigned groups) { skin_groups(in, SKIN_PNT, groups); }


/* Walks the streams without computing: the number of groups, or 0 for anything the SPU code would not handle as described
 * above. The SPU adds a bone's halfword to the palette's address together with the halfword before it in the upper half,
 * whose two lowest bits would reach the address: they have to be 0. */
static unsigned skin_plan(const skin_in* in, int mode)
{
    const uint8_t* const ls = in->ls;
    skin_cursor c = in->start;
    uint32_t low_bits = 0, far_bone = 0;
    __m128i low_idx = _mm_setzero_si128(), far_idx = _mm_setzero_si128();
    unsigned groups = 0;

    for (;; groups++) {
        if (in->kinds >= LS_SIZE || in->kinds + groups >= LS_SIZE) return 0;
        const int kind = ls[in->kinds + groups] & 15;
        int more;
        if (kind == SKIN_END || kind == 12 || kind == 14) break;
        switch (kind) {
        case SKIN_SAME:
            if (!groups) return 0;
            break;
        case SKIN_ONE_BONE:
        case SKIN_BLEND_SHARED:
            for (int i = 0;; i++) {
                if (c.rigid >= LS_SIZE - 2u) return 0;
                const uint32_t bone = be16(ls + c.rigid);
                low_bits |= bone | ls[((c.rigid & ~15u) | ((c.rigid - 2u) & 15u)) + 1];
                if (bone > far_bone) far_bone = bone;
                more = bone & SKIN_MORE;
                c.rigid += 2;
                if (kind == SKIN_ONE_BONE) break;
                c.wgt += 16;
                if (i && !more) break;
            }
            break;
        case SKIN_BONE_EACH:
        case SKIN_BLEND:
            for (int i = 0;; i++) {
                if (c.idx >= LS_SIZE - 8u) return 0;
                const __m128i e = _mm_loadl_epi64((const __m128i*)(const void*)(ls + c.idx));
                low_idx = _mm_or_si128(low_idx, e);
                far_idx = _mm_max_epu16(far_idx, _mm_or_si128(_mm_slli_epi16(e, 8), _mm_srli_epi16(e, 8)));
                more = ls[c.idx + 7] & SKIN_MORE;
                c.idx += 8;
                if (kind == SKIN_BONE_EACH) break;
                c.wgt += 16;
                if (i && !more) break;
            }
            break;
        default:
            return 0;
        }
    }
    if (!groups || (low_bits & 3u) || !_mm_testz_si128(low_idx, _mm_set1_epi16(0x0300))) return 0;
    if ((c.rigid != in->start.rigid && (c.rigid & 1u)) || (c.idx != in->start.idx && (in->start.idx & 15u))) return 0;
    if (c.wgt != in->start.wgt && (in->start.wgt >= LS_SIZE || c.wgt > LS_SIZE)) return 0;

    uint16_t f[8];
    _mm_storeu_si128((__m128i*)f, far_idx);
    for (int i = 0; i < 4; i++) if (f[i] > far_bone) far_bone = f[i];
    const uint32_t palette_size = (far_bone & ~15u) + 48u;
    if ((in->palette & 15u) || in->palette >= LS_SIZE || in->palette + palette_size > LS_SIZE) return 0;

    /* The SPU reads a group ahead of its stores: only the same thing if nothing overlaps. */
    const uint32_t size = 64u * groups;
    const uint32_t out[3] = { in->pos, in->nrm, in->tan };
    const int arrays = mode == SKIN_P ? 1 : mode == SKIN_PN ? 2 : 3;
    for (int i = 0; i < arrays; i++) {
        if ((out[i] & 15u) || out[i] >= LS_SIZE || out[i] + size > LS_SIZE) return 0;
        for (int j = 0; j < i; j++) if (!apart(out[i], size, out[j], size)) return 0;
        if (!apart(out[i], size, in->kinds, groups + 1u) || !apart(out[i], size, in->palette, palette_size) ||
            !apart(out[i], size, in->start.rigid, c.rigid - in->start.rigid) ||
            !apart(out[i], size, in->start.idx, c.idx - in->start.idx) || !apart(out[i], size, in->start.wgt, c.wgt - in->start.wgt))
            return 0;
    }
    return groups;
}

/* 0x9740(context, command): opcode 33. Context: +0x150 streams (kinds, bones per group, bones per vertex, weights),
 * +0x160 bone palette, +0x2B0 positions, normals, tangents. */
static int skin_command(spu_context* ctx)
{
    const uint32_t geo = ctx->gpr[3]._u32[0] & 0x3FFF0u;
    const uint32_t sp = ctx->gpr[1]._u32[0] & 0x3FFF0u;
    const int mode = (int)(ctx->gpr[4]._u32[0] >> 16) & 7;
    if (sp < 0x1000u || !SPU__RZ_ON) return 0;

    if (mode == SKIN_P || mode == SKIN_PN || mode == SKIN_PNT) {
        skin_in in;
        in.ls = ctx->ls;
        in.kinds = ls_u32(ctx, geo + 0x150);
        in.start.rigid = ls_u32(ctx, geo + 0x154);
        in.start.idx = ls_u32(ctx, geo + 0x158);
        in.start.wgt = ls_u32(ctx, geo + 0x15C) & ~15u;
        in.palette = ls_u32(ctx, geo + 0x160);
        in.pos = ls_u32(ctx, geo + 0x2B0);
        in.nrm = ls_u32(ctx, geo + 0x2B4);
        in.tan = ls_u32(ctx, geo + 0x2B8);
        const unsigned groups = skin_plan(&in, mode);
        if (!groups) return 0;
        if (mode == SKIN_P) skin_p(&in, groups);
        else if (mode == SKIN_PN) skin_pn(&in, groups);
        else skin_pnt(&in, groups);
        ls_put_quad(ctx, sp - 0x20u, _mm_setr_epi32(0x97A8, 0, 0, 0));   /* the kernel's return address, in our frame */
        spu_native_dead_ls(sp - 0x30u - 800u, sp - 0x30u);               /* the kernel's own frame */
    }

    /* the handler's own frame, and the stack mark it leaves in the context: what lies above it is free again */
    ls_put_quad(ctx, sp - 0x30u, _mm_loadu_si128((const __m128i*)ctx->gpr[1]._u8));
    ls_put_quad(ctx, sp - 0x10u, _mm_loadu_si128((const __m128i*)ctx->gpr[80]._u8));
    ls_put_quad(ctx, sp + 0x10u, _mm_loadu_si128((const __m128i*)ctx->gpr[0]._u8));
    _mm_storeu_si128((__m128i*)ctx->gpr[3]._u8, ls_quad(ctx, geo + 0x160));
    const __m128i zero = _mm_cmpeq_epi32(ls_quad(ctx, geo + 0x230), _mm_setzero_si128());
    ls_put_quad(ctx, geo + 0xA0, _mm_blendv_epi8(ls_quad(ctx, geo + 0x210), ls_quad(ctx, geo + 0x150), zero));
    return 1;
}

#include "j2e6aac_vertex.h"
#include "j2e6aac_tris.h"
#include "j2e6aac_stream.h"

SPU_NATIVE(jobmod_2e6aac472eee_ec2c0, 0x9740, skin_command)
SPU_NATIVE(jobmod_2e6aac472eee_ec2c0, 0xF400, cull_triangles)
SPU_NATIVE(jobmod_2e6aac472eee_ec2c0, 0x9800, pack_triangles)
SPU_NATIVE(jobmod_2e6aac472eee_ec2c0, 0x5E90, run_stream)
SPU_NATIVE(jobmod_2e6aac472eee_ec2c0, 0x47F8, start_job)
