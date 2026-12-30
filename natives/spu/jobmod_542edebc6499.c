/* jobmod_542edebc6499.c -- the sound's groups of voices and their reverb, a job of the sound's own SPURS instance (module
 * base 0x4000).
 *
 * WHAT THE JOB DOES
 * The module has three plugins, and a job is one of them:
 *   a group's way out   the mixed voices of a group (128 or 256 samples a call) with a gain each to up to four busses
 *   the reverb          16 delay lines, read at a place that wanders, are filtered, mixed with each other and fed back; four of
 *                       their channels go on to the output
 *   the master          makes a low channel if the music has none, sets the volume, measures it, deals out to the loudspeakers
 *
 * TWO WAYS
 * The whole job on the game's memory: the second half of this file and, for the reverb, sound_reverb.h, both with sound_job.h and
 * sound_parts.h. What it does not know it hands back: a list of loudspeakers in another order, busses of another kind than the
 * plugin's, and for the reverb what its file names.
 * Then, or with this job in PS3_PC_JOBS_OFF, the translated job runs with these loops:
 *
 *   0x12900  out += in * gain, one channel                  0x13C80  a filter of second order, four channels
 *   0x13480  the resampler                                  0x13F80  four channels -> frames
 *   0x14080  frames -> four channels                        (these five: sound_mix.h)
 *   0x13800  a delay line read without interpolation        0x12D80  out += in * gain, frames of four channels
 *   0x13B00  out = in * gain, the same frames               0x12640  out += matrix * in, frames of four channels
 *   0x12F00  the reverb's 16 lines mixed with each other    0x12B80  frames of four channels, scaled, to one channel
 *
 * NUMBERS: sound_mix.h.
 */
#include "sound_reverb.h"

enum { FACTORS = T_FACTORS, SCRATCH = 0x1EA40, SILENCE = 0x1EBF0, NOWHERE = 0x1EC90 };

static int resample_206(spu_context* c) { return resample(c, FACTORS); }
static int filter_206(spu_context* c)   { return filter(c, SCRATCH); }
static int together_206(spu_context* c) { return channels_together(c, SILENCE); }
static int apart_206(spu_context* c)    { return channels_apart(c, NOWHERE); }

/* ------------------------------------------------------------------------------------------------------------------ */
/* A delay line (0x13800)                                                                                              */
/* ------------------------------------------------------------------------------------------------------------------ */
/* (r3 = input samples for one output sample, r4 = place of the first one, r5 = input, r6 = output, r7 = how many, a multiple
 * of 8): delay_run. With 8 samples in all the original stores what it has not read yet. */
static int read_delay(spu_context* c)
{
    const uint32_t from = r_u32(c, 5), to = r_u32(c, 6), n = r_u32(c, 7);
    const float step = _mm_cvtss_f32(r_vf(c, 3)), place = _mm_cvtss_f32(r_vf(c, 4));
    if (n < 16 || (n & 7u) || n > 0x4000u || (from & 3u) || from >= 0x40000u || !in_ls(to, 4 * n)) return 0;
    if (!(step >= 0.0f && step < 64.0f && place >= 0.0f && place < 65536.0f)) return 0;
    const vf end = F_MAD(_mm_set_ss(step), _mm_cvtsi32_ss(_mm_setzero_ps(), (int)n), _mm_set_ss(place));
    if (!(_mm_cvtss_f32(end) < 65536.0f)) return 0;
    const uint32_t bytes = 4 * ((uint32_t)_mm_cvttss_si32(end) + 8);
    if (from + bytes > 0x40000u || !apart(from, bytes, to, 4 * n)) return 0;

    const float rest = delay_run(c->ls + from, c->ls + to, n, step, place);
    c->gpr[3] = spu_make_preferred_u32((uint32_t)_mm_cvtsi128_si32(_mm_castps_si128(_mm_set_ss(rest))));
    return 1;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Frames of four channels                                                                                             */
/* ------------------------------------------------------------------------------------------------------------------ */
/* the gains of the first four frames: g, g + d, g + 2d, g + 3d */
INLINE void frame_gains(vf* gain, vf g, vf d)
{
    gain[0] = g;
    gain[1] = _mm_add_ps(d, g);
    gain[2] = F_MAD(d, _mm_set1_ps(2.0f), g);
    gain[3] = F_MAD(d, _mm_set1_ps(3.0f), g);
}
/* (r3 = in, r4 = out, r5 = frames, a multiple of 4, r6 = a gain for each channel, r7 = what they grow by from frame to frame,
 * r8, r9 = log2 of the quads from frame to frame): out += in * gain -> the gains after the last frame */
static int add_frames(spu_context* c)
{
    const uint32_t in = r_u32(c, 3), out = r_u32(c, 4), n = r_u32(c, 5), bytes = 16 * n;
    const vf g = r_vf(c, 6), d = r_vf(c, 7);
    if (r_u32(c, 8) || r_u32(c, 9) || !n || (n & 3u) || n > 0x2000u || !in_ls(in, bytes) || !in_ls(out, bytes)) return 0;
    if (!(in == out || apart(in, bytes, out, bytes))) return 0;
    if (!below(g, 60) || !below(d, 40) || !tame(c->ls + in, bytes) || !tame(c->ls + out, bytes)) return 0;
    vf gain[4];
    frame_gains(gain, g, d);
    r_put(c, 3, scale(c->ls + out, c->ls + in, n / 4, gain, _mm_mul_ps(d, _mm_set1_ps(4.0f)), 1, 1));
    return 1;
}
/* The same without what is in out already; r8 = log2 of the quads from frame to frame in both. */
static int scale_frames(spu_context* c)
{
    const uint32_t in = r_u32(c, 3), out = r_u32(c, 4), n = r_u32(c, 5), log2 = r_u32(c, 8), bytes = 16 * n << (log2 & 1u);
    const vf g = r_vf(c, 6), d = r_vf(c, 7);
    if (log2 > 1 || !n || (n & 3u) || n > 0x1000u || !in_ls(in, bytes) || !in_ls(out, bytes)) return 0;
    if (!(in == out || apart(in, bytes, out, bytes))) return 0;
    if (!below(g, 60) || !below(d, 40)) return 0;
    vf gain[4];
    frame_gains(gain, g, d);
    const vf more = _mm_mul_ps(d, _mm_set1_ps(4.0f));
    if (!log2) {
        if (!tame(c->ls + in, bytes)) return 0;
        r_put(c, 3, scale(c->ls + out, c->ls + in, n / 4, gain, more, 0, 1));
        return 1;
    }
    vi most = _mm_setzero_si128();
    for (uint32_t i = 0; i < bytes; i += 32) most = _mm_max_epu8(most, _mm_and_si128(_mm_loadu_si128((const vi*)(const void*)(c->ls + in + i)), _mm_set1_epi32(0x7F)));
    if (_mm_movemask_epi8(_mm_cmpgt_epi32(most, _mm_set1_epi32(0x5D)))) return 0;
    for (uint32_t i = 0; i < bytes; i += 128)
        for (uint32_t k = 0; k < 4; k++) {
            f_put(c->ls + out + i + 32 * k, _mm_mul_ps(f_get(c->ls + in + i + 32 * k), gain[k]));
            gain[k] = _mm_add_ps(gain[k], more);
        }
    r_put(c, 3, _mm_add_ps(gain[0], _mm_setzero_ps()));
    return 1;
}

/* (r3 = in, r4 = out, r5 = frames, r6..r9 = the matrix' columns): out += c0 x0 + c1 x1 + c2 x2 + c3 x3 -> r6, or 0 with
 * nothing done if the matrix is 0 */
static int mix_frames(spu_context* c)
{
    const uint32_t in = r_u32(c, 3), out = r_u32(c, 4), rounds = r_u32(c, 5) >> 2, bytes = 64 * rounds, sp = r_u32(c, 1);
    const vf column[4] = { r_vf(c, 6), r_vf(c, 7), r_vf(c, 8), r_vf(c, 9) }, zero = _mm_setzero_ps();
    if (!rounds || rounds > 0x800u || !in_ls(in, bytes) || !in_ls(out, bytes) || !apart(in, bytes, out, bytes)) return 0;
    if (!in_ls(sp - 48, 48) || !apart(sp - 48, 48, in, bytes) || !apart(sp - 48, 48, out, bytes)) return 0;
    int any = 0;
    for (int k = 0; k < 4; k++) any |= _mm_movemask_ps(_mm_cmpneq_ps(column[k], zero));
    if (any) {
        for (int k = 0; k < 4; k++) if (!below(column[k], 60)) return 0;
        if (!tame(c->ls + in, bytes) || !tame(c->ls + out, bytes)) return 0;
        const vn c0 = N_BOTH(column[0]), c1 = N_BOTH(column[1]), c2 = N_BOTH(column[2]), c3 = N_BOTH(column[3]);
        const uint8_t* const x = c->ls + in;
        uint8_t* const y = c->ls + out;
        for (uint32_t i = 0; i < bytes; i += 4 * N) {
            const vn v = N_GET(x + i);
            vn sum = N_MUL(c0, N_SHUF(v, v, 0x00));
            sum = N_MAD(c1, N_SHUF(v, v, 0x55), sum);
            sum = N_MAD(c2, N_SHUF(v, v, 0xAA), sum);
            sum = N_MAD(c3, N_SHUF(v, v, 0xFF), sum);
            N_PUT(y + i, N_ADD(N_GET(y + i), sum));
        }
    }
    spu_ls_write128(c, sp - 48, c->gpr[1]);                 /* the original's stack frame: stays there after the job */
    r_put(c, 3, any ? column[0] : zero);
    return 1;
}

/* (r3 = in, r4 = out, r5 = frames, a multiple of 8, r6 = a gain for each channel, r7 = what they grow by from frame to frame,
 * r8 = log2 of the quads from frame to frame): frames_sum */
static int frames_to_one(spu_context* c)
{
    const uint32_t in = r_u32(c, 3), out = r_u32(c, 4), n = r_u32(c, 5);
    const vf g = r_vf(c, 6), d = r_vf(c, 7);
    if (r_u32(c, 8) || !n || (n & 7u) || n > 0x2000u || !in_ls(in, 16 * n) || !in_ls(out, 4 * n) || !apart(in, 16 * n, out, 4 * n)) return 0;
    if (!below(g, 60) || !below(d, 40) || !tame(c->ls + in, 16 * n) || !tame(c->ls + out, 4 * n)) return 0;
    r_put(c, 3, frames_sum(c->ls + in, c->ls + out, n, g, d, 1));
    return 1;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The reverb's lines (0x12F00)                                                                                        */
/* ------------------------------------------------------------------------------------------------------------------ */
/* (r3..r6 = in, four lines each, r7..r10 = out, r11 = frames, r12 = gain): the 16 numbers of a frame times the Hadamard
 * matrix of 16 x 16, times gain / 4 (mix_16). */
static int mix_lines(spu_context* c)
{
    const uint32_t n = r_u32(c, 11), bytes = 16 * n;
    uint32_t in[4], out[4];
    if (!n || (n & 1u) || n > 0x1000u) return 0;
    for (uint32_t k = 0; k < 4; k++) {
        in[k] = r_u32(c, 3 + k);
        out[k] = r_u32(c, 7 + k);
        if (!in_ls(in[k], bytes) || !in_ls(out[k], bytes)) return 0;
        for (uint32_t j = 0; j < k; j++) if (!apart(out[k], bytes, out[j], bytes)) return 0;
    }
    for (uint32_t k = 0; k < 4; k++)
        for (uint32_t j = 0; j < 4; j++) if (!apart(out[k], bytes, in[j], bytes)) return 0;
    const vf gain = _mm_mul_ps(_mm_set1_ps(0.25f), r_all(c, 12));
    if (!below(gain, 40)) return 0;
    for (uint32_t k = 0; k < 4; k++) if (!tame(c->ls + in[k], bytes)) return 0;
    const vn by = N_BOTH(gain);
    const uint8_t* const i0 = c->ls + in[0], * const i1 = c->ls + in[1], * const i2 = c->ls + in[2], * const i3 = c->ls + in[3];
    uint8_t* const o0 = c->ls + out[0], * const o1 = c->ls + out[1], * const o2 = c->ls + out[2], * const o3 = c->ls + out[3];
    for (uint32_t i = 0; i < bytes; i += 4 * N) {
        vn v[4] = { N_GET(i0 + i), N_GET(i1 + i), N_GET(i2 + i), N_GET(i3 + i) };
        mix_16(v, by);
        N_PUT(o0 + i, v[0]); N_PUT(o2 + i, v[2]); N_PUT(o1 + i, v[1]); N_PUT(o3 + i, v[3]);
    }
    return 1;
}

SPU_NATIVE(jobmod_542edebc6499_e80, 0x12640, mix_frames)
SPU_NATIVE(jobmod_542edebc6499_e80, 0x12900, add_scaled)
SPU_NATIVE(jobmod_542edebc6499_e80, 0x12B80, frames_to_one)
SPU_NATIVE(jobmod_542edebc6499_e80, 0x12D80, add_frames)
SPU_NATIVE(jobmod_542edebc6499_e80, 0x12F00, mix_lines)
SPU_NATIVE(jobmod_542edebc6499_e80, 0x13480, resample_206)
SPU_NATIVE(jobmod_542edebc6499_e80, 0x13800, read_delay)
SPU_NATIVE(jobmod_542edebc6499_e80, 0x13B00, scale_frames)
SPU_NATIVE(jobmod_542edebc6499_e80, 0x13C80, filter_206)
SPU_NATIVE(jobmod_542edebc6499_e80, 0x13F80, together_206)
SPU_NATIVE(jobmod_542edebc6499_e80, 0x14080, apart_206)

/* ================================================================================================================== */
/* The whole job                                                                                                       */
/* ================================================================================================================== */
enum { IMAGE = 109936, EIGHT = 13 /* the loudspeakers' record for eight channels */, T_SPREAD = 0x1BC40 };

/* ------------------------------------------------------------------------------------------------------------------ */
/* A group's way out: one channel to up to four busses                                                                 */
/* ------------------------------------------------------------------------------------------------------------------ */
/* three sends and the output, each with a gain: states 0x10 bytes each */
static int run_group(sj_job* j)
{
    for (uint32_t i = 0; i < j->n; i++) {
        sj_voice* const v = &j->v[i];
        if (sj_rests(v)) continue;
        if (v->port[0].channels != 1) return sj_no(j->nj, SJ_NO_CHANNELS, i, v->port[0].channels);
        for (uint32_t k = 0; k < 4; k++) {
            const sj_port* const to = &v->port[k < 3 ? 2 + k : 1];
            const uint32_t module = 0x13A27 + (k << 24);
            if (!to->channels) continue;
            if (to->channels != 1) return sj_no(j->nj, SJ_NO_CHANNELS, i, to->channels);
            gain_setup(j, v, module, sj_changed(v, module, 8 * k), 16 * k);
        }
    }
    if (!sj_settle(j)) return 1;
    for (uint32_t i = 0; i < j->n; i++) {
        sj_voice* const v = &j->v[i];
        if (sj_rests(v)) continue;
        const float* const in = v->port[0].to[0]->at;
        const int silent = is_silent(in, j->frames);
        for (uint32_t k = 0; k < 4; k++) {
            const sj_port* const to = &v->port[k < 3 ? 2 + k : 1];
            if (to->channels) gain_sound(j, v->S + 16 * k, v->S + 16 * k + 4, to->to[0], silent ? NULL : in);
        }
    }
    return 1;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The master                                                                                                          */
/* ------------------------------------------------------------------------------------------------------------------ */
/* The master buss: a low channel is made from the others (added up, low pass), everything gets the master volume, is measured, and
 * goes to the output with a gain for each loudspeaker.
 * states: 0 the low channel's gain, its step, 8 what the sum is multiplied with, 0xC which channels are in it; 0x20 up to four
 * filters of 0x180 bytes: ten quads for four channels, 0x20 apart; 0x610 their angle, how many, which of the four is the low
 * channel, how it is done (1 = make one, 2 = add it to what is there); 0x620 volume, 0x628 its step; 0x630 the measured: peak, in
 * decibels, average, in decibels, 8 each; 0x6B0 the loudspeakers' gains and steps, 0x6F0 which channel goes where, flags, 1 / n,
 * 1 / sqrt(n)
 * The filters' block has the channels 4 to 7. For the three beside the low one it is a delay of one sample a stage: the original
 * fills in the wrong factor, and nobody hears it. It is kept, as the channels' distance is. */
enum { M_FILTER = 0x20, M_FILTERS = 0x610, M_VOLUME = 0x620, M_SEEN = 0x630, M_OUT = 0x6B0, NEXT = 0x20 };

static int low_setup(const sj_job* j, sj_voice* v)
{
    const sj_port* const in = &v->port[0];
    uint8_t* const s = v->S;
    const uint8_t* p = sj_changed(v, 0x1D2B7, 0);
    if (p) {
        sj_whole(v, 0x1D2B7, 0, p, 1, 8);
        if (!(v->status & SJ_BAD)) {
            const uint32_t mask = g32(in->format + 8) & 127u, order = (g32(p) + 1) & ~1u, stages = order / 2;
            const float n = (float)in->channels, near = m_near_root(n);
            pf(s + 8, __builtin_popcount(mask) > 1 ? m_mad(m_nms(n, near * near, 1.0f), near * 0.5f, near) : 1.0f);
            p32(s + 12, mask);
            pf(s + M_FILTERS, m_div(m_bits(0x40490FD9), (float)order));
            p32(s + M_FILTERS + 4, stages);
            p32(s + M_FILTERS + 8, 3);
            memcpy(s + M_FILTERS + 12, p + 4, 4);
            for (uint32_t i = 0; i < stages; i++) for (uint32_t k = 0; k < 4; k++) pf(s + M_FILTER + 0x180 * i + 3 * NEXT + 4 * k, 1.0f);
        }
    }
    p = sj_changed(v, 0x101CA2B, 8);
    if (!p) return 1;
    sj_range(v, 0x101CA2B, 0, gf(p), 0.0f, 1.0f);
    sj_range(v, 0x101CA2B, 1, gf(p + 4), 30.0f, 250.0f);
    if (v->status & SJ_BAD) return 1;
    if (v->flags & (SJ_PAUSE | SJ_STOP)) pf(s + 4, j->per_frame * -gf(s));
    else {
        const float to = gf(p) * gf(s + 8);
        const int start = (v->flags & SJ_START) != 0;
        pf(s + 4, start ? 0.0f : (to - gf(s)) * j->per_frame);
        if (start) pf(s, to);
    }
    const uint32_t stages = g32(s + M_FILTERS + 4);
    if (stages > 4) return sj_no(v->nj, SJ_NO_PLACE, stages, 4);
    for (uint32_t i = 0; i < stages; i++) {
        float sine, cosine;
        uint8_t set[20];
        m_sin_cos(((float)i + 0.5f) * gf(s + M_FILTERS), &sine, &cosine);
        filter_design(set, 1, 1.0f, gf(p + 4), m_div(1.0f, sine + sine), j->per_rate);
        uint8_t* const f = s + M_FILTER + 0x180 * i + 12;
        for (uint32_t k = 0; k < 5; k++) memcpy(f + NEXT * k, set + 4 * k, 4);
        p32(f + 9 * NEXT, 1);
    }
    return 1;
}
static void volume_setup(const sj_job* j, sj_voice* v)
{
    uint8_t* const s = v->S + M_VOLUME;
    if ((v->flags & (SJ_PAUSE | SJ_STOP)) || (v->status & SJ_BAD)) { pf(s + 8, j->per_frame * -gf(s)); return; }
    if (m_bits(0x3727C5AC) > fabsf(gf(s))) p32(s, 0);
    p32(s + 8, 0);
    const uint8_t* const p = sj_changed(v, 0x201C5E0, 0x10);
    if (!p) return;
    sj_range(v, 0x201C5E0, 0, gf(p), 0.0f, 32.0f);
    if (v->status & SJ_BAD) return;
    if (v->flags & SJ_START) memcpy(s, p, 4);
    else pf(s + 8, (gf(p) - gf(s)) * j->per_frame);
}
static int out_setup(const sj_job* j, sj_voice* v)
{
    uint8_t* const s = v->S + M_OUT;
    const sj_port* const to = &v->port[1];
    const uint8_t* const how = sj_changed(v, 0x30144D5, 0x14);
    if (how) {
        sj_whole(v, 0x30144D5, 0, how, 0, 3);
        if (!(v->status & SJ_BAD)) { memcpy(s + 0x40, how, 4); p32(s + 0x44, g32(how + 4) | (uint32_t)PAN_SET); }
    }
    if (!((v->flags & (SJ_PAUSE | SJ_STOP)) || (v->status & SJ_BAD)) && gf(s + 0x48) == 0.0f) {
        const float n = (float)to->n, near = m_near_root(n);
        pf(s + 0x48, m_div(1.0f, (float)g32(j->speakers + 1952 + 32 * EIGHT + 4)));
        pf(s + 0x4C, m_mad(m_nms(n, near * near, 1.0f), near * 0.5f, near));
    }
    return pan_move(j, v, 0x4013992, sj_changed(v, 0x4013992, 0x1C), s, to, g32(s + 0x44), gf(s + 0x4C));
}

/* the low channel from the others, and what the filters do to the channels 4 to 7. 0 = not the filters of low_setup */
static int low_sound(const sj_job* j, sj_voice* v, float* const* x)
{
    uint8_t* const s = v->S;
    const uint32_t how = g32(s + M_FILTERS + 12), mask = g32(s + 12), stages = g32(s + M_FILTERS + 4), n = j->frames;
    float* const low = x[7];
    if (stages > 4 || !low || mask >> 7) return sj_no(v->nj, SJ_NO_PLACE, stages, mask);
    if (how & 1u) {
        const float* from[7];
        uint32_t count = 0;
        for (uint32_t k = 0; k < 7; k++) if ((mask >> k & 1u) && x[k]) from[count++] = x[k];
        if (!(how & 2u)) memset(low, 0, 4 * n);
        if (count && ((g32(s) | g32(s + 4)) & 0x7FFFFFFFu)) {
            const vf step = _mm_set1_ps(gf(s + 4));
            vf first[4];
            ramp(first, _mm_set1_ps(gf(s)), step);
            const vn more = N_ALL(gf(s + 4) * 16.0f);
            vn gain[ROUND];
            wide_ramp(gain, first);
            for (uint32_t i = 0; i < n; i += 16)
                for (uint32_t h = 0; h < ROUND; h++) {
                    vn sum = N_LOAD(low + i + N * h);
                    for (uint32_t k = 0; k < count; k++) sum = n_mad(N_LOAD(from[k] + i + N * h), gain[h], sum, 0);
                    N_STORE(low + i + N * h, sum);
                    gain[h] = N_ADD(gain[h], more);
                }
            pf(s, _mm_cvtss_f32(N_LOW(gain[0])));
        }
    }
    for (uint32_t i = 0; i < stages; i++) {
        uint8_t* const f = s + M_FILTER + 0x180 * i;
        for (uint32_t k = 0; k < 3; k++) if (g32(f + 9 * NEXT + 4 * k)) return sj_no(v->nj, SJ_NO_SETTING, i, k);
        if (!g32(f + 9 * NEXT + 12)) continue;
        for (uint32_t k = 0; k < 3; k++) {
            uint8_t* const h = f + 4 * k;
            if (g32(h) || g32(h + NEXT) || g32(h + 2 * NEXT) || gf(h + 3 * NEXT) != 1.0f || g32(h + 4 * NEXT)) return sj_no(v->nj, SJ_NO_SETTING, i, k);
            float* const y = x[4 + k];
            const float before[2] = { gf(h + 6 * NEXT), gf(h + 8 * NEXT) };       /* the last that went in, that came out */
            pf(h + 5 * NEXT, y[n - 2]);
            pf(h + 6 * NEXT, y[n - 1]);
            memmove(y + 1, y, 4 * (n - 1));
            y[0] = before[0];
            pf(h + 7 * NEXT, y[n - 2]);
            pf(h + 8 * NEXT, y[n - 1]);
        }
        filter_one(f + 12, NEXT, low, n);
    }
    return 1;
}
/* 10 log10(x) as the original has it: by the exponent and a short polynomial of the rest */
INLINE vf ten_log(vf x)
{
    const vi v = _mm_castps_si128(x), e = _mm_sub_epi32(_mm_and_si128(_mm_srli_epi32(v, 23), _mm_set1_epi32(255)), _mm_set1_epi32(127));
    const vf m = _mm_sub_ps(_mm_castsi128_ps(_mm_sub_epi32(v, _mm_slli_epi32(e, 23))), _mm_set1_ps(1.0f)), m2 = _mm_mul_ps(m, m);
#define K(bits) _mm_castsi128_ps(_mm_set1_epi32((int)bits))
    const vf high = F_MAD(m, F_MAD(m, F_MAD(m, F_MAD(m, K(0xBC188B0D), K(0x3D5541C9)), K(0xBE0CD4FD)), K(0x3E77ADBD)), K(0xBEB1D206));
    const vf less = _mm_mul_ps(m, F_MAD(m, F_MAD(m, K(0x3EF5162D), K(0xBF389E54)), K(0x3FB8AA10)));
    return _mm_mul_ps(_mm_mul_ps(_mm_add_ps(F_MAD(_mm_mul_ps(m2, m2), high, less), _mm_cvtepi32_ps(e)), K(0x3E9A2097)), _mm_set1_ps(10.0f));
#undef K
}
static int run_master(sj_job* j)
{
    float missing[3][SJ_FRAMES];
    sj_voice* const v = &j->v[0];
    const sj_port* const in = &v->port[0], * const out = &v->port[1];
    const uint8_t* const eight = j->speakers + 1952 + 32 * EIGHT;
    if (j->n != 1) return sj_no(j->nj, SJ_NO_VOICES, j->n, 1);
    if (!sj_rests(v)) {
        if (in->channels < 2 || out->channels < 2 || g32(eight) != 8 || g32(eight + 4) != 7 || eight[0x1F] != 7) return sj_no(j->nj, SJ_NO_CHANNELS, in->channels, out->channels);
        for (uint32_t k = 0; k < 8; k++) if (eight[0x10 + k] != k) return sj_no(j->nj, SJ_NO_TABLE, k, eight[0x10 + k]);
        if (!low_setup(j, v)) return 0;
        volume_setup(j, v);
        if (!out_setup(j, v)) return 0;
    }
    if (!sj_settle(j)) return 1;

    const uint32_t n = j->frames;
    uint8_t* const s = v->S;
    float* x[8];
    for (uint32_t k = 0; k < 8; k++) x[k] = in->to[k] ? in->to[k]->at : NULL;
    if (in->n != in->channels) {
        for (uint32_t k = 4; k < 7; k++) if (!x[k]) x[k] = memset(missing[k - 4], 0, sizeof missing[0]);        /* what is still in their delay */
        if (!low_sound(j, v, x)) return 0;
    }

    /* the volume, and the largest and the average of each channel */
    float peak[8] ALIGNED, power[8] ALIGNED;
    vf first[4];
    const vf step = _mm_set1_ps(gf(s + M_VOLUME + 8));
    ramp(first, _mm_set1_ps(gf(s + M_VOLUME)), step);
    vf end = first[0];
    for (uint32_t k = 0; k < 8; k++) {
        peak[k] = power[k] = 0.0f;
        if (!x[k]) continue;
        vn gain[ROUND];
        wide_ramp(gain, first);
        const vn more = N_ALL(gf(s + M_VOLUME + 8) * 16.0f), sign = N_ALL(-0.0f);
        vn most = N_ZERO(), sum[ROUND];
        for (uint32_t h = 0; h < ROUND; h++) sum[h] = N_ZERO();
        for (uint32_t i = 0; i < n; i += 16)
            for (uint32_t h = 0; h < ROUND; h++) {
                const vn y = N_MUL(N_LOAD(x[k] + i + N * h), gain[h]);
                N_STORE(x[k] + i + N * h, y);
                most = N_MAX(most, N_NOT_AND(sign, y));
                sum[h] = n_mad(y, y, sum[h], 0);
                gain[h] = N_ADD(gain[h], more);
            }
        for (uint32_t h = 1; h < ROUND; h++) sum[0] = N_ADD(sum[0], sum[h]);
        float all[N], big[N];
        N_STORE(all, sum[0]);
        N_STORE(big, most);
        for (uint32_t h = 0; h < N; h++) { power[k] += all[h]; if (big[h] > peak[k]) peak[k] = big[h]; }
        power[k] *= j->per_frame;
        end = N_LOW(gain[0]);
    }
    if (gf(s + M_VOLUME + 8) != 0.0f) pf(s + M_VOLUME, _mm_cvtss_f32(end));
    p32(s + M_VOLUME + 8, 0);
    for (uint32_t k = 0; k < 8; k += 4) {
        const vf a = _mm_load_ps(peak + k), b = _mm_load_ps(power + k);
        f_put(s + M_SEEN + 4 * k, a);
        f_put(s + M_SEEN + 0x20 + 4 * k, ten_log(a));
        f_put(s + M_SEEN + 0x40 + 4 * k, _mm_sqrt_ps(b));
        f_put(s + M_SEEN + 0x60 + 4 * k, ten_log(b));
    }

    /* the loudspeakers; the module has a table of which channel goes where */
    uint8_t* const g = s + M_OUT;
    const uint32_t which = g32(g + 0x40);
    if (which > 3) return sj_no(j->nj, SJ_NO_SETTING, 0x30144D5, which);
    const uint8_t* const from = sj_table(j, T_SPREAD + 8 * (4 * 7 + which));
    for (uint32_t k = 0; k < 7; k++) {
        if (from[k] > 7) return sj_no(j->nj, SJ_NO_TABLE, k, from[k]);
        gain_sound(j, g + 4 * k, g + 0x20 + 4 * k, out->to[k], peak[from[k]] > 0.0f ? x[from[k]] : NULL);
    }
    const float* const low = peak[7] > 0.0f ? x[7] : NULL;
    if (out->n != out->channels) gain_sound(j, g + 28, g + 60, out->to[7], low);
    else {                                      /* no low channel: all the others get it */
        uint8_t now[4];
        for (uint32_t k = 0; k < 7; k++) {
            memcpy(now, g + 28, 4);
            gain_sound(j, now, g + 60, out->to[k], low);
        }
        memcpy(g + 28, now, 4);
    }
    return 1;
}
#define FLOATS(from, to) [from ... (to) - 1] = WWS_DC_FLOAT
#define STAGE(at) FLOATS((at), (at) + 0x120)
static const uint8_t k_group_kinds[0x100] = { FLOATS(0, 0x40) };
static const uint8_t k_master_kinds[0x800] = { FLOATS(0, 12), STAGE(0x20), STAGE(0x1A0), STAGE(0x320), STAGE(0x4A0), FLOATS(0x610, 0x614), FLOATS(0x620, 0x6F0), FLOATS(0x6F8, 0x700) };

static const sj_plugin k_group = { 0x1C510, 0x10FE0, 0x11368, run_group, k_group_kinds };
static const sj_plugin k_reverb = { 0x1C7A0, 0x11738, 0x115A8, run_reverb, k_reverb_kinds, 0, 0, rv_close };
static const sj_plugin k_master = { 0x1CA60, 0x120C0, 0x11F70, run_master, k_master_kinds };
static int run(wws_njob* nj)
{
    static const sj_plugin* const plugins[] = { &k_group, &k_reverb, &k_master };
    reverb own;
    return sj_run(nj, plugins, 3, IMAGE, &own);
}

SOUND_JOB(jobmod_542edebc6499_e80, "sound groups, reverb and master", run)
