/* sound_mix.h -- what the sound's mixing jobs share: jobmod_42f77b31ebf2.c (the voices) and jobmod_542edebc6499.c (the
 * groups of voices and the reverb). Both modules are linked with the same library of small loops over 128 or 256 samples.
 *
 * NUMBERS
 * The SPU threads round toward zero and have no denormals, as the SPU itself. What differs are numbers from 2^128 on, which
 * the SPU has and the PC does not, and the sign of a zero. So a loop looks at its numbers first (tame: below 2^61, no sum of
 * products gets near the end then) and hands the call back if one is larger, and N_PUT adds +0 before it stores: the SPU's
 * zero is always +0. The order of all sums and the places of the fused ones are the original's.
 *
 * TWO USERS
 * The loops serve the functions that stand in for the module's own ones (their numbers lie in local store, in the SPU's byte
 * order: be = 1) and the whole jobs of sound_job.h (host memory, host byte order: be = 0; nothing is looked at first, and
 * without FMA a product and a sum are rounded one after the other). be is a constant at every call.
 */
#ifndef NATIVES_SPU_SOUND_MIX_H
#define NATIVES_SPU_SOUND_MIX_H

#include "native.h"

#define LIKELY(x)   __builtin_expect(!!(x), 1)
#define UNLIKELY(x) __builtin_expect(!!(x), 0)
#define INLINE      static inline __attribute__((always_inline))
#define ALIGNED     __attribute__((aligned(32)))

typedef __m128  vf;
typedef __m128i vi;
/* vn: as many floats as the processor has in one register */
#if defined(__AVX2__) && defined(__FMA__)
#define WIDE 1
#define N 8u
typedef __m256  vn;
#define N_ADD(a, b)     _mm256_add_ps(a, b)
#define N_SUB(a, b)     _mm256_sub_ps(a, b)
#define N_MUL(a, b)     _mm256_mul_ps(a, b)
#define N_MAD(a, b, c)  _mm256_fmadd_ps(a, b, c)        /* a * b + c with one truncation */
#define N_ALL(v)        _mm256_set1_ps(v)
#define N_ZERO()        _mm256_setzero_ps()
#define N_BOTH(q)       _mm256_broadcast_ps(&(q))       /* the same four floats in each half */
#define N_SHUF(a, b, i) _mm256_shuffle_ps(a, b, i)      /* in each half */
#define N_HADD(a, b)    _mm256_hadd_ps(a, b)
#define N_SWAP(v)       _mm256_castsi256_ps(_mm256_shuffle_epi8(_mm256_castps_si256(v), _mm256_broadcastsi128_si256(NATIVE_BSWAP)))
#define N_LOAD(p)       _mm256_loadu_ps((const float*)(const void*)(p))
#define N_STORE(p, v)   _mm256_storeu_ps((float*)(void*)(p), v)
#define N_LOW(v)        _mm256_castps256_ps128(v)
#define N_MAX(a, b)     _mm256_max_ps(a, b)
#define N_NOT_AND(a, b) _mm256_andnot_ps(a, b)
#else
#define WIDE 0
#define N 4u
typedef __m128  vn;
#define N_ADD(a, b)     _mm_add_ps(a, b)
#define N_SUB(a, b)     _mm_sub_ps(a, b)
#define N_MUL(a, b)     _mm_mul_ps(a, b)
#define N_MAD(a, b, c)  spu__xfma_rz(a, b, c)
#define N_ALL(v)        _mm_set1_ps(v)
#define N_ZERO()        _mm_setzero_ps()
#define N_BOTH(q)       (q)
#define N_SHUF(a, b, i) _mm_shuffle_ps(a, b, i)
#define N_HADD(a, b)    _mm_hadd_ps(a, b)
#define N_SWAP(v)       swap(v)
#define N_LOAD(p)       _mm_loadu_ps((const float*)(const void*)(p))
#define N_STORE(p, v)   _mm_storeu_ps((float*)(void*)(p), v)
#define N_LOW(v)        (v)
#define N_MAX(a, b)     _mm_max_ps(a, b)
#define N_NOT_AND(a, b) _mm_andnot_ps(a, b)
#endif
#define N_GET(p)        N_SWAP(N_LOAD(p))
#define N_PUT(p, v)     N_STORE(p, N_SWAP(N_ADD(v, N_ZERO())))
#define F_MAD(a, b, c)  spu__xfma_rz(a, b, c)
#define F_SPLAT(v, i)   _mm_shuffle_ps(v, v, (i) * 0x55)

INLINE vf swap(vf v) { return _mm_castsi128_ps(_mm_shuffle_epi8(_mm_castps_si128(v), NATIVE_BSWAP)); }
INLINE vf f_get(const uint8_t* p) { return swap(_mm_loadu_ps((const float*)(const void*)p)); }
INLINE void f_put(uint8_t* p, vf v) { _mm_storeu_ps((float*)(void*)p, swap(_mm_add_ps(v, _mm_setzero_ps()))); }

/* n floats in the order that be says */
INLINE vn n_get(const uint8_t* p, int be) { return be ? N_GET(p) : N_LOAD(p); }
INLINE void n_put(uint8_t* p, vn v, int be) { if (be) N_PUT(p, v); else N_STORE(p, v); }
INLINE vf q_get(const uint8_t* p, int be) { return be ? f_get(p) : _mm_loadu_ps((const float*)(const void*)p); }
INLINE void q_put(uint8_t* p, vf v, int be) { if (be) f_put(p, v); else _mm_storeu_ps((float*)(void*)p, v); }
#if WIDE
INLINE vn n_mad(vn a, vn b, vn c, int be) { (void)be; return N_MAD(a, b, c); }
INLINE vf q_mad(vf a, vf b, vf c, int be) { (void)be; return F_MAD(a, b, c); }
#else
INLINE vn n_mad(vn a, vn b, vn c, int be) { return be ? N_MAD(a, b, c) : N_ADD(N_MUL(a, b), c); }
INLINE vf q_mad(vf a, vf b, vf c, int be) { return be ? F_MAD(a, b, c) : _mm_add_ps(_mm_mul_ps(a, b), c); }
#endif

/* registers */
INLINE uint32_t r_u32(const spu_context* c, uint32_t r) { return c->gpr[r]._u32[0]; }
INLINE vf   r_vf(const spu_context* c, uint32_t r) { return _mm_loadu_ps((const float*)(const void*)c->gpr[r]._u32); }
INLINE vf   r_all(const spu_context* c, uint32_t r) { const vf v = r_vf(c, r); return F_SPLAT(v, 0); }
INLINE void r_put(spu_context* c, uint32_t r, vf v) { _mm_storeu_ps((float*)(void*)c->gpr[r]._u32, v); }

/* bytes at a: whole quads, inside of local store */
INLINE int in_ls(uint32_t a, uint32_t bytes) { return !(a & 15u) && a < 0x40000u && bytes <= 0x40000u - a; }
INLINE int apart(uint32_t a, uint32_t na, uint32_t b, uint32_t nb) { return a + na <= b || b + nb <= a; }
/* all four numbers below 2^top */
INLINE int below(vf v, uint32_t top)
{
    const vi size = _mm_and_si128(_mm_castps_si128(v), _mm_set1_epi32(0x7FFFFFFF));
    return !_mm_movemask_epi8(_mm_cmpgt_epi32(size, _mm_set1_epi32((int)((top + 127) << 23) - 1)));
}
/* All floats of local store at p (16 bytes or more) below 2^61: the upper seven bits of the exponent are in the first byte
 * in memory, so nothing needs to be turned to the host's order for this. */
INLINE int tame(const uint8_t* p, uint32_t bytes)
{
#define FIRST(at) _mm_and_si128(_mm_loadu_si128((const vi*)(const void*)(at)), _mm_set1_epi32(0x7F))
    vi most = FIRST(p + bytes - 16);
    uint32_t i = 0;
#if WIDE
    __m256i m = _mm256_setzero_si256();
    for (; i + 32 <= bytes; i += 32) m = _mm256_max_epu8(m, _mm256_and_si256(_mm256_loadu_si256((const __m256i*)(const void*)(p + i)), _mm256_set1_epi32(0x7F)));
    most = _mm_max_epu8(most, _mm_max_epu8(_mm256_castsi256_si128(m), _mm256_extracti128_si256(m, 1)));
#endif
    for (; i + 16 <= bytes; i += 16) most = _mm_max_epu8(most, FIRST(p + i));
#undef FIRST
    return !_mm_movemask_epi8(_mm_cmpgt_epi32(most, _mm_set1_epi32(0x5D)));
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* out = in * gain (+ out), 16 floats a round; every gain grows by step from round to round                             */
/* ------------------------------------------------------------------------------------------------------------------ */
enum { ROUND = 16 / N };
/* the gains of the first 16 samples as registers */
INLINE void wide_ramp(vn* wide, const vf first[4])
{
#if WIDE
    for (uint32_t k = 0; k < ROUND; k++) wide[k] = _mm256_set_m128(first[2 * k + 1], first[2 * k]);
#else
    for (uint32_t k = 0; k < ROUND; k++) wide[k] = first[k];
#endif
}
/* -> the first four gains after the last round */
INLINE vf scale(uint8_t* out, const uint8_t* in, uint32_t rounds, const vf* first, vf step, int add, int be)
{
    vn gain[ROUND];
    wide_ramp(gain, first);
    const vn more = N_BOTH(step);
    for (; rounds; rounds--, in += 64, out += 64)
        for (uint32_t k = 0; k < ROUND; k++) {
            const vn x = n_get(in + 4 * N * k, be);
            n_put(out + 4 * N * k, add ? n_mad(x, gain[k], n_get(out + 4 * N * k, be), be) : N_MUL(x, gain[k]), be);
            gain[k] = N_ADD(gain[k], more);
        }
    return _mm_add_ps(N_LOW(gain[0]), _mm_setzero_ps());
}

/* the gains of the first 16 samples: g, g + d, .. */
INLINE void ramp(vf gain[4], vf g, vf d)
{
    gain[0] = F_MAD(_mm_setr_ps(0.0f, 1.0f, 2.0f, 3.0f), d, g);
    gain[1] = F_MAD(_mm_setr_ps(4.0f, 5.0f, 6.0f, 7.0f), d, g);
    gain[2] = F_MAD(_mm_setr_ps(8.0f, 9.0f, 10.0f, 11.0f), d, g);
    gain[3] = F_MAD(_mm_setr_ps(12.0f, 13.0f, 14.0f, 15.0f), d, g);
}

/* (r3 = in, r4 = out, r5 = n floats, r6 = gain, r7 = what it grows by from one to the next): out += in * gain
 * -> the gains of the next four, had it gone on. Nothing to do without in or out or with a gain that is and stays 0: most
 * calls of 0xCB80 are like this. */
static int add_scaled(spu_context* c)
{
    const uint32_t in = r_u32(c, 3), out = r_u32(c, 4), n = r_u32(c, 5), bytes = 4 * n;
    const vf zero = _mm_setzero_ps(), g = r_all(c, 6), d = r_all(c, 7);
    if (!below(g, 60) || !below(d, 40)) return 0;
    vf gain[4];
    ramp(gain, g, d);
    if (!in || !out || !_mm_movemask_ps(_mm_or_ps(_mm_cmpneq_ps(g, zero), _mm_cmpneq_ps(d, zero)))) {
        r_put(c, 3, _mm_add_ps(gain[0], zero));
        return 1;
    }
    if (!n || (n & 15u) || n > 0x4000u || !in_ls(in, bytes) || !in_ls(out, bytes) || !(in == out || apart(in, bytes, out, bytes))) return 0;
    if (!tame(c->ls + in, bytes) || !tame(c->ls + out, bytes)) return 0;
    r_put(c, 3, scale(c->ls + out, c->ls + in, n / 16, gain, _mm_mul_ps(d, _mm_set1_ps(16.0f)), 1, 1));
    return 1;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Four channels apart <-> together                                                                                    */
/* ------------------------------------------------------------------------------------------------------------------ */
/* The numbers are only moved, so they stay in the SPU's byte order. */
INLINE void turn_4(vf* v)
{
    const vf a = _mm_unpacklo_ps(v[0], v[1]), b = _mm_unpackhi_ps(v[0], v[1]), c = _mm_unpacklo_ps(v[2], v[3]), d = _mm_unpackhi_ps(v[2], v[3]);
    v[0] = _mm_movelh_ps(a, c); v[1] = _mm_movehl_ps(c, a); v[2] = _mm_movelh_ps(b, d); v[3] = _mm_movehl_ps(d, b);
}
#if WIDE
INLINE void turn_4_twice(vn* v)
{
    const vn a = _mm256_unpacklo_ps(v[0], v[1]), b = _mm256_unpackhi_ps(v[0], v[1]), c = _mm256_unpacklo_ps(v[2], v[3]), d = _mm256_unpackhi_ps(v[2], v[3]);
    v[0] = _mm256_shuffle_ps(a, c, 0x44); v[1] = _mm256_shuffle_ps(a, c, 0xEE); v[2] = _mm256_shuffle_ps(b, d, 0x44); v[3] = _mm256_shuffle_ps(b, d, 0xEE);
}
#endif
/* Where the four channels at reg.. and the frames at `together` lie; 0 = something is not as it should be. A channel can be
 * missing (0): the quad at `none` stands for it, over and over. */
INLINE int channels(const spu_context* c, uint32_t reg, uint32_t together, uint32_t* at, uint32_t n, uint32_t log2, uint32_t none)
{
    if (!n || n > 0x4000u || log2 > 3 || !in_ls(together, 16 * n << log2) || !apart(none, 16, together, 16 * n << log2)) return 0;
    for (uint32_t k = 0; k < 4; k++) {
        at[k] = r_u32(c, reg + k);
        if (at[k] && (!in_ls(at[k], 4 * n) || !apart(at[k], 4 * n, together, 16 * n << log2) || !apart(at[k], 4 * n, none, 16))) return 0;
    }
    return 1;
}

/* (r3 = frames of four channels, r4..r7 = where each channel goes, r8 = how many, r9 = log2 of the quads from frame to frame) */
INLINE int channels_apart(spu_context* c, uint32_t none)
{
    const uint32_t from = r_u32(c, 3), n = r_u32(c, 8) & ~3u, log2 = r_u32(c, 9), next = 16u << (log2 & 3u);
    uint32_t at[4];
    if (!channels(c, 4, from, at, n, log2, none)) return 0;
    for (uint32_t k = 0; k < 4; k++)
        for (uint32_t j = 0; j < k; j++) if (at[k] && at[j] && !apart(at[k], 4 * n, at[j], 4 * n)) return 0;
    const uint8_t* in = c->ls + from;
    /* what belongs to a missing channel goes nowhere .. */
    uint8_t nowhere[32] ALIGNED;
    uint8_t* const o0 = at[0] ? c->ls + at[0] : nowhere, * const o1 = at[1] ? c->ls + at[1] : nowhere;
    uint8_t* const o2 = at[2] ? c->ls + at[2] : nowhere, * const o3 = at[3] ? c->ls + at[3] : nowhere;
    const uint32_t m0 = at[0] ? ~0u : 0, m1 = at[1] ? ~0u : 0, m2 = at[2] ? ~0u : 0, m3 = at[3] ? ~0u : 0;
    uint32_t i = 0;
#if WIDE
    for (; i + 32 <= 4 * n; i += 32, in += 8 * next) {
        vn v[4];
        for (uint32_t k = 0; k < 4; k++)
            v[k] = _mm256_insertf128_ps(_mm256_castps128_ps256(_mm_loadu_ps((const float*)(const void*)(in + k * next))), _mm_loadu_ps((const float*)(const void*)(in + (k + 4) * next)), 1);
        turn_4_twice(v);
        N_STORE(o0 + (i & m0), v[0]); N_STORE(o1 + (i & m1), v[1]); N_STORE(o2 + (i & m2), v[2]); N_STORE(o3 + (i & m3), v[3]);
    }
#endif
    for (; i < 4 * n; i += 16, in += 4 * next) {
        vf v[4];
        for (uint32_t k = 0; k < 4; k++) v[k] = _mm_loadu_ps((const float*)(const void*)(in + k * next));
        turn_4(v);
        _mm_storeu_ps((float*)(void*)(o0 + (i & m0)), v[0]); _mm_storeu_ps((float*)(void*)(o1 + (i & m1)), v[1]);
        _mm_storeu_ps((float*)(void*)(o2 + (i & m2)), v[2]); _mm_storeu_ps((float*)(void*)(o3 + (i & m3)), v[3]);
    }
    /* .. but its last four samples stay at `none`; the original stores channel 0, 2, 1, 3 */
    const uint32_t last = !at[3] ? 3 : !at[1] ? 1 : !at[2] ? 2 : 0;
    if (!at[last]) for (uint32_t k = 0; k < 4; k++) memcpy(c->ls + none + 4 * k, in - (4 - k) * next + 4 * last, 4);
    return 1;
}

/* (r3..r6 = the channels, r7 = where the frames go, r8 = how many, r9 = log2 of the quads from frame to frame) */
INLINE int channels_together(spu_context* c, uint32_t none)
{
    const uint32_t to = r_u32(c, 7), n = r_u32(c, 8) & ~3u, log2 = r_u32(c, 9), next = 16u << (log2 & 3u);
    uint32_t at[4];
    if (!channels(c, 3, to, at, n, log2, none)) return 0;
    uint8_t* out = c->ls + to;
    uint8_t missing[32] ALIGNED;
    memcpy(missing, c->ls + none, 16);
    memcpy(missing + 16, c->ls + none, 16);
    const uint8_t* const i0 = at[0] ? c->ls + at[0] : missing, * const i1 = at[1] ? c->ls + at[1] : missing;
    const uint8_t* const i2 = at[2] ? c->ls + at[2] : missing, * const i3 = at[3] ? c->ls + at[3] : missing;
    const uint32_t m0 = at[0] ? ~0u : 0, m1 = at[1] ? ~0u : 0, m2 = at[2] ? ~0u : 0, m3 = at[3] ? ~0u : 0;
    uint32_t i = 0;
#if WIDE
    for (; i + 32 <= 4 * n; i += 32, out += 8 * next) {
        vn v[4] = { N_LOAD(i0 + (i & m0)), N_LOAD(i1 + (i & m1)), N_LOAD(i2 + (i & m2)), N_LOAD(i3 + (i & m3)) };
        turn_4_twice(v);
        for (uint32_t k = 0; k < 4; k++) {
            _mm_storeu_ps((float*)(void*)(out + k * next), _mm256_castps256_ps128(v[k]));
            _mm_storeu_ps((float*)(void*)(out + (k + 4) * next), _mm256_extractf128_ps(v[k], 1));
        }
    }
#endif
    for (; i < 4 * n; i += 16, out += 4 * next) {
        vf v[4] = { _mm_loadu_ps((const float*)(const void*)(i0 + (i & m0))), _mm_loadu_ps((const float*)(const void*)(i1 + (i & m1))),
                    _mm_loadu_ps((const float*)(const void*)(i2 + (i & m2))), _mm_loadu_ps((const float*)(const void*)(i3 + (i & m3))) };
        turn_4(v);
        for (uint32_t k = 0; k < 4; k++) _mm_storeu_ps((float*)(void*)(out + k * next), v[k]);
    }
    return 1;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* A filter of second order, four channels at once                                                                      */
/* ------------------------------------------------------------------------------------------------------------------ */
/* (r3 = filter, r4 = in, r5 = out, r6 = frames, a multiple of 8, r7 = log2 of the quads from frame to frame; the filter's
 * quads lie as far apart): y = c0 x + c1 x1 + c2 x2 - b2 y2 - b1 y1, summed up in this order.
 * The original's first round has no output yet and stores into a scratch area at `scratch`: nobody reads it. */
enum { FILTER_MOST = 512 };
/* k = b1, b2 (both with their sign turned), c0, c1, c2; h = x2, x1, y2, y1, afterwards those of the next call; in and y may be
 * the same. seen: gets every number's size added to it (as a maximum), NULL = nobody asks. A filter for the lowest
 * notes makes the last places of its sums count: fused on every processor, or (host numbers, no FMA) in doubles; with
 * next = 4 only the first lane counts then. */
INLINE void filter_run(const vf k[5], vf h[4], const uint8_t* in, uint32_t next, uint32_t n, vf* y, vi* seen, int be)
{
    const vi size = _mm_set1_epi32(0x7FFFFFFF);
    const vf b1 = k[0], b2 = k[1], c0 = k[2], c1 = k[3], c2 = k[4];
    vf x2 = h[0], x1 = h[1], y2 = h[2], y1 = h[3];
#if !WIDE
    if (!be) {
        const uint32_t halves = next == 4 ? 1 : 2;
        for (uint32_t half = 0; half < halves; half++) {
#define HALF(v) _mm_cvtps_pd(half ? _mm_movehl_ps(v, v) : (v))
            const __m128d kb1 = HALF(b1), kb2 = HALF(b2), kc0 = HALF(c0), kc1 = HALF(c1), kc2 = HALF(c2);
            __m128d u2 = HALF(x2), u1 = HALF(x1), v2 = HALF(y2), v1 = HALF(y1);
            const uint8_t* at = in + 8 * half;
            for (uint32_t i = 0; i < n; i++, at += next) {
                const __m128d u = _mm_cvtps_pd(_mm_castsi128_ps(_mm_loadl_epi64((const vi*)(const void*)at)));
                const __m128d sum = _mm_add_pd(_mm_add_pd(_mm_mul_pd(kc0, u), _mm_mul_pd(kc1, u1)), _mm_add_pd(_mm_mul_pd(kc2, u2), _mm_mul_pd(kb2, v2)));
                u2 = u1; u1 = u;
                v2 = v1; v1 = _mm_add_pd(sum, _mm_mul_pd(kb1, v1));
                _mm_storel_epi64((vi*)(void*)((uint8_t*)&y[i] + 8 * half), _mm_castps_si128(_mm_cvtpd_ps(v1)));
            }
            const __m128d last[4] = { u2, u1, v2, v1 };
            for (uint32_t m = 0; m < 4; m++) _mm_storel_epi64((vi*)(void*)((uint8_t*)&h[m] + 8 * half), _mm_castps_si128(_mm_cvtpd_ps(last[m])));
#undef HALF
        }
        return;
    }
#endif
    vi most = _mm_setzero_si128();
    for (uint32_t i = 0; i < n; i++, in += next) {
        const vf x = q_get(in, be);
        const vf sum = F_MAD(b2, y2, F_MAD(c2, x2, F_MAD(c1, x1, _mm_mul_ps(c0, x))));
        x2 = x1; x1 = x;
        y2 = y1; y1 = F_MAD(b1, y1, sum);
        if (seen) most = _mm_max_epi32(most, _mm_max_epi32(_mm_and_si128(_mm_castps_si128(x), size), _mm_and_si128(_mm_castps_si128(y1), size)));
        y[i] = y1;
    }
    h[0] = x2; h[1] = x1; h[2] = y2; h[3] = y1;
    if (seen) *seen = _mm_max_epi32(*seen, most);
}
INLINE int filter(spu_context* c, uint32_t scratch)
{
    const uint32_t block = r_u32(c, 3), in = r_u32(c, 4), out = r_u32(c, 5), n = r_u32(c, 6), log2 = r_u32(c, 7);
    if (log2 > 1 || !n || (n & 7u) || n > FILTER_MOST) return 0;
    const uint32_t next = 16u << log2, bytes = n * next;
    if (!in_ls(block, 10 * next) || !in_ls(in, bytes) || !in_ls(out, bytes) || !apart(block, 10 * next, in, bytes) || !apart(block, 10 * next, out, bytes)) return 0;
    if (!(in == out || apart(in, bytes, out, bytes)) || !apart(scratch, 256, in, bytes) || !apart(scratch, 256, out, bytes) || !apart(scratch, 256, block, 10 * next)) return 0;
    uint8_t* const q = c->ls + block;
    if (in == out && _mm_testz_si128(ls_quad(c, block + 9 * next), _mm_set1_epi32(-1))) return 1;      /* lets everything through */

    const vi size = _mm_set1_epi32(0x7FFFFFFF);
    const vf sign = _mm_set1_ps(-0.0f);
    vi most = _mm_setzero_si128();
#define SEEN(v) (most = _mm_max_epi32(most, _mm_and_si128(_mm_castps_si128(v), size)))
    vf k[5] = { _mm_xor_ps(f_get(q), sign), _mm_xor_ps(f_get(q + next), sign), f_get(q + 2 * next), f_get(q + 3 * next), f_get(q + 4 * next) };
    vf h[4] = { f_get(q + 5 * next), f_get(q + 6 * next), f_get(q + 7 * next), f_get(q + 8 * next) };
    for (uint32_t i = 0; i < 5; i++) SEEN(k[i]);
    for (uint32_t i = 0; i < 4; i++) SEEN(h[i]);
    /* aside first: an output that gets too large hands the call back, and out is in most of the time */
    vf y[FILTER_MOST];
    filter_run(k, h, c->ls + in, next, n, y, &most, 1);
#undef SEEN
    if (_mm_movemask_epi8(_mm_cmpgt_epi32(most, _mm_set1_epi32(0x5D7FFFFF)))) return 0;                    /* 2^60 */
    memcpy(q + 5 * next, c->ls + in + bytes - 2 * next, 16);
    memcpy(q + 6 * next, c->ls + in + bytes - next, 16);
    f_put(q + 7 * next, h[2]);
    f_put(q + 8 * next, h[3]);
    uint8_t* to = c->ls + out;
    for (uint32_t i = 0; i < n; i++, to += next) f_put(to, y[i]);
    if (g_spu_jobrec_mode) spu_native_dead_ls(scratch, scratch + 256);
    return 1;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The resampler                                                                                                       */
/* ------------------------------------------------------------------------------------------------------------------ */
/* n output samples (a multiple of 8) from x: place = the first one's, step = input samples from one to the next -> what is left
 * of the place after the last one. Sample = (x1 f1 + x3 f3) + (x0 f0 + x2 f2) with one of the 256 sets of four factors at f,
 * which are always in the SPU's byte order. There is a short way for when eight samples lie
 * side by side and have one set of factors: a step of 1 or next to it is what most calls have. */
INLINE float resample_run(const uint8_t* x, const uint8_t* f, uint8_t* out, uint32_t n, float step, float place, int be)
{
    const vf end = F_MAD(_mm_set_ss(step), _mm_cvtsi32_ss(_mm_setzero_ps(), (int)n), _mm_set_ss(place));
    const vf ahead = _mm_mul_ps(_mm_set1_ps(4.0f), _mm_set1_ps(step));
    vf at = F_MAD(_mm_setr_ps(0.0f, 1.0f, 2.0f, 3.0f), _mm_set1_ps(step), _mm_set1_ps(place));
    /* to the host's order, and the numbers of a row as 0 2 1 3: two sums of neighbours then keep the original's order */
    const vi order = _mm_setr_epi8(3, 2, 1, 0, 11, 10, 9, 8, 7, 6, 5, 4, 15, 14, 13, 12);
    const vi order_x = be ? order : _mm_setr_epi8(0, 1, 2, 3, 8, 9, 10, 11, 4, 5, 6, 7, 12, 13, 14, 15);
    const vi row = _mm_setr_epi32(0, 1, 2, 3), mask = _mm_set1_epi32(0xFF0);
    for (uint32_t i = 0; i < n; i += 8) {
#define ROW(p) _mm_loadu_si128((const vi*)(const void*)(p))
        const vf at4 = _mm_add_ps(at, ahead);
        const vi w0 = _mm_cvttps_epi32(at), w4 = _mm_cvttps_epi32(at4);
        const vi p0 = _mm_and_si128(_mm_cvttps_epi32(_mm_mul_ps(at, _mm_set1_ps(4096.0f))), mask);
        const vi p4 = _mm_and_si128(_mm_cvttps_epi32(_mm_mul_ps(at4, _mm_set1_ps(4096.0f))), mask);
        at = _mm_add_ps(at4, ahead);
        const vi w = _mm_shuffle_epi32(w0, 0), p = _mm_shuffle_epi32(p0, 0);
        const vi off = _mm_or_si128(_mm_or_si128(_mm_xor_si128(p0, p), _mm_xor_si128(p4, p)),
                                    _mm_or_si128(_mm_xor_si128(w0, _mm_add_epi32(w, row)), _mm_xor_si128(w4, _mm_add_epi32(_mm_add_epi32(w, row), _mm_set1_epi32(4)))));
        if (_mm_testz_si128(off, off)) {
            const uint8_t* const at_x = x + 4 * (uint32_t)_mm_cvtsi128_si32(w);
            const vf set = f_get(f + (uint32_t)_mm_cvtsi128_si32(p));
            const vf f0 = F_SPLAT(set, 0), f1 = F_SPLAT(set, 1), f2 = F_SPLAT(set, 2), f3 = F_SPLAT(set, 3);
#if WIDE
            const vn odd  = N_ADD(N_MUL(n_get(at_x + 4, be), N_BOTH(f1)), N_MUL(n_get(at_x + 12, be), N_BOTH(f3)));
            const vn even = N_ADD(N_MUL(n_get(at_x, be), N_BOTH(f0)), N_MUL(n_get(at_x + 8, be), N_BOTH(f2)));
            n_put(out + 4 * i, N_ADD(odd, even), be);
#else
            const vf x0 = q_get(at_x, be), x4 = q_get(at_x + 16, be), x8 = q_get(at_x + 28, be);        /* 0..3, 4..7, 7..10 */
            const vf x1 = _mm_castsi128_ps(_mm_alignr_epi8(_mm_castps_si128(x4), _mm_castps_si128(x0), 4));
            const vf x2 = _mm_castsi128_ps(_mm_alignr_epi8(_mm_castps_si128(x4), _mm_castps_si128(x0), 8));
            const vf x3 = _mm_castsi128_ps(_mm_alignr_epi8(_mm_castps_si128(x4), _mm_castps_si128(x0), 12));
            const vf x5 = _mm_shuffle_ps(x4, x8, 0x49), x6 = _mm_shuffle_ps(x4, x8, 0x9E);
            q_put(out + 4 * i, _mm_add_ps(_mm_add_ps(_mm_mul_ps(x1, f1), _mm_mul_ps(x3, f3)), _mm_add_ps(_mm_mul_ps(x0, f0), _mm_mul_ps(x2, f2))), be);
            q_put(out + 4 * i + 16, _mm_add_ps(_mm_add_ps(_mm_mul_ps(x5, f1), _mm_mul_ps(x8, f3)), _mm_add_ps(_mm_mul_ps(x4, f0), _mm_mul_ps(x6, f2))), be);
#endif
            continue;
        }
        uint32_t whole[8] ALIGNED, part[8] ALIGNED;
        _mm_store_si128((vi*)(void*)whole, _mm_slli_epi32(w0, 2));
        _mm_store_si128((vi*)(void*)(whole + 4), _mm_slli_epi32(w4, 2));
        _mm_store_si128((vi*)(void*)part, p0);
        _mm_store_si128((vi*)(void*)(part + 4), p4);
#if WIDE
        vn v[4];
        for (uint32_t k = 0; k < 4; k++) {
            const __m256i a = _mm256_inserti128_si256(_mm256_castsi128_si256(ROW(x + whole[k])), ROW(x + whole[k + 4]), 1);
            const __m256i b = _mm256_inserti128_si256(_mm256_castsi128_si256(ROW(f + part[k])), ROW(f + part[k + 4]), 1);
            v[k] = _mm256_mul_ps(_mm256_castsi256_ps(_mm256_shuffle_epi8(a, _mm256_broadcastsi128_si256(order_x))),
                                 _mm256_castsi256_ps(_mm256_shuffle_epi8(b, _mm256_broadcastsi128_si256(order))));
        }
        n_put(out + 4 * i, _mm256_hadd_ps(_mm256_hadd_ps(v[0], v[1]), _mm256_hadd_ps(v[2], v[3])), be);
#else
        for (uint32_t k = 0; k < 8; k += 4) {
            vf v[4];
            for (uint32_t j = 0; j < 4; j++)
                v[j] = _mm_mul_ps(_mm_castsi128_ps(_mm_shuffle_epi8(ROW(x + whole[k + j]), order_x)), _mm_castsi128_ps(_mm_shuffle_epi8(ROW(f + part[k + j]), order)));
            q_put(out + 4 * (i + k), _mm_hadd_ps(_mm_hadd_ps(v[0], v[1]), _mm_hadd_ps(v[2], v[3])), be);
        }
#endif
#undef ROW
    }
    return _mm_cvtss_f32(_mm_add_ss(_mm_sub_ss(end, _mm_cvtsi32_ss(_mm_setzero_ps(), _mm_cvttss_si32(end))), _mm_setzero_ps()));
}

/* (r3 = step, r4 = place, r5 = input + 12, r6 = output, r7 = how many) -> what is left of the place */
INLINE int resample(spu_context* c, uint32_t factors)
{
    const uint32_t from = r_u32(c, 5) - 12, to = r_u32(c, 6), n = r_u32(c, 7);
    const float step = _mm_cvtss_f32(r_vf(c, 3)), place = _mm_cvtss_f32(r_vf(c, 4));
    if (!n || (n & 7u) || n > 0x4000u || (from & 3u) || from >= 0x40000u || !in_ls(to, 4 * n)) return 0;
    if (!(step >= 0.0f && step < 64.0f && place >= 0.0f && place < 256.0f)) return 0;
    const vf end = F_MAD(_mm_set_ss(step), _mm_cvtsi32_ss(_mm_setzero_ps(), (int)n), _mm_set_ss(place));
    if (!(_mm_cvtss_f32(end) < 32768.0f)) return 0;
    const uint32_t bytes = 4 * ((uint32_t)_mm_cvttss_si32(end) + 8);
    if (from + bytes > 0x40000u || !apart(from, bytes, to, 4 * n) || !apart(to, 4 * n, factors, 4096)) return 0;
    const vf last = F_MAD(_mm_set_ss(step), _mm_cvtsi32_ss(_mm_setzero_ps(), (int)n - 1), _mm_set_ss(place));
    if (!tame(c->ls + from, 4 * ((uint32_t)_mm_cvttss_si32(last) + 4))) return 0;
    const float rest = resample_run(c->ls + from, c->ls + factors, c->ls + to, n, step, place, 1);
    c->gpr[3] = spu_make_preferred_u32((uint32_t)_mm_cvtsi128_si32(_mm_castps_si128(_mm_set_ss(rest))));
    return 1;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* A volume that follows its target                                                                                    */
/* ------------------------------------------------------------------------------------------------------------------ */
#if WIDE
#define PAST(p, q)  _mm256_cmp_ps(p, q, _CMP_GT_OS)
#define PICK(p, q, k) _mm256_blendv_ps(p, q, k)
#define N_HIGH(p)   _mm256_extractf128_ps(p, 1)
#else
#define PAST(p, q)  _mm_cmpgt_ps(p, q)
#define PICK(p, q, k) _mm_blendv_ps(p, q, k)
#define N_HIGH(p)   (p)
#endif
/* now = the volumes of the last four samples, afterwards the last four of these. From quad to quad volume = volume * m + a, but
 * not past the target; out = in * volume, n a multiple of 16. -> where the last round's first quad would have been past it */
INLINE vf follow_run(const uint8_t* in, uint8_t* out, uint32_t n, vf* now, vf target, vf a, vf m, int be)
{
    const uint32_t bytes = 4 * n;
    const vf left = _mm_sub_ps(target, *now), m2 = _mm_mul_ps(m, m), a2 = F_MAD(m, a, a);
    const int up = _mm_cvtss_f32(F_SPLAT(left, 3)) > 0.0f;
    /* the volumes 1, 2, 3 and 4 quads on */
    vf first[4];
    first[0] = F_MAD(*now, m, a);
    first[1] = F_MAD(*now, m2, a2);
    first[2] = F_MAD(m2, first[0], a2);
    first[3] = F_MAD(m2, first[1], a2);
    const vf m4 = _mm_mul_ps(m2, m2), a4 = F_MAD(m2, a2, a2);
    vn v[ROUND];
#if WIDE
    v[0] = _mm256_set_m128(first[1], first[0]); v[1] = _mm256_set_m128(first[3], first[2]);
#else
    for (uint32_t k = 0; k < ROUND; k++) v[k] = first[k];
#endif
    const vn t = N_BOTH(target), mul = N_BOTH(m4), add = N_BOTH(a4);
    vf past = _mm_setzero_ps(), state = past;
#define FOLLOW(over)                                                                    \
    for (uint32_t i = 0; i < bytes; i += 64)                                            \
        for (uint32_t k = 0; k < ROUND; k++) {                                          \
            const vn over_ = over;                                                      \
            v[k] = PICK(N_ADD(v[k], N_ZERO()), t, over_);                               \
            n_put(out + i + 4 * N * k, N_MUL(n_get(in + i + 4 * N * k, be), v[k]), be); \
            if (k == 0) past = N_LOW(over_);                                            \
            if (k == ROUND - 1) state = N_HIGH(v[k]);                                   \
            v[k] = N_MAD(mul, v[k], add);                                               \
        }
    if (up) { FOLLOW(PAST(v[k], t)) } else { FOLLOW(PAST(t, v[k])) }
#undef FOLLOW
    *now = state;
    return past;
}

#endif
