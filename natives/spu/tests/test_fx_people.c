/* The job by which people step aside (../jobmod_54e4b59fdaf0.c) on people and obstacles made up here; fake_job.h says how to
 * build it. */
#define NATIVE_IMAGE_jobmod_54e4b59fdaf0_e2128 1
#define FAKE_JOB_SPU_CALLS 1
#define FAKE_JOB_CHANNELS 1
#include "fake_job.h"
#include "../jobmod_54e4b59fdaf0.c"

static uint32_t s_in, s_out, s_end;
static uint32_t person_at(uint32_t i) { return s_in + HEADER + PERSON * i; }
static uint32_t result_of(uint32_t i) { return s_out + PERSON * i; }
static void begin_people(uint32_t people, float clearance)
{
    memset(at_ea(s_in), 0, 0x20000);
    PF(s_in + H_CLEARANCE, clearance);
    P32(s_in + H_PEOPLE, people);
    s_end = person_at(people);
}
static void put_person(uint32_t i, float x, float y, float vx, float vy, float speed)
{
    const uint32_t p = person_at(i);
    P32(p + P_ID, 100 + i);
    at_ea(p + P_YIELDS)[0] = at_ea(p + P_AVOIDED)[0] = 1;
    PF(p + P_SPEED, speed); PF(p + P_BRAKING, 200.0f); PF(p + P_TOP, 180.0f);
    PF(p + P_PLACE, x); PF(p + P_PLACE + 4, y); PF(p + P_PLACE + 12, 1.0f);
    PF(p + P_WANTED, vx); PF(p + P_WANTED + 4, vy);
}
/* a box that moves by (mx, my) in a second */
static void put_box(float x, float y, float half_x, float half_y, float mx, float my)
{
    static const float side[4][2] = { { 1, -1 }, { 1, 1 }, { -1, 1 }, { -1, -1 } };
    const uint32_t o = s_end;
    P32(s_in + H_OBSTACLES, G32(s_in + H_OBSTACLES) + 1);
    PF(o + O_MIN, x - half_x); PF(o + O_MIN + 4, y - half_y); PF(o + O_MIN + 8, -50.0f);
    PF(o + O_MAX, x + half_x); PF(o + O_MAX + 4, y + half_y); PF(o + O_MAX + 8, 50.0f);
    P32(o + O_CORNERS, 4); PF(o + O_DURATION, 1.0f); P32(o + O_SIZE, O_OUTLINE + 32);
    for (uint32_t i = 0; i < 4; i++) {
        PF(o + O_FORWARD + 20 * i, 1.0f); PF(o + O_BACK + 20 * i, 1.0f);
        PF(o + O_OUTLINE + 8 * i, x + side[i][0] * half_x); PF(o + O_OUTLINE + 8 * i + 4, y + side[i][1] * half_y);
    }
    PF(o + O_FORWARD + 48, mx); PF(o + O_FORWARD + 52, my);
    PF(o + O_BACK + 48, -mx); PF(o + O_BACK + 52, -my);
    s_end += O_OUTLINE + 32;
}
static int step_people(void)
{
    fake_job f;
    const uint32_t top = g_top;
    fake_begin(&f, 1, s_out, 0);
    f.nj.buf[0].used = f.nj.buf[0].load = 1;
    f.nj.buf[0].ea = s_in;
    f.nj.buf[0].size = s_end - s_in;
    const int done = fake_job_run(&f, &g_job);
    g_top = top;
    return done;
}
static float random_in(uint32_t* s, float lo, float hi) { *s = *s * 1664525u + 1013904223u; return lo + (hi - lo) * (float)(*s >> 8) / 16777216.0f; }

/* The same without any of the short cuts: every pair looked at in all ten rounds */
static void step_plainly(work_t* w, uint8_t* to)
{
    const uint8_t* const in = at_ea(s_in);
    const uint32_t people = fx_u32(in + H_PEOPLE), obstacles = fx_u32(in + H_OBSTACLES);
    const unsigned floats = fx_floats_cut();
    CHECK(step_aside(w, in, s_end - s_in), "it is done");       /* (reads the obstacles) */
    const __m128 clearance = _mm_insert_ps(fx_all(fx_f32(in + H_CLEARANCE)), _mm_setzero_ps(), 0x24);
    memcpy(to, in + HEADER, people * PERSON);
    for (uint32_t i = 0; i < people; i++) read_person(&w->person[i], to + i * PERSON, clearance);
    find_pairs(w, people, obstacles, 1.0e6f);
    for (uint32_t round = 0; round < ROUNDS; round++) {
        for (uint32_t i = 0; i < people; i++) w->person[i].moved = 1;
        one_round(w, people, clearance);
    }
    for (uint32_t i = 0; i < people; i++) write_person(&w->person[i], to + i * PERSON);
    fx_floats_off(floats);
}

int main(void)
{
    s_in = take_ea(0x20000); s_out = take_ea(PEOPLE_MAX * PERSON);

    /* one alone: it goes where it wants */
    begin_people(1, 60.0f);
    put_person(0, 10, 20, 150, 0, 200);
    CHECK(step_people(), "it runs");
    CHECK(g_puts == 1 && g_put_bytes == PERSON, "sent once: %u", g_put_bytes);
    CHECK(GF(result_of(0) + P_VELOCITY) == 150.0f && GF(result_of(0) + P_VELOCITY + 4) == 0.0f, "undisturbed");
    CHECK(fabsf(GF(result_of(0) + P_AHEAD) - 1.0f) < 1e-5f, "it looks ahead %g s", GF(result_of(0) + P_AHEAD));     /* 200 / 200 */
    CHECK(fabsf(GF(result_of(0) + P_RESULT) - 150.0f) < 0.01f, "and can stop from %g", GF(result_of(0) + P_RESULT));  /* sqrt(2 * 75 * 150) */
    CHECK(!memcmp(at_ea(person_at(0)), at_ea(result_of(0)), P_AHEAD), "the rest stays as it is");

    /* two who walk toward each other: to the two sides */
    begin_people(2, 60.0f);
    put_person(0, 0, 0, 150, 0, 200);
    put_person(1, 200, 5, -150, 0, 200);
    CHECK(step_people(), "it runs");
    const float ya = GF(result_of(0) + P_VELOCITY + 4), yb = GF(result_of(1) + P_VELOCITY + 4);
    CHECK(ya < -5.0f && yb > 5.0f && fabsf(ya + yb) < 0.1f, "they part: %g %g", ya, yb);
    P32(person_at(0) + P_COMPANION, 101);
    CHECK(step_people() && GF(result_of(0) + P_VELOCITY + 4) == 0.0f, "not from a companion");
    P32(person_at(0) + P_COMPANION, 0);
    at_ea(person_at(0) + P_YIELDS)[0] = 0;
    CHECK(step_people() && fabsf(GF(result_of(0) + P_VELOCITY + 4)) < 1e-3f && GF(result_of(1) + P_VELOCITY + 4) > 5.0f, "one of them does not yield");

    /* a wall in the way, and a car that comes from the side */
    begin_people(1, 60.0f);
    put_person(0, 0, 0, 200, 0, 250);
    put_box(150, 30, 20, 60, 0, 0);
    CHECK(step_people() && GF(result_of(0) + P_VELOCITY + 4) < -10.0f, "around the wall: %g", GF(result_of(0) + P_VELOCITY + 4));
    begin_people(1, 60.0f);
    put_person(0, 0, 0, 0, 0, 250);
    put_box(-300, 40, 100, 80, 500, 0);
    CHECK(step_people(), "it runs");
    CHECK(hypotf(GF(result_of(0) + P_VELOCITY), GF(result_of(0) + P_VELOCITY + 4)) > 20.0f, "out of the car's way: %g %g", GF(result_of(0) + P_VELOCITY), GF(result_of(0) + P_VELOCITY + 4));
    put_box(5000, 40, 100, 80, 500, 0);
    P32(s_in + H_OBSTACLES, 2);
    CHECK(step_people(), "one far off does not matter");

    /* crowds: the short cuts change nothing, nobody gets faster than it can */
    static uint8_t plain[PEOPLE_MAX * PERSON];
    work_t* const w = get_work();
    uint32_t seed = 1, pushed = 0;
    for (uint32_t run_ = 0; run_ < 200; run_++) {
        const uint32_t people = run_ % 20 ? 2 + run_ % 60 : PEOPLE_MAX, boxes = run_ % 13;
        const float field = run_ & 1 ? 500.0f : 3000.0f;
        begin_people(people, 80.0f);
        for (uint32_t i = 0; i < people; i++) {
            const float speed = random_in(&seed, 80, 500);
            put_person(i, random_in(&seed, -field, field), random_in(&seed, -field, field), random_in(&seed, -0.7f, 0.7f) * speed, random_in(&seed, -0.7f, 0.7f) * speed, speed);
            if (i % 5 == 0) memset(at_ea(person_at(i) + P_WANTED), 0, 16);
            at_ea(person_at(i) + P_YIELDS)[0] = i % 7 != 0;
        }
        for (uint32_t i = 0; i < boxes; i++) put_box(random_in(&seed, -field, field), random_in(&seed, -field, field), 200, 90, random_in(&seed, -500, 500), 0);
        step_plainly(w, plain);
        CHECK(step_people(), "run %u", run_);
        CHECK(g_put_bytes == people * PERSON, "all are sent");
        CHECK(!memcmp(plain, at_ea(s_out), people * PERSON), "run %u: the same without the short cuts", run_);
        for (uint32_t i = 0; i < people; i++) {
            const uint32_t p = result_of(i);
            const float v = hypotf(GF(p + P_VELOCITY), GF(p + P_VELOCITY + 4));
            if (!(v <= GF(p + P_SPEED) * 1.00001f)) CHECK(0, "run %u: person %u goes %g of %g", run_, i, v, GF(p + P_SPEED));
            pushed += GF(p + P_VELOCITY) != GF(p + P_WANTED);
        }
    }
    CHECK(pushed > 1000, "many are pushed: %u", pushed);

    /* what it leaves to the older way: nothing is written */
    begin_people(2, 60.0f);
    put_person(0, 0, 0, 150, 0, 200);
    put_person(1, 200, 5, -150, 0, 200);
    put_box(150, 30, 20, 60, 0, 0);
    P32(s_end - 32 - O_OUTLINE + O_CORNERS, 17);
    CHECK(!step_people() && g_puts == 0, "17 corners");
    P32(s_end - 32 - O_OUTLINE + O_CORNERS, 4);
    s_end -= 16;
    CHECK(!step_people() && g_puts == 0, "an outline that ends too early");
    s_end += 16;
    P32(person_at(1) + P_PLACE, 0x7FC00000);
    CHECK(!step_people() && g_puts == 0, "no number");
    PF(person_at(1) + P_PLACE, 1.0f);
    P32(s_in + H_PEOPLE, 231);
    CHECK(!step_people() && g_puts == 0, "231 people");
    P32(s_in + H_PEOPLE, 0);
    CHECK(step_people() && g_puts == 0, "nobody");
    return fake_end("people");
}
