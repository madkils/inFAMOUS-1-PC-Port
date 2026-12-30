/* sound_parts.h -- the parts the sound's plugins are put together from: an envelope, gains, a mix to loudspeakers by angle, filters
 * of second order, a soft limit. Each has a setup, which takes what the game has changed (once per change), and the sound itself.
 *
 * SETUPS are formulas with sine, logarithm and powers. A filter of a low frequency magnifies an error in the last place of its
 * factors, and an envelope repeats one with every sample. So the short polynomials and the two-step divisions are the original's
 * and give the same bits (only the hyperbolic sine is the PC's, the last place may differ). They run when the game moves
 * something, not in every call.
 */
#ifndef NATIVES_SPU_SOUND_PARTS_H
#define NATIVES_SPU_SOUND_PARTS_H

#include <math.h>
#include "sound_job.h"

/* ------------------------------------------------------------------------------------------------------------------ */
/* Maths of the setups                                                                                                 */
/* ------------------------------------------------------------------------------------------------------------------ */
INLINE float m_bits(uint32_t v) { float f; memcpy(&f, &v, 4); return f; }
INLINE uint32_t m_word(float f) { uint32_t v; memcpy(&v, &f, 4); return v; }
/* a * b + c, c - a * b, a * b - c with one rounding */
INLINE float m_mad(float a, float b, float c) { return _mm_cvtss_f32(F_MAD(_mm_set_ss(a), _mm_set_ss(b), _mm_set_ss(c))); }
INLINE float m_nms(float a, float b, float c) { return m_mad(-a, b, c); }
INLINE float m_mls(float a, float b, float c) { return m_mad(a, b, -c); }
INLINE float m_near(float x)      { const u128 v = spu_make_preferred_u32(m_word(x)); return m_bits(spu_fi(v, spu_frest(v))._u32[0]); }     /* about 1 / x */
INLINE float m_near_root(float x) { const u128 v = spu_make_preferred_u32(m_word(x)); return m_bits(spu_fi(v, spu_frsqest(v))._u32[0]); }   /* about 1 / sqrt(x) */
#define M_ONE m_bits(0x3F800001u)           /* a little more than 1: makes up for the rounding toward zero */
INLINE float m_div(float a, float b) { const float e = m_near(b), q = a * e; return m_mad(m_nms(q, b, a), e, q); }
INLINE float m_div_up(float a, float b) { const float e = m_near(b), q = a * e; return m_mad(m_nms(b, e, M_ONE), q, q); }
INLINE float m_root(float x) { const float e = m_near_root(x), q = e * x; return m_mad(m_nms(e, q, M_ONE), q * 0.5f, q); }

static void m_sin_cos(float w, float* sine, float* cosine)      /* a few turns at the most */
{
    const int k = _mm_cvttss_si32(_mm_set_ss(w * m_bits(0x3F22F983) + (w < 0.0f ? -0.5f : 0.5f)));
    const float q = (float)k, r = m_nms(q, m_bits(0x33A22168), m_nms(q, m_bits(0x3FC90FD9), w)), x = r * r;
    const float s = m_mad(m_mad(m_mad(x, m_bits(0xB94C8C6D), m_bits(0x3C088342)), x, m_bits(0xBE2AAAA1)), x * r, r);
    const float c = m_mad(m_mad(m_mad(x, m_bits(0xBAB24992), m_bits(0x3D2AA035)), x, m_bits(0xBEFFFFDF)), x, 1.0f);
    *sine = k & 1 ? c : s;
    *cosine = k & 1 ? s : c;
    if (k & 2) *sine = -*sine;
    if ((k + 1) & 2) *cosine = -*cosine;
}
/* x = m * 2^e with m around 1; -> r = ln(m) - (m - 1) from the series of (m - 1) / (m + 1) */
INLINE float m_log(float x, float* m, float* e)
{
    const uint32_t v = m_word(x);
    float f = m_bits((v & 0x807FFFFFu) | 0x3F000000u);
    int k = (int)(v >> 23 & 255u) - 126;
    if (m_bits(0x3F3504F3) > f) { f = f + f; k--; }
    const float d = f - 1.0f, t = m_div_up(d, f + 1.0f), y = t * t;
    *m = d;
    *e = (float)k;
    return t * m_mls(m_mad(m_mad(y, m_bits(0x3E990214), m_bits(0x3ECCAE10)), y, m_bits(0x3F2AAABF)), y, d);
}
static float m_decibel(float x)         /* 20 log10(x), at least -32 */
{
    if (!(x > 0.0f)) return -32.0f;
    float d, e;
    const float r = m_log(x, &d, &e) * m_bits(0x3EDE5BD8);
    const float db = (m_mad(d, m_bits(0x3EDE5BD8), e * m_bits(0x3E9A2097)) + m_mad(d, m_bits(0x32A93728), m_mad(e, m_bits(0x33A13EF3), r))) * 20.0f;
    return -32.0f > db ? -32.0f : db > 0.0f ? 0.0f : db;
}
static float m_octaves(float x)         /* log2(x) */
{
    float d, e;
    const float r = m_log(x, &d, &e);
    return (m_mad(e, m_bits(0x3F317215), d) + m_mad(e, m_bits(0x33FBE8E7), r)) * m_bits(0x3FB8AA3C);
}
static float m_power_of_2(float x)      /* |x| < 126 */
{
    const float up = x < 0.0f ? x : x + m_bits(0x3F7FFFFF);
    const int k = _mm_cvttss_si32(_mm_set_ss(up));
    const float t = ((float)k - x) * m_bits(0x3F317217), y = t * t;
    const float high = m_mad(t, m_mad(t, m_mad(t, m_bits(0xB9142E40), m_bits(0x3AAE4F6F)), m_bits(0xBC08026D)), m_bits(0x3D2AA0E5));
    const float low = m_mad(t, m_mad(t, m_mad(t, m_bits(0xBE2AAA4F), m_bits(0x3EFFFFFD)), -1.0f), 1.0f);
    return m_mad(y * y, high, low) * m_bits((uint32_t)(k + 127) << 23);
}
static float m_sinh(float x)            /* 0 <= x < 80 */
{
    const double d = (double)x, y = d * d;
    if (x < 0.5f) return (float)(d * (1.0 + y / 6.0 * (1.0 + y / 20.0 * (1.0 + y / 42.0 * (1.0 + y / 72.0)))));
    return (float)(0.5 * (exp(d) - exp(-d)));
}
static float m_exp(float x)
{
    const int k = _mm_cvttss_si32(_mm_set_ss(m_mad(x, m_bits(0x3FB8AA3B), 0.0f > x ? -0.5f : 0.5f)));
    const float q = (float)k, r = m_mad(q, m_bits(0xB3FBE8E7), m_mad(q, m_bits(0xBF317216), x)), y = r * r;
    const float a = y * m_bits(0x3DCCBF9E), b = r * m_mad(y, m_bits(0x3C085412), m_bits(0x3EFFFFFF));
    const uint32_t v = m_word(m_div_up((a + b) + 1.0f, (a - b) + 1.0f));
    const int e = (int)(v >> 23 & 255u) + k;
    return e < 0 ? 0.0f : e > 255 ? m_bits(0x7F7FFFFF) : m_bits((v & 0x807FFFFFu) | (uint32_t)e << 23);
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* An envelope                                                                                                         */
/* ------------------------------------------------------------------------------------------------------------------ */
/* states: 0 samples left of this part (0 = the next one starts), 4 its number, 0xC how many parts, 0x10 the last four volumes, 0x20 what
 * four samples add and 0x24 multiply, 0x28 where it goes, 0x30 the parts: { volume, curve, seconds, which comes next } */
static int envelope_setup(sj_job* j, sj_voice* v, const uint8_t* p, uint32_t at, uint32_t room)
{
    uint8_t* const e = v->S + at;
    const uint32_t most = (room - 0x30) / 16;
    if (p && !(v->status & SJ_BAD)) {
        const uint32_t n = g32(p);
        if (n > most) return sj_no(v->nj, SJ_NO_SETTING, n, most);
        p32(e + 0xC, n);
        for (uint32_t i = 0; i < n; i++) {
            memcpy(e + 0x30 + 16 * i, p + 4 + 16 * i, 16);
            if (gf(p + 12 + 16 * i) == 0.0f && !g32(p + 16 + 16 * i)) p32(e + 0x3C + 16 * i, i + 1);
        }
    }
    const uint32_t n = g32(e + 0xC);
    const int release = (v->flags & SJ_RELEASE) != 0;
    uint32_t now = g32(e + 4);
    if (release && !(v->flags & SJ_STOP) && n > now) {              /* to the last part */
        now = n - 1;
        p32(e, 0);
        p32(e + 4, now);
    }
    if (g32(e)) return 1;
    if (now == n) { v->status &= ~(uint32_t)SJ_ON; return 1; }
    if (now > most) return sj_no(v->nj, SJ_NO_PLACE, now, most);
    const uint8_t* part = e + 0x30 + 16 * now;
    if (!release)
        for (uint32_t turns = 0; gf(part + 8) == 0.0f; turns++) {    /* parts without a length are jumps */
            for (uint32_t k = 0; k < 4; k++) memcpy(e + 0x10 + 4 * k, part, 4);
            now = g32(part + 12);
            if (now > most || turns > most) return sj_no(v->nj, SJ_NO_PLACE, now, most);
            part = e + 0x30 + 16 * now;
            if (now == n) break;
        }
    const float last = gf(e + 0x1C);
    float to = 0.0f, step = -0.0f, back = 1.0f, add = 0.0f, mul = 1.0f;
    uint32_t length = 1024;
    if (n > now) {
        to = gf(part);
        const float curve = gf(part + 4), samples = j->rate * gf(part + 8);
        const int brief = !(samples >= 16.0f);
        const float whole = brief ? 16.0f : samples, one = brief ? 0.0625f : m_div(1.0f, samples);
        length = (uint32_t)_mm_cvttss_si64(_mm_set_ss(whole));
        if (curve == 0.0f) {
            step = one * (to - last);
            add = step * 4.0f;
        } else {
            const float all = m_exp(curve), each = m_exp(one * curve);
            step = m_div(m_nms(last, all, to) * (1.0f - each), 1.0f - all);
            const float two = each * each;
            mul = two * two;
            add = m_mad(two, each, (two + each) + 1.0f) * step;
            back = m_div(1.0f, each);
        }
    }
    p32(e, length);
    float x = last;
    for (int k = 3; k >= 0; k--) { x = (x - step) * back; pf(e + 0x10 + 4 * k, x); }
    pf(e + 0x20, add);
    pf(e + 0x24, mul);
    pf(e + 0x28, to);
    memcpy(e + 4, part + 12, 4);
    return 1;
}
/* nothing comes through and nothing will in this call */
INLINE int envelope_shut(const uint8_t* e)
{
    return !((g32(e + 0x10) | g32(e + 0x14) | g32(e + 0x18) | g32(e + 0x1C) | g32(e + 0x20) | g32(e + 0x28)) & 0x7FFFFFFFu);
}
INLINE void envelope_sound(uint8_t* e, const float* in, float* out, uint32_t n)
{
    vf now = f_get(e + 0x10);
    const vf past = follow_run((const uint8_t*)in, (uint8_t*)out, n, &now, _mm_set1_ps(gf(e + 0x28)), _mm_set1_ps(gf(e + 0x20)), _mm_set1_ps(gf(e + 0x24)), 0);
    f_put(e + 0x10, now);
    const uint32_t left = g32(e);
    p32(e, (_mm_movemask_ps(past) & 1) || n >= left ? 0 : left - n);
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Gains                                                                                                               */
/* ------------------------------------------------------------------------------------------------------------------ */
/* A gain goes to what the game wants in one call, sample by sample. states: now, what a sample adds. */
static void gain_setup(const sj_job* j, sj_voice* v, uint32_t module, const uint8_t* p, uint32_t at)
{
    uint8_t* const s = v->S + at;
    if ((v->flags & (SJ_PAUSE | SJ_STOP)) || (v->status & SJ_BAD)) { pf(s + 4, j->per_frame * -gf(s)); return; }
    p32(s + 4, 0);
    if (!p) return;
    sj_range(v, module, 0, gf(p), -1.0f, 1.0f);
    sj_range(v, module, 1, gf(p + 4), 0.0f, 60.0f);
    if (v->status & SJ_BAD) return;
    if (v->flags & SJ_START) memcpy(s, p, 4);
    else pf(s + 4, (gf(p) - gf(s)) * j->per_frame);
}
/* out += in * gain; in NULL = silence. The gain goes on in any case. */
INLINE void gain_sound(const sj_job* j, uint8_t* now, const uint8_t* step, sj_bin* out, const float* in)
{
    if (!out || !((g32(now) | g32(step)) & 0x7FFFFFFFu)) return;
    const vf g = _mm_set1_ps(gf(now)), d = _mm_set1_ps(gf(step)), more = _mm_mul_ps(d, _mm_set1_ps(16.0f));
    vf end = g;
    if (in) {
        vf first[4];
        ramp(first, g, d);
        end = scale(sj_add_to(j, out), (const uint8_t*)in, j->frames / 16, first, more, 1, 0);
    } else for (uint32_t i = 0; i < j->frames; i += 16) end = _mm_add_ss(end, more);
    pf(now, _mm_cvtss_f32(end));
}
INLINE int is_silent(const float* x, uint32_t n)
{
    vi any = _mm_setzero_si128();
    for (uint32_t k = 0; k < n; k += 4) any = _mm_or_si128(any, _mm_loadu_si128((const vi*)(const void*)(x + k)));
    return _mm_testz_si128(any, _mm_set1_epi32(0x7FFFFFFF));
}
INLINE int gain_heard(const uint8_t* now, const uint8_t* step, const sj_bin* out) { return out && ((g32(now) | g32(step)) & 0x7FFFFFFFu); }

/* ------------------------------------------------------------------------------------------------------------------ */
/* One channel to the loudspeakers of a buss, by an angle                                                              */
/* ------------------------------------------------------------------------------------------------------------------ */
/* states: 0 eight gains, 0x20 what a sample adds to each, 0x40 how it is done */
enum { PAN_GAIN_LOW = 1, PAN_NO_CENTRE = 2, PAN_NO_REAR = 4, PAN_CENTRE_LESS = 8, PAN_TURN_A = 0x10, PAN_TURN_B = 0x20, PAN_LEVEL = 0x40, PAN_SHARE_LOW = 0x200, PAN_SET = (int)0x80000000 };
static void pan_flags(sj_voice* v, const uint8_t* p, uint32_t at) { if (p && !(v->status & SJ_BAD)) p32(v->S + at + 0x40, g32(p) | (uint32_t)PAN_SET); }

static int pan_gains(const sj_job* j, const sj_port* to, uint32_t how, float angle, float width, float gain, float low, float out[8])
{
    const uint8_t* table = to->angles, * format = to->format;
    if (!table) return sj_no(j->nj, SJ_NO_CHANNELS, to->channels, g32(to->format + 12));
    if ((to->n & 1u) && (how & PAN_NO_CENTRE)) { table -= 160; format -= 32; }
    if (table < j->speakers || table + 160 > j->speakers + 1952 || format < j->speakers + 1952) return sj_no(j->nj, SJ_NO_TABLE, g32(to->format + 12), how);
    const vf round = _mm_set1_ps(m_bits(0x40C90FDB)), zero = _mm_setzero_ps(), one = _mm_set1_ps(1.0f), wide = _mm_set1_ps(width);
    const vf left = _mm_set1_ps(m_nms(width, 0.5f, angle)), right = _mm_set1_ps(m_mad(width, 0.5f, angle));
    const uint32_t mask = g32(format + 8) & (how & PAN_NO_REAR ? 0xBDFFFFBDu : ~0u);
    for (uint32_t k = 0; k < 8; k += 4) {
        const vf at = f_get(table + 4 * k);
#define TURN(d) ({ vf d_ = (d); d_ = _mm_add_ps(d_, _mm_and_ps(_mm_cmpgt_ps(zero, d_), round)); _mm_sub_ps(d_, _mm_and_ps(_mm_cmpgt_ps(d_, round), round)); })
#define FALL(d, per) ({ const vf x_ = _mm_mul_ps(_mm_min_ps(_mm_mul_ps(_mm_sub_ps(round, d), f_get(per)), one), _mm_set1_ps(m_bits(0x3FCBD56A))), y_ = _mm_mul_ps(x_, x_); \
                        F_MAD(_mm_mul_ps(y_, y_), _mm_set1_ps(m_bits(0x3D2AAAAB)), F_MAD(y_, _mm_set1_ps(-0.5f), one)); })
        const vf a = TURN(_mm_sub_ps(at, left)), b = TURN(_mm_sub_ps(right, at));
        const vf fall = _mm_max_ps(FALL(a, table + 0x60 + 4 * k), FALL(b, table + 0x80 + 4 * k));
#undef TURN
#undef FALL
        const vf outside = _mm_cmpgt_ps(_mm_sub_ps(_mm_add_ps(a, b), _mm_set1_ps(m_bits(0x358637BD))), wide);
        const uint32_t m = mask >> (28 - k);
        const vf there = _mm_castsi128_ps(_mm_cmpgt_epi32(_mm_and_si128(_mm_set1_epi32((int)m), _mm_setr_epi32(8, 4, 2, 1)), _mm_setzero_si128()));
        _mm_storeu_ps(out + k, _mm_and_ps(there, _mm_blendv_ps(one, fall, outside)));
    }
    out[7] = how & PAN_GAIN_LOW ? low * gain : low;
    if (how & PAN_LEVEL) {
        float sum[8];
        for (uint32_t k = 0; k < 8; k++) sum[k] = out[k] * out[k];
        const float by = m_near_root(((sum[0] + sum[1]) + (sum[2] + sum[3])) + ((sum[4] + sum[5]) + sum[6]));
        for (uint32_t k = 0; k < 8; k++) out[k] *= by;
    }
    for (uint32_t k = 0; k < 7; k++) out[k] *= gain;
    const float half_turn = m_bits(0x40490FD9);
    if ((how & PAN_TURN_A) && g32(format + 12) == 1 && angle > gf(table + 4) && !(angle > gf(table + 0x18))) { float* const x = &out[half_turn > angle ? 6 : 1]; *x = -*x; }
    if ((how & PAN_TURN_B) && g32(format + 12) == 11 && angle > gf(table + 8) && !(angle > gf(table + 0x14))) { float* const x = &out[half_turn > angle ? 5 : 2]; *x = -*x; }
    if (how & PAN_CENTRE_LESS) out[0] *= m_bits(0x3F3504F3);
    return 1;
}
/* root: 0 = one channel comes in; else several with a low one of their own, and 1 / sqrt(loudspeakers): one without a low channel
 * gets it from all of them if PAN_SHARE_LOW is set */
static int pan_move(const sj_job* j, sj_voice* v, uint32_t module, const uint8_t* p, uint8_t* s, const sj_port* to, uint32_t how, float root)
{
    if (!(how & (uint32_t)PAN_SET)) return sj_no(j->nj, SJ_NO_SETTING, module, how);
    if ((v->flags & (SJ_PAUSE | SJ_STOP)) || (v->status & SJ_BAD)) {
        for (uint32_t k = 0; k < 32; k += 4) pf(s + 0x20 + k, -gf(s + k) * j->per_frame);
        return 1;
    }
    for (uint32_t k = 0; k < 32; k += 4) if (m_bits(0x358637BD) > fabsf(gf(s + k))) p32(s + k, 0);
    memset(s + 0x20, 0, 32);
    if (!p) return 1;
    sj_range(v, module, 2, gf(p + 8), 0.0f, 1.0f);
    sj_range(v, module, 3, gf(p + 12), 0.0f, 1.0f);
    if (v->status & SJ_BAD) return 1;
    float gain = gf(p + 8), low = gf(p + 12), g[8];
    if (root != 0.0f && (how & PAN_SHARE_LOW) && to->n == to->channels) {
        low = low * (gain * root);
        gain = gain - low;
        how &= ~(uint32_t)PAN_GAIN_LOW;
    }
    if (!pan_gains(j, to, how, gf(p), gf(p + 4), gain, low, g)) return 0;
    for (uint32_t k = 0; k < 8; k++)
        if (v->flags & SJ_START) pf(s + 4 * k, g[k]);
        else pf(s + 0x20 + 4 * k, (g[k] - gf(s + 4 * k)) * j->per_frame);
    return 1;
}
static int pan_setup(const sj_job* j, sj_voice* v, uint32_t module, const uint8_t* p, uint32_t at, const sj_port* to)
{
    return pan_move(j, v, module, p, v->S + at, to, g32(v->S + at + 0x40), 0.0f);
}
INLINE void pan_sound(const sj_job* j, uint8_t* s, const sj_port* to, const float* in)
{
    for (uint32_t k = 0; k < 8; k++) gain_sound(j, s + 4 * k, s + 0x20 + 4 * k, to->to[k], in);
}
INLINE int pan_heard(const uint8_t* s, const sj_port* to)
{
    for (uint32_t k = 0; k < 8; k++) if (gain_heard(s + 4 * k, s + 0x20 + 4 * k, to->to[k])) return 1;
    return 0;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Filters of second order                                                                                             */
/* ------------------------------------------------------------------------------------------------------------------ */
/* states: 0 a1, a2, b0, b1, b2, 0x14 x2, x1, y2, y1, 0x24 the kind (0 = lets everything through) */
static void filter_design(uint8_t* s, uint32_t kind, float gain, float hertz, float q, float per_rate)
{
    float a1 = 0.0f, a2 = 0.0f, b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, sum = 1.0f;
    float w = per_rate * (hertz * m_bits(0x40C90FDB)), sine, cosine;
    if (w > m_bits(0x403C430C)) w = m_bits(0x403C430C);
    if (m_bits(0x3B449BA5) > w) w = m_bits(0x3B449BA5);
    m_sin_cos(w, &sine, &cosine);
    if (kind >= 1 && kind <= 3) {
        const float a = m_div(sine, q + q);
        a1 = cosine * -2.0f; a2 = 1.0f - a; sum = a + 1.0f;
        if (kind == 1)      { b1 = 1.0f - cosine; b0 = b2 = b1 * 0.5f; }            /* low pass */
        else if (kind == 2) { b1 = -1.0f - cosine; b0 = b2 = b1 * -0.5f; }          /* high pass */
        else                { b0 = a2; b1 = a1; b2 = sum; }                         /* all pass */
    } else if (kind >= 4 && kind <= 6) {                                            /* q = width in octaves */
        if (sine == 0.0f) sine = m_bits(0x32A501ABu);
        const float a = sine * m_sinh(m_div(w * (q * m_bits(0x3EB17217)), sine));
        a1 = cosine * -2.0f; a2 = 1.0f - a; sum = a + 1.0f;
        if (kind == 4)      { b0 = a; b2 = -a; }                                    /* band pass */
        else if (kind == 5) { b1 = a1; b2 = 1.0f; }                                 /* notch */
        else {                                                                      /* a peak */
            const float root = m_root(gain), up = root * a, down = m_div(a, root);
            b0 = up + 1.0f; b1 = a1; b2 = 1.0f - up; a2 = 1.0f - down; sum = down + 1.0f;
        }
    } else if (kind == 7 || kind == 8) {                                            /* shelves, q = slope */
        const float root = m_root(gain), twice = root + root, more = root + 1.0f, less = root - 1.0f;
        const float a = sine * m_root(m_mad(gain + 1.0f, m_div(1.0f, q) - 1.0f, twice)), cm = cosine * more, cl = cosine * less;
        if (kind == 7) {
            const float x = more - cl, y = more + cl;
            sum = a + y;
            b0 = root * (a + x); b1 = twice * (less - cm); b2 = root * (x - a); a1 = (less + cm) * -2.0f; a2 = y - a;
        } else {
            const float x = more + cl, y = more - cl, z = less - cm;
            sum = a + y;
            b0 = root * (a + x); b1 = (less + cm) * (root * -2.0f); b2 = root * (x - a); a1 = z + z; a2 = y - a;
        }
    }
    const float by = kind ? m_div(1.0f, sum) : 1.0f;
    pf(s, a1 * by); pf(s + 4, a2 * by); pf(s + 8, b0 * by); pf(s + 12, b1 * by); pf(s + 16, b2 * by);
}
/* p: kind, gain, frequency, q -> 1 = a filter to design */
static int filter_known(sj_voice* v, uint32_t module, const uint8_t* p)
{
    const uint32_t kind = g32(p);
    if ((int32_t)kind < 0 || kind > 8) sj_wrong(v, module, 0, 0);
    if (kind) {
        sj_range(v, module, 1, gf(p + 4), 0.0f, 32.0f);
        sj_range(v, module, 3, gf(p + 12), m_bits(0x32A501AB), kind - 4 <= 2 ? m_bits(0x4168CFDB) : (int32_t)kind > 6 ? 1.0f : 32.0f);
    }
    return !(v->status & SJ_BAD);
}
static void filter_setup(const sj_job* j, sj_voice* v, uint32_t module, const uint8_t* p, uint32_t at)
{
    if (!p || !filter_known(v, module, p)) return;
    filter_design(v->S + at, g32(p), gf(p + 4), gf(p + 8), gf(p + 12), j->per_rate);
    p32(v->S + at + 0x24, g32(p));
}
/* A band pass told by how much is left of the low and of the high notes. p: on, gain of the high, gain of the low */
static void band_setup(const sj_job* j, sj_voice* v, uint32_t module, const uint8_t* p, uint32_t at)
{
    if (!p) return;
    uint8_t* const s = v->S + at;
    const uint32_t on = g32(p);
    if (on > 1) sj_wrong(v, module, 0, 0);
    sj_range(v, module, 1, gf(p + 4), 0.0f, 1.0f);
    sj_range(v, module, 2, gf(p + 8), 0.0f, 1.0f);
    if (v->status & SJ_BAD) return;
    p32(s + 0x24, on ? 4 : 0);
    if (!on) return;
    const float low = m_decibel(gf(p + 8)), high = m_decibel(gf(p + 4));
    const float from = m_power_of_2(m_div(-3.0f - low, low > -3.0f ? 1.0f : 6.0f)) * 80.0f;
    const float to = m_power_of_2(m_div(-3.0f - high, high > -3.0f ? -m_mad(high, m_bits(0xBEF77774), m_bits(0x3F333333)) : -4.0f)) * 2000.0f;
    float width = m_octaves(m_div(to, from));
    if (width > m_bits(0x4168CFDB)) width = m_bits(0x4168CFDB);
    if (m_bits(0x3D4CCCCC) > width) width = m_bits(0x3D4CCCCC);
    float w = (from * j->per_rate) * (m_power_of_2(width * 0.5f) * m_bits(0x40C90FDB)), sine, cosine;
    if (w > m_bits(0x40490FAF)) w = m_bits(0x40490FAF);
    if (!(w > m_bits(0x32A501AB))) w = m_bits(0x32A501AB);
    m_sin_cos(w, &sine, &cosine);
    if (sine == 0.0f) sine = m_bits(0x32A501AB);
    const float a = sine * m_sinh(m_div(w * (width * m_bits(0x3EB17217)), sine)), by = m_div(1.0f, a + 1.0f);
    pf(s, (cosine * -2.0f) * by); pf(s + 4, (1.0f - a) * by); pf(s + 8, a * by); p32(s + 12, 0); pf(s + 16, -a * by);
}

/* `stages` filters one after the other for up to four voices, whose states lie at at, at + 0x30, .. A stage that no voice of the
 * job has turned on is left out. Else all go through it with the factors they have, as in the original: those of a filter that is
 * off need not be 1 0 0 0 0. */
static void filter_sound(const sj_job* j, sj_voice* const* v, uint32_t n_voices, uint32_t at, uint32_t stages, float* const* x, uint32_t n)
{
    vf y[SJ_FRAMES] ALIGNED;
    int inside = 0;
    for (uint32_t s = 0; s < stages; s++) {
        uint32_t any = 0;
        for (uint32_t i = 0; i < j->n; i++) any |= g32(j->v[i].S + at + 0x30 * s + 0x24);
        if (!any) continue;
        float k[5][4] ALIGNED = { { 0 } }, h[4][4] ALIGNED = { { 0 } };
        for (uint32_t i = 0; i < n_voices; i++) {
            const uint8_t* const f = v[i]->S + at + 0x30 * s;
            k[0][i] = -gf(f); k[1][i] = -gf(f + 4); k[2][i] = gf(f + 8); k[3][i] = gf(f + 12); k[4][i] = gf(f + 16);
            for (uint32_t m = 0; m < 4; m++) h[m][i] = gf(f + 0x14 + 4 * m);
        }
        vf factor[5], memory[4];
        for (uint32_t m = 0; m < 5; m++) factor[m] = _mm_load_ps(k[m]);
        for (uint32_t m = 0; m < 4; m++) memory[m] = _mm_load_ps(h[m]);
        if (n_voices == 1) {
            filter_run(factor, memory, (const uint8_t*)x[0], 4, n, y, NULL, 0);             /* the other three lanes count for nothing */
            for (uint32_t i = 0; i < n; i++) _mm_store_ss(x[0] + i, y[i]);
        } else {
            if (!inside)
                for (uint32_t i = 0; i < n; i += 4) {
                    for (uint32_t m = 0; m < 4; m++) y[i + m] = m < n_voices ? _mm_loadu_ps(x[m] + i) : _mm_setzero_ps();
                    turn_4(y + i);
                }
            inside = 1;
            filter_run(factor, memory, (const uint8_t*)y, 16, n, y, NULL, 0);
        }
        for (uint32_t m = 0; m < 4; m++) _mm_store_ps(h[m], memory[m]);
        for (uint32_t i = 0; i < n_voices; i++) for (uint32_t m = 0; m < 4; m++) pf(v[i]->S + at + 0x30 * s + 0x14 + 4 * m, h[m][i]);
    }
    if (inside)
        for (uint32_t i = 0; i < n; i += 4) {
            turn_4(y + i);
            for (uint32_t m = 0; m < n_voices; m++) _mm_storeu_ps(x[m] + i, y[i + m]);
        }
}
/* one filter whose numbers lie next bytes apart, for one channel */
static void filter_one(uint8_t* f, uint32_t next, float* x, uint32_t n)
{
    vf k[5], h[4], y[SJ_FRAMES] ALIGNED;
    for (uint32_t m = 0; m < 5; m++) k[m] = _mm_set_ss(m < 2 ? -gf(f + next * m) : gf(f + next * m));
    for (uint32_t m = 0; m < 4; m++) h[m] = _mm_set_ss(gf(f + next * (5 + m)));
    filter_run(k, h, (const uint8_t*)x, 4, n, y, NULL, 0);
    for (uint32_t i = 0; i < n; i++) _mm_store_ss(x + i, y[i]);
    for (uint32_t m = 0; m < 4; m++) pf(f + next * (5 + m), _mm_cvtss_f32(h[m]));
}
/* For a call in which nobody hears the voice: the filters start from nothing afterwards */
static void filter_forget(sj_voice* v, uint32_t at, uint32_t stages)
{
    v->muted = 1;
    for (uint32_t s = 0; s < stages; s++) memset(v->S + at + 0x30 * s + 0x14, 0, 16);
}
/* nothing goes in: does anything still come out? */
static int filter_rings(const sj_voice* v, uint32_t at, uint32_t stages)
{
    for (uint32_t s = 0; s < stages; s++) {
        const uint8_t* const f = v->S + at + 0x30 * s;
        for (uint32_t m = 0; m < 4; m++) if (fabsf(gf(f + 0x14 + 4 * m)) > 1e-9f) return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* A soft limit                                                                                                        */
/* ------------------------------------------------------------------------------------------------------------------ */
/* states: 0 on, 4 how much louder first, 8, 0x10 numbers of the original's */
static int limit_setup(sj_voice* v, uint32_t module, const uint8_t* p, uint32_t at)
{
    if (!p) return 1;
    sj_range(v, module, 1, gf(p + 4), 0.0f, 32.0f);
    sj_range(v, module, 2, gf(p + 8), 0.0f, 1.0f);
    if (v->status & SJ_BAD) return 1;
    if (g32(p) & 2u) return sj_no(v->nj, SJ_NO_SETTING, module, g32(p));
    static const uint32_t numbers[8] = { 0x3F245A1Cu, 0xBF245A1Cu, 0x3F800000u, 0xBF800000u, 0x3FA5E82Du, 0x3FC00000u, 0xBFA5E82Du, 0x3FC00000u };
    memcpy(v->S + at, p, 12);
    for (uint32_t k = 0; k < 8; k++) p32(v->S + at + 0x10 + 4 * k, numbers[k]);
    return 1;
}
static void limit_sound(const uint8_t* s, float* x, uint32_t n)
{
    if (!(g32(s) & 1u)) return;
    const vn by = N_ALL(gf(s + 4)), knee = N_ALL(gf(s + 0x10)), up = N_ALL(gf(s + 0x20)), down = N_ALL(-gf(s + 0x20)), one = N_ALL(1.0f), more = N_ALL(1.5f), sign = N_ALL(-0.0f);
    for (uint32_t i = 0; i < n; i += N) {
        const vn v = N_MUL(N_LOAD(x + i), by), y = N_MUL(v, N_MUL(n_mad(v, up, more, 0), n_mad(v, down, more, 0)));
#if WIDE
        const vn size = _mm256_andnot_ps(sign, v), full = _mm256_or_ps(_mm256_and_ps(sign, v), one);
#else
        const vn size = _mm_andnot_ps(sign, v), full = _mm_or_ps(_mm_and_ps(sign, v), one);
#endif
        N_STORE(x + i, PICK(y, full, PAST(size, knee)));
    }
}

#endif
