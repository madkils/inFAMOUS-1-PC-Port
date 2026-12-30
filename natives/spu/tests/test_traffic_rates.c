/* Do cars drive as fast at every frame rate? The traffic job itself (../jobmod_c4539324c102.c), cars that go where it says, and the numbers of the
 * frame log (natives/main/frame_time.cpp): how many cars drive, and how fast those are. fake_job.h says how to build it.
 *   t.exe                      single cars on the crossroads of test_fx_traffic.c: a straight street, behind another one, a turn, a red light
 *   t.exe [options] <towns>    a whole town: inputs of the job as they were recorded in the game (from H_TIME on; they hold the game's data and
 *                              are not in the repository). Cars that get too far away or can go nowhere leave, others arrive for them
 *     -s=<seconds> of each run (60), -n=<runs> of each town and rate (1), -p=<0..2> people: none, standing, walking (2), -r=<rates>, -v each run
 *     -held                  cars that something in the way held when the town was recorded (C_STOPPED) stand all the time: others queue behind them
 * The number that counts is the mean over many runs with its error: which way a car turns is chance, and so differs from rate to rate.
 * What it showed: the mean speed of ALL cars is the same at 30 and 300 within 1 %. The log's "speed of those that drive" is not, and need not be: it counts cars
 * faster than 1 cm/s. In a queue that closes up a car creeps at 300 (1 to 60 cm/s, all the time), while at 30 it stands and jumps in turns, a picture each,
 * and gets as far. So at 300 more cars count, with a low speed: 3 % less on a free town, 9 % less behind a car that something holds. */
#define main static other_test
#include "test_fx_traffic.c"
#undef main

enum { MOST = 48 };
typedef struct { float ahead, beside; } spot;                    /* C_AXLE, seen from C_GUIDE along the car and to its side */
static uint8_t s_town[0x40000];
static uint32_t s_size, s_first_obstacle, s_first_car, s_people, s_all, s_lamps;
static spot s_spot[MOST];
static float s_middle[2], s_walk[256][4];
static uint32_t s_rand;
static int s_held;
static float chance(void) { s_rand = s_rand * 1664525u + 1013904223u; return (float)(s_rand >> 8) * 0x1p-24f; }

static void put_vec(uint8_t* p, float x, float y, float z, float w) { fx_put32(p, fx_bits(x)); fx_put32(p + 4, fx_bits(y)); fx_put32(p + 8, fx_bits(z)); fx_put32(p + 12, fx_bits(w)); }
static void get_vec(const uint8_t* p, float* v) { for (int i = 0; i < 4; i++) v[i] = fx_f32(p + 4 * i); }
/* a car's matrix and all that the game works out from it. Seen from above, C_GUIDE is exactly where the job put C_AXLE_LOCAL, also on a slope (1215 recorded cars:
 * 99 of 100 within 0.03), and the car exactly at C_NEXT_PLACE. A model that is off there by 1 mm drives 30 a second faster at 300 */
static void place_car(uint8_t* c, const spot* s, const float m[4][4])
{
    for (int i = 0; i < 4; i++) put_vec(c + C_MATRIX + 16 * i, m[i][0], m[i][1], m[i][2], i == 3);
    for (int i = 0; i < 3; i++) put_vec(c + C_INVERSE + 16 * i, m[0][i], m[1][i], m[2][i], 0.0f);
    float back[3];
    for (int i = 0; i < 3; i++) back[i] = -(m[3][0] * m[i][0] + m[3][1] * m[i][1] + m[3][2] * m[i][2]);
    put_vec(c + C_INVERSE + 48, back[0], back[1], back[2], 1.0f);
    put_vec(c + C_PLACE, m[3][0], m[3][1], m[3][2], 1.0f);
    const float u = fx_f32(c + C_AXLE_LOCAL), v = fx_f32(c + C_AXLE_LOCAL + 4), size = hypotf(m[0][0], m[0][1]), dx = m[0][0] / size, dy = m[0][1] / size, nose = fx_f32(c + C_NOSE);
    const float x = m[3][0] + u * m[0][0] + v * m[1][0], y = m[3][1] + u * m[0][1] + v * m[1][1], z = m[3][2] - 65.0f;
    put_vec(c + C_GUIDE, x, y, z, 1.0f);
    put_vec(c + C_FRONT, x + nose * dx, y + nose * dy, z, 1.0f);
    put_vec(c + C_AXLE, x + s->ahead * dx - s->beside * dy, y + s->ahead * dy + s->beside * dx, z, 1.0f);
}

static int open_town(const char* name)
{
    FILE* const f = fopen(name, "rb");
    if (!f) return 0;
    s_size = (uint32_t)fread(s_town, 1, sizeof s_town, f);
    fclose(f);
    uint32_t at = HEADER;
    for (uint32_t i = 0; i < fx_u32(s_town + H_ROADS); i++) at += fx_u32(s_town + at);
    s_first_obstacle = at + fx_u32(s_town + H_LINKS) * LINK;
    s_people = fx_u32(s_town + H_OBSTACLES);
    s_first_car = s_first_obstacle + s_people * OBSTACLE;
    s_all = fx_u32(s_town + H_CARS);
    s_lamps = fx_u32(s_town + H_LIGHTS);
    if (s_all > MOST || s_people > 256 || s_first_car + s_all * CAR + s_lamps * LIGHT > s_size) return 0;
    s_middle[0] = s_middle[1] = 0;
    for (uint32_t i = 0; i < s_people; i++) for (int k = 0; k < 2; k++) s_middle[k] += fx_f32(s_town + s_first_obstacle + i * OBSTACLE + 4 * k) / (float)s_people;
    for (uint32_t i = 0; i < s_all; i++) {
        const uint8_t* const c = s_town + s_first_car + i * CAR;
        float m[4], guide[4], axle[4];
        get_vec(c + C_MATRIX, m); get_vec(c + C_GUIDE, guide); get_vec(c + C_AXLE, axle);
        const float size = hypotf(m[0], m[1]), dx = axle[0] - guide[0], dy = axle[1] - guide[1];
        s_spot[i].ahead = (dx * m[0] + dy * m[1]) / size;
        s_spot[i].beside = (dy * m[0] - dx * m[1]) / size;
    }
    return 1;
}

/* a new one for a car that is gone: any road, lane and place, 100 to 140 m away, and nobody within 15 m */
static int arrive(uint8_t* own, uint32_t i, uint32_t time)
{
    uint8_t* const c = own + s_first_car + i * CAR;
    uint32_t road = HEADER;
    for (uint32_t n = (uint32_t)(chance() * (float)fx_u32(own + H_ROADS)); n; n--) road += fx_u32(own + road);
    const uint8_t* const l = own + road + fx_u32(own + road + R_LANES + 4) + (uint32_t)(chance() * (float)fx_u32(own + road + R_LANES)) * LANE;
    if (!l[L_OPEN]) return 0;
    const uint32_t forward = fx_u32(l + L_FORWARD), all = forward + fx_u32(l + L_BACKWARD), number = (uint32_t)(chance() * (float)all);
    const float width = fx_f32(l + L_WIDTH), middle = 2.0f * fx_f32(l + L_MARGIN), full = (float)all * width + middle;
    const float across = (((float)number + 0.5f) * width + (number < forward ? 0.0f : middle)) / full;
    const float s = chance() * (float)(fx_u32(l + L_POINTS) - 1);
    const uint32_t p = (uint32_t)s;
    float a[4], b[4], d[4], at[2];
    get_vec(l + fx_u32(l + L_LEFT) + 16 * p, a); get_vec(l + fx_u32(l + L_LEFT) + 16 * p + 16, b);
    for (int k = 0; k < 2; k++) at[k] = (1.0f - across) * (a[k] + (s - (float)p) * (b[k] - a[k]));
    get_vec(l + fx_u32(l + L_RIGHT) + 16 * p, a); get_vec(l + fx_u32(l + L_RIGHT) + 16 * p + 16, b);
    for (int k = 0; k < 2; k++) at[k] += across * (a[k] + (s - (float)p) * (b[k] - a[k]));
    get_vec(l + fx_u32(l + L_ALONG) + 16 * p, d);
    const float far = hypotf(at[0] - s_middle[0], at[1] - s_middle[1]), to = (number < forward ? -1.0f : 1.0f) / hypotf(d[0], d[1]);
    if (far < 10000.0f || far > 14000.0f) return 0;
    for (uint32_t k = 0; k < s_all; k++) {
        const uint8_t* const o = own + s_first_car + k * CAR;
        if (k != i && int_at(o + C_STATE) != NONE && hypotf(fx_f32(o + C_PLACE) - at[0], fx_f32(o + C_PLACE + 4) - at[1]) < 1500.0f) return 0;
    }
    float m[4][4] = { { d[0] * to, d[1] * to, 0, 0 }, { -d[1] * to, d[0] * to, 0, 0 }, { 0, 0, 1, 0 }, { at[0], at[1], 60.0f, 1 } };
    place_car(c, &s_spot[i], m);
    memset(c + C_VELOCITY, 0, 16);
    memset(c + C_HERE, 0xFF, 12); memset(c + C_FROM, 0xFF, 12); memset(c + C_NEXT, 0xFF, 12);
    uint32_t n = 0;
    for (uint32_t r = HEADER; r != road; r += fx_u32(own + r)) n++;
    fx_put32(c + C_HERE, n);
    fx_put32(c + C_HERE + 4, (uint32_t)(l - (own + road) - fx_u32(own + road + R_LANES + 4)) / LANE);
    fx_put32(c + C_HERE + 8, number);
    fx_put32(c + C_STATE, 2); fx_put32(c + C_SPEED, 0); fx_put32(c + C_TARGET, 0); fx_put32(c + C_WANTED, 0); fx_put32(c + C_TURN, 0); fx_put32(c + C_SIDE, 0);
    fx_put32(c + C_ROUTE, 0); fx_put32(c + C_AT, 0); fx_put32(c + C_SINCE, time); fx_put32(c + C_LOOKED, time); c[C_STOPPED] = 0;
    fx_put32(c + C_NEW_LANE, (uint32_t)NONE); fx_put32(c + C_OLD_LANE, (uint32_t)NONE); fx_put32(c + C_LIGHT_SEEN, (uint32_t)NONE);
    fx_put32(c + C_ARRIVED, (uint32_t)NEVER); fx_put32(c + C_HORN, (uint32_t)NEVER);
    return 1;
}

enum { DRIVE, SPEED, ALL_SPEED, FAST, CREEP, CROSSING, STANDS_LINE, STANDS_ELSE, ROOM_STANDS, ROOM_DRIVES, HORNS, LEFT, WHAT };
static const char* const s_what[WHAT] = { "cars over 1 (as the log)", "  their mean speed", "mean speed of ALL cars", "  of those over 200", "cars at 1 to 60", "on a crossing", "stand at the line",
    "stand elsewhere", "room ahead, under 60", "room ahead, over 200", "horns, a minute", "left, a minute" };

/* from a car's front to the back of the one before it on its lane */
static float room_ahead(const uint8_t* own, const uint8_t* c)
{
    float least = 1e9f, at[4], ahead[4], other[4];
    get_vec(c + C_FRONT, at); get_vec(c + C_MATRIX, ahead);
    for (uint32_t k = 0; k < s_all; k++) {
        const uint8_t* const o = own + s_first_car + k * CAR;
        if (o == c || int_at(o + C_STATE) != 3 || !same_words(o + C_HERE, c + C_HERE, 3)) continue;
        get_vec(o + C_PLACE, other);
        const float far = (other[0] - at[0]) * ahead[0] + (other[1] - at[1]) * ahead[1];
        if (far > 0.0f && far < least) least = far;
        if (far > 0.0f && far == least) least = far - fx_f32(o + C_HALF);
    }
    return least;
}

/* One run of a town. 0: the job did not take it */
static int run_whole(int rate, float seconds, int people, uint32_t seed, double* m)
{
    static uint8_t own[0x40000];
    static float stood[MOST];
    uint8_t held[MOST];
    traffic_t* const t = get_traffic();
    const float step = 1.0f / (float)rate;
    memcpy(own, s_town, s_size);
    memset(stood, 0, sizeof stood);
    for (uint32_t i = 0; i < s_all; i++) { uint8_t* const c = own + s_first_car + i * CAR; held[i] = c[C_STOPPED] = s_held && c[C_STOPPED]; }
    s_rand = seed * 7919u + 17u;
    const uint32_t begin = fx_u32(own + H_TIME) + (uint32_t)(chance() * 43200.0f);
    for (uint32_t i = 0; i < s_people; i++) for (int k = 0; k < 2; k++) {
        const uint8_t* const o = own + s_first_obstacle + i * OBSTACLE;
        s_walk[i][k] = fx_f32(o + 4 * k); s_walk[i][k + 2] = people == 2 ? fx_f32(o + O_VELOCITY + 4 * k) : 0.0f;
    }
    fx_put32(own + H_STEP, fx_bits(step));
    double sum = 0, drive = 0, crossing = 0, line = 0, other = 0, gone = 0, horns = 0, here = 0, fast = 0, fast_sum = 0, creep = 0, rooms[2] = { 0 }, room_sum[2] = { 0 };
    const int frames = (int)(seconds * (float)rate + 0.5f);
    double due = 0;
    for (int f = 0; f < frames; f++) {
        const uint32_t time = begin + (uint32_t)((double)f * 1440.0 / rate + 0.5);
        fx_put32(own + H_TIME, time);
        for (uint32_t i = 0; i < s_people; i++) {                   /* they walk three seconds to and three seconds fro */
            uint8_t* const o = own + s_first_obstacle + i * OBSTACLE;
            const float turn = fmodf((float)f * step + (float)i, 6.0f), to = turn < 3.0f ? 1.0f : -1.0f, far = turn < 3.0f ? turn : 6.0f - turn;
            if (!people) o[O_IGNORED] = 1;
            for (int k = 0; k < 2; k++) { fx_put32(o + 4 * k, fx_bits(s_walk[i][k] + far * s_walk[i][k + 2])); fx_put32(o + O_VELOCITY + 4 * k, fx_bits(to * s_walk[i][k + 2])); }
        }
        const unsigned floats = fx_floats_cut();
        const int done = read_layout(t, see_store, own, s_size) && run_traffic(t);
        fx_floats_off(floats);
        if (!done) return 0;
        memcpy(own + s_first_car, t->out, s_all * CAR + s_lamps * LIGHT);
        int may = (due += 30.0 / rate) >= 1.0;                      /* as the word `arrivals` has it: 30 attempts a second */
        if (may) due -= 1.0;
        for (uint32_t i = 0; i < s_all; i++) {
            uint8_t* const c = own + s_first_car + i * CAR;
            const int32_t state = int_at(c + C_STATE);
            if (state == NONE) { if (may) { arrive(own, i, time); may = 0; } continue; }
            const float v = fx_f32(c + C_SPEED), x = fx_f32(c + C_PLACE), y = fx_f32(c + C_PLACE + 4);
            c[C_STOPPED] = held[i];
            horns += c[C_FLAGS] >> 7;
            here++;
            if (v > 200.0f) { fast++; fast_sum += v; } else if (v > 1.0f && v < 60.0f) creep++;
            if (state == 3 && (v < 60.0f || v > 200.0f)) {
                const float room = room_ahead(own, c);
                if (room < 1500.0f) { rooms[v > 200.0f]++; room_sum[v > 200.0f] += room; }
            }
            if (state == 4) crossing++;
            if (v > 1.0f) { drive++; sum += v; }
            else if (int_at(c + C_ARRIVED) != NEVER) line++;
            else other++;
            stood[i] = v > 1.0f || state != 3 || int_at(c + C_NEXT) != NONE ? 0.0f : stood[i] + step;     /* (at the end of a street that leads nowhere) */
            if (hypotf(x - s_middle[0], y - s_middle[1]) > 14000.0f || stood[i] > 2.0f) { fx_put32(c + C_STATE, (uint32_t)NONE); stood[i] = 0; gone++; continue; }
            if (v == 0.0f) { memset(c + C_VELOCITY, 0, 16); continue; }
            float n[4][4];
            for (int k = 0; k < 3; k++) get_vec(c + C_NEXT_MATRIX + 16 * k, n[k]);
            for (int k = 0; k < 3; k++) { const float size = sqrtf(n[k][0] * n[k][0] + n[k][1] * n[k][1] + n[k][2] * n[k][2]); for (int j = 0; j < 3; j++) n[k][j] /= size; }
            n[3][0] = fx_f32(c + C_NEXT_PLACE); n[3][1] = fx_f32(c + C_NEXT_PLACE + 4); n[3][2] = fx_f32(c + C_PLACE + 8);
            put_vec(c + C_VELOCITY, (n[3][0] - x) / step, (n[3][1] - y) / step, 0, 0);
            place_car(c, &s_spot[i], (const float (*)[4])n);
        }
    }
    m[DRIVE] = drive / frames; m[SPEED] = sum / fmax(1, drive); m[ALL_SPEED] = sum / fmax(1, here); m[FAST] = fast_sum / fmax(1, fast); m[CREEP] = creep / frames; m[CROSSING] = crossing / frames;
    m[STANDS_LINE] = line / frames; m[STANDS_ELSE] = other / frames; m[ROOM_STANDS] = room_sum[0] / fmax(1, rooms[0]); m[ROOM_DRIVES] = room_sum[1] / fmax(1, rooms[1]);
    m[HORNS] = horns / seconds * 60; m[LEFT] = gone / seconds * 60;
    return 1;
}

/* ---- single cars. Values of the size that the game's drivers have ---- */
static void driver(uint32_t i, uint32_t road, float far, float speed, float pace)
{
    put_car(i, road, 0, far, speed);
    const uint32_t c = car_ea(i);
    PF(c + C_GAS_TIME, 1.0f); PF(c + C_BRAKE_TIME, 2.0f); PF(c + C_CAUTION, 1.5f); PF(c + C_TURN_SPEED, 700.0f); PF(c + C_GAP, 250.0f);
    PF(c + C_MAX_GAS, 1000.0f); PF(c + C_MAX_BRAKE, 4000.0f); PF(c + C_PACE, pace);
}
enum { SCENE_NUMBERS = 10 };
static const char* const s_scene[SCENE_NUMBERS] = { "straight on: way in 5 s", "straight on: speed after 2 s", "behind a slower one: way in 8 s", "  room between them then",
    "closing up: way until it stands", "  as the log sees it: seconds over 1", "  and their mean speed", "a turn: s until it is around", "red light: s until it is over", "  its front from the line" };
static float s_far[2];                          /* how far each has gone; their speeds */
static float s_fast[2];
static int go_on(uint32_t kind, int rate, int frame)
{
    float x[2], y[2];
    for (uint32_t i = 0; i < s_ncars; i++) { x[i] = GF(car_ea(i) + C_GUIDE); y[i] = GF(car_ea(i) + C_GUIDE + 4); }
    (void)kind;
    if (!step_town(1.0f / (float)rate)) return 0;
    s_time = 100000u + (uint32_t)((double)(frame + 1) * 1440.0 / rate + 0.5);       /* (whole ticks as the game counts them) */
    P32(s_in + H_TIME, s_time);
    for (uint32_t i = 0; i < s_ncars; i++) { s_far[i] += hypotf(GF(car_ea(i) + C_GUIDE) - x[i], GF(car_ea(i) + C_GUIDE + 4) - y[i]); s_fast[i] = GF(car_ea(i) + C_SPEED); }
    return 1;
}
static void scenes(int rate, float* m)
{
    const float step = 1.0f / (float)rate;
    build_town(1, 1, 0, step);
    PF(lane_ea(0) + L_SPEED, 1120.0f);
    driver(0, 0, 5800, 0, 0.95f);
    s_far[0] = s_far[1] = 0;
    for (int f = 0; f < 5 * rate && go_on(1, rate, f); f++) if (f + 1 == 2 * rate) m[1] = s_fast[0];
    m[0] = s_far[0];

    build_town(1, 2, 0, step);
    PF(lane_ea(0) + L_SPEED, 1120.0f);
    driver(0, 0, 4300, 400, 0.4f);
    driver(1, 0, 5800, 1000, 1.1f);
    s_far[0] = s_far[1] = 0;
    for (int f = 0; f < 8 * rate && go_on(1, rate, f); f++) {}
    m[2] = s_far[1]; m[3] = between(0, 1) - 480.0f;

    build_town(1, 2, 0, step);                                      /* one stands on the street, the other comes from behind */
    PF(lane_ea(0) + L_SPEED, 1120.0f);
    driver(0, 0, 2500, 0, 0.0f);
    driver(1, 0, 5800, 1000, 1.0f);
    s_far[0] = s_far[1] = 0;
    float seen = 0, sum = 0;
    for (int f = 0; f < 25 * rate; f++) {
        at_ea(car_ea(0) + C_STOPPED)[0] = 1;
        if (!go_on(1, rate, f)) break;
        if (s_fast[1] > 1.0f) { seen += step; sum += s_fast[1] * step; }
    }
    m[4] = s_far[1]; m[5] = seen; m[6] = sum / fmaxf(seen, step);

    build_town(1, 1, 0, step);
    PF(lane_ea(0) + L_SPEED, 1120.0f);
    driver(0, 0, 3000, 900, 1.0f);
    P32(car_ea(0) + C_DRIVER, 0); P32(car_ea(0) + C_WANTED, 4);
    int over = 0;
    m[7] = 0;
    for (int f = 0; f < 20 * rate && go_on(1, rate, f); f++) {
        const uint32_t state = G32(car_ea(0) + C_STATE);
        if (state == 4) over = 1;
        if (over && state == 3) { m[7] = (float)(f + 1) * step; break; }
    }

    build_town(3, 1, 0, step);
    PF(lane_ea(0) + L_SPEED, 1120.0f);
    driver(0, 0, 2500, 900, 1.0f);
    m[8] = m[9] = 0;
    int waits = 0;
    for (int f = 0; f < 40 * rate && go_on(3, rate, f); f++) {
        const uint32_t state = G32(car_ea(0) + C_STATE);
        if (state == 3 && s_fast[0] == 0.0f && !waits) { waits = 1; m[9] = from_line(0, 0); }
        if (state == 4) over = 2;
        if (over == 2 && state == 3) { m[8] = (float)(f + 1) * step; break; }
    }
}

int main(int argc, char** argv)
{
    int rates[8] = { 30, 60, 120, 144, 300 }, many = 5, runs = 1, people = 2, tell = 0, towns = 0;
    float seconds = 60.0f;
    static double sum[8][WHAT], square[8][WHAT];
    static int count[8];
    for (int a = 1; a < argc; a++) {
        if (!strncmp(argv[a], "-s=", 3)) { seconds = (float)atof(argv[a] + 3); continue; }
        if (!strncmp(argv[a], "-n=", 3)) { runs = atoi(argv[a] + 3); continue; }
        if (!strncmp(argv[a], "-p=", 3)) { people = atoi(argv[a] + 3); continue; }
        if (!strcmp(argv[a], "-v")) { tell = 1; continue; }
        if (!strcmp(argv[a], "-held")) { s_held = 1; continue; }
        if (!strncmp(argv[a], "-r=", 3)) { many = 0; for (const char* p = argv[a] + 3; p && many < 8; p = strchr(p, ',')) rates[many++] = atoi(p += *p == ','); continue; }
        if (!open_town(argv[a])) { printf("cannot use %s\n", argv[a]); return 2; }
        towns++;
        for (int r = 0; r < many; r++) for (int n = 0; n < runs; n++) {
            double m[WHAT];
            if (!run_whole(rates[r], seconds, people, (uint32_t)(towns * 1000 + n), m)) { printf("%s: the job declined at %d\n", argv[a], rates[r]); continue; }
            count[r]++;
            for (int k = 0; k < WHAT; k++) { sum[r][k] += m[k]; square[r][k] += m[k] * m[k]; }
            if (tell) printf("%s %d: %.2f x %.1f\n", argv[a], rates[r], m[DRIVE], m[SPEED]);
        }
    }
    if (!towns) {
        s_in = take_ea(IN_SIZE); s_to_cars = take_ea(CARS_MAX * CAR); s_to_lights = take_ea(LIGHTS_MAX * LIGHT);
        float m[8][SCENE_NUMBERS] = { { 0 } };
        printf("%-38s", "single cars");
        for (int r = 0; r < many; r++) { scenes(rates[r], m[r]); printf("%16d", rates[r]); }
        for (int k = 0; k < SCENE_NUMBERS; k++) {
            printf("\n%-38s", s_scene[k]);
            for (int r = 0; r < many; r++) printf("%9.2f%+6.1f%%", (double)m[r][k], m[0][k] != 0.0f ? 100.0 * (double)(m[r][k] / m[0][k] - 1.0f) : 0.0);
        }
        printf("\n");
        return fake_end("traffic_rates");
    }
    printf("%d towns, %d run(s) of %.0f s each\n%-26s", towns, runs, seconds, "");
    for (int r = 0; r < many; r++) printf("%22d", rates[r]);
    for (int k = 0; k < WHAT; k++) {
        printf("\n%-26s", s_what[k]);
        const double first = count[0] ? sum[0][k] / count[0] : 0;
        for (int r = 0; r < many; r++) {
            const double n = count[r], mean = n ? sum[r][k] / n : 0, error = n > 1 ? sqrt(fmax(0, square[r][k] / n - mean * mean) / (n - 1)) : 0;
            printf("%9.2f+-%-5.2f%+5.1f%%", mean, error, first != 0 ? 100.0 * (mean / first - 1.0) : 0.0);
        }
    }
    printf("\n");
    return 0;
}
