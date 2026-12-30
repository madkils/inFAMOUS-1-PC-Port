/* The particle job (../jobmod_d46637430ef9.c) on settings made up here; fake_job.h says how to build it. */
#define NATIVE_IMAGE_jobmod_d46637430ef9_e5bb8 1
#define FAKE_JOB_SPU_CALLS
#include "fake_job.h"
#include "../jobmod_d46637430ef9.c"

typedef struct { uint32_t in, state, records, sprites, sprites_end, cursor, at, points, faces, map, shapes, trails; } world_t;
static void rows(uint32_t ea, float t) { for (uint32_t i = 0; i < 3; i++) for (uint32_t k = 0; k < 4; k++) PF(ea + 16 * i + 4 * k, k == i ? 1.0f : k == 3 ? t : 0.0f); }
static void columns(uint32_t ea, float x, float y, float z) { const float t[4] = { x, y, z, 1.0f }; for (uint32_t i = 0; i < 4; i++) for (uint32_t k = 0; k < 4; k++) PF(ea + 16 * i + 4 * k, i == 3 ? t[k] : i == k ? 1.0f : 0.0f); }
static world_t make_world(uint32_t kind, float wide)
{
    world_t w;
    w.in = take_ea(SETTINGS); w.state = take_ea(0xA0); w.records = take_ea(PARTICLES_MAX * 32);
    w.sprites = take_ea(PARTICLES_MAX * 32); w.sprites_end = w.sprites + PARTICLES_MAX * 32; w.cursor = take_ea(4);
    w.at = take_ea(AT_SIZE); w.points = take_ea(64); w.faces = take_ea(48); w.map = take_ea(FX_MAP_SIZE); w.shapes = take_ea(SHAPES_SIZE); w.trails = take_ea(96);
    memset(at_ea(w.in), 0, SETTINGS); memset(at_ea(w.at), 0, AT_SIZE); memset(at_ea(w.shapes), 0, SHAPES_SIZE);
    P32(w.cursor, w.sprites);
    fake_view(w.in, 100000, 1.0f / 60.0f, wide, w.cursor, w.sprites_end, w.cursor, 0);
    PF(w.in + IN_CAMERA + 4, 1.0f);                         /* side = y, up = z, forward = x */
    PF(w.in + IN_CAMERA + 24, 1.0f);
    PF(w.in + IN_CAMERA + 32, 1.0f);
    PF(w.in + BIRTH_MIN, 100.0f); PF(w.in + BIRTH_MAX, 200.0f); PF(w.in + BIRTH_MAX + 4, 50.0f); PF(w.in + BIRTH_MAX + 8, 25.0f);
    PF(w.in + BIRTH_DIRECTION + 8, 1.0f);
    PF(w.in + IN_SIZE_CURVE, 1.0f); PF(w.in + IN_SIZE_CURVE + 4, 2.0f); PF(w.in + IN_ALPHA_CURVE, 1.0f);
    PF(w.in + IN_FADE_END, 20000.0f); PF(w.in + IN_FADE_OTHER, 30000.0f);
    PF(w.in + BIRTH_SPEED, 60.0f); PF(w.in + BIRTH_SPEED + 4, 120.0f);
    PF(w.in + BIRTH_CONE, 0.2f); PF(w.in + BIRTH_CONE + 4, 0.4f); PF(w.in + BIRTH_SPREAD, 1.0f); PF(w.in + BIRTH_FLATTEN, 1.0f);
    PF(w.in + BIRTH_LIFE, 0.5f); PF(w.in + BIRTH_LIFE + 4, 1.0f);
    PF(w.in + IN_SIZE, 4.0f); PF(w.in + IN_SIZE + 4, 8.0f);
    P32(w.in + BIRTH_SHAPE, 1);
    PF(w.in + BIRTH_MESH_AREA, 100.0f);
    for (uint32_t i = 0; i < 4; i++) { PF(w.in + IN_TRACKS + 8 * i, (float)i / 3.0f); P32(w.in + IN_TRACKS + 8 * i + 4, 0x10203000u * i + 0xFF); }
    PF(w.in + IN_FRAME_RATE, 2.0f); P32(w.in + IN_KIND, kind); at_ea(w.in + IN_TRACK_COUNT)[0] = 1;
    PF(w.in + IN_GLOW_CURVE, 0.5f); PF(w.in + IN_MIX_CURVE, 0.25f);
    rows(w.in + IN_MOVED, 0.0f); rows(w.in + IN_MOTION, 0.0f);
    P32(w.in + IN_SEED, 4711);
    PF(w.at + AT_AZIMUTH_STEP, 0.7f);
    columns(w.at + AT_PLACE, 0, 0, 0);
    PF(w.points + 0, 0); PF(w.points + 16, 10.0f); PF(w.points + 36, 20.0f);
    PF(w.faces, 100.0f); P16(w.faces + 6, 1); P16(w.faces + 8, 2);
    return w;
}
static uint32_t s_old;                      /* where the last step's particles are */
static int step_world(world_t* w, uint32_t born, uint32_t along)
{
    fake_job f;
    const uint32_t top = g_top, count = G32(w->in + IN_COUNT), points = G16(w->in + BIRTH_MESH_POINTS), faces = G16(w->in + BIRTH_MESH_FACES), trails = G16(w->in + IN_TRAILS_SIZE);
    P16(w->in + IN_BORN, born);
    P16(w->in + IN_BORN_TRAILS, along);
    P32(w->cursor, w->sprites);
    fake_begin(&f, 2, w->state, w->records);
    fake_piece(&f, w->in, SETTINGS);
    if (at_ea(w->in + FX_VIEW_MAP)[0]) fake_piece(&f, w->map, FX_MAP_SIZE);
    if (at_ea(w->in + IN_SHAPES)[0]) fake_piece(&f, w->shapes, SHAPES_SIZE);
    if (born) { fake_piece(&f, w->at, AT_SIZE); if (points) fake_piece(&f, w->points, 16 * points); if (faces) fake_piece(&f, w->faces, (12 * faces + 15) & ~15u); }
    if (trails) fake_piece(&f, w->trails, trails);
    if (count) fake_piece(&f, w->records, count * 32);
    s_old = count;
    const int done = fake_run(&f, &g_job);
    if (done) memcpy(at_ea(w->in + IN_MOVED), at_ea(w->state), 0xA0);
    g_top = top;
    return done;
}

/* A second in a wind zone at so many steps a second: 64 particles from (0, 0, 50) with (100, 0, -60) a second. What: 0 a wind of (3, 0, 0) a
 * step, 1 a push of (0, 2, 0) a step in a wide bubble, 2 around an axis, 3 a plane at z = 0 with a reach of 100 (a third of a second).
 * fps 0: 300 pictures while the clock stands. Out: the mean velocity. `ours` 0: as the game does it. */
static void second_in_a_wind(int what, int fps, int ours, float v[3])
{
    static const float from[3] = { 100.0f, 0.0f, -60.0f };
    const uint32_t top = g_top;
    world_t w = make_world(0, 4000.0f);
    const int was = s_short;
    s_short = ours;
    g_is_extra = ours;
    at_ea(w.in + IN_SHAPES)[0] = 1;
    P32(w.shapes, what ? 1 : 0);
    if (what == 0) PF(w.in + IN_BLOWN, 3.0f);
    if (what == 1) { at_ea(w.shapes + 4)[0] = 1; PF(w.shapes + 8 + 16, 2.0f); PF(w.shapes + 8 + 24, 1.0e6f); }
    if (what == 2) { at_ea(w.shapes + 4)[0] = 2; PF(w.shapes + 8, 1.0e4f); PF(w.shapes + 8 + 20, 2.0f); PF(w.shapes + 8 + 24, 1.0e6f); }
    if (what == 3) { PF(w.shapes + 8 + 8, 1.0f); PF(w.shapes + 8 + 16, 100.0f); }
    for (uint32_t i = 0; i < 64; i++) {
        const uint32_t p = w.records + 32 * i;
        PF(p, (float)i); PF(p + 8, 50.0f); P32(p + P_BIRTH, 100000 - i); P16(p + P_LIFE, to_half_bits(8.0f)); P16(p + P_SIZE, to_half_bits(4.0f));
        for (uint32_t k = 0; k < 3; k++) P16(p + P_VEL + 2 * k, to_half_bits(from[k]));
    }
    P32(w.in + IN_COUNT, 64);
    PF(w.in + FX_VIEW_STEP, fps ? 1.0f / (float)fps : 0.0f);
    const int steps = !fps ? 300 : what == 3 ? fps / 3 : fps;
    for (int i = 1; i <= steps; i++) { P32(w.in + FX_VIEW_NOW, 100000 + (uint32_t)(fps ? i * 1440 / fps : 0)); CHECK(step_world(&w, 0, 0) && G32(w.in + IN_COUNT) == 64, "a step in the wind"); }
    for (uint32_t k = 0; k < 3; k++) { v[k] = 0.0f; for (uint32_t i = 0; i < 64; i++) v[k] += half_at(w.records + 32 * i + P_VEL + 2 * k) / 64.0f; }
    s_short = was;
    g_is_extra = 0;
    g_top = top;
}

int main(void)
{
    for (uint32_t kind = 0; kind < 5; kind++) {
        world_t w = make_world(kind, 4000.0f);
        const uint32_t in = w.in;
        if (kind == 1) { PF(in + IN_SPIN, 4.0f); PF(in + IN_SPIN + 4, 4.0f); }
        if (kind == 2) { PF(in + IN_SPIN, -5.0f); PF(in + IN_SPIN + 4, 5.0f); at_ea(in + IN_RANDOM_ANGLE)[0] = 1; P32(in + IN_NO_MIRROR, 1); }
        CHECK(step_world(&w, 100, 0), "kind %u runs", kind);
        CHECK(G32(in + IN_COUNT) == 100 && G16(in + IN_BORN) == 0, "100 are born: %u", G32(in + IN_COUNT));
        CHECK(G32(in + IN_DRAWN) == 100 && G32(in + IN_SPRITES_AT) == w.sprites && G32(w.cursor) == w.sprites + 3200, "all are drawn: %u", G32(in + IN_DRAWN));
        float speed_least = 1e9f, speed_most = 0.0f;
        for (uint32_t i = 0; i < 100; i++) {
            const uint32_t p = w.records + 32 * i, s = w.sprites + 32 * i;
            const float v[3] = { half_at(p + P_VEL), half_at(p + P_VEL + 2), half_at(p + P_VEL + 4) }, l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            const float life = half_at(p + P_LIFE), size = half_at(p + P_SIZE);
            speed_least = fminf(speed_least, l); speed_most = fmaxf(speed_most, l);
            CHECK(l > 59.8f && l < 120.1f && v[2] / l > cosf(0.401f) && v[2] / l < cosf(0.199f), "its flight: %f, %f", l, v[2] / l);
            CHECK(life >= 0.499f && life <= 1.0f && size >= 3.99f && size <= 8.0f, "its life %f, its size %f", life, size);
            CHECK(GF(p) > 99.0f && GF(p) < 201.0f && GF(p + 8) > 0.9f, "its place");
            for (uint32_t k = 0; k < 3; k++) CHECK(GF(s + 4 * k) == GF(p + 4 * k) && GF(s + 4 * k) > GF(in + IN_BOX + 4 * k) - 1e-3f && GF(s + 4 * k) < GF(in + IN_BOX + 12 + 4 * k) + 1e-3f, "the sprite is there");
            CHECK(fabsf(half_at(s + 22) - size) < 0.01f && G32(s + 24) == 0xFF && fabsf(half_at(s + 28) - 1.5f) < 1e-3f && fabsf(half_at(s + 30) - 0.25f) < 1e-3f, "size, colour, glow, mix: %f %08X", half_at(s + 22), G32(s + 24));
            const float a[3] = { half_at(s + 16), half_at(s + 18), half_at(s + 20) }, al = sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
            if (kind == 0) CHECK(a[0] == 0 && a[1] == 0 && fabsf(a[2] - size) < 0.01f, "upright");
            if (kind == 1) for (uint32_t k = 0; k < 3; k++) CHECK(fabsf(a[k] + v[k] * 4.0f / 60.0f) < 0.02f, "stretched along its flight: %f, %f", a[k], v[k]);
            if (kind == 2) CHECK(fabsf(al - size) < 0.02f && fabsf(a[1]) < 0.01f, "turned around the view: %f %f", al, size);
            if (kind == 4) CHECK(fabsf(al - size) < 0.06f && a[0] < -3.9f, "an axis of its own: %f", a[0]);
        }
        CHECK(speed_least < 70.0f && speed_most > 110.0f, "speeds from %f to %f", speed_least, speed_most);

        /* a second in frames of 1/60 s: against the same steps in double precision, and each dies in its time */
        static double pos[100][3]; static float vel[100][3], angle[100]; static int32_t birth[100]; static float lives[100];
        for (uint32_t i = 0; i < 100; i++) {
            const uint32_t p = w.records + 32 * i;
            for (uint32_t k = 0; k < 3; k++) { pos[i][k] = GF(p + 4 * k); vel[i][k] = half_at(p + P_VEL + 2 * k); }
            birth[i] = (int32_t)G32(p + P_BIRTH); lives[i] = half_at(p + P_LIFE); angle[i] = half_at(p + P_ANGLE);
            if (kind == 2) CHECK(fabsf(angle[i]) < 3.15f, "an angle");
        }
        PF(in + IN_MOTION + 44, -10.0f);                    /* falls */
        for (uint32_t f = 1; f <= 62; f++) {
            const int32_t now = 100000 + 24 * (int32_t)f;
            P32(in + FX_VIEW_NOW, (uint32_t)now);
            CHECK(step_world(&w, 0, 0), "step %u", f);
            uint32_t n = 0;
            float far = 0.0f;
            for (uint32_t i = 0; i < 100; i++) {
                if (birth[i] + (int32_t)(lives[i] * 1440.0f + 0.5f) <= now) continue;
                const uint32_t p = w.records + 32 * n++;
                vel[i][2] -= 10.0f;
                { const uint32_t h = to_half_bits(vel[i][2]), m = (h & 0x7FFF) << 13, b = (h & 0x8000) << 16 | (m ? m + 0x38000000 : 0); memcpy(&vel[i][2], &b, 4); }
                CHECK(half_at(p + P_VEL + 4) == vel[i][2], "a velocity: %f %f", half_at(p + P_VEL + 4), vel[i][2]);
                for (uint32_t k = 0; k < 3; k++) { pos[i][k] += (k == 2 ? 0 : vel[i][k]) / 60.0; if (k < 2) far = fmaxf(far, (float)fabs(GF(p + 4 * k) - pos[i][k])); }
                CHECK((int32_t)G32(p + P_BIRTH) == birth[i], "they stay in their order");
            }
            CHECK(G32(in + IN_COUNT) == n, "step %u: %u live, %u should", f, G32(in + IN_COUNT), n);
            CHECK(far < 0.01f, "off by %f", far);
        }
        CHECK(G32(in + IN_COUNT) == 0 && G32(in + IN_DRAWN) == 0 && G32(in + IN_BOX) == 0x7FFFFFFFu && G32(in + IN_BOX + 12) == 0xFFFFFFFFu && !g_adds, "none is left");
    }

    {   /* colours along the track, out of view, limits */
        world_t w = make_world(0, 4000.0f);
        PF(w.in + BIRTH_LIFE, 1.0f);
        CHECK(step_world(&w, 9, 0), "colours");
        for (uint32_t f = 0; f < 59; f++) {
            P32(w.in + FX_VIEW_NOW, 100000 + 24 * f);
            CHECK(step_world(&w, 0, 0) && G32(w.in + IN_DRAWN) == 9, "colours, %u", G32(w.in + IN_DRAWN));
            const float t = (float)f / 60.0f;
            for (uint32_t i = 0; i < 9; i++) {
                const uint32_t c = G32(w.sprites + 32 * i + 24);
                CHECK(fabsf((float)(c >> 24) - 48.0f * t) <= 1.01f && fabsf((float)(c >> 16 & 255) - 96.0f * t) <= 1.01f && (c & 255) == 255, "at %f: %08X", t, c);
                const float whole = floorf(2.0f * t);
                CHECK(fabsf(GF(w.sprites + 32 * i + 12) - (2.0f * t - whole)) < 1e-3f, "its picture %f", GF(w.sprites + 32 * i + 12));
                CHECK(fabsf(half_at(w.sprites + 32 * i + 22) - half_at(w.records + 32 * i + P_SIZE) * (1.0f + 2.0f * t)) < 0.03f, "it grows");
            }
        }
        for (uint32_t i = 0; i < 4; i++) PF(w.in + FX_VIEW_PLANES + 16 * i + 12, 5000.0f);
        CHECK(step_world(&w, 0, 0) && G32(w.in + IN_DRAWN) == 0 && G32(w.in + IN_COUNT) == 9 && G32(w.in + IN_SPRITES_AT) == 0, "none in view, all alive");
        P32(w.in + IN_KIND, 5);
        CHECK(!step_world(&w, 0, 0) && !g_puts, "a kind it does not know: declined");
    }
    {   /* on a mesh, along its normal; moved by the emitter */
        world_t w = make_world(0, 4000.0f);
        P32(w.in + BIRTH_SHAPE, 2); P32(w.in + BIRTH_DIR_KIND, 2); P16(w.in + BIRTH_MESH_POINTS, 3); P16(w.in + BIRTH_MESH_FACES, 1);
        PF(w.in + BIRTH_CONE, 0.0f); PF(w.in + BIRTH_CONE + 4, 0.0f); PF(w.in + BIRTH_SPEED, 60.0f); PF(w.in + BIRTH_SPEED + 4, 60.0f);
        at_ea(w.at + AT_TRANSFORM)[0] = 1;
        columns(w.at + AT_PLACE, 1000.0f, 0, 0);
        CHECK(step_world(&w, 50, 0), "on a mesh");
        for (uint32_t i = 0; i < 50; i++) {
            const uint32_t p = w.records + 32 * i;
            const float x = GF(p) - 1000.0f, y = GF(p + 4);
            CHECK(x >= -1e-3f && y >= -1e-3f && x / 10.0f + y / 20.0f <= 1.001f && fabsf(GF(p + 8) - 1.0f) < 0.01f, "in the triangle, a step above it: %f %f %f", x, y, GF(p + 8));
        }
        P16(w.faces + 8, 3);
        CHECK(!step_world(&w, 50, 0) && !g_puts, "a corner that is not there: declined");
    }
    {   /* a floor that stops them, a wind (as strong as the game's own), along trails */
        const int was = s_short;
        s_short = 0;
        world_t w = make_world(0, 4000.0f);
        at_ea(w.in + IN_SHAPES)[0] = 1;
        P32(w.shapes, 2);
        at_ea(w.shapes + 5)[0] = 1;
        PF(w.shapes + 8 + 8, 1.0f); PF(w.shapes + 8 + 12, -5.0f);           /* z = -5 */
        PF(w.shapes + 40, 0.0f); PF(w.shapes + 40 + 12, 30.0f); PF(w.shapes + 40 + 24, 1000.0f);
        PF(w.in + IN_MOTION + 44, -200.0f);
        P16(w.in + IN_TRAILS_SIZE, 96);
        for (uint32_t i = 0; i < 2; i++) {
            const uint32_t t = w.trails + 48 * i;
            for (uint32_t k = 0; k < 8; k++) PF(t + 4 * k, k == 4 ? 100.0f : k == 1 ? (float)i : 0.0f);
            P16(t + T_FIRST, to_half_bits(0.05f)); P16(t + T_STEP, to_half_bits(0.1f)); P16(t + T_COUNT, 10); P16(t + T_LIFE, to_half_bits(2.0f));
        }
        CHECK(step_world(&w, 0, 20) && G32(w.in + IN_COUNT) == 20, "20 along two trails: %u", G32(w.in + IN_COUNT));
        P16(w.in + IN_TRAILS_SIZE, 0);
        for (uint32_t i = 0; i < 20; i++) CHECK(fabsf(GF(w.records + 32 * i) - (5.0f + 10.0f * (float)(i % 10)) - half_at(w.records + 32 * i + P_VEL) / 60.0f) < 0.05f, "at %f", GF(w.records + 32 * i));
        const float v0 = half_at(w.records + P_VEL);
        for (uint32_t f = 1; f < 20; f++) { P32(w.in + FX_VIEW_NOW, 100000 + 24 * f); CHECK(step_world(&w, 0, 0), "falls"); }
        for (uint32_t i = 0; i < 20; i++) CHECK(fabsf(GF(w.records + 32 * i + 8) + 5.0f) < 1e-3f || GF(w.records + 32 * i + 8) > -5.01f, "it lies on the floor: %f", GF(w.records + 32 * i + 8));
        CHECK(half_at(w.records + P_VEL) > v0 + 300.0f, "the wind has pushed it: %f, %f", v0, half_at(w.records + P_VEL));
        s_short = was;
    }
    {   /* half hidden by the map and the fog */
        world_t w = make_world(0, 4000.0f);
        at_ea(w.in + FX_VIEW_FOG)[0] = 1;
        PF(w.in + 0x80, 1.0f); PF(w.in + 0x88, 1.0f); PF(w.in + 0x90, 0.5f);
        CHECK(step_world(&w, 20, 0) && G32(w.in + IN_DRAWN) == 20, "in the fog");
        for (uint32_t i = 0; i < 20; i++) CHECK((G32(w.sprites + 32 * i + 24) & 255) == 128 && fabsf(half_at(w.sprites + 32 * i + 28) - 0.75f) < 1e-3f, "half of it: %u", G32(w.sprites + 32 * i + 24) & 255);
    }
    {   /* a wind zone: the same second at every rate, the game's own at 30 */
        static const char* const what[4] = { "a wind", "a push", "around an axis", "along a plane" };
        static const int rates[6] = { 30, 60, 120, 144, 240, 300 };
        for (int k = 0; k < 4; k++) {
            float game30[3];
            second_in_a_wind(k, 30, 0, game30);
            for (int r = 0; r < 6; r++) {
                float game[3], here[3];
                second_in_a_wind(k, rates[r], 0, game);
                second_in_a_wind(k, rates[r], 1, here);
                printf("%-14s %3d a second: the game %7.1f %7.1f %7.1f, here %7.1f %7.1f %7.1f\n", what[k], rates[r], (double)game[0], (double)game[1], (double)game[2], (double)here[0], (double)here[1], (double)here[2]);
                for (int i = 0; i < 3; i++) CHECK(r ? fabsf(here[i] - game30[i]) < 8.0f : here[i] == game[i], "%s at %d a second: %f, at 30 %f", what[k], rates[r], (double)here[i], (double)game30[i]);
            }
            float game[3], here[3];
            second_in_a_wind(k, 0, 0, game);
            second_in_a_wind(k, 0, 1, here);
            printf("%-14s 300 pictures of a pause: the game %7.1f %7.1f %7.1f, here %7.1f %7.1f %7.1f\n", what[k], (double)game[0], (double)game[1], (double)game[2], (double)here[0], (double)here[1], (double)here[2]);
            CHECK(here[0] == 100.0f && here[1] == 0.0f && here[2] == -60.0f, "%s in a pause: %f %f %f", what[k], (double)here[0], (double)here[1], (double)here[2]);
        }
    }
    return fake_end("particles");
}
