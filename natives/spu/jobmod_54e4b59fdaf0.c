/* jobmod_54e4b59fdaf0.c -- the avoidance job: people on their way step aside for each other and for obstacles.
 *
 * WHAT THE JOB DOES
 * Buffer set 0 holds up to 230 people (208 bytes each: where they are, the velocity they want) and behind them the obstacles
 * (cars, barriers: a convex outline on the ground, a box, and the matrices for how the obstacle moves within a time T). The job
 *
 *   1. gives each person the time it looks ahead, the box around the way it goes in that time, and the braking that its speed
 *      allows; and each obstacle the box around its own movement;
 *   2. ten times over: pulls every velocity a tenth of the way back to the wanted one; for each two people whose boxes meet, finds
 *      how close they come to each other and pushes both aside if that is too close; for each person and obstacle whose boxes meet,
 *      cuts the way with the outline and pushes the person out; adds the pushes, holds the result to the person's highest speed and
 *      makes its box anew;
 *   3. turns each velocity into the one with which the person can still stop at the end of its way;
 *   4. sends the people back to where parameter 2 says.
 *
 * WHAT RUNS WHEN
 *   run            the whole job on the game's memory (njob.h). It declines only on what cannot be: more people or obstacles than
 *                  there is room for, outlines of more than 16 corners, records that end outside of the buffer, coordinates that
 *                  are no numbers, memory that is not there.
 *   avoidance_job  0x6128, the translated job's entry, with the same core: when run() has declined or is off (PS3_PC_FX without
 *                  `people`, fx_pc.h). What the core does not take is handed to the translated 0x5760. PS3_SPU_NATIVE=0: the
 *                  translated code does everything.
 *
 * HOW IT IS FAST
 *   - Nearly all of the PS3's time went into comparing boxes: 25 people and 30 obstacles make 10,000 pairs in the ten rounds, of
 *     which about 90 meet. Nobody gets faster than its highest speed, so one box around all ways a person could take holds for all
 *     rounds: each pair is looked at once (eight at a time), and only those few that could ever meet are kept.
 *   - A pair that had nothing to do with each other is not looked at again until one of the two has changed its velocity.
 *   - When a round changes nobody's velocity, the rounds left would not either: they are not done.
 *   - What depends on an obstacle alone (its edges' normals, the way of its corners) is computed once, when the first person comes
 *     near. Edges and corners are taken four at a time.
 *
 * WHAT DIFFERS FROM THE PS3
 * Quotients and roots are the PC's own, right to the last digit; the PS3's were off by one or two of them. All else is computed in the
 * same order and cut off the same way, so that two people who meet head-on step to the same sides. A velocity differs by about one
 * part in a million: far below 1/1000 mm in a step. Where many push each other the ten rounds can make much of that, and somebody
 * steps to the other side: less often than when the PS3's own numbers are changed by one last digit.
 */
#include "fx_check.h"

void spu_indirect_branch(spu_context* ctx);

#define likely(x)   __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)
#define INLINE      static inline __attribute__((always_inline))
#define COLD        static __attribute__((noinline, cold))

/* ------------------------------------------------------------------------------------------------------------------ */
/* Layouts                                                                                                             */
/* ------------------------------------------------------------------------------------------------------------------ */
enum {
    /* buffer 0 */
    H_CLEARANCE     = 0x00,      /* float: how far from each other people want to be */
    H_PEOPLE        = 0x04,
    H_OBSTACLES     = 0x08,
    HEADER          = 0x10,

    /* a person */
    PERSON          = 208,
    P_ID            = 0x00,
    P_COMPANION     = 0x08,      /* the id of someone it does not avoid */
    P_YIELDS        = 0x0C,      /* u8: it steps aside */
    P_AVOIDED       = 0x0D,      /* u8: others step aside for it */
    P_SPEED         = 0x10,      /* the highest speed */
    P_BRAKING       = 0x14,
    P_AHEAD         = 0x18,      /* out: the time it looks ahead */
    P_STOPPING      = 0x1C,      /* out: the braking to stop within that time */
    P_TOP           = 0x20,      /* z of its top */
    P_PLACE         = 0x30,
    P_WANTED        = 0x70,      /* velocities: the wanted one */
    P_VELOCITY      = 0x80,      /* out: the one after the ten rounds */
    P_PUSH          = 0x90,      /* out: the last round's change */
    P_RESULT        = 0xA0,      /* out */
    P_BOX_MIN       = 0xB0,      /* out */
    P_BOX_MAX       = 0xC0,      /* out */

    /* an obstacle */
    O_MIN           = 0x00,
    O_MAX           = 0x10,
    O_CORNERS       = 0x20,
    O_DURATION      = 0x2C,      /* float: T */
    O_SIZE          = 0x30,      /* bytes to the next obstacle */
    O_FORWARD       = 0x40,      /* matrix: a point of it now -> after T */
    O_BACK          = 0x80,      /* and the inverse */
    O_OUTLINE       = 0xC0,      /* {x, y} each */

    PEOPLE_MAX      = 230,       /* what the PS3's buffer can hold */
    OBSTACLES_MAX   = 256,
    CORNERS_MAX     = 16,
    ROUNDS          = 10,

    /* the translated job's own data */
    LS_WORK         = 0x6380,    /* the address of the work function */
    LS_MANAGER      = 0x64B0,    /* the job manager's table (the job's argument) */
    LS_STARTED      = 0x64C0,
    LS_CLEARED      = 0x64D0,    /* variables of the start-up code, never read */
    LS_CLEARED_END  = 0x68D0,
    LS_BI_R0        = 0x4188,    /* a lone `bi r0` of the module (the end of its PUT, 0x4030) */
    WORK            = 0x5760,    /* what LS_WORK holds, and where main's call of it returns to */
    WORK_BACK       = 0x461C,

    /* the manager's table */
    M_JOB           = 0x20,      /* -> the job's 32 bytes of arguments */
    M_BUFFER        = 0x34,      /* a buffer of the job: {tag, address} */
    M_READY         = 0x44,      /* the buffers are taken, the next job may load */

    DMA_LIST        = 0xBB70,    /* where the list of the PUT is made, in buffer 0 */
    BUFFER_END      = 0xBB90,
    WORK_BOX        = 48,        /* the SPU code's box of an obstacle, in buffer 1 */
};

/* ------------------------------------------------------------------------------------------------------------------ */
/* Arithmetic                                                                                                          */
/* ------------------------------------------------------------------------------------------------------------------ */
#define NO_LENGTH 1.0e-30f          /* a length squared */
#define NO_WAY    1.0e-4f           /* a length squared */

INLINE float x_of(__m128 v) { return _mm_cvtss_f32(v); }
INLINE __m128 xy(__m128 v)  { return _mm_blend_ps(v, _mm_setzero_ps(), 12); }
INLINE __m128 xyw(__m128 v) { return _mm_blend_ps(v, _mm_setzero_ps(), 4); }
/* x x' + y y'; and + z z' */
INLINE float dot2(__m128 a, __m128 b) { const __m128 p = _mm_mul_ps(a, b); return x_of(_mm_add_ss(p, _mm_movehdup_ps(p))); }
INLINE float dot3(__m128 a, __m128 b)
{
    const __m128 p = _mm_mul_ps(a, b);
    return x_of(_mm_add_ss(_mm_add_ss(p, _mm_movehdup_ps(p)), _mm_movehl_ps(p, p)));
}
/* 1 / x; for 0 the greatest number */
INLINE float over(float x) { return x != 0.0f ? 1.0f / x : 0x1.fffffep127f; }
/* ones where a word is no number */
INLINE __m128i no_number(__m128 v) { return _mm_cmpgt_epi32(_mm_and_si128(_mm_castps_si128(v), _mm_set1_epi32(0x7FFFFFFF)), _mm_set1_epi32(0x7F7FFFFF)); }

/* ------------------------------------------------------------------------------------------------------------------ */
/* People                                                                                                              */
/* ------------------------------------------------------------------------------------------------------------------ */
typedef struct {
    __m128 place, wanted, velocity;
    __m128 pull, push;                          /* a tenth of the way to `wanted`; that and the pushes of this round */
    __m128 min, max;
    float ahead, top, speed, stopping;
    uint32_t id, companion;
    uint8_t yields, avoided;
    uint8_t at_rest;                            /* without a push the next round leaves the velocity as it is */
    uint8_t moved;                              /* the last round has changed its velocity */
    uint32_t pairs_end, near_end;               /* its pairs begin where the person's before it end */
} person_t;

/* two people who could meet, and how much of the push each one takes */
typedef struct { uint16_t other; uint8_t quiet, shares; } pair_t;       /* quiet: they had nothing to do with each other */
enum { A_ALONE, B_ALONE, BOTH };
/* The one that takes the push alone leaves a trace of it to the other one: the PS3's 1 / 1 is a little less than 1. That is kept,
 * for it can be seen: two who stand too close to each other have no way to step aside from, until such a trace gives them one. */
static const float share_a[3] = { 0x1.fffffep-1f, 0.0f, 0x1.fffffep-2f }, share_b[3] = { 0x1p-24f, 1.0f, 0.5f };
typedef struct { uint16_t obstacle; uint8_t quiet; } near_t;

/* The box around the way that a person goes in the time it looks ahead, up to its top, `clearance` wider. */
INLINE void make_box(person_t* p, __m128 clearance)
{
    const __m128 end = _mm_insert_ps(fx_mad(fx_all(p->ahead), p->velocity, p->place), _mm_set_ss(p->top), 0x20);
    p->max = _mm_add_ps(_mm_max_ps(end, p->place), clearance);
    p->min = _mm_sub_ps(_mm_min_ps(end, p->place), clearance);
}
INLINE int boxes_meet(__m128 min_a, __m128 max_a, __m128 min_b, __m128 max_b)
{
    return (_mm_movemask_ps(_mm_and_ps(_mm_cmpgt_ps(max_a, min_b), _mm_cmpgt_ps(max_b, min_a))) & 7) == 7;
}

INLINE void make_pull(person_t* p)
{
    p->pull = _mm_mul_ps(xyw(_mm_sub_ps(p->wanted, p->velocity)), fx_all(0x1.999998p-4f));      /* 1/10 */
}

/* returns ones where it has something that is no number */
static __m128i read_person(person_t* p, const uint8_t* from, __m128 clearance)
{
    p->id = fx_u32(from + P_ID);
    p->companion = fx_u32(from + P_COMPANION);
    p->yields = from[P_YIELDS];
    p->avoided = from[P_AVOIDED];
    p->speed = fx_f32(from + P_SPEED);
    p->top = fx_f32(from + P_TOP);
    p->place = fx_vec(from + P_PLACE);
    p->wanted = fx_vec(from + P_WANTED);
    p->velocity = p->wanted;
    p->at_rest = 0;
    p->moved = 1;

    /* the time to stop, but 15 / sqrt(speed + 100) at least */
    const float now = fx_root(dot2(p->wanted, p->wanted)), braking = fx_f32(from + P_BRAKING);
    const float stop = p->speed * over(braking), least = 15.0f / fx_root(now + 100.0f);
    p->ahead = least > stop ? least : stop;
    p->stopping = now * 0.5f / p->ahead;
    make_box(p, clearance);
    make_pull(p);
    return _mm_or_si128(no_number(_mm_setr_ps(p->speed, p->top, braking, 0)), _mm_and_si128(_mm_or_si128(no_number(p->place), no_number(p->wanted)), _mm_setr_epi32(-1, -1, -1, 0)));
}

/* Two people whose boxes meet: how close do they come? If it is closer than `clearance`, each is pushed to its side, at a right
 * angle to the way they go relative to each other. Returns 0 if they do not come that close. */
static int part_people(person_t* a, person_t* b, uint32_t shares, float clearance)
{
    /* b seen from a: now, and after the shorter of the two times */
    const float t = a->ahead > b->ahead ? b->ahead : a->ahead;
    const __m128 now = xy(_mm_sub_ps(b->place, a->place));
    const __m128 then = xy(_mm_sub_ps(fx_mad(b->velocity, fx_all(t), b->place), fx_mad(a->velocity, fx_all(t), a->place)));
    const __m128 way = _mm_sub_ps(then, now);

    /* the point of that way that is closest to a */
    const float length2 = dot2(way, way);
    float at = 0.0f;
    if (length2 >= NO_WAY) {
        at = -dot2(now, way) / length2;
        at = at > 1.0f ? 1.0f : at > 0.0f ? at : 0.0f;
    }
    const __m128 closest = fx_mad(way, fx_all(at), now);
    const float distance = fx_root(dot2(closest, closest));
    if (distance > clearance) return 0;

    __m128 side = _mm_setzero_ps();
    if (length2 > NO_LENGTH) {                                      /* (y, -x) */
        const __m128 turned = _mm_xor_ps(_mm_shuffle_ps(way, way, _MM_SHUFFLE(3, 2, 0, 1)), _mm_setr_ps(0.0f, -0.0f, 0.0f, 0.0f));
        side = _mm_mul_ps(turned, fx_all(1.0f / fx_root(length2)));
    }
    if (dot2(side, now) > 0.0f) side = _mm_xor_ps(side, fx_all(-0.0f));     /* away from b */
    const __m128 push = _mm_mul_ps(fx_all((clearance - distance) * 0.5f), side);
    const float hurry = over(t);
    a->push = fx_mad(fx_all(hurry * share_a[shares]), push, a->push);
    b->push = fx_mad(fx_all(-(hurry * share_b[shares])), push, b->push);
    return 1;
}

/* The end of a round: the push is added, the result held to the highest speed. Returns 1 if the velocity, and so the box, is
 * another one now. */
INLINE int move_on(person_t* p, __m128 clearance)
{
    const __m128i push = _mm_castps_si128(p->push);
    if (p->at_rest && _mm_testz_si128(push, push)) return 0;        /* v + 0 = v */
    __m128 v = _mm_add_ps(p->velocity, p->push);
    const float length2 = dot3(v, v);
    p->at_rest = 1;
    if (length2 > p->speed * p->speed) {
        v = _mm_mul_ps(fx_all(p->speed / fx_root(length2)), v);
        p->at_rest = 0;
    }
    const int changed = _mm_movemask_epi8(_mm_cmpeq_epi32(_mm_castps_si128(v), _mm_castps_si128(p->velocity))) != 0xFFFF;
    p->velocity = v;
    if (!changed) return 0;
    make_box(p, clearance);
    make_pull(p);
    return 1;
}

static void write_person(const person_t* p, uint8_t* to)
{
    /* the velocity with which the way ahead is just long enough to brake: sqrt(2 stopping way) */
    const __m128 way = _mm_mul_ps(p->velocity, fx_all(p->ahead));
    const float length = fx_root(dot2(way, way));
    const __m128 result = length > 0.0f ? _mm_mul_ps(fx_all(fx_root(2.0f * p->stopping * length) / length), way) : _mm_setzero_ps();
    fx_putf(to + P_AHEAD, p->ahead);
    fx_putf(to + P_STOPPING, p->stopping);
    fx_put_vec(to + P_VELOCITY, p->velocity);
    fx_put_vec(to + P_PUSH, p->push);
    fx_put_vec(to + P_RESULT, result);
    fx_put_vec(to + P_BOX_MIN, p->min);
    fx_put_vec(to + P_BOX_MAX, p->max);
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Obstacles                                                                                                           */
/* ------------------------------------------------------------------------------------------------------------------ */
enum { GROUPS = CORNERS_MAX / 4 };

/* What the pushes need of an obstacle. */
typedef struct {
    float duration, per_duration;               /* T, 1 / T */
    __m128 middle;                              /* of its box; w = 1 */
    fx_place back;
    uint32_t groups;                            /* of four corners */
    __m128 nx[GROUPS], ny[GROUPS], d[GROUPS];   /* its edges: outside is n . p >= d */
    __m128 corner_x[GROUPS], corner_y[GROUPS], way_x[GROUPS], way_y[GROUPS];     /* and how far a corner moves in T */
} known_t;

INLINE __m128 absolute(__m128 v) { return _mm_andnot_ps(fx_all(-0.0f), v); }

/* The box around an obstacle now and after T, a little wider. Returns ones where something is no number. */
INLINE __m128i obstacle_box(const uint8_t* o, __m128* box_min, __m128* box_max)
{
    const __m128 min = fx_vec(o + O_MIN), max = fx_vec(o + O_MAX);
    const __m128 middle = _mm_mul_ps(_mm_add_ps(min, max), fx_all(0.5f)), half = _mm_sub_ps(max, middle);
    const fx_place m = fx_columns(o + O_FORWARD);
    const __m128 centre = fx_placed(&m, middle);
    const __m128 reach = fx_mad(FX_ALL(half, 2), absolute(m.z), fx_mad(FX_ALL(half, 0), absolute(m.x), _mm_mul_ps(FX_ALL(half, 1), absolute(m.y))));
    const __m128 wider = _mm_setr_ps(1.0f, 1.0f, 200.0f, 200.0f);
    *box_max = _mm_add_ps(_mm_max_ps(_mm_add_ps(centre, reach), max), wider);
    *box_min = _mm_sub_ps(_mm_min_ps(_mm_sub_ps(centre, reach), min), wider);
    const __m128i a = _mm_or_si128(_mm_or_si128(no_number(m.x), no_number(m.y)), _mm_or_si128(no_number(m.z), no_number(m.t)));
    return _mm_and_si128(_mm_or_si128(a, _mm_or_si128(no_number(min), no_number(max))), _mm_setr_epi32(-1, -1, -1, 0));
}

static __attribute__((noinline)) void prepare_obstacle(known_t* k, const uint8_t* o)
{
    const uint32_t corners = fx_u32(o + O_CORNERS);
    const __m128 one = fx_all(1.0f);
    k->groups = (corners + 3) / 4;
    k->duration = fx_f32(o + O_DURATION);
    /* The game's T is 0.5 and its inverse exactly 2, but the PS3 had one digit less. That is kept: with it the end of a way lies one
     * digit of a coordinate short (1/128 far from the map's middle), and by a short way's direction that much is seen in the push. */
    k->per_duration = fx_float(fx_bits(over(k->duration)) - 1);
    k->middle = _mm_mul_ps(_mm_add_ps(_mm_blend_ps(fx_vec(o + O_MIN), one, 8), _mm_blend_ps(fx_vec(o + O_MAX), one, 8)), fx_all(0.5f));
    k->back = fx_columns(o + O_BACK);

    const fx_place m = fx_columns(o + O_FORWARD);
    float x[CORNERS_MAX + 4], y[CORNERS_MAX + 4];                                   /* [0] = the last corner, then all of them */
    for (uint32_t i = 0; i < CORNERS_MAX + 3 && corners; i++) {                     /* (behind the last one: that one again) */
        const uint8_t* const c = o + O_OUTLINE + 8 * (i < corners ? i : corners - 1);
        x[i + 1] = fx_f32(c);
        y[i + 1] = fx_f32(c + 4);
    }
    if (corners) { x[0] = x[corners]; y[0] = y[corners]; }
    for (uint32_t g = 0; g < k->groups; g++) {
        const uint32_t i = 4 * g;
        const __m128 px = _mm_loadu_ps(x + i), py = _mm_loadu_ps(y + i), cx = _mm_loadu_ps(x + i + 1), cy = _mm_loadu_ps(y + i + 1);
        /* the edge turned by a right angle and made one unit long */
        const __m128 nx = _mm_sub_ps(cy, py), ny = _mm_sub_ps(px, cx);
        const __m128 length2 = _mm_add_ps(_mm_mul_ps(nx, nx), _mm_mul_ps(ny, ny)), is_long = _mm_cmpgt_ps(length2, _mm_setzero_ps());
        const __m128 r = _mm_div_ps(one, _mm_sqrt_ps(_mm_blendv_ps(one, length2, is_long)));
        const __m128 ux = _mm_mul_ps(nx, r), uy = _mm_mul_ps(ny, r);
        /* lanes without an edge: everything is inside */
        const __m128 there = _mm_castsi128_ps(_mm_cmpgt_epi32(_mm_set1_epi32((int32_t)(corners - i)), _mm_setr_epi32(0, 1, 2, 3)));
        k->nx[g] = _mm_and_ps(ux, there);
        k->ny[g] = _mm_and_ps(uy, there);
        k->d[g] = _mm_blendv_ps(one, _mm_add_ps(_mm_mul_ps(px, ux), _mm_mul_ps(py, uy)), there);

        k->corner_x[g] = cx; k->corner_y[g] = cy;
#define WAY(lane, from) _mm_sub_ps(_mm_add_ps(fx_mad(FX_ALL(m.y, lane), cy, _mm_mul_ps(FX_ALL(m.x, lane), cx)), FX_ALL(m.t, lane)), from)
        k->way_x[g] = WAY(0, cx);
        k->way_y[g] = WAY(1, cy);
#undef WAY
    }
}

/* Does the way from a to b go through the outline? */
INLINE int crosses(const known_t* k, __m128 a, __m128 b)
{
    const __m128 ax = FX_ALL(a, 0), ay = FX_ALL(a, 1), bx = FX_ALL(b, 0), by = FX_ALL(b, 1), zero = _mm_setzero_ps(), one = fx_all(1.0f);
    __m128 first = zero, last = one;                                /* the part of the way that is inside */
    for (uint32_t g = 0; g < k->groups; g++) {
        const __m128 b_side = _mm_sub_ps(_mm_add_ps(_mm_mul_ps(k->nx[g], bx), _mm_mul_ps(k->ny[g], by)), k->d[g]);
        const __m128 a_side = _mm_sub_ps(_mm_add_ps(_mm_mul_ps(k->nx[g], ax), _mm_mul_ps(k->ny[g], ay)), k->d[g]);
        const __m128 a_in = _mm_cmplt_ps(a_side, zero), b_in = _mm_cmplt_ps(b_side, zero);
        if (_mm_movemask_ps(_mm_or_ps(a_in, b_in)) != 15) return 0;                 /* all of the way outside of an edge */
        const __m128 cut = _mm_xor_ps(a_in, b_in);
        if (!_mm_movemask_ps(cut)) continue;
        const __m128 t = _mm_div_ps(a_side, _mm_blendv_ps(one, _mm_sub_ps(a_side, b_side), cut));
        last = _mm_min_ps(last, _mm_blendv_ps(one, t, _mm_and_ps(cut, a_in)));
        first = _mm_max_ps(first, _mm_blendv_ps(zero, t, _mm_and_ps(cut, b_in)));
    }
    return fx_least(last) > fx_most(first);
}

/* A person whose box meets an obstacle's: if its way goes through the outline (seen from the obstacle, which moves too), it is
 * pushed off along the line from the obstacle's middle to the closest point of the way, half as far as the outline reaches there.
 * Returns 0 if it does not. */
static int part_from_obstacle(person_t* p, const known_t* k)
{
    const float time = p->ahead > k->duration ? k->duration : p->ahead;             /* the shorter one */
    const __m128 there = fx_placed(&k->back, fx_mad(p->velocity, fx_all(k->duration), p->place));
    const __m128 end = fx_mad(_mm_sub_ps(there, p->place), fx_all(k->per_duration * time), p->place);
    if (!crosses(k, p->place, end)) return 0;

    const __m128 way = xyw(_mm_sub_ps(end, p->place)), to_middle = xyw(_mm_sub_ps(k->middle, p->place));
    const float length2 = dot2(way, way), at = length2 >= NO_WAY ? dot2(to_middle, way) / length2 : 0.0f;
    const __m128 closest = fx_mad(way, fx_all(at), p->place), off = xyw(_mm_sub_ps(closest, k->middle));
    const float off2 = dot2(off, off);
    const __m128 out = off2 > NO_LENGTH ? _mm_mul_ps(off, fx_all(1.0f / fx_root(off2))) : _mm_setzero_ps();

    const __m128 cx = FX_ALL(closest, 0), cy = FX_ALL(closest, 1), ox = FX_ALL(out, 0), oy = FX_ALL(out, 1), when = fx_all(at);
    __m128 reach = _mm_setzero_ps();
    for (uint32_t g = 0; g < k->groups; g++) {
        const __m128 x = _mm_sub_ps(fx_mad(k->way_x[g], when, k->corner_x[g]), cx), y = _mm_sub_ps(fx_mad(k->way_y[g], when, k->corner_y[g]), cy);
        reach = _mm_max_ps(reach, _mm_add_ps(_mm_mul_ps(x, ox), _mm_mul_ps(y, oy)));
    }
    p->push = fx_mad(fx_all(over(time)), _mm_mul_ps(fx_all(fx_most(reach) * 0.5f), out), p->push);
    return 1;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The work                                                                                                            */
/* ------------------------------------------------------------------------------------------------------------------ */
/* Boxes, one array for each of the six sides */
enum { BOXES = OBSTACLES_MAX + 8 };
typedef struct { float min[3][BOXES], max[3][BOXES]; } boxes_t;
typedef struct {
    person_t person[PEOPLE_MAX];
    pair_t pair[PEOPLE_MAX * (PEOPLE_MAX - 1) / 2];         /* by the first of the two, then by the other */
    near_t near[PEOPLE_MAX * OBSTACLES_MAX];                /* by person */
    boxes_t reach, boxes;                                   /* around all ways that a person could take; the obstacles' */
    __m128 box_min[OBSTACLES_MAX], box_max[OBSTACLES_MAX];
    const uint8_t* at[OBSTACLES_MAX];
    uint8_t is_known[OBSTACLES_MAX];
    known_t known[OBSTACLES_MAX];
    uint8_t out[PEOPLE_MAX * PERSON];
    uint8_t seam[(HEADER + PEOPLE_MAX * PERSON + 0x4000 + 63) & ~63];       /* an input that lies in several pieces */
} work_t;
static work_t* get_work(void)
{
    static FX_TLS work_t* work;
    if (!work) work = (work_t*)_mm_malloc(sizeof *work, 64);
    return work;
}

INLINE void set_box(boxes_t* set, uint32_t i, __m128 min, __m128 max)
{
    float a[4], b[4];
    _mm_storeu_ps(a, min);
    _mm_storeu_ps(b, max);
    for (int k = 0; k < 3; k++) { set->min[k][i] = a[k]; set->max[k][i] = b[k]; }
}
/* which of the eight boxes from `at` on meet that box? */
INLINE uint32_t meeting(const boxes_t* set, uint32_t at, const f8 min[3], const f8 max[3])
{
    f8 all = f8_and(f8_gt(f8_load(set->max[0] + at), min[0]), f8_gt(max[0], f8_load(set->min[0] + at)));
    for (int k = 1; k < 3; k++) all = f8_and(all, f8_and(f8_gt(f8_load(set->max[k] + at), min[k]), f8_gt(max[k], f8_load(set->min[k] + at))));
    return f8_mask(all);
}

/* What could ever meet: every pair of people of whom one steps aside for the other, every person and obstacle. */
static void find_pairs(work_t* w, uint32_t people, uint32_t obstacles, float clearance)
{
    for (uint32_t i = 0; i < people; i++) {
        const person_t* const p = &w->person[i];
        /* nobody gets faster than it wants to be now or than its highest speed */
        const float now = fx_root(dot2(p->wanted, p->wanted)), fastest = now > p->speed ? now : p->speed;
        const float reach = fastest * p->ahead * 1.001f + clearance + 1.0f;
        const __m128 r = _mm_setr_ps(reach, reach, 0, 0);
        const __m128 end = _mm_insert_ps(p->place, _mm_set_ss(p->top), 0x20);
        set_box(&w->reach, i, _mm_sub_ps(_mm_min_ps(end, p->place), r), _mm_add_ps(_mm_max_ps(end, p->place), r));
    }
    uint32_t pairs = 0, near = 0;
    for (uint32_t i = 0; i < people; i++) {
        person_t* const p = &w->person[i];
        f8 min[3], max[3];
        for (int k = 0; k < 3; k++) { min[k] = f8_all(w->reach.min[k][i]); max[k] = f8_all(w->reach.max[k][i]); }
        for (uint32_t at = (i + 1) & ~7u; at < people; at += 8) {
            uint32_t m = meeting(&w->reach, at, min, max);
            if (at <= i) m &= ~0u << (i + 1 - at);
            if (people - at < 8) m &= ~(~0u << (people - at));
            for (; m; m &= m - 1) {
                const uint32_t o = at + (uint32_t)__builtin_ctz(m);
                const person_t* const b = &w->person[o];
                if (p->id == b->companion || p->companion == b->id) continue;
                const int a_yields = p->yields && b->avoided, b_yields = b->yields && p->avoided;
                if (!a_yields && !b_yields) continue;
                w->pair[pairs++] = (pair_t){ (uint16_t)o, 0, (uint8_t)(a_yields ? b_yields ? BOTH : A_ALONE : B_ALONE) };
            }
        }
        p->pairs_end = pairs;
        for (uint32_t at = 0; at < obstacles; at += 8) {
            uint32_t m = meeting(&w->boxes, at, min, max);
            if (obstacles - at < 8) m &= ~(~0u << (obstacles - at));
            for (; m; m &= m - 1) w->near[near++] = (near_t){ (uint16_t)(at + (uint32_t)__builtin_ctz(m)), 0 };
        }
        p->near_end = near;
    }
}

/* One round; returns how many have changed their velocity. */
static uint32_t one_round(work_t* w, uint32_t people, __m128 clearance)
{
    const float wide = x_of(clearance);
    for (uint32_t i = 0; i < people; i++) w->person[i].push = w->person[i].pull;
    uint32_t n = 0, k = 0;
    for (uint32_t i = 0; i < people; i++) {
        person_t* const p = &w->person[i];
        for (; n < p->pairs_end; n++) {
            pair_t* const pair = &w->pair[n];
            person_t* const b = &w->person[pair->other];
            if (pair->quiet && !(p->moved | b->moved)) continue;
            pair->quiet = !boxes_meet(p->min, p->max, b->min, b->max) || !part_people(p, b, pair->shares, wide);
        }
        for (; k < p->near_end; k++) {
            near_t* const near = &w->near[k];
            const uint32_t o = near->obstacle;
            if (near->quiet && !p->moved) continue;
            near->quiet = 1;
            if (!boxes_meet(p->min, p->max, w->box_min[o], w->box_max[o])) continue;
            if (!w->is_known[o]) { prepare_obstacle(&w->known[o], w->at[o]); w->is_known[o] = 1; }
            near->quiet = !part_from_obstacle(p, &w->known[o]);
        }
    }
    uint32_t changed = 0;
    for (uint32_t i = 0; i < people; i++) changed += w->person[i].moved = (uint8_t)move_on(&w->person[i], clearance);
    return changed;
}

/* The people behind the header of `in` (`size` bytes) to w->out; 0 = something is not as expected. */
static int step_aside(work_t* w, const uint8_t* in, uint32_t size)
{
    if (size < HEADER) return 0;
    const uint32_t people = fx_u32(in + H_PEOPLE), obstacles = fx_u32(in + H_OBSTACLES);
    if (people > PEOPLE_MAX || obstacles > OBSTACLES_MAX || HEADER + people * PERSON > size) return 0;
    if (!people) return 1;

    __m128i strange = no_number(fx_all(fx_f32(in + H_CLEARANCE)));
    uint32_t at = HEADER + people * PERSON;
    for (uint32_t i = 0; i < obstacles; i++) {
        if (at > size || size - at < O_OUTLINE) return 0;
        const uint8_t* const o = in + at;
        const uint32_t corners = fx_u32(o + O_CORNERS), step = fx_u32(o + O_SIZE);
        if (corners > CORNERS_MAX || size - at < O_OUTLINE + corners * 8 || (step & 15) || step > 0x40000u) return 0;
        w->at[i] = o;
        w->is_known[i] = 0;
        strange = _mm_or_si128(strange, obstacle_box(o, &w->box_min[i], &w->box_max[i]));
        set_box(&w->boxes, i, w->box_min[i], w->box_max[i]);
        at += step;
    }
    const __m128 clearance = _mm_insert_ps(fx_all(fx_f32(in + H_CLEARANCE)), _mm_setzero_ps(), 0x24);     /* z: 0 */
    memcpy(w->out, in + HEADER, people * PERSON);
    for (uint32_t i = 0; i < people; i++) strange = _mm_or_si128(strange, read_person(&w->person[i], w->out + i * PERSON, clearance));
    if (!_mm_testz_si128(strange, strange)) return 0;

    find_pairs(w, people, obstacles, x_of(clearance));
    for (uint32_t round = 0; round < ROUNDS && one_round(w, people, clearance); round++) {}
    for (uint32_t i = 0; i < people; i++) write_person(&w->person[i], w->out + i * PERSON);
    return 1;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* For the check (fx_check.h)                                                                                          */
/* ------------------------------------------------------------------------------------------------------------------ */
#define PEOPLE_REL 2e-6f
#define PEOPLE_ABS 0.05f
static const fx_field s_marks[] = { { P_AHEAD, 8, FX_FLOAT }, { P_VELOCITY, 80, FX_FLOAT } };
/* In a crowd the ten rounds make much of little: a last digit can send somebody to the other side. Is it so here? Then the PS3's result
 * may be another one, and both are right. (w->out is not the result afterwards.) */
FX_COLD int hangs_on_digits(work_t* w, const uint8_t* in, uint32_t size, const uint8_t* marks)
{
    enum { TIMES = 8 };
    const uint32_t people = fx_u32(in + H_PEOPLE), bytes = people * PERSON;
    uint8_t* const own = (uint8_t*)malloc(size + bytes);
    uint32_t seed = fx_u32(in + H_PEOPLE), hangs = !own;
    for (int k = 0; k < TIMES && !hangs; k++) {
        memcpy(own, in, size);
        for (uint32_t i = 0; i < people && k; i++) {
            uint8_t* const p = own + HEADER + i * PERSON;
            fx_jitter(p + P_SPEED, 2, &seed);
            fx_jitter(p + P_PLACE, 2, &seed);
            fx_jitter(p + P_WANTED, 2, &seed);
        }
        hangs = !step_aside(w, own, size);
        if (!k) memcpy(own + size, w->out, bytes);
        else for (uint32_t i = 0; i < people; i++) {                        /* (what is only handed on was moved, too) */
            const uint8_t* const first = own + size + i * PERSON;
            memcpy(w->out + i * PERSON, first, P_AHEAD);
            memcpy(w->out + i * PERSON + P_TOP, first + P_TOP, P_VELOCITY - P_TOP);
        }
        hangs = hangs || !fx_is_same(own + size, w->out, bytes, marks, PEOPLE_REL, 0.3f * PEOPLE_ABS);
    }
    free(own);
    return (int)hangs;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The job on the game's memory                                                                                        */
/* ------------------------------------------------------------------------------------------------------------------ */
static int run_people(wws_njob* nj, work_t* w)
{
    fx_input in;
    if (!nj->params || nj->params_len < 12) return fx_decline(nj, FX_PARAMS, 0, nj->params_len);
    const uint32_t result = fx_u32(nj->params + 8);
    if (!fx_open(&in, nj, 0)) return 0;
    const uint8_t* const from = fx_see(&in, 0, in.size, w->seam, sizeof w->seam);
    if (!from || (result & 15u)) return fx_decline(nj, FX_ADDRESS, result, in.size);
    const uint32_t people = in.size >= HEADER ? fx_u32(from + H_PEOPLE) : 0;
    uint8_t* const m = people <= PEOPLE_MAX ? fx_marks(nj, people * PERSON) : NULL;
    if (m) {
        FX_MARK_RECORDS(m, people, PERSON, s_marks);
        if (step_aside(w, from, in.size) && hangs_on_digits(w, from, in.size, m)) return fx_decline(nj, FX_CLOSE, in.piece[0].ea, people);
    }
    if (!step_aside(w, from, in.size)) return fx_decline(nj, FX_NUMBER, in.piece[0].ea, in.size);
    fx_put(nj, result, w->out, people * PERSON, m);
    return 1;
}
static int s_on;
__attribute__((constructor)) static void read_switches(void) { s_on = fx_switch("people"); }
static int run(wws_njob* nj)
{
    fx_run_begins(nj);
    work_t* const w = s_on ? get_work() : NULL;
    if (!w) return 0;
    const unsigned floats = fx_floats_cut();
    const int done = run_people(nj, w);
    fx_floats_off(floats);
    return done;
}
SPU_NJOB(jobmod_54e4b59fdaf0_e2128, "people", run, 0x1, WWS_NMOD_ANY_ORDER | WWS_NMOD_MARKED, .rel = PEOPLE_REL, .abs = PEOPLE_ABS, .reasons = fx_reasons)

/* ------------------------------------------------------------------------------------------------------------------ */
/* The same as the translated job's entry: DMA, interrupts, the job manager                                            */
/* ------------------------------------------------------------------------------------------------------------------ */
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

/* A PUT of any size, as a list of pieces of 16 KB made at `list`. */
static void put(job_t* j, uint32_t lsa, uint32_t ea, uint32_t size, uint32_t tag, uint32_t list)
{
    spu_context* const c = j->c;
    uint32_t pieces = 0;
    for (; size; pieces++) {
        const uint32_t n = size > 0x4000 ? 0x4000 : size;
        fx_put32(j->ls + ((list + pieces * 8) & 0x3FFFFu), n);
        fx_put32(j->ls + ((list + pieces * 8 + 4) & 0x3FFFFu), ea);
        ea += n;
        size -= n;
    }
    c->int_enable = 0;
    WRCH(c, MFC_LSA, lsa);
    WRCH(c, MFC_EAL, list);
    WRCH(c, MFC_Size, pieces * 8);
    WRCH(c, MFC_TagID, tag);
    WRCH(c, MFC_Cmd, 0x24);
    c->int_enable = 1;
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

typedef struct { uint32_t tag, lsa; } buffer_t;
static buffer_t job_buffer(job_t* j, uint32_t which, uint32_t link)
{
    spu_context* const ctx = j->c;
    ctx->int_enable = 0;                                    /* the manager must not be interrupted in its functions */
    ctx->gpr[3] = spu_il(0);
    ctx->gpr[4] = spu_il((int32_t)which);
    ctx->gpr[5] = spu_il(0);
    ctx->gpr[6] = spu_il(1);
    call(j, rd32(j, rd32(j, LS_MANAGER) + M_BUFFER), link);
    const buffer_t b = { ctx->gpr[3]._u32[0] & 0xFFFF, ctx->gpr[3]._u32[1] >> 16 << 2 };
    window(j, link + 0x10);
    return b;
}

/* the same on the job's own memory */
static int avoid(uint8_t* ls, uint32_t buffer)
{
    work_t* const w = get_work();
    if (!w) return 0;
    const unsigned floats = fx_floats_cut();
    const int done = step_aside(w, ls + buffer, 0x40000u - buffer);
    fx_floats_off(floats);
    if (done) memcpy(ls + buffer + HEADER, w->out, fx_u32(ls + buffer + H_PEOPLE) * PERSON);
    return done;
}

/* The translated work function, which also sends the people back. */
COLD void work_translated(job_t* j, buffer_t in, buffer_t work, uint32_t result_ea)
{
    spu_context* const ctx = j->c;
    const u128 r1 = ctx->gpr[1];
    const uint32_t frame = r1._u32[0];                              /* main's */
    ls_put_quad(ctx, frame + 0x20, _mm_setr_epi32((int)in.tag, (int)result_ea, 0, 0));
    ls_put_quad(ctx, frame + 0x30, _mm_setr_epi32((int)in.tag, (int)in.lsa, (int)work.tag, (int)work.lsa));
    ctx->gpr[3] = spu_il(2);
    ctx->gpr[4] = spu_ai(r1, 0x30);
    ctx->gpr[5] = spu_il(1);
    ctx->gpr[6] = spu_ai(r1, 0x20);
    call(j, WORK, WORK_BACK);
    ctx->gpr[1] = r1;
}

static int avoidance_job(spu_context* ctx)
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
    const uint32_t result_ea = rd32(j, rd32(j, manager._u32[0] + M_JOB) + 8);
    const buffer_t in = job_buffer(j, 0, 0x4508), work = job_buffer(j, 1, 0x4548);
    ls_put_quad(ctx, LS_STARTED, _mm_set1_epi32(1));
    ctx->int_enable = 0;
    ctx->gpr[3] = spu_ai(manager, M_READY);
    call(j, rd32(j, manager._u32[0] + M_READY), 0x4580);
    window(j, 0x4588);

    uint32_t boxes_end = work.lsa;
    if (likely(!(in.lsa & 15) && in.lsa + BUFFER_END <= 0x40000u && avoid(ctx->ls, in.lsa))) {
        const uint32_t people = in.lsa + HEADER;
        put(j, people, result_ea, rd32(j, in.lsa + H_PEOPLE) * PERSON, in.tag, in.lsa + DMA_LIST);
        boxes_end += rd32(j, in.lsa + H_OBSTACLES) * WORK_BOX;      /* the SPU code's boxes, for nobody else */
    } else work_translated(j, in, work, result_ea);

    /* the end of the start-up code: the time it took itself */
    const u128 t1 = spu_rdch(ctx, SPU_RdDec);
    const u128 after = spu_sf(spu_rdch(ctx, SPU_RdDec), t1);
    ctx->gpr[3] = spu_a(before, after);
    ctx->gpr[0] = r0;
    ctx->gpr[1] = r1;
    ctx->int_enable = 0;
    spu_native_dead_ls(LS_CLEARED, LS_CLEARED_END);
    if (boxes_end > work.lsa) spu_native_dead_ls(work.lsa, boxes_end);
    spu_native_dead_ls(sp > 0x1000u ? sp - 0x1000u : 0, sp & ~15u);
    return 1;
}

SPU_NATIVE(jobmod_54e4b59fdaf0_e2128, 0x6128, avoidance_job)
