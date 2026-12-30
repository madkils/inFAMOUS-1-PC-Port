/* anim_math.h -- vectors and quaternions of the animation job on the game's memory (anim_job.c), in the PC's own steps.
 *
 * Four floats in one register; a pose's quaternions go four at a time, with all their x in one register, all their y in the next.
 * Processors with FMA (the v3 build) fuse a product and a sum, the others (v2, SSE4.2) round twice: the last bit differs. 1 / sqrt
 * is computed, not estimated. The arithmetic of blending and of the joint chain is j6cbbde_pose.h, which the older job shares. */
#ifndef NATIVES_SPU_ANIM_MATH_H
#define NATIVES_SPU_ANIM_MATH_H

#include <immintrin.h>
#include <stdint.h>
#include <string.h>

#define ANIM_INLINE static inline __attribute__((always_inline))
#define ANIM_COLD static __attribute__((noinline, cold))

#define V4_SWAP _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12)
#define V4_LANE(x, l) _mm_shuffle_ps((x), (x), (l) * 0x55)

ANIM_INLINE uint32_t be_u16(const uint8_t* p) { return (uint32_t)p[0] << 8 | p[1]; }
ANIM_INLINE uint32_t be_u32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }

/* in the PC's byte order (work memory), and big-endian (the game's memory) */
ANIM_INLINE __m128 v4_load(const uint8_t* p) { return _mm_loadu_ps((const float*)(const void*)p); }
ANIM_INLINE void v4_store(uint8_t* p, __m128 v) { _mm_storeu_ps((float*)(void*)p, v); }
ANIM_INLINE __m128i v4_raw(const uint8_t* p) { return _mm_loadu_si128((const __m128i*)(const void*)p); }
ANIM_INLINE __m128i v4_words_be(const uint8_t* p) { return _mm_shuffle_epi8(v4_raw(p), V4_SWAP); }
ANIM_INLINE __m128 v4_load_be(const uint8_t* p) { return _mm_castsi128_ps(v4_words_be(p)); }
ANIM_INLINE void v4_store_be(uint8_t* p, __m128 v) { _mm_storeu_si128((__m128i*)(void*)p, _mm_shuffle_epi8(_mm_castps_si128(v), V4_SWAP)); }

/* a * b + c, c - a * b, a * b - c */
#if defined(__FMA__)
ANIM_INLINE __m128 v4_madd(__m128 a, __m128 b, __m128 c) { return _mm_fmadd_ps(a, b, c); }
ANIM_INLINE __m128 v4_nmadd(__m128 a, __m128 b, __m128 c) { return _mm_fnmadd_ps(a, b, c); }
ANIM_INLINE __m128 v4_msub(__m128 a, __m128 b, __m128 c) { return _mm_fmsub_ps(a, b, c); }
#else
ANIM_INLINE __m128 v4_madd(__m128 a, __m128 b, __m128 c) { return _mm_add_ps(_mm_mul_ps(a, b), c); }
ANIM_INLINE __m128 v4_nmadd(__m128 a, __m128 b, __m128 c) { return _mm_sub_ps(c, _mm_mul_ps(a, b)); }
ANIM_INLINE __m128 v4_msub(__m128 a, __m128 b, __m128 c) { return _mm_sub_ps(_mm_mul_ps(a, b), c); }
#endif
ANIM_INLINE __m128 v4_all(float x) { return _mm_set1_ps(x); }
ANIM_INLINE __m128 v4_sign(void) { return _mm_set1_ps(-0.0f); }
ANIM_INLINE __m128 v4_abs(__m128 x) { return _mm_andnot_ps(v4_sign(), x); }
ANIM_INLINE __m128 v4_w(__m128 xyz, __m128 w) { return _mm_blend_ps(xyz, w, 8); }

/* 1 / sqrt(x); of 0 a large number that is still one (a vector without a length stays 0) */
ANIM_INLINE __m128 v4_inverse_root(__m128 x) { return _mm_div_ps(v4_all(1.0f), _mm_sqrt_ps(_mm_max_ps(x, v4_all(1e-36f)))); }
/* 1 / x; of 0 the largest number of its sign, as on the SPU */
ANIM_INLINE __m128 v4_inverse(__m128 x)
{
    const __m128 none = _mm_cmpeq_ps(x, _mm_setzero_ps());
    return _mm_blendv_ps(_mm_div_ps(v4_all(1.0f), x), _mm_or_ps(_mm_and_ps(x, v4_sign()), v4_all(3.4e38f)), none);
}

/* (x, y, z, w of four quaternions each) a then b, as a * b */
ANIM_INLINE void q4_mul(const __m128 a[4], const __m128 b[4], __m128 r[4])
{
    const __m128 x = v4_nmadd(a[2], b[1], v4_madd(a[1], b[2], v4_madd(a[0], b[3], _mm_mul_ps(a[3], b[0]))));
    const __m128 y = v4_nmadd(a[0], b[2], v4_madd(a[2], b[0], v4_madd(a[1], b[3], _mm_mul_ps(a[3], b[1]))));
    const __m128 z = v4_nmadd(a[1], b[0], v4_madd(a[0], b[1], v4_madd(a[2], b[3], _mm_mul_ps(a[3], b[2]))));
    const __m128 w = v4_nmadd(a[2], b[2], v4_nmadd(a[1], b[1], v4_nmadd(a[0], b[0], _mm_mul_ps(a[3], b[3]))));
    r[0] = x; r[1] = y; r[2] = z; r[3] = w;
}
ANIM_INLINE __m128 q4_dot(const __m128 a[4], const __m128 b[4])
{
    return v4_madd(a[3], b[3], v4_madd(a[2], b[2], v4_madd(a[1], b[1], _mm_mul_ps(a[0], b[0]))));
}
ANIM_INLINE void q4_unit(__m128 q[4])
{
    const __m128 g = v4_inverse_root(q4_dot(q, q));
    for (int c = 0; c < 4; c++) q[c] = _mm_mul_ps(q[c], g);
}
#define q4_turn(q) _MM_TRANSPOSE4_PS((q)[0], (q)[1], (q)[2], (q)[3])      /* four quadwords <-> four lanes of each part */

/* sin(x) for |x| <= pi / 2 */
ANIM_INLINE __m128 v4_sine(__m128 x)
{
    const __m128 q = _mm_mul_ps(x, x);
    const __m128 s = v4_madd(v4_madd(v4_all(-0.000185419995f), q, v4_all(0.00831430033f)), q, v4_all(-0.166659996f));
    return v4_madd(_mm_mul_ps(s, q), x, x);
}
/* asin(x) for |x| <= sin(pi / 4) */
ANIM_INLINE __m128 v4_arc_sine_small(__m128 x)
{
    const __m128 q = _mm_mul_ps(x, x);
    __m128 p = v4_madd(q, v4_all(0.0681984201f), v4_all(0.0350000001f));
    p = v4_madd(p, q, v4_all(0.075000003f));
    p = v4_madd(p, q, v4_all(0.166666672f));
    return v4_madd(_mm_mul_ps(p, q), x, x);
}
ANIM_INLINE __m128 v4_arc_sine(__m128 x)
{
    const __m128 size = v4_abs(x), wide = _mm_cmpgt_ps(size, v4_all(0.707106769f));
    const __m128 other = _mm_sqrt_ps(_mm_max_ps(v4_nmadd(x, x, v4_all(1.0f)), _mm_setzero_ps()));
    const __m128 a = v4_arc_sine_small(_mm_blendv_ps(size, other, wide));
    return _mm_or_ps(_mm_blendv_ps(a, _mm_sub_ps(v4_all(1.57079637f), a), wide), _mm_and_ps(x, v4_sign()));
}
/* the angle of (x, y), -pi .. pi */
ANIM_INLINE __m128 v4_angle(__m128 y, __m128 x)
{
    const __m128 steep = _mm_cmpgt_ps(v4_abs(y), v4_abs(x)), g = v4_inverse_root(v4_madd(x, x, _mm_mul_ps(y, y)));
    const __m128 a = v4_arc_sine_small(_mm_mul_ps(v4_abs(_mm_blendv_ps(y, x, steep)), g));     /* from the nearer axis */
    const __m128 behind = _mm_cmpgt_ps(x, _mm_setzero_ps());                /* false: x <= 0 */
    const __m128 flat = _mm_blendv_ps(_mm_sub_ps(v4_all(3.14159274f), a), a, behind);
    const __m128 up = _mm_blendv_ps(_mm_add_ps(v4_all(1.57079637f), a), _mm_sub_ps(v4_all(1.57079637f), a), behind);
    return _mm_or_ps(_mm_blendv_ps(flat, up, steep), _mm_and_ps(y, v4_sign()));
}

/* ---- the arithmetic both ways of running the job share --------------------------------------------------------------- */
#define P_BITS(i) _mm_castsi128_ps(_mm_set1_epi32((int)(i)))
enum { CLIP_COSINE, CLIP_SQUARE };
#define FORCE_INLINE ANIM_INLINE
#define SK(name) pc_##name
#define V __m128
#define V_CHK int
#define V_PS(x) (x)
#define V_F(x) (x)
#define V_LANE(x, l) V4_LANE((x), (l))
#define V_TWICE(x) _mm_add_ps((x), (x))
#define V_FM(a, b, c_, k) _mm_mul_ps((a), (b))
#define V_FMA(a, b, c, c_, k) v4_madd((a), (b), (c))
#define V_FNMS(a, b, c, c_, k) v4_nmadd((a), (b), (c))
#define V_OUT_FM(a, b, c_, k) _mm_mul_ps((a), (b))
#define V_PRODUCT(a, b, c_, k) _mm_mul_ps((a), (b))
#define V_OUT_FMA(a, b, c, c_, k) v4_madd((a), (b), (c))
#define V_OUT_FNMS(a, b, c, c_, k) v4_nmadd((a), (b), (c))
#define V_IN(x, c_, k) ((void)0)
#define V_MUL(x, c_, k) ((void)0)
#define V_NEAR(x, c_, k) ((void)0)
#define V_ROOT(x, k) ((void)0)
#define V_RSQRT(x, k) v4_inverse_root(x)
#define V_EXACT_ROOTS
#define V_GT(a, b) _mm_cmpgt_ps((a), (b))
#include "j6cbbde_pose.h"
#undef FORCE_INLINE

#endif
