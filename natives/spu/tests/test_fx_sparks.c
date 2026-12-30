/* The sparks job (../jobmod_885c18ea5ccd.c) on settings made up here; fake_job.h says how to build it. */
#define NATIVE_IMAGE_jobmod_885c18ea5ccd_e4ae8 1
#include "fake_job.h"
#include "../jobmod_885c18ea5ccd.c"

typedef struct { uint32_t in, state, frame[2], points, points_end, cursor, cursor2, at, map, corners, faces; int turn; } world_t;
static world_t make_world(float wide)
{
    world_t w;
    memset(&w, 0, sizeof w);
    w.in = take_ea(SETTINGS); w.state = take_ea(0x90); w.frame[0] = take_ea(SPARKS_MAX * SPARK); w.frame[1] = take_ea(SPARKS_MAX * SPARK);
    w.points = take_ea(0x20000); w.points_end = w.points + 0x20000; w.cursor = take_ea(4); w.cursor2 = take_ea(4);
    w.at = take_ea(AT_SIZE); w.map = take_ea(FX_MAP_SIZE); w.corners = take_ea(48); w.faces = take_ea(16);
    memset(at_ea(w.in), 0, SETTINGS); memset(at_ea(w.at), 0, AT_SIZE); memset(at_ea(w.map), 0, FX_MAP_SIZE);
    fake_view(w.in, 100000, 1.0f / 60.0f, wide, w.cursor, w.points_end, w.cursor2, 0);
    PF(w.in + BIRTH_MIN, 100.0f);
    PF(w.in + BIRTH_DIRECTION + 8, 1.0f);
    PF(w.in + BIRTH_SPEED, 100.0f); PF(w.in + BIRTH_SPEED + 4, 200.0f);
    PF(w.in + BIRTH_CONE + 4, 0.5f); PF(w.in + BIRTH_SPREAD, 1.0f); PF(w.in + BIRTH_FLATTEN, 1.0f);
    PF(w.in + BIRTH_LIFE, 0.5f); PF(w.in + BIRTH_LIFE + 4, 1.0f);
    PF(w.in + IN_FADE_START, 20000.0f); PF(w.in + IN_FADE_END, 30000.0f);
    P32(w.in + IN_COLOURS, 0xFF0000FF); P32(w.in + IN_COLOURS + 4, 0x0000FF00);
    PF(w.in + IN_WIDTH, 2.0f); PF(w.in + IN_WIDTH + 4, -1.0f);
    PF(w.in + IN_BOUNCE, 0.5f); PF(w.in + IN_BOUNCE + 4, 0.5f);
    PF(w.in + IN_TRAIL, 0.1f);
    at_ea(w.in + IN_PIECES)[0] = 3; at_ea(w.in + IN_COLOUR_COUNT)[0] = 2;
    for (uint32_t i = 0; i < 3; i++) PF(w.in + IN_PLACE + 20 * i, 1.0f);
    PF(w.in + IN_PLANES + 8, 1.0f);                         /* the floor: z = 0 */
    P32(w.in + IN_SEED, 4711);
    PF(w.in + IN_GRAVITY + 8, -400.0f);
    PF(w.at + AT_AZIMUTH_STEP, 0.7f);
    at_ea(w.at + AT_TRACK_SHARE)[0] = 127;
    return w;
}
static int step_world(world_t* w, uint32_t born)
{
    fake_job f;
    const uint32_t top = g_top, count = G32(w->in + IN_COUNT);
    P32(w->in + IN_BORN, born);
    P32(w->cursor, w->points);
    P32(w->cursor2, w->frame[w->turn ^ 1]);
    P32(w->in + FX_VIEW_RECORDS_END, w->frame[w->turn ^ 1] + SPARKS_MAX * SPARK);
    fake_begin(&f, 1, w->state, 0);
    fake_piece(&f, w->in, SETTINGS);
    if (at_ea(w->in + FX_VIEW_MAP)[0]) fake_piece(&f, w->map, FX_MAP_SIZE);
    if (born) {
        fake_piece(&f, w->at, AT_SIZE);
        if (G16(w->in + BIRTH_MESH_POINTS)) fake_piece(&f, w->corners, 48);
        if (G16(w->in + BIRTH_MESH_FACES)) fake_piece(&f, w->faces, 16);
    }
    if (count) fake_piece(&f, w->frame[w->turn], count * SPARK);
    const int done = fake_run(&f, &g_job);
    if (done) { memcpy(at_ea(w->in + IN_PLACE), at_ea(w->state), SETTINGS - IN_PLACE); w->turn ^= 1; }
    g_top = top;
    return done;
}

int main(void)
{
    {   /* births, a life, and the end of it, 60 frames a second */
        world_t w = make_world(4000.0f);
        const uint32_t in = w.in;
        CHECK(step_world(&w, 100), "it runs");
        CHECK(G32(in + IN_COUNT) == 100 && G32(in + IN_BORN) == 0, "100 are born: %u", G32(in + IN_COUNT));
        CHECK(G32(in + IN_POINTS) == 400 && G32(in + IN_POINTS_AT) == w.points && G32(in + IN_SPARKS_AT) == w.frame[w.turn], "a ribbon each: %u", G32(in + IN_POINTS));
        CHECK(G32(w.cursor) == w.points + 11200 && G32(w.cursor2) == w.frame[w.turn] + 3200, "room for them: %u", G32(w.cursor) - w.points);
        CHECK(g_adds == 2 && g_puts == 3 && g_put_bytes == 0x90 + 3200 + 11200, "written once: %u, %u", g_puts, g_put_bytes);
        uint32_t blue = 0;
        for (uint32_t i = 0; i < 100; i++) {
            const uint32_t p = w.frame[w.turn] + SPARK * i;
            const float v = hypotf(hypotf(GF(p + P_SPEED), GF(p + P_SPEED + 4)), GF(p + P_SPEED + 8)), life = half_at(p + P_LIFE);
            CHECK(v >= 99.0f && v <= 201.0f && GF(p + P_SPEED + 8) >= v * 0.87f, "spark %u flies %g up %g", i, v, GF(p + P_SPEED + 8));
            CHECK(life >= 0.499f && life <= 1.0f && G32(p + P_BIRTH) == 100000 && GF(p) == 100.0f, "spark %u lives %g", i, life);
            blue += at_ea(p + P_COLOUR)[0];
        }
        CHECK(blue > 30 && blue < 70, "half of them have the second colour: %u", blue);
        for (uint32_t frame = 1; frame < 80; frame++) {
            const uint32_t now = 100000 + 24 * frame, old = w.frame[w.turn], before = G32(in + IN_COUNT);
            P32(in + FX_VIEW_NOW, now);
            uint32_t lives = 0, last = 0;
            for (uint32_t i = 0; i < before; i++) {         /* (the tail outlives the spark by 0.1 s) */
                const float age = (float)(24 * frame) / 1440.0f, life = half_at(old + SPARK * i + P_LIFE);
                if (life > age || life + 0.1f > age) { lives++; last = i; }
            }
            CHECK(step_world(&w, 0), "frame %u", frame);
            CHECK(G32(in + IN_COUNT) == lives, "frame %u: %u of %u", frame, G32(in + IN_COUNT), lives);
            if (lives) CHECK(!memcmp(at_ea(old + SPARK * last), at_ea(w.frame[w.turn] + SPARK * (lives - 1)), SPARK), "frame %u: they move up", frame);
        }
        CHECK(G32(in + IN_COUNT) == 0 && G32(in + IN_POINTS) == 0 && G32(in + IN_POINTS_AT) == 0 && G32(in + IN_SPARKS_AT) == 0, "none is left");
        CHECK(G32(in + IN_BOX) == 0x7FFFFFFFu && G32(in + IN_BOX + 12) == 0xFFFFFFFFu && g_adds == 0 && g_puts == 1, "an empty box, no room taken");
    }
    {   /* a ribbon's points against the law of falling bodies */
        world_t w = make_world(4000.0f);
        const uint32_t in = w.in, p = w.frame[0];
        P32(in + IN_COUNT, 1);
        PF(p, 100.0f); PF(p + P_SPEED, 30.0f); PF(p + P_SPEED + 8, 200.0f); P32(p + P_BIRTH, 100000 - 288); P16(p + P_LIFE, to_half_bits(1.0f));
        CHECK(step_world(&w, 0) && G32(in + IN_POINTS) == 4, "one ribbon: %u", G32(in + IN_POINTS));
        for (uint32_t k = 0; k < 4; k++) {
            const uint32_t q = w.points + POINT * k;
            const float t = 0.1f + 0.1f * (float)k / 3.0f, s = 1.0f - (float)k / 3.0f, vz = 200.0f - 400.0f * t, v = hypotf(30.0f, vz);
            CHECK(fabsf(GF(q) - (100.0f + 30.0f * t)) < 0.001f && fabsf(GF(q + 8) - (200.0f - 200.0f * t) * t) < 0.001f, "point %u: %g %g", k, GF(q), GF(q + 8));
            CHECK(fabsf(GF(q + 12) - (2.0f - s)) < 0.001f && fabsf(half_at(q + 22) - (1.0f - s)) < 0.001f, "its width %g, time %g", GF(q + 12), half_at(q + 22));
            CHECK(fabsf(half_at(q + 16) - 30.0f / v) < 0.002f && half_at(q + 18) == 0.0f && fabsf(half_at(q + 20) - vz / v) < 0.002f, "its way %g %g", half_at(q + 16), half_at(q + 20));
        }
        const uint8_t* const head = at_ea(w.points + POINT * 3 + 24);
        CHECK(head[0] == 255 && head[2] == 0 && head[3] == 255, "the head has the first colour: %u %u %u", head[0], head[2], head[3]);
        CHECK(GF(in + IN_BOX) > 100.0f && GF(in + IN_BOX + 20) < 45.0f && GF(in + IN_BOX + 8) > 15.0f, "the box: %g..%g", GF(in + IN_BOX + 8), GF(in + IN_BOX + 20));
        /* not in view; then too far away */
        w = make_world(-500.0f);
        P32(w.in + IN_COUNT, 1);
        memcpy(at_ea(w.frame[0]), at_ea(p), SPARK);
        CHECK(step_world(&w, 0) && G32(w.in + IN_POINTS) == 0 && G32(w.in + IN_COUNT) == 1 && g_puts == 2, "outside of the view it lives on unseen");
        w = make_world(4000.0f);
        P32(w.in + IN_COUNT, 1);
        memcpy(at_ea(w.frame[0]), at_ea(p), SPARK);
        PF(w.in + IN_FADE_START, 10.0f); PF(w.in + IN_FADE_END, 50.0f);
        CHECK(step_world(&w, 0) && G32(w.in + IN_POINTS) == 0, "far away it is not drawn");
    }
    {   /* the floor: straight down, half of the speed comes back */
        world_t w = make_world(4000.0f);
        const uint32_t in = w.in, p = w.frame[0];
        at_ea(in + IN_PLANE_COUNT)[0] = 1;
        P32(in + IN_COUNT, 1);
        PF(p, 100.0f); PF(p + 8, 50.0f); P32(p + P_BIRTH, 100000 - 792); P16(p + P_LIFE, to_half_bits(2.0f));     /* 0.55 s; it is down after 0.5 */
        CHECK(step_world(&w, 0) && G32(in + IN_COUNT) == 2, "a second one begins: %u", G32(in + IN_COUNT));
        const uint32_t a = w.frame[w.turn], b = a + SPARK;
        CHECK(fabsf(half_at(a + P_LIFE) - 0.5f) < 0.001f && fabsf(half_at(b + P_LIFE) - 1.5f) < 0.002f, "their lives: %g %g", half_at(a + P_LIFE), half_at(b + P_LIFE));
        CHECK(fabsf(GF(b + 8)) < 0.001f && GF(b) == 100.0f && fabsf(GF(b + P_SPEED + 8) - 100.0f) < 0.01f && G32(b + P_BIRTH) == 100000 - 72, "it begins at %g, %g fast", GF(b + 8), GF(b + P_SPEED + 8));
        CHECK(G32(in + IN_POINTS) == 8, "both are drawn: %u", G32(in + IN_POINTS));
        P32(in + IN_COUNT, SPARKS_MAX);
        for (uint32_t i = 0; i < SPARKS_MAX; i++) { const uint32_t q = w.frame[w.turn] + SPARK * i; memset(at_ea(q), 0, SPARK); PF(q + 8, 50.0f); P32(q + P_BIRTH, 100000 - 792); P16(q + P_LIFE, to_half_bits(2.0f)); }
        CHECK(step_world(&w, 0) && G32(in + IN_COUNT) == SPARKS_MAX, "a full list takes no more: %u", G32(in + IN_COUNT));
    }
    {   /* births on a mesh; a light map that hides all */
        world_t w = make_world(4000.0f);
        P32(w.in + BIRTH_SHAPE, 2); P32(w.in + BIRTH_DIR_KIND, 2); P16(w.in + BIRTH_MESH_POINTS, 3); P16(w.in + BIRTH_MESH_FACES, 1);
        PF(w.in + BIRTH_MESH_AREA, 100.0f); PF(w.faces, 100.0f); P16(w.faces + 4, 0); P16(w.faces + 6, 1); P16(w.faces + 8, 2);
        memset(at_ea(w.corners), 0, 48); PF(w.corners, 50.0f); PF(w.corners + 16, 60.0f); PF(w.corners + 32, 50.0f); PF(w.corners + 36, 20.0f);
        CHECK(step_world(&w, 64) && G32(w.in + IN_COUNT) == 64, "64 on a triangle: %u", G32(w.in + IN_COUNT));
        for (uint32_t i = 0; i < 64; i++) {
            const uint32_t p = w.frame[w.turn] + SPARK * i;
            const float x = GF(p) - 50.0f, y = GF(p + 4);
            CHECK(x >= -0.001f && y >= -0.001f && x / 10.0f + y / 20.0f <= 1.001f && GF(p + P_SPEED + 8) > 80.0f, "spark %u at %g %g", i, x, y);
        }
        at_ea(w.in + FX_VIEW_MAP)[0] = 1;
        memset(at_ea(w.map), 255, FX_MAP_SIZE);
        PF(w.in + 0x1C, 1.0f); for (uint32_t i = 0; i < 4; i++) PF(w.in + 0x60 + 4 * i, 1.0f);
        PF(w.in + 0x74, 1.0f);
        CHECK(step_world(&w, 0) && G32(w.in + IN_COUNT) == 64 && G32(w.in + IN_POINTS) == 0, "behind the map's veil: %u", G32(w.in + IN_POINTS));
        /* what it leaves to the older way: nothing is written */
        P16(w.faces + 8, 9);
        CHECK(!step_world(&w, 1) && g_puts == 0 && g_adds == 0, "a corner that is not there");
        P16(w.faces + 8, 2);
        at_ea(w.in + IN_PIECES)[0] = 4;
        CHECK(!step_world(&w, 0) && g_puts == 0 && g_adds == 0, "four pieces");
        at_ea(w.in + IN_PIECES)[0] = 3; at_ea(w.in + IN_PLANE_COUNT)[0] = 3;
        CHECK(!step_world(&w, 0) && g_puts == 0 && g_adds == 0, "three planes");
        at_ea(w.in + IN_PLANE_COUNT)[0] = 0; P32(w.in + FX_VIEW_RECORDS, 0x10);
        CHECK(!step_world(&w, 0) && g_puts == 0 && g_adds == 0, "a cursor that is not there");
    }
    return fake_end("sparks");
}
