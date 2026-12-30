/* Vector and matrix math of the game in SSE4.1 (with FMA3 where the build has it), to the bit of the translated code.
 *
 * A Mat4 is four rows: the three axes and the position, so a point p becomes x*p.x + y*p.y + z*p.z + pos.
 *
 * What decides about the bits:
 *  - The PS3 multiplies and adds in one step, rounded once (vmaddfp: a*c + b). mulAdd / subMul do that: with FMA3 the
 *    instruction, without it the exact product and the sum in double, then one rounding to float, as the
 *    translation does on such a processor (engine/runtime/ppu/ppu_vmx_sse.h, vmxs_fma4).
 *  - Its vector unit has no plain multiply: the game writes a*c + 0. That is mul: one rounding, and never -0.
 *  - Denormals are zero there (the sign kept). The code here lets them through and flushes what it hands back
 *    (flushed): a value in between that is a denormal changes no sum of ordinary size.
 *  - The bits of a NaN differ between the two processors. A function that would hand one back declines before it has
 *    written anything, and the translated code runs (numbers()). */
#pragma once
#include "game_memory.h"

namespace game {

PC_INLINE Vec splat(float f) { return _mm_set1_ps(f); }
PC_INLINE Vec zero() { return _mm_setzero_ps(); }
PC_INLINE Vec one() { return _mm_set1_ps(1.0f); }
PC_INLINE Vec signBits() { return _mm_set1_ps(-0.0f); }
template <int I> PC_INLINE Vec lane(Vec v) { return _mm_shuffle_ps(v, v, I * 0x55); }
PC_INLINE float first(Vec v) { return _mm_cvtss_f32(v); }

PC_INLINE Vec add(Vec a, Vec b) { return _mm_add_ps(a, b); }
PC_INLINE Vec sub(Vec a, Vec b) { return _mm_sub_ps(a, b); }
PC_INLINE Vec mul(Vec a, Vec b) { return _mm_add_ps(_mm_mul_ps(a, b), _mm_setzero_ps()); }
PC_INLINE Vec negate(Vec v) { return _mm_sub_ps(_mm_setzero_ps(), v); }                 /* 0 - v, as the game does it */
PC_INLINE Vec absolute(Vec v) { return _mm_andnot_ps(signBits(), v); }
PC_INLINE Vec w0(Vec v) { return _mm_blend_ps(v, _mm_setzero_ps(), 8); }                /* a direction: w = 0 */
PC_INLINE Vec w1(Vec v) { return _mm_blend_ps(v, _mm_set1_ps(1.0f), 8); }               /* a point: w = 1 */

/* a vector ready for mulAdd: with FMA3 itself, without it the four numbers as doubles */
#if defined(__FMA__)
struct Wide { Vec v; };
PC_INLINE Wide widen(Vec v) { return Wide{v}; }
PC_INLINE Wide widenSplat(Vec v) { return Wide{v}; }                                    /* (all lanes the same) */
PC_INLINE Wide wideMulAdd(Wide a, Wide b, Wide c) { return Wide{_mm_fmadd_ps(a.v, b.v, c.v)}; }
PC_INLINE Vec mulAdd(Wide a, Wide b, Wide c) { return _mm_fmadd_ps(a.v, b.v, c.v); }    /* a*b + c */
PC_INLINE Vec subMul(Wide c, Wide a, Wide b) { return _mm_xor_ps(_mm_fmsub_ps(a.v, b.v, c.v), signBits()); }   /* -(a*b - c) */
#else
struct Wide { __m128d lo, hi; };
PC_INLINE Wide widen(Vec v) { return Wide{_mm_cvtps_pd(v), _mm_cvtps_pd(_mm_movehl_ps(v, v))}; }
PC_INLINE Wide widenSplat(Vec v) { const __m128d d = _mm_cvtps_pd(v); return Wide{d, d}; }
/* a*b + c, rounded to float but left as doubles for the next step */
PC_INLINE Wide wideMulAdd(Wide a, Wide b, Wide c)
{
    return Wide{_mm_cvtps_pd(_mm_cvtpd_ps(_mm_add_pd(_mm_mul_pd(a.lo, b.lo), c.lo))), _mm_cvtps_pd(_mm_cvtpd_ps(_mm_add_pd(_mm_mul_pd(a.hi, b.hi), c.hi)))};
}
PC_INLINE Vec mulAdd(Wide a, Wide b, Wide c)
{
    return _mm_movelh_ps(_mm_cvtpd_ps(_mm_add_pd(_mm_mul_pd(a.lo, b.lo), c.lo)), _mm_cvtpd_ps(_mm_add_pd(_mm_mul_pd(a.hi, b.hi), c.hi)));
}
PC_INLINE Vec subMul(Wide c, Wide a, Wide b)
{
    const Vec r = _mm_movelh_ps(_mm_cvtpd_ps(_mm_sub_pd(_mm_mul_pd(a.lo, b.lo), c.lo)), _mm_cvtpd_ps(_mm_sub_pd(_mm_mul_pd(a.hi, b.hi), c.hi)));
    return _mm_xor_ps(r, signBits());
}
#endif
PC_INLINE Vec mulAdd(Vec a, Vec b, Vec c) { return mulAdd(widen(a), widen(b), widen(c)); }                     /* a*b + c */
PC_INLINE Vec subMul(Vec c, Vec a, Vec b) { return subMul(widen(c), widen(a), widen(b)); }                     /* c - a*b */
/* one number: the product of two floats is exact in double, the sum is rounded to double, then to float */
PC_INLINE float mulAdd(float a, float b, float c)
{
#if defined(__FMA__)
    return __builtin_fmaf(a, b, c);
#else
    return (float)((double)a * (double)b + (double)c);
#endif
}

/* denormals become zero, the sign kept */
PC_INLINE Vec flushed(Vec v)
{
    const __m128i x = _mm_castps_si128(v);
    const __m128i tiny = _mm_cmpeq_epi32(_mm_and_si128(x, _mm_set1_epi32(0x7F800000)), _mm_setzero_si128());
    return _mm_castsi128_ps(_mm_andnot_si128(_mm_and_si128(tiny, _mm_set1_epi32(0x7FFFFFFF)), x));
}
/* no lane is a NaN */
PC_INLINE bool numbers(Vec a) { return LIKELY(!_mm_movemask_ps(_mm_cmpunord_ps(a, a))); }
PC_INLINE bool numbers(Vec a, Vec b) { return LIKELY(!_mm_movemask_ps(_mm_cmpunord_ps(a, b))); }
PC_INLINE bool numbers(Vec a, Vec b, Vec c, Vec d) { return LIKELY(!_mm_movemask_ps(_mm_or_ps(_mm_cmpunord_ps(a, b), _mm_cmpunord_ps(c, d)))); }
/* no lane is a NaN or an infinity (nor as large as half of the largest number) */
PC_INLINE bool finite(Vec a) { return LIKELY(!_mm_movemask_ps(_mm_cmpnlt_ps(absolute(a), splat(1.70141173e38f)))); }

/* the smaller / larger of two, lane by lane; of -0 and +0 the smaller is -0, the larger +0 (no NaN) */
PC_INLINE Vec least(Vec a, Vec b) { return _mm_or_ps(_mm_min_ps(a, b), _mm_min_ps(b, a)); }
PC_INLINE Vec greatest(Vec a, Vec b) { return _mm_and_ps(_mm_max_ps(a, b), _mm_max_ps(b, a)); }

PC_INLINE Vec yzx(Vec v) { return _mm_shuffle_ps(v, v, _MM_SHUFFLE(3, 0, 2, 1)); }
PC_INLINE Vec zxy(Vec v) { return _mm_shuffle_ps(v, v, _MM_SHUFFLE(3, 1, 0, 2)); }

PC_INLINE Vec cross(Vec a, Vec b) { return yzx(subMul(mul(a, yzx(b)), yzx(a), b)); }
/* (a.x*b.x + a.y*b.y) + a.z*b.z in every lane */
PC_INLINE Vec dot3(Vec a, Vec b)
{
    const Vec p = mul(a, b);
    const Vec s = _mm_add_ss(_mm_add_ss(p, _mm_shuffle_ps(p, p, 1)), _mm_movehl_ps(p, p));
    return lane<0>(s);
}
PC_INLINE float dot3f(Vec a, Vec b)
{
    const Vec p = mul(a, b);
    return first(_mm_add_ss(_mm_add_ss(p, _mm_shuffle_ps(p, p, 1)), _mm_movehl_ps(p, p)));
}
/* 1/x and 1/sqrt(x) with the game's correction step: x = 0 gives NaN, as there */
PC_INLINE float reciprocal(float x)
{
    const float r = 1.0f / x;
    return mulAdd(-mulAdd(r, x, -1.0f), r, r);
}
PC_INLINE float squareRoot(float x) { return first(_mm_sqrt_ss(_mm_set_ss(x))); }
PC_INLINE float inverseSqrt(float x)
{
    const float r = 1.0f / squareRoot(x);
    return mulAdd(-mulAdd(x, r * r, -1.0f), r * 0.5f, r);
}
/* the length out of its square: 0 below the smallest ordinary number */
PC_INLINE float lengthOf(float squared) { return squared > 1.17549435e-38f ? inverseSqrt(squared) * squared : 0.0f; }

/* The plane through three points: its normal (w = 0) and its distance from the origin; false: they lie on a line, or on each
 * other (0037B6C8) */
PC_INLINE bool planeOf(Vec a, Vec b, Vec c, Vec* normal, float* distance)
{
    const Vec u = sub(b, a), v = sub(c, a), n = cross(u, v);
    const float sides = lengthOf(dot3f(u, u)) * lengthOf(dot3f(v, v)) + 0.0f;
    if (sides < 0.1f) return false;
    const float length = lengthOf(dot3f(n, n));
    if (__builtin_fabsf(reciprocal(sides) * length + 0.0f) < 9.99999975e-05f) return false;
    *normal = w0(mul(n, splat(reciprocal(length))));
    *distance = dot3f(a, *normal);
    return true;
}

struct Mat4 { Vec x, y, z, pos; };

PC_INLINE Mat4 loadMat4(Addr a) { return Mat4{loadVec(a), loadVec(a + 16), loadVec(a + 32), loadVec(a + 48)}; }
PC_INLINE void storeMat4(Addr a, const Mat4& m)
{
    storeVec(a, flushed(m.x)); storeVec(a + 16, flushed(m.y)); storeVec(a + 32, flushed(m.z)); storeVec(a + 48, flushed(m.pos));
}
PC_INLINE bool numbers(const Mat4& m) { return numbers(m.x, m.y, m.z, m.pos); }
PC_INLINE Mat4 identity()
{
    return Mat4{_mm_setr_ps(1, 0, 0, 0), _mm_setr_ps(0, 1, 0, 0), _mm_setr_ps(0, 0, 1, 0), _mm_setr_ps(0, 0, 0, 1)};
}

/* three axes made ready for several vectors */
struct Axes { Vec x; Wide y, z; };
PC_INLINE Axes ready(Vec x, Vec y, Vec z) { return Axes{x, widen(y), widen(z)}; }
PC_INLINE Axes ready(const Mat4& m) { return ready(m.x, m.y, m.z); }
/* a direction through them: z*v.z + (y*v.y + x*v.x), each step rounded once */
PC_INLINE Vec rotate(const Axes& a, Vec v)
{
    return mulAdd(a.z, widenSplat(lane<2>(v)), wideMulAdd(a.y, widenSplat(lane<1>(v)), widen(mul(a.x, lane<0>(v)))));
}
PC_INLINE Vec transform(const Axes& a, Vec pos, Vec p) { return add(rotate(a, p), pos); }
/* a matrix in the parent's space -> in the space the parent's matrix leads to */
PC_INLINE Mat4 compose(const Mat4& parent, const Mat4& child)
{
    const Axes a = ready(parent);
    return Mat4{rotate(a, child.x), rotate(a, child.y), rotate(a, child.z), transform(a, parent.pos, child.pos)};
}

/* The inverse of three axes before the division: its rows (the transposed cross products, w = 0) and the determinant */
struct Cofactors { Vec x, y, z; float determinant; };
PC_INLINE Cofactors cofactors(Vec x, Vec y, Vec z)
{
    const Vec yz = cross(y, z), zx = cross(z, x), xy = cross(x, y);
    const Vec lo = _mm_unpacklo_ps(yz, xy), hi = _mm_unpackhi_ps(yz, xy);
    const Vec lo0 = _mm_unpacklo_ps(zx, zero()), hi0 = _mm_unpackhi_ps(zx, zero());
    return Cofactors{_mm_unpacklo_ps(lo, lo0), _mm_unpackhi_ps(lo, lo0), _mm_unpacklo_ps(hi, hi0), dot3f(xy, z)};
}
/* The inverse of an affine matrix. The game turns the negated position before it divides by the determinant. */
PC_INLINE Mat4 inverse(Vec x, Vec y, Vec z, Vec pos)
{
    const Cofactors k = cofactors(x, y, z);
    const Vec r = w0(splat(reciprocal(k.determinant)));
    return Mat4{mul(k.x, r), mul(k.y, r), mul(k.z, r), w1(mul(rotate(ready(k.x, k.y, k.z), negate(pos)), r))};
}

/* A unit quaternion's rotation matrix with the axes scaled by scale.x, .y, .z; no position */
PC_INLINE Mat4 rotationScale(Vec q, Vec scale)
{
    const Vec q2 = add(q, q), ww = lane<3>(q2), qy = yzx(q), qz = zxy(q);
    const Wide wq2 = widen(q2), wqy = widen(qy), wqz = widen(qz);
    const Vec s = subMul(widen(mul(qy, q2)), wqz, widenSplat(ww));                   /* 2xy-2zw  2yz-2xw  2zx-2yw */
    const Vec t = mulAdd(wqz, wq2, widen(mul(qy, ww)));                              /* 2xz+2yw  2xy+2zw  2yz+2xw */
    const Vec d = subMul(widen(subMul(widenSplat(one()), wqy, widen(yzx(q2)))), wqz, widen(zxy(q2)));   /* 1-2yy-2zz  1-2zz-2xx  1-2xx-2yy */
    Mat4 m;
    m.x = mul(w0(_mm_blend_ps(_mm_blend_ps(t, d, 1), s, 4)), lane<0>(scale));
    m.y = mul(w0(_mm_blend_ps(_mm_blend_ps(d, s, 1), t, 4)), lane<1>(scale));
    m.z = mul(w0(_mm_blend_ps(_mm_blend_ps(s, t, 1), d, 4)), lane<2>(scale));
    m.pos = _mm_setr_ps(0, 0, 0, 1);
    return m;
}

}   /* namespace game */
