/* fx_pc.h -- what the effects' jobs share as PC code (arcs, particles, sparks, water; people and traffic use the first half):
 * the job's input as it lies in the game's memory, room in the frame's buffers, eight numbers at a time, half floats, a cheap
 * random generator, how much fog and light hide an effect.
 *
 * Eight at a time (f8, i8x): one AVX2 register, or two SSE ones on a processor without AVX2 (the module is built once for each).
 * All floats are plain host floats; fx_floats_on() makes numbers below 2^-126 zero while a job runs, the game's data has some and
 * they are slow. */
#ifndef NATIVES_SPU_FX_PC_H
#define NATIVES_SPU_FX_PC_H

#include <immintrin.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "njob.h"

#define FX_INLINE static inline __attribute__((always_inline))
#define FX_COLD   static __attribute__((noinline, cold, unused))
#if defined(_WIN32)
#define FX_TLS __declspec(thread)
#else
#define FX_TLS __thread
#endif

/* ------------------------------------------------------------------------------------------------------------------ */
/* Big-endian words                                                                                                    */
/* ------------------------------------------------------------------------------------------------------------------ */
FX_INLINE uint32_t fx_u32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
FX_INLINE uint32_t fx_u16(const uint8_t* p) { uint16_t v; memcpy(&v, p, 2); return __builtin_bswap16(v); }
FX_INLINE void fx_put32(uint8_t* p, uint32_t v) { v = __builtin_bswap32(v); memcpy(p, &v, 4); }
FX_INLINE void fx_put16(uint8_t* p, uint32_t v) { const uint16_t h = __builtin_bswap16((uint16_t)v); memcpy(p, &h, 2); }
FX_INLINE float fx_float(uint32_t bits) { float f; memcpy(&f, &bits, 4); return f; }
FX_INLINE uint32_t fx_bits(float f) { uint32_t v; memcpy(&v, &f, 4); return v; }
FX_INLINE float fx_f32(const uint8_t* p) { return fx_float(fx_u32(p)); }
FX_INLINE void fx_putf(uint8_t* p, float f) { fx_put32(p, fx_bits(f)); }
FX_INLINE __m128i fx_swap4(__m128i v) { return _mm_shuffle_epi8(v, NATIVE_BSWAP); }
FX_INLINE __m128 fx_vec(const uint8_t* p) { return _mm_castsi128_ps(fx_swap4(_mm_loadu_si128((const __m128i*)(const void*)p))); }
FX_INLINE void fx_put_vec(uint8_t* p, __m128 v) { _mm_storeu_si128((__m128i*)(void*)p, fx_swap4(_mm_castps_si128(v))); }
/* three words and a zero, from any address; nothing behind them is read */
FX_INLINE __m128 fx_vec3(const uint8_t* p)
{
    const __m128i xy = _mm_loadl_epi64((const __m128i*)(const void*)p);
    int32_t z;
    memcpy(&z, p + 8, 4);
    return _mm_castsi128_ps(fx_swap4(_mm_unpacklo_epi64(xy, _mm_cvtsi32_si128(z))));
}
FX_INLINE void fx_put_vec3(uint8_t* p, __m128 v)
{
    const __m128i w = fx_swap4(_mm_castps_si128(v));
    _mm_storel_epi64((__m128i*)(void*)p, w);
    const int32_t z = _mm_extract_epi32(w, 2);
    memcpy(p + 8, &z, 4);
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* One vector x, y, z, w                                                                                               */
/* ------------------------------------------------------------------------------------------------------------------ */
#define FX_ALL(v, i) _mm_shuffle_ps((v), (v), (i) * 0x55)
#if defined(__FMA__)
FX_INLINE __m128 fx_mad(__m128 a, __m128 b, __m128 c) { return _mm_fmadd_ps(a, b, c); }         /* a b + c */
#else
FX_INLINE __m128 fx_mad(__m128 a, __m128 b, __m128 c) { return _mm_add_ps(_mm_mul_ps(a, b), c); }
#endif
FX_INLINE __m128 fx_all(float f) { return _mm_set1_ps(f); }
FX_INLINE __m128 fx_xyz(__m128 v) { return _mm_blend_ps(v, _mm_setzero_ps(), 8); }
FX_INLINE float fx_lane0(__m128 v) { return _mm_cvtss_f32(v); }
FX_INLINE float fx_dot3(__m128 a, __m128 b)
{
    const __m128 m = _mm_mul_ps(a, b);
    return _mm_cvtss_f32(_mm_add_ss(_mm_add_ss(m, _mm_movehdup_ps(m)), _mm_movehl_ps(m, m)));
}
FX_INLINE __m128 fx_cross(__m128 a, __m128 b)
{
#define FX_YZX(v) _mm_shuffle_ps(v, v, _MM_SHUFFLE(3, 0, 2, 1))
    const __m128 t = _mm_sub_ps(_mm_mul_ps(a, FX_YZX(b)), _mm_mul_ps(b, FX_YZX(a)));
    return FX_YZX(t);
}
FX_INLINE float fx_root(float v) { return _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(v))); }
/* v / |v|; `otherwise` when v is next to nothing (or not a number) */
FX_INLINE __m128 fx_unit(__m128 v, __m128 otherwise)
{
    const float l = fx_dot3(v, v);
    return l > 1.0e-30f ? _mm_mul_ps(v, _mm_set1_ps(1.0f / fx_root(l))) : otherwise;
}
/* a unit vector across a unit vector: from the two axes that v has least of */
FX_INLINE __m128 fx_across(__m128 v)
{
    float f[4];
    _mm_storeu_ps(f, v);
    const float x = f[0] < 0 ? -f[0] : f[0], y = f[1] < 0 ? -f[1] : f[1], z = f[2] < 0 ? -f[2] : f[2];
    __m128 w;
    if (x > y) w = y > z ? _mm_setr_ps(f[1], -f[0], 0, 0) : _mm_setr_ps(f[2], 0, -f[0], 0);
    else       w = x > z ? _mm_setr_ps(f[1], -f[0], 0, 0) : _mm_setr_ps(0, f[2], -f[1], 0);
    return fx_unit(fx_cross(v, w), _mm_setr_ps(1, 0, 0, 0));
}
FX_INLINE float fx_clamp01(float v) { v = v < 1.0f ? v : 1.0f; return v > 0.0f ? v : 0.0f; }    /* no number: 1 */
FX_INLINE float fx_curve(const float k[3], float x) { return (k[2] * x + k[1]) * x + k[0]; }

/* a place: three columns and an offset, from 3 rows of 4 */
typedef struct { __m128 x, y, z, t; } fx_place;
FX_INLINE fx_place fx_rows(const uint8_t* p)
{
    __m128 a = fx_vec(p), b = fx_vec(p + 16), c = fx_vec(p + 32), d = _mm_setr_ps(0, 0, 0, 1);
    _MM_TRANSPOSE4_PS(a, b, c, d);
    const fx_place m = { a, b, c, d };
    return m;
}
FX_INLINE fx_place fx_columns(const uint8_t* p) { const fx_place m = { fx_vec(p), fx_vec(p + 16), fx_vec(p + 32), fx_vec(p + 48) }; return m; }
FX_INLINE __m128 fx_turned(const fx_place* m, __m128 v) { return fx_mad(m->z, FX_ALL(v, 2), fx_mad(m->y, FX_ALL(v, 1), _mm_mul_ps(m->x, FX_ALL(v, 0)))); }
FX_INLINE __m128 fx_placed(const fx_place* m, __m128 v) { return _mm_add_ps(fx_turned(m, v), m->t); }

/* the way back */
static inline fx_place fx_inverse(const fx_place* m)
{
    __m128 a = fx_cross(m->y, m->z), b = fx_cross(m->z, m->x), c = fx_cross(m->x, m->y), none = _mm_setzero_ps();
    const float det = fx_dot3(m->x, a);
    const __m128 per = fx_all(det != 0.0f ? 1.0f / det : 0.0f);
    a = _mm_mul_ps(a, per); b = _mm_mul_ps(b, per); c = _mm_mul_ps(c, per);
    _MM_TRANSPOSE4_PS(a, b, c, none);
    fx_place r = { fx_xyz(a), fx_xyz(b), fx_xyz(c), _mm_setzero_ps() };
    r.t = _mm_sub_ps(_mm_setzero_ps(), fx_turned(&r, m->t));
    return r;
}
/* a plane (normal, distance) taken to another space by `there`, whose way back is `back`; its normal is of unit length then */
static inline __m128 fx_moved_plane(const fx_place* back, const fx_place* there, __m128 p)
{
    const __m128 n = _mm_setr_ps(fx_dot3(back->x, p), fx_dot3(back->y, p), fx_dot3(back->z, p), 0.0f);
    const float d = _mm_cvtss_f32(FX_ALL(p, 3)) + fx_dot3(there->t, n), l = fx_root(fx_dot3(n, n));
    const __m128 v = _mm_blend_ps(n, fx_all(d), 8);
    return l > 0.01f ? _mm_mul_ps(v, fx_all(1.0f / l)) : v;
}

/* sine and cosine of four angles, |x| < 10^5: right to 2^-20 */
FX_INLINE void fx_sincos(__m128 x, __m128* sine, __m128* cosine)
{
    const __m128 kf = _mm_round_ps(_mm_mul_ps(x, fx_all(0.636619772f)), _MM_FROUND_TO_NEAREST_INT | _MM_FROUND_NO_EXC);     /* (also under fx_floats_cut) */
    const __m128i k = _mm_cvttps_epi32(kf);
    const __m128 r = fx_mad(kf, fx_all(4.37113900e-8f), fx_mad(kf, fx_all(-1.57079637f), x)), r2 = _mm_mul_ps(r, r);
    const __m128 c = fx_mad(fx_mad(fx_mad(r2, fx_all(-0.00136022479f), fx_all(0.0416566916f)), r2, fx_all(-0.499999017f)), r2, fx_all(1.0f));
    const __m128 s = fx_mad(fx_mad(fx_mad(r2, fx_all(-0.000195072687f), fx_all(0.00833207555f)), r2, fx_all(-0.166666523f)), _mm_mul_ps(r2, r), r);
    const __m128 odd = _mm_castsi128_ps(_mm_slli_epi32(k, 31));
    *sine = _mm_xor_ps(_mm_blendv_ps(s, c, odd), _mm_castsi128_ps(_mm_slli_epi32(_mm_srli_epi32(k, 1), 31)));
    *cosine = _mm_xor_ps(_mm_blendv_ps(c, s, odd), _mm_castsi128_ps(_mm_slli_epi32(_mm_srli_epi32(_mm_add_epi32(k, _mm_set1_epi32(1)), 1), 31)));
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Half floats. The game's have no infinity: their largest exponent is one like the others.                           */
/* ------------------------------------------------------------------------------------------------------------------ */
FX_INLINE float fx_from_half(uint32_t h)
{
    const uint32_t m = (h & 0x7FFFu) << 13;
    return fx_float((h & 0x8000u) << 16 | (m > 0x7FFFFFu ? m + 0x38000000u : 0u));
}
/* cut off toward zero, as the game's: a quantity that is read, changed a little and stored each frame drifts as it does there */
FX_INLINE uint32_t fx_to_half(float f)
{
    const uint32_t u = fx_bits(f), a = u & 0x7FFFFFFFu;
    if (a < 0x38800000u) return 0;
    return (u >> 16 & 0x8000u) | (a < 0x48000000u ? (a - 0x38000000u) >> 13 : 0x7FFFu);
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Eight at a time                                                                                                     */
/* ------------------------------------------------------------------------------------------------------------------ */
#if defined(__AVX2__) && defined(__FMA__)
typedef __m256 f8;
typedef __m256i i8x;
FX_INLINE f8 f8_all(float v) { return _mm256_set1_ps(v); }
FX_INLINE f8 f8_zero(void) { return _mm256_setzero_ps(); }
FX_INLINE f8 f8_load(const float* p) { return _mm256_loadu_ps(p); }
FX_INLINE void f8_store(float* p, f8 v) { _mm256_storeu_ps(p, v); }
FX_INLINE f8 f8_add(f8 a, f8 b) { return _mm256_add_ps(a, b); }
FX_INLINE f8 f8_sub(f8 a, f8 b) { return _mm256_sub_ps(a, b); }
FX_INLINE f8 f8_mul(f8 a, f8 b) { return _mm256_mul_ps(a, b); }
FX_INLINE f8 f8_div(f8 a, f8 b) { return _mm256_div_ps(a, b); }
FX_INLINE f8 f8_mad(f8 a, f8 b, f8 c) { return _mm256_fmadd_ps(a, b, c); }          /* a b + c */
FX_INLINE f8 f8_nms(f8 a, f8 b, f8 c) { return _mm256_fnmadd_ps(a, b, c); }         /* c - a b */
FX_INLINE f8 f8_min(f8 a, f8 b) { return _mm256_min_ps(a, b); }
FX_INLINE f8 f8_max(f8 a, f8 b) { return _mm256_max_ps(a, b); }
FX_INLINE f8 f8_root(f8 a) { return _mm256_sqrt_ps(a); }
FX_INLINE f8 f8_per_root(f8 a) { return _mm256_rsqrt_ps(a); }                       /* 1 / sqrt(a), right to 1 in 2700 */
FX_INLINE f8 f8_and(f8 a, f8 b) { return _mm256_and_ps(a, b); }
FX_INLINE f8 f8_andnot(f8 a, f8 b) { return _mm256_andnot_ps(a, b); }               /* b where a is not */
FX_INLINE f8 f8_or(f8 a, f8 b) { return _mm256_or_ps(a, b); }
FX_INLINE f8 f8_xor(f8 a, f8 b) { return _mm256_xor_ps(a, b); }
FX_INLINE f8 f8_gt(f8 a, f8 b) { return _mm256_cmp_ps(a, b, _CMP_GT_OQ); }
FX_INLINE f8 f8_ge(f8 a, f8 b) { return _mm256_cmp_ps(a, b, _CMP_GE_OQ); }
FX_INLINE f8 f8_pick(f8 no, f8 yes, f8 mask) { return _mm256_blendv_ps(no, yes, mask); }    /* by the mask's sign */
FX_INLINE uint32_t f8_mask(f8 a) { return (uint32_t)_mm256_movemask_ps(a); }
FX_INLINE f8 f8_of(i8x a) { return _mm256_cvtepi32_ps(a); }
FX_INLINE i8x f8_whole(f8 a) { return _mm256_cvttps_epi32(a); }                     /* toward zero */
FX_INLINE f8 f8_as(i8x a) { return _mm256_castsi256_ps(a); }
FX_INLINE i8x i8_as(f8 a) { return _mm256_castps_si256(a); }
FX_INLINE i8x i8_all(int32_t v) { return _mm256_set1_epi32(v); }
FX_INLINE i8x i8_load(const void* p) { return _mm256_loadu_si256((const __m256i*)p); }
FX_INLINE void i8_store(void* p, i8x v) { _mm256_storeu_si256((__m256i*)p, v); }
FX_INLINE i8x i8_add(i8x a, i8x b) { return _mm256_add_epi32(a, b); }
FX_INLINE i8x i8_sub(i8x a, i8x b) { return _mm256_sub_epi32(a, b); }
FX_INLINE i8x i8_mul(i8x a, i8x b) { return _mm256_mullo_epi32(a, b); }
FX_INLINE i8x i8_and(i8x a, i8x b) { return _mm256_and_si256(a, b); }
FX_INLINE i8x i8_or(i8x a, i8x b) { return _mm256_or_si256(a, b); }
FX_INLINE i8x i8_xor(i8x a, i8x b) { return _mm256_xor_si256(a, b); }
FX_INLINE i8x i8_gt(i8x a, i8x b) { return _mm256_cmpgt_epi32(a, b); }
FX_INLINE i8x i8_eq(i8x a, i8x b) { return _mm256_cmpeq_epi32(a, b); }
FX_INLINE i8x i8_min(i8x a, i8x b) { return _mm256_min_epi32(a, b); }
FX_INLINE i8x i8_max(i8x a, i8x b) { return _mm256_max_epi32(a, b); }
FX_INLINE i8x i8_pick(i8x no, i8x yes, i8x mask) { return _mm256_blendv_epi8(no, yes, mask); }
#define i8_left(a, n)  _mm256_slli_epi32((a), (n))
#define i8_right(a, n) _mm256_srli_epi32((a), (n))
FX_INLINE i8x i8_bytes(i8x v, __m128i order) { return _mm256_shuffle_epi8(v, _mm256_broadcastsi128_si256(order)); }     /* in each half */
FX_INLINE i8x i8_from16(__m128i v) { return _mm256_cvtepi16_epi32(v); }
FX_INLINE f8 f8_join(__m128 lo, __m128 hi) { return _mm256_insertf128_ps(_mm256_castps128_ps256(lo), hi, 1); }
FX_INLINE __m128 f8_low(f8 v) { return _mm256_castps256_ps128(v); }
FX_INLINE __m128 f8_high(f8 v) { return _mm256_extractf128_ps(v, 1); }
/* t[i], 0 <= i < 16 */
FX_INLINE f8 f8_table16(const float* t, i8x i)
{
    const __m256 a = _mm256_permutevar8x32_ps(_mm256_loadu_ps(t), i), b = _mm256_permutevar8x32_ps(_mm256_loadu_ps(t + 8), i);
    return _mm256_blendv_ps(a, b, _mm256_castsi256_ps(_mm256_slli_epi32(i, 28)));
}
/* t[i], 0 <= i < 8 */
FX_INLINE i8x i8_table8(const uint32_t* t, i8x i) { return _mm256_permutevar8x32_epi32(_mm256_loadu_si256((const __m256i*)(const void*)t), i); }
#else
typedef struct { __m128 a, b; } f8;
typedef struct { __m128i a, b; } i8x;
#define FX_F(op_, x_, y_)  const f8 r = { op_((x_).a, (y_).a), op_((x_).b, (y_).b) }; return r
#define FX_I(op_, x_, y_)  const i8x r = { op_((x_).a, (y_).a), op_((x_).b, (y_).b) }; return r
FX_INLINE f8 f8_all(float v) { const f8 r = { _mm_set1_ps(v), _mm_set1_ps(v) }; return r; }
FX_INLINE f8 f8_zero(void) { const f8 r = { _mm_setzero_ps(), _mm_setzero_ps() }; return r; }
FX_INLINE f8 f8_load(const float* p) { const f8 r = { _mm_loadu_ps(p), _mm_loadu_ps(p + 4) }; return r; }
FX_INLINE void f8_store(float* p, f8 v) { _mm_storeu_ps(p, v.a); _mm_storeu_ps(p + 4, v.b); }
FX_INLINE f8 f8_add(f8 a, f8 b) { FX_F(_mm_add_ps, a, b); }
FX_INLINE f8 f8_sub(f8 a, f8 b) { FX_F(_mm_sub_ps, a, b); }
FX_INLINE f8 f8_mul(f8 a, f8 b) { FX_F(_mm_mul_ps, a, b); }
FX_INLINE f8 f8_div(f8 a, f8 b) { FX_F(_mm_div_ps, a, b); }
FX_INLINE f8 f8_mad(f8 a, f8 b, f8 c) { return f8_add(f8_mul(a, b), c); }
FX_INLINE f8 f8_nms(f8 a, f8 b, f8 c) { return f8_sub(c, f8_mul(a, b)); }
FX_INLINE f8 f8_min(f8 a, f8 b) { FX_F(_mm_min_ps, a, b); }
FX_INLINE f8 f8_max(f8 a, f8 b) { FX_F(_mm_max_ps, a, b); }
FX_INLINE f8 f8_root(f8 a) { const f8 r = { _mm_sqrt_ps(a.a), _mm_sqrt_ps(a.b) }; return r; }
FX_INLINE f8 f8_per_root(f8 a) { const f8 r = { _mm_rsqrt_ps(a.a), _mm_rsqrt_ps(a.b) }; return r; }
FX_INLINE f8 f8_and(f8 a, f8 b) { FX_F(_mm_and_ps, a, b); }
FX_INLINE f8 f8_andnot(f8 a, f8 b) { FX_F(_mm_andnot_ps, a, b); }
FX_INLINE f8 f8_or(f8 a, f8 b) { FX_F(_mm_or_ps, a, b); }
FX_INLINE f8 f8_xor(f8 a, f8 b) { FX_F(_mm_xor_ps, a, b); }
FX_INLINE f8 f8_gt(f8 a, f8 b) { FX_F(_mm_cmpgt_ps, a, b); }
FX_INLINE f8 f8_ge(f8 a, f8 b) { FX_F(_mm_cmpge_ps, a, b); }
FX_INLINE f8 f8_pick(f8 no, f8 yes, f8 mask) { const f8 r = { _mm_blendv_ps(no.a, yes.a, mask.a), _mm_blendv_ps(no.b, yes.b, mask.b) }; return r; }
FX_INLINE uint32_t f8_mask(f8 a) { return (uint32_t)_mm_movemask_ps(a.a) | (uint32_t)_mm_movemask_ps(a.b) << 4; }
FX_INLINE f8 f8_of(i8x a) { const f8 r = { _mm_cvtepi32_ps(a.a), _mm_cvtepi32_ps(a.b) }; return r; }
FX_INLINE i8x f8_whole(f8 a) { const i8x r = { _mm_cvttps_epi32(a.a), _mm_cvttps_epi32(a.b) }; return r; }
FX_INLINE f8 f8_as(i8x a) { const f8 r = { _mm_castsi128_ps(a.a), _mm_castsi128_ps(a.b) }; return r; }
FX_INLINE i8x i8_as(f8 a) { const i8x r = { _mm_castps_si128(a.a), _mm_castps_si128(a.b) }; return r; }
FX_INLINE i8x i8_all(int32_t v) { const i8x r = { _mm_set1_epi32(v), _mm_set1_epi32(v) }; return r; }
FX_INLINE i8x i8_load(const void* p) { const i8x r = { _mm_loadu_si128((const __m128i*)p), _mm_loadu_si128((const __m128i*)p + 1) }; return r; }
FX_INLINE void i8_store(void* p, i8x v) { _mm_storeu_si128((__m128i*)p, v.a); _mm_storeu_si128((__m128i*)p + 1, v.b); }
FX_INLINE i8x i8_add(i8x a, i8x b) { FX_I(_mm_add_epi32, a, b); }
FX_INLINE i8x i8_sub(i8x a, i8x b) { FX_I(_mm_sub_epi32, a, b); }
FX_INLINE i8x i8_mul(i8x a, i8x b) { FX_I(_mm_mullo_epi32, a, b); }
FX_INLINE i8x i8_and(i8x a, i8x b) { FX_I(_mm_and_si128, a, b); }
FX_INLINE i8x i8_or(i8x a, i8x b) { FX_I(_mm_or_si128, a, b); }
FX_INLINE i8x i8_xor(i8x a, i8x b) { FX_I(_mm_xor_si128, a, b); }
FX_INLINE i8x i8_gt(i8x a, i8x b) { FX_I(_mm_cmpgt_epi32, a, b); }
FX_INLINE i8x i8_eq(i8x a, i8x b) { FX_I(_mm_cmpeq_epi32, a, b); }
FX_INLINE i8x i8_min(i8x a, i8x b) { FX_I(_mm_min_epi32, a, b); }
FX_INLINE i8x i8_max(i8x a, i8x b) { FX_I(_mm_max_epi32, a, b); }
FX_INLINE i8x i8_pick(i8x no, i8x yes, i8x mask) { const i8x r = { _mm_blendv_epi8(no.a, yes.a, mask.a), _mm_blendv_epi8(no.b, yes.b, mask.b) }; return r; }
#define i8_left(v, n)  ((i8x){ _mm_slli_epi32((v).a, (n)), _mm_slli_epi32((v).b, (n)) })
#define i8_right(v, n) ((i8x){ _mm_srli_epi32((v).a, (n)), _mm_srli_epi32((v).b, (n)) })
FX_INLINE i8x i8_bytes(i8x v, __m128i order) { const i8x r = { _mm_shuffle_epi8(v.a, order), _mm_shuffle_epi8(v.b, order) }; return r; }
FX_INLINE i8x i8_from16(__m128i v) { const i8x r = { _mm_cvtepi16_epi32(v), _mm_cvtepi16_epi32(_mm_unpackhi_epi64(v, v)) }; return r; }
FX_INLINE f8 f8_join(__m128 lo, __m128 hi) { const f8 r = { lo, hi }; return r; }
FX_INLINE __m128 f8_low(f8 v) { return v.a; }
FX_INLINE __m128 f8_high(f8 v) { return v.b; }
FX_INLINE f8 f8_table16(const float* t, i8x i)
{
    uint32_t k[8];
    float v[8];
    i8_store(k, i);
    for (int n = 0; n < 8; n++) v[n] = t[k[n] & 15u];
    return f8_load(v);
}
FX_INLINE i8x i8_table8(const uint32_t* t, i8x i)
{
    uint32_t k[8];
    i8_store(k, i);
    for (int n = 0; n < 8; n++) k[n] = t[k[n] & 7u];
    return i8_load(k);
}
#endif

/* the same table of words */
FX_INLINE i8x i8_table16(const uint32_t* t, i8x i)
{
#if defined(__AVX2__) && defined(__FMA__)
    const __m256i a = _mm256_permutevar8x32_epi32(_mm256_loadu_si256((const __m256i*)(const void*)t), i);
    const __m256i b = _mm256_permutevar8x32_epi32(_mm256_loadu_si256((const __m256i*)(const void*)(t + 8)), i);
    return _mm256_castps_si256(_mm256_blendv_ps(_mm256_castsi256_ps(a), _mm256_castsi256_ps(b), _mm256_castsi256_ps(_mm256_slli_epi32(i, 28))));
#else
    uint32_t k[8];
    i8_store(k, i);
    for (int n = 0; n < 8; n++) k[n] = t[k[n] & 15u];
    return i8_load(k);
#endif
}
FX_INLINE f8 f8_signs(void) { return f8_as(i8_all((int32_t)0x80000000u)); }
FX_INLINE f8 f8_clamp01(f8 v) { return f8_max(f8_min(v, f8_all(1.0f)), f8_zero()); }        /* no number: 1 */
FX_INLINE f8 f8_curve(const float k[3], f8 x) { return f8_mad(f8_mad(f8_all(k[2]), x, f8_all(k[1])), x, f8_all(k[0])); }
FX_INLINE i8x i8_swap(i8x v) { return i8_bytes(v, NATIVE_BSWAP); }
FX_INLINE float fx_least(__m128 v) { v = _mm_min_ps(v, _mm_movehl_ps(v, v)); return _mm_cvtss_f32(_mm_min_ss(v, _mm_movehdup_ps(v))); }
FX_INLINE float fx_most(__m128 v) { v = _mm_max_ps(v, _mm_movehl_ps(v, v)); return _mm_cvtss_f32(_mm_max_ss(v, _mm_movehdup_ps(v))); }
FX_INLINE float f8_least(f8 v) { return fx_least(_mm_min_ps(f8_low(v), f8_high(v))); }
FX_INLINE float f8_most(f8 v) { return fx_most(_mm_max_ps(f8_low(v), f8_high(v))); }

/* eight halves (in the low 16 bits of each lane; what is above them does not matter), and back, cut off toward zero */
FX_INLINE f8 f8_from_half(i8x h)
{
    const i8x m = i8_left(i8_and(h, i8_all(0x7FFF)), 13);
    const i8x v = i8_and(i8_add(m, i8_all(0x38000000)), i8_gt(m, i8_all(0x007FFFFF)));
    return f8_as(i8_or(v, i8_left(i8_and(h, i8_all(0x8000)), 16)));
}
FX_INLINE i8x f8_to_half(f8 v)
{
    const i8x u = i8_as(v), a = i8_and(u, i8_all(0x7FFFFFFF));
    i8x h = i8_min(i8_right(i8_sub(a, i8_all(0x38000000)), 13), i8_all(0x7FFF));            /* (too small: a large number, see below) */
    h = i8_and(h, i8_gt(a, i8_all(0x387FFFFF)));
    return i8_or(h, i8_and(i8_right(u, 16), i8_all(0x8000)));
}

/* sine and cosine of eight angles, as fx_sincos */
FX_INLINE void f8_sincos(f8 x, f8* sine, f8* cosine)
{
#if defined(__AVX2__) && defined(__FMA__)
    const i8x k = _mm256_cvtps_epi32(f8_mul(x, f8_all(0.636619772f)));
    const f8 kf = f8_of(k), r = f8_mad(kf, f8_all(4.37113900e-8f), f8_mad(kf, f8_all(-1.57079637f), x)), r2 = f8_mul(r, r);
    const f8 c = f8_mad(f8_mad(f8_mad(r2, f8_all(-0.00136022479f), f8_all(0.0416566916f)), r2, f8_all(-0.499999017f)), r2, f8_all(1.0f));
    const f8 s = f8_mad(f8_mad(f8_mad(r2, f8_all(-0.000195072687f), f8_all(0.00833207555f)), r2, f8_all(-0.166666523f)), f8_mul(r2, r), r);
    const f8 odd = f8_as(i8_left(k, 31));
    *sine = f8_xor(f8_pick(s, c, odd), f8_as(i8_left(i8_right(k, 1), 31)));
    *cosine = f8_xor(f8_pick(c, s, odd), f8_as(i8_left(i8_right(i8_add(k, i8_all(1)), 1), 31)));
#else
    fx_sincos(x.a, &sine->a, &cosine->a);
    fx_sincos(x.b, &sine->b, &cosine->b);
#endif
}

/* Two colours mixed byte by byte; share: 0..1 of the second. All values from the one to the other have equal parts of the way, the ends
 * too (no rounding to the nearest): the PS3's rule. With it an effect that fades out is drawn for as many frames as there. */
FX_INLINE i8x i8_mix_bytes(i8x a, i8x b, f8 share)
{
    const i8x low = i8_all(0x00FF00FF), s = f8_whole(f8_mul(share, f8_all(32767.0f))), by = i8_or(s, i8_left(s, 16));
    const i8x a0 = i8_and(a, low), a1 = i8_and(i8_right(a, 8), low), b0 = i8_and(b, low), b1 = i8_and(i8_right(b, 8), low);
    /* the lower one + (difference + 1) x the higher one's share */
#if defined(__AVX2__) && defined(__FMA__)
    const __m256i all = _mm256_set1_epi16(0x7FFF), one = _mm256_set1_epi16(1);
#define FX_BETWEEN(x, y) _mm256_add_epi16(_mm256_min_epi16(x, y), _mm256_mulhi_epi16(_mm256_slli_epi16(_mm256_add_epi16(_mm256_abs_epi16(_mm256_sub_epi16(y, x)), one), 1), \
                                                                                 _mm256_xor_si256(by, _mm256_and_si256(_mm256_cmpgt_epi16(x, y), all))))
    return i8_or(FX_BETWEEN(a0, b0), i8_left(FX_BETWEEN(a1, b1), 8));
#else
    const __m128i all = _mm_set1_epi16(0x7FFF), one = _mm_set1_epi16(1);
#define FX_BETWEEN(x, y, h) _mm_add_epi16(_mm_min_epi16((x).h, (y).h), _mm_mulhi_epi16(_mm_slli_epi16(_mm_add_epi16(_mm_abs_epi16(_mm_sub_epi16((y).h, (x).h)), one), 1), \
                                                                                      _mm_xor_si128(by.h, _mm_and_si128(_mm_cmpgt_epi16((x).h, (y).h), all))))
    const i8x r0 = { FX_BETWEEN(a0, b0, a), FX_BETWEEN(a0, b0, b) }, r1 = { FX_BETWEEN(a1, b1, a), FX_BETWEEN(a1, b1, b) };
    return i8_or(r0, i8_left(r1, 8));
#endif
#undef FX_BETWEEN
}
/* a colour whose last byte, the opacity, is taken times 0..1 */
FX_INLINE i8x i8_faded(i8x colour, f8 by)
{
    const i8x a = f8_whole(f8_mad(f8_of(i8_right(colour, 24)), by, f8_all(0.5f)));
    return i8_or(i8_and(colour, i8_all(0x00FFFFFF)), i8_left(a, 24));
}

/* The lanes named in `mask` go to `to`, one behind the other; eight are written in any case. */
FX_INLINE void f8_squeeze(float* to, f8 v, uint32_t mask)
{
#if defined(__AVX2__) && defined(__FMA__)
#define FX_Q1(m, n) ((uint64_t)((m) >> (n) & 1) * ((uint64_t)(n) << 8 * (__builtin_popcount((m) & ((1 << (n)) - 1)))))
#define FX_Q(m) (FX_Q1(m, 0) | FX_Q1(m, 1) | FX_Q1(m, 2) | FX_Q1(m, 3) | FX_Q1(m, 4) | FX_Q1(m, 5) | FX_Q1(m, 6) | FX_Q1(m, 7))
#define FX_Q4(m) FX_Q(m), FX_Q((m) + 1), FX_Q((m) + 2), FX_Q((m) + 3)
#define FX_Q16(m) FX_Q4(m), FX_Q4((m) + 4), FX_Q4((m) + 8), FX_Q4((m) + 12)
#define FX_Q64(m) FX_Q16(m), FX_Q16((m) + 16), FX_Q16((m) + 32), FX_Q16((m) + 48)
    static const uint64_t order[256] = { FX_Q64(0), FX_Q64(64), FX_Q64(128), FX_Q64(192) };
    _mm256_storeu_ps(to, _mm256_permutevar8x32_ps(v, _mm256_cvtepu8_epi32(_mm_loadl_epi64((const __m128i*)(const void*)&order[mask]))));
#else
#define FX_B(n) (4 * (n)), (4 * (n) + 1), (4 * (n) + 2), (4 * (n) + 3)
#define FX_R(a, b, c, d) { FX_B(a), FX_B(b), FX_B(c), FX_B(d) }
    static const uint8_t order[16][16] = {
        FX_R(0, 0, 0, 0), FX_R(0, 0, 0, 0), FX_R(1, 0, 0, 0), FX_R(0, 1, 0, 0), FX_R(2, 0, 0, 0), FX_R(0, 2, 0, 0), FX_R(1, 2, 0, 0), FX_R(0, 1, 2, 0),
        FX_R(3, 0, 0, 0), FX_R(0, 3, 0, 0), FX_R(1, 3, 0, 0), FX_R(0, 1, 3, 0), FX_R(2, 3, 0, 0), FX_R(0, 2, 3, 0), FX_R(1, 2, 3, 0), FX_R(0, 1, 2, 3) };
    _mm_storeu_ps(to, _mm_castsi128_ps(_mm_shuffle_epi8(_mm_castps_si128(v.a), _mm_loadu_si128((const __m128i*)(const void*)order[mask & 15]))));
    _mm_storeu_ps(to + __builtin_popcount(mask & 15), _mm_castsi128_ps(_mm_shuffle_epi8(_mm_castps_si128(v.b), _mm_loadu_si128((const __m128i*)(const void*)order[mask >> 4]))));
#endif
}
/* the first n lanes */
FX_INLINE f8 f8_first(uint32_t n)
{
    static const int32_t k[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };
    return f8_as(i8_gt(i8_all((int32_t)n), i8_load(k)));
}

/* Eight columns of eight to eight rows */
FX_INLINE void f8_transpose(f8 v[8])
{
#if defined(__AVX2__) && defined(__FMA__)
    __m256 t[8], u[8];
    for (int i = 0; i < 4; i++) { t[2 * i] = _mm256_unpacklo_ps(v[2 * i], v[2 * i + 1]); t[2 * i + 1] = _mm256_unpackhi_ps(v[2 * i], v[2 * i + 1]); }
    for (int i = 0; i < 2; i++) {
        u[4 * i] = _mm256_shuffle_ps(t[4 * i], t[4 * i + 2], 0x44); u[4 * i + 1] = _mm256_shuffle_ps(t[4 * i], t[4 * i + 2], 0xEE);
        u[4 * i + 2] = _mm256_shuffle_ps(t[4 * i + 1], t[4 * i + 3], 0x44); u[4 * i + 3] = _mm256_shuffle_ps(t[4 * i + 1], t[4 * i + 3], 0xEE);
    }
    for (int i = 0; i < 4; i++) { v[i] = _mm256_permute2f128_ps(u[i], u[i + 4], 0x20); v[i + 4] = _mm256_permute2f128_ps(u[i], u[i + 4], 0x31); }
#else
    __m128 q[4][4];                                         /* the four quarters */
    for (int i = 0; i < 4; i++) { q[0][i] = v[i].a; q[1][i] = v[i].b; q[2][i] = v[i + 4].a; q[3][i] = v[i + 4].b; }
    for (int k = 0; k < 4; k++) _MM_TRANSPOSE4_PS(q[k][0], q[k][1], q[k][2], q[k][3]);
    for (int i = 0; i < 4; i++) { v[i].a = q[0][i]; v[i].b = q[2][i]; v[i + 4].a = q[1][i]; v[i + 4].b = q[3][i]; }
#endif
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Random numbers: the game's come from a table that a linear generator shuffles, one by one. Nobody can tell these    */
/* from them, and eight are made at once.                                                                              */
/* ------------------------------------------------------------------------------------------------------------------ */
FX_INLINE uint32_t fx_mix(uint32_t h)
{
    h = (h ^ h >> 15) * 0x85EBCA77u;
    h = (h ^ h >> 13) * 0xC2B2AE3Du;
    return h ^ h >> 16;
}
FX_INLINE i8x i8_mix(i8x h)
{
    h = i8_mul(i8_xor(h, i8_right(h, 15)), i8_all((int32_t)0x85EBCA77u));
    h = i8_mul(i8_xor(h, i8_right(h, 13)), i8_all((int32_t)0xC2B2AE3Du));
    return i8_xor(h, i8_right(h, 16));
}
typedef struct { uint32_t at; } fx_random;
FX_INLINE void fx_random_start(fx_random* r, uint32_t seed) { r->at = fx_mix(seed * 0x9E3779B1u + 0x3C6EF35Fu); }
FX_INLINE uint32_t fx_draw(fx_random* r) { return fx_mix(r->at += 0x9E3779B1u); }                               /* 32 bits */
FX_INLINE float fx_share(fx_random* r) { return (float)(int32_t)(fx_draw(r) >> 8) * 0x1p-24f; }                 /* 0 <= x < 1 */
FX_INLINE float fx_between(fx_random* r, float lo, float hi) { return (hi - lo) * fx_share(r) + lo; }
FX_INLINE float fx_range(fx_random* r, const uint8_t* p) { const float lo = fx_f32(p); return fx_between(r, lo, fx_f32(p + 4)); }     /* two words */
FX_INLINE i8x i8_draw(fx_random* r)
{
    static const int32_t step[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    const i8x n = i8_add(i8_all((int32_t)r->at), i8_mul(i8_load(step), i8_all((int32_t)0x9E3779B1u)));
    r->at += 8u * 0x9E3779B1u;
    return i8_mix(n);
}
FX_INLINE f8 f8_share(i8x drawn) { return f8_mul(f8_of(i8_right(drawn, 8)), f8_all(0x1p-24f)); }

/* ------------------------------------------------------------------------------------------------------------------ */
/* A job's input and output                                                                                            */
/* ------------------------------------------------------------------------------------------------------------------ */
/* why a job is left to the older way (nj->fallback), and what the log calls it; the last two: fx_check.h */
enum { FX_LIST = 1, FX_ADDRESS = 2, FX_PARAMS = 4, FX_SIZE = 8, FX_KIND = 16, FX_NUMBER = 32, FX_RANDOM = 64, FX_CLOSE = 128 };
__attribute__((unused)) static const char* const fx_reasons[] = { "its list of inputs", "memory that is not there", "its parameters", "its size",
    "a kind it does not know", "numbers it does not know", "not compared: random", "not compared: a last digit decides", NULL };
FX_COLD int fx_decline(wws_njob* nj, uint32_t why, uint32_t ea, uint32_t size)
{
    nj->fallback |= why;
    nj->bad_ea = ea;
    nj->bad_size = size;
    return 0;
}

/* The pieces a buffer set's DMA list names, seen as one run of bytes, as the SPU had them; nothing is copied. */
enum { FX_PIECES = 128 };
typedef struct {
    wws_njob* nj;
    uint32_t count, size;
    struct { uint32_t at, size, ea; } piece[FX_PIECES];
} fx_input;

static inline int fx_open(fx_input* in, wws_njob* nj, uint32_t set)
{
    const wws_nbuf* const b = &nj->buf[set];
    in->nj = nj;
    in->count = in->size = 0;
    if (!b->used || !b->load) return fx_decline(nj, FX_LIST, b->ea, b->size);
    if (!b->list) {
        in->count = 1;
        in->piece[0].at = 0; in->piece[0].size = in->size = b->size; in->piece[0].ea = b->ea;
        return 1;
    }
    const uint8_t* const list = nj->read(nj, b->ea, b->size);
    if (!list) return fx_decline(nj, FX_ADDRESS, b->ea, b->size);
    for (uint32_t o = 0; o + 8 <= b->size; o += 8) {
        const uint32_t size = fx_u32(list + o) & 0x7FFFu, ea = fx_u32(list + o + 4);
        if (!size) continue;
        if (in->count && in->piece[in->count - 1].ea + in->piece[in->count - 1].size == ea) {   /* goes on where the last one ends */
            in->piece[in->count - 1].size += size;
            in->size += size;
            continue;
        }
        if (in->count == FX_PIECES || (ea & 15u) || (in->size & 15u)) return fx_decline(nj, FX_LIST, ea, size);
        in->piece[in->count].at = in->size; in->piece[in->count].size = size; in->piece[in->count].ea = ea;
        in->count++;
        in->size += size;
    }
    return in->count ? 1 : fx_decline(nj, FX_LIST, b->ea, b->size);
}
/* [at, at + size) of it in the game's memory; NULL: it is not in one piece, or not there */
static inline const uint8_t* fx_part(const fx_input* in, uint32_t at, uint32_t size)
{
    for (uint32_t i = 0; i < in->count; i++)
        if (at >= in->piece[i].at && at - in->piece[i].at + size <= in->piece[i].size && at - in->piece[i].at < in->piece[i].size)
            return in->nj->read(in->nj, in->piece[i].ea + (at - in->piece[i].at), size);
    return NULL;
}
/* the same as a copy at `to`; 0 = it is not there */
static inline int fx_copy_part(const fx_input* in, uint8_t* to, uint32_t at, uint32_t size)
{
    for (uint32_t i = 0; i < in->count && size; i++) {
        if (at < in->piece[i].at || at >= in->piece[i].at + in->piece[i].size) continue;
        const uint32_t from = at - in->piece[i].at, left = in->piece[i].size - from, n = left < size ? left : size;
        const uint8_t* const p = in->nj->read(in->nj, in->piece[i].ea + from, n);
        if (!p) return 0;
        memcpy(to, p, n);
        to += n; at += n; size -= n;
    }
    return size == 0;
}
/* the same in place if it is in one piece, else as a copy at `room` */
static inline const uint8_t* fx_see(const fx_input* in, uint32_t at, uint32_t size, uint8_t* room, uint32_t room_size)
{
    const uint8_t* const p = fx_part(in, at, size);
    return p ? p : size <= room_size && fx_copy_part(in, room, at, size) ? room : NULL;
}

/* Is the cursor of a frame's buffer there to be moved? To be asked before anything is written. */
static inline int fx_cursor(wws_njob* nj, uint32_t ea) { return !(ea & 3u) && nj->read(nj, ea, 4) != NULL; }
/* Room in it; 0 = none left (the cursor has moved all the same). Nothing wanted: the cursor's line, which every job of the
 * frame wants, is left alone; only a recording (nj->job == NULL) expects to see it touched. */
static inline uint32_t fx_room(wws_njob* nj, uint32_t cursor, uint32_t end, uint32_t size)
{
    if (!size && nj->job) return 0;
    const uint32_t ea = nj->atomic_add(nj, cursor, size);
    return !size || ea + size > end ? 0 : ea;
}
/* a long output; size is a multiple of 16. marks: how it is to be compared (fx_check.h), NULL in the game */
static inline void fx_put(wws_njob* nj, uint32_t ea, const uint8_t* from, uint32_t size, const uint8_t* marks)
{
    for (uint32_t o = 0; o < size; o += 0x4000) nj->put(nj, ea + o, from + o, size - o < 0x4000 ? size - o : 0x4000, marks ? marks + o : NULL);
}
/* The output that tells the game where the others are and how many: it goes last, and is seen after them. */
static inline void fx_put_last(wws_njob* nj, uint32_t ea, const uint8_t* from, uint32_t size, const uint8_t* marks)
{
    __atomic_thread_fence(__ATOMIC_RELEASE);
    nj->put(nj, ea, from, size, marks);
}

/* is [a, a + size) inside of a local store? (the entries inside the translated jobs) */
static inline int fx_in_store(uint32_t a, uint32_t size) { return a <= 0x40000u && size <= 0x40000u - a; }

/* numbers below 2^-126 are 0 while a job runs */
FX_INLINE unsigned fx_floats_on(void) { const unsigned was = _mm_getcsr(); _mm_setcsr((was & ~0x6000u) | 0x8040u); return was; }
FX_INLINE void fx_floats_off(unsigned was) { _mm_setcsr(was); }
/* The same with sums cut off toward zero, as on the PS3: for jobs whose numbers decide something, so that what is exactly equal
 * there falls to the same side here. A sum too great for a float is then the greatest float, not infinity. */
FX_INLINE unsigned fx_floats_cut(void) { const unsigned was = _mm_getcsr(); _mm_setcsr(was | 0xE040u); return was; }

/* A job's own switch: PS3_PC_FX has the names of the jobs that run as PC code on the game's memory (arcs, particles, sparks,
 * debris, water, people, traffic); 0 = none, not set or 1 = all. The others take the older way. */
static inline int fx_switch(const char* name)
{
    const char* p = getenv("PS3_PC_FX");
    const size_t n = strlen(name);
    if (!p || !*p || (p[0] == '1' && !p[1])) return 1;
    while (*p) {
        const char* end = p;
        while (*end && *end != ',') end++;
        if ((size_t)(end - p) == n && !memcmp(p, name, n)) return 1;
        p = *end ? end + 1 : end;
    }
    return 0;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* What hides an effect: the view block every emitter's settings begin with                                            */
/* ------------------------------------------------------------------------------------------------------------------ */
enum {
    FX_VIEW_DEPTH = 0x00,       /* the axis into the picture */
    FX_VIEW_MAP   = 0x7C,       /* b: a map of 64 x 36 texels (RGBA) goes with it */
    FX_VIEW_FOG   = 0x7D,       /* b: fades with depth */
    FX_VIEW_PLANES= 0xA0,       /* 4 planes: normal, distance */
    FX_VIEW_EYE   = 0x110,
    FX_VIEW_NOW   = 0x120,      /* 1440 a second */
    FX_VIEW_STEP  = 0x124,      /* f: seconds */
    FX_VIEW_POINTS= 0x128,      /* the frame's memory for what is drawn: its cursor's address and its end */
    FX_VIEW_POINTS_END = 0x12C,
    FX_VIEW_RECORDS = 0x130,    /* and for the effects' own records */
    FX_VIEW_RECORDS_END = 0x134,
    FX_MAP_SIZE   = 9216,
};

/* What is left of an effect at v (from the eye), 0..1. The map has for each part of the picture how much hides what lies behind
 * each of four depths. */
static inline float fx_seen_in_map(const uint8_t* view, const uint8_t* map, __m128 v)
{
    const float depth = fx_dot3(v, fx_vec(view + FX_VIEW_DEPTH));
    const fx_place m = fx_columns(view + 0x10);
    float q[4], f[4], k[3];
    _mm_storeu_ps(q, fx_turned(&m, v));
    const float per_w = q[3] != 0.0f ? 1.0f / q[3] : 0.0f;
    float x = q[0] * per_w * 0.5f + 0.5f, y = q[1] * per_w * -0.5f + 0.5f;
    x = x < 0.9921875f ? x : 0.9921875f; x = x > 0.0078125f ? x : 0.0078125f;
    y = y < 0.98611110f ? y : 0.98611110f; y = y > 0.01388889f ? y : 0.01388889f;
    int32_t texel;
    memcpy(&texel, map + 4u * ((uint32_t)(y * 36.0f) * 64u + (uint32_t)(x * 64.0f)), 4);
    __m128 s = _mm_mul_ps(_mm_sub_ps(fx_all(depth), fx_vec(view + 0x50)), fx_vec(view + 0x60));
    s = _mm_max_ps(_mm_min_ps(s, fx_all(1.0f)), _mm_setzero_ps());
    _mm_storeu_ps(f, _mm_mul_ps(_mm_mul_ps(_mm_cvtepi32_ps(_mm_cvtepu8_epi32(_mm_cvtsi32_si128(texel))), fx_all(1.0f / 255.0f)), s));
    for (int i = 0; i < 3; i++) k[i] = fx_f32(view + 0x70 + 4 * i);
    return 1.0f - fx_clamp01(fx_curve(k, fx_clamp01(f[0] + f[1] + f[2] + f[3])));
}
static inline float fx_seen_in_fog(const uint8_t* view, __m128 v)
{
    float k[3];
    for (int i = 0; i < 3; i++) k[i] = fx_f32(view + 0x8C + 4 * i);
    const float f = fx_clamp01(fx_dot3(v, fx_vec(view + FX_VIEW_DEPTH)) * fx_f32(view + 0x84) + fx_f32(view + 0x80)) * fx_f32(view + 0x88);
    return 1.0f - fx_clamp01(fx_curve(k, f));
}

#endif
