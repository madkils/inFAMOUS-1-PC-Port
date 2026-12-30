/* The arcs job (../jobmod_153e826b5ad3.c) on settings made up here; fake_job.h says how to build it. */
#define NATIVE_IMAGE_jobmod_153e826b5ad3_e64e0 1
#include "fake_job.h"
#include "../jobmod_153e826b5ad3.c"

typedef struct { uint32_t e, state, points, points_end, points_cursor, records, records_end, records_cursor, births; } world_t;
static world_t make_world(float wide)
{
    world_t w;
    w.e = take_ea(SETTINGS); w.state = take_ea(0xC0);
    w.points = take_ea(0x20000); w.points_end = w.points + 0x20000; w.points_cursor = take_ea(4); P32(w.points_cursor, w.points);
    w.records = take_ea(0x20000); w.records_end = w.records + 0x20000; w.records_cursor = take_ea(4); P32(w.records_cursor, w.records);
    w.births = take_ea(16 + 64 + 16);
    memset(at_ea(w.e), 0, SETTINGS);
    fake_view(w.e, 100000, 1.0f / 60.0f, wide, w.points_cursor, w.points_end, w.records_cursor, w.records_end);
    PF(w.e + E_SIZE_CURVE, 1.0f); PF(w.e + E_ALPHA_CURVE, 1.0f);
    PF(w.e + E_FADE_FROM, 10000.0f); PF(w.e + E_FADE_TO, 20000.0f);
    PF(w.e + E_LIFE, 0.5f); PF(w.e + E_LIFE + 4, 1.0f);
    PF(w.e + E_WIDTH_CURVE, 4.0f);
    PF(w.e + E_SWING_SIZE, 1.0f); PF(w.e + E_SWING_SIZE + 4, 1.0f);
    PF(w.e + E_CHILD_ANGLE, 0.5f); PF(w.e + E_CHILD_ANGLE + 4, 1.0f);
    PF(w.e + E_CHILD_COS, cosf(0.5f)); PF(w.e + E_CHILD_COS + 4, cosf(1.0f));
    PF(w.e + E_CHILD_SIZE, 0.5f); PF(w.e + E_CHILD_SIZE + 4, 0.75f);
    PF(w.e + E_CHILD_REACH, 0.2f); PF(w.e + E_CHILD_REACH + 4, 0.4f);
    PF(w.e + E_CHILD_LIFE, 0.2f); PF(w.e + E_CHILD_LIFE + 4, 0.3f);
    PF(w.e + E_STEP, 0.8f); PF(w.e + E_STEP + 4, 1.2f);
    PF(w.e + E_TAPER_FROM, 0.1f); PF(w.e + E_TAPER_TO, 0.9f);
    PF(w.e + E_BEND, 0.7f); PF(w.e + E_REPEAT, 3.0f);
    for (uint32_t i = 0; i < 12; i++) at_ea(w.e + E_KEYS)[i] = (uint8_t)(20 * i);
    at_ea(w.e + E_KEY_COUNT)[0] = 3;
    for (uint32_t i = 0; i < 3; i++) PF(w.e + E_PLACE + 20 * i, 1.0f);
    PF(w.e + E_LINE + 0, 500.0f); PF(w.e + E_LINE + 12, 900.0f); PF(w.e + E_LINE + 16, 300.0f);
    PF(w.e + E_LINE + 24, 100.0f); PF(w.e + E_LINE + 32, 300.0f);                     /* out: up and on, in: on */
    PF(w.e + E_LINE + 36, 200.0f);
    P32(w.e + E_SEED, 1234567);
    at_ea(w.births)[0] = 100; at_ea(w.births)[1] = 200;
    return w;
}
/* one step; the state goes back into the settings, as the game does it for the next frame */
static int step_world(world_t* w, uint32_t born)
{
    fake_job f;
    const uint32_t top = g_top, count = at_ea(w->e + E_COUNT)[0], arcs = G32(w->e + E_ARCS_AT);
    at_ea(w->e + E_BORN)[0] = (uint8_t)born;
    fake_begin(&f, 1, w->state, 0);
    fake_piece(&f, w->e, SETTINGS);
    if (born) fake_piece(&f, w->births, 16);
    if (count) fake_piece(&f, arcs, count * ARC);
    const int done = fake_run(&f, &g_job);
    if (done) memcpy(at_ea(w->e + E_PLACE), at_ea(w->state), 0xC0);
    g_top = top;
    return done;
}

int main(void)
{
    world_t w = make_world(4000.0f);
    CHECK(step_world(&w, 20), "the job runs");
    const uint32_t e = w.e;
    CHECK(at_ea(e + E_COUNT)[0] == 20 && at_ea(e + E_ALIVE)[0] == 20 && at_ea(e + E_BORN)[0] == 0, "20 are born: %u, %u live", at_ea(e + E_COUNT)[0], at_ea(e + E_ALIVE)[0]);
    CHECK(G16(e + E_POINTS) == 20 * 22, "all points: %u", G16(e + E_POINTS));
    CHECK(G32(e + E_POINTS_AT) == w.points && G32(e + E_ARCS_AT) == w.records, "where they went");
    CHECK(G32(w.points_cursor) == w.points + ((20 * 22 * 28 + 15) & ~15) && G32(w.records_cursor) == w.records + 20 * 112, "the cursors");
    CHECK(g_puts == 3 && g_adds == 2, "%u puts, %u adds", g_puts, g_adds);
    float jag = 0.0f;
    for (uint32_t i = 0; i < 20; i++) {
        const uint32_t p = w.points + i * 22 * 28, a = w.records + 112 * i;
        const float life = (float)(int32_t)(G32(a + A_DEATH) - G32(a + A_BIRTH)) / 1440.0f;
        CHECK(life >= 0.499f && life <= 1.001f && at_ea(a + A_POINTS)[0] == 22 && at_ea(a + A_KEY)[0] < 3, "an arc: %f s", life);
        CHECK(fabsf(GF(p) - 500.0f) < 0.01f && fabsf(GF(p + 4)) < 0.01f && fabsf(GF(p + 21 * 28) - 900.0f) < 0.05f && fabsf(GF(p + 21 * 28 + 4) - 300.0f) < 0.05f,
              "its ends: %f %f, %f %f", GF(p), GF(p + 4), GF(p + 21 * 28), GF(p + 21 * 28 + 4));
        for (uint32_t k = 0; k < 22; k++) {
            const uint32_t q = p + 28 * k;
            const float x = half_at(q + 16), y = half_at(q + 18), z = half_at(q + 20), l = sqrtf(x * x + y * y + z * z);
            CHECK(fabsf(l - 1.0f) < 0.003f, "a direction of length %f", l);
            CHECK(fabsf(GF(q + 12) - 4.0f) < 1e-3f, "width %f", GF(q + 12));
            for (uint32_t n = 0; n < 3; n++) CHECK(GF(q + 4 * n) >= GF(e + E_BOX + 4 * n) && GF(q + 4 * n) <= GF(e + E_BOX + 12 + 4 * n), "in the box");
            if (k) {
                const float d = hypotf(hypotf(GF(q) - GF(q - 28), GF(q + 4) - GF(q - 24)), GF(q + 8) - GF(q - 20));
                CHECK(d < 150.0f, "a step of %f", d);
            }
            jag = fmaxf(jag, fabsf(GF(q + 8)));
        }
        const float t0 = half_at(p + 22), t1 = half_at(p + 21 * 28 + 22);
        CHECK(fabsf(t1 - t0 - 3.0f) < 0.01f, "the texture is there 3 times: %f", t1 - t0);
        CHECK(at_ea(p + 24)[0] == 0 && at_ea(p + 21 * 28 + 24)[0] == 160, "colours %u %u", at_ea(p + 24)[0], at_ea(p + 21 * 28 + 24)[0]);
    }
    CHECK(jag > 20.0f, "the line bends and is jagged: %f", jag);
    CHECK(at_ea(e + E_LIGHTS)[0] == 20 && fabsf(GF(e + E_LIGHT_POWER) - 20.0f) < 0.01f, "the light of 20: %f", GF(e + E_LIGHT_POWER));

    /* the same arcs a frame later keep their jags; the shapes are found again */
    float before[22 * 3], most = 0.0f;
    for (uint32_t k = 0; k < 22 * 3; k++) before[k] = GF(w.points + 28 * (k / 3) + 4 * (k % 3));
    P32(e + FX_VIEW_NOW, 100024);
    CHECK(step_world(&w, 0) && G16(e + E_POINTS) == 20 * 22, "the next frame");
    for (uint32_t k = 0; k < 22 * 3; k++) most = fmaxf(most, fabsf(before[k] - GF(G32(e + E_POINTS_AT) + 28 * (k / 3) + 4 * (k % 3))));
    CHECK(most < 1e-3f, "an arc stays what it is: %f", most);

    /* out of the view: nothing drawn, the light the same to a few units */
    float light = GF(e + E_LIGHT), side = GF(e + E_LIGHT + 4);
    for (uint32_t i = 0; i < 4; i++) PF(e + FX_VIEW_PLANES + 16 * i + 12, 5000.0f);
    CHECK(step_world(&w, 0), "behind the view");
    CHECK(G16(e + E_POINTS) == 0 && G32(e + E_POINTS_AT) == 0 && at_ea(e + E_ALIVE)[0] == 20 && g_puts == 2 && g_adds == 1, "none drawn, no room asked for");
    CHECK(G32(e + E_BOX) == 0x7FFFFFFFu && G32(e + E_BOX + 12) == 0xFFFFFFFFu, "no box");
    CHECK(fabsf(GF(e + E_LIGHT) - light) < 1e-2f && fabsf(GF(e + E_LIGHT + 4) - side) < 1e-2f, "the light is the same");

    /* they die */
    P32(e + FX_VIEW_NOW, 100000 + 1441);
    CHECK(step_world(&w, 0) && at_ea(e + E_ALIVE)[0] == 0 && at_ea(e + E_LIGHTS)[0] == 0, "none left");

    /* children: a quarter of 21 points on average, and they hang on their parents */
    uint32_t children = 0, mains = 0;
    for (uint32_t round = 0; round < 50; round++) {
        world_t v;
        const uint32_t top = g_top;
        v = make_world(4000.0f);
        P32(v.e + E_SEED, 777 * round);
        PF(v.e + E_CHILD_CURVE, 0.25f);
        CHECK(step_world(&v, 4), "with children");
        const uint32_t n = at_ea(v.e + E_COUNT)[0], arcs = G32(v.e + E_ARCS_AT), points = G32(v.e + E_POINTS_AT);
        children += n - 4;
        mains += 4;
        uint32_t start[64], made = 0;
        for (uint32_t i = 0; i < n; i++) { start[i] = points + made * 28; made += at_ea(arcs + 112 * i + A_POINTS)[0]; }
        CHECK(made == G16(v.e + E_POINTS) && made == 4 * 22 + (n - 4) * 8, "points of %u arcs: %u", n, made);
        for (uint32_t i = 0; i < 4; i++)
            for (uint32_t k = 0; k < 21; k++) {
                const uint32_t c = at_ea(arcs + 112 * i + A_CHILDREN + k)[0];
                if (c == 0xFF) continue;
                CHECK(c >= 4 && c < n && at_ea(arcs + 112 * c + A_STEPS)[0] == 7 && at_ea(arcs + 112 * c + A_PARENT)[0] == 0, "child %u", c);
                CHECK(G32(arcs + 112 * c + A_DEATH) <= G32(arcs + 112 * i + A_DEATH), "it does not outlive its parent");
                for (uint32_t q = 0; q < 3; q++) CHECK(fabsf(GF(start[c] + 4 * q) - GF(start[i] + 28 * k + 4 * q)) < 0.02f, "it starts where its parent is");
            }
        g_top = top;
    }
    CHECK(fabsf((float)children / (float)mains - 21.0f / 4.0f) < 0.6f, "%u children of %u", children, mains);

    /* one age for all: on for 0.5 s, off for 0.25 s */
    {
        world_t v = make_world(4000.0f);
        PF(v.e + E_ALL_LIFE, 0.5f); PF(v.e + E_ALL_LIFE + 4, 0.5f); PF(v.e + E_ALL_PAUSE, 0.25f); PF(v.e + E_ALL_PAUSE + 4, 0.25f);
        PF(v.e + E_LIFE, 100.0f); PF(v.e + E_LIFE + 4, 100.0f);
        P32(v.e + E_ALL_BIRTH, 100000); PF(v.e + E_ALL_NOW, 0.5f);
        CHECK(step_world(&v, 2), "one age");
        uint32_t on = 0;
        for (uint32_t f = 0; f < 300; f++) {
            P32(v.points_cursor, v.points); P32(v.records_cursor, f & 1 ? v.records : v.records + 0x8000);
            P32(v.e + FX_VIEW_NOW, 100000 + 24 * f);
            CHECK(step_world(&v, 0), "one age");
            on += G16(v.e + E_POINTS) != 0;
        }
        CHECK(on >= 207 && on <= 218, "on in %u of 300 frames", on);
    }
    /* what it does not know is left alone */
    at_ea(e + E_COUNT)[0] = 200;
    CHECK(!step_world(&w, 0) && !g_puts && !g_adds, "200 arcs: declined, nothing written");
    return fake_end("arcs");
}
