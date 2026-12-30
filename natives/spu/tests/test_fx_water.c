/* The water job (../jobmod_0308a0f1346d.c) on waves made up here, against sums done the long way; fake_job.h says how to build it. */
#define NATIVE_IMAGE_jobmod_0308a0f1346d_e4e10 1
#define FAKE_JOB_SPU_CALLS 1
#define FAKE_JOB_CHANNELS 1
#include "fake_job.h"
#include "../jobmod_0308a0f1346d.c"

enum { STATE_BYTES = 0x4010 };
static uint32_t s_state, s_result, s_texture;
static int step_water(uint32_t split)
{
    fake_job f;
    const uint32_t top = g_top;
    fake_begin(&f, 1, s_result, 0);
    if (split) { fake_piece(&f, s_state, split); fake_piece(&f, s_state + split, STATE_BYTES - split); }
    f.nj.buf[0].used = f.nj.buf[0].load = 1;
    f.nj.buf[0].ea = s_state;
    f.nj.buf[0].size = STATE_BYTES;
    const int done = split ? fake_run(&f, &g_job) : fake_job_run(&f, &g_job);
    g_top = top;
    return done;
}
static uint32_t offset_of(uint32_t row, uint32_t column) { return (row * WAVES + column) * 4; }
/* part 0 (b) or 1 (a) of the texel at a row and a column of a level of `size` x `size` */
static float texel(uint32_t level, uint32_t row, uint32_t column, uint32_t part)
{
    uint32_t at = 0, i = 0;
    for (uint32_t k = 0, n = TEXELS * 4; k < level; k++, n >>= 2) at += n;
    for (uint32_t b = 0; b < 6; b++) i |= (row >> b & 1) << 2 * b | (column >> b & 1) << (2 * b + 1);
    return (float)G16(s_texture + at + 4 * i + 2 * part);
}

int main(void)
{
    s_state = take_ea(STATE_BYTES); s_result = take_ea(STATE_SAVED); s_texture = take_ea(LEVELS + 12);
    memset(at_ea(s_state), 0, STATE_BYTES);
    P32(s_state + S_TEXTURE, s_texture);
    PF(s_state + S_TIME_STEP, 1.0f / 60.0f);

    /* no waves: flat */
    CHECK(step_water(0), "it runs");
    CHECK(g_puts == 4 && g_put_bytes == LEVELS + STATE_SAVED && g_adds == 0, "written once: %u, %u", g_puts, g_put_bytes);
    for (uint32_t i = 0; i < LEVELS; i += 2) if (G16(s_texture + i) != 32768) { CHECK(0, "flat water: %u at %u", G16(s_texture + i), i); break; }

    /* a few waves, against the sum over all of them at each place */
    static const struct { uint32_t row, column; float amplitude, phase; } wave[] = {
        { 3, 5, 0.9f, 1.0f }, { 60, 2, 1.7f, -2.5f }, { 0, 7, 2.0f, 3.14f }, { 31, 9, 0.4f, 0.3f }, { 12, 31, 0.3f, -0.1f },
    };
    enum { N = sizeof wave / sizeof wave[0] };
    for (uint32_t i = 0; i < N; i++) {
        PF(s_state + S_PHASE + offset_of(wave[i].row, wave[i].column), wave[i].phase);
        PF(s_state + S_AMPLITUDE + offset_of(wave[i].row, wave[i].column), wave[i].amplitude);
    }
    CHECK(step_water(0), "it runs");
    double phase[N], worst = 0;
    for (uint32_t i = 0; i < N; i++) {
        const double ky = (wave[i].row < 32 ? (double)wave[i].row : (double)wave[i].row - 64) * 0.00628318531, kx = wave[i].column * 0.00628318531;
        const double w = 25 * sqrt(sqrt(kx * kx + ky * ky)) * ((wave[i].row + wave[i].column) & 1 ? 1 : -1);
        phase[i] = wave[i].phase + w / 60.0;
        const double got = GF(s_result + offset_of(wave[i].row, wave[i].column)), off = remainder(got - phase[i], 6.283185307);
        CHECK(fabs(off) < 3e-6 && fabs(got) < 3.15, "phase %u: %g, not %g", i, got, phase[i]);
    }
    for (uint32_t y = 0; y < 64; y++)
        for (uint32_t x = 0; x < 64; x++) {
            double a = 0, b = 0;
            for (uint32_t i = 0; i < N; i++) {              /* a wave's slope */
                const double n = wave[i].row < 32 ? (double)wave[i].row : (double)wave[i].row - 64;
                const double s = wave[i].amplitude * 0.00628318531 * sin(phase[i] - 6.283185307 / 64 * (n * y + (double)wave[i].column * x));
                a += s * n;
                b += s * wave[i].column;
            }
            const double per = 32767 / sqrt(1 + a * a + b * b);
            worst = fmax(worst, fmax(fabs(texel(0, y, x, 1) - (32768 - a * per)), fabs(texel(0, y, x, 0) - (32768 - b * per))));
        }
    CHECK(worst < 1.5, "the normals are off by %g", worst);
    for (uint32_t level = 1, size = 32; size; level++, size >>= 1)
        for (uint32_t i = 0; i < size * size; i++)
            for (uint32_t part = 0; part < 2; part++) {
                const uint32_t y = i / size, x = i % size;
                const float mean = floorf((texel(level - 1, 2 * y, 2 * x, part) + texel(level - 1, 2 * y + 1, 2 * x, part) + texel(level - 1, 2 * y, 2 * x + 1, part) +
                                           texel(level - 1, 2 * y + 1, 2 * x + 1, part)) / 4);
                if (texel(level, y, x, part) != mean) { CHECK(0, "level %u at %u: %g, not %g", level, i, texel(level, y, x, part), mean); i = size * size; break; }
            }

    /* a state in two pieces gives the same */
    static uint8_t first[LEVELS];
    memcpy(first, at_ea(s_texture), LEVELS);
    CHECK(step_water(0x1000) && !memcmp(first, at_ea(s_texture), LEVELS), "two pieces");

    /* what it leaves to the older way: nothing is written */
    PF(s_state + S_AMPLITUDE + 16, 600.0f);
    CHECK(!step_water(0) && g_puts == 0, "a huge amplitude");
    P32(s_state + S_AMPLITUDE + 16, 0x7FC00000);
    CHECK(!step_water(0) && g_puts == 0, "no number");
    PF(s_state + S_AMPLITUDE + 16, 0.0f);
    PF(s_state + S_TIME_STEP, 100.0f);
    CHECK(!step_water(0) && g_puts == 0, "a long step");
    PF(s_state + S_TIME_STEP, 0.01f);
    P32(s_state + S_TEXTURE, 0);
    CHECK(!step_water(0) && g_puts == 0, "no texture");
    return fake_end("water");
}
