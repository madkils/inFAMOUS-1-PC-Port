/* The water's waves 30 times a second and textures in between (water_steps.cpp; natives/spu/tests/test_fx_water_between.c).
 *
 * Time decides, not the number of pictures. The newest texture is of a moment up to 1/30 s ahead of the picture; what is shown lies between it and the
 * one before it, at the picture's own moment. So the waves are neither late nor do they jump, and they go at the same speed at every rate.
 * The fastest wave turns by 0.44 of a radian in 1/30 s: a value in between is off by 2.4 % of that wave's height at most.
 * Below about 50 pictures a second nothing would be saved: then each picture has its own texture, as before.
 *
 * C and C++, no engine: the host test builds it alone. */
#pragma once
#include <emmintrin.h>
#include <stdint.h>

#define WATER_STEP (1.0 / 30.0)
#define WATER_LONGEST 8.0                   /* s: water that nobody saw for longer goes on from there; nobody can tell */

typedef struct {
    double ahead;                           /* how far the newest texture is ahead of the picture, in seconds; below 0: behind */
    double span;                            /* from the one before it to the newest */
    double picture;                         /* how long a picture is, smoothed */
    int between;                            /* are there textures in between? */
} water_clock;

/* a picture of dt seconds begins */
static inline void water_goes_on(water_clock* w, double dt)
{
    if (!(dt > 0.0 && dt < 1000.0)) return;                      /* (it stands still, or is no number) */
    w->ahead -= dt;
    if (dt < 0.25) w->picture += (w->picture > 0.0 ? 0.1 : 1.0) * (dt - w->picture);
    if (WATER_STEP > 1.7 * w->picture) w->between = 1;
    else if (WATER_STEP < 1.58 * w->picture) w->between = 0;
}
static inline int water_is_due(const water_clock* w) { return w->ahead < -1.0e-6; }
/* The waves are due: how many seconds to move them on. `ahead_too`: a texture for later is of use, there is one to begin from. */
static inline double water_ask(water_clock* w, int ahead_too)
{
    double late = -w->ahead;
    if (late < 0.0) late = 0.0;
    if (late > WATER_LONGEST) late = WATER_LONGEST;
    if (ahead_too && w->between && late < WATER_STEP) {
        w->span = WATER_STEP;
        w->ahead = WATER_STEP - late;
        return WATER_STEP;
    }
    w->span = late;
    w->ahead = 0.0;
    return late;
}
/* where the picture is between the two textures: 0 the older one, 65536 the newest; even */
static inline uint32_t water_place(const water_clock* w)
{
    if (!(w->span > 0.0) || w->ahead <= 0.0) return 65536;
    const double at = 1.0 - w->ahead / w->span;
    return at <= 0.0 ? 0 : (uint32_t)(at * 32768.0 + 0.5) * 2;
}

/* numbers of 16 bits as the PS3 stores them, `bytes` (a multiple of 4) of them, 16-byte aligned: between `a` and `b` */
static inline __m128i water_mix8(__m128i a, __m128i b, __m128i of_a, __m128i of_b)
{
    a = _mm_or_si128(_mm_slli_epi16(a, 8), _mm_srli_epi16(a, 8));
    b = _mm_or_si128(_mm_slli_epi16(b, 8), _mm_srli_epi16(b, 8));
    const __m128i v = _mm_add_epi16(_mm_mulhi_epu16(a, of_a), _mm_mulhi_epu16(b, of_b));
    return _mm_or_si128(_mm_slli_epi16(v, 8), _mm_srli_epi16(v, 8));
}
static inline void water_mix(uint8_t* to, const uint8_t* a, const uint8_t* b, uint32_t place, uint32_t bytes)
{
    if (place == 0 || place >= 65536) {
        __builtin_memcpy(to, place ? b : a, bytes);
        return;
    }
    const __m128i of_b = _mm_set1_epi16((short)place), of_a = _mm_set1_epi16((short)(65536 - place));
    uint32_t i = 0;
    for (; i + 16 <= bytes; i += 16)
        _mm_store_si128((__m128i*)(to + i), water_mix8(_mm_load_si128((const __m128i*)(a + i)), _mm_load_si128((const __m128i*)(b + i)), of_a, of_b));
    for (; i + 4 <= bytes; i += 4) {
        int x, y;
        __builtin_memcpy(&x, a + i, 4); __builtin_memcpy(&y, b + i, 4);
        const int v = _mm_cvtsi128_si32(water_mix8(_mm_cvtsi32_si128(x), _mm_cvtsi32_si128(y), of_a, of_b));
        __builtin_memcpy(to + i, &v, 4);
    }
}
