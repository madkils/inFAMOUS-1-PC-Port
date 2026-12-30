/* jobmod_c4539324c102.c -- the traffic job: every car near the player finds its way along the lanes, waits at lights and
 * junctions, keeps clear of what is in front of it, and gets its place for the next frame.
 *
 * WHAT THE JOB DOES
 * Buffer set 0 holds the roads around the player (lanes and junctions), the obstacles (people, parked cars: a circle and a
 * velocity), the cars (816 bytes each) and the traffic lights. The job
 *
 *   1. turns the traffic lights with the clock;
 *   2. for each car: finds where on its lane it is, goes on to the crossing, to the next road or to the lane beside when it is
 *      time, lays a way of up to five points ahead of the car, finds how sharp that way turns, how fast the car may be and
 *      where its wheels point;
 *   3. finds for each two that are close to each other who goes first, and sorts all of them by that;
 *   4. in this order, for each car: the acceleration to its wanted speed, or to stop at the line; then where the car would be
 *      after 0.05, 0.1, ... 3.2 seconds, and whether it meets one of those that go before it there: if so it brakes. The speed
 *      after this frame and the matrix the car then has are the result;
 *   5. sends the cars and the lights back. The game names a place only for what there is: parameter 2 is that of the cars, parameter
 *      3 that of the lights; without a car, parameter 2 is that of the lights.
 *
 * WHAT RUNS WHEN
 *   run            the whole job on the game's memory (njob.h): roads, links and obstacles are read where they are; only the cars and
 *                  the lights, which change, are worked on as a copy and sent once at the end.
 *   traffic_job    0xFAC8, the translated job's entry, with the same core: when run() has declined or is off (PS3_PC_FX without
 *                  `traffic`, fx_pc.h). What the core does not take is handed to the translated 0xCD88. PS3_SPU_NATIVE=0: the
 *                  translated code does everything.
 * The core declines, with nothing written, only on what no map should have: more cars, lights, points or arms than there is room
 * for (several times what the PS3 had room for: cars and people together 1,024 for its 128), a car in no known state, lanes, junctions or links that name something outside of the buffer, a lane number that its road does
 * not have, results that are no numbers.
 *
 * HOW IT IS FAST
 * The PS3's code looks up everything anew: a car's lane five times for five points, a way's length for each of the eight moments, an
 * angle by two arc tangents for each of 150 places. Here
 *   - what depends on a lane or a way alone (its borders, its steps, their lengths and inverses) is computed once;
 *   - a car's places at four moments are computed at once, and only when somebody comes after it or it after somebody;
 *   - distances are compared four at a time, and only what comes near goes through the exact test of the outlines, which needs no
 *     division.
 *
 * WHAT DIFFERS FROM THE PS3
 * Quotients, roots and angles are the PC's own; the PS3's were off by one or two last digits (an angle between two directions by up
 * to 1/3000: a wanted speed may differ by 0.5 of 2000, no more). All else is computed in the same order and cut off the same way,
 * so that what is exactly equal there falls to the same side here. The lights, states, lanes, turns, signals and who goes first are
 * the same. A place differs by less than 1/100 of a unit in a step. Two things rest on the last digit of the PS3's sums, and come out
 * otherwise about as often as when a car there stands 1/10000 of a unit elsewhere:
 *   - whether a car that already stands as close behind another one as it may brakes for one step more;
 *   - the circle on which a car turns when its two lanes are nearly in one line or nearly beside each other (up to some units wide).
 * The random choice of a turn is the PS3's, number for number: it decides where a car goes.
 * In frames shorter than 1/60 s the speed below which a car stands goes with the frame (short_frames.h).
 */
#include <stdio.h>

#include "fx_check.h"
#include "../spoons.h"
#include "short_frames.h"

void spu_indirect_branch(spu_context* ctx);

#define likely(x)   __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)
#define INLINE      static inline __attribute__((always_inline))
#define COLD        static __attribute__((noinline, cold))

/* ------------------------------------------------------------------------------------------------------------------ */
/* Layouts                                                                                                             */
/* ------------------------------------------------------------------------------------------------------------------ */
enum {
    /* the buffer. Behind the header: roads (each begins with its size), links, obstacles, cars, lights */
    H_TIME          = 0x00,      /* the clock, 1440 a second */
    H_STEP          = 0x04,      /* f: seconds of this frame */
    H_ROADS         = 0x08,
    H_LINKS         = 0x0C,
    H_OBSTACLES     = 0x10,
    H_CARS          = 0x14,
    H_LIGHTS        = 0x18,
    HEADER          = 0x20,
    LINK            = 32,        /* two times {road, junction, lane}: there one road goes on as the other */

    /* a road */
    R_LANES         = 0x08,      /* count, offset */
    R_JUNCTIONS     = 0x10,      /* count, offset */

    /* a lane: a roadway of `forward` lanes and beside them `backward` ones, from the left border to the right one. Its offsets
     * count from itself, those of the centre points from +0x10. Its lines have L_POINTS points */
    LANE            = 272,
    L_OPEN          = 0x08,      /* b */
    L_POINTS        = 0x18,
    L_CENTRE        = 0x1C,      /* offsets of: the points of the middle line */
    L_MARGIN        = 0xC0,      /* f: half of what lies between the directions; and the width of one lane */
    L_WIDTH         = 0xC4,
    L_FORWARD       = 0xC8,
    L_BACKWARD      = 0xCC,
    L_SPEED         = 0xD0,      /* f: a second how far */
    L_ALONG         = 0xD4,      /*   the directions from each point to the next */
    L_LEFT          = 0xD8,      /*   the borders' points */
    L_RIGHT         = 0xDC,
    L_LEFT_AT       = 0xE0,      /*   how far along the left border each point is, and the right one */
    L_RIGHT_AT      = 0xE4,
    L_LEFT_OUT      = 0xE8,      /*   the normals of the borders */
    L_RIGHT_OUT     = 0xEC,
    L_END           = 0xF0,      /* for each direction {its junction, where it stops at the left border, at the right (f, points.part)} */
    END             = 12,

    /* a junction */
    JUNCTION        = 240,
    J_KIND          = 0xC0,      /* 1: go; 2: first come first served; 3: traffic lights; 4: only a seam between two roads */
    J_ARMS          = 0xE0,      /* count, offset */
    J_GREEN         = 0xE8,      /* f: seconds */
    J_YELLOW        = 0xEC,
    ARM             = 32,
    A_LANE          = 0x00,
    A_LIGHT         = 0x04,
    A_END           = 0x08,      /* b: which end of the lane it is */
    A_DIRECTION     = 0x0C,      /* f */

    /* a traffic light. States: 0 red, 1 yellow, 2 green */
    LIGHT           = 32,
    S_ROAD          = 0x00,
    S_STATE         = 0x08,
    S_SINCE         = 0x0C,
    S_CHANGES       = 0x10,

    /* an obstacle */
    OBSTACLE        = 48,
    O_VELOCITY      = 0x10,      /* (at 0: its place and radius) */
    O_IGNORED       = 0x20,      /* b */

    /* a car */
    CAR             = 816,
    C_MATRIX        = 0x000,
    C_INVERSE       = 0x040,
    C_PLACE         = 0x080,
    C_FRONT         = 0x090,
    C_GUIDE         = 0x0B0,     /* the point of it that goes along the lane */
    C_AXLE_LOCAL    = 0x0C0,     /* the point it turns around, in the car */
    C_AXLE          = 0x0D0,     /* and in the world */
    C_VELOCITY      = 0x0E0,
    C_FEELERS       = 0x0F0,     /* out: four points beside and before it, in the car's space */
    C_NEXT_PLACE    = 0x130,     /* out */
    C_NEXT_MATRIX   = 0x140,     /* out */
    C_STATE         = 0x180,     /* 2 new, 3 on a lane, 4 on a crossing, 5 changing lanes, -1 none */
    C_SINCE         = 0x184,
    C_HERE          = 0x188,     /* {road, lane, number of the lane from the left}: where it is, or goes to when crossing */
    C_ALONG         = 0x194,     /* out: where on the lane: points.part, and 0..1 from left to right */
    C_ACROSS        = 0x198,
    C_FROM          = 0x19C,     /* the same as C_HERE for where it came from, when crossing */
    C_ROUTE         = 0x1A8,     /* the way over the crossing: count, then {x, y} each */
    C_WAY           = 0x22C,     /* out: the way ahead */
    C_AT            = 0x260,     /* out: where it is on its way: points.part */
    C_SPEED         = 0x264,     /* out */
    C_STEERING      = 0x268,     /* out: the angle of its wheels */
    C_ARRIVED       = 0x26C,     /* when it came to the line, -14400: not yet */
    C_LOOKED        = 0x270,     /* when it last looked whether the lane beside is free */
    C_LIGHT_SEEN    = 0x274,     /* the changes of the light when it began to cross */
    C_SIGNAL        = 0x278,     /* out: how it signals a turn */
    C_FLAGS         = 0x27C,     /* out, b: 0x80 sounds its horn, 0x40 */
    C_HORN          = 0x280,     /* when it last did */
    C_TOP_SPEED     = 0x288,
    C_MAX_GAS       = 0x28C,
    C_MAX_BRAKE     = 0x290,
    C_MAX_STEERING  = 0x294,
    C_NOSE          = 0x298,     /* from C_GUIDE to its front */
    C_GAP           = 0x2A4,     /* the distance it keeps */
    C_GAS_TIME      = 0x2A8,
    C_BRAKE_TIME    = 0x2AC,
    C_CAUTION       = 0x2B0,     /* seconds */
    C_TURN_SPEED    = 0x2B4,
    C_PACE          = 0x2B8,     /* of the road's speed */
    C_MIDDLE        = 0x2C0,     /* its box in its own space: middle, half size, radius */
    C_HALF          = 0x2D0,
    C_RADIUS        = 0x2DC,
    C_STOPPED       = 0x2E0,     /* b: it must stand still */
    C_DRIVER        = 0x2E4,     /* 0..4: how it drives */
    C_CRUISE        = 0x300,     /* the speed it wants on a straight road */
    C_WANTED        = 0x304,     /* the turn it wants */
    C_TARGET        = 0x308,     /* out: the speed it wants now */
    C_NEXT          = 0x30C,     /* the same as C_HERE for where it goes next, -1: not chosen */
    C_TURN          = 0x318,     /* the turn there: 1 and 4 to the sides, 2 straight on */
    C_SIDE          = 0x31C,     /* the side to which it would change lanes: 1, 4 */
    C_NEW_LANE      = 0x320,     /* the number of the lane there, -1: none */
    C_OLD_LANE      = 0x324,     /* the one that it comes from */

    /* limits of this file */
    BUFFER_MAX      = 0x40000,   /* (the game sends no more with a job) */
    STORE_END       = 0x3F000,   /* .. and in a local store: up to the stack */
    ROADS_MAX       = 128,       /* (the game names no more) */
    CARS_MAX        = 256,
    LIGHTS_MAX      = 1024,
    NODES_MAX       = 1024,      /* cars and obstacles */
    NODE_WORDS      = NODES_MAX / 64,
    EDGES_MAX       = 16383,
    PS3_ROADS       = 16,        /* the PS3's tables: it does not look whether there is room and writes on over what lies behind them */
    PS3_NODES       = 128,
    PS3_EDGES       = 511,       /* the PS3's: who goes before whom beyond that is forgotten */
    LINE_MAX        = 64,        /* points of a lane's line */
    ARMS_MAX        = 16,
    ACROSS_MAX      = 64,        /* lanes beside each other */
    POINTS_MAX      = 16,        /* points of a way */
    AHEAD           = 5,         /* points laid before a car */
    MOMENTS         = 7,         /* moments that a car looks at */
    NEVER           = -14400,
    NONE            = -1,
};

/* the moments: 0.05 0.1 0.2 0.4 0.8 1.6 3.2 seconds (and one more to fill four). Like the other constants cut off, not rounded, as
 * the PS3 has them */
static const float MOMENT[8] = { 0.049999997f, 0.099999994f, 0.19999999f, 0.39999998f, 0.79999995f, 1.5999999f, 3.1999998f, 3.1999998f };

/* ------------------------------------------------------------------------------------------------------------------ */
/* Arithmetic                                                                                                          */
/* ------------------------------------------------------------------------------------------------------------------ */
typedef float real;
typedef __m128 vec;

#define PI        3.1415925f
#define TURN      6.283185f
#define LARGE     0x53800000u       /* 2^40: no result is as large */
#define NO_LENGTH 1e-30f            /* a length squared */
#define NO_WAY    1e-4f
#define SECONDS   0.0006944444f        /* 1 / 1440 */
#define FURTHEST  3.4028235e38f

INLINE real size_of(real x) { return fx_float(fx_bits(x) & 0x7FFFFFFFu); }
INLINE int32_t whole(real x) { return _mm_cvttss_si32(_mm_set_ss(x)); }
INLINE real mul_add(real a, real b, real c)                                                 /* a b + c */
{
#if defined(__FMA__)
    return _mm_cvtss_f32(_mm_fmadd_ss(_mm_set_ss(a), _mm_set_ss(b), _mm_set_ss(c)));
#else
    return a * b + c;
#endif
}

#define EACH FX_ALL
INLINE vec same(real x) { return _mm_set1_ps(x); }
INLINE vec v_choose(vec no, vec yes, vec mask) { return _mm_blendv_ps(no, yes, mask); }
INLINE vec v_size(vec a) { return _mm_and_ps(a, _mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF))); }
INLINE vec v_minus(vec a) { return _mm_xor_ps(a, _mm_set1_ps(-0.0f)); }
INLINE vec only_xy(vec v) { return _mm_movelh_ps(v, _mm_setzero_ps()); }
INLINE vec in_plane(real x, real y) { return _mm_setr_ps(x, y, 0.0f, 0.0f); }
INLINE real get_x(vec v) { return _mm_cvtss_f32(v); }
INLINE real get_y(vec v) { return _mm_cvtss_f32(EACH(v, 1)); }
INLINE real get_z(vec v) { return _mm_cvtss_f32(EACH(v, 2)); }
INLINE real dot2(vec a, vec b) { const vec p = _mm_mul_ps(a, b); return get_x(p) + get_y(p); }

INLINE int32_t int_at(const uint8_t* p) { return (int32_t)fx_u32(p); }

/* The same angle between -pi and pi */
INLINE real half_turn(real a)
{
    if (likely(!(-PI > a) && !(a > PI))) return a;
    const real b = a + PI, rest = b - (real)whole(b / TURN) * TURN;
    return (0.0f > rest ? rest + TURN : rest) - PI;
}

/* The angles of four directions, right to 1 in 10^6 */
INLINE vec angles_of(vec y, vec x)
{
    const vec zero = _mm_setzero_ps(), ax = v_size(x), ay = v_size(y), steep = _mm_cmpgt_ps(ay, ax);
    const vec r = _mm_div_ps(_mm_min_ps(ax, ay), _mm_max_ps(_mm_max_ps(ax, ay), same(NO_LENGTH))), r2 = _mm_mul_ps(r, r);
    vec p = fx_mad(r2, same(0.00286622578f), same(-0.0161657371f));
    p = fx_mad(p, r2, same(0.0429096147f));
    p = fx_mad(p, r2, same(-0.0752896369f));
    p = fx_mad(p, r2, same(0.106562637f));
    p = fx_mad(p, r2, same(-0.142088994f));
    p = fx_mad(p, r2, same(0.199935511f));
    p = fx_mad(p, r2, same(-0.333331466f));
    vec a = fx_mad(p, _mm_mul_ps(r2, r), r);
    a = v_choose(a, _mm_sub_ps(same(0.5f * PI), a), steep);
    a = v_choose(a, _mm_sub_ps(same(PI), a), _mm_cmpgt_ps(zero, x));
    return v_choose(a, v_minus(a), _mm_cmpgt_ps(zero, y));
}
INLINE real angle_of(real y, real x) { return _mm_cvtss_f32(angles_of(_mm_set_ss(y), _mm_set_ss(x))); }

/* ------------------------------------------------------------------------------------------------------------------ */
/* The job's data                                                                                                      */
/* ------------------------------------------------------------------------------------------------------------------ */
/* A way: up to POINTS_MAX points, and what depends on each step from one to the next. */
typedef struct {
    int32_t count;
    real x[POINTS_MAX + 4], y[POINTS_MAX + 4];
    real dx[POINTS_MAX], dy[POINTS_MAX];
    real length[POINTS_MAX], per_length[POINTS_MAX];
    real per_square[POINTS_MAX];                /* 1 / length squared; 0 for a step of no length */
    real to_unit[POINTS_MAX];                   /* 1 / length; 0: it has no direction */
} way_t;

/* A car at four moments, twice. */
typedef struct {
    real x[8], y[8];                            /* C_NEXT_PLACE */
    real cos[8], sin[8], up[8];                 /* of the turn from now */
    real middle_x[9], middle_y[9];              /* of its box (one more: read, not used) */
} places_t;

typedef struct {
    uint8_t* p;
    way_t way;                                  /* C_ROUTE when crossing, else C_WAY */
    real at, speed;                             /* C_AT, C_SPEED: after its turn, the new one */
    real to_line;                               /* from its nose to the line where its lane ends */
    uint32_t junction;                          /* at the end of its lane */
    real heading, axle_x, axle_y;
    vec rows[3], axle, middle;                  /* C_MATRIX, C_AXLE_LOCAL, C_MIDDLE without their w */
    uint32_t known;                             /* after its turn: `places` holds the first four: 1, the last four: 2 */
    places_t places;                            /* the places at the moments; after its turn: this frame's, then the moments */
} car_t;

/* Cars, then the obstacles that count. `before` has a bit for each one that goes before, directly or not. */
typedef struct {
    uint32_t count, cars, words;                /* words: of a row of `before` that are in use */
    const uint8_t* at[NODES_MAX];
    real x[NODES_MAX + 4], y[NODES_MAX + 4];
    uint64_t before[NODES_MAX][NODE_WORDS];
    uint32_t edges, most_edges;
    uint16_t next[EDGES_MAX + 1], first[NODES_MAX];                 /* lists of the ones directly after, the newest first */
    uint16_t to[EDGES_MAX + 1], waits[NODES_MAX];
    uint16_t order[NODES_MAX];
} nodes_t;

typedef struct {
    const uint8_t* at;
    const uint8_t *lane, *junction;             /* the first ones */
    uint32_t size, lanes, junctions;
    uint32_t light;                             /* its first light; >= traffic_t.lights: it has none */
} road_t;

/* All that one job needs; each thread has its own */
typedef struct {
    uint32_t wild;                              /* something came up that this file does not know */
    int32_t time;
    real step;
    real least_speed;                           /* a slower car stands: 1, less in frames shorter than 1/60 s (short_frames.h) */
    uint32_t roads, links, obstacles, cars, lights;                 /* how many */
    const uint8_t *link, *obstacle;
    road_t road[ROADS_MAX];
    uint32_t random_state, random_last, random_table[32], random_ready;
    nodes_t nodes;
    car_t car[CARS_MAX];
    __attribute__((aligned(16))) uint8_t out[CARS_MAX * CAR + LIGHTS_MAX * LIGHT];      /* the cars, behind them the lights */
    __attribute__((aligned(16))) uint8_t seam[BUFFER_MAX];          /* for a road that does not lie in one piece */
} traffic_t;

INLINE uint8_t* car_at(traffic_t* t, uint32_t i) { return t->out + i * CAR; }
INLINE uint8_t* light_at(traffic_t* t, uint32_t i) { return t->out + t->cars * CAR + i * LIGHT; }

/* A result that the game reads. Anything without sense ends up in one of them: no number of the input is looked at for itself */
INLINE void put_number(traffic_t* t, uint8_t* p, real x)
{
    const uint32_t v = fx_bits(x + 0.0f);                           /* (-0: 0, as on the PS3) */
    t->wild |= (v & 0x7FFFFFFFu) > LARGE;
    fx_put32(p, v);
}
INLINE void put_numbers(traffic_t* t, uint8_t* p, vec x)
{
    const vec v = _mm_add_ps(x, _mm_setzero_ps());
    const __m128i size = _mm_castps_si128(v_size(v));
    t->wild |= (uint32_t)_mm_movemask_epi8(_mm_cmpgt_epi32(size, _mm_set1_epi32((int)LARGE)));
    fx_put_vec(p, v);
}

/* the next whole number below x */
INLINE int32_t floor_of(traffic_t* t, real x)
{
    const int32_t i = whole(x);
    t->wild |= !(8388608.0f > size_of(x));
    return i - ((real)i > x);
}

INLINE int same_words(const uint8_t* a, const uint8_t* b, uint32_t words) { return memcmp(a, b, words * 4) == 0; }

/* The PS3's random numbers, 0..1. The clock is the seed of every frame, so that a frame's choices come out as they did there. */
COLD real random_part(traffic_t* t)
{
    uint32_t s = t->random_state;
    if (!t->random_ready) {
        for (uint32_t i = 0; i < 8; i++) s = s * 1664525u + 1013904223u;
        for (uint32_t i = 0; i < 32; i++) t->random_table[i] = s = s * 1664525u + 1013904223u;
        t->random_last = s;
        t->random_ready = 1;
    }
    uint32_t* const place = &t->random_table[t->random_last & 31];
    t->random_last = *place;
    t->random_state = *place = s * 1664525u + 1013904223u;
    return (real)(int32_t)(t->random_last & 0x3FFFFFFFu) * 0x1p-30f;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Junctions and traffic lights                                                                                        */
/* ------------------------------------------------------------------------------------------------------------------ */
/* A junction is known by its road's number and its own one there */
#define KEY(road, number) ((road) << 16 | (number))
#define NOWHERE 0xFFFFFFFFu

INLINE int inside(const road_t* r, const uint8_t* p, uint32_t size)
{
    const uint64_t from = (uint64_t)(p - r->at);
    return from <= r->size && size <= r->size - from;
}

/* Its arms; NULL (and wild): they are not there */
static const uint8_t* arms_of(traffic_t* t, uint32_t key, uint32_t* count)
{
    const road_t* const r = &t->road[key >> 16];
    const uint8_t* const p = r->junction + (key & 0xFFFF) * JUNCTION;
    const uint8_t* const first = p + fx_u32(p + J_ARMS + 4);
    *count = fx_u32(p + J_ARMS);
    if (likely(*count - 1u < ARMS_MAX && inside(r, first, *count * ARM))) return first;
    t->wild = 1;
    *count = 0;
    return NULL;
}
INLINE const uint8_t* junction_at(const traffic_t* t, uint32_t key) { return t->road[key >> 16].junction + (key & 0xFFFF) * JUNCTION; }

/* The light of one arm: some light, and wild, when there is none */
static uint8_t* light_of(traffic_t* t, uint32_t road, const uint8_t* arm)
{
    const uint32_t n = fx_u32(arm + A_LIGHT);
    if (likely(n < LIGHTS_MAX && t->road[road].light + n < t->lights)) return light_at(t, t->road[road].light + n);
    t->wild = 1;
    return light_at(t, 0);
}

static void set_light(const traffic_t* t, uint8_t* p, uint32_t state)
{
    if (likely(fx_u32(p + S_STATE) == state)) return;
    fx_put32(p + S_STATE, state);
    fx_put32(p + S_SINCE, (uint32_t)t->time);
    if (state != 1) fx_put32(p + S_CHANGES, fx_u32(p + S_CHANGES) + 1);
}

/* a / b as the PS3 has it, which is one digit too small for some. Only for the clock of the lights: where the quotient should be a whole
 * number it decides whether they change now or a frame later, and the game counts their changes. */
INLINE real clock_part(real a, real b)
{
    const u128 v = spu_splat_u32(fx_bits(b));
    const real per_b = fx_float(spu_fi(v, spu_frest(v))._u32[0]), q = a * per_b;
    const real rest = (real)((double)a - (double)q * (double)b);
    return (real)((double)rest * (double)per_b + (double)q);
}

/* A junction with lights: the arms opposite each other have green together, then yellow; then the others. */
static void run_lights(traffic_t* t, uint32_t key)
{
    uint32_t arms;
    const uint32_t road = key >> 16;
    const uint8_t *const p = junction_at(t, key), *const first = arms_of(t, key, &arms);
    if (!first) return;
    uint8_t* slot[4] = { light_of(t, road, first), NULL, NULL, NULL };
    uint32_t next = 1;
    const real across = half_turn(fx_f32(first + A_DIRECTION) + PI);
    for (uint32_t i = 1; i < arms; i++) {
        const uint8_t* const arm = first + i * ARM;
        uint8_t* const light = light_of(t, road, arm);
        if (0.25f * PI > size_of(half_turn(fx_f32(arm + A_DIRECTION) - across))) slot[2] = light;
        else if (next < 4) { slot[next] = light; next += 2; }
        else t->wild = 1;
    }

    const real green = fx_f32(p + J_GREEN), round = fx_f32(p + J_YELLOW) + green, seconds = (real)t->time * SECONDS;
    const int32_t second = floor_of(t, seconds), length = whole(round), turn = floor_of(t, clock_part(seconds, round)) % 2;     /* whose turn it is */
    if (unlikely(t->wild || length < 0)) { t->wild = 1; return; }
    const real since = (real)(length ? second % length : second);
    const uint32_t shown = since > green ? 1 : 2;
    for (int32_t i = 0; i < 4; i++)
        if (slot[i]) set_light(t, slot[i], (i & 1) == turn ? shown : 0);
}

/* The number of changes of a junction's lights; NONE: it has none */
static int32_t light_changes(traffic_t* t, uint32_t key)
{
    uint32_t arms;
    if (unlikely(key == NOWHERE)) { t->wild = 1; return NONE; }
    if (fx_u32(junction_at(t, key) + J_KIND) != 3) return NONE;
    const uint8_t* const first = arms_of(t, key, &arms);
    return first ? int_at(light_of(t, key >> 16, first) + S_CHANGES) : NONE;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Lanes                                                                                                               */
/* ------------------------------------------------------------------------------------------------------------------ */
/* One of a roadway's lanes, seen from the car that drives there */
typedef struct {
    const uint8_t* at;
    uint32_t road, lane;
    int32_t number, forward, all;
    int32_t last;                               /* its last point */
    const uint8_t *centre, *along, *left, *right, *left_out, *right_out, *left_at, *right_at;
    uint32_t junction;                          /* where it leads to */
    int32_t back;                               /* it leads from the first point to the last one, not the other way */
    real middle, width, full_width;             /* what lies between the directions, one lane, all of the roadway */
    real across;                                /* its middle, 0..1 from the left border to the right one */
    real line;                                  /* how far along it its end is */
} lane_t;

/* The middle of a lane, from the left border */
INLINE real middle_of(const lane_t* l, int32_t number)
{
    const real x = ((real)number + 0.5f) * l->width;
    return l->forward > number ? x : x + l->middle;
}
INLINE real across_of(const lane_t* l, int32_t number) { return middle_of(l, number) / l->full_width; }

/* How far along the lane a place `s` (points.part) is, `across` it */
static real distance_at(const lane_t* l, real s, real across)
{
    const int32_t i = whole(s), last = l->last, a = i < 0 ? 0 : i < last ? i : last, b = i < 0 ? 0 : i < last ? i + 1 : last;
    const real part = s - (real)i;
    const real left0 = fx_f32(l->left_at + a * 4), right0 = fx_f32(l->right_at + a * 4);
    const real left = mul_add(part, fx_f32(l->left_at + b * 4) - left0, left0);
    const real right = mul_add(part, fx_f32(l->right_at + b * 4) - right0, right0);
    return mul_add(across, right - left, left);
}

/* How far along it the end is where its lanes stop (0), or the ones of the other direction (1) */
INLINE real end_of(const lane_t* l, int32_t other, real across)
{
    const uint8_t* const end = l->at + L_END + (l->back != other ? END : 0);
    const real left = fx_f32(end + 4);
    return distance_at(l, mul_add(across, fx_f32(end + 8) - left, left), across);
}

static int find_lane(traffic_t* t, lane_t* l, uint32_t road, uint32_t lane, int32_t number)
{
    const road_t* const r = &t->road[road < t->roads ? road : 0];
    if (unlikely(road >= t->roads || lane >= r->lanes)) goto unknown;
    const uint8_t* const at = r->lane + lane * LANE;
    const uint32_t points = fx_u32(at + L_POINTS);
    if (unlikely(points < 2 || points > LINE_MAX)) goto unknown;
    l->at = at;
    l->road = road;
    l->lane = lane;
    l->number = number;
    l->last = (int32_t)points - 1;
    l->centre = at + 0x10 + fx_u32(at + L_CENTRE);
    l->along = at + fx_u32(at + L_ALONG);
    l->left = at + fx_u32(at + L_LEFT);
    l->right = at + fx_u32(at + L_RIGHT);
    l->left_out = at + fx_u32(at + L_LEFT_OUT);
    l->right_out = at + fx_u32(at + L_RIGHT_OUT);
    l->left_at = at + fx_u32(at + L_LEFT_AT);
    l->right_at = at + fx_u32(at + L_RIGHT_AT);
    if (unlikely(!inside(r, l->centre, points * 16) || !inside(r, l->along, points * 16) || !inside(r, l->left, points * 16) ||
                 !inside(r, l->right, points * 16) || !inside(r, l->left_out, points * 16) || !inside(r, l->right_out, points * 16) ||
                 !inside(r, l->left_at, points * 4) || !inside(r, l->right_at, points * 4))) goto unknown;

    const real margin = fx_f32(at + L_MARGIN);
    l->forward = int_at(at + L_FORWARD);
    l->all = l->forward + int_at(at + L_BACKWARD);
    /* (a car that goes straight on into a road with fewer lanes would get a number beside them. For that the PS3's code reads what lies
     * behind the lane: left to it) */
    if (unlikely(l->all > ACROSS_MAX || number < 0 || number >= l->all)) goto unknown;
    l->back = !(l->forward > number);
    l->width = fx_f32(at + L_WIDTH);
    l->middle = margin + margin;
    l->full_width = mul_add((real)l->all, l->width, l->middle);
    l->across = across_of(l, number);
    const uint32_t junction = fx_u32(at + L_END + (l->back ? END : 0));
    if (unlikely(junction >= r->junctions)) goto unknown;
    l->junction = KEY(road, junction);
    l->line = end_of(l, 0, l->across);
    return 1;
unknown:
    t->wild = 1;
    return 0;
}
/* where = {road, lane, number}, as the cars hold it */
INLINE int find_lane_of(traffic_t* t, lane_t* l, const uint8_t* where) { return find_lane(t, l, fx_u32(where), fx_u32(where + 4), int_at(where + 8)); }

/* The number of the lane beside it that leads the same way, one to the side; NONE: there is none */
INLINE int32_t lane_beside(const lane_t* l, int32_t to)
{
    const int32_t n = l->back ? l->number + to : l->number - to;
    return l->back ? (n >= l->forward && n < l->all ? n : NONE) : (n >= 0 && n < l->forward ? n : NONE);
}

/* What is left to go for a car at the distance `at` */
INLINE real left_to_go(const lane_t* l, real at)
{
    const real d = l->back ? l->line - at : at - l->line;
    return 0.0f > d ? 0.0f : d;
}

/* The points of a lane at some distances along it */
typedef struct {
    const lane_t* l;
    real across, length;
    int32_t known;                              /* distances of the points up to here */
    real at[LINE_MAX];
} ruler_t;

INLINE real point_distance(const lane_t* l, int32_t i, real across)
{
    const real left = fx_f32(l->left_at + i * 4);
    return mul_add(across, fx_f32(l->right_at + i * 4) - left, left);
}
INLINE void start_ruler(ruler_t* r, const lane_t* l, real across)
{
    r->l = l;
    r->across = across;
    r->known = 0;
    r->length = point_distance(l, l->last, across);
}
static vec point_on(ruler_t* ruler, real at)
{
    /* between which points */
    const lane_t* const l = ruler->l;
    const real d = 0.0f > at ? 0.0f : ruler->length > at ? at : ruler->length;
    real before = 0.0f, part = 0.0f;
    int32_t from = 0;
    for (int32_t i = 1; i <= l->last; i++) {
        if (i > ruler->known) {
            ruler->at[i] = point_distance(l, i, ruler->across);
            ruler->known = i;
        }
        const real here = ruler->at[i];
        if (!(d > here) && !(before > d)) {
            from = i - 1;
            part = here > before ? (d - before) / (here - before) : 0.0f;
            break;
        }
        before = here;
    }
    /* there, between the borders */
    const vec r = same(ruler->across), rest = same(1.0f - ruler->across);
    const uint8_t *const left = l->left + from * 16, *const right = l->right + from * 16;
    const vec p0 = fx_mad(fx_vec(left), rest, _mm_mul_ps(fx_vec(right), r));
    const vec p1 = fx_mad(fx_vec(left + 16), rest, _mm_mul_ps(fx_vec(right + 16), r));
    return fx_mad(p0, same(1.0f - part), _mm_mul_ps(p1, same(part)));
}

/* Where on its lane a car is: C_ALONG and C_ACROSS */
static void find_place(traffic_t* t, const lane_t* l, uint8_t* car)
{
    const vec place = fx_vec(car + C_GUIDE);

    /* the closest point of the middle line, then the step before or after it */
    int32_t closest = 0;
    real least = FURTHEST;
    for (int32_t i = 0; i <= l->last; i++) {
        const vec d = _mm_sub_ps(place, fx_vec(l->centre + i * 16));
        const real square = dot2(d, d);
        if (least > square) { least = square; closest = i; }
    }
    int32_t from = closest;
    if (closest == l->last) from = l->last - 1;
    else if (closest) {
        const vec d = _mm_sub_ps(place, fx_vec(l->left + closest * 16));
        if (0.0f > fx_dot3(d, fx_vec(l->along + closest * 16))) from = closest - 1;
    }
    const int32_t a = from * 16, b = a + 16;

    /* its distances from the four lines around that part of the road */
    const vec d0 = _mm_sub_ps(place, fx_vec(l->left + a)), d1 = _mm_sub_ps(place, fx_vec(l->right + b));
    const real start = fx_dot3(d0, fx_vec(l->along + a)), end = fx_dot3(d1, v_minus(fx_vec(l->along + b)));
    const real left = fx_dot3(d0, fx_vec(l->left_out + a)), right = fx_dot3(d1, fx_vec(l->right_out + a));
    const real s = 0.0f > start ? 0.0f : 0.0f > end ? 1.0f : start / (start + end);
    const real across = 0.0f > left ? 0.0f : 0.0f > right ? 1.0f : left / (left + right);
    put_number(t, car + C_ALONG, (real)from + s);
    put_number(t, car + C_ACROSS, across);
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Ways                                                                                                                */
/* ------------------------------------------------------------------------------------------------------------------ */
/* What depends on the steps of a way whose points are there */
static void measure(way_t* w)
{
    const int32_t count = w->count;
    for (int32_t i = count; i < POINTS_MAX + 4 && i < count + 4; i++) {
        w->x[i] = w->x[count - 1];
        w->y[i] = w->y[count - 1];
    }
    const vec one = same(1.0f);
    for (int32_t i = 0; i < count - 1; i += 4) {
        const vec dx = _mm_sub_ps(_mm_loadu_ps(w->x + i + 1), _mm_loadu_ps(w->x + i)), dy = _mm_sub_ps(_mm_loadu_ps(w->y + i + 1), _mm_loadu_ps(w->y + i));
        const vec square = _mm_add_ps(_mm_mul_ps(dx, dx), _mm_mul_ps(dy, dy)), length = _mm_sqrt_ps(square), per = _mm_div_ps(one, length);
        _mm_storeu_ps(w->dx + i, dx);
        _mm_storeu_ps(w->dy + i, dy);
        _mm_storeu_ps(w->length + i, length);
        _mm_storeu_ps(w->per_length + i, per);
        _mm_storeu_ps(w->per_square + i, _mm_andnot_ps(_mm_cmpgt_ps(same(NO_WAY), square), _mm_mul_ps(per, per)));
        _mm_storeu_ps(w->to_unit + i, _mm_and_ps(per, _mm_cmpgt_ps(square, same(NO_LENGTH))));
    }
}

/* As the cars hold them. 0 (and wild): there is none */
static int read_way(traffic_t* t, way_t* w, const uint8_t* p)
{
    const int32_t count = int_at(p);
    if (unlikely(count < 2 || count > POINTS_MAX)) { t->wild = 1; return 0; }
    w->count = count;
    for (int32_t i = 0; i < count; i++) {
        w->x[i] = fx_f32(p + 4 + i * 8);
        w->y[i] = fx_f32(p + 8 + i * 8);
    }
    measure(w);
    return 1;
}

/* The step that a place is on, and where on it */
INLINE int32_t step_at(traffic_t* t, const way_t* w, real s, real* part)
{
    int32_t i = floor_of(t, s);
    *part = s - (real)i;
    if (i == w->count - 1) { i--; *part = 1.0f; }
    if (unlikely(i < 0 || i > w->count - 2)) { t->wild = 1; i = 0; }
    return i;
}

/* The place `far` ahead of the place `s` */
INLINE real go_along(traffic_t* t, const way_t* w, real s, real far)
{
    if (far == 0.0f) return s;
    const int32_t last = w->count - 1;
    int32_t i = floor_of(t, s);
    if (unlikely(i < 0 || 0.0f > far)) { t->wild = 1; return 0.0f; }
    real part = s - (real)i;
    for (; i < last; i++) {
        const real there = mul_add(w->per_length[i], far, part);
        if (1.0f > there) return there + (real)i;
        far = far - (1.0f - part) * w->length[i];
        part = 0.0f;
    }
    return (real)last;
}
/* The same backward, for far < 0. The game does not take off what lies behind it already but adds it: beyond the step that it begins on
 * it gets too far back. It decides by that how long a car waits for another one on a crossing: kept. */
COLD real go_back(traffic_t* t, const way_t* w, real s, real far)
{
    real part;
    for (int32_t i = step_at(t, w, s, &part); i >= 0; i--) {
        const real there = mul_add(w->per_length[i], far, part);
        if (!(0.0f > there)) return there + (real)i;
        far = far - part * w->length[i];
        part = 1.0f;
    }
    return 0.0f;
}

/* The way from one place to another; 0 when both are on the same step, as the game has it */
static real length_between(traffic_t* t, const way_t* w, real a, real b)
{
    int32_t from = floor_of(t, a), to = floor_of(t, b);
    if (from == to || t->wild) return 0.0f;
    real part = a - (real)from, last_part = b - (real)to, sum = 0.0f;
    if (from > to) {
        const int32_t n = from; from = to; to = n;
        const real p = part; part = last_part; last_part = p;
    }
    if (to == w->count - 1) { to--; last_part = 1.0f; }
    if (from < 0 || to > w->count - 2) { t->wild = 1; return 0.0f; }
    for (int32_t i = from; i <= to; i++) sum = mul_add(w->length[i], i == from ? 1.0f - part : i == to ? last_part : 1.0f, sum);
    return sum;
}

INLINE vec point_at(traffic_t* t, const way_t* w, real s)
{
    real part;
    const int32_t i = step_at(t, w, s, &part);
    return in_plane(mul_add(part, w->dx[i], w->x[i]), mul_add(part, w->dy[i], w->y[i]));
}
INLINE vec direction_at(traffic_t* t, const way_t* w, real s)
{
    real part;
    const int32_t i = step_at(t, w, s, &part);
    const real k = w->to_unit[i];
    return k == 0.0f ? in_plane(1.0f, 0.0f) : in_plane(w->dx[i] * k, w->dy[i] * k);
}

/* The place of the way that is closest to a point; the step it is on, and how far on it */
static real closest_place(const way_t* w, vec point, int32_t* step, real* on_step)
{
    const vec x = EACH(point, 0), y = EACH(point, 1), one = same(1.0f), zero = _mm_setzero_ps();
    real least = FURTHEST, part = 0.0f;
    int32_t at = 0;
    for (int32_t i = 0; i < w->count - 1; i += 4) {
        const vec dx = _mm_loadu_ps(w->dx + i), dy = _mm_loadu_ps(w->dy + i), ax = _mm_loadu_ps(w->x + i), ay = _mm_loadu_ps(w->y + i);
        const vec along = _mm_add_ps(_mm_mul_ps(_mm_sub_ps(x, ax), dx), _mm_mul_ps(_mm_sub_ps(y, ay), dy));
        const vec p = _mm_max_ps(_mm_min_ps(_mm_mul_ps(_mm_loadu_ps(w->per_square + i), along), one), zero);
        const vec ex = _mm_sub_ps(x, fx_mad(dx, p, ax)), ey = _mm_sub_ps(y, fx_mad(dy, p, ay));
        real parts[4], far[4];
        _mm_storeu_ps(parts, p);
        _mm_storeu_ps(far, _mm_sqrt_ps(_mm_add_ps(_mm_mul_ps(ex, ex), _mm_mul_ps(ey, ey))));     /* (the root makes a corner's two steps equal) */
        for (int32_t n = 0; n < 4 && i + n < w->count - 1; n++)
            if (least > far[n]) { least = far[n]; part = parts[n]; at = i + n; }
    }
    *step = at;
    *on_step = part;
    return (real)at + part;
}

/* Where the lines through p0, p1 and through q0, q1 cut on the ground, as parts of the way from the first point to the second one.
 * 0: they run beside each other, the parts stay what they are. */
static int lines_cut(vec p0, vec p1, vec q0, vec q1, real part[2])
{
    const vec dp = _mm_sub_ps(p1, p0), dq = _mm_sub_ps(q1, q0);
    const vec np = in_plane(get_y(dp), -get_x(dp)), nq = in_plane(get_y(dq), -get_x(dq));
    const real q_side0 = dot2(_mm_sub_ps(q0, p0), np), q_side1 = dot2(_mm_sub_ps(q1, p0), np), q_all = q_side0 - q_side1;
    const real p_side0 = dot2(_mm_sub_ps(p0, q0), nq), p_side1 = dot2(_mm_sub_ps(p1, q0), nq);
    if (NO_WAY > size_of(q_all)) return 0;
    part[0] = p_side0 / (p_side0 - p_side1);
    part[1] = q_side0 / q_all;
    return 1;
}

/* Where two ways cut: the first step of a that is cut, there the last one of b. As the lines above, four steps of b at a time. */
static int ways_cut(const way_t* a, const way_t* b, real* on_a, real* on_b)
{
    const vec zero = _mm_setzero_ps(), one = same(1.0f);
    for (int32_t i = 0; i < a->count - 1; i++) {
        const vec x0 = same(a->x[i]), y0 = same(a->y[i]), dx = same(a->dx[i]), dy = same(a->dy[i]);
        for (int32_t k = (b->count - 2) & ~3; k >= 0; k -= 4) {
            const vec ex = _mm_loadu_ps(b->dx + k), ey = _mm_loadu_ps(b->dy + k);
            const vec fx = _mm_sub_ps(_mm_loadu_ps(b->x + k), x0), fy = _mm_sub_ps(_mm_loadu_ps(b->y + k), y0);      /* from a's point to b's */
            const vec all = _mm_sub_ps(_mm_mul_ps(ey, dx), _mm_mul_ps(ex, dy));
            const vec of_b = _mm_div_ps(_mm_sub_ps(_mm_mul_ps(fx, dy), _mm_mul_ps(fy, dx)), all);
            const vec of_a = _mm_div_ps(_mm_sub_ps(_mm_mul_ps(fx, ey), _mm_mul_ps(fy, ex)), all);
            const vec outside = _mm_or_ps(_mm_or_ps(_mm_cmplt_ps(of_a, zero), _mm_cmpgt_ps(of_a, one)), _mm_or_ps(_mm_cmplt_ps(of_b, zero), _mm_cmpgt_ps(of_b, one)));
            const uint32_t cut = (uint32_t)_mm_movemask_ps(_mm_andnot_ps(outside, _mm_cmpge_ps(v_size(all), same(NO_WAY)))) &
                                 (b->count - 1 - k < 4 ? (1u << (b->count - 1 - k)) - 1 : 0xFu);
            if (!cut) continue;
            const int32_t n = 31 - __builtin_clz(cut);
            real parts_a[4], parts_b[4];
            _mm_storeu_ps(parts_a, of_a);
            _mm_storeu_ps(parts_b, of_b);
            *on_a = parts_a[n] + (real)i;
            *on_b = parts_b[n] + (real)(k + n);
            return 1;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Where to go next                                                                                                    */
/* ------------------------------------------------------------------------------------------------------------------ */
/* The arm of a junction on which a lane ends; NULL (and wild): none */
static const uint8_t* arm_of(traffic_t* t, const uint8_t* arms, uint32_t count, uint32_t lane)
{
    for (uint32_t i = 0; i < count; i++)
        if (fx_u32(arms + i * ARM + A_LANE) == lane) return arms + i * ARM;
    t->wild = 1;
    return NULL;
}

/* The lane on which one gets on when turning at the end of this one: 2 straight on, 1 and 4 to the sides. 0: there is none.
 * to = {road, lane, number}; NULL: not asked for. */
static int find_exit(traffic_t* t, const lane_t* l, int32_t turn, int32_t* to)
{
    uint32_t arms;
    const uint32_t key = l->junction, road = key >> 16;
    const int32_t outer = l->back ? l->all - 1 - l->number : l->number;     /* how many are left of it in its direction */
    if (to) to[0] = to[1] = to[2] = NONE;
    if (fx_u32(junction_at(t, key) + J_KIND) == 4) {                /* a road goes on as another one */
        if (turn != 2) return 0;
        for (uint32_t i = 0; i < t->links * 2; i++) {
            const uint8_t* const half = t->link + (i >> 1) * LINK + (i & 1) * 12;
            if (fx_u32(half) != road || fx_u32(half + 4) != (key & 0xFFFF) || fx_u32(half + 8) != l->lane) continue;
            const uint8_t* const other = t->link + (i >> 1) * LINK + (~i & 1) * 12;
            const uint32_t next = fx_u32(other), junction = fx_u32(other + 4), lane = fx_u32(other + 8);
            if (unlikely(next >= t->roads || junction >= t->road[next].junctions || lane >= t->road[next].lanes)) { t->wild = 1; return 0; }
            const uint8_t* const at = t->road[next].lane + lane * LANE;
            if (!at[L_OPEN]) return 0;
            if (!to) return 1;
            const uint8_t* const first = arms_of(t, KEY(next, junction), &arms);
            const uint8_t* const arm = first ? arm_of(t, first, arms, lane) : NULL;
            if (!arm) return 0;
            to[0] = (int32_t)next;
            to[1] = (int32_t)lane;
            to[2] = arm[A_END] == 0 ? int_at(at + L_FORWARD) + int_at(at + L_BACKWARD) - 1 - outer : outer;
            return 1;
        }
        return 0;
    }

    const uint8_t* const first = arms_of(t, key, &arms);
    const uint8_t* const mine = first ? arm_of(t, first, arms, l->lane) : NULL;
    if (!mine) return 0;
    /* the arms are sorted around the junction */
    const uint32_t me = (uint32_t)(mine - first) / ARM;
    const real direction = fx_f32(mine + A_DIRECTION);
    const uint8_t* may[2] = { NULL, NULL };
    for (uint32_t i = 0; i < 2; i++) {
        if (turn == 4 && i) break;
        const uint32_t n = turn == 4 ? (me + arms - 1) % arms : (me + 1 + i) % arms;
        if (n == me) break;
        const uint8_t* const arm = first + n * ARM;
        const real angle = size_of(half_turn(fx_f32(arm + A_DIRECTION) - direction));
        if (turn == 2) {
            if (3.769911f > angle && angle > 2.5132737f) { may[0] = arm; break; }
        } else if (turn == 1) {
            if (angle > 0.94247764f && 2.5132737f > angle) may[i] = arm;
        } else if (!(angle > 2.5132737f)) may[0] = arm;
    }
    for (uint32_t i = 0; i < 2; i++) {
        if (!may[i]) continue;
        const uint32_t lane = fx_u32(may[i] + A_LANE), there = may[i][A_END] ^ 1u;     /* the lanes that lead away from here */
        if (unlikely(lane >= t->road[road].lanes || there > 1)) { t->wild = 1; return 0; }
        const uint8_t* const at = t->road[road].lane + lane * LANE;
        const int32_t forward = int_at(at + L_FORWARD), all = forward + int_at(at + L_BACKWARD);
        if (!at[L_OPEN] || !fx_u32(at + L_FORWARD + there * 4)) continue;
        if (!to) return 1;
        to[0] = (int32_t)road;
        to[1] = (int32_t)lane;
        if (turn == 1) {                                            /* the innermost gets on the innermost one, */
            const int32_t inner = l->back ? l->number - l->forward : l->forward - 1 - l->number;
            to[2] = there ? forward + inner : forward - 1 - inner;
        } else to[2] = there ? all - 1 - outer : outer;             /* the outermost on the outermost */
        return 1;
    }
    return 0;
}

/* C_TURN and C_NEXT for a turn; 0: none */
static void set_turn(traffic_t* t, uint8_t* car, const lane_t* l, int32_t turn)
{
    int32_t to[3] = { NONE, NONE, NONE };
    if (!turn || find_exit(t, l, turn, to)) fx_put32(car + C_TURN, (uint32_t)turn);
    for (uint32_t i = 0; i < 3; i++) fx_put32(car + C_NEXT + i * 4, (uint32_t)to[i]);
}
/* The lane beside it to which it would like to change: to the side of the turn 1 or 4 */
static void set_side(uint8_t* car, const lane_t* l, int32_t side)
{
    const int32_t n = side == 1 ? lane_beside(l, -1) : side == 4 ? lane_beside(l, 1) : NONE;
    fx_put32(car + C_NEW_LANE, (uint32_t)n);
    fx_put32(car + C_SIDE, n > NONE ? (uint32_t)side : 0);
}

/* What a car does at the end of its lane, and how fast it drives until then */
static void choose_road(traffic_t* t, uint8_t* car, const lane_t* l)
{
    const uint32_t driver = fx_u32(car + C_DRIVER);
    if (!fx_u32(car + C_WANTED)) {
        if (driver == 0) {                                          /* anywhere */
            const real chance = random_part(t);
            fx_put32(car + C_WANTED, 0.32999998f > chance ? 1 : 0.66999996f > chance ? 4 : 2);
        } else if (driver == 4) fx_put32(car + C_WANTED, 4);
    }
    const real pace = fx_f32(car + C_PACE), speed = fx_f32(l->at + L_SPEED);
    if (driver < 4) put_number(t, car + C_CRUISE, driver == 1 ? speed * (pace * 1.5f) : pace * speed);
    else if (driver == 4) {                                         /* one who dawdles, most of all in the outermost lane */
        const int slow = lane_beside(l, 1) == NONE && left_to_go(l, distance_at(l, fx_f32(car + C_ALONG), l->across)) > 1000.0f;
        put_number(t, car + C_CRUISE, speed * (pace * (slow ? 0.19999999f : 0.59999996f)));
    }

    /* where can it go from this lane? To the sides only from the outer ones */
    int32_t ways = find_exit(t, l, 2, NULL) ? 2 : 0;
    if (lane_beside(l, -1) == NONE && find_exit(t, l, 1, NULL)) ways |= 1;
    if (lane_beside(l, 1) == NONE && find_exit(t, l, 4, NULL)) ways |= 4;
    const int32_t wanted = int_at(car + C_WANTED);
    int32_t turn = 0, side = 0;
    if (!ways) fx_put32(car + C_WANTED, 0);
    else if (ways & wanted) { turn = wanted; side = wanted == 1 || wanted == 4 ? wanted : 0; }
    else if (wanted == 2) { turn = ways & 1 ? 1 : 4; side = ways & 1 ? 4 : 1; }
    else if (wanted == 4) { turn = ways & 2 ? 2 : 1; side = 4; }
    else if (wanted == 1) { turn = ways & 2 ? 2 : 4; side = 1; }
    else return;
    set_turn(t, car, l, turn);
    set_side(car, l, side);
}

/* C_ROUTE: from its nose at the line to where its tail is off the crossing. Straight, or on a circle that touches both lanes. */
static void make_route(traffic_t* t, uint8_t* car, const lane_t* l)
{
    uint8_t* const route = car + C_ROUTE;
    fx_put32(route, 0);
    if (int_at(car + C_NEXT) == NONE) return;
    lane_t next;
    if (!find_lane_of(t, &next, car + C_NEXT)) return;
    const real nose = fx_f32(car + C_NOSE), half = fx_f32(car + C_HALF), tail = (half + half) - nose, start = end_of(&next, 1, next.across);
    ruler_t ruler;
    start_ruler(&ruler, l, l->across);
    const vec p0 = point_on(&ruler, l->back ? l->line - nose : l->line + nose);
    start_ruler(&ruler, &next, next.across);
    const vec p1 = point_on(&ruler, next.back ? start + tail : start - tail);
    const vec out = l->back ? fx_vec(l->along + l->last * 16) : v_minus(fx_vec(l->along));
    const vec in = next.back ? fx_vec(next.along) : v_minus(fx_vec(next.along + next.last * 16));

    uint32_t count = 1;
    real part[2];
    put_number(t, route + 4, get_x(p0));
    put_number(t, route + 8, get_y(p0));
    const vec ahead = _mm_add_ps(p0, out);
    if (0.9f > fx_dot3(out, in) && lines_cut(p0, ahead, p1, _mm_add_ps(p1, in), part)) {
        /* (each cut is far away in units of the two points that make the line: it is taken from these points as they are, cut off at
         * the size of the town, not from the directions) */
        const vec corner = fx_mad(_mm_sub_ps(ahead, p0), same(part[0]), p0), half_one = same(0.5f);
        const vec d = fx_xyz(_mm_sub_ps(p1, p0)), e = fx_xyz(_mm_sub_ps(p1, corner));
        const vec to_p1 = _mm_div_ps(d, same(fx_root(fx_dot3(d, d)))), from_corner = _mm_div_ps(e, same(fx_root(fx_dot3(e, e))));
        /* its middle is where the lines that halve the angles at p0 and at the corner cut */
        const vec bend = fx_mad(_mm_add_ps(fx_xyz(out), to_p1), half_one, p0), other = fx_mad(_mm_sub_ps(from_corner, fx_xyz(out)), half_one, corner);
        lines_cut(p0, bend, corner, other, part);
        const vec middle = fx_mad(_mm_sub_ps(bend, p0), same(part[0]), p0);
        vec from = in_plane(-get_y(out), get_x(out)), to = in_plane(-get_y(in), get_x(in));
        from = _mm_div_ps(from, same(fx_root(fx_dot3(from, from))));
        to = _mm_div_ps(to, same(fx_root(fx_dot3(to, to))));
        if (!(0.0f > fx_dot3(from, in))) { from = v_minus(from); to = v_minus(to); }
        const vec beside = _mm_add_ps(middle, from);
        lines_cut(middle, beside, p0, corner, part);
        const vec r = _mm_sub_ps(fx_mad(_mm_sub_ps(beside, middle), same(part[0]), middle), middle);
        const real radius = fx_root(fx_dot3(r, r));
        for (uint32_t i = 0; i < 14; i++, count++) {
            const real share = (real)(int32_t)i * 0.076923072f;     /* 1 / 13 */
            const vec v = fx_mad(from, same(1.0f - share), _mm_mul_ps(to, same(share)));
            const vec p = fx_mad(_mm_div_ps(v, same(fx_root(fx_dot3(v, v)))), same(radius), middle);
            put_number(t, route + 4 + count * 8, get_x(p));
            put_number(t, route + 8 + count * 8, get_y(p));
        }
    }
    put_number(t, route + 4 + count * 8, get_x(p1));
    put_number(t, route + 8 + count * 8, get_y(p1));
    fx_put32(route, count + 1);
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Who may go into a junction                                                                                          */
/* ------------------------------------------------------------------------------------------------------------------ */
/* The roadway of a {road, lane, number}; NULL: there is none */
INLINE const uint8_t* roadway_of(const traffic_t* t, const uint8_t* where)
{
    const uint32_t road = fx_u32(where), lane = fx_u32(where + 4);
    return likely(road < t->roads && lane < t->road[road].lanes) ? t->road[road].lane + lane * LANE : NULL;
}

/* The junction that a car goes to, or that it is on; NOWHERE: it is on no lane */
static uint32_t junction_of(const traffic_t* t, const uint8_t* car)
{
    const uint8_t* const where = car + (fx_u32(car + C_STATE) == 4 ? C_FROM : C_HERE);
    const uint8_t* const at = roadway_of(t, where);
    if (unlikely(!at)) return NOWHERE;
    const uint32_t road = fx_u32(where), junction = fx_u32(at + (int_at(at + L_FORWARD) > int_at(where + 8) ? L_END : L_END + END));
    return junction < t->road[road].junctions ? KEY(road, junction) : NOWHERE;
}

/* Nobody is left on it from before its light changed */
static int is_clear(traffic_t* t, uint32_t junction)
{
    const int32_t changes = light_changes(t, junction);
    for (uint32_t i = 0; i < t->cars; i++) {
        const uint8_t* const p = car_at(t, i);
        if (fx_u32(p + C_STATE) == 4 && changes > int_at(p + C_LIGHT_SEEN) && junction_of(t, p) == junction) return 0;
    }
    return 1;
}

/* May a car go, that has `left` to go to the junction at the end of its lane? */
static int may_go(traffic_t* t, uint32_t junction, const uint8_t* car, real left)
{
    const uint8_t* const j = junction_at(t, junction);
    const uint32_t kind = fx_u32(j + J_KIND);
    if (kind == 1 || kind == 4) return 1;
    if (kind == 2) {                                                /* nobody came before it */
        const int32_t arrived = int_at(car + C_ARRIVED);
        if (arrived == NEVER) return 0;
        for (uint32_t i = 0; i < t->cars; i++) {
            const uint8_t* const p = car_at(t, i);
            const int32_t other = int_at(p + C_ARRIVED);
            if (p != car && other != NEVER && arrived > other && junction_of(t, p) == junction) return 0;
        }
        return 1;
    }
    if (kind != 3) return 0;

    uint32_t arms;
    const uint8_t* const first = arms_of(t, junction, &arms);
    const uint8_t* const arm = first ? arm_of(t, first, arms, fx_u32(car + C_HERE + 4)) : NULL;
    if (!arm) return 0;
    const uint8_t* const light = light_of(t, junction >> 16, arm);
    const uint32_t state = fx_u32(light + S_STATE);
    if (state == 1) {                                               /* yellow: it gets there in time */
        const real speed = (fx_f32(car + C_SPEED) + fx_f32(car + C_TARGET)) * 0.5f;
        if (!(speed > 0.0f)) return 0;
        const int32_t yellow = whole(mul_add(fx_f32(j + J_YELLOW), 1440.0f, 0.5f));
        const real rest = (real)(int32_t)((uint32_t)yellow + fx_u32(light + S_SINCE) - (uint32_t)t->time) * SECONDS;
        if (!(rest > left / speed + fx_f32(car + C_CAUTION))) return 0;
    } else if (state != 2) return 0;
    return is_clear(t, junction);
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Step 2: a car finds its way                                                                                         */
/* ------------------------------------------------------------------------------------------------------------------ */
/* x, y, z of a point through a matrix */
INLINE vec through(const vec* m, vec p) { return fx_mad(m[2], EACH(p, 2), fx_mad(m[1], EACH(p, 1), _mm_mul_ps(m[0], EACH(p, 0)))); }
INLINE void read_matrix(vec* m, const uint8_t* p) { for (uint32_t i = 0; i < 4; i++) m[i] = fx_vec(p + i * 16); }

/* C_WAY: the point that is guided along the road, then up to five points at 0.2 .. 1 of the distance that the car needs to stop. On a
 * lane they stay as far from the borders as the car is, when changing lanes they go over to the new one, and behind the lane's end
 * they go on into the chosen route (`route` is read then; its count is 0 before). */
static void lay_way(traffic_t* t, uint8_t* p, uint32_t state, const lane_t* l, way_t* route)
{
    uint8_t* const way = p + C_WAY;
    const real half = fx_f32(p + C_HALF), least = half + half, reach0 = fx_f32(p + C_SPEED) * fx_f32(p + C_BRAKE_TIME);
    const real reach = reach0 > least ? reach0 : least, at = fx_f32(p + C_AT);
    vec last = only_xy(fx_vec(p + C_GUIDE));
    memcpy(way + 4, p + C_GUIDE, 8);
    uint32_t count = 1;

    ruler_t ruler;
    real here = 0.0f, left = 0.0f, nose = 0.0f, from = 0.0f, to = 0.0f;
    if (state != 4) {
        const real along = fx_f32(p + C_ALONG);
        here = distance_at(l, along, l->across);
        left = left_to_go(l, here);
        nose = fx_f32(p + C_NOSE);
        if (state == 5) {
            here = distance_at(l, along, fx_f32(p + C_ACROSS));
            from = middle_of(l, int_at(p + C_OLD_LANE));
            to = middle_of(l, l->number);
        } else start_ruler(&ruler, l, l->across);
    }
    for (int32_t i = 1; i <= AHEAD; i++) {
        const real share = (real)i * 0.19999999f, far = reach * share;
        vec point;
        if (state != 4 && (left > far || !fx_u32(p + C_ROUTE))) {
            if (state == 5) start_ruler(&ruler, l, mul_add(share, to - from, from) / l->full_width);
            point = point_on(&ruler, l->back ? far + here : here - far);
        } else {
            if (!route->count && !read_way(t, route, p + C_ROUTE)) return;
            point = point_at(t, route, state != 4 ? go_along(t, route, 0.0f, (far - left) + nose) : go_along(t, route, at, far));
        }
        const vec d = _mm_sub_ps(last, point);
        if (1e-8f > fx_dot3(d, d)) break;
        last = only_xy(point);
        put_number(t, way + 4 + count * 8, get_x(last));
        put_number(t, way + 8 + count * 8, get_y(last));
        count++;
    }
    if (unlikely(count == 1)) {                                     /* no way at all: straight on */
        last = _mm_add_ps(last, fx_vec(p + C_MATRIX));
        put_number(t, way + 12, get_x(last));
        put_number(t, way + 16, get_y(last));
        count = 2;
    }
    fx_put32(way, count);
}

/* C_FEELERS: the right and left front corners moved out to the sides, and between them two points beside the way */
static void lay_feelers(traffic_t* t, uint8_t* p, const way_t* way)
{
    vec m[4], inverse_m[4], feeler[4];
    read_matrix(m, p + C_MATRIX);
    read_matrix(inverse_m, p + C_INVERSE);
    const vec middle = fx_vec(p + C_MIDDLE), half = fx_vec(p + C_HALF), out = only_xy(half), side = _mm_setr_ps(0.0f, -0.0f, 0.0f, 0.0f);
    const vec one_corner = _mm_add_ps(through(m, _mm_add_ps(middle, _mm_xor_ps(out, side))), m[3]);
    const vec other_corner = _mm_add_ps(through(m, _mm_add_ps(middle, out)), m[3]);
    feeler[0] = fx_mad(m[1], same(-45.0f), other_corner);
    feeler[3] = fx_mad(m[1], same(45.0f), one_corner);

    int32_t step;
    real part;
    const real s = go_along(t, way, closest_place(way, fx_vec(p + C_FRONT), &step, &part), get_x(half) * 0.75f);
    const vec at = point_at(t, way, s), to = direction_at(t, way, s), across = _mm_sub_ps(feeler[3], feeler[0]);
    const real w = (fx_root(fx_dot3(across, across)) * 0.7f) * 0.5f, k = w / fx_root(dot2(to, to));
    const real nx = -get_y(to) * k, ny = get_x(to) * k;
    feeler[1] = _mm_setr_ps(get_x(at) + nx, get_y(at) + ny, get_z(feeler[0]), 1.0f);
    feeler[2] = _mm_setr_ps(get_x(at) - nx, get_y(at) - ny, get_z(feeler[3]), 1.0f);
    for (uint32_t i = 0; i < 4; i++) put_numbers(t, p + C_FEELERS + i * 16, _mm_add_ps(through(inverse_m, feeler[i]), inverse_m[3]));
}

/* C_STEERING: toward the point 500 ahead on its way */
static void steer(traffic_t* t, uint8_t* p, const way_t* way, real at)
{
    vec m[4];
    read_matrix(m, p + C_INVERSE);
    const vec to = point_at(t, way, go_along(t, way, at, 500.0f));
    const vec there = _mm_add_ps(fx_mad(m[1], EACH(to, 1), _mm_mul_ps(m[0], EACH(to, 0))), m[3]);
    const real angle = angle_of(get_y(there), get_x(there)), most = fx_f32(p + C_MAX_STEERING), least = -most;
    put_number(t, p + C_STEERING, angle > most ? most : least > angle ? least : angle);
}

/* Is a car's box farther than `radius` from a point? */
static int box_is_far(const uint8_t* car, vec point, real radius)
{
    vec m[4];
    read_matrix(m, car + C_INVERSE);
    const vec at = _mm_sub_ps(_mm_add_ps(through(m, point), m[3]), fx_vec(car + C_MIDDLE));
    const vec over = _mm_max_ps(_mm_sub_ps(v_size(at), fx_vec(car + C_HALF)), _mm_setzero_ps());
    return dot2(over, over) > radius * radius;
}
/* Is a car's box all on the side of the line through a point to which `normal` shows? */
static int box_is_behind(const uint8_t* car, vec point, vec normal)
{
    vec m[4];
    read_matrix(m, car + C_MATRIX);
    const vec half = fx_vec(car + C_HALF);
    const real reach = size_of(fx_dot3(normal, m[0]) * get_x(half)) + size_of(fx_dot3(normal, m[1]) * get_y(half));
    const real far = fx_dot3(normal, _mm_add_ps(through(m, fx_vec(car + C_MIDDLE)), m[3])) - fx_dot3(point, normal);
    return far > 0.0f && far > reach;
}

/* May a car change to the lane beside? Nobody stands on it from a second behind the car to a second before it, or gets there within
 * a second. */
COLD int is_free(traffic_t* t, const uint8_t* car, const lane_t* l)
{
    const real across = across_of(l, int_at(car + C_NEW_LANE)), here = distance_at(l, fx_f32(car + C_ALONG), across), second = fx_f32(l->at + L_SPEED);
    ruler_t ruler;
    way_t way;
    start_ruler(&ruler, l, across);
    real from = l->back ? here - second : here + second, to = l->back ? here + second : here - second;
    from = 0.0f > from ? 0.0f : ruler.length > from ? from : ruler.length;
    to = 0.0f > to ? 0.0f : ruler.length > to ? to : ruler.length;
    vec low = same(FURTHEST), high = same(-FURTHEST);
    way.count = 6;
    for (int32_t i = 0; i < 6; i++) {
        const vec p = only_xy(point_on(&ruler, mul_add(to - from, (real)i * 0.19999999f, from)));
        low = _mm_min_ps(low, p);
        high = _mm_max_ps(high, p);
        way.x[i] = get_x(p);
        way.y[i] = get_y(p);
    }
    measure(&way);
    const vec middle = _mm_mul_ps(_mm_add_ps(low, high), same(0.5f));
    real square = 0.0f;
    for (int32_t i = 0; i < 6; i++) {
        const vec d = _mm_sub_ps(in_plane(way.x[i], way.y[i]), middle);
        const real far = dot2(d, d);
        square = square > far ? square : far;
    }
    const real nose = fx_f32(car + C_NOSE), radius = fx_f32(car + C_RADIUS), all = (fx_root(square) + (radius + radius)) - nose;
    int32_t step;
    real part;
    const real mine = closest_place(&way, fx_vec(car + C_GUIDE), &step, &part);

    for (uint32_t i = 0; i < t->cars; i++) {
        const uint8_t* const p = car_at(t, i);
        if (p == car || int_at(p + C_STATE) == NONE) continue;
        const vec place = fx_vec(p + C_PLACE), d = _mm_sub_ps(middle, place);
        const real reach = all + fx_f32(p + C_RADIUS);
        if (dot2(d, d) > reach * reach) continue;

        const real its = closest_place(&way, place, &step, &part);
        const vec at = in_plane(mul_add(part, way.dx[step], way.x[step]), mul_add(part, way.dy[step], way.y[step]));
        if (box_is_far(p, at, radius)) continue;
        vec along = in_plane(way.dx[step] * way.to_unit[step], way.dy[step] * way.to_unit[step]);
        const int32_t next = floor_of(t, its) + 1;
        if (next < way.count) along = _mm_mul_ps(_mm_add_ps(direction_at(t, &way, (real)next), along), same(0.5f));
        vec side = in_plane(-get_y(along), get_x(along));
        if (0.0f > fx_dot3(side, _mm_sub_ps(place, at))) side = v_minus(side);
        const vec half = fx_vec(car + C_HALF);
        if (box_is_behind(p, fx_mad(side, EACH(half, 1), at), side)) continue;

        const real room = nose + fx_f32(p + C_HALF), gap = length_between(t, &way, mine, its) - fx_f32(p + C_MIDDLE);
        if (room > size_of(gap)) return 0;
        const real faster = fx_dot3(along, fx_vec(p + C_VELOCITY)) - fx_f32(car + C_SPEED);
        if (!(size_of(faster) > 50.0f)) continue;
        const real meet = gap / faster;
        if (meet > 0.0f && 1.0f > meet - room / size_of(faster)) return 0;
    }
    return 1;
}

/* A car goes over into another state */
static void change_state(traffic_t* t, uint8_t* p, uint32_t state)
{
    const uint32_t before = fx_u32(p + C_STATE);
    lane_t lane;
    if (before == state) return;
    if (before == 4) {
        fx_put32(p + C_WANTED, 0);
        fx_put32(p + C_LIGHT_SEEN, (uint32_t)NONE);
        fx_put32(p + C_SIGNAL, 0);
    } else if (before == 5) fx_put32(p + C_SIGNAL, 0);
    else if (before == 3 && state != 4) fx_put32(p + C_ARRIVED, (uint32_t)NEVER);
    fx_put32(p + C_AT, 0);
    fx_put32(p + C_STATE, state);
    fx_put32(p + C_SINCE, (uint32_t)t->time);

    if (state == 4) {                                               /* over the junction to the lane chosen */
        memcpy(p + C_FROM, p + C_HERE, 12);
        memcpy(p + C_HERE, p + C_NEXT, 12);
        memset(p + C_NEXT, 0xFF, 12);
        if (!find_lane_of(t, &lane, p + C_HERE)) return;
        find_place(t, &lane, p);
        fx_put32(p + C_LIGHT_SEEN, (uint32_t)light_changes(t, junction_of(t, p)));
    } else if (state == 5) {                                        /* to the lane beside */
        way_t route;
        route.count = 0;
        memcpy(p + C_OLD_LANE, p + C_HERE + 8, 4);
        memcpy(p + C_HERE + 8, p + C_NEW_LANE, 4);
        if (!find_lane_of(t, &lane, p + C_HERE)) return;
        find_place(t, &lane, p);
        lay_way(t, p, state, &lane, &route);
        make_route(t, p, &lane);
        memcpy(p + C_SIGNAL, p + C_SIDE, 4);
    } else if (state == 3) {
        if (!find_lane_of(t, &lane, p + C_HERE)) return;
        choose_road(t, p, &lane);
        make_route(t, p, &lane);
        fx_put32(p + C_ARRIVED, (uint32_t)NEVER);
        fx_put32(p + C_LOOKED, (uint32_t)t->time);
    }
}

/* All of step 2 for one car */
static void find_way(traffic_t* t, car_t* car)
{
    uint8_t* const p = car->p;
    p[C_FLAGS] &= 0x3F;

    way_t* const way = &car->way;
    lane_t lane;
    uint32_t state = fx_u32(p + C_STATE);
    for (uint32_t turns = 0;; turns++) {                            /* until it stays in its state */
        if (unlikely(state < 2 || state > 5 || turns == 8 || t->wild)) { t->wild = 1; return; }
        const uint32_t before = state;
        if (state != 4 && !find_lane_of(t, &lane, p + C_HERE)) return;
        if (state == 4) {
            if (!read_way(t, way, p + C_ROUTE)) return;
            if (!((real)(way->count - 1) > go_along(t, way, fx_f32(p + C_AT), 30.0f))) change_state(t, p, 3);       /* over the crossing */
        } else if (state == 2) {                                    /* a new car */
            find_place(t, &lane, p);
            change_state(t, p, 3);
        } else {
            const real left = left_to_go(&lane, distance_at(&lane, fx_f32(p + C_ALONG), lane.across));
            if (state == 5) {                                       /* it is in the middle of the new lane, or at its end */
                const real across = fx_f32(p + C_ACROSS), middle = middle_of(&lane, lane.number), near = lane.width * 0.049999997f;
                if ((!((middle - near) / lane.full_width > across) && !(across > (middle + near) / lane.full_width)) || fx_f32(p + C_HALF) > left)
                    change_state(t, p, 3);
            } else {
                if (3000.0f > left) memcpy(p + C_SIGNAL, p + C_TURN, 4);
                if (int_at(p + C_ARRIVED) == NEVER && fx_f32(p + C_NOSE) + 15.0f > left) fx_put32(p + C_ARRIVED, (uint32_t)t->time);
                if (int_at(p + C_ARRIVED) != NEVER && int_at(p + C_NEXT) != NONE && may_go(t, lane.junction, p, left)) change_state(t, p, 4);
                else if (int_at(p + C_NEW_LANE) > NONE &&           /* every two seconds it looks whether it can change lanes */
                         (real)(int32_t)((uint32_t)t->time - fx_u32(p + C_LOOKED)) * SECONDS > 2.0f) {
                    fx_put32(p + C_LOOKED, (uint32_t)t->time);
                    if (fx_f32(p + C_TARGET) > 0.0f && !(fx_f32(p + C_RADIUS) * 5.0f > left) && is_free(t, p, &lane)) change_state(t, p, 5);
                }
            }
        }
        state = fx_u32(p + C_STATE);
        if (state == before) break;
    }

    way_t other;
    if (state == 4) {
        lay_way(t, p, state, NULL, way);
        if (!read_way(t, &other, p + C_WAY)) return;
        lay_feelers(t, p, &other);
    } else {
        if (state == 3 && int_at(p + C_NEXT) == NONE) {
            choose_road(t, p, &lane);
            make_route(t, p, &lane);
        }
        find_place(t, &lane, p);
        if (state == 3) {                                           /* (the way to another lane stays what it was at the start) */
            other.count = 0;
            lay_way(t, p, state, &lane, &other);
        }
        if (!read_way(t, way, p + C_WAY)) return;
        lay_feelers(t, p, way);
        car->junction = lane.junction;
        car->to_line = left_to_go(&lane, distance_at(&lane, fx_f32(p + C_ALONG), lane.across));
    }

    /* where it is on the way, and how much slower the turn ahead makes it */
    int32_t step;
    real part;
    const real at = closest_place(way, fx_vec(p + C_GUIDE), &step, &part);
    put_number(t, p + C_AT, at);
    steer(t, p, way, at);
    const real unit = way->to_unit[step];
    const vec now = in_plane(way->dx[step] * unit, way->dy[step] * unit), then = direction_at(t, way, go_along(t, way, at, 1000.0f));
    const real angle = angle_of(size_of(get_x(now) * get_y(then) - get_y(now) * get_x(then)), dot2(now, then));
    const real bend = 0.63661975f * (angle > 0.5f * PI ? 0.5f * PI : angle), turning = fx_f32(p + C_TURN_SPEED);
    put_number(t, p + C_TARGET, mul_add(1.0f - bend, fx_f32(p + C_CRUISE) - turning, turning));
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Where a car will be                                                                                                 */
/* ------------------------------------------------------------------------------------------------------------------ */
/* It turns so far that the line from C_AXLE to a point of its way has the direction that the car has now, and stands so
 * that C_AXLE_LOCAL is on that point. */
static void read_pose(car_t* car)
{
    const uint8_t* const p = car->p;
    for (uint32_t i = 0; i < 3; i++) car->rows[i] = fx_vec3(p + C_MATRIX + i * 16);
    car->axle = fx_vec(p + C_AXLE_LOCAL);
    car->middle = fx_vec(p + C_MIDDLE);
    car->axle_x = fx_f32(p + C_AXLE);
    car->axle_y = fx_f32(p + C_AXLE + 4);
    car->heading = angle_of(get_y(car->rows[0]), get_x(car->rows[0]));
    car->at = fx_f32(p + C_AT);
    car->known = 0;
}

/* The four places after these times */
static void find_places(traffic_t* t, car_t* car, const real* times, uint32_t at)
{
    places_t* const out = &car->places;
    vec p[4], c, s;
    for (uint32_t i = 0; i < 4; i++) p[i] = point_at(t, &car->way, go_along(t, &car->way, car->at, times[i] * car->speed));
    _MM_TRANSPOSE4_PS(p[0], p[1], p[2], p[3]);
    const vec x = p[0], y = p[1];
    fx_sincos(_mm_sub_ps(angles_of(_mm_sub_ps(y, same(car->axle_y)), _mm_sub_ps(x, same(car->axle_x))), same(car->heading)), &s, &c);
    const vec up = _mm_add_ps(_mm_sub_ps(same(1.0f), c), c);

    /* x and y of the turned matrix, of the place, and of the middle of the box */
    const vec* const m = car->rows;
    vec place[2], middle[2];
    for (uint32_t i = 0; i < 2; i++) {
        const vec m0 = i ? EACH(m[0], 1) : EACH(m[0], 0), m1 = i ? EACH(m[1], 1) : EACH(m[1], 0), m2 = i ? EACH(m[2], 1) : EACH(m[2], 0);
        const vec r0 = fx_mad(m1, s, _mm_mul_ps(m0, c)), r1 = _mm_sub_ps(_mm_mul_ps(m1, c), _mm_mul_ps(m0, s)), r2 = _mm_mul_ps(m2, up);
        const vec axle = fx_mad(r2, EACH(car->axle, 2), fx_mad(r1, EACH(car->axle, 1), _mm_mul_ps(r0, EACH(car->axle, 0))));
        place[i] = _mm_sub_ps(p[i], axle);
        middle[i] = _mm_add_ps(fx_mad(r2, EACH(car->middle, 2), fx_mad(r1, EACH(car->middle, 1), _mm_mul_ps(r0, EACH(car->middle, 0)))), place[i]);
    }
    _mm_storeu_ps(out->x + at, place[0]);
    _mm_storeu_ps(out->y + at, place[1]);
    _mm_storeu_ps(out->cos + at, c);
    _mm_storeu_ps(out->sin + at, s);
    _mm_storeu_ps(out->up + at, up);
    _mm_storeu_ps(out->middle_x + at, middle[0]);
    _mm_storeu_ps(out->middle_y + at, middle[1]);
}

/* The matrix of one of these places */
static void matrix_of(const car_t* car, uint32_t i, vec* m)
{
    const places_t* const a = &car->places;
    const vec c = same(a->cos[i]), s = same(a->sin[i]);
    m[0] = fx_mad(car->rows[1], s, _mm_mul_ps(car->rows[0], c));
    m[1] = _mm_sub_ps(_mm_mul_ps(car->rows[1], c), _mm_mul_ps(car->rows[0], s));
    m[2] = _mm_mul_ps(car->rows[2], same(a->up[i]));
    m[3] = _mm_setr_ps(a->x[i], a->y[i], fx_f32(car->p + C_PLACE + 8), 1.0f);
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Do two meet?                                                                                                        */
/* ------------------------------------------------------------------------------------------------------------------ */
/* The corners of a car's box on the ground: right front, left front, left back, right back */
static void corners_of(const car_t* car, const vec* m, vec* corner)
{
    const vec half = only_xy(fx_vec(car->p + C_HALF)), other = _mm_xor_ps(half, _mm_setr_ps(0.0f, -0.0f, 0.0f, 0.0f));
    const vec middle = _mm_add_ps(through(m, car->middle), m[3]), a = through(m, half), b = through(m, other);
    corner[0] = _mm_add_ps(middle, b);
    corner[1] = _mm_add_ps(middle, a);
    corner[2] = _mm_sub_ps(middle, b);
    corner[3] = _mm_sub_ps(middle, a);
}

/* Does a side of one outline cut a side of the other? One is made longer at its front by `gap`. Two sides cut when the ends of each lie
 * on different sides of the other one, or on it. */
static int outlines_cut(vec* a, vec front, real gap, const vec* b)
{
    const vec longer = _mm_mul_ps(front, same(gap)), zero = _mm_setzero_ps();
    a[0] = _mm_add_ps(a[0], longer);
    a[1] = _mm_add_ps(a[1], longer);
    /* the sides of b: from its corners 3, 0, 1, 2 to 0, 1, 2, 3 */
    const vec low = _mm_unpacklo_ps(b[0], b[1]), high = _mm_unpacklo_ps(b[2], b[3]);
    const vec bx1 = _mm_movelh_ps(low, high), by1 = _mm_movehl_ps(high, low);
    const vec bx0 = _mm_shuffle_ps(bx1, bx1, 0x93), by0 = _mm_shuffle_ps(by1, by1, 0x93);
    const vec mx = _mm_sub_ps(by1, by0), my = _mm_sub_ps(bx0, bx1);         /* their normals */
    vec far0 = _mm_add_ps(_mm_mul_ps(_mm_sub_ps(EACH(a[3], 0), bx0), mx), _mm_mul_ps(_mm_sub_ps(EACH(a[3], 1), by0), my));
    for (uint32_t i = 0; i < 4; i++) {
        const vec from = a[i ? i - 1 : 3], to = a[i], d = _mm_sub_ps(to, from);
        const vec ax0 = EACH(from, 0), ay0 = EACH(from, 1), nx = EACH(d, 1), ny = v_minus(EACH(d, 0));
        const vec side1 = _mm_add_ps(_mm_mul_ps(_mm_sub_ps(bx1, ax0), nx), _mm_mul_ps(_mm_sub_ps(by1, ay0), ny));
        const vec side0 = _mm_add_ps(_mm_mul_ps(_mm_sub_ps(bx0, ax0), nx), _mm_mul_ps(_mm_sub_ps(by0, ay0), ny));
        const vec far1 = _mm_add_ps(_mm_mul_ps(_mm_sub_ps(EACH(to, 0), bx0), mx), _mm_mul_ps(_mm_sub_ps(EACH(to, 1), by0), my));
        const vec cut = _mm_cmple_ps(same(NO_WAY), v_size(_mm_sub_ps(side0, side1)));       /* not along each other */
        const vec of_b = _mm_cmple_ps(_mm_mul_ps(side0, side1), zero), of_a = _mm_cmple_ps(_mm_mul_ps(far0, far1), zero);
        if (_mm_movemask_ps(_mm_and_ps(cut, _mm_and_ps(of_a, of_b)))) return 1;
        far0 = far1;
    }
    return 0;
}

/* Is a circle's middle within its radius of each side of a car's box? */
static int circle_meets(const car_t* car, const vec* m, const vec* corner, vec point, real radius)
{
    const vec to_front = _mm_sub_ps(point, corner[1]), to_back = _mm_sub_ps(point, corner[2]);
    if (fx_dot3(to_front, m[0]) > radius || -fx_dot3(to_back, m[0]) > radius ||
        fx_dot3(to_front, m[1]) > radius || -fx_dot3(_mm_sub_ps(point, corner[0]), m[1]) > radius) return 0;
    const vec middle = _mm_add_ps(through(m, car->middle), m[3]), up = _mm_mul_ps(m[2], same(fx_f32(car->p + C_HALF + 8)));
    return !(fx_dot3(_mm_sub_ps(point, _mm_add_ps(middle, up)), m[2]) > radius) && !(-fx_dot3(_mm_sub_ps(point, _mm_sub_ps(middle, up)), m[2]) > radius);
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Step 3: who goes first                                                                                              */
/* ------------------------------------------------------------------------------------------------------------------ */
INLINE int goes_before(const nodes_t* n, uint32_t a, uint32_t b) { return (int)(n->before[b][a >> 6] >> (a & 63) & 1); }

/* a goes before b, unless b goes before a already */
static void set_before(nodes_t* n, uint32_t a, uint32_t b)
{
    if (n->edges == n->most_edges || goes_before(n, b, a)) return;
    const uint32_t e = ++n->edges, words = n->words;
    n->to[e] = (uint16_t)b;
    n->next[e] = n->first[a];
    n->first[a] = (uint16_t)e;
    n->waits[b]++;
    uint64_t add[NODE_WORDS];
    memcpy(add, n->before[a], words * sizeof *add);
    add[a >> 6] |= 1ull << (a & 63);
    for (uint32_t i = 0; i < n->count; i++)
        if (i == b || goes_before(n, b, i))
            for (uint32_t w = 0; w < words; w++) n->before[i][w] |= add[w];
}

/* The lanes that a car is on when it is not crossing: its own, and the old one while it changes lanes */
typedef struct { uint8_t at[2][12]; } lanes_t;
INLINE void lanes_of(lanes_t* l, const uint8_t* car, uint32_t state)
{
    memcpy(l->at[0], car + C_HERE, 12);
    memset(l->at[1], 0xFF, 12);
    if (state != 5) return;
    memcpy(l->at[1], car + C_HERE, 8);
    memcpy(l->at[1] + 8, car + C_OLD_LANE, 4);
}
INLINE int is_on(const lanes_t* l, const uint8_t* where) { return same_words(l->at[0], where, 3) || same_words(l->at[1], where, 3); }

/* Two cars close to each other. 1: b goes first, -1: a does, 0: they have nothing to do with each other. */
static int who_first(const traffic_t* t, const uint8_t* a, const uint8_t* b)
{
    const uint32_t sa = fx_u32(a + C_STATE), sb = fx_u32(b + C_STATE);
    if (sa == 4 && sb == 4) {
        if (junction_of(t, a) == junction_of(t, b)) {               /* on one crossing: the one that came first */
            if (!same_words(a + C_FROM, b + C_FROM, 2)) return 0;
            if (!same_words(a + C_FROM + 8, b + C_FROM + 8, 1) && !same_words(a + C_HERE, b + C_HERE, 3)) return 0;
            return int_at(b + C_SINCE) > int_at(a + C_SINCE) ? -1 : 1;
        }
        return same_words(a + C_HERE, b + C_FROM, 3) ? 1 : same_words(a + C_FROM, b + C_HERE, 3) ? -1 : 0;
    }
    lanes_t la, lb;
    if (sa == 4) {                                                  /* one comes from the other's lane, or goes there */
        lanes_of(&lb, b, sb);
        return is_on(&lb, a + C_FROM) ? -1 : is_on(&lb, a + C_HERE) ? 1 : 0;
    }
    lanes_of(&la, a, sa);
    if (sb == 4) return is_on(&la, b + C_FROM) ? 1 : is_on(&la, b + C_HERE) ? -1 : 0;
    lanes_of(&lb, b, sb);
    for (uint32_t i = 0; i < (sa == 5 ? 2u : 1u); i++)              /* on the same lane: the one ahead */
        if (same_words(la.at[i], lb.at[0], 3) || (sb == 5 && same_words(la.at[i], lb.at[1], 3))) {
            const uint8_t* const lane = roadway_of(t, a + C_HERE);  /* (there: find_way has asked) */
            const real at_a = fx_f32(a + C_ALONG), at_b = fx_f32(b + C_ALONG);
            return (int_at(lane + L_FORWARD) > int_at(la.at[i] + 8) ? at_b > at_a : at_a > at_b) ? -1 : 1;
        }
    return 0;
}

static void find_order(const traffic_t* t, nodes_t* n)
{
    const uint32_t count = n->count;
    const vec far = same(4000.0f * 4000.0f);
    n->edges = 0;
    n->words = (count + 63) / 64;
    for (uint32_t i = 0; i < count; i++) memset(n->before[i], 0, n->words * sizeof n->before[i][0]);
    memset(n->first, 0, count * sizeof n->first[0]);
    memset(n->waits, 0, count * sizeof n->waits[0]);
    for (uint32_t i = 0; i < n->cars; i++) {
        const uint8_t* const a = n->at[i];
        const vec x = same(n->x[i]), y = same(n->y[i]), ahead = fx_vec(a + C_MATRIX);
        const real front = fx_dot3(fx_vec(a + C_FRONT), ahead);
        for (uint32_t k = i + 1; k < count; k += 4) {
            const vec dx = _mm_sub_ps(x, _mm_loadu_ps(n->x + k)), dy = _mm_sub_ps(y, _mm_loadu_ps(n->y + k));
            uint32_t near = 0xFu & ~(uint32_t)_mm_movemask_ps(_mm_cmpgt_ps(_mm_add_ps(_mm_mul_ps(dx, dx), _mm_mul_ps(dy, dy)), far));
            for (; near; near &= near - 1) {
                const uint32_t b = k + (uint32_t)__builtin_ctz(near);
                if (b >= count) break;
                if (b < n->cars) {
                    const int first = who_first(t, a, n->at[b]);
                    if (first < 0) set_before(n, i, b);
                    else if (first) set_before(n, b, i);
                } else if (fx_dot3(ahead, fx_vec(n->at[b])) - front > 0.0f) set_before(n, b, i);    /* before its front */
            }
        }
    }

    /* the ones that wait for nobody, from the last to the first; each with what then waits no more */
    uint16_t open[NODES_MAX];
    uint32_t left = 0, done = 0;
    for (uint32_t i = 0; i < count; i++)
        if (!n->waits[i] && (i < n->cars || n->first[i])) open[left++] = (uint16_t)i;
    while (left) {
        const uint32_t i = open[--left];
        n->order[done++] = (uint16_t)i;
        for (uint32_t e = n->first[i]; e; e = n->next[e])
            if (!--n->waits[n->to[e]]) open[left++] = n->to[e];
    }
    n->count = done;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Step 4: the speeds                                                                                                  */
/* ------------------------------------------------------------------------------------------------------------------ */
/* To have the speed `end` after the way `far`: brakes harder than *gas when it must */
static void slow_down(traffic_t* t, uint8_t* p, real end, real far, real time, real* gas)
{
    const real v = fx_f32(p + C_SPEED);
    if (0.0f > far) {                                               /* it is behind that place already */
        end = end + far / time;
        if (0.0f > end) end = 0.0f;
    }
    if (far > (v - end) * time) return;
    const real way = 0.099999994f > far ? 0.099999994f : far, need = (end * end - v * v) / (way + way);
    if (!(*gas > need)) return;
    *gas = need;
    put_number(t, p + C_TARGET, end);
}

/* Two cars on one crossing that come from and go to different lanes: the one that came later stops where the ways cut */
static void wait_on_crossing(traffic_t* t, car_t* car, const uint8_t* other, real* gas)
{
    uint8_t* const p = car->p;
    const uint32_t turn = fx_u32(p + C_TURN), other_turn = fx_u32(other + C_TURN);
    int same_lane = 0;                                              /* one turns left, one right, into the same roadway */
    if (((turn == 1 && other_turn == 4) || (turn == 4 && other_turn == 1)) && same_words(p + C_HERE, other + C_HERE, 2)) {
        const int32_t mine = int_at(p + C_HERE + 8), its = int_at(other + C_HERE + 8);
        if (mine != its) {
            const uint8_t* const lane = roadway_of(t, p + C_HERE);
            if (unlikely(!lane)) { t->wild = 1; return; }
            if ((turn == 1) == (int_at(lane + L_FORWARD) > mine) ? mine > its : its > mine) return;     /* they stay beside each other */
        }
        same_lane = 1;
    }
    way_t way;
    if (!read_way(t, &way, other + C_ROUTE)) return;
    real cut = 0.0f, other_cut = 0.0f;
    const int cuts = ways_cut(&car->way, &way, &cut, &other_cut);
    const real half = fx_f32(other + C_HALF), nose = fx_f32(p + C_NOSE);
    real free_at;                                                   /* where the other one is out of the way */
    if (cuts) {
        const real room = same_lane ? half + half : (half + half) + fx_f32(p + C_HALF + 4), far = (room - fx_f32(other + C_NOSE)) + 200.0f;
        free_at = 0.0f > far ? go_back(t, &way, other_cut, far) : go_along(t, &way, other_cut, far);
    } else free_at = go_back(t, &way, (real)(way.count - 1), -half);
    if (fx_f32(other + C_AT) > free_at) return;
    const real left = length_between(t, &car->way, same_lane ? 1.0f : cut, fx_f32(p + C_AT));
    const real far = left + (same_lane ? -200.0f - nose : cuts ? -200.0f - (nose + fx_f32(other + C_HALF + 4)) : nose + 200.0f);
    slow_down(t, p, 0.0f, far, fx_f32(p + C_BRAKE_TIME), gas);
}

static void mind_crossing(traffic_t* t, car_t* car, real* gas)
{
    const uint8_t* const p = car->p;
    const uint32_t junction = junction_of(t, p);
    for (uint32_t i = 0; i < t->cars; i++) {
        const uint8_t* const other = car_at(t, i);
        if (other == p || fx_u32(other + C_STATE) != 4) continue;
        if ((fx_u32(other + C_TURN) & 6) && (fx_u32(p + C_TURN) & 6)) continue;
        const int32_t came = int_at(p + C_ARRIVED), other_came = int_at(other + C_ARRIVED);
        if (other_came > came || (other_came == came && other > p)) continue;
        if (junction_of(t, other) != junction || same_words(other + C_FROM, p + C_FROM, 2)) continue;
        wait_on_crossing(t, car, other, gas);
    }
}

/* A car's place after this frame, and with it those at the first moments for the ones behind it */
static void find_first_places(traffic_t* t, car_t* car)
{
    const real times[4] = { t->step, MOMENT[0], MOMENT[1], MOMENT[2] };
    find_places(t, car, times, 0);
    car->known = 1;
}

/* The first moment (MOMENTS: none) before `until` at which a car meets another one or an obstacle */
static uint32_t find_meeting(traffic_t* t, car_t* car, vec now, uint32_t who, uint32_t until)
{
    const nodes_t* const n = &t->nodes;
    const uint8_t* const p = car->p;
    const real gap = fx_f32(p + C_GAP);
    car_t* const other = who < n->cars ? &t->car[who] : NULL;
    const vec it = other ? _mm_setzero_ps() : fx_vec(n->at[who]), moves = other ? it : fx_vec(n->at[who] + O_VELOCITY);
    real radius;
    vec to_it;                                                      /* from the car's middle to its one, now */
    if (other) {
        if (other->known != 3) {
            if (!other->known) find_first_places(t, other);
            find_places(t, other, MOMENT + 3, 4);
            other->known = 3;
        }
        radius = fx_f32(other->p + C_RADIUS);
        to_it = _mm_sub_ps(_mm_add_ps(through(other->rows, other->middle), fx_vec(other->p + C_MATRIX + 48)), now);
    } else {
        radius = _mm_cvtss_f32(EACH(it, 3));
        to_it = _mm_sub_ps(it, now);
    }

    const vec ax = EACH(to_it, 0), ay = EACH(to_it, 1), one = same(1.0f), zero = _mm_setzero_ps(), touch = same(fx_f32(p + C_RADIUS) + radius + gap);
    for (uint32_t from = 0; from < until; from += 4) {
        vec bx, by;
        if (other) {
            bx = _mm_loadu_ps(other->places.middle_x + 1 + from);   /* (the first one is this frame's) */
            by = _mm_loadu_ps(other->places.middle_y + 1 + from);
        } else {
            const vec time = _mm_loadu_ps(MOMENT + from);
            bx = fx_mad(EACH(moves, 0), time, EACH(it, 0));
            by = fx_mad(EACH(moves, 1), time, EACH(it, 1));
        }
        /* how close it comes, on the straight line from now to that moment */
        const vec dx = _mm_sub_ps(_mm_sub_ps(bx, _mm_loadu_ps(car->places.middle_x + from)), ax);
        const vec dy = _mm_sub_ps(_mm_sub_ps(by, _mm_loadu_ps(car->places.middle_y + from)), ay);
        const vec square = _mm_add_ps(_mm_mul_ps(dx, dx), _mm_mul_ps(dy, dy));
        const vec along = _mm_sub_ps(zero, _mm_add_ps(_mm_mul_ps(ax, dx), _mm_mul_ps(ay, dy)));
        vec part = _mm_max_ps(_mm_min_ps(_mm_div_ps(along, square), one), zero);
        part = _mm_andnot_ps(_mm_cmpgt_ps(same(NO_WAY), square), part);
        const vec cx = fx_mad(dx, part, ax), cy = fx_mad(dy, part, ay);
        const vec far = _mm_sqrt_ps(_mm_add_ps(_mm_mul_ps(cx, cx), _mm_mul_ps(cy, cy)));
        uint32_t close = 0xFu & ~(uint32_t)_mm_movemask_ps(_mm_cmpgt_ps(far, touch));
        for (; close; close &= close - 1) {
            const uint32_t i = from + (uint32_t)__builtin_ctz(close);
            if (i >= until) break;
            vec m[4], corner[4];
            matrix_of(car, i, m);
            corners_of(car, m, corner);
            if (other) {
                vec other_m[4], other_corner[4];
                matrix_of(other, i + 1, other_m);
                corners_of(other, other_m, other_corner);
                if (outlines_cut(corner, m[0], gap, other_corner)) return i;
            } else if (circle_meets(car, m, corner, fx_mad(moves, same(MOMENT[i]), it), radius)) return i;
        }
    }
    return MOMENTS;
}

/* All of step 4 for the car at place k of the order */
static void drive(traffic_t* t, uint32_t k)
{
    const nodes_t* const n = &t->nodes;
    const uint32_t me = n->order[k];
    car_t* const car = &t->car[me];
    uint8_t* const p = car->p;
    const uint32_t state = fx_u32(p + C_STATE);
    const real speed = fx_f32(p + C_SPEED), target = fx_f32(p + C_TARGET), brake_time = fx_f32(p + C_BRAKE_TIME);
    real gas = target == speed ? 0.0f : (target - speed) / (target > speed ? fx_f32(p + C_GAS_TIME) : brake_time);
    if (unlikely(p[C_STOPPED])) slow_down(t, p, 0.0f, 0.0f, brake_time, &gas);
    if (state == 4) mind_crossing(t, car, &gas);
    else {
        const real far = car->to_line - fx_f32(p + C_NOSE);
        const uint32_t turn = fx_u32(p + C_TURN);
        if (!may_go(t, car->junction, p, car->to_line) || int_at(p + C_NEXT) == NONE) slow_down(t, p, 0.0f, far, brake_time, &gas);
        else if (turn == 1 || turn == 4) slow_down(t, p, fx_f32(p + C_TURN_SPEED), far, brake_time, &gas);
    }

    /* what goes before it and is in its way? */
    read_pose(car);
    car->speed = speed;
    uint32_t meets = MOMENTS, whom = 0, looked = 0;
    vec now = _mm_setzero_ps();
    for (uint32_t i = 0; i < k && meets; i++) {
        const uint32_t other = n->order[i];
        if (!goes_before(n, other, me)) continue;
        if (!looked) {
            find_places(t, car, MOMENT, 0);
            find_places(t, car, MOMENT + 4, 4);
            now = _mm_add_ps(through(car->rows, car->middle), fx_vec(p + C_MATRIX + 48));
            looked = 1;
        }
        const uint32_t m = find_meeting(t, car, now, other, meets);
        if (m < MOMENTS) { meets = m; whom = other; }
    }
    if (meets < MOMENTS) {
        const real time = ((meets ? MOMENT[meets - 1] : 0.0f) + MOMENT[meets]) * 0.5f;
        slow_down(t, p, 0.0f, time * speed - fx_f32(p + C_GAP), time, &gas);
        if (0.25f > time && whom >= n->cars) {                      /* somebody is right before it */
            const int32_t horn = int_at(p + C_HORN);
            if (horn == NEVER || (real)(int32_t)((uint32_t)t->time - (uint32_t)horn) * SECONDS > 5.0f) {
                p[C_FLAGS] |= 0x80;
                fx_put32(p + C_HORN, (uint32_t)t->time);
            }
        }
    }

    /* the new speed */
    const int brakes = 0.0f > speed * gas;
    const real most = fx_f32(p + (brakes ? C_MAX_BRAKE : C_MAX_GAS)), least = -most;
    real v = mul_add(least > gas ? least : gas > most ? most : gas, t->step, speed);
    if (brakes) v = 0.0f > speed ? (v > 0.0f ? 0.0f : v) : (0.0f > v ? 0.0f : v);          /* it does not turn around */
    const real top = fx_f32(p + C_TOP_SPEED), back = -top;
    v = back > v ? back : v > top ? top : v;
    if (t->least_speed > size_of(v)) v = 0.0f;
    put_number(t, p + C_SPEED, v);
    car->speed = v;

    /* and the place it has then */
    if (v == 0.0f) return;
    find_first_places(t, car);
    vec m[4];
    matrix_of(car, 0, m);
    put_numbers(t, p + C_NEXT_PLACE, in_plane(car->places.x[0], car->places.y[0]));
    memcpy(p + C_NEXT_PLACE + 8, p + C_PLACE + 8, 4);
    for (uint32_t i = 0; i < 3; i++) put_numbers(t, p + C_NEXT_MATRIX + i * 16, m[i]);
    fx_put_vec(p + C_NEXT_MATRIX + 48, _mm_setr_ps(0.0f, 0.0f, 0.0f, 1.0f));
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The whole job                                                                                                       */
/* ------------------------------------------------------------------------------------------------------------------ */
static int s_on, s_cars, s_room;                /* PS3_PC_FX without `traffic`: 0; PS3_PC_FRAME_TIME, word `cars`; PS3_PC_SPOONS, `traffic` */
__attribute__((constructor)) static void read_switches(void)
{
    s_on = fx_switch("traffic");
    s_cars = short_frames_word("cars");
    s_room = spoons_word("traffic");
}

static traffic_t* get_traffic(void)
{
    static FX_TLS traffic_t* mine;
    if (!mine) mine = _mm_malloc(sizeof *mine, 64);
    return mine;
}

/* [at, at + size) of the buffer where it lies, or put together at `room`; NULL: it is not there */
typedef const uint8_t* see_fn(const void* from, uint32_t at, uint32_t size, uint8_t* room);

/* Finds the parts of the buffer, and copies what will change. 0: it is not laid out as expected. */
static int read_layout(traffic_t* t, see_fn* see, const void* from, uint32_t size)
{
    if (size < HEADER || size > BUFFER_MAX) return 0;
    const uint8_t* const h = see(from, 0, HEADER, t->seam);
    if (!h) return 0;
    t->wild = t->random_ready = 0;
    t->random_state = fx_u32(h + H_TIME);
    t->time = int_at(h + H_TIME);
    t->step = fx_f32(h + H_STEP);
    const int compared = g_spu_jobrec_mode || fx_ps3_is_next;
    t->least_speed = s_cars && !compared ? short_frame_least_speed(t->step) : 1.0f;
    t->nodes.most_edges = compared || !s_room ? PS3_EDGES : EDGES_MAX;
    t->roads = fx_u32(h + H_ROADS);
    t->links = fx_u32(h + H_LINKS);
    t->obstacles = fx_u32(h + H_OBSTACLES);
    t->cars = fx_u32(h + H_CARS);
    t->lights = fx_u32(h + H_LIGHTS);
    if (!s_room && (t->roads > PS3_ROADS || t->cars > 48 || t->lights > 128)) return 0;
    if (t->roads > ROADS_MAX || t->links > 0x2000 || t->obstacles > 0x1000 || t->cars > CARS_MAX || t->lights > LIGHTS_MAX) return 0;

    uint32_t at = HEADER;
    for (uint32_t i = 0; i < t->roads; i++) {
        road_t* const r = &t->road[i];
        const uint8_t* const first = size - at < 0x20 ? NULL : see(from, at, 0x20, t->seam + at);
        if (!first) return 0;
        r->size = fx_u32(first);
        if ((r->size & 15) || r->size < 0x20 || r->size > size - at || !(r->at = see(from, at, r->size, t->seam + at))) return 0;
        r->lanes = fx_u32(r->at + R_LANES);
        r->junctions = fx_u32(r->at + R_JUNCTIONS);
        r->lane = r->at + fx_u32(r->at + R_LANES + 4);
        r->junction = r->at + fx_u32(r->at + R_JUNCTIONS + 4);
        r->light = LIGHTS_MAX;
        if (r->lanes > 0x1000 || r->junctions > 0x1000 || (r->lanes && !inside(r, r->lane, r->lanes * LANE)) ||
            (r->junctions && !inside(r, r->junction, r->junctions * JUNCTION))) return 0;
        at += r->size;
    }
    const uint32_t links = t->links * LINK, obstacles = t->obstacles * OBSTACLE, cars = t->cars * CAR, lights = t->lights * LIGHT;
    if (links + obstacles + cars + lights > size - at) return 0;
    if (links && !(t->link = see(from, at, links, t->seam + at))) return 0;
    at += links;
    if (obstacles && !(t->obstacle = see(from, at, obstacles, t->seam + at))) return 0;
    at += obstacles;
    const uint8_t* const own = cars + lights ? see(from, at, cars + lights, t->out) : t->out;
    if (!own) return 0;
    if (own != t->out) memcpy(t->out, own, cars + lights);

    for (uint32_t i = t->lights; i-- > 0;) {
        const uint32_t road = fx_u32(light_at(t, i) + S_ROAD);
        if (road >= ROADS_MAX) return 0;
        t->road[road].light = i;
    }
    for (uint32_t i = 0; i < t->cars; i++) {
        const int32_t state = int_at(car_at(t, i) + C_STATE);
        if (state != NONE && (state < 2 || state > 5)) return 0;
    }
    return 1;
}

/* 0: something came up that is not known here; only t->out has changed */
static int run_traffic(traffic_t* t)
{
    for (uint32_t i = 0; i < t->roads; i++)
        for (uint32_t n = 0; n < t->road[i].junctions; n++)
            if (fx_u32(junction_at(t, KEY(i, n)) + J_KIND) == 3) run_lights(t, KEY(i, n));

    nodes_t* const nodes = &t->nodes;
    nodes->count = 0;
    for (uint32_t i = 0; i < t->cars && !t->wild; i++) {
        uint8_t* const p = car_at(t, i);
        if (int_at(p + C_STATE) == NONE) continue;
        t->car[nodes->count].p = p;
        find_way(t, &t->car[nodes->count]);
        nodes->at[nodes->count++] = p;
    }
    if (unlikely(t->wild)) return 0;
    nodes->cars = nodes->count;
    for (uint32_t i = 0; i < t->obstacles; i++) {
        const uint8_t* const o = t->obstacle + i * OBSTACLE;
        if (o[O_IGNORED]) continue;
        if (unlikely(nodes->count == (s_room ? NODES_MAX : PS3_NODES))) return 0;
        nodes->at[nodes->count++] = o;
    }
    for (uint32_t i = 0; i < nodes->count; i++) {
        const uint8_t* const place = nodes->at[i] + (i < nodes->cars ? C_PLACE : 0);
        nodes->x[i] = fx_f32(place);
        nodes->y[i] = fx_f32(place + 4);
    }
    find_order(t, nodes);
    for (uint32_t k = 0; k < nodes->count; k++)
        if (nodes->order[k] < nodes->cars) drive(t, k);
    return !t->wild;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* As a job on the game's memory                                                                                       */
/* ------------------------------------------------------------------------------------------------------------------ */
static const uint8_t* see_memory(const void* from, uint32_t at, uint32_t size, uint8_t* room) { return fx_see(from, at, size, room, size); }

/* the same for a buffer in one piece */
static const uint8_t* see_store(const void* from, uint32_t at, uint32_t size, uint8_t* room) { (void)size; (void)room; return (const uint8_t*)from + at; }

/* For the check (fx_check.h) */
#define TRAFFIC_REL 2e-6f
#define TRAFFIC_ABS 0.05f
FX_COLD void mark_cars(uint8_t* m, const uint8_t* p, uint32_t n)
{
    static const fx_field fields[] = { { C_FEELERS, C_STATE - C_FEELERS, FX_FLOAT }, { C_ALONG, 8, FX_FLOAT }, { C_ROUTE + 4, POINTS_MAX * 8, FX_NOBODY },
        { C_WAY + 4, C_AT - C_WAY - 4, FX_NOBODY }, { C_AT, 12, FX_FLOAT }, { C_CRUISE, 4, FX_FLOAT }, FX_ROUGH_FIELD(C_TARGET) };
    FX_MARK_RECORDS(m, n, CAR, fields);
    for (; n; n--, m += CAR, p += CAR) {                        /* (the points behind the last one are left from before) */
        const uint32_t route = fx_u32(p + C_ROUTE), way = fx_u32(p + C_WAY);
        memset(m + C_ROUTE + 4, FX_FLOAT, (route < POINTS_MAX ? route : POINTS_MAX) * 8);
        memset(m + C_WAY + 4, FX_FLOAT, (way < 6 ? way : 6) * 8);
    }
}
/* A last digit can decide whether a car brakes one step more, or on which side of another it goes. Is this step such a one? Then the
 * PS3's result may be another one, and both are right. The job runs again with places, speeds and roads moved by a digit; its result
 * is in t->out before and after. */
FX_COLD int hangs_on_digits(traffic_t* t, const fx_input* in, const uint8_t* marks)
{
    enum { TIMES = 4 };
    static const uint16_t places[] = { C_PLACE, C_FRONT, C_GUIDE, C_AXLE };
    const uint32_t size = t->cars * CAR + t->lights * LIGHT;
    uint32_t seed = (uint32_t)t->time, at = HEADER + t->links * LINK + t->obstacles * OBSTACLE;
    for (uint32_t i = 0; i < t->roads; i++) at += t->road[i].size;
    uint8_t* const own = (uint8_t*)_mm_malloc(in->size + size, 16);
    if (!own) return 1;
    uint8_t* const result = own + in->size;
    memcpy(result, t->out, size);
    int hangs = 0;
    for (int k = 0; k < TIMES && !hangs; k++) {
        if (!fx_copy_part(in, own, 0, in->size) || !read_layout(t, see_store, own, in->size)) { hangs = 1; break; }
        for (uint32_t i = 0; i < t->roads; i++)
            for (uint32_t n = 0; n < t->road[i].lanes; n++) {
                const road_t* const r = &t->road[i];
                uint8_t* const lane = own + (r->lane - own) + n * LANE;
                for (uint32_t side = 0; side < 2; side++) {
                    uint8_t* const line = lane + fx_u32(lane + L_LEFT + 4 * side);
                    for (uint32_t p = 0; p < fx_u32(lane + L_POINTS) && inside(r, line + 16 * p, 16); p++) fx_jitter(line + 16 * p, 2, &seed);
                }
            }
        for (uint32_t i = 0; i < t->cars; i++) {
            for (uint32_t f = 0; f < sizeof places / sizeof *places; f++) fx_jitter(own + at + i * CAR + places[f], 2, &seed);
            fx_jitter(own + at + i * CAR + C_SPEED, 1, &seed);
        }
        hangs = !read_layout(t, see_store, own, in->size) || !run_traffic(t);
        for (uint32_t i = 0; i < t->cars; i++) memcpy(car_at(t, i), result + i * CAR, C_FEELERS);       /* (only handed on) */
        hangs = hangs || !fx_is_same(result, t->out, size, marks, TRAFFIC_REL, 0.3f * TRAFFIC_ABS);
    }
    memcpy(t->out, result, size);
    _mm_free(own);
    return hangs;
}

static int run_job(wws_njob* nj, traffic_t* t)
{
    fx_input in;
    if (!nj->params || nj->params_len < 16) return fx_decline(nj, FX_PARAMS, 0, nj->params_len);
    if (!fx_open(&in, nj, 0)) return 0;
    if (!read_layout(t, see_memory, &in, in.size)) return fx_decline(nj, FX_SIZE, in.piece[0].ea, in.size);
    const uint32_t first = fx_u32(nj->params + 8), cars = t->cars ? first : 0, lights = !t->lights ? 0 : t->cars ? fx_u32(nj->params + 12) : first;
    if ((t->cars && (!cars || (cars & 15u))) || (t->lights && (!lights || (lights & 15u)))) return fx_decline(nj, FX_ADDRESS, cars, lights);
    if (!run_traffic(t)) return fx_decline(nj, FX_NUMBER, in.piece[0].ea, in.size);
    uint8_t* const m = fx_marks(nj, t->cars * CAR + t->lights * LIGHT);
    if (m) {
        mark_cars(m, t->out, t->cars);
        if (hangs_on_digits(t, &in, m)) return fx_decline(nj, FX_CLOSE, in.piece[0].ea, t->cars);
    }
    fx_put(nj, cars, t->out, t->cars * CAR, m);
    fx_put(nj, lights, light_at(t, 0), t->lights * LIGHT, m ? m + t->cars * CAR : NULL);
    return 1;
}
static int run(wws_njob* nj)
{
    fx_run_begins(nj);
    traffic_t* const t = s_on ? get_traffic() : NULL;
    if (!t) return 0;
    const unsigned floats = fx_floats_cut();
    const int done = run_job(nj, t);
    fx_floats_off(floats);
    return done;
}
SPU_NJOB(jobmod_c4539324c102_ebac8, "traffic", run, 0x1, WWS_NMOD_ANY_ORDER | WWS_NMOD_MARKED, .rel = TRAFFIC_REL, .abs = TRAFFIC_ABS, .reasons = fx_reasons)

/* ------------------------------------------------------------------------------------------------------------------ */
/* The same as the translated job's entry: DMA, interrupts, the job manager                                            */
/* ------------------------------------------------------------------------------------------------------------------ */
enum {
    /* the module's own data */
    LS_WORK         = 0x10080,   /* the address of the work function */
    LS_MANAGER      = 0x10220,   /* the job manager's table (the job's argument) */
    LS_STARTED      = 0x10230,
    LS_VARIABLES    = 0x10240,   /* what the translated functions keep between them; its start-up code clears it */
    LS_VARIABLES_END= 0x10C70,
    LS_CONSTRUCTORS = 0x10204,   /* the start-up code calls them from here downward, up to a word of -1 */
    LS_CONSTRUCTORS_END = 0x101E0,
    LS_RANDOM       = 0x100E0,
    LS_BI_R0        = 0x4EA4,    /* a lone `bi r0` of the module */
    WORK            = 0xCD88,    /* what LS_WORK holds, and where main's call of it returns to */
    WORK_BACK       = 0x7054,
    BOARD_SIZE      = 7984,      /* buffer 1, the translated work function's tables */

    /* the manager's table */
    M_JOB           = 0x20,      /* -> the job's 32 bytes of arguments */
    M_BUFFER        = 0x34,      /* a buffer of the job: {tag, address} */
    M_READY         = 0x44,      /* the buffers are taken, the next job may load */
};

typedef struct {
    spu_context* c;
    uint8_t* ls;
    int exact;                                  /* recorder on: every command as the SPU issues it */
    uint32_t sp;                                /* the stack pointer the job came with */
} job_t;

INLINE uint32_t rd32(const job_t* j, uint32_t a) { return fx_u32(j->ls + (a & 0x3FFFCu)); }

#define WRCH(c, ch, v) spu_wrch((c), (ch), spu_make_preferred_u32(v))

/* The job manager's interrupt (its DMA lists for the next job stall and notify). The SPU code opens a window for it
 * after every call of the manager; pc = where that window is. The handler runs from a call of a lone `bi r0`; srr0 is
 * then left as the SPU code's own window leaves it. */
COLD void take_interrupt(job_t* j, uint32_t pc)
{
    spu_context* const ctx = j->c;
    const u128 link = ctx->gpr[0];
    const uint32_t srr0 = ctx->srr0;
    const int32_t img = (int32_t)ctx->image_id;
    ctx->srr0 = 0xFFFFFFFFu;
    ctx->gpr[0] = spu_link(LS_BI_R0 - 4);
    ctx->pc = LS_BI_R0;
    g_spu_trampoline_fn = spu_indirect_branch;
    ctx->host_depth++;
    spu_drain_call(ctx, LS_BI_R0 - 4);
    ctx->host_depth--;
    spu_img_restore(ctx, img);
    ctx->gpr[0] = link;
    ctx->srr0 = ctx->srr0 == 0xFFFFFFFFu ? srr0 : pc;       /* (it may have been put off: nothing happened then) */
    if (j->exact) spu_native_dead_ls(0x3FE80, 0x3FEC0);     /* where the handler keeps r76..r79 of the code it interrupted */
}

INLINE void window(job_t* j, uint32_t pc)
{
    spu_context* const c = j->c;
    c->int_enable = 1;
    if (unlikely(spu_ev_get(c) & c->event_mask) && !c->irq_saved) take_interrupt(j, pc);
}

static void command(job_t* j, uint32_t lsa, uint32_t ea, uint32_t size, uint32_t tag, uint32_t cmd)
{
    spu_context* const c = j->c;
    c->int_enable = 0;
    WRCH(c, MFC_LSA, lsa);
    WRCH(c, MFC_EAL, ea);
    WRCH(c, MFC_Size, size);
    WRCH(c, MFC_TagID, tag);
    WRCH(c, MFC_Cmd, cmd);
    c->int_enable = 1;
}

/* A PUT of any size, as a list of pieces of 16 KB made at `list`. */
static void put(job_t* j, uint32_t lsa, uint32_t ea, uint32_t size, uint32_t tag, uint32_t list)
{
    uint32_t pieces = 0;
    for (; size; pieces++) {
        const uint32_t n = size > 0x4000 ? 0x4000 : size;
        fx_put32(j->ls + ((list + pieces * 8) & 0x3FFFFu), n);
        fx_put32(j->ls + ((list + pieces * 8 + 4) & 0x3FFFFu), ea);
        ea += n;
        size -= n;
    }
    command(j, lsa, list, pieces * 8, tag, 0x24);
}

/* A call of the function at fn that returns to `link`. */
static void call(job_t* j, uint32_t fn, uint32_t link)
{
    spu_context* const ctx = j->c;
    const int32_t img = (int32_t)ctx->image_id;
    ctx->gpr[0] = spu_link(link);
    ctx->pc = fn;
    ctx->host_depth++;
    spu_indirect_branch(ctx);
    spu_drain_call(ctx, link);
    ctx->host_depth--;
    spu_img_restore(ctx, img);
}

/* What the start-up code makes for the translated work function; `frame` = a free stack frame */
COLD void start_up(job_t* j, uint32_t frame)
{
    spu_context* const ctx = j->c;
    const u128 r1 = ctx->gpr[1];
    memset(j->ls + LS_VARIABLES, 0, LS_VARIABLES_END - LS_VARIABLES);
    ctx->gpr[1] = spu_ai(r1, (int32_t)(frame - r1._u32[0]));
    for (uint32_t a = LS_CONSTRUCTORS; a >= LS_CONSTRUCTORS_END && rd32(j, a) != 0xFFFFFFFFu; a -= 4) call(j, rd32(j, a), 0xFBDC);
    ctx->gpr[1] = r1;
}

typedef struct { uint32_t tag, lsa; } buffer_t;
static buffer_t job_buffer(job_t* j, uint32_t which, int32_t loaded, uint32_t link)
{
    spu_context* const ctx = j->c;
    ctx->int_enable = 0;                                    /* the manager must not be interrupted in its functions */
    ctx->gpr[3] = spu_il(0);
    ctx->gpr[4] = spu_il((int32_t)which);
    ctx->gpr[5] = spu_il(0);
    ctx->gpr[6] = spu_il(loaded);
    call(j, rd32(j, rd32(j, LS_MANAGER) + M_BUFFER), link);
    const buffer_t b = { ctx->gpr[3]._u32[0] & 0xFFFF, ctx->gpr[3]._u32[1] >> 16 << 2 };
    window(j, link + 0x10);
    return b;
}

/* the whole job on its own memory. The end of the buffer, 0: not done, nothing is changed */
static uint32_t traffic_in_store(uint8_t* ls, uint32_t buffer, uint32_t* cars, uint32_t* lights)
{
    traffic_t* const t = get_traffic();
    if (!t || (buffer & 15) || buffer >= STORE_END) return 0;
    const unsigned floats = fx_floats_cut();
    const int done = read_layout(t, see_store, ls + buffer, STORE_END - buffer) && run_traffic(t);
    fx_floats_off(floats);
    if (!done) return 0;
    uint32_t at = buffer + HEADER + t->links * LINK + t->obstacles * OBSTACLE;
    for (uint32_t i = 0; i < t->roads; i++) at += t->road[i].size;
    *cars = t->cars;
    *lights = t->lights;
    memcpy(ls + at, t->out, t->cars * CAR + t->lights * LIGHT);
    return at + t->cars * CAR + t->lights * LIGHT;
}

/* The translated work function puts every car and every obstacle that counts into a table of PS3_NODES and does not look whether there
 * is room. The obstacles for which there is none do not count here: cars do not see them for this frame. For too many roads it must not
 * run at all: -> where the cars and lights end, as traffic_in_store, and they are sent back as they came. Else 0. */
COLD uint32_t leave_out(uint8_t* ls, uint32_t buffer, uint32_t* cars_, uint32_t* lights_)
{
    static int said;
    const uint32_t end = STORE_END - LIGHT;
    if (buffer > end - HEADER) return 0;
    const uint8_t* const h = ls + buffer;
    const uint32_t roads = fx_u32(h + H_ROADS), links = fx_u32(h + H_LINKS), obstacles = fx_u32(h + H_OBSTACLES), cars = fx_u32(h + H_CARS), lights = fx_u32(h + H_LIGHTS);
    uint64_t at = buffer + HEADER;
    for (uint32_t i = 0; i < roads && at < end; i++) at += fx_u32(ls + at);
    at += (uint64_t)links * LINK;
    if (at + (uint64_t)obstacles * OBSTACLE + (uint64_t)cars * CAR + (uint64_t)lights * LIGHT > end) return 0;
    if (roads > PS3_ROADS) {
        *cars_ = cars;
        *lights_ = lights;
        return (uint32_t)at + obstacles * OBSTACLE + cars * CAR + lights * LIGHT;
    }
    uint32_t used = 0, out = 0;
    for (uint32_t i = 0; i < cars; i++) used += int_at(ls + at + obstacles * OBSTACLE + i * CAR + C_STATE) != NONE;
    for (uint32_t i = 0; i < obstacles; i++) {
        uint8_t* const o = ls + at + i * OBSTACLE;
        if (o[O_IGNORED]) continue;
        if (used < PS3_NODES) used++;
        else { o[O_IGNORED] = 1; out++; }
    }
    if (out && !__atomic_exchange_n(&said, 1, __ATOMIC_RELAXED))
        fprintf(stderr, "[spoons] traffic: the translated job has no room for %u of the people and cars, they are left out (said once)\n", out);
    return 0;
}

/* The translated work function, which also sends the cars and the lights back. */
COLD void work_translated(job_t* j, buffer_t in, buffer_t work, uint32_t first_ea, uint32_t second_ea)
{
    spu_context* const ctx = j->c;
    const u128 r1 = ctx->gpr[1];
    const uint32_t frame = r1._u32[0];                              /* main's */
    ls_put_quad(ctx, frame + 0x20, _mm_setr_epi32((int)in.tag, (int)in.lsa, (int)work.tag, (int)work.lsa));
    ls_put_quad(ctx, frame + 0x30, _mm_setr_epi32((int)in.tag, (int)first_ea, (int)in.tag, (int)second_ea));
    ctx->gpr[3] = spu_il(2);
    ctx->gpr[4] = spu_ai(r1, 0x20);
    ctx->gpr[5] = spu_il(2);
    ctx->gpr[6] = spu_ai(r1, 0x30);
    call(j, WORK, WORK_BACK);
    ctx->gpr[1] = r1;
}

static int traffic_job(spu_context* ctx)
{
    if (ctx->gpr[4]._u32[0]) return 0;                              /* the original stops the SPU then */
    if (ls_u32(ctx, LS_WORK) != WORK) return 0;
    if ((g_spu_jobrec_mode & SPU_JOBREC_RECORD) || fx_ps3_wanted()) return 0;     /* a recording is what the PS3's code does */
    job_t job = { .c = ctx, .ls = ctx->ls, .exact = (g_spu_jobrec_mode & (SPU_JOBREC_RECORD | SPU_JOBREC_REPLAY)) != 0,
                  .sp = ctx->gpr[1]._u32[0] }, *const j = &job;
    const uint32_t sp = j->sp;
    const u128 r0 = ctx->gpr[0], r1 = ctx->gpr[1];

    /* the start-up code */
    ls_put_quad(ctx, sp + 16, spu__xl(r0));
    const u128 t0 = spu_rdch(ctx, SPU_RdDec);
    const u128 manager = ctx->gpr[3];
    ls_put_quad(ctx, LS_MANAGER, spu__xl(manager));
    const u128 before = spu_sf(spu_rdch(ctx, SPU_RdDec), t0);

    /* main */
    ls_put_quad(ctx, sp - 96, spu__xl(r1));                         /* the back chain */
    ls_put_quad(ctx, sp - 96 - 128, spu__xl(spu_ai(r1, -96)));
    ctx->gpr[1] = spu_ai(r1, -96 - 128);
    const uint32_t arguments = rd32(j, manager._u32[0] + M_JOB), first_ea = rd32(j, arguments + 8), second_ea = rd32(j, arguments + 12);
    const buffer_t in = job_buffer(j, 0, 1, 0x6F30), work = job_buffer(j, 1, 0, 0x6F70);
    ls_put_quad(ctx, LS_STARTED, _mm_set1_epi32(1));
    ctx->int_enable = 0;
    ctx->gpr[3] = spu_ai(manager, M_READY);
    call(j, rd32(j, manager._u32[0] + M_READY), 0x6FA8);
    window(j, 0x6FB0);

    uint32_t cars, lights;
    uint32_t end = in.lsa < STORE_END && work.lsa < 0x3E000u ? traffic_in_store(ctx->ls, in.lsa, &cars, &lights) : 0;
    if (unlikely(!end)) end = leave_out(ctx->ls, in.lsa, &cars, &lights);
    if (likely(end)) {
        const uint32_t lights_at = end - lights * LIGHT, cars_at = lights_at - cars * CAR;
        if (cars) put(j, cars_at, first_ea, cars * CAR, in.tag, (end + 7) & ~7u);
        if (lights) command(j, lights_at, cars ? second_ea : first_ea, lights * LIGHT, in.tag, 0x20);
        spu_native_dead_ls(in.lsa, cars_at);
    } else {
        start_up(j, sp - 96 - 128 - 256);
        work_translated(j, in, work, first_ea, second_ea);
    }

    /* the end of the start-up code: the time it took itself */
    const u128 t1 = spu_rdch(ctx, SPU_RdDec);
    const u128 after = spu_sf(spu_rdch(ctx, SPU_RdDec), t1);
    ctx->gpr[3] = spu_a(before, after);
    ctx->gpr[0] = r0;
    ctx->gpr[1] = r1;
    ctx->int_enable = 0;
    spu_native_dead_ls(LS_VARIABLES, LS_VARIABLES_END);
    spu_native_dead_ls(LS_RANDOM, LS_RANDOM + 16);
    spu_native_dead_ls(work.lsa, work.lsa + BOARD_SIZE);
    spu_native_dead_ls(sp > 0x1000u ? sp - 0x1000u : 0, sp & ~15u);
    return 1;
}

SPU_NATIVE(jobmod_c4539324c102_ebac8, 0xFAC8, traffic_job)
