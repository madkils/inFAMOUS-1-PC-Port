/* short_frames.h -- what four of the game's jobs do wrong in frames shorter than 1/60 s, and the arithmetic that puts it right.
 *
 *   particles  a particle's velocity and angle are kept as half floats, 11 bits, and what does not fit is cut off, once a frame.
 *              The shorter the frame, the smaller what it adds: at 240 frames a second a speed of 300 gains nothing from a pull of
 *              50 per second squared (0.21 a frame, its last bit is 0.25), and a slow turn stops. Here chance decides whether the
 *              last bit goes up, with the part that is cut off as its share: right on average, whatever the frame.
 *              And a wind zone (embers and smoke on roofs, at a pump, behind the train) adds an amount to the velocity once a step, whatever
 *              the step's length, and near a plane turns a share of it along the plane: twice as strong at 60 a second as at 30, ten
 *              times at 300. Here both go with the length of the step, from 1/30 s down.
 *   arcs       the same for the place of the texture that runs along an electric arc: one that runs back to 0 is too fast, one that
 *              runs away from 0 too slow, and below 0.12 a second it stops half way at 240 frames a second.
 *   cars       a car that is slower than 1 unit a second stands. From rest it comes above that only if it gains 1 in one frame:
 *              with less than 240 per second squared never at 240 frames a second. Here the bound goes with the frame's length.
 *   chains     hair, straps and cables hang and swing differently with the frame's length: natives/spu/anim_chain.c has the whole of it,
 *              only the word is read here.
 *
 * In frames of 1/60 s and longer all but `chains` and the wind are the game's, bit for bit (the wind: 1/30 s), and while jobs are
 * recorded or replayed always.
 * PS3_PC_FRAME_TIME has the words, with the ones of natives/main/frame_time.cpp; not set: all on. No game in here:
 * natives/spu/tests/test_short_frames.c */
#ifndef NATIVES_SPU_SHORT_FRAMES_H
#define NATIVES_SPU_SHORT_FRAMES_H

#include <immintrin.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define SHORT_FRAME (1.0f / 63.0f)      /* (60 a second as they are measured, a little early, still count as 1/60 s) */

/* is this word among the names of PS3_PC_FRAME_TIME? For a file's constructor */
static inline int short_frames_word(const char* name)
{
    const char* p = getenv("PS3_PC_FRAME_TIME");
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

static inline int short_frame(float seconds) { return seconds > 0.0f && seconds < SHORT_FRAME; }

/* Four times 13 random bits in each of four lanes, from anything that differs from particle to particle and from frame to frame.
 * Added to a float's bits before the last 13 are cut off: a carry comes with the probability of the part that is lost, and a number
 * that loses nothing stays what it is. */
static inline void short_frame_chances(__m128i seed, __m128i r[4])
{
    __m128i h = _mm_mullo_epi32(seed, _mm_set1_epi32((int)0x9E3779B1u));
    h = _mm_mullo_epi32(_mm_xor_si128(h, _mm_srli_epi32(h, 15)), _mm_set1_epi32((int)0x85EBCA77u));
    h = _mm_xor_si128(h, _mm_srli_epi32(h, 13));
    const __m128i g = _mm_mullo_epi32(h, _mm_set1_epi32((int)0xC2B2AE3Du)), low = _mm_set1_epi32(0x1FFF);
    r[0] = _mm_srli_epi32(h, 19);
    r[1] = _mm_and_si128(_mm_srli_epi32(h, 6), low);
    r[2] = _mm_srli_epi32(g, 19);
    r[3] = _mm_and_si128(_mm_srli_epi32(g, 6), low);
}

/* one number of its own: v with chance added to the bits that are cut off next */
static inline __m128 short_frame_fair(__m128 v, uint32_t seed)
{
    __m128i r[4];
    short_frame_chances(_mm_set1_epi32((int)seed), r);
    return _mm_castsi128_ps(_mm_add_epi32(_mm_castps_si128(v), r[0]));
}

/* a step as a part of one of 1/30 s, for what is an amount per step; 1 from 1/30 s on (as measured, a little early), nothing while time stands:
 * the job also runs in a pause, to draw, and would push as often as there are pictures until the pause is over */
static inline float short_frame_part(float seconds) { return seconds >= 0.0299f ? 1.0f : seconds > 0.0f ? seconds * 30.0f : 0.0f; }
/* what is left after it of something of which `share` (0..1) is left after 1/30 s: share ^ part, right to 1 in 10000 */
static inline __m128 short_frame_left(__m128 share, float part)
{
    const __m128i bits = _mm_castps_si128(share);
    const __m128 one = _mm_set1_ps(1.0f), m = _mm_or_ps(_mm_castsi128_ps(_mm_and_si128(bits, _mm_set1_epi32(0x007FFFFF))), one);
    __m128 p = _mm_add_ps(_mm_mul_ps(m, _mm_set1_ps(-3.4436006e-2f)), _mm_set1_ps(3.1821337e-1f));
    p = _mm_add_ps(_mm_mul_ps(p, m), _mm_set1_ps(-1.2315303f));
    p = _mm_add_ps(_mm_mul_ps(p, m), _mm_set1_ps(2.5988452f));
    p = _mm_add_ps(_mm_mul_ps(p, m), _mm_set1_ps(-3.3241990f));
    p = _mm_add_ps(_mm_mul_ps(p, m), _mm_set1_ps(3.1157899f));
    const __m128 octaves = _mm_add_ps(_mm_mul_ps(p, _mm_sub_ps(m, one)), _mm_cvtepi32_ps(_mm_sub_epi32(_mm_srli_epi32(bits, 23), _mm_set1_epi32(127))));
    const __m128 x = _mm_mul_ps(octaves, _mm_set1_ps(part));
    const __m128i whole = _mm_cvtps_epi32(_mm_sub_ps(x, _mm_set1_ps(0.5f)));
    const __m128 f = _mm_sub_ps(x, _mm_cvtepi32_ps(whole));
    __m128 q = _mm_add_ps(_mm_mul_ps(f, _mm_set1_ps(1.8775767e-3f)), _mm_set1_ps(8.9893397e-3f));
    q = _mm_add_ps(_mm_mul_ps(q, f), _mm_set1_ps(5.5826318e-2f));
    q = _mm_add_ps(_mm_mul_ps(q, f), _mm_set1_ps(2.4015361e-1f));
    q = _mm_add_ps(_mm_mul_ps(q, f), _mm_set1_ps(6.9315308e-1f));
    q = _mm_add_ps(_mm_mul_ps(q, f), one);
    q = _mm_mul_ps(q, _mm_castsi128_ps(_mm_slli_epi32(_mm_add_epi32(whole, _mm_set1_epi32(127)), 23)));
    return _mm_and_ps(_mm_min_ps(q, one), _mm_cmpgt_ps(share, _mm_set1_ps(1.0e-30f)));
}

/* the speed below which a car stands */
static inline float short_frame_least_speed(float seconds) { return short_frame(seconds) ? seconds * 60.0f : 1.0f; }

#endif
