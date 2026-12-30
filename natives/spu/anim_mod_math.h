/* anim_mod_math.h -- vectors, rotations and small matrices for the animation job's modules (anim_mod_*.c).
 *
 * A vector is an __m128, x in lane 0. Matrices work on row vectors, as the game's do: p' = p.x * x + p.y * y + p.z * z + t.
 * A rotation is a quaternion (x, y, z, w), or the three rows of such a matrix.
 *
 * Roots and quotients are the processor's own, good to the last bit, where the PS3 took an estimate and refined it. The
 * functions work under any rounding mode (the older way in local store rounds toward zero, the direct job to the nearest) and
 * do not make a NaN out of a vector of no length: it stays a vector of no length. */
#ifndef NATIVES_SPU_ANIM_MOD_MATH_H
#define NATIVES_SPU_ANIM_MOD_MATH_H

#include <immintrin.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

#define AM_FN static inline __attribute__((always_inline, unused))

/* ---- memory. host = 1: words in the PC's order, 0: big-endian ---- */

AM_FN __m128 am_swap(__m128 v)
{
    return _mm_castsi128_ps(_mm_shuffle_epi8(_mm_castps_si128(v), _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12)));
}
AM_FN __m128 am_load(const uint8_t* p, int host) { const __m128 v = _mm_loadu_ps((const float*)p); return host ? v : am_swap(v); }
AM_FN void   am_store(uint8_t* p, __m128 v, int host) { _mm_storeu_ps((float*)p, host ? v : am_swap(v)); }
AM_FN __m128 am_load_be(const uint8_t* p) { return am_load(p, 0); }
AM_FN uint32_t am_u16(const uint8_t* p) { return (uint32_t)p[0] << 8 | p[1]; }
AM_FN uint32_t am_u32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
AM_FN float  am_f32(const uint8_t* p, int host)
{
    uint32_t v; float f;
    memcpy(&v, p, 4);
    if (!host) v = __builtin_bswap32(v);
    memcpy(&f, &v, 4);
    return f;
}
AM_FN void am_put_f32(uint8_t* p, float f, int host)
{
    uint32_t v;
    memcpy(&v, &f, 4);
    if (!host) v = __builtin_bswap32(v);
    memcpy(p, &v, 4);
}

/* ---- arithmetic ---- */

#define AM_ALL(v, i) _mm_shuffle_ps((v), (v), _MM_SHUFFLE((i), (i), (i), (i)))
#define AM_YZX(v)    _mm_shuffle_ps((v), (v), _MM_SHUFFLE(3, 0, 2, 1))
#define AM_ZXY(v)    _mm_shuffle_ps((v), (v), _MM_SHUFFLE(3, 1, 0, 2))
#define AM_TINY      1e-30f         /* added to what is divided by: keeps 0 / 0 at 0 */

#ifdef __FMA__
AM_FN __m128 am_mad(__m128 a, __m128 b, __m128 c) { return _mm_fmadd_ps(a, b, c); }     /* a * b + c */
AM_FN __m128 am_nmad(__m128 a, __m128 b, __m128 c) { return _mm_fnmadd_ps(a, b, c); }   /* c - a * b */
#else
AM_FN __m128 am_mad(__m128 a, __m128 b, __m128 c) { return _mm_add_ps(_mm_mul_ps(a, b), c); }
AM_FN __m128 am_nmad(__m128 a, __m128 b, __m128 c) { return _mm_sub_ps(c, _mm_mul_ps(a, b)); }
#endif
AM_FN __m128 am_neg(__m128 v) { return _mm_xor_ps(v, _mm_set1_ps(-0.0f)); }
AM_FN __m128 am_abs(__m128 v) { return _mm_andnot_ps(_mm_set1_ps(-0.0f), v); }
AM_FN __m128 am_lerp(__m128 a, __m128 b, __m128 t) { return am_mad(_mm_sub_ps(b, a), t, a); }

/* the same number in all lanes */
AM_FN __m128 am_dot3(__m128 a, __m128 b)
{
    const __m128 m = _mm_mul_ps(a, b);
    return _mm_add_ps(_mm_add_ps(AM_ALL(m, 0), AM_ALL(m, 1)), AM_ALL(m, 2));
}
AM_FN __m128 am_dot4(__m128 a, __m128 b)
{
    __m128 m = _mm_mul_ps(a, b);
    m = _mm_add_ps(m, _mm_movehl_ps(m, m));
    return _mm_add_ps(AM_ALL(m, 0), AM_ALL(m, 1));
}
AM_FN __m128 am_cross(__m128 a, __m128 b)
{
    const __m128 c = am_nmad(AM_YZX(a), b, _mm_mul_ps(a, AM_YZX(b)));
    return AM_YZX(c);
}
AM_FN __m128 am_len3(__m128 v) { return _mm_sqrt_ps(am_dot3(v, v)); }
AM_FN __m128 am_unit3(__m128 v) { return _mm_div_ps(v, _mm_sqrt_ps(_mm_add_ps(am_dot3(v, v), _mm_set1_ps(AM_TINY)))); }
AM_FN __m128 am_unit4(__m128 q) { return _mm_div_ps(q, _mm_sqrt_ps(_mm_add_ps(am_dot4(q, q), _mm_set1_ps(AM_TINY)))); }

/* sine and cosine of four angles, to about 1e-7 for angles up to some thousands */
AM_FN __m128 am_sincos(__m128 a, __m128* cosine)
{
    const __m128 n = _mm_round_ps(_mm_mul_ps(a, _mm_set1_ps(0.636619772f)), _MM_FROUND_TO_NEAREST_INT | _MM_FROUND_NO_EXC);
    const __m128i q = _mm_cvttps_epi32(n);
    __m128 r = am_nmad(n, _mm_set1_ps(1.5703125f), a);
    r = am_nmad(n, _mm_set1_ps(4.83751297e-4f), r);
    r = am_nmad(n, _mm_set1_ps(7.54978995e-8f), r);
    const __m128 r2 = _mm_mul_ps(r, r);
    __m128 s = am_mad(r2, _mm_set1_ps(-1.95152959e-4f), _mm_set1_ps(8.33216087e-3f));
    s = am_mad(am_mad(s, r2, _mm_set1_ps(-0.166666546f)), _mm_mul_ps(r2, r), r);
    __m128 c = am_mad(r2, _mm_set1_ps(2.44331571e-5f), _mm_set1_ps(-1.38873163e-3f));
    c = am_mad(am_mad(c, r2, _mm_set1_ps(4.16666457e-2f)), _mm_mul_ps(r2, r2), am_nmad(r2, _mm_set1_ps(0.5f), _mm_set1_ps(1.0f)));
    /* a quarter turn changes the two, half a turn the sign */
    const __m128 odd = _mm_castsi128_ps(_mm_slli_epi32(q, 31));
    const __m128 s_neg = _mm_castsi128_ps(_mm_slli_epi32(_mm_srli_epi32(q, 1), 31));
    const __m128 c_neg = _mm_xor_ps(s_neg, odd);
    *cosine = _mm_xor_ps(_mm_blendv_ps(c, s, odd), c_neg);
    return _mm_xor_ps(_mm_blendv_ps(s, c, odd), s_neg);
}

/* the arc cosine of four numbers; outside of -1..1 as at the end */
AM_FN __m128 am_acos(__m128 v)
{
    const __m128 one = _mm_set1_ps(1.0f), half = _mm_set1_ps(0.5f);
    const __m128 a = _mm_min_ps(am_abs(v), one);
    const __m128 big = _mm_cmpgt_ps(a, half);
    const __m128 z = _mm_blendv_ps(_mm_mul_ps(a, a), _mm_mul_ps(_mm_sub_ps(one, a), half), big);
    const __m128 x = _mm_blendv_ps(a, _mm_sqrt_ps(z), big);
    __m128 p = am_mad(z, _mm_set1_ps(4.2163199048e-2f), _mm_set1_ps(2.4181311049e-2f));
    p = am_mad(p, z, _mm_set1_ps(4.5470025998e-2f));
    p = am_mad(p, z, _mm_set1_ps(7.4953002686e-2f));
    p = am_mad(p, z, _mm_set1_ps(1.6666752422e-1f));
    p = am_mad(_mm_mul_ps(p, z), x, x);                                                 /* asin(x) */
    const __m128 sign = _mm_and_ps(v, _mm_set1_ps(-0.0f));
    const __m128 near_0 = _mm_sub_ps(_mm_set1_ps(1.57079633f), _mm_xor_ps(p, sign));
    const __m128 twice = _mm_add_ps(p, p);
    const __m128 wide = _mm_blendv_ps(twice, _mm_sub_ps(_mm_set1_ps(3.14159265f), twice), v);
    return _mm_blendv_ps(near_0, wide, big);
}

/* the angle of (x, y), -pi..pi; 0 for (0, 0) */
AM_FN __m128 am_atan2(__m128 y, __m128 x)
{
    const __m128 ax = am_abs(x), ay = am_abs(y), sign = _mm_set1_ps(-0.0f);
    const __m128 most = _mm_max_ps(ax, ay), least = _mm_min_ps(ax, ay);
    /* the quotient is 0..1; above tan(pi/8) it is turned back by an eighth */
    const __m128 wide = _mm_cmpgt_ps(least, _mm_mul_ps(most, _mm_set1_ps(0.414213562f)));
    const __m128 num = _mm_blendv_ps(least, _mm_sub_ps(least, most), wide);
    const __m128 den = _mm_blendv_ps(most, _mm_add_ps(least, most), wide);
    const __m128 t = _mm_div_ps(num, _mm_add_ps(den, _mm_set1_ps(AM_TINY))), z = _mm_mul_ps(t, t);
    __m128 p = am_mad(z, _mm_set1_ps(8.05374449538e-2f), _mm_set1_ps(-1.38776856032e-1f));
    p = am_mad(p, z, _mm_set1_ps(1.99777106478e-1f));
    p = am_mad(p, z, _mm_set1_ps(-3.33329491539e-1f));
    p = am_mad(_mm_mul_ps(p, z), t, t);
    p = _mm_add_ps(p, _mm_and_ps(wide, _mm_set1_ps(0.785398163f)));
    p = _mm_blendv_ps(p, _mm_sub_ps(_mm_set1_ps(1.57079633f), p), _mm_cmpgt_ps(ay, ax));
    p = _mm_blendv_ps(p, _mm_sub_ps(_mm_set1_ps(3.14159265f), p), x);
    return _mm_or_ps(p, _mm_and_ps(y, sign));
}

/* the same angle between -pi and pi */
AM_FN float am_half_turn(float a)
{
    const float pi = 3.14159274f;
    if (!(a < -pi || a > pi)) return a;
    const __m128d turns = _mm_set_sd(((double)a + pi) / 6.283185307179586);
    return (float)((_mm_cvtsd_f64(turns) - _mm_cvtsd_f64(_mm_floor_sd(turns, turns))) * 6.283185307179586 - pi);
}

/* 1 if no lane of v is a NaN or infinite */
AM_FN int am_is_finite(__m128 v)
{
    return _mm_movemask_ps(_mm_cmplt_ps(am_abs(v), _mm_set1_ps(3.0e38f))) == 15;
}

/* ---- rotations and matrices ---- */

typedef struct { __m128 x, y, z; } am_rows;             /* a 3 x 3 matrix; the fourth lanes mean nothing */
typedef struct { am_rows r; __m128 t; } am_place;       /* and a position */

AM_FN __m128 am_turn(__m128 v, const am_rows* m)
{
    return am_mad(AM_ALL(v, 2), m->z, am_mad(AM_ALL(v, 1), m->y, _mm_mul_ps(AM_ALL(v, 0), m->x)));
}
AM_FN __m128 am_move(__m128 v, const am_place* m) { return _mm_add_ps(am_turn(v, &m->r), m->t); }
AM_FN am_rows am_mul(const am_rows* a, const am_rows* b)            /* first a, then b */
{
    const am_rows r = { am_turn(a->x, b), am_turn(a->y, b), am_turn(a->z, b) };
    return r;
}
/* rows of three numbers each become columns */
AM_FN am_rows am_flip(__m128 a, __m128 b, __m128 c)
{
    const __m128 l = _mm_unpacklo_ps(a, b), h = _mm_unpackhi_ps(a, b);
    const am_rows r = { _mm_movelh_ps(l, _mm_unpacklo_ps(c, c)),
                        _mm_shuffle_ps(l, c, _MM_SHUFFLE(1, 1, 3, 2)),
                        _mm_shuffle_ps(h, c, _MM_SHUFFLE(2, 2, 1, 0)) };
    return r;
}
AM_FN am_rows am_inverse(const am_rows* m)
{
    const __m128 a = am_cross(m->y, m->z), b = am_cross(m->z, m->x), c = am_cross(m->x, m->y);
    const __m128 d = am_dot3(m->x, a);
    const __m128 one_by = _mm_and_ps(_mm_div_ps(_mm_set1_ps(1.0f), d), _mm_cmpneq_ps(d, _mm_setzero_ps()));
    return am_flip(_mm_mul_ps(a, one_by), _mm_mul_ps(b, one_by), _mm_mul_ps(c, one_by));
}
/* x keeps its direction, y stays in the plane of the two */
AM_FN am_rows am_square_up(__m128 x, __m128 y)
{
    am_rows r;
    r.x = am_unit3(x);
    r.z = am_unit3(am_cross(r.x, y));
    r.y = am_cross(r.z, r.x);
    return r;
}
/* by the angle whose cosine and sine are c and s, about an axis of length 1 */
AM_FN am_rows am_about(__m128 axis, __m128 c, __m128 s)
{
    const __m128 k = _mm_mul_ps(axis, _mm_sub_ps(_mm_set1_ps(1.0f), c));
    const __m128 v = _mm_mul_ps(axis, s), n = am_neg(v);
    const __m128 vn = _mm_unpacklo_ps(v, n);                                            /* vx -vx  vy -vy */
    const __m128 zz = _mm_unpackhi_ps(v, n);                                            /* vz -vz */
    am_rows r;
    r.x = _mm_blend_ps(c, _mm_shuffle_ps(zz, vn, _MM_SHUFFLE(3, 3, 0, 0)), 6);          /*  c   vz  -vy */
    r.y = _mm_blend_ps(c, _mm_shuffle_ps(zz, vn, _MM_SHUFFLE(0, 0, 1, 1)), 5);          /* -vz  c    vx */
    r.z = _mm_blend_ps(c, _mm_shuffle_ps(vn, vn, _MM_SHUFFLE(1, 1, 1, 2)), 3);          /*  vy -vx   c  */
    r.x = am_mad(k, AM_ALL(axis, 0), r.x);
    r.y = am_mad(k, AM_ALL(axis, 1), r.y);
    r.z = am_mad(k, AM_ALL(axis, 2), r.z);
    return r;
}

/* first p, then q (in the way of the game's row vectors: rows(p) * rows(q)) */
AM_FN __m128 am_quat_mul(__m128 q, __m128 p)
{
    const __m128 a = _mm_mul_ps(AM_ALL(q, 3), p);
    const __m128 b = _mm_mul_ps(AM_ALL(q, 0), _mm_xor_ps(_mm_shuffle_ps(p, p, _MM_SHUFFLE(0, 1, 2, 3)), _mm_setr_ps(0.0f, -0.0f, 0.0f, -0.0f)));
    const __m128 c = am_mad(AM_ALL(q, 1), _mm_xor_ps(_mm_shuffle_ps(p, p, _MM_SHUFFLE(1, 0, 3, 2)), _mm_setr_ps(0.0f, 0.0f, -0.0f, -0.0f)), b);
    const __m128 d = am_mad(AM_ALL(q, 2), _mm_xor_ps(_mm_shuffle_ps(p, p, _MM_SHUFFLE(2, 3, 0, 1)), _mm_setr_ps(-0.0f, 0.0f, 0.0f, -0.0f)), c);
    return _mm_add_ps(a, d);
}
AM_FN __m128 am_quat_back(__m128 q) { return _mm_xor_ps(q, _mm_setr_ps(-0.0f, -0.0f, -0.0f, 0.0f)); }

AM_FN am_rows am_quat_rows(__m128 q)
{
    const __m128 q2 = _mm_add_ps(q, q), a = AM_YZX(q), b = AM_ZXY(q), w2 = AM_ALL(q2, 3);
    const __m128 minus = am_nmad(b, w2, _mm_mul_ps(a, q2));
    const __m128 plus = am_mad(a, w2, _mm_mul_ps(b, q2));
    const __m128 on = am_nmad(b, AM_ZXY(q2), am_nmad(a, AM_YZX(q2), _mm_set1_ps(1.0f)));
    am_rows r;
    r.x = _mm_blend_ps(_mm_blend_ps(on, plus, 2), minus, 4);
    r.y = _mm_blend_ps(_mm_blend_ps(minus, on, 2), plus, 4);
    r.z = _mm_blend_ps(_mm_blend_ps(plus, minus, 2), on, 4);
    return r;
}

/* The quaternions of four rotations. Of the four ways to get one the way with the largest divisor is taken, and the sign
 * is the one the game's own code gives: w > 0 if the angle is below 120 degrees, else the largest of x, y, z. */
AM_FN void am_rows_quat4(const am_rows* m0, const am_rows* m1, const am_rows* m2, const am_rows* m3, __m128 q[4])
{
    __m128 xx = m0->x, xy = m1->x, xz = m2->x, xw = m3->x;
    __m128 yx = m0->y, yy = m1->y, yz = m2->y, yw = m3->y;
    __m128 zx = m0->z, zy = m1->z, zz = m2->z, zw = m3->z;
    _MM_TRANSPOSE4_PS(xx, xy, xz, xw);              /* now xy = row x, lane y, of the four */
    _MM_TRANSPOSE4_PS(yx, yy, yz, yw);
    _MM_TRANSPOSE4_PS(zx, zy, zz, zw);
    (void)xw; (void)yw; (void)zw;
    const __m128 one = _mm_set1_ps(1.0f), zero = _mm_setzero_ps();
    const __m128 trace = _mm_add_ps(_mm_add_ps(xx, yy), zz);
    const __m128 by_w = _mm_cmpgt_ps(trace, zero);
    const __m128 y_wins = _mm_cmpgt_ps(yy, xx);
    const __m128 z_wins = _mm_cmpgt_ps(zz, _mm_max_ps(xx, yy));
    const __m128 by_z = _mm_andnot_ps(by_w, z_wins);
    const __m128 by_y = _mm_andnot_ps(by_w, _mm_andnot_ps(z_wins, y_wins));
    const __m128 most = _mm_blendv_ps(_mm_blendv_ps(xx, yy, by_y), zz, by_z);
    const __m128 r = _mm_max_ps(_mm_add_ps(one, _mm_blendv_ps(_mm_sub_ps(_mm_add_ps(most, most), trace), trace, by_w)), _mm_set1_ps(AM_TINY));
    const __m128 s = _mm_div_ps(_mm_set1_ps(0.5f), _mm_sqrt_ps(r));
    const __m128 xy_yx = _mm_add_ps(xy, yx), xz_zx = _mm_add_ps(xz, zx), yz_zy = _mm_add_ps(yz, zy);
    const __m128 dx = _mm_sub_ps(yz, zy), dy = _mm_sub_ps(zx, xz), dz = _mm_sub_ps(xy, yx);
    __m128 x = r, y = xy_yx, z = xz_zx, w = dx;                                         /* by x */
    x = _mm_blendv_ps(x, xy_yx, by_y); y = _mm_blendv_ps(y, r, by_y);     z = _mm_blendv_ps(z, yz_zy, by_y); w = _mm_blendv_ps(w, dy, by_y);
    x = _mm_blendv_ps(x, xz_zx, by_z); y = _mm_blendv_ps(y, yz_zy, by_z); z = _mm_blendv_ps(z, r, by_z);     w = _mm_blendv_ps(w, dz, by_z);
    x = _mm_blendv_ps(x, dx, by_w);    y = _mm_blendv_ps(y, dy, by_w);    z = _mm_blendv_ps(z, dz, by_w);    w = _mm_blendv_ps(w, r, by_w);
    q[0] = _mm_mul_ps(x, s); q[1] = _mm_mul_ps(y, s); q[2] = _mm_mul_ps(z, s); q[3] = _mm_mul_ps(w, s);
    _MM_TRANSPOSE4_PS(q[0], q[1], q[2], q[3]);
}
AM_FN __m128 am_rows_quat(const am_rows* m)
{
    __m128 q[4];
    am_rows_quat4(m, m, m, m, q);
    return q[0];
}

/* The three angles of a rotation: first about x, then y, then z. Straight up or down x and z are the same axis: x gets all. */
AM_FN __m128 am_quat_angles(__m128 q)
{
    const am_rows m = am_quat_rows(q);
    float x[4], y[4], z[4];
    _mm_storeu_ps(x, m.x); _mm_storeu_ps(y, m.y); _mm_storeu_ps(z, m.z);
    const float flat = _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(x[0] * x[0] + x[1] * x[1])));
    return flat > 1e-6f ? am_atan2(_mm_setr_ps(y[2], -x[2], x[1], 0.0f), _mm_setr_ps(z[2], flat, x[0], 1.0f))
                        : am_atan2(_mm_setr_ps(-z[1], -x[2], 0.0f, 0.0f), _mm_setr_ps(y[1], flat, 1.0f, 1.0f));
}
/* Of the two quaternions of a rotation the one am_rows_quat4 gives: w > 0 if the angle is below 120 degrees, else the largest of
 * the other three. */
AM_FN __m128 am_usual_sign(__m128 q)
{
    float f[4];
    _mm_storeu_ps(f, q);
    int most = 3;
    if (fabsf(f[3]) <= 0.5f) {
        most = fabsf(f[1]) > fabsf(f[0]) ? 1 : 0;
        if (fabsf(f[2]) > fabsf(f[most])) most = 2;
    }
    return f[most] < 0.0f ? am_neg(q) : q;
}
/* and back, with the sign of am_rows_quat4 */
AM_FN __m128 am_angles_quat(__m128 angles)
{
    __m128 c;
    const __m128 s = am_sincos(_mm_mul_ps(angles, _mm_set1_ps(0.5f)), &c);
    float sn[4], cs[4], v[4];
    _mm_storeu_ps(sn, s); _mm_storeu_ps(cs, c);
    v[0] = cs[2] * cs[1] * sn[0] - sn[2] * sn[1] * cs[0];
    v[1] = cs[2] * sn[1] * cs[0] + sn[2] * cs[1] * sn[0];
    v[2] = sn[2] * cs[1] * cs[0] - cs[2] * sn[1] * sn[0];
    v[3] = cs[2] * cs[1] * cs[0] + sn[2] * sn[1] * sn[0];
    return am_usual_sign(_mm_loadu_ps(v));
}

/* four times from a to b, the short way round; t = the same part of the way for all of them, or one for each */
AM_FN void am_slerp4(const __m128 a[4], const __m128 b[4], __m128 t, __m128 out[4])
{
    const __m128 one = _mm_set1_ps(1.0f);
    __m128 d0 = am_dot4(a[0], b[0]), d1 = am_dot4(a[1], b[1]), d2 = am_dot4(a[2], b[2]), d3 = am_dot4(a[3], b[3]);
    const __m128 d = _mm_movelh_ps(_mm_unpacklo_ps(d0, d1), _mm_unpacklo_ps(d2, d3));
    const __m128 close_by = _mm_min_ps(am_abs(d), one), rest = _mm_sub_ps(one, t);
    const __m128 angle = am_acos(close_by);
    __m128 unused_cos;
    const __m128 by = _mm_div_ps(one, _mm_add_ps(_mm_sqrt_ps(_mm_max_ps(am_nmad(close_by, close_by, one), _mm_setzero_ps())), _mm_set1_ps(AM_TINY)));
    const __m128 wide = _mm_cmplt_ps(close_by, _mm_set1_ps(0.999f));
    __m128 wa = _mm_blendv_ps(rest, _mm_mul_ps(am_sincos(_mm_mul_ps(angle, rest), &unused_cos), by), wide);
    __m128 wb = _mm_blendv_ps(t, _mm_mul_ps(am_sincos(_mm_mul_ps(angle, t), &unused_cos), by), wide);
    wb = _mm_xor_ps(wb, _mm_and_ps(d, _mm_set1_ps(-0.0f)));
    out[0] = am_mad(a[0], AM_ALL(wa, 0), _mm_mul_ps(b[0], AM_ALL(wb, 0)));
    out[1] = am_mad(a[1], AM_ALL(wa, 1), _mm_mul_ps(b[1], AM_ALL(wb, 1)));
    out[2] = am_mad(a[2], AM_ALL(wa, 2), _mm_mul_ps(b[2], AM_ALL(wb, 2)));
    out[3] = am_mad(a[3], AM_ALL(wa, 3), _mm_mul_ps(b[3], AM_ALL(wb, 3)));
}
AM_FN __m128 am_slerp(__m128 a, __m128 b, __m128 t)
{
    const __m128 from[4] = { a, a, a, a }, to[4] = { b, b, b, b };
    __m128 out[4];
    am_slerp4(from, to, t, out);
    return out[0];
}

/* ---- the job's data ---- */

enum {
    AM_POSE = 48, AM_POSE_SCALE = 0, AM_POSE_TURN = 16, AM_POSE_AT = 32,        /* a joint of a pose, under its parent */
    AM_JOINT = 64                                                               /* a joint matrix: see am_joint */
};

/* A joint matrix lies there as three rows of a matrix for column vectors, the position in their fourth lanes, and the
 * joint's scale behind them. It comes back without the scale. The first matrix of a list is the character itself. */
AM_FN am_place am_joint(const uint8_t* p, int host)
{
    __m128 a = am_load(p, host), b = am_load(p + 16, host), c = am_load(p + 32, host), d = _mm_setr_ps(0.0f, 0.0f, 0.0f, 1.0f);
    _MM_TRANSPOSE4_PS(a, b, c, d);
    const am_place m = { { a, b, c }, d };
    return m;
}
AM_FN __m128 am_joint_at(const uint8_t* p, int host)                            /* only its position */
{
    return _mm_setr_ps(am_f32(p + 12, host), am_f32(p + 28, host), am_f32(p + 44, host), 1.0f);
}
AM_FN __m128 am_joint_scale(const uint8_t* p, int host) { return am_load(p + 48, host); }
AM_FN am_rows am_scaled(const am_rows* m, __m128 s)                             /* first the scale */
{
    const am_rows r = { _mm_mul_ps(m->x, AM_ALL(s, 0)), _mm_mul_ps(m->y, AM_ALL(s, 1)), _mm_mul_ps(m->z, AM_ALL(s, 2)) };
    return r;
}

/* The older way (see anim_module.h). stack = what the original uses below the caller's stack pointer: nobody reads it again. */
#ifdef NATIVES_SPU_NATIVE_H
AM_FN int am_in_ls(spu_context* ctx, anim_module_fn fn, uint32_t stack)
{
    const uint32_t sp = ctx->gpr[1]._u32[0];
    if (!anim_module_in_ls(ctx, fn)) return 0;
    ls_put_quad(ctx, sp + 0x10, _mm_loadu_si128((const __m128i*)&ctx->gpr[0]));     /* a call leaves the link register there */
    spu_native_dead_ls(sp - stack, sp);
    return 1;
}
#endif

#endif
