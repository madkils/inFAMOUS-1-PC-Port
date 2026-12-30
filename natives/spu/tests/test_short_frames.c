/* What ../short_frames.h puts right, at 30, 60, 120 and 240 frames a second: one second of a particle's velocity and angle, kept as the
 * particle job keeps them, of an arc's texture, and a car that starts. No game.
 *   clang -std=gnu17 -O1 -msse4.2 -D_CRT_SECURE_NO_WARNINGS natives/spu/tests/test_short_frames.c -o t.exe && t.exe */
#include "../short_frames.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>

static int s_fails;
#define CHECK(c, ...) do { const int c_ = (c); printf("  [%s] ", c_ ? "ok" : "FAIL"); printf(__VA_ARGS__); printf("\n"); s_fails += !c_; } while (0)
static const int kRates[] = { 30, 60, 120, 240 };

/* a float that has been a half float: the last 13 bits are gone (numbers of 2^-14 and more) */
static __m128 kept(__m128 v, __m128i chance) { return _mm_castsi128_ps(_mm_and_si128(_mm_add_epi32(_mm_castps_si128(v), chance), _mm_set1_epi32((int)0xFFFFE000u))); }

/* the mean of 400 particles after a second: they start at `from` and get `more` a second */
static float after_a_second(float from, float more, int fps, int fair, float* apart)
{
    const float dt = 1.0f / (float)fps;
    const int on = fair && short_frame(dt);
    double sum = 0.0, squares = 0.0;
    for (int n = 0; n < 100; n++) {
        __m128 v = kept(_mm_set1_ps(from), _mm_setzero_si128());
        for (int i = 0; i < fps; i++) {
            __m128i r[4] = { _mm_setzero_si128(), _mm_setzero_si128(), _mm_setzero_si128(), _mm_setzero_si128() };
            if (on) short_frame_chances(_mm_add_epi32(_mm_set_epi32(4 * n + 3, 4 * n + 2, 4 * n + 1, 4 * n), _mm_set1_epi32((i * 1440 / fps) << 16)), r);
            v = kept(_mm_add_ps(v, _mm_set1_ps(more * dt)), r[n & 3]);
        }
        float f[4];
        _mm_storeu_ps(f, v);
        for (int k = 0; k < 4; k++) { sum += f[k]; squares += (double)f[k] * f[k]; }
    }
    const double mean = sum / 400.0, var = squares / 400.0 - mean * mean;
    *apart = (float)sqrt(var > 0.0 ? var : 0.0);
    return (float)mean;
}

/* how far the texture of an arc has run in a second, as the arcs job keeps its place: only the fraction, a half float. The mean of 400 arcs */
static float run_of_texture(float start, float speed, int fps, int fair)
{
    const float dt = 1.0f / (float)fps;
    double sum = 0.0;
    for (uint32_t n = 0; n < 400; n++) {
        float place = start;
        for (int i = 0; i < fps; i++) {
            const float moved = place - speed * dt;
            __m128 v = _mm_set_ss(moved - (float)(int)moved);
            if (fair && short_frame(dt)) v = short_frame_fair(v, n * 0x9E37u + 112u * n + ((uint32_t)(i * 1440 / fps) << 16));
            const float next = _mm_cvtss_f32(kept(v, _mm_setzero_si128()));
            float step = next - place;                      /* (what was taken off to keep the fraction, put back) */
            if (step > 0.5f) step -= 1.0f;
            if (step < -0.5f) step += 1.0f;
            sum += step;
            place = next;
        }
    }
    return (float)(sum / 400.0);
}

/* cm/s of a car after a second that gains `gas` per second squared from rest */
static float car(float gas, int fps, int ours)
{
    const float dt = 1.0f / (float)fps, least = ours ? short_frame_least_speed(dt) : 1.0f;
    float v = 0.0f;
    for (int i = 0; i < fps; i++) { v += gas * dt; if (least > fabsf(v)) v = 0.0f; }
    return v;
}

int main(void)
{
    static const struct { const char* what; float from, more, bound; } kinds[] = {
        { "smoke that rises faster and faster, 300 + 50 t", 300.0f, 50.0f, 2.0f },
        { "sparks that fall, -600 - 980 t", -600.0f, -980.0f, 6.0f },
        { "dust that slows down, 300 - 100 t", 300.0f, -100.0f, 2.0f },
        { "a slow turn, 2 + 0.3 t radians", 2.0f, 0.3f, 0.01f },
        { "a slow turn back, 3 - 0.3 t radians", 3.0f, -0.3f, 0.01f } };
    for (unsigned k = 0; k < sizeof kinds / sizeof kinds[0]; k++) {
        printf("%s\n", kinds[k].what);
        for (int i = 0; i < 4; i++) {
            float none, apart;
            const float want = kinds[k].from + kinds[k].more, game = after_a_second(kinds[k].from, kinds[k].more, kRates[i], 0, &none), here = after_a_second(kinds[k].from, kinds[k].more, kRates[i], 1, &apart);
            CHECK(kRates[i] <= 60 ? here == game : fabsf(here - want) < kinds[k].bound && apart < 4.0f * kinds[k].bound,
                  "%3d a second: the game %9.3f, here %9.3f (+- %.3f), without rounding %9.3f", kRates[i], (double)game, (double)here, (double)apart, (double)want);
        }
    }
    {
        __m128i r[4];
        float f[4];
        int same = 1;
        for (int i = 0; i < 1000; i++) {
            short_frame_chances(_mm_set1_epi32(i * 77), r);
            const __m128 v = _mm_set_ps(300.25f, -0.0f, 0.0f, -2.5f);      /* all of them half floats */
            _mm_storeu_ps(f, _mm_sub_ps(kept(v, r[i & 3]), v));
            same &= f[0] == 0.0f && f[1] == 0.0f && f[3] == 0.0f;
            for (int n = 0; n < 4; n++) same &= _mm_movemask_epi8(_mm_cmpgt_epi32(r[n], _mm_set1_epi32(0x1FFF))) == 0 && _mm_movemask_epi8(_mm_cmplt_epi32(r[n], _mm_setzero_si128())) == 0;
        }
        CHECK(same, "what is a half float already stays what it is");
    }
    printf("the texture along an arc, how far it runs in a second\n");
    static const float runs[][2] = { { 0.0f, 1.0f }, { 0.0f, -1.0f }, { 0.75f, 0.2f }, { 0.5f, -0.1f }, { 0.0f, 5.0f } };       /* from, speed */
    for (int k = 0; k < 5; k++)
        for (int i = 0; i < 4; i++) {
            const float want = -runs[k][1], game = run_of_texture(runs[k][0], runs[k][1], kRates[i], 0), here = run_of_texture(runs[k][0], runs[k][1], kRates[i], 1);
            CHECK(kRates[i] <= 60 ? here == game : fabsf(here - want) < 0.003f, "from %.2f, %3d a second: the game %7.4f, here %7.4f, without rounding %7.4f", (double)runs[k][0], kRates[i], (double)game, (double)here, (double)want);
        }
    {
        static const int rates[] = { 30, 60, 120, 144, 240, 300 };
        float most = 0.0f;
        for (int r = 0; r < 6; r++)
            for (int i = 0; i <= 1000; i++) {
                const float share = (float)i / 1000.0f, part = short_frame_part(1.0f / (float)rates[r]);
                const float is = _mm_cvtss_f32(short_frame_left(_mm_set1_ps(share), part)), off = fabsf(is - powf(share, part));
                if (off > most) most = off;
            }
        CHECK(most < 1.0e-4f, "what is left of a share after a part of 1/30 s: %.6f beside it at most", (double)most);
        CHECK(short_frame_part(1.0f / 30.0f) == 1.0f && short_frame_part(0.0f) == 0.0f && _mm_cvtss_f32(short_frame_left(_mm_set1_ps(0.3f), 0.0f)) == 1.0f && fabsf(short_frame_part(1.0f / 300.0f) - 0.1f) < 1e-6f, "a step of 1/30 s is whole, one of 1/300 s a tenth, one without time nothing");
    }
    printf("cars that start, speed after a second\n");
    static const float gas[] = { 100.0f, 200.0f, 1000.0f };
    for (int g = 0; g < 3; g++)
        for (int i = 0; i < 4; i++) {
            const float was = car(gas[g], kRates[i], 0), is = car(gas[g], kRates[i], 1);
            CHECK(fabsf(is - gas[g]) < 0.1f && (kRates[i] > 60 || was == is), "gains %4.0f, %3d a second: the game %6.1f, here %6.1f", (double)gas[g], kRates[i], (double)was, (double)is);
        }
    CHECK(fabsf(car(300.0f, 1000, 1) - 300.0f) < 0.1f && car(300.0f, 1000, 0) == 0.0f, "gains 300, 1000 a second: the game 0, here 300");
    printf(s_fails ? "%d FAILED\n" : "all ok\n", s_fails);
    return s_fails != 0;
}
