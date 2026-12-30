/* sound_reverb.h -- the reverb, a plugin of jobmod_542edebc6499.c as a whole job, and the loops it shares with that module's
 * functions inside the translated job.
 *
 * THE SOUND'S WAY
 * One channel comes in at 48 kHz and is brought down to 24 kHz. A delay line gives four early echoes (one of them is fed back),
 * a low pass follows. 16 more lines of 139 to 1097 samples, each read at a place that wanders by a sample or two, go through a
 * low pass and are all mixed with each other; that and the early echoes go back into the lines, and four of the mixed channels
 * are the late part. Early and late together go up to 48 kHz again, through a high and a low pass, and then to up to three busses
 * (a sum of the four channels) and, through one more filter, to the loudspeakers by angle.
 *
 * THE LINES lie in the voice's work area, as rings of floats or of 16-bit numbers. A call reads each a bit behind the place where it
 * writes. They are read where they lie and the new samples are written once, at the end of the job. The SPU fetched and stored
 * each with DMA and had two buffers for all 16.
 *
 * NOT DONE ANY MORE
 * 17 lines in and out by DMA, frames of 16 channels put together and taken apart in passes of their own, a pass for each of: mix,
 * early part added, late part turned, gain. Those are one loop now. Lines, filters and the way up are left out while all is silent.
 *
 * WHAT MAY DIFFER
 * Whole numbers, places in the lines, delays and gains are the original's. A sample is within SOUND_LIMIT (sound_job.h), in a line
 * of 16-bit numbers by one in the last place. The echoes die away, so a difference does not grow. The exception is the high pass on
 * the way out: the lower its corner, the more it enlarges the rounding of its own last bits, in the original as well. White noise of
 * full scale, exact maths against floats: 3e-5 off at 200 Hz, 1e-4 at 60 Hz, 7e-4 at 20 Hz, 2e-2 at 2 Hz, and two float versions are about
 * as far from each other. It is a drift below the corner that nobody hears. Below 30 Hz the check leaves out what comes after that filter.
 *
 * The original can stop here: it gives the lines' buffers back in the wrong order, writes over the size of one that is still in use, and
 * finds at the end that not all has been given back. That needs four echoes of certain lengths. This code has no such buffers and goes on.
 *
 * NOT HERE (the translated job runs): an output rate other than 48 kHz, an input of more than one channel, a work area too small for the
 * lines, a delay that runs away by more than four calls' samples.
 */
#ifndef NATIVES_SPU_SOUND_REVERB_H
#define NATIVES_SPU_SOUND_REVERB_H

#include "sound_parts.h"

/* ------------------------------------------------------------------------------------------------------------------ */
/* Loops for both ways: be as in sound_mix.h                                                                           */
/* ------------------------------------------------------------------------------------------------------------------ */
/* n samples (a multiple of 8) from in, without interpolation: out[i] = in[whole part of place + i * step]. The step is so close to 1
 * that eight samples nearly always lie side by side. -> what is left of the place after the last one */
INLINE float delay_run(const uint8_t* in, uint8_t* out, uint32_t n, float step, float place)
{
    const vf end = F_MAD(_mm_set_ss(step), _mm_cvtsi32_ss(_mm_setzero_ps(), (int)n), _mm_set_ss(place));
    const vf ahead = _mm_mul_ps(_mm_set1_ps(step), _mm_set1_ps(8.0f));
    const vi row = _mm_setr_epi32(0, 1, 2, 3);
    vf at0 = F_MAD(_mm_set1_ps(step), _mm_setr_ps(0.0f, 1.0f, 2.0f, 3.0f), _mm_set1_ps(place));
    vf at4 = F_MAD(_mm_set1_ps(step), _mm_setr_ps(4.0f, 5.0f, 6.0f, 7.0f), _mm_set1_ps(place));
    for (uint32_t i = 0; i < n; i += 8, out += 32) {
        const vi a = _mm_cvttps_epi32(at0), b = _mm_cvttps_epi32(at4);
        const uint32_t first = (uint32_t)_mm_cvtsi128_si32(a);
        const vi off = _mm_or_si128(_mm_xor_si128(a, _mm_add_epi32(_mm_set1_epi32((int)first), row)),
                                    _mm_xor_si128(b, _mm_add_epi32(_mm_set1_epi32((int)first + 4), row)));
        if (LIKELY(_mm_testz_si128(off, off))) {
            memcpy(out, in + 4 * first, 32);
        } else {
            uint32_t k[8] ALIGNED;
            _mm_store_si128((vi*)(void*)k, a);
            _mm_store_si128((vi*)(void*)(k + 4), b);
            for (uint32_t j = 0; j < 8; j++) memcpy(out + 4 * j, in + 4 * k[j], 4);
        }
        at0 = _mm_add_ps(at0, ahead);
        at4 = _mm_add_ps(at4, ahead);
    }
    return _mm_cvtss_f32(_mm_add_ss(_mm_sub_ss(end, _mm_cvtsi32_ss(_mm_setzero_ps(), _mm_cvttss_si32(end))), _mm_setzero_ps()));
}

/* n frames (a multiple of 8) of four channels added up to one: out += (x0 g0 + x2 g2) + (x1 g1 + x3 g3), the gains grow by d from
 * frame to frame -> the gains after the last frame */
INLINE vf frames_sum(const uint8_t* x, uint8_t* y, uint32_t n, vf g, vf d, int be)
{
    vf first[8];
    first[0] = g;
    first[1] = _mm_add_ps(g, d);
    for (int k = 2; k < 8; k++) first[k] = F_MAD(_mm_set1_ps((float)k), d, g);
    const vf more = _mm_mul_ps(_mm_set1_ps(8.0f), d);
#if WIDE
    /* frames k and k + 4 in one register */
    const vn step = _mm256_set_m128(more, more);
    vn gain[4];
    for (int k = 0; k < 4; k++) gain[k] = _mm256_set_m128(first[k + 4], first[k]);
    for (uint32_t i = 0; i < n; i += 8, x += 128, y += 32) {
        vn v[4];
        for (uint32_t k = 0; k < 4; k++) {
            const vn both = _mm256_insertf128_ps(_mm256_castps128_ps256(_mm_loadu_ps((const float*)(const void*)(x + 16 * k))), _mm_loadu_ps((const float*)(const void*)(x + 16 * k + 64)), 1);
            v[k] = N_MUL(be ? N_SWAP(both) : both, gain[k]);
            gain[k] = N_ADD(gain[k], step);
        }
        const vn a = N_ADD(N_SHUF(v[0], v[1], 0x44), N_SHUF(v[0], v[1], 0xEE)), b = N_ADD(N_SHUF(v[2], v[3], 0x44), N_SHUF(v[2], v[3], 0xEE));
        n_put(y, N_ADD(n_get(y, be), N_HADD(a, b)), be);
    }
#else
    vf gain[8];
    for (int k = 0; k < 8; k++) gain[k] = first[k];
    for (uint32_t i = 0; i < n; i += 8, x += 128, y += 32) {
        vf v[8];
        for (uint32_t k = 0; k < 8; k++) {
            v[k] = _mm_mul_ps(q_get(x + 16 * k, be), gain[k]);
            gain[k] = _mm_add_ps(gain[k], more);
        }
        for (uint32_t k = 0; k < 8; k += 4) {
            const vf a = _mm_add_ps(_mm_movelh_ps(v[k], v[k + 1]), _mm_movehl_ps(v[k + 1], v[k]));
            const vf b = _mm_add_ps(_mm_movelh_ps(v[k + 2], v[k + 3]), _mm_movehl_ps(v[k + 3], v[k + 2]));
            q_put(y + 4 * k, _mm_add_ps(q_get(y + 4 * k, be), _mm_hadd_ps(a, b)), be);
        }
    }
#endif
    /* the original has gone one round further, and one step back */
    return _mm_add_ps(_mm_sub_ps(_mm_add_ps(N_LOW(gain[0]), more), more), _mm_setzero_ps());
}

/* The 16 numbers of a frame, four in each v, times the Hadamard matrix of 16 x 16, times by. Four rounds of sums and differences of
 * neighbours, every round sorts the sums to one side. */
INLINE void mix_16(vn v[4], vn by)
{
#define EVEN(p, q) N_SHUF(p, q, 0x88)
#define ODD(p, q)  N_SHUF(p, q, 0xDD)
    const vn a = v[0], b = v[1], d = v[2], e = v[3];
    const vn ab0 = EVEN(a, b), ab1 = ODD(a, b), de0 = EVEN(d, e), de1 = ODD(d, e);
    const vn s0 = N_ADD(ab0, ab1), s1 = N_ADD(de0, de1), t0 = N_SUB(ab0, ab1), t1 = N_SUB(de0, de1);
    const vn s2 = EVEN(s0, s1), s3 = ODD(s0, s1), t2 = EVEN(t0, t1), t3 = ODD(t0, t1);
    const vn u0 = N_ADD(s2, s3), u1 = N_ADD(t2, t3), w0 = N_SUB(s2, s3), w1 = N_SUB(t2, t3);
    const vn u2 = EVEN(u0, u1), u3 = ODD(u0, u1), w2 = EVEN(w0, w1), w3 = ODD(w0, w1);
    const vn p0 = N_ADD(u2, u3), p1 = N_ADD(w2, w3), q0 = N_SUB(u2, u3), q1 = N_SUB(w2, w3);
    const vn p2 = EVEN(p0, p1), p3 = ODD(p0, p1), q2 = EVEN(q0, q1), q3 = ODD(q0, q1);
#undef EVEN
#undef ODD
    v[0] = N_MUL(N_ADD(p2, p3), by);
    v[2] = N_MUL(N_SUB(p2, p3), by);
    v[1] = N_MUL(N_ADD(q2, q3), by);
    v[3] = N_MUL(N_SUB(q2, q3), by);
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The states                                                                                                          */
/* ------------------------------------------------------------------------------------------------------------------ */
enum {
    RV_RATE = 24000, RV_FRAMES = SJ_FRAMES / 2, RV_LATE = 16, RV_LINES = RV_LATE + 1,
    /* in the module's image */
    T_QUAD = 17 /* the loudspeakers' record for four channels */, T_FACTORS = 0x1D7C0, T_DELAYS = 0x1C390, T_ECHOES = 0x1C4A0,
    F_SMOOTH = 0x13480, F_WHOLE = 0x13800,          /* how a line is read: the original keeps the function's address */
    /* in the voice's states */
    V_DOWN = 0, V_UP = 0x20,                        /* { step, place }, 0x10: the last four samples of each channel */
    V_EARLY = 0x70,                                 /* { ?, q, corner now, 2 }, { the corner it goes to } */
    V_MIX = 0x90, V_ECHO = 0xA0, V_EARLY_FILTER = 0x1F0,
    V_EARLY_GAIN = 0x2B0, V_EARLY_STEP = 0x2D0,     /* four each */
    V_DAMP = 0x2E0,                                 /* { mean delay, corner now, second corner now, corner it goes to }, { second } */
    V_SWING_AT = 0x300,                             /* where the four slow waves lie, from here */
    V_NET = 0x310,                                  /* { 16, 4, flags, room }, { -, -, output now, to }, { decay now, to }, { spread now, to, 1, 1 } */
    V_LATE = 0x350, V_SWING = 0xC50, V_DAMP_FILTER = 0xE50, V_CORNER_FILTER = 0x1150,
    V_LATE_GAIN = 0x12D0, V_LATE_STEP = 0x12F0,
    V_KIND = 0x1314, V_FRAMES = 0x1318, V_PER_FRAME = 0x131C, V_PER_RATE = 0x1320, V_CORNER = 0x1328, V_CORNER_TO = 0x1330,
    V_SEND = 0x1340, V_OUT_FILTER = 0x1370, V_OUT = 0x1430,
    /* a filter for four channels: the numbers of sound_parts.h, 16 bytes apart */
    RV_FILTER = 0xC0, RV_NEXT = 0x10, RV_KIND = 0x90,
    /* a line: { start, end, samples, bytes }, { where to write, samples written, taps, samples needed before the first }, { least delay,
     * most, seconds, how fast a delay goes to its target }, { least and most samples for one, taps in use, flags }, { fed back, its step, 1, 0 } */
    L_WRITE = 0x10, L_LEAST = 0x20, L_RATIO = 0x30, L_USED = 0x38, L_FLAGS = 0x3C, L_BACK = 0x40, L_TAP = 0x50, L_LATE = L_TAP + 0x40,
    LF_SMOOTH = 2, LF_FLOATS = 4, LF_CURVE = 8, LF_SAMPLES = 16, LF_READ = 32, LF_FULL = 64,
    /* a tap: delay now, after this call, target, how it is read, -, -, 0x18 number, 0x1C flags; 0x20 the same once more: where it was before a jump */
    TF_VALID = 1, TF_IN = 2, TF_OUT = 4, TF_JUMP = 8, TF_OLD = 16
};

/* what a call reads for a tap: floats, those needed before the first one first. at NULL = the line is not full yet, nothing but silence */
typedef struct rv_read { const float* at; float step, place; } rv_read;
typedef struct rv_fresh { uint32_t ea, start, bytes, first; int floats; uint8_t samples[4 * RV_FRAMES]; } rv_fresh;
typedef struct reverb {
    uint32_t n;                                     /* samples a call at 24 kHz */
    float per;                                      /* 1 / n */
    rv_read echo[4][2], late[RV_LATE][2];           /* a tap and where it was before a jump */
    uint32_t n_fresh, used;
    rv_fresh fresh[RV_LINES];
    float room[40 * (RV_FRAMES + 32)] ALIGNED;
} reverb;
enum { RV_ROOM = 40 * (RV_FRAMES + 32) };

/* ------------------------------------------------------------------------------------------------------------------ */
/* Delay lines                                                                                                         */
/* ------------------------------------------------------------------------------------------------------------------ */
static float whole_up(float x) { const float w = (float)_mm_cvttss_si32(_mm_set_ss(x)); return x > w ? w + 1.0f : w; }      /* |x| < 2^23 */

/* a new line, its ring at room[*used] of the voice's work area -> 0 = no room */
static int line_open(sj_voice* v, uint8_t* l, uint32_t n, float per_rate, float most, float sharp, float smoothing, uint32_t taps, uint32_t back, uint32_t flags, float c, uint32_t* used)
{
    const float delay = flags & LF_SAMPLES ? most : most * (float)RV_RATE;
    if (!(delay >= 0.0f && delay < 8388608.0f)) return sj_no(v->nj, SJ_NO_SETTING, m_word(delay), flags);
    uint32_t samples = (uint32_t)whole_up(delay);
    if (samples > 100000) samples = 100000;
    if (samples < n) samples = n;
    samples = (samples + (flags & LF_SMOOTH ? 34 : 31)) & ~31u;
    const uint32_t bytes = samples * (flags & LF_FLOATS ? 4 : 2), room = (bytes + 127) & ~127u, start = g32(v->par + 8) + *used;
    if (!g32(v->par + 8) || room > g32(v->state + 0x1C) - *used || delay > (float)samples) return sj_no(v->nj, SJ_NO_ROOM, room, g32(v->state + 0x1C));
    *used += room;
    p32(l, start); p32(l + 4, start + bytes); p32(l + 8, samples); p32(l + 12, bytes);
    p32(l + L_WRITE, start); p32(l + L_WRITE + 4, 0); p32(l + L_WRITE + 8, taps); p32(l + L_WRITE + 12, flags & LF_SMOOTH ? 3 : 0);
    pf(l + L_LEAST, (float)n); pf(l + L_LEAST + 4, delay); pf(l + L_LEAST + 8, delay * per_rate); pf(l + L_LEAST + 12, smoothing);
    float least = 1.0f - m_div(1.0f, sharp), top = sharp + 1.0f;
    if (least > 1.0f) least = 1.0f;
    if (0.0f > least) least = 0.0f;
    if (top > 4.0f) top = 4.0f;
    pf(l + L_RATIO, least); pf(l + L_RATIO + 4, top); p32(l + L_USED, 0); p32(l + L_FLAGS, (flags & 31) | (back << 23 & 0x7F800000u));
    pf(l + L_BACK + 8, 1.0f);
    for (uint32_t i = 0; i < taps; i++) {
        uint8_t* const t = l + L_TAP + 0x40 * i;
        p32(t + 0xC, flags & LF_SMOOTH ? F_SMOOTH : F_WHOLE);
        pf(t + 0x14, c);
        p32(t + 0x18, i);
    }
    return 1;
}

/* where a tap has to go: value in seconds, or samples if the line is told so. 0 turns it off. */
static void tap_set(uint8_t* l, uint32_t i, float value)
{
    uint8_t* const t = l + L_TAP + 0x40 * i;
    const float delay = g32(l + L_FLAGS) & LF_SAMPLES ? value : value * (float)RV_RATE, least = gf(l + L_LEAST), most = gf(l + L_LEAST + 4);
    const float to = least > delay ? least : delay > most ? most : delay;
    uint32_t flags = g32(t + 0x1C);
    if (delay == 0.0f && (flags & TF_VALID)) flags |= TF_OUT;
    else {
        if (delay != 0.0f && !(flags & TF_VALID)) { flags |= TF_VALID | TF_IN; pf(t, to); pf(t + 4, to); }
        pf(t + 8, to);
    }
    p32(t + 0x1C, flags);
    if (flags & TF_IN) p32(l + L_USED, g32(l + L_USED) | 1u << i);
}

/* is the line as line_open made it, and inside of the voice's work area? */
static int line_whole(const sj_voice* v, const uint8_t* l)
{
    const uint32_t size = g32(l + L_FLAGS) & LF_FLOATS ? 4 : 2, start = g32(l), ring = g32(l + 12), at = start - g32(v->par + 8), room = g32(v->state + 0x1C);
    return g32(l + 4) - start == ring && ring && ring == size * g32(l + 8) && g32(l + L_WRITE) - start < ring && at <= room && ring <= room - at;
}
/* count samples of a line as floats, the first one `back` behind the place where the line is written; NULL = not as it should be.
 * spare = 1: and the one after them, or 0 if it is not there: a recording has only the lines of 128 bytes that the original read */
static const float* line_load(sj_job* j, reverb* r, const uint8_t* l, uint32_t back, uint32_t count, uint32_t spare)
{
    const uint32_t size = g32(l + L_FLAGS) & LF_FLOATS ? 4 : 2, start = g32(l), end = g32(l + 4), ring = g32(l + 12), here = g32(l + L_WRITE);
    if (back > g32(l + 8) || count > g32(l + 8) || r->used + count + 24 > RV_ROOM) { sj_no(j->nj, SJ_NO_PLACE, back, count); return NULL; }
    uint32_t at = here - start >= back * size ? here - back * size : here + ring - back * size;
    float* const all = r->room + r->used, * to = all;
    r->used += (count + spare + 23) & ~7u;
    for (uint32_t left = count + spare; left;) {
        const uint32_t part = left < (end - at) / size ? left : (end - at) / size;
        const uint8_t* const from = j->nj->read(j->nj, at, part * size);
        if (!from && spare && part == left) { spare = 0; left--; continue; }
        if (!from) { sj_no(j->nj, SJ_NO_INPUT, at, part * size); return NULL; }
        uint32_t i = 0;
        if (size == 4) {
            for (; i + N <= part; i += N) N_STORE(to + i, N_GET(from + 4 * i));
            for (; i < part; i++) to[i] = gf(from + 4 * i);
        } else {
            const vi order = _mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14);
            const vf by = _mm_set1_ps(1.0f / 32768.0f);
            for (; i + 8 <= part; i += 8) {
                const vi x = _mm_shuffle_epi8(_mm_loadu_si128((const vi*)(const void*)(from + 2 * i)), order);
                _mm_storeu_ps(to + i, _mm_mul_ps(_mm_cvtepi32_ps(_mm_cvtepi16_epi32(x)), by));
                _mm_storeu_ps(to + i + 4, _mm_mul_ps(_mm_cvtepi32_ps(_mm_cvtepi16_epi32(_mm_srli_si128(x, 8))), by));
            }
            for (; i < part; i++) to[i] = (float)(int16_t)(from[2 * i] << 8 | from[2 * i + 1]) * (1.0f / 32768.0f);
        }
        to += part;
        left -= part;
        at = start;
    }
    memset(to, 0, 4 * 16);
    return all;
}

/* What tap t of a line needs in this call. Its delay goes to the target a bit at a time, which bends the pitch; if that would be too
 * much, it jumps, and the old place fades out while the new one fades in. */
static int tap_read(sj_job* j, reverb* r, const uint8_t* l, uint8_t* t, rv_read* to, int full, int first)
{
    uint32_t flags = g32(t + 0x1C);
    if (!(flags & TF_VALID)) return 1;
    const uint32_t extra = g32(l + L_WRITE + 12);
    const float n = (float)r->n, target = gf(t + 8), smoothing = gf(l + L_LEAST + 12);
    float now = gf(t), left = n;
    int jump = 0;
    if ((int32_t)g32(t + 0x18) <= 999) {
        const float ratio = ((now - target) + n) * r->per;
        jump = (gf(l + L_RATIO) > ratio || ratio > gf(l + L_RATIO + 4)) && !(flags & (TF_IN | TF_OUT));
    }
    if (jump) {
        uint8_t* const old = t + 0x20;
        memcpy(old, t, 0x20);
        pf(old + 8, now);
        p32(old + 0x18, g32(t + 0x18) + 1000);
        p32(old + 0x1C, TF_VALID | TF_OLD);
        if (!tap_read(j, r, l, old, to + 1, full, first)) return 0;
        now = target;
        pf(t, now);
        pf(t + 4, now);
        flags |= TF_JUMP;
        to->step = 1.0f;
    } else {
        const float next = m_mad(target, smoothing, now * (1.0f - smoothing));
        pf(t + 4, next);
        left = (now - next) + n;
        to->step = left * r->per;
    }
    if (first) flags |= TF_IN;
    p32(t + 0x1C, flags);
    if (!(now >= 0.0f && now < 8388608.0f && left >= 0.0f && left <= 4.0f * n)) return sj_no(j->nj, SJ_NO_PLACE, m_word(now), m_word(left));
    const float whole = whole_up(now);
    to->place = whole - now;
    to->at = NULL;
    if (!full) return 1;
    uint32_t count = (uint32_t)whole_up(left);
    if (count < r->n) count = r->n;                     /* a fade takes them one by one */
    count += extra;
    to->at = line_load(j, r, l, (uint32_t)whole + extra, count, count < g32(l + 8));
    return to->at != NULL;
}
/* all taps of a line; to[tap][2] */
static int line_read(sj_job* j, reverb* r, uint8_t* l, rv_read (*to)[2])
{
    const uint32_t flags = g32(l + L_FLAGS), taps = g32(l + L_WRITE + 8);
    const int full = g32(l + 8) <= g32(l + L_WRITE + 4), first = full && !(flags & LF_FULL);
    for (uint32_t i = 0; i < taps; i++) if (!tap_read(j, r, l, l + L_TAP + 0x40 * i, to[i], full, first)) return 0;
    p32(l + L_FLAGS, flags | LF_READ | (first ? LF_FULL : 0));
    return 1;
}

/* a volume from 1 down to 0, or with add from 0 up to 1 and added to out; a curve is two straight parts */
static void fade(float* out, const float* in, uint32_t n, float per, int add, int curve)
{
    const float half = m_bits(0x3F3504F3), flat = m_bits(0x3F15F61A) * per, steep = m_bits(0x3FB504F3) * per;
    const float from[2] = { add ? 0.0f : 1.0f, half }, step[2] = { !curve ? (add ? per : -per) : add ? steep : -flat, add ? flat : -steep };
    const uint32_t parts = curve ? 2 : 1, part = n / parts;
    for (uint32_t i = 0; i < parts; i++) {
        vf first[4];
        ramp(first, _mm_set1_ps(from[i]), _mm_set1_ps(step[i]));
        const vf more = _mm_set1_ps(step[i] * 16.0f);
        if (add) scale((uint8_t*)(out + part * i), (const uint8_t*)(in + part * i), part / 16, first, more, 1, 0);
        else     scale((uint8_t*)(out + part * i), (const uint8_t*)(in + part * i), part / 16, first, more, 0, 0);
    }
}
/* what a tap gives; in = what goes into the line, which stands for a tap that is off */
static void tap_sound(const sj_job* j, const reverb* r, const uint8_t* l, uint8_t* t, const rv_read* from, const float* in, float* out)
{
    static const float silence[RV_FRAMES + 4];
    const uint32_t flags = g32(t + 0x1C), n = r->n, extra = g32(l + L_WRITE + 12);
    const int curve = (g32(l + L_FLAGS) & LF_CURVE) != 0;
    if (!(flags & TF_VALID)) { memcpy(out, in, 4 * n); return; }
    const float* const plain = from->at ? from->at + extra - ((extra + 1) >> 1) : silence;
    if (flags & TF_JUMP)     { tap_sound(j, r, l, t + 0x20, from + 1, in, out); fade(out, plain, n, r->per, 1, curve); }
    else if (flags & TF_IN)  { fade(out, in, n, r->per, 0, curve); fade(out, plain, n, r->per, 1, curve); }
    else if (flags & TF_OLD) fade(out, plain, n, r->per, 0, curve);
    else if (flags & TF_OUT) { fade(out, plain, n, r->per, 0, curve); fade(out, in, n, r->per, 1, curve); }
    else {
        if (!from->at) memset(out, 0, 4 * n);
        else if (extra) resample_run((const uint8_t*)from->at, sj_table(j, T_FACTORS), (uint8_t*)out, n, from->step, from->place, 0);
        else delay_run((const uint8_t*)from->at, (uint8_t*)out, n, from->step, from->place);
        memcpy(t, t + 4, 4);
    }
}

/* the line's new samples (written in rv_close), and its taps after this call */
static void line_write(reverb* r, uint8_t* l, const float* x)
{
    rv_fresh* const f = &r->fresh[r->n_fresh++];
    const uint32_t end = g32(l + 4), n = r->n;
    f->floats = (g32(l + L_FLAGS) & LF_FLOATS) != 0;
    f->ea = g32(l + L_WRITE);
    f->start = g32(l);
    f->bytes = n * (f->floats ? 4 : 2);
    f->first = end - f->ea < f->bytes ? end - f->ea : f->bytes;
    if (f->floats) for (uint32_t i = 0; i < n; i += N) N_PUT(f->samples + 4 * i, N_LOAD(x + i));
    else {
        const vf top = _mm_set1_ps(m_bits(0x3F7FFFFF)), low = _mm_set1_ps(-1.0f), by = _mm_set1_ps(32768.0f);
        const vi order = _mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14);
#define WHOLE(at) _mm_cvttps_epi32(_mm_mul_ps(_mm_max_ps(_mm_min_ps(_mm_loadu_ps(at), top), low), by))
        for (uint32_t i = 0; i < n; i += 8) _mm_storeu_si128((vi*)(void*)(f->samples + 2 * i), _mm_shuffle_epi8(_mm_packs_epi32(WHOLE(x + i), WHOLE(x + i + 4)), order));
#undef WHOLE
    }
    const uint32_t next = f->ea + f->bytes;
    p32(l + L_WRITE, end > next ? next : next - g32(l + 12));
    p32(l + L_WRITE + 4, g32(l + L_WRITE + 4) + n);

    const uint32_t taps = g32(l + L_WRITE + 8);
    for (uint32_t i = 0; i < taps; i++) {
        uint8_t* const t = l + L_TAP + 0x40 * i;
        uint32_t flags = g32(t + 0x1C);
        if (flags & TF_VALID) {
            if (flags & TF_JUMP) p32(t + 0x3C, g32(t + 0x3C) & ~(uint32_t)(TF_IN | TF_JUMP));
            p32(t + 0x38, ~0u);
            flags &= flags & TF_OUT ? ~15u : ~(uint32_t)(TF_IN | TF_JUMP);
            p32(t + 0x1C, flags);
        }
        if (!(flags & TF_VALID)) p32(l + L_USED, g32(l + L_USED) & ~(1u << (g32(t + 0x18) & 31)));
    }
}
static void rv_close(sj_job* j)
{
    static const uint8_t halves[2 * RV_FRAMES] = { [0 ... 2 * RV_FRAMES - 1] = WWS_DC_HALF }, floats[4 * RV_FRAMES] = { [0 ... 4 * RV_FRAMES - 1] = WWS_DC_FLOAT };
    const reverb* const r = j->own;
    for (uint32_t i = 0; i < r->n_fresh; i++) {
        const rv_fresh* const f = &r->fresh[i];
        const uint8_t* const kind = f->floats ? floats : halves;
        j->nj->put(j->nj, f->ea, f->samples, f->first, kind);
        if (f->first < f->bytes) j->nj->put(j->nj, f->start, f->samples + f->first, f->bytes - f->first, kind);
    }
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Filters for four channels                                                                                           */
/* ------------------------------------------------------------------------------------------------------------------ */
/* the same filter for all four */
static void quad_design(const sj_voice* v, uint8_t* f, uint32_t kind, float gain, float hertz, float q, float per_rate)
{
    uint8_t set[20];
    if (v->status & SJ_BAD) return;
    filter_design(set, kind, gain, hertz, q, per_rate);
    for (uint32_t m = 0; m < 5; m++) for (uint32_t k = 0; k < 4; k++) memcpy(f + RV_NEXT * m + 4 * k, set + 4 * m, 4);
    for (uint32_t k = 0; k < 4; k++) p32(f + RV_KIND + 4 * k, kind);
}
INLINE int quad_all_zero(const uint8_t* p, uint32_t quads)
{
    vi any = _mm_setzero_si128();
    for (uint32_t k = 0; k < quads; k++) any = _mm_or_si128(any, _mm_loadu_si128((const vi*)(const void*)(p + 16 * k)));
    return _mm_testz_si128(any, any);
}
/* does nothing but silence come out of silence? */
INLINE int quad_rests(const uint8_t* f) { return quad_all_zero(f + RV_KIND, 1) || quad_all_zero(f + 5 * RV_NEXT, 4); }
static void quad_sound(uint8_t* f, vf* x, uint32_t n)
{
    if (quad_all_zero(f + RV_KIND, 1)) return;
    const vf sign = _mm_set1_ps(-0.0f);
    vf k[5], h[4];
    for (uint32_t m = 0; m < 5; m++) k[m] = f_get(f + RV_NEXT * m);
    k[0] = _mm_xor_ps(k[0], sign);
    k[1] = _mm_xor_ps(k[1], sign);
    for (uint32_t m = 0; m < 4; m++) h[m] = f_get(f + RV_NEXT * (5 + m));
    filter_run(k, h, (const uint8_t*)x, 16, n, x, NULL, 0);
    for (uint32_t m = 0; m < 4; m++) f_put(f + RV_NEXT * (5 + m), h[m]);
}
/* a number that goes a hundredth of the way in each call */
INLINE float nearer(float now, float to) { return m_mad(to, m_bits(0x3C23D70A), now * m_bits(0x3F7D70A3)); }

/* ------------------------------------------------------------------------------------------------------------------ */
/* What the game has changed                                                                                           */
/* ------------------------------------------------------------------------------------------------------------------ */
/* The lines and all that is there from the start on */
static int rv_open(sj_job* j, sj_voice* v, reverb* r)
{
    uint8_t* const s = v->S;
    const uint8_t* const p = sj_changed(v, 0x11CAF, 0);
    if (!p) return 1;
    sj_range(v, 0x11CAF, 0, gf(p), 0.0f, 10.0f);
    if (v->status & SJ_BAD) return 1;
    const float ratio = j->per_rate * (float)RV_RATE, one = m_div(1.0f, ratio), per_rate = m_div(1.0f, (float)RV_RATE);
    p32(s + V_FRAMES, r->n);
    pf(s + V_PER_FRAME, one * j->per_frame);
    pf(s + V_PER_RATE, one * j->per_rate);
    uint32_t used = 0;
    const int echo = !g32(s + V_ECHO), late = !g32(s + V_SWING_AT);
    if (echo != late || (echo && !(v->flags & SJ_START))) return sj_no(v->nj, SJ_NO_ROOM, (uint32_t)echo, (uint32_t)late);
    if (echo) {
        if (!line_open(v, s + V_ECHO, r->n, per_rate, gf(p), m_bits(0x3C23D70A), m_bits(0x3CA3D70A), 4, 8, g32(p + 4), 1.0f, &used)) return 0;
        pf(s + V_MIX, 0.25f); pf(s + V_MIX + 8, 0.25f); p32(s + V_MIX + 12, 15);
        pf(s + V_EARLY, m_bits(0x3EA8F5C2)); pf(s + V_EARLY + 4, m_bits(0x3F28F5C2)); pf(s + V_EARLY + 8, RV_RATE / 2 - 2); pf(s + V_EARLY + 12, 2.0f);
        pf(s + V_EARLY + 16, RV_RATE / 2);

        /* 16 lines of different lengths; four slow waves move the places where they are read, each by 2.5 samples at the most */
        const uint8_t* const delays = sj_table(j, T_DELAYS);
        static const uint32_t by_line[4] = { 0, 0x3DCCCCCC, 0x3E4CCCCC, 0x3E999999 };
        const float swing = 2.5f;
        float sum = 0.0f, hertz[4];
        for (uint32_t k = 0; k < 4; k++) hertz[k] = m_bits(by_line[k]) + 1.0f;
        p32(s + V_NET, RV_LATE); p32(s + V_NET + 4, 4); p32(s + V_NET + 8, (g32(p + 8) & 31u) | 0x80000000u); p32(s + V_NET + 12, 4 * r->n * 32);
        for (uint32_t k = 0; k < 2; k++) { pf(s + V_NET + 0x18 + 4 * k, 1.0f); pf(s + V_NET + 0x20 + 4 * k, 1.0f); pf(s + V_NET + 0x38 + 4 * k, 1.0f); }
        for (uint32_t i = 0; i < RV_LATE; i++) {
            const float most = gf(delays + 4 * i) + swing;
            uint8_t* const l = s + V_LATE + L_LATE * i;
            if (!line_open(v, l, r->n, per_rate, most, 1.0f, 1.0f, 1, 1, g32(p + 8) & 31u, 0.0f, &used)) return 0;
            tap_set(l, 0, most);
        }
        for (uint32_t i = 0; i < 4; i++) {
            uint8_t* const w = s + V_SWING + 0x80 * i;
            const float highest = (float)RV_RATE * (r->per * 0.5f), by_sample = (float)r->n * (per_rate * m_bits(0x40C90FDB));
            sum = (gf(delays + 16 * i + 8) + gf(delays + 16 * i + 12)) + (sum + (gf(delays + 16 * i) + gf(delays + 16 * i + 4)));
            for (uint32_t k = 0; k < 4; k++) {
                const float to = gf(delays + 16 * i + 4 * k) + swing, half = (to - (gf(delays + 16 * i + 4 * k) - swing)) * 0.5f;
                float f = hertz[k] > highest ? highest : hertz[k], sine, cosine;
                if (!(f > m_bits(0x32A501AB))) f = m_bits(0x32A501AB);
                const float a = by_sample * f, phase = (float)(90 * k) * m_bits(0x3C8EFA33);
                m_sin_cos(a, &sine, &cosine);
                pf(w + 4 * k, cosine * 2.0f);
                m_sin_cos(phase, &sine, &cosine);
                pf(w + 0x10 + 4 * k, sine);
                m_sin_cos(phase - a, &sine, &cosine);
                pf(w + 0x20 + 4 * k, sine);
                pf(w + 0x30 + 4 * k, half);
                pf(w + 0x40 + 4 * k, to - half);
                hertz[k] = hertz[k] + m_bits(0x3ECCCCCC);
            }
        }
        pf(s + V_DAMP, sum * 0.0625f); pf(s + V_DAMP + 4, RV_RATE / 2 - 2); pf(s + V_DAMP + 8, 2.0f); pf(s + V_DAMP + 12, RV_RATE / 2);
        p32(s + V_DAMP + 16, 0);
        p32(s + V_SWING_AT, V_SWING - V_SWING_AT);
    }
    pf(s + V_DOWN, 2.0f);
    pf(s + V_UP, 0.5f);
    for (uint32_t k = 0; k < 8; k++) pf(s + V_LATE_GAIN + 4 * k, 1.0f);         /* the gains and what they go to */
    pf(s + V_CORNER_TO, j->rate * 0.5f); p32(s + V_CORNER_TO + 4, 0);
    pf(s + V_CORNER, j->rate * 0.5f - 2.0f); pf(s + V_CORNER + 4, 2.0f);
    return 1;
}

INLINE float unit(float x) { x = x > 1.0f ? 1.0f : x; return 0.0f > x ? 0.0f : x; }
/* 10^x as the original has it */
static float ten_to(float x)
{
    const float y = x * m_bits(0x40549A78);
    return -126.0f > y ? 0.0f : y > 129.0f ? m_bits(0x7F7FFFFF) : m_power_of_2(y);
}
/* how it sounds: 0 a kind, 1 how much, 2 before the first echo, 3 how long the echoes last, 4 early part, 5 fed back, 6 its corner, 7 seconds
 * until it is 60 dB down, 8 late part, 9 the late part's corner, 10 spread, 11 and 12 the output's corners */
static void rv_sound_of(sj_voice* v, const uint8_t* echoes)
{
    uint8_t* const s = v->S, * const echo = s + V_ECHO, * const net = s + V_NET;
    const uint8_t* const p = sj_changed(v, 0x1018881, 0xC);
    if (!p) return;
    sj_whole(v, 0x1018881, 0, p, 0, 1);
    float q[13];
    for (uint32_t k = 1; k < 13; k++) { q[k] = gf(p + 4 * k); sj_range(v, 0x1018881, k, q[k], 0.0f, k == 7 ? 10.0f : 1.0f); }
    if (v->status & SJ_BAD) return;
    memcpy(s + V_KIND, p, 4);
    /* what does not fit into the line is cut off, the time before the first echo first */
    float before = q[2], lasts = q[3];
    const float over = (before + lasts) - gf(echo + L_LEAST + 8);
    if (over > 0.0f) {
        const float less = before > over ? over : before, rest = over - less;
        if (rest > 0.0f) lasts = lasts - (lasts > rest ? rest : lasts);
        before = before - less;
    }
    for (uint32_t i = 0; i < 4; i++) tap_set(echo, i, m_mad(lasts, gf(echoes + 4 * i), before));
    const float per_frame = gf(s + V_PER_FRAME);
    pf(echo + L_BACK + 4, per_frame * (q[5] - gf(echo + L_BACK)));
    static const uint32_t sides[4] = { 0x3F6B851E, 0xBF1EB851, 0xBF1EB851, 0x3F6B851E };
    const float early = q[4] * q[1];
    for (uint32_t k = 0; k < 4; k++) pf(s + V_EARLY_STEP + 4 * k, m_mls(early, m_bits(sides[k]), gf(s + V_EARLY_GAIN + 4 * k)) * per_frame);
    pf(s + V_EARLY + 16, q[6] * (q[6] * 20000.0f));
    float decay = 1.0f;
    if (10.0f > q[7]) {
        decay = 0.0f;
        if (q[7] > 0.0f) {
            decay = ten_to(m_div(gf(s + V_PER_RATE) * (gf(s + V_DAMP) * -3.0f), q[7]));
            if (decay > 1.0f) decay = 1.0f;
        }
    }
    pf(net + 0x24, decay);
    pf(net + 0x1C, unit(q[8] * q[1]));
    pf(s + V_DAMP + 12, q[9] * (q[9] * 20000.0f));
    pf(net + 0x34, unit(q[10]));
    pf(s + V_CORNER_TO, q[11] * 20000.0f);
    pf(s + V_CORNER_TO + 4, q[12] * 20000.0f);
}

/* what moves in every call: the slow waves, the corners of the filters. Reads the lines. */
static int rv_step(sj_job* j, sj_voice* v, reverb* r)
{
    uint8_t* const s = v->S, * const early = s + V_EARLY, * const damp = s + V_DAMP;
    const float per_rate = m_div(1.0f, (float)RV_RATE);
    if (!line_read(j, r, s + V_ECHO, r->echo)) return 0;
    float a = gf(early + 8), b;
    if (fabsf(a - gf(early + 16)) > 1.0f) {
        pf(early + 8, nearer(a, gf(early + 16)));
        quad_design(v, s + V_EARLY_FILTER, 1, 1.0f, a, gf(early), per_rate);
    }
    for (uint32_t i = 0; i < 4; i++) {
        uint8_t* const w = s + V_SWING + 0x80 * i;
        const vf was = f_get(w + 0x10), one = _mm_set1_ps(1.0f);
        const vf y = _mm_max_ps(_mm_min_ps(F_MAD(f_get(w), was, _mm_sub_ps(_mm_setzero_ps(), f_get(w + 0x20))), one), _mm_set1_ps(-1.0f));
        f_put(w + 0x20, was);
        f_put(w + 0x10, y);
        float delay[4];
        _mm_storeu_ps(delay, F_MAD(f_get(w + 0x30), y, f_get(w + 0x40)));
        for (uint32_t k = 0; k < 4; k++) tap_set(s + V_LATE + L_LATE * (4 * i + k), 0, delay[k]);
    }
    for (uint32_t i = 0; i < RV_LATE; i++) if (!line_read(j, r, s + V_LATE + L_LATE * i, &r->late[i])) return 0;
    a = gf(damp + 4); b = gf(damp + 8);
    if (fabsf(b - gf(damp + 16)) > 1.0f || fabsf(a - gf(damp + 12)) > 1.0f) {
        pf(damp + 4, nearer(a, gf(damp + 12)));
        pf(damp + 8, nearer(b, gf(damp + 16)));
        for (uint32_t i = 0; i < 4; i++) quad_design(v, s + V_DAMP_FILTER + RV_FILTER * i, 1, 1.0f, a, m_bits(0x3EA8F5C2), per_rate);
    }
    a = gf(s + V_CORNER); b = gf(s + V_CORNER + 4);
    if (fabsf(a - gf(s + V_CORNER_TO)) > 1.0f || fabsf(b - gf(s + V_CORNER_TO + 4)) > 1.0f) {
        pf(s + V_CORNER, nearer(a, gf(s + V_CORNER_TO)));
        pf(s + V_CORNER + 4, nearer(b, gf(s + V_CORNER_TO + 4)));
        quad_design(v, s + V_CORNER_FILTER, 1, 1.0f, a, 0.5f, j->per_rate);
        quad_design(v, s + V_CORNER_FILTER + RV_FILTER, 2, 1.0f, b, 0.5f, j->per_rate);
    }
    return 1;
}

/* the four channels added up for another buss: { gain, step, what the gain is multiplied with, which channels } */
static int send_setup(const sj_job* j, sj_voice* v, uint32_t k, uint32_t channels)
{
    uint8_t* const s = v->S + V_SEND + 16 * k;
    const uint8_t* p = sj_changed(v, 0x201D1D3, 0x40);
    if (p) {
        const uint32_t how = sj_whole(v, 0x201D1D3, 0, p, 0, 2), mask = g32(p + 4) & channels;
        if (!(v->status & SJ_BAD)) {
            const int more = how && !(g32(p + 4) >> 31) && __builtin_popcount(mask & 255u) > 1;
            const float near = m_near_root(4.0f);
            pf(s + 8, !more ? 1.0f : how == 2 ? m_mad(m_nms(4.0f, near * near, 1.0f), near * 0.5f, near) : m_div(1.0f, 4.0f));
            p32(s + 12, mask | (g32(p + 4) & 0x80000000u));
        }
    }
    if (!g32(s + 12)) return sj_no(v->nj, SJ_NO_SETTING, 0x201D1D3, k);
    if ((v->flags & (SJ_PAUSE | SJ_STOP)) || (v->status & SJ_BAD)) { pf(s + 4, j->per_frame * -gf(s)); return 1; }
    p32(s + 4, 0);
    p = sj_changed(v, 0x3015949 + (k << 24), 0x48 + 4 * k);
    if (!p) return 1;
    sj_range(v, 0x3015949 + (k << 24), 0, gf(p), -1.0f, 1.0f);
    if (v->status & SJ_BAD) return 1;
    const float to = gf(p) * gf(s + 8);
    if (v->flags & SJ_START) pf(s, to);
    else pf(s + 4, (to - gf(s)) * j->per_frame);
    return 1;
}

/* the four channels to the loudspeakers: each stands for a quarter of the circle that the game places, turns and narrows.
 * states: bytes 0 channels, 2 those that are placed, 3 most of them, 5 most low ones, 6 and 7 the same for the output; 8 which, 0xC how; 0x10 the low
 * channel's own gain and step, 0x18 1 / 4, 0x1C 1 / sqrt(loudspeakers); 0x20 for each eight gains, eight steps */
static int circle_setup(const sj_job* j, sj_voice* v, uint32_t channels)
{
    uint8_t* const s = v->S + V_OUT;
    const sj_port* const to = &v->port[1];
    const uint8_t* p = sj_changed(v, 0x701C7ED, 0x64);
    if (p) {
        const uint32_t most = sj_whole(v, 0x701C7ED, 0, p, 1, 7), low = sj_whole(v, 0x701C7ED, 1, p, 0, 1);
        if (!(v->status & SJ_BAD)) { s[3] = (uint8_t)most; s[5] = (uint8_t)low; p32(s + 12, g32(p + 8) | 0x80000000u); }
    }
    const uint32_t how = g32(s + 12);
    if (!(how >> 31)) return sj_no(v->nj, SJ_NO_SETTING, 0x701C7ED, how);
    if (s[0] != 4) {
        if (s[3] < 4) return sj_no(v->nj, SJ_NO_SETTING, 0x701C7ED, s[3]);
        p32(s + 8, channels);
        pf(s + 0x18, m_div(1.0f, 4.0f));
        s[2] = s[0] = 4;
    }
    if (s[6] != to->channels) {
        const float n = (float)to->n, near = m_near_root(n);
        pf(s + 0x1C, m_mad(m_nms(n, near * near, 1.0f), near * 0.5f, near));
        s[7] = (uint8_t)to->n;
        s[6] = (uint8_t)to->channels;
    }
    if ((v->flags & (SJ_PAUSE | SJ_STOP)) || (v->status & SJ_BAD)) {
        for (uint32_t i = 0; i < 4; i++) for (uint32_t k = 0; k < 8; k++) pf(s + 0x40 + 0x40 * i + 4 * k, -gf(s + 0x20 + 0x40 * i + 4 * k) * j->per_frame);
        pf(s + 0x14, -gf(s + 0x10) * j->per_frame);
        return 1;
    }
    for (uint32_t i = 0; i < 4; i++) {
        uint8_t* const g = s + 0x20 + 0x40 * i;
        for (uint32_t k = 0; k < 8; k++) if (m_bits(0x358637BD) > fabsf(gf(g + 4 * k))) p32(g + 4 * k, 0);
        memset(g + 0x20, 0, 0x20);
    }
    if (m_bits(0x358637BD) > fabsf(gf(s + 0x10))) p32(s + 0x10, 0);
    p32(s + 0x14, 0);
    p = sj_changed(v, 0x8013992, 0x70);
    if (!p) return 1;
    sj_range(v, 0x8013992, 2, gf(p + 8), 0.0f, 1.0f);
    sj_range(v, 0x8013992, 3, gf(p + 12), 0.0f, 1.0f);
    if (v->status & SJ_BAD) return 1;
    const float gain = gf(p + 8), share = gf(s + 0x18), low = (how & PAN_GAIN_LOW ? gf(p + 12) * gain : gf(p + 12)) * share;
    const float part = share * m_bits(0x40C90FDB), round = m_bits(0x40C90FDB), by = gf(p + 4) * m_bits(0x3E22F982);
    float at = part * 0.5f, g[4][8];
    for (uint32_t i = 0; i < 4; i++, at = at + part) {
        float angle = m_mad(at > m_bits(0x40490FD9) ? at - round : at, by, gf(p));
        if (!(round > angle)) angle = angle - round;
        if (0.0f > angle) angle = angle + round;
        if (!pan_gains(j, to, how & ~(uint32_t)PAN_LEVEL, angle, 0.0f, gain, low, g[i])) return 0;
    }
    if (how & PAN_LEVEL) for (uint32_t i = 0; i < 4; i++) for (uint32_t k = 0; k < 8; k++) g[i][k] *= share;
    else if (how & 0x80u)
        for (uint32_t k = 0; k < 8; k++) {
            const float sum = ((fabsf(g[0][k]) + fabsf(g[1][k])) + fabsf(g[2][k])) + fabsf(g[3][k]);
            if (sum > 1.0f) for (uint32_t i = 0; i < 4; i++) g[i][k] *= m_div(1.0f, sum);
        }
    for (uint32_t i = 0; i < 4; i++)
        for (uint32_t k = 0; k < 8; k++) {
            uint8_t* const x = s + 0x20 + 0x40 * i + 4 * k;
            if (v->flags & SJ_START) pf(x, g[i][k]);
            else pf(x + 0x20, (g[i][k] - gf(x)) * j->per_frame);
        }
    if (v->flags & SJ_START) p32(s + 0x10, 0);
    else pf(s + 0x14, (0.0f - gf(s + 0x10)) * j->per_frame);
    return 1;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The sound                                                                                                           */
/* ------------------------------------------------------------------------------------------------------------------ */
/* four channels <-> frames */
static void to_frames(vf* y, const float* const x[4], uint32_t n)
{
    for (uint32_t i = 0; i < n; i += 4) {
        for (uint32_t k = 0; k < 4; k++) y[i + k] = _mm_loadu_ps(x[k] + i);
        turn_4(y + i);
    }
}
static void from_frames(float* const x[4], const vf* y, uint32_t n)
{
    for (uint32_t i = 0; i < n; i += 4) {
        vf t[4] = { y[i], y[i + 1], y[i + 2], y[i + 3] };
        turn_4(t);
        for (uint32_t k = 0; k < 4; k++) _mm_storeu_ps(x[k] + i, t[k]);
    }
}
/* a channel at another rate: in has room for four samples before the first, which are the last ones of the call before */
static float another_rate(const sj_job* j, const uint8_t* s, uint8_t* last, float* in, uint32_t n_in, float* out, uint32_t n)
{
    for (uint32_t k = 0; k < 4; k++) in[k] = gf(last + 4 * k);
    memset(in + 4 + n_in, 0, 4 * 12);
    const float rest = resample_run((const uint8_t*)(in + 1), sj_table(j, T_FACTORS), (uint8_t*)out, n, gf(s), gf(s + 4), 0);
    for (uint32_t k = 0; k < 4; k++) pf(last + 4 * k, in[n_in + k]);
    return rest;
}

/* the early echoes as frames, and what goes into their line */
static int echo_sound(sj_job* j, sj_voice* v, reverb* r, float* in, vf* early)
{
    uint8_t* const s = v->S, * const l = s + V_ECHO;
    const uint32_t n = r->n;
    float x[4][RV_FRAMES] ALIGNED;
    for (uint32_t i = 0; i < 4; i++) tap_sound(j, r, l, l + L_TAP + 0x40 * i, r->echo[i], in, x[i]);
    p32(l + L_FLAGS, g32(l + L_FLAGS) & ~(uint32_t)LF_READ);
    const float* const channel[4] = { x[0], x[1], x[2], x[3] };
    to_frames(early, channel, n);
    quad_sound(s + V_EARLY_FILTER, early, n);
    const float back = gf(l + L_BACK), step = gf(l + L_BACK + 4);
    if ((g32(l + L_FLAGS) & 0x7F800000u) != 8u << 23 || gf(l + L_BACK + 8) != 1.0f || gf(l + L_BACK + 12) != 0.0f) return sj_no(v->nj, SJ_NO_ROOM, g32(l + L_FLAGS), L_FLAGS);
    if (g32(l + L_USED) && !(back == 0.0f && step == 0.0f)) {
        frames_sum((const uint8_t*)early, (uint8_t*)in, n, _mm_setr_ps(0.0f, 0.0f, 0.0f, back), _mm_setr_ps(0.0f, 0.0f, 0.0f, step), 0);
        pf(l + L_BACK, m_mad(step, (float)n, back));
        p32(l + L_BACK + 4, 0);
    }
    line_write(r, l, in);
    return 1;
}

/* a frame times a matrix of 4 x 4 */
INLINE vn turn_frame(vn x, const vn column[4])
{
    return n_mad(column[3], N_SHUF(x, x, 0xFF), n_mad(column[2], N_SHUF(x, x, 0xAA), n_mad(column[1], N_SHUF(x, x, 0x55), N_MUL(column[0], N_SHUF(x, x, 0x00)), 0), 0), 0);
}
/* the 16 lines; early: comes in as the early echoes, goes out as both parts together */
static int late_sound(sj_job* j, sj_voice* v, reverb* r, vf* early)
{
    uint8_t* const s = v->S, * const net = s + V_NET;
    const uint32_t n = r->n;
    float x[RV_LATE][RV_FRAMES] ALIGNED;
    vf u[4][RV_FRAMES] ALIGNED;
    int quiet = is_silent((const float*)early, 4 * n);
    for (uint32_t i = 0; i < RV_LATE; i++) {
        uint8_t* const l = s + V_LATE + L_LATE * i;
        /* a line that is just full fades in from what lies in the early echoes' frames, in the original too: they are not one channel */
        tap_sound(j, r, l, l + L_TAP, r->late[i], (const float*)early, x[i]);
        quiet = quiet && is_silent(x[i], n);
    }
    for (uint32_t g = 0; g < 4; g++) quiet = quiet && quad_rests(s + V_DAMP_FILTER + RV_FILTER * g);

    const float mix = 0.25f * gf(net + 0x20), spread = nearer(gf(net + 0x30), gf(net + 0x34)), loud = nearer(gf(net + 0x18), gf(net + 0x1C));
    pf(net + 0x20, nearer(gf(net + 0x20), gf(net + 0x24)));
    pf(net + 0x30, spread);
    pf(net + 0x18, loud);
    if (gf(net + 0x38) != 1.0f || gf(net + 0x3C) != 1.0f) return sj_no(v->nj, SJ_NO_ROOM, g32(net + 0x38), V_NET);
    for (uint32_t k = 0; k < 4; k++) if (gf(s + V_LATE_GAIN + 4 * k) != 1.0f || (g32(s + V_LATE_STEP + 4 * k) & 0x7FFFFFFFu)) return sj_no(v->nj, SJ_NO_ROOM, k, V_LATE_GAIN);
    const vf gain = f_get(s + V_EARLY_GAIN), step = f_get(s + V_EARLY_STEP);
    if (!quiet) {
        for (uint32_t g = 0; g < 4; g++) {
            const float* const channel[4] = { x[4 * g], x[4 * g + 1], x[4 * g + 2], x[4 * g + 3] };
            to_frames(u[g], channel, n);
            quad_sound(s + V_DAMP_FILTER + RV_FILTER * g, u[g], n);
        }
        const float straight = m_mad(spread, 0.25f, 1.0f) * loud, turned = spread > m_bits(0x3727C5AC) && loud > m_bits(0x3727C5AC) ? (spread * 0.25f) * loud : 0.0f;
        const float p = turned, m = -turned;
        const vf plus[4] = { _mm_setr_ps(p, p, p, p), _mm_setr_ps(p, m, p, m), _mm_setr_ps(p, p, m, m), _mm_setr_ps(p, m, m, p) };
        const vf minus[4] = { _mm_setr_ps(m, m, m, m), _mm_setr_ps(m, p, m, p), _mm_setr_ps(m, m, p, p), _mm_setr_ps(m, p, p, m) };
        const vn by = N_ALL(mix), a = N_ALL(straight);
        const vn columns[4] = { N_BOTH(plus[0]), N_BOTH(plus[1]), N_BOTH(plus[2]), N_BOTH(plus[3]) };
        const vn others[4] = { N_BOTH(minus[0]), N_BOTH(minus[1]), N_BOTH(minus[2]), N_BOTH(minus[3]) };
#if WIDE
        vn g = _mm256_set_m128(_mm_add_ps(gain, step), gain);
        const vn more = _mm256_set_m128(_mm_add_ps(step, step), _mm_add_ps(step, step));
#else
        vn g = gain;
        const vn more = step;
#endif
        for (uint32_t i = 0; i < n; i += N / 4) {
            vn f[4] = { N_LOAD(&u[0][i]), N_LOAD(&u[1][i]), N_LOAD(&u[2][i]), N_LOAD(&u[3][i]) };
            const vn c = f[2], d = f[3], e = N_LOAD(&early[i]);
            mix_16(f, by);
            const vn late = N_ADD(N_ADD(N_MUL(f[3], a), turn_frame(c, columns)), turn_frame(d, others));
            N_STORE(&u[0][i], N_ADD(f[0], e)); N_STORE(&u[1][i], N_SUB(f[1], e));
            N_STORE(&u[2][i], N_ADD(f[2], e)); N_STORE(&u[3][i], N_SUB(f[3], e));
            N_STORE(&early[i], N_ADD(N_MUL(e, g), late));
            g = N_ADD(g, more);
        }
        for (uint32_t k = 0; k < 4; k++) {
            float* const channel[4] = { x[4 * k], x[4 * k + 1], x[4 * k + 2], x[4 * k + 3] };
            from_frames(channel, u[k], n);
        }
    }
    f_put(s + V_EARLY_GAIN, F_MAD(step, _mm_set1_ps((float)n), gain));
    memset(s + V_EARLY_STEP, 0, 16);
    for (uint32_t i = 0; i < RV_LATE; i++) line_write(r, s + V_LATE + L_LATE * i, x[i]);
    return 1;
}

static int run_reverb(sj_job* j)
{
    reverb* const r = j->own;
    sj_voice* const v = &j->v[0];
    const sj_port* const in = &v->port[0];
    const uint8_t* const quad = j->speakers + 1952 + 32 * T_QUAD;
    uint8_t* const s = v->S;
    const uint32_t frames = j->frames;
    if (j->n != 1) return sj_no(j->nj, SJ_NO_VOICES, j->n, 1);
    r->n = frames / 2;
    r->per = m_div(1.0f, (float)r->n);
    r->used = r->n_fresh = 0;
    if (!sj_rests(v)) {
        if (j->rate != 48000.0f || (r->n & 31u) || in->channels != 1 || g32(quad) != 4 || g32(quad + 4) != 4 || (g32(quad + 8) & 255u) != 15 || g32(quad + 12) <= 13) return sj_no(j->nj, SJ_NO_CHANNELS, (uint32_t)j->rate, in->channels);
        for (uint32_t k = 0; k < 4; k++) if (quad[0x10 + k] != k) return sj_no(j->nj, SJ_NO_TABLE, k, quad[0x10 + k]);
        if (!rv_open(j, v, r)) return 0;
        if (!g32(s + V_ECHO) || g32(s + V_ECHO + L_WRITE + 8) != 4 || g32(s + V_NET) != RV_LATE || g32(s + V_FRAMES) != r->n) return sj_no(j->nj, SJ_NO_ROOM, g32(s + V_ECHO), g32(s + V_FRAMES));
        if (!line_whole(v, s + V_ECHO)) return sj_no(j->nj, SJ_NO_ROOM, g32(s + V_ECHO), g32(s + V_ECHO + 12));
        for (uint32_t i = 0; i < RV_LATE; i++) if (!line_whole(v, s + V_LATE + L_LATE * i) || g32(s + V_LATE + L_LATE * i + L_WRITE + 8) != 1) return sj_no(j->nj, SJ_NO_ROOM, g32(s + V_LATE + L_LATE * i), i);
        rv_sound_of(v, sj_table(j, T_ECHOES));
        if (!rv_step(j, v, r)) return 0;
        for (uint32_t k = 0; k < 3; k++) {
            if (v->port[2 + k].channels > 1) return sj_no(j->nj, SJ_NO_CHANNELS, k, v->port[2 + k].channels);
            if (v->port[2 + k].channels && !send_setup(j, v, k, g32(quad + 8))) return 0;
        }
        if (30.0f > gf(s + V_CORNER + 4)) {
            j->rough[0].at = V_CORNER_FILTER + RV_FILTER + 5 * RV_NEXT; j->rough[0].n = 4 * RV_NEXT;
            j->rough[1].at = V_OUT_FILTER + 5 * RV_NEXT; j->rough[1].n = 4 * RV_NEXT;
        }
        const uint8_t* const p = sj_changed(v, 0x6016840, 0x54);
        if (p && filter_known(v, 0x6016840, p)) quad_design(v, s + V_OUT_FILTER, g32(p), gf(p + 4), gf(p + 8), gf(p + 12), j->per_rate);
        if (v->port[1].channels && !circle_setup(j, v, g32(quad + 8))) return 0;
    }
    if (!sj_settle(j)) return 1;

    float x[4][SJ_FRAMES + 16] ALIGNED, low[RV_FRAMES + 16] ALIGNED;
    vf y[SJ_FRAMES] ALIGNED;
    memcpy(x[0] + 4, in->to[0]->at, 4 * frames);
    pf(s + V_DOWN + 4, another_rate(j, s + V_DOWN, s + V_DOWN + 0x10, x[0], frames, low, r->n));
    if (!echo_sound(j, v, r, low, y) || !late_sound(j, v, r, y)) return 0;

    /* up again */
    float a[4][RV_FRAMES + 16] ALIGNED;
    float* const slow[4] = { a[0] + 4, a[1] + 4, a[2] + 4, a[3] + 4 };
    from_frames(slow, y, r->n);
    uint8_t* const f = s + V_CORNER_FILTER;
    int quiet = quad_rests(f) && quad_rests(f + RV_FILTER) && quad_all_zero(s + V_UP + 0x10, 4);
    for (uint32_t k = 0; k < 4; k++) quiet = quiet && is_silent(slow[k], r->n);
    float place = gf(s + V_UP + 4);
    if (!quiet) {
        const float* const channel[4] = { x[0], x[1], x[2], x[3] };
        for (uint32_t k = 0; k < 4; k++) place = another_rate(j, s + V_UP, s + V_UP + 0x10 + 16 * k, a[k], r->n, x[k], frames);
        to_frames(y, channel, frames);
        quad_sound(f, y, frames);
        quad_sound(f + RV_FILTER, y, frames);
    }
    pf(s + V_UP + 4, place);

    for (uint32_t k = 0; k < 3; k++) {
        uint8_t* const g = s + V_SEND + 16 * k;
        const float now = gf(g), step = gf(g + 4);
        if (!v->port[2 + k].channels || (now == 0.0f && step == 0.0f)) continue;
        const uint32_t mask = g32(g + 12) >> 31 ? 1 : g32(g + 12);
        if (!quiet) {
            const vf which = _mm_castsi128_ps(_mm_cmpgt_epi32(_mm_and_si128(_mm_set1_epi32((int)mask), _mm_setr_epi32(1, 2, 4, 8)), _mm_setzero_si128()));
            frames_sum((const uint8_t*)y, sj_add_to(j, v->port[2 + k].to[0]), frames, _mm_and_ps(which, _mm_set1_ps(now)), _mm_and_ps(which, _mm_set1_ps(step)), 0);
        }
        pf(g, m_mad(step, (float)frames, now));
    }
    quiet = quiet && quad_rests(s + V_OUT_FILTER);
    if (!quiet) quad_sound(s + V_OUT_FILTER, y, frames);
    if (v->port[1].channels) {
        if (!quiet) { float* const channel[4] = { x[0], x[1], x[2], x[3] }; from_frames(channel, y, frames); }
        for (uint32_t k = 0; k < 4; k++) pan_sound(j, s + V_OUT + 0x20 + 0x40 * k, &v->port[1], quiet ? NULL : x[k]);
    }
    return 1;
}

/* what the states are, for the checks */
#define RV_FLOATS(from, to) [from ... (to) - 1] = WWS_DC_FLOAT
#define RV_TAP_KINDS(at)    RV_FLOATS(at, (at) + 0xC), RV_FLOATS((at) + 0x14, (at) + 0x18), RV_FLOATS((at) + 0x20, (at) + 0x2C), RV_FLOATS((at) + 0x34, (at) + 0x38)
#define RV_LINE_KINDS(at)   RV_FLOATS((at) + L_LEAST, (at) + L_USED), RV_FLOATS((at) + L_BACK, (at) + L_BACK + 16), RV_TAP_KINDS((at) + L_TAP)
#define RV_LATE_KINDS(i)    RV_LINE_KINDS(V_LATE + L_LATE * (i))
#define RV_QUAD_KINDS(at)   RV_FLOATS(at, (at) + RV_KIND)
static const uint8_t k_reverb_kinds[0x1600] = {
    RV_FLOATS(0, V_MIX + 12), RV_LINE_KINDS(V_ECHO), RV_TAP_KINDS(V_ECHO + L_TAP + 0x40), RV_TAP_KINDS(V_ECHO + L_TAP + 0x80), RV_TAP_KINDS(V_ECHO + L_TAP + 0xC0),
    RV_QUAD_KINDS(V_EARLY_FILTER), RV_FLOATS(V_EARLY_GAIN, V_SWING_AT), RV_FLOATS(V_NET + 0x18, V_NET + 0x40),
    RV_LATE_KINDS(0), RV_LATE_KINDS(1), RV_LATE_KINDS(2), RV_LATE_KINDS(3), RV_LATE_KINDS(4), RV_LATE_KINDS(5), RV_LATE_KINDS(6), RV_LATE_KINDS(7),
    RV_LATE_KINDS(8), RV_LATE_KINDS(9), RV_LATE_KINDS(10), RV_LATE_KINDS(11), RV_LATE_KINDS(12), RV_LATE_KINDS(13), RV_LATE_KINDS(14), RV_LATE_KINDS(15),
    RV_FLOATS(V_SWING, V_DAMP_FILTER), RV_QUAD_KINDS(V_DAMP_FILTER), RV_QUAD_KINDS(V_DAMP_FILTER + 0xC0), RV_QUAD_KINDS(V_DAMP_FILTER + 0x180), RV_QUAD_KINDS(V_DAMP_FILTER + 0x240),
    RV_QUAD_KINDS(V_CORNER_FILTER), RV_QUAD_KINDS(V_CORNER_FILTER + 0xC0), RV_FLOATS(V_LATE_GAIN, V_LATE_GAIN + 0x40), RV_FLOATS(V_PER_FRAME, V_SEND + 12),
    RV_FLOATS(V_SEND + 16, V_SEND + 28), RV_FLOATS(V_SEND + 32, V_SEND + 44), RV_QUAD_KINDS(V_OUT_FILTER), RV_FLOATS(V_OUT + 0x10, 0x1580)
};

#endif
