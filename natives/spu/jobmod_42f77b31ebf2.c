/* jobmod_42f77b31ebf2.c -- the sound's voices, a job of the sound's own SPURS instance (module base 0x4000).
 *
 * WHAT THE JOB DOES
 * Up to four voices at a time are decoded (ADPCM blocks or 16 bit samples), brought to their pitch, given an envelope, filtered,
 * and added to the busses they belong to: up to three sends with a gain each, and the loudspeakers by an angle. 256 samples a
 * call. The module has a second plugin, the submix: the same without the decoder and the envelope, for a buss instead of a
 * sample.
 *
 * TWO WAYS
 * The whole job on the game's memory, both plugins: the second half of this file, with sound_job.h (what a voice is told, busses)
 * and sound_parts.h (envelope, filters, gains). What it does not know it hands back: another type of sample than the three, a
 * module, a table or a buss that does not look as expected, a loop or a cache of samples that does not add up.
 * Then, or with this job in PS3_PC_JOBS_OFF, the translated job runs with these loops:
 *
 *   0xBC80  ADPCM blocks of four voices -> samples          0xBA80  16 bit samples of four voices -> floats
 *   0xBF80  the resampler                                   0xC300  a volume that follows its target
 *   0xC780  a filter of second order, four channels         0xCB80  out += in * gain, one channel
 *   0xCD00  four channels -> frames                         0xCE00  frames -> four channels
 *   (0xBF80 and from 0xC780 on: sound_mix.h)
 *
 * The two decoders are called through a pointer only: the translation knows of them from spu_job_extra_entries in the
 * title's file.
 *
 * NUMBERS: sound_mix.h for the loops. The whole job: places in the samples, lengths, what is read and all states that are whole
 * numbers are the original's; the sound is within -90 dB of full scale (SOUND_LIMIT) of it, at every sample. Except, and nobody
 * hears it: a voice whose gains are all 0 (or whose envelope is) is not resampled and filtered, and its filters start from
 * silence when it is heard again, which begins with a gain of 0.
 */
#include "sound_parts.h"

enum { FACTORS = 0x15770, SCRATCH = 0x16A10, SILENCE = 0x16C80, NOWHERE = 0x16D20, T_PREDICT = 0x155B0 /* 16 x { f1, f2, 0, 0 } */ };

static int resample_203(spu_context* c) { return resample(c, FACTORS); }
static int filter_203(spu_context* c)   { return filter(c, SCRATCH); }
static int together_203(spu_context* c) { return channels_together(c, SILENCE); }
static int apart_203(spu_context* c)    { return channels_apart(c, NOWHERE); }

/* the four outputs at r7..r10, apart from each other and from the inputs at r3..r6 */
INLINE int voices(const spu_context* c, uint32_t* in, uint32_t in_bytes, uint32_t* out, uint32_t out_bytes)
{
    for (uint32_t k = 0; k < 4; k++) {
        in[k] = r_u32(c, 3 + k);
        out[k] = r_u32(c, 7 + k);
        if (!in_ls(in[k], in_bytes) || out[k] < 16 || !in_ls(out[k], out_bytes)) return 0;
    }
    for (uint32_t k = 0; k < 4; k++)
        for (uint32_t j = 0; j < 4; j++) {
            if (!apart(in[j], in_bytes, out[k], out_bytes)) return 0;
            if (j != k && !apart(out[j], out_bytes, out[k], out_bytes)) return 0;
        }
    return 1;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* ADPCM (0xBC80)                                                                                                      */
/* ------------------------------------------------------------------------------------------------------------------ */
/* (r3..r6 = the voices' blocks, r7..r10 = where their samples go, r11..r14 = how many blocks each has). A block is 16 bytes:
 * predictor << 4 | shift, flags, 28 samples of 4 bits, the lower half of a byte first. y = d + f2 y2 + f1 y1, summed up in
 * this order; y1 and y2 of the first block are the two floats in front of the output. All four go on for as long as the
 * longest does, the others with what follows their blocks. */
static int decode_blocks(spu_context* c)
{
    int32_t blocks = (int32_t)r_u32(c, 11);
    for (uint32_t k = 12; k < 15; k++) if ((int32_t)r_u32(c, k) > blocks) blocks = (int32_t)r_u32(c, k);
    if (!blocks) return 1;
    if (blocks < 0 || blocks > 0x200) return 0;
    uint32_t in[4], out[4];
    if (!voices(c, in, 16 * (uint32_t)blocks, out, 112 * (uint32_t)blocks)) return 0;
    for (uint32_t k = 0; k < 4; k++) if (!apart(T_PREDICT, 256, out[k], 112 * (uint32_t)blocks)) return 0;

    vf last[4];
    for (uint32_t k = 0; k < 4; k++) last[k] = f_get(c->ls + out[k] - 16);
    turn_4(last);
    vf y2 = last[2], y1 = last[3];
    uint8_t* o0 = c->ls + out[0], * o1 = c->ls + out[1], * o2 = c->ls + out[2], * o3 = c->ls + out[3];
    const vi upper = _mm_set1_epi32((int)0xF0000000u);
    for (uint32_t b = 0; b < (uint32_t)blocks; b++) {
        /* no block makes 2^128 of numbers below 2^60. Handing back is fine here at any time: what was written so far is
         * written again. */
        if (UNLIKELY(!below(y2, 60) || !below(y1, 60))) return 0;
        vi q[4];
        vf f[4];
        uint32_t shift[4] ALIGNED;
        for (uint32_t k = 0; k < 4; k++) {
            q[k] = _mm_loadu_si128((const vi*)(const void*)(c->ls + in[k] + 16 * b));
            const uint32_t head = c->ls[in[k] + 16 * b];
            shift[k] = head & 15u;
            f[k] = f_get(c->ls + T_PREDICT + (head & 0xF0u));
        }
        turn_4(f);
        const vf f1 = f[0], f2 = f[1];
        /* byte i of all four voices side by side: a word for each i */
        const vi ab0 = _mm_unpacklo_epi8(q[0], q[1]), ab1 = _mm_unpackhi_epi8(q[0], q[1]), de0 = _mm_unpacklo_epi8(q[2], q[3]), de1 = _mm_unpackhi_epi8(q[2], q[3]);
        uint32_t bytes[16] ALIGNED;
        _mm_store_si128((vi*)(void*)bytes, _mm_unpacklo_epi16(ab0, de0));
        _mm_store_si128((vi*)(void*)(bytes + 4), _mm_unpackhi_epi16(ab0, de0));
        _mm_store_si128((vi*)(void*)(bytes + 8), _mm_unpacklo_epi16(ab1, de1));
        _mm_store_si128((vi*)(void*)(bytes + 12), _mm_unpackhi_epi16(ab1, de1));
        const vi by = _mm_load_si128((const vi*)(const void*)shift);
        const vf unit = _mm_set1_ps(1.0f / 32768.0f);
#if WIDE
        /* the four bits at the top of a word: 16 more places to the right, where the original has them in 16 bits */
        const vi right = _mm_add_epi32(by, _mm_set1_epi32(16));
#define SAMPLE(top) _mm_mul_ps(_mm_cvtepi32_ps(_mm_srav_epi32(top, right)), unit)
#else
        /* no shift by a register's lanes: times 2^(15 - shift), then 3 places to the right */
        uint32_t power[4] ALIGNED;
        for (uint32_t k = 0; k < 4; k++) power[k] = 0x8000u >> shift[k];
        const vi powers = _mm_load_si128((const vi*)(const void*)power);
#define SAMPLE(top) _mm_mul_ps(_mm_cvtepi32_ps(_mm_srai_epi32(_mm_mullo_epi32(_mm_srai_epi32(top, 28), powers), 3)), unit)
#endif
        for (uint32_t i = 2; i < 16; i += 2, o0 += 16, o1 += 16, o2 += 16, o3 += 16) {
            vf y[4];
            for (uint32_t k = 0; k < 2; k++) {
                /* a voice's byte to the top of its word */
                const vi v = _mm_shuffle_epi8(_mm_cvtsi32_si128((int)bytes[i + k]), _mm_setr_epi8(-1, -1, -1, 0, -1, -1, -1, 1, -1, -1, -1, 2, -1, -1, -1, 3));
                const vf d0 = SAMPLE(_mm_slli_epi32(v, 4)), d1 = SAMPLE(_mm_and_si128(v, upper));
                y2 = F_MAD(f1, y1, F_MAD(f2, y2, d0));
                y1 = F_MAD(f1, y2, F_MAD(f2, y1, d1));
                y[2 * k] = y2;
                y[2 * k + 1] = y1;
            }
            turn_4(y);
            f_put(o0, y[0]); f_put(o1, y[1]); f_put(o2, y[2]); f_put(o3, y[3]);
        }
#undef SAMPLE
    }
    return 1;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* 16 bit samples (0xBA80)                                                                                             */
/* ------------------------------------------------------------------------------------------------------------------ */
/* (r3..r6 = the voices' samples, r7..r10 = where the floats go, r11..r14 = how many): all four for as long as the longest */
static int decode_samples(spu_context* c)
{
    int32_t n = 0;
    for (uint32_t k = 11; k < 15; k++) { const int32_t m = (int32_t)(r_u32(c, k) & ~7u); if (k == 11 || m > n) n = m; }
    if (!n) return 1;
    if (n < 0 || n > 0x4000) return 0;
    uint32_t in[4], out[4];
    if (!voices(c, in, 2 * (uint32_t)n, out, 4 * (uint32_t)n)) return 0;
    const vi turn = _mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14);
    for (uint32_t k = 0; k < 4; k++) {
        const uint8_t* const x = c->ls + in[k];
        uint8_t* const y = c->ls + out[k];
        for (uint32_t i = 0; i < (uint32_t)n; i += 8) {
            const vi v = _mm_shuffle_epi8(_mm_loadu_si128((const vi*)(const void*)(x + 2 * i)), turn);
#if WIDE
            N_STORE(y + 4 * i, N_SWAP(N_MUL(_mm256_cvtepi32_ps(_mm256_cvtepi16_epi32(v)), N_ALL(1.0f / 32768.0f))));
#else
            const vf unit = _mm_set1_ps(1.0f / 32768.0f);
            _mm_storeu_ps((float*)(void*)(y + 4 * i), swap(_mm_mul_ps(_mm_cvtepi32_ps(_mm_cvtepi16_epi32(v)), unit)));
            _mm_storeu_ps((float*)(void*)(y + 4 * i + 16), swap(_mm_mul_ps(_mm_cvtepi32_ps(_mm_cvtepi16_epi32(_mm_unpackhi_epi64(v, v))), unit)));
#endif
        }
    }
    return 1;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* A volume that follows its target (0xC300)                                                                           */
/* ------------------------------------------------------------------------------------------------------------------ */
/* (r3 = in, r4 = out, r5 = how many, a multiple of 16, r6 = the last four volumes, r7 = target, r8, r9): from sample to
 * sample volume = volume * r9 + r8, but not past the target; out = in * volume. */
static int follow(spu_context* c)
{
    const uint32_t in = r_u32(c, 3), out = r_u32(c, 4), n = r_u32(c, 5), at = r_u32(c, 6), bytes = 4 * n;
    if (!n || (n & 15u) || n > 0x4000u || !in_ls(in, bytes) || !in_ls(out, bytes) || !in_ls(at, 16)) return 0;
    if (!(in == out || apart(in, bytes, out, bytes)) || !apart(at, 16, in, bytes) || !apart(at, 16, out, bytes)) return 0;
    vf now = f_get(c->ls + at);
    const vf target = r_all(c, 7), a = r_all(c, 8), m = r_all(c, 9), one = _mm_set1_ps(1.0f);
    if (!below(now, 30) || !below(target, 30) || !below(a, 30) || !below(m, 1) || _mm_movemask_ps(_mm_or_ps(_mm_cmpgt_ps(m, one), _mm_cmplt_ps(m, _mm_sub_ps(_mm_setzero_ps(), one))))) return 0;
    if (!tame(c->ls + in, bytes)) return 0;
    const vf past = follow_run(c->ls + in, c->ls + out, n, &now, target, a, m, 1);
    _mm_storeu_ps((float*)(void*)(c->ls + at), swap(now));
    r_put(c, 3, past);
    return 1;
}

SPU_NATIVE(jobmod_42f77b31ebf2_e80, 0xBA80, decode_samples)
SPU_NATIVE(jobmod_42f77b31ebf2_e80, 0xBC80, decode_blocks)
SPU_NATIVE(jobmod_42f77b31ebf2_e80, 0xBF80, resample_203)
SPU_NATIVE(jobmod_42f77b31ebf2_e80, 0xC300, follow)
SPU_NATIVE(jobmod_42f77b31ebf2_e80, 0xC780, filter_203)
SPU_NATIVE(jobmod_42f77b31ebf2_e80, 0xCB80, add_scaled)
SPU_NATIVE(jobmod_42f77b31ebf2_e80, 0xCD00, together_203)
SPU_NATIVE(jobmod_42f77b31ebf2_e80, 0xCE00, apart_203)

/* ------------------------------------------------------------------------------------------------------------------ */
/* The whole job: a sample that is played                                                                              */
/* ------------------------------------------------------------------------------------------------------------------ */
enum { FORMATS = 0x14620, IMAGE = 0x16E00 - 0x4000 };
enum { NO_DECODER = 3, BEFORE = 64, KEPT = 28 /* samples decoded and not played yet */ };

/* `blocks` ADPCM blocks -> 28 floats each, the two floats before out are the last two samples. Four samples at once: what the four
 * numbers of a block give by themselves, and what the last two samples before them add. */
static void adpcm(const uint8_t* in, float* out, uint32_t blocks, const uint8_t* predict)
{
    vf y = _mm_loadu_ps(out - 4);
    for (; blocks; blocks--, in += 16) {
        const uint32_t head = in[0];
        const float f1 = gf(predict + (head & 0xF0u)), f2 = gf(predict + (head & 0xF0u) + 4);
        const float h2 = f1 * f1 + f2, h3 = f1 * h2 + f2 * f1, h4 = f1 * h3 + f2 * h2;
        const vf a = _mm_setr_ps(f1, h2, h3, h4), b = _mm_mul_ps(_mm_set1_ps(f2), _mm_setr_ps(1.0f, f1, h2, h3));
        const vf c1 = _mm_set1_ps(f1), c2 = _mm_set1_ps(h2), c3 = _mm_set1_ps(h3), unit = _mm_set1_ps(1.0f / 32768.0f);
        const vi raw = _mm_srli_si128(_mm_loadu_si128((const vi*)(const void*)in), 2), low = _mm_set1_epi8(15), right = _mm_cvtsi32_si128(16 + (int)(head & 15u));
        const vi even = _mm_and_si128(raw, low), odd = _mm_and_si128(_mm_srli_epi16(raw, 4), low);
        vi n = _mm_unpacklo_epi8(even, odd);
        const vi rest = _mm_unpackhi_epi8(even, odd);
        for (uint32_t i = 0; i < 7; i++, out += 4) {
            const vf d = _mm_mul_ps(_mm_cvtepi32_ps(_mm_sra_epi32(_mm_slli_epi32(_mm_cvtepu8_epi32(n), 28), right)), unit);
            n = i == 3 ? rest : _mm_srli_si128(n, 4);
#define LATER(k) _mm_castsi128_ps(_mm_slli_si128(_mm_castps_si128(d), 4 * (k)))
            const vf own = q_mad(LATER(3), c3, q_mad(LATER(2), c2, q_mad(LATER(1), c1, d, 0), 0), 0);
#undef LATER
            y = q_mad(a, F_SPLAT(y, 3), q_mad(b, F_SPLAT(y, 2), own, 0), 0);
            _mm_storeu_ps(out, y);
        }
    }
}
static void pcm(const uint8_t* in, float* out, uint32_t n, uint32_t type)      /* n a multiple of 4 */
{
    const vi turn = _mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, -1, -1, -1, -1, -1, -1, -1, -1);
    if (type == 1)
        for (uint32_t i = 0; i < n; i += 4)
            _mm_storeu_ps(out + i, _mm_mul_ps(_mm_cvtepi32_ps(_mm_cvtepi16_epi32(_mm_shuffle_epi8(_mm_loadl_epi64((const vi*)(const void*)(in + 2 * i)), turn))), _mm_set1_ps(1.0f / 32768.0f)));
    else
        for (uint32_t i = 0; i < n; i += 4) _mm_storeu_ps(out + i, f_get(in + 4 * i));
}

/* states: 0 type, samples, loop's start, address, 0x10 end, loop's address (0 = none), times looped, place, 0x20 next address, 1 =
 * all decoded, blocks, buffer, 0x30 samples kept, of them used, decoded, pitch, 0x40 fraction, samples needed, whole part, 0x4C the
 * last 4 samples played and those kept, up to 0xCC */
static int source_setup(const sj_job* j, sj_voice* v, uint32_t module, const uint8_t* p, uint8_t* s)
{
    if (!p) return 1;
    uint32_t type = g32(p), samples = g32(p + 4);
    const uint32_t loop = g32(p + 8), last = g32(p + 12), ea = g32(p + 16);
    uint32_t loop_ea = g32(p + 20), size = g32(p + 24), wrong = 0;
    if (type >= NO_DECODER) return sj_no(v->nj, SJ_NO_SETTING, type, NO_DECODER);
    if (!ea || (ea & 15u)) { v->status |= SJ_NO_SOURCE; sj_wrong(v, module, 1, 4); return 1; }
    if (loop == ~0u) loop_ea = 0;
    else {
        const uint8_t* const f = sj_table(j, FORMATS + 32 * type);
        const uint32_t unit = g32(f + 12);
        const uint32_t bytes = (uint32_t)_mm_cvttss_si64(_mm_set_ss(m_mad(_mm_cvtss_f32(_mm_cvtsi64_ss(_mm_setzero_ps(), (int64_t)loop)), gf(f + 20), 0.5f)));
        if (size & (unit - 1)) {
            size &= -unit;
            if (type == 1) samples &= ~15u; else if (type == 2) samples &= ~3u; else wrong = 1;
        }
        if ((bytes & (unit - 1)) || bytes > size - unit) wrong = 2;
        /* (with a size that had to be rounded the second count is rounded, too) */
        if (last != g32(p + 4) && !(type && size != g32(p + 24))) wrong = 3; else if (loop_ea - ea != bytes) wrong = 5;
    }
    p32(s + 0x20, v->flags & SJ_START ? ea : g32(s + 0x20) + (ea - g32(s + 12)));
    p32(s, type); p32(s + 4, samples); p32(s + 8, loop); p32(s + 12, ea);
    p32(s + 16, ea + size); p32(s + 20, loop_ea);
    if (wrong) sj_wrong(v, module, 1, wrong);
    return 1;
}

/* the next samples of a voice at its pitch into y; heard = 0: only the place goes on. 0 = something does not add up */
static int source_sound(const sj_job* j, sj_voice* v, uint8_t* s, float* y, int heard)
{
    const uint32_t type = g32(s), total = g32(s + 4), loop = g32(s + 8), loop_ea = g32(s + 20);
    const uint8_t* const f = sj_table(j, FORMATS + 32 * type);
    if (type >= NO_DECODER || !g32(s + 12)) return sj_no(v->nj, SJ_NO_SETTING, type, g32(s + 12));
    const float per_block = gf(f), blocks_per = gf(f + 4), pitch = gf(s + 0x3C), place = gf(s + 0x40);
    const uint32_t log2 = g32(f + 16), in_block = (uint32_t)per_block;
    const int kept = (int)g32(s + 0x30);
    if (kept < 0 || kept > KEPT || !(pitch >= 0.0f && pitch <= 4.0f && place >= 0.0f && place < 2.0f) || !in_block || in_block > KEPT || log2 > 5) return sj_no(v->nj, SJ_NO_PLACE, (uint32_t)kept, m_word(pitch));

    /* what is needed and what of it is there */
    const float upto = m_mad((float)j->frames, pitch, place);
    const int whole = (int)upto, need = whole + (upto - (float)whole > pitch), take = need < kept ? need : kept;
    uint32_t ea = g32(s + 0x20), at = g32(s + 0x1C), times = g32(s + 0x18);
    const int over = !loop_ea && !(total > (uint32_t)take + at);
    int done = over, missing = need - take, decoded = 0;

    float room[BEFORE + 4 * SJ_FRAMES + 4 * KEPT + 16] ALIGNED;
    float* const x = room + BEFORE;
    for (int i = 0; i < take + 4; i++) x[i - take - 4] = gf(s + 0xBC - 4 * kept + 4 * i);
    if (missing > 0 && over) done = 1;
    else while (missing > 0) {
        int count = missing;
        done = over;
        if (!(total > at + (uint32_t)missing)) {
            count = (int)(total - at);
            done = 1;
            if (count <= 0) break;
        }
        const float part = (float)count * blocks_per;
        uint32_t blocks = (uint32_t)part;
        blocks += part > (float)blocks;
        const uint32_t got = blocks * in_block, bytes = blocks << log2;
        if ((uint32_t)decoded + got > 4 * SJ_FRAMES + 3 * KEPT) return sj_no(v->nj, SJ_NO_PLACE, (uint32_t)decoded, got);
        const uint8_t* const from = j->nj->read(j->nj, ea, bytes);
        if (!from) return sj_no(v->nj, SJ_NO_INPUT, ea, bytes);
        if (!type) adpcm(from, x + decoded, blocks, sj_table(j, T_PREDICT));
        else if (heard || (int)got <= missing + KEPT) pcm(from, x + decoded, got, type);
        ea += bytes; at += got; missing -= (int)got; decoded += (int)got;
        if (!(total > at) && loop_ea) { times++; at = loop; ea = loop_ea; done = over; }
        if (done) break;
    }
    if (missing > 0 && !done) return sj_no(v->nj, SJ_NO_PLACE, (uint32_t)missing, ea);

    /* what is kept for the next call */
    int used = take;
    if (take > 0 && need <= kept) {
        used = take - (need > whole);
        if (loop_ea && loop <= at && !(total - loop > in_block)) used = 0;
    }
    int left = kept - used;
    const int all_done = done || (g32(s + 0x24) & 1u);
    p32(s + 0x34, (uint32_t)take);
    if (need - decoded - take > 0) {
        if (!all_done) return sj_no(v->nj, SJ_NO_PLACE, (uint32_t)need, (uint32_t)decoded);
        memset(x + decoded, 0, 4 * (uint32_t)(need - decoded - take));
    }
    if (decoded && !all_done) {
        const int from = whole - take;
        if (left || from < 0 || decoded - from < 0 || decoded - from > KEPT) return sj_no(v->nj, SJ_NO_PLACE, (uint32_t)from, (uint32_t)left);
        left = decoded - from;
        for (int i = 0; i < left + 4; i++) pf(s + 0xCC - 4 * (left + 4) + 4 * i, x[from - 4 + i]);
        p32(s + 0x34, 0);
    }
    p32(s + 0x18, times); p32(s + 0x1C, at); p32(s + 0x20, ea);
    if (done) { p32(s + 0x24, g32(s + 0x24) | 1u); v->status &= ~(uint32_t)SJ_ON; }
    p32(s + 0x28, 0); p32(s + 0x2C, 0);
    p32(s + 0x30, (uint32_t)left); p32(s + 0x38, (uint32_t)decoded);
    p32(s + 0x44, (uint32_t)need); p32(s + 0x48, (uint32_t)whole);
    pf(s + 0x40, heard ? resample_run((const uint8_t*)(x - take - 3), sj_table(j, FACTORS), (uint8_t*)y, j->frames, pitch, place, 0) : upto - (float)whole);
    return 1;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The two plugins                                                                                                     */
/* ------------------------------------------------------------------------------------------------------------------ */
/* What both have: a soft limit, five filters (the last one only on the way to the loudspeakers), three sends, the loudspeakers.
 * Where their parameters and states lie: */
typedef struct layout { uint32_t p_limit, p_filter, p_band, p_send, p_how, p_pan, limit, filter, send, pan; } layout;
static const layout k_sampler = { 0x64, 0x70, 0xC0, 0x110, 0x128, 0x12C, 0x140, 0x170, 0x260, 0x290 };
static const layout k_submix = { 0, 0x0C, 0x60, 0xB0, 0xC8, 0xCC, 0, 0x30, 0x120, 0x150 };

static int voice_setup(const sj_job* j, sj_voice* v, const layout* l)
{
    if (!limit_setup(v, 0x3011E0D, sj_changed(v, 0x3011E0D, l->p_limit), l->limit)) return 0;
    for (uint32_t k = 0; k < 5; k++) {
        const uint32_t kind = 0x4016840 + (k << 24), band = 0x90114D6 + (k << 24);
        filter_setup(j, v, kind, sj_changed(v, kind, l->p_filter + 16 * k), l->filter + 0x30 * k);
        band_setup(j, v, band, sj_changed(v, band, l->p_band + 16 * k), l->filter + 0x30 * k);
    }
    for (uint32_t k = 0; k < 3; k++)
        if (v->port[2 + k].channels) gain_setup(j, v, 0xE013A27 + (k << 24), sj_changed(v, 0xE013A27 + (k << 24), l->p_send + 8 * k), l->send + 16 * k);
    if (!v->port[1].channels) return 1;
    pan_flags(v, sj_changed(v, 0x110198E1, l->p_how), l->pan);
    return pan_setup(j, v, 0x12013992, sj_changed(v, 0x12013992, l->p_pan), l->pan, &v->port[1]);
}
static int voice_heard(const sj_voice* v, const layout* l)
{
    for (uint32_t k = 0; k < 3; k++) if (v->port[2 + k].channels && gain_heard(v->S + l->send + 16 * k, v->S + l->send + 16 * k + 4, v->port[2 + k].to[0])) return 1;
    return v->port[1].channels && pan_heard(v->S + l->pan, &v->port[1]);
}
/* n voices with their sound in x; quiet = they have none, but their gains go on */
static void voices_out(const sj_job* j, sj_voice* const* v, float* const* x, uint32_t n, const layout* l, int quiet)
{
    if (!quiet) {
        for (uint32_t i = 0; i < n; i++) limit_sound(v[i]->S + l->limit, x[i], j->frames);
        filter_sound(j, v, n, l->filter, 4, x, j->frames);
    }
    for (uint32_t i = 0; i < n; i++)
        for (uint32_t k = 0; k < 3; k++)
            if (v[i]->port[2 + k].channels) gain_sound(j, v[i]->S + l->send + 16 * k, v[i]->S + l->send + 16 * k + 4, v[i]->port[2 + k].to[0], quiet ? NULL : x[i]);
    if (!quiet) filter_sound(j, v, n, l->filter + 4 * 0x30, 1, x, j->frames);
    for (uint32_t i = 0; i < n; i++)
        if (v[i]->port[1].channels) pan_sound(j, v[i]->S + l->pan, &v[i]->port[1], quiet ? NULL : x[i]);
}

enum { ENVELOPE = 0xD0 };
static int run_sampler(sj_job* j)
{
    for (uint32_t i = 0; i < j->n; i++) {
        sj_voice* const v = &j->v[i];
        if (sj_rests(v)) continue;
        const uint8_t* const pitch = sj_changed(v, 0x1017A7D, 0x1C);
        if (pitch) {
            sj_range(v, 0x1017A7D, 0, gf(pitch), -16.0f, 16.0f);
            if (!(v->status & SJ_BAD)) { const float x = gf(pitch) > 4.0f ? 4.0f : gf(pitch); pf(v->S + 0x3C, 0.0f > x ? 0.0f : x); }
        }
        if (!source_setup(j, v, 0x149E0, sj_changed(v, 0x149E0, 0), v->S)) return 0;
        if (!envelope_setup(j, v, sj_changed(v, 0x2016F1E, 0x20), ENVELOPE, 0x70)) return 0;
        if (!voice_setup(j, v, &k_sampler)) return 0;
    }
    if (!sj_settle(j)) return 1;
    float y[SJ_VOICES][SJ_FRAMES + 16] ALIGNED;
    sj_voice* v[SJ_VOICES];
    float* x[SJ_VOICES];
    uint32_t n = 0;
    for (uint32_t i = 0; i < j->n; i++) {
        sj_voice* const one = &j->v[i];
        if (sj_rests(one)) continue;
        const int shut = envelope_shut(one->S + ENVELOPE), heard = voice_heard(one, &k_sampler), rings = shut && heard && filter_rings(one, k_sampler.filter, 5);
        if (!source_sound(j, one, one->S, y[n], heard && !shut)) return 0;
        if (shut || !heard) memset(y[n], 0, 4 * j->frames);
        envelope_sound(one->S + ENVELOPE, y[n], y[n], j->frames);
        if (heard && (!shut || rings)) { v[n] = one; x[n] = y[n]; n++; continue; }
        filter_forget(one, k_sampler.filter, 5);
        if (heard) voices_out(j, &one, NULL, 1, &k_sampler, 1);
    }
    if (n) voices_out(j, v, x, n, &k_sampler, 0);
    return 1;
}
static int run_submix(sj_job* j)
{
    for (uint32_t i = 0; i < j->n; i++) {
        sj_voice* const v = &j->v[i];
        if (sj_rests(v)) continue;
        if (v->port[0].channels != 1 || !v->port[0].to[0]) return sj_no(j->nj, SJ_NO_CHANNELS, i, v->port[0].channels);
        if (!voice_setup(j, v, &k_submix)) return 0;
    }
    if (!sj_settle(j)) return 1;
    sj_voice* v[SJ_VOICES];
    float* x[SJ_VOICES];
    uint32_t n = 0;
    for (uint32_t i = 0; i < j->n; i++) {
        sj_voice* const one = &j->v[i];
        if (sj_rests(one)) continue;
        float* const in = one->port[0].to[0]->at;
        const int heard = voice_heard(one, &k_submix);
        const int quiet = !heard || (is_silent(in, j->frames) && !filter_rings(one, k_submix.filter, 5));
        if (!quiet) { v[n] = one; x[n] = in; n++; continue; }
        filter_forget(one, k_submix.filter, 5);
        if (heard) voices_out(j, &one, NULL, 1, &k_submix, 1);
    }
    if (n) voices_out(j, v, x, n, &k_submix, 0);
    return 1;
}

/* what the states are, for the checks */
#define FLOATS(from, to) [from ... (to) - 1] = WWS_DC_FLOAT
#define FILTERS(at) FLOATS((at), (at) + 0x24), FLOATS((at) + 0x30, (at) + 0x54), FLOATS((at) + 0x60, (at) + 0x84), FLOATS((at) + 0x90, (at) + 0xB4), FLOATS((at) + 0xC0, (at) + 0xE4)
static const uint8_t k_sampler_kinds[0x1000] = { FLOATS(0x3C, 0x44), FLOATS(0x4C, 0xCC), FLOATS(0xE0, 0x100), FILTERS(0x170), FLOATS(0x260, 0x2D0) };
static const uint8_t k_submix_kinds[0x1000] = { FILTERS(0x30), FLOATS(0x120, 0x190) };

static const sj_plugin k_play_sample = { 0x14AB0, 0xB0B8, 0xA9C0, run_sampler, k_sampler_kinds, 0x170, 5 };
static const sj_plugin k_mix_buss = { 0x14820, 0xA1F8, 0x9D00, run_submix, k_submix_kinds, 0x30, 5 };
static int run(wws_njob* nj)
{
    static const sj_plugin* const plugins[] = { &k_play_sample, &k_mix_buss };
    return sj_run(nj, plugins, 2, IMAGE, NULL);
}

SOUND_JOB(jobmod_42f77b31ebf2_e80, "sound voices", run)
