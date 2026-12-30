/* The traffic job (../jobmod_c4539324c102.c) on a crossroads made up here, with cars that go where the job says; fake_job.h says how
 * to build it. */
#define NATIVE_IMAGE_jobmod_c4539324c102_ebac8 1
#define FAKE_JOB_SPU_CALLS 1
#define FAKE_JOB_CHANNELS 1
#include "fake_job.h"
/* ../jobmod_c4539324c102.c takes one quotient, the lights' clock, from the PS3's estimates: exact here */
static inline u128 spu_splat_u32(uint32_t v) { return fake_u(_mm_set1_epi32((int)v)); }
static inline u128 spu_frest(u128 a) { return a; }
static inline u128 spu_fi(u128 a, u128 b) { (void)b; return fake_u(_mm_castps_si128(_mm_div_ps(_mm_set1_ps(1.0f), _mm_castsi128_ps(a.v)))); }
#include "../jobmod_c4539324c102.c"

/* ---- the town: four roads of 2 + 2 lanes, 6000 long, from a crossing at the origin to the east, south, west and north, each with
 * a junction of its own at its far end ---- */
enum { ROADS = 4, ACROSS = 4, POINTS = 3, IN_SIZE = 0x40000 };
static const float s_way[ROADS][2] = { { 1, 0 }, { 0, -1 }, { -1, 0 }, { 0, 1 } };      /* clockwise, as the game sorts the arms */
static const float WIDTH = 300.0f, NEAR = 700.0f, FAR = 6700.0f;
static uint32_t s_in, s_to_cars, s_to_lights, s_road, s_obstacles, s_own, s_end, s_time;
static uint32_t s_ncars, s_nlights, s_nobstacles;

static void put4(uint32_t ea, float x, float y, float z, float w) { PF(ea, x); PF(ea + 4, y); PF(ea + 8, z); PF(ea + 12, w); }
static uint32_t lane_ea(uint32_t i) { return s_road + 0x20 + i * LANE; }
static uint32_t junction_ea(uint32_t i) { return s_road + 0x20 + ROADS * LANE + i * JUNCTION; }
static uint32_t car_ea(uint32_t i) { return s_own + i * CAR; }

static void build_town(uint32_t kind, uint32_t cars, uint32_t obstacles, float step)
{
    memset(at_ea(s_in), 0, IN_SIZE);
    s_time = 100000;
    s_ncars = cars; s_nobstacles = obstacles; s_nlights = kind == 3 ? ROADS : 0;
    P32(s_in + H_TIME, s_time); PF(s_in + H_STEP, step);
    P32(s_in + H_ROADS, 1); P32(s_in + H_OBSTACLES, obstacles); P32(s_in + H_CARS, cars); P32(s_in + H_LIGHTS, s_nlights);
    s_road = s_in + HEADER;
    P32(s_road + R_LANES, ROADS); P32(s_road + R_LANES + 4, 0x20);
    P32(s_road + R_JUNCTIONS, ROADS + 1); P32(s_road + R_JUNCTIONS + 4, 0x20 + ROADS * LANE);
    uint32_t at = junction_ea(ROADS + 1);
    for (uint32_t i = 0; i < ROADS; i++) {
        const uint32_t l = lane_ea(i);
        const float dx = s_way[i][0], dy = s_way[i][1], half = 2.0f * WIDTH;
        at_ea(l + L_OPEN)[0] = 1;
        P32(l + L_POINTS, POINTS); PF(l + L_WIDTH, WIDTH); P32(l + L_FORWARD, 2); P32(l + L_BACKWARD, 2); PF(l + L_SPEED, 1200.0f);
        const uint32_t line[8] = { L_CENTRE, L_ALONG, L_LEFT, L_RIGHT, L_LEFT_OUT, L_RIGHT_OUT, L_LEFT_AT, L_RIGHT_AT };
        for (uint32_t k = 0; k < 8; k++) {
            P32(l + line[k], at - l - (k ? 0 : 0x10));
            for (uint32_t p = 0; p < POINTS; p++) {
                const float far = NEAR + (FAR - NEAR) * (float)p / (POINTS - 1), side = k == 2 ? half : k == 3 ? -half : 0.0f;
                if (k == 1) put4(at + p * 16, dx, dy, 0, 0);
                else if (k == 4) put4(at + p * 16, dy, -dx, 0, 0);
                else if (k == 5) put4(at + p * 16, -dy, dx, 0, 0);
                else if (k > 5) PF(at + p * 4, far - NEAR);
                else put4(at + p * 16, dx * far - dy * side, dy * far + dx * side, 0, 1);
            }
            at += 16 * POINTS;
        }
        P32(l + L_END, 0); PF(l + L_END + 4, 100.0f / 3000.0f); PF(l + L_END + 8, 100.0f / 3000.0f);     /* the line at the crossing */
        P32(l + L_END + END, 1 + i); PF(l + L_END + END + 4, 1.0f + 2900.0f / 3000.0f); PF(l + L_END + END + 8, 1.0f + 2900.0f / 3000.0f);
    }
    for (uint32_t i = 0; i <= ROADS; i++) {
        const uint32_t j = junction_ea(i), arms = i ? 1 : ROADS;
        P32(j + J_KIND, i ? 1 : kind); P32(j + J_ARMS, arms); P32(j + J_ARMS + 4, at - j); PF(j + J_GREEN, 8.0f); PF(j + J_YELLOW, 2.0f);
        for (uint32_t a = 0; a < arms; a++, at += ARM) {
            const uint32_t lane = i ? i - 1 : a;
            P32(at + A_LANE, lane); P32(at + A_LIGHT, a); at_ea(at + A_END)[0] = i != 0;
            PF(at + A_DIRECTION, atan2f(i ? -s_way[lane][1] : s_way[lane][1], i ? -s_way[lane][0] : s_way[lane][0]));
        }
    }
    P32(s_road, at - s_road);
    s_obstacles = at;
    s_own = at + obstacles * OBSTACLE;
    s_end = s_own + cars * CAR + s_nlights * LIGHT;
    for (uint32_t i = 0; i < s_nlights; i++) P32(s_own + cars * CAR + i * LIGHT + 4, i);
}

/* its guided point at (x, y), in the direction (dx, dy) */
static void stand(uint32_t c, float x, float y, float dx, float dy, float speed)
{
    const float px = x - 120.0f * dx, py = y - 120.0f * dy;
    put4(c + C_MATRIX, dx, dy, 0, 0); put4(c + C_MATRIX + 16, -dy, dx, 0, 0); put4(c + C_MATRIX + 32, 0, 0, 1, 0); put4(c + C_MATRIX + 48, px, py, 0, 1);
    put4(c + C_INVERSE, dx, -dy, 0, 0); put4(c + C_INVERSE + 16, dy, dx, 0, 0); put4(c + C_INVERSE + 32, 0, 0, 1, 0);
    put4(c + C_INVERSE + 48, -(dx * px + dy * py), dy * px - dx * py, 0, 1);
    put4(c + C_PLACE, px, py, 0, 1); put4(c + C_GUIDE, x, y, 0, 1); put4(c + C_FRONT, x + 120.0f * dx, y + 120.0f * dy, 0, 1);
    put4(c + C_AXLE, px - 130.0f * dx, py - 130.0f * dy, 0, 1); put4(c + C_VELOCITY, dx * speed, dy * speed, 0, 0);
    PF(c + C_SPEED, speed);
}
/* a new car on a lane of road `road`, `far` from the crossing's edge. Lanes 0 and 1 lead to the crossing, 0 is the outer one */
static void put_car(uint32_t i, uint32_t road, uint32_t number, float far, float speed)
{
    const uint32_t c = car_ea(i);
    const float dx = s_way[road][0], dy = s_way[road][1], side = 2.0f * WIDTH - ((float)number + 0.5f) * WIDTH, to = number < 2 ? -1.0f : 1.0f;
    put4(c + C_AXLE_LOCAL, 120, 0, 0, 1); put4(c + C_MIDDLE, 0, 0, 70, 1); put4(c + C_HALF, 240, 95, 70, sqrtf(240 * 240 + 95 * 95 + 70 * 70));
    PF(c + C_NOSE, 120.0f); PF(c + C_GAP, 60.0f); PF(c + C_GAS_TIME, 1.5f); PF(c + C_BRAKE_TIME, 0.8f); PF(c + C_CAUTION, 0.5f);
    PF(c + C_TURN_SPEED, 500.0f); PF(c + C_PACE, 1.0f); PF(c + C_TOP_SPEED, 3000.0f); PF(c + C_MAX_GAS, 700.0f); PF(c + C_MAX_BRAKE, 2500.0f);
    PF(c + C_MAX_STEERING, 0.6f); P32(c + C_DRIVER, 2); P32(c + C_WANTED, 2);
    stand(c, dx * (NEAR + far) - dy * side, dy * (NEAR + far) + dx * side, to * dx, to * dy, speed);
    P32(c + C_STATE, 2); P32(c + C_HERE + 4, road); P32(c + C_HERE + 8, number);
    memset(at_ea(c + C_FROM), 0xFF, 12); memset(at_ea(c + C_NEXT), 0xFF, 12);
    P32(c + C_NEW_LANE, (uint32_t)NONE); P32(c + C_OLD_LANE, (uint32_t)NONE); P32(c + C_LIGHT_SEEN, (uint32_t)NONE);
    P32(c + C_ARRIVED, (uint32_t)NEVER); P32(c + C_HORN, (uint32_t)NEVER);
}

static uint32_t result_of(uint32_t i) { return s_to_cars + i * CAR; }
static int s_many;                              /* more pairs than the PS3 kept: it would have another result */
/* one job; its input as `pieces` parts of a list, each in another place */
static int run_town(uint32_t pieces)
{
    fake_job f;
    const uint32_t top = g_top, size = (s_end - s_in + 15) & ~15u;
    /* as the game does it: places only for what there is, the first of them in the first parameter */
    const uint32_t cars = G32(s_in + H_CARS), lights = G32(s_in + H_LIGHTS);
    fake_begin(&f, 2, cars ? s_to_cars : lights ? s_to_lights : 0, cars && lights ? s_to_lights : 0);
    for (uint32_t i = 0, at = 0; i < pieces; i++) {
        const uint32_t n = i + 1 == pieces ? size - at : (size / pieces) & ~15u, to = pieces == 1 ? s_in : take_ea(n + 128);
        if (pieces > 1) memcpy(at_ea(to), at_ea(s_in + at), n);
        fake_piece(&f, to, n);
        at += n;
    }
    g_is_extra = s_many || (s_cars && GF(s_in + H_STEP) < 0.0166f);
    const int done = fake_run(&f, &g_job);
    g_top = top;
    return done;
}
/* the job, then everybody goes where it said */
static int step_town(float step)
{
    if (!run_town(1)) return 0;
    memcpy(at_ea(s_own), at_ea(s_to_cars), s_ncars * CAR);
    memcpy(at_ea(s_own + s_ncars * CAR), at_ea(s_to_lights), s_nlights * LIGHT);
    for (uint32_t i = 0; i < s_ncars; i++) {
        const uint32_t c = car_ea(i);
        const float v = GF(c + C_SPEED);
        if (G32(c + C_STATE) == (uint32_t)NONE) continue;
        if (v == 0.0f) { stand(c, GF(c + C_GUIDE), GF(c + C_GUIDE + 4), GF(c + C_MATRIX), GF(c + C_MATRIX + 4), 0); continue; }
        float dx = GF(c + C_NEXT_MATRIX), dy = GF(c + C_NEXT_MATRIX + 4);
        const float length = hypotf(dx, dy);
        CHECK(fabsf(length - 1.0f) < 2e-6f, "car %u: its matrix only turns it (%g %g)", i, dx, dy);
        dx /= length; dy /= length;
        const float x = GF(c + C_GUIDE), y = GF(c + C_GUIDE + 4), nx = GF(c + C_NEXT_PLACE) + 120.0f * dx, ny = GF(c + C_NEXT_PLACE + 4) + 120.0f * dy;
        CHECK(hypotf(nx - x, ny - y) < v * step + 25.0f, "car %u goes %g at the speed %g", i, hypotf(nx - x, ny - y), v);
        stand(c, nx, ny, dx, dy, v);
    }
    for (uint32_t i = 0; i < s_nobstacles; i++) for (uint32_t k = 0; k < 2; k++) PF(s_obstacles + i * OBSTACLE + 4 * k, GF(s_obstacles + i * OBSTACLE + 4 * k) + step * GF(s_obstacles + i * OBSTACLE + O_VELOCITY + 4 * k));
    s_time += (uint32_t)(step * 1440.0f + 0.5f);
    P32(s_in + H_TIME, s_time);
    return 1;
}
static float from_line(uint32_t i, uint32_t road) { return (GF(car_ea(i) + C_FRONT) * s_way[road][0] + GF(car_ea(i) + C_FRONT + 4) * s_way[road][1]) - NEAR - 100.0f; }
static float between(uint32_t a, uint32_t b) { return hypotf(GF(car_ea(a) + C_PLACE) - GF(car_ea(b) + C_PLACE), GF(car_ea(a) + C_PLACE + 4) - GF(car_ea(b) + C_PLACE + 4)); }

int main(void)
{
    s_in = take_ea(IN_SIZE); s_to_cars = take_ea(CARS_MAX * CAR); s_to_lights = take_ea(LIGHTS_MAX * LIGHT);
    static uint8_t kept[IN_SIZE];
    static const int rate[] = { 30, 60, 240 };
    float times[3] = { 0 };

    for (uint32_t r = 0; r < 3; r++) {
        const float step = 1.0f / (float)rate[r];

        /* one car straight on over a crossing where nobody waits */
        build_town(1, 1, 0, step);
        put_car(0, 0, 0, 3000, 0);
        memcpy(kept, at_ea(s_in), IN_SIZE);
        CHECK(run_town(1), "it runs");
        CHECK(!memcmp(kept, at_ea(s_in), IN_SIZE), "the input stays as it is");
        CHECK(g_put_bytes == CAR, "only the car is sent: %u", g_put_bytes);
        CHECK(G32(result_of(0) + C_STATE) == 3 && G32(result_of(0) + C_TURN) == 2, "on its lane, straight on");
        CHECK(G32(result_of(0) + C_NEXT + 4) == 2 && G32(result_of(0) + C_NEXT + 8) == 3, "to the road opposite, its outer lane: %u %u", G32(result_of(0) + C_NEXT + 4), G32(result_of(0) + C_NEXT + 8));
        CHECK(fabsf(GF(result_of(0) + C_ALONG) - 1.0f) < 1e-3f && fabsf(GF(result_of(0) + C_ACROSS) - 0.125f) < 1e-3f, "its place on the lane: %g %g", GF(result_of(0) + C_ALONG), GF(result_of(0) + C_ACROSS));
        CHECK(fabsf(GF(result_of(0) + C_STEERING)) < 1e-6f, "wheels straight: %g", GF(result_of(0) + C_STEERING));
        int frames = 0, crossed = 0;
        while (frames < 12 * rate[r] && step_town(step)) {
            frames++;
            crossed |= G32(car_ea(0) + C_STATE) == 4;
            if (crossed && G32(car_ea(0) + C_STATE) == 3) break;
        }
        times[r] = (float)frames * step;
        CHECK(crossed && G32(car_ea(0) + C_HERE + 4) == 2, "it is on the road opposite after %g s", times[r]);
        CHECK(fabsf(GF(car_ea(0) + C_GUIDE + 4) - 450.0f) < 1.0f, "in its lane: %g", GF(car_ea(0) + C_GUIDE + 4));

        /* to each side: around the corner to the right lane, never faster there than it may */
        for (uint32_t turn = 1; turn <= 4; turn += 3) {
            build_town(1, 1, 0, step);
            put_car(0, 0, turn == 1 ? 1 : 0, 1500, 600);
            P32(car_ea(0) + C_DRIVER, 0); P32(car_ea(0) + C_WANTED, turn);
            crossed = 0;
            float most = 0;
            for (frames = 0; frames < 12 * rate[r] && step_town(step); frames++) {
                const int on = G32(car_ea(0) + C_STATE) == 4;
                if (on) { crossed = 1; most = fmaxf(most, GF(car_ea(0) + C_SPEED)); }
                if (crossed && !on) break;
            }
            const uint32_t road = turn == 1 ? 1 : 3;                /* from the east: left is the south */
            CHECK(crossed && G32(car_ea(0) + C_HERE + 4) == road, "turn %u: road %u", turn, G32(car_ea(0) + C_HERE + 4));
            CHECK(G32(car_ea(0) + C_HERE + 8) == (turn == 1 ? 2 : 3), "turn %u: its lane there %u", turn, G32(car_ea(0) + C_HERE + 8));
            CHECK(most < 1000.0f, "turn %u at %g", turn, most);
        }

        /* a red light: it stops before the line, and goes when it is green; two behind each other keep apart */
        build_town(3, 2, 0, step);
        put_car(0, 0, 0, 1800, 900);
        put_car(1, 0, 0, 2800, 900);
        CHECK(run_town(1), "it runs");
        CHECK(g_put_bytes == 2 * CAR + ROADS * LIGHT, "cars and lights are sent");
        CHECK(G32(s_to_lights + S_STATE) == G32(s_to_lights + 2 * LIGHT + S_STATE) && !G32(s_to_lights + S_STATE) != !G32(s_to_lights + LIGHT + S_STATE), "opposite lights are the same, the others red");
        int waited = 0, over = 0, ran = 1;
        for (frames = 0; frames < 25 * rate[r] && ran && over != 3; frames++) {
            const uint32_t light = G32(s_own + s_ncars * CAR + S_STATE);
            const uint32_t before = G32(car_ea(0) + C_STATE);
            ran = step_town(step);
            if (before == 3 && G32(car_ea(0) + C_STATE) == 4) CHECK(G32(s_own + s_ncars * CAR + S_STATE) != 0, "it does not start on red");
            if (G32(car_ea(0) + C_STATE) == 3 && !(over & 1)) {
                if (!light && GF(car_ea(0) + C_SPEED) == 0.0f) waited = 1;
                CHECK(from_line(0, 0) > -20.0f, "before the line: %g", from_line(0, 0));
            }
            CHECK(between(0, 1) > 480.0f, "apart: %g", between(0, 1));
            for (int i = 0; i < 2; i++) if (G32(car_ea(i) + C_STATE) == 4) over |= 1 << i;
        }
        CHECK(ran && over == 3, "both got over (%d) in %g s, waiting: %d", over, (float)frames * step, waited);

        /* first come, first served; and from all sides at once nobody hits anybody */
        build_town(2, 4, 0, step);
        for (uint32_t i = 0; i < 4; i++) { put_car(i, i, 0, 900.0f + 300.0f * (float)i, 500); P32(car_ea(i) + C_DRIVER, 0); P32(car_ea(i) + C_WANTED, i & 1 ? 2 : 1); }
        over = 0;
        uint32_t order[4], count = 0;
        for (frames = 0; frames < 30 * rate[r] && over != 15 && step_town(step); frames++)
            for (uint32_t i = 0; i < 4; i++) {
                if (!(over >> i & 1) && G32(car_ea(i) + C_STATE) == 4) { over |= 1 << i; order[count++] = i; }
                for (uint32_t k = 0; k < i; k++) CHECK(between(i, k) > 200.0f, "%u and %u are %g apart", i, k, between(i, k));
            }
        CHECK(over == 15 && order[0] == 0 && order[1] == 1 && order[2] == 2, "all four in turn: %x", (unsigned)over);

        /* somebody stands in the way: it stops before them, and sounds its horn once in five seconds */
        build_town(1, 1, 2, step);
        put_car(0, 0, 0, 4000, 900);
        put4(s_obstacles, NEAR + 2000, 450, 50, 60);
        put4(s_obstacles + OBSTACLE, NEAR + 3600, 450, 50, 60);     /* nobody minds this one */
        at_ea(s_obstacles + OBSTACLE + O_IGNORED)[0] = 1;
        int horns = 0;
        for (frames = 0; frames < 12 * rate[r] && step_town(step); frames++) horns += at_ea(car_ea(0) + C_FLAGS)[0] >> 7;
        CHECK(GF(car_ea(0) + C_SPEED) < 5.0f, "it stands: %g", GF(car_ea(0) + C_SPEED));
        const float gap = GF(car_ea(0) + C_PLACE) - 240.0f - (NEAR + 2000 + 60);
        CHECK(gap > -1.0f && gap < 700.0f, "%g before them", gap);
        CHECK(horns <= 3, "%d horns in 12 s", horns);

        /* to the lane beside, when it is free */
        build_town(1, 2, 0, step);
        put_car(0, 0, 0, 5500, 900);
        P32(car_ea(0) + C_DRIVER, 0); P32(car_ea(0) + C_WANTED, 1);  /* it wants to the left: from the inner lane */
        put_car(1, 0, 1, 5500, 900);                                 /* there is one beside it */
        P32(car_ea(1) + C_STATE, (uint32_t)NONE);                    /* (first: there is not) */
        int changed = 0;
        for (frames = 0; frames < 6 * rate[r] && step_town(step) && G32(car_ea(0) + C_STATE) != 4; frames++) if (G32(car_ea(0) + C_STATE) == 5) changed = 1 + (int)G32(car_ea(0) + C_HERE + 8);
        CHECK(changed == 2, "it changed to lane 1: %d", changed - 1);
        CHECK(G32(car_ea(0) + C_STATE) == 4 && G32(car_ea(0) + C_TURN) == 1, "and turned there");
        CHECK(!memcmp(at_ea(car_ea(1)), at_ea(result_of(1)), 0x100), "one that is not there stays as it is");
    }
    CHECK(fabsf(times[0] - times[1]) < 0.15f && fabsf(times[1] - times[2]) < 0.15f, "as fast at every frame rate: %g %g %g s", times[0], times[1], times[2]);

    /* the same from a buffer that lies in several pieces */
    build_town(3, 20, 3, 1.0f / 30.0f);
    for (uint32_t i = 0; i < 20; i++) put_car(i, i % 4, i / 4 % 2, 500.0f + 550.0f * (float)(i / 4), 700);
    for (uint32_t i = 0; i < 3; i++) { put4(s_obstacles + i * OBSTACLE, 1500.0f + 900.0f * (float)i, 200, 50, 60); put4(s_obstacles + i * OBSTACLE + O_VELOCITY, 0, 150, 0, 0); }
    for (uint32_t n = 0; n < 40; n++) {
        static uint8_t cars[CARS_MAX * CAR];
        CHECK(run_town(1), "in one piece");
        memcpy(cars, at_ea(s_to_cars), sizeof cars);
        memset(at_ea(s_to_cars), 0, s_ncars * CAR);
        CHECK(run_town(2 + n % 11), "in %u pieces", 2 + n % 11);
        CHECK(!memcmp(cars, at_ea(s_to_cars), sizeof cars), "the same in %u pieces", 2 + n % 11);
        CHECK(step_town(1.0f / 30.0f), "on");
    }

    /* more people than the PS3 had room for: the last one of 400 stands in the way, and the car stops before them */
    build_town(1, 1, 400, 1.0f / 30.0f);
    put_car(0, 0, 0, 4000, 900);
    for (uint32_t i = 0; i < 399; i++) put4(s_obstacles + i * OBSTACLE, -3000.0f - 20.0f * (float)(i % 40), 3000.0f + 40.0f * (float)(i / 40), 50, 30);
    put4(s_obstacles + 399 * OBSTACLE, NEAR + 2000, 450, 50, 60);
    for (uint32_t n = 0; n < 360; n++) CHECK(step_town(1.0f / 30.0f), "400 people");
    CHECK(GF(car_ea(0) + C_SPEED) < 5.0f && GF(car_ea(0) + C_PLACE) - 240.0f > NEAR + 2059.0f, "it stands before the last of them: %g at %g", GF(car_ea(0) + C_SPEED), GF(car_ea(0) + C_PLACE));

    /* the older way has a table of 128: those for whom there is no room do not count there, and nobody else is touched */
    {
        static uint8_t store[STORE_END];
        const uint32_t from = s_obstacles - s_in + 0x400;
        memcpy(store + 0x400, at_ea(s_in), s_end - s_in);
        store[from + 5 * OBSTACLE + O_IGNORED] = 1;
        uint32_t cars, lights;
        CHECK(!leave_out(store, 0x400, &cars, &lights), "it can run");
        uint32_t count = 1;
        for (uint32_t i = 0; i < 400; i++) count += !store[from + i * OBSTACLE + O_IGNORED];
        CHECK(count == PS3_NODES && !store[from + 127 * OBSTACLE + O_IGNORED] && store[from + 128 * OBSTACLE + O_IGNORED], "%u are left", count);
        for (uint32_t i = 0; i < 400; i++) store[from + i * OBSTACLE + O_IGNORED] = 0;
        CHECK(!memcmp(store + 0x400, at_ea(s_in), s_end - s_in), "all else is as it was");
        P32(s_in + H_OBSTACLES, 0x00FFFFFF);
        memcpy(store + 0x400, at_ea(s_in), s_end - s_in);
        CHECK(!leave_out(store, 0x400, &cars, &lights) && !memcmp(store + 0x400, at_ea(s_in), s_end - s_in), "a count without sense: hands off");
        build_town(2, 3, 5, 1.0f / 30.0f);
        for (uint32_t i = 0; i < 3; i++) put_car(i, i, 0, 500, 700);
        s_room = 0;
        CHECK(run_town(1), "with the PS3's numbers");
        s_room = 1;
        memcpy(store + 0x400, at_ea(s_in), s_end - s_in);
        memset(store + 0x400, 0, HEADER);                        /* 17 roads: that job must not run, its cars go back as they are */
        const uint32_t counts[][2] = { { H_ROADS, PS3_ROADS + 1 }, { H_OBSTACLES, 2 }, { H_CARS, 3 }, { H_LIGHTS, 1 } };
        for (uint32_t i = 0; i < 4; i++) fx_put32(store + 0x400 + counts[i][0], counts[i][1]);
        for (uint32_t i = 0; i <= PS3_ROADS; i++) fx_put32(store + 0x400 + HEADER + 0x20 * i, 0x20);
        CHECK(leave_out(store, 0x400, &cars, &lights) == 0x400 + HEADER + 17 * 0x20 + 2 * OBSTACLE + 3 * CAR + LIGHT && cars == 3 && lights == 1, "17 roads");
        fx_put32(store + 0x400 + HEADER, STORE_END);
        CHECK(!leave_out(store, 0x400, &cars, &lights), "a road that ends behind the store");
    }

    /* 200 cars in one place: who goes first is right for all of them, also beyond the PS3's 511 pairs */
    build_town(1, 200, 0, 1.0f / 30.0f);
    for (uint32_t i = 0; i < 200; i++) put_car(i, i % 4, i / 4 % 2, 500.0f + 100.0f * (float)(i / 8), 700);
    s_many = 1;
    CHECK(run_town(1), "200 cars");
    s_many = 0;
    {
        const traffic_t* const t = get_traffic();
        uint8_t place[NODES_MAX];
        CHECK(t->nodes.count == 200 && t->nodes.edges > PS3_EDGES && t->nodes.edges < EDGES_MAX, "%u of them in the order, %u pairs", t->nodes.count, t->nodes.edges);
        for (uint32_t i = 0; i < t->nodes.count; i++) place[t->nodes.order[i]] = (uint8_t)i;
        for (uint32_t a = 0; a < 200; a++) for (uint32_t b = 0; b < 200; b++) if (goes_before(&t->nodes, a, b)) CHECK(place[a] < place[b], "%u before %u", a, b);
    }
    build_town(3, 20, 3, 1.0f / 30.0f);
    for (uint32_t i = 0; i < 20; i++) put_car(i, i % 4, i / 4 % 2, 500.0f + 550.0f * (float)(i / 4), 700);
    for (uint32_t n = 0; n < 40; n++) CHECK(step_town(1.0f / 30.0f), "20 cars again");

    /* what it leaves to the older way: nothing is written */
    static const struct { uint32_t at, value; const char* what; } odd[] = {
        { H_ROADS, ROADS_MAX + 1, "too many roads" }, { H_ROADS, 2, "a second road that is not there" }, { H_CARS, CARS_MAX + 1, "too many cars" }, { H_LIGHTS, LIGHTS_MAX + 1, "too many lights" }, { H_CARS, 40, "cars behind the end" },
        { HEADER, 0x10, "a road without a head" }, { HEADER, 0x3E000, "a road beyond the end" }, { HEADER + R_LANES + 4, 0x3F00000, "lanes beyond the road" },
        { HEADER + 0x20 + L_POINTS, 900, "900 points" }, { HEADER + 0x20 + L_LEFT, 0x7FFFFFFF, "a border beyond the road" }, { HEADER + 0x20 + L_END, 9, "a junction that is not there" },
    };
    memcpy(kept, at_ea(s_in), IN_SIZE);
    for (uint32_t i = 0; i < sizeof odd / sizeof *odd; i++) {
        P32(s_in + odd[i].at, odd[i].value);
        CHECK(!run_town(1) && !g_puts, "%s", odd[i].what);
        memcpy(at_ea(s_in), kept, IN_SIZE);
    }
    static const struct { uint32_t at, value; const char* what; } odd_car[] = {
        { C_STATE, 6, "state 6" }, { C_HERE, 1, "a road that is not there" }, { C_HERE + 4, 4, "a lane that is not there" }, { C_HERE + 8, 4, "a number that its road does not have" },
        { C_GUIDE, 0x7FC00000, "no number" }, { C_CRUISE, 0x7F800000, "faster than anything" },
    };
    for (uint32_t i = 0; i < sizeof odd_car / sizeof *odd_car; i++) {
        P32(car_ea(19) + odd_car[i].at, odd_car[i].value);
        CHECK(!run_town(1) && !g_puts, "%s", odd_car[i].what);
        memcpy(at_ea(s_in), kept, IN_SIZE);
    }
    CHECK(run_town(1), "and as it was");

    /* without cars, without lights, without both, and without a road: what there is goes to its place, and nothing anywhere else */
    for (uint32_t k = 0; k < 5; k++) {
        const int no_road = k == 4;
        const uint32_t cars = k & 1 ? 5 : 0, all = CARS_MAX * CAR;
        static uint8_t lights[ROADS * LIGHT];
        build_town(k & 2 || no_road ? 3 : 1, cars, 0, 1.0f / 30.0f);
        for (uint32_t i = 0; i < cars; i++) put_car(i, i % 4, 0, 500.0f, 700);
        for (uint32_t i = 0; i < s_nlights; i++) P32(s_own + cars * CAR + i * LIGHT + S_STATE, 1);
        if (no_road) {
            P32(s_in + H_ROADS, 0);
            memmove(at_ea(s_road), at_ea(s_own), s_nlights * LIGHT);
            s_end = s_road + s_nlights * LIGHT;
        }
        memcpy(lights, at_ea(s_end - s_nlights * LIGHT), s_nlights * LIGHT);
        memset(at_ea(s_to_cars), 0xEE, all); memset(at_ea(s_to_lights), 0xEE, LIGHTS_MAX * LIGHT);
        CHECK(run_town(1), "%u cars, %u lights, %u roads", cars, s_nlights, G32(s_in + H_ROADS));
        CHECK(g_put_bytes == cars * CAR + s_nlights * LIGHT && g_puts == (cars != 0) + (s_nlights != 0), "%u cars, %u lights: %u bytes in %u puts", cars, s_nlights, g_put_bytes, g_puts);
        for (uint32_t i = cars * CAR; i < all; i++) if (at_ea(s_to_cars)[i] != 0xEE) { CHECK(0, "%u cars: byte %u behind them", cars, i); break; }
        for (uint32_t i = s_nlights * LIGHT; i < LIGHTS_MAX * LIGHT; i++) if (at_ea(s_to_lights)[i] != 0xEE) { CHECK(0, "%u lights: byte %u behind them", s_nlights, i); break; }
        for (uint32_t i = 0; i < s_nlights; i++) CHECK(G32(s_to_lights + i * LIGHT + 4) == i && G32(s_to_lights + i * LIGHT + S_STATE) < 3, "light %u is at its place", i);
        if (no_road) CHECK(!memcmp(lights, at_ea(s_to_lights), s_nlights * LIGHT), "without a road nothing turns the lights");
        else if (s_nlights) CHECK(memcmp(lights, at_ea(s_to_lights), s_nlights * LIGHT), "the lights turn without cars, too");
    }
    return fake_end("traffic");
}
