/* jobmod_153e826b5ad3.c -- the electric arcs job: one emitter's arcs, one time step (module base 0x4000).
 *
 * WHAT THE JOB DOES
 * The game keeps an emitter of arcs in two pieces: a settings block (0x370 bytes, called E here) and its arcs, 112 bytes
 * each. An arc is a jagged line of up to 21 pieces between two points.
 *
 *   1. New arcs are born (their number is at E+0x369). An arc has a seed for its jags, a time of birth and one of death,
 *      and can have child arcs that grow out of its points.
 *   2. Every living arc: its two ends are brought into place. A main arc is a curve between them, with a start and an end
 *      direction that swing with time; a child arc is a straight line.
 *   3. Its jags: a walk of n random steps from (0,0,0) to (100,0,0); no step turns away from the one before by more than a
 *      given angle.
 *   4. Its points: the walk laid along the line. Width, opacity, texture position and colour come from its age, the place on
 *      the line and the distance from the eye. Child arcs are moved to the point they grow from. The light that the main arcs
 *      give is summed up in E. An arc whose box is outside of the four planes of the view is dropped.
 *   5. The box around all of them and the counts go into E.
 *
 * WHERE EVERYTHING IS
 * Buffer set 0, a DMA list: E; a light map (FX_MAP_SIZE) if E+0x7C is set; with births 16 bytes of shares of the colours, the
 * places that arcs start and end on (16 bytes each) and pairs of these (4 bytes each); the arcs of the last frame.
 * Out: E+0x2B0 .. +0x370 where parameter 2 says; the arcs and the points (28 bytes each) into the frame's two buffers, whose
 * cursors E names. All of it is computed first and written last.
 *
 * WHAT RUNS WHEN
 *   run        the whole job on the game's memory (njob.h). It declines only on what cannot be: more than ARCS_MAX arcs, more
 *              steps than MAX_STEPS, numbers of children, places or colours that are not there, memory that is not there.
 *   arcs_step  0x8438 of the translated job, the same computation on the local store: when run() has declined or is off
 *              (PS3_PC_FX without `arcs`, fx_pc.h). PS3_SPU_NATIVE=0: the translated code does everything.
 *
 * HOW IT IS FAST
 *   - An arc's walk depends on its seed and four settings, for its whole life: it is made once and kept (kept_t, 3 cache lines an
 *     arc). Arcs of one emitter have seeds in a row and lie in a row there.
 *   - Three of four arcs are outside of the view. A box around the whole curve shows that before any point is made; only the one
 *     that the light needs is computed then.
 *   - Everything about a point follows from its place on the line alone, so eight are made at a time.
 *
 * WHAT DIFFERS FROM THE PS3
 *   - The numbers behind a birth and a walk come from another generator (fx_pc.h): other jags, the same distribution. Times,
 *     numbers of arcs, their life and the chances of a child are the game's.
 *   - The curve's length is measured over 16 pieces instead of 31: a point may lie elsewhere on the same curve, by less than 1 % of
 *     its length.
 *   - The directions across a curve, that the jags go to, are turned with it from its chord, not from point to point: the same
 *     jags, another angle around the line, and they do not jump when the arc's start swings through an axis.
 *   - Jags are kept with 15 bits, unit vectors are right to 1 in 2700, a colour to 1 of 255.
 * The numbers of arcs that live and are born are the same; of those that are drawn, one at the very edge of the view may differ.
 *
 * In frames shorter than 1/60 s the place of the texture (A_SCROLL) is rounded by chance instead of cut off (short_frames.h says
 * why; PS3_PC_FRAME_TIME=arcs).
 */
#include "fx_pc.h"
#include "fx_check.h"
#include "small_jobs.h"
#include "short_frames.h"

/* ------------------------------------------------------------------------------------------------------------------ */
/* Layouts                                                                                                             */
/* ------------------------------------------------------------------------------------------------------------------ */
/* E: the emitter's settings. f = float, w = word, h = 16 bits, b = byte; a range = 2 f, a curve = 3 f: a + b x + c x^2. The
 * first 0x138 bytes are the view (FX_VIEW_*). */
enum {
    E_SIZE_CURVE  = 0x164,      /* curve, x = age / life */
    E_ALPHA_CURVE = 0x170,      /* curve */
    E_FADE_FROM   = 0x17C,      /* f: distance from the eye */
    E_FADE_TO     = 0x180,      /* f */
    E_LIFE        = 0x19C,      /* range, seconds: of a new arc */
    E_START_KIND  = 0x1AC,      /* w: 2 = a new arc goes between two of the places that come with it */
    E_PLACES      = 0x1C4,      /* h: how many places */
    E_PAIRS       = 0x1C8,      /* h: pairs of places */
    E_WIDTH_CURVE = 0x1D0,      /* curve, x = place on the line; main arcs */
    E_SWING_ANGLE = 0x1DC,      /* range; main arcs: how their end directions swing */
    E_SWING_SIZE  = 0x1E4,      /* range */
    E_CHILD_CURVE = 0x1EC,      /* curve, x = place on the line: the chance that a child grows there */
    E_CHILD_ANGLE = 0x1F8,      /* range: between a child and its parent */
    E_CHILD_SIZE  = 0x200,      /* range: times the parent's width there */
    E_CHILD_REACH = 0x208,      /* range: length, times the parent's */
    E_CHILD_LIFE  = 0x210,      /* range, seconds */
    E_ALL_LIFE    = 0x218,      /* range: if its end is above 0, all arcs have one age: they shine for this long */
    E_ALL_PAUSE   = 0x220,      /* range:   and pause for this long */
    E_NEW_WAVE_A  = 0x228,      /* ranges: speeds of the swing of a new arc, for A_WAVES: angle, */
    E_NEW_WAVE_T  = 0x230,      /*   turn, */
    E_NEW_WAVE_S  = 0x238,      /*   size */
    E_NEW_SCROLL  = 0x240,      /* range */
    E_NEW_SPEED   = 0x248,      /* range */
    E_STEP        = 0x250,      /* range: length of a step of the walk */
    E_TAPER_FROM  = 0x258,      /* f: the jags grow from 0 at the start to full size here, */
    E_TAPER_TO    = 0x25C,      /* f: and get smaller from here on to the end (main arcs) */
    E_BEND        = 0x260,      /* f: greatest angle between two steps */
    E_LEAST_CHILD = 0x264,      /* f: a child that is narrower is not made */
    E_SWING_SHIFT = 0x268,      /* f: seconds between the swing of the start and of the end */
    E_REPEAT      = 0x26C,      /* f: how often the texture is on the line */
    E_LIFT        = 0x270,      /* f: end directions move up with age */
    E_SHAKE_CURVE = 0x274,      /* curve, x = place on the line */
    E_KEYS        = 0x280,      /* colours, up to 8 */
    E_SWING_ARCS  = 0x2A0,      /* b: 1 = each arc's directions swing, 0 = the emitter's */
    E_KEY_COUNT   = 0x2A1,      /* b */
    E_KEY_OF_ARC  = 0x2A2,      /* b: 0 = colours change along the line, else an arc has one colour (A_KEY) */
    E_PLACE       = 0x2B0,      /* 3 rows of 4f: from the arcs' space. From here on E is sent back. */
    E_LINE        = 0x2E0,      /* 4 x 3f: start, end, direction at the start and at the end of the main arcs, if they have
                                 * none of their own */
    E_WAVES       = 0x310,      /* 6 h: as A_WAVES, for an emitter whose arcs all swing alike */
    E_CHILD_COS   = 0x31C,      /* 2f: cosines of E_CHILD_ANGLE */
    E_BOX         = 0x324,      /* 3f min, 3f max */
    E_LIGHT       = 0x33C,      /* 3f: sum of positions, */
    E_LIGHT_POWER = 0x348,      /* f: of opacities, */
    E_SWING_FROM  = 0x34C,      /* w: the time their swing counts from */
    E_ALL_BIRTH   = 0x350,      /* w: when the one age for all began */
    E_ALL_NOW     = 0x354,      /* f: how long it is, seconds */
    E_SEED        = 0x358,      /* w */
    E_ARCS_AT     = 0x35C,      /* w: where the arcs went, 0 = no room */
    E_POINTS_AT   = 0x360,      /* w: and the points */
    E_POINTS      = 0x364,      /* h */
    E_COUNT       = 0x366,      /* b: arcs, dead ones too */
    E_ALIVE       = 0x367,      /* b */
    E_LIGHTS      = 0x368,      /* b: number of arcs in the sums */
    E_BORN        = 0x369,      /* b: to be born now */
    E_OWN_LINES   = 0x36A,      /* b */
    SETTINGS      = 0x370,

    /* an arc */
    ARC        = 112,
    A_START    = 0x00,          /* 3f: the end where it starts */
    A_END      = 0x0C,          /* 3f */
    A_OUT      = 0x18,          /* 3f: direction at the start (main arcs) */
    A_IN       = 0x24,          /* 3f: at the end */
    A_WAVES    = 0x30,          /* 6 h: speeds of the swing, turns per 1000 s: turn, angle, size, {start, end} each */
    A_SEED     = 0x3C,          /* w */
    A_BIRTH    = 0x40,          /* w: 1/1440 s */
    A_DEATH    = 0x44,          /* w */
    A_SIZE     = 0x48,          /* half floats */
    A_SCROLL   = 0x4A,          /* place of the texture, 0..1 */
    A_SPEED    = 0x4C,          /* of the texture, per second */
    A_CHILDREN = 0x4E,          /* b[21]: the arc that grows out of each point, 0xFF = none */
    A_STEPS    = 0x63,          /* b: n */
    A_PARENT   = 0x64,          /* b: 0xFF = a main arc */
    A_COLOUR   = 0x65,          /* b: where on the colours it starts, / 255 */
    A_KEY      = 0x66,          /* b */
    A_POINTS   = 0x67,          /* b: points in the second buffer */
    MAX_STEPS  = 21,
    CHILD_STEPS= 7,
    CHILDREN_END = 64,          /* no child is born when there are this many arcs */

    POINT      = 28,            /* 3f position, f width; half floats: 3 direction, texture; 4 b colour */

    ARCS_MAX   = 128,           /* the game has 64 */
    GROUPS     = 3,             /* of eight points: 22 at most */
    ROOM       = 8 * GROUPS,
};
#define TICK (1.0f / 1440.0f)

/* ------------------------------------------------------------------------------------------------------------------ */
/* One emitter                                                                                                         */
/* ------------------------------------------------------------------------------------------------------------------ */
typedef struct { uint32_t why; float jags; } unclear_t;         /* jags: how far one goes from its arc, no main arc so far more */
typedef struct {
    uint8_t* e;                         /* E, the arcs, room for the points: all of our own, written in place */
    uint8_t* arcs;
    uint8_t* out;
    const uint8_t* map;                 /* the light map or NULL */
    uint32_t count, drawn;              /* arcs; points so far */
    int32_t now;
    float step;                         /* seconds of this frame */
    int fair;                           /* a frame shorter than 1/60 s: the texture's place rounded by chance (short_frames.h) */
    int same_age;                       /* all arcs shine and pause together: */
    float age_of_all;                   /*   age / life */

    float first_step, step_range, max_bend;
    float size[3], alpha[3], width[3], shake[3];
    __m128 eye;
    float fade_scale, fade_to;
    float near_scale, far_scale;        /* of the jags' ends; 0 = none */
    float repeat;
    int is_shaken;
    __m128 plane_x, plane_y, plane_z, plane_w;
    fx_place place;
    __m128 ends[4];                     /* E_LINE, its directions as they swing now */
    float angle0, angle1, size0, size1, shift, lift;

    __m128 light;                       /* sum of positions; lane 3: of opacities */
    uint32_t lights;
    __m128 box_min, box_max;
    unclear_t* unclear;                 /* only in the check (fx_check.h), else NULL: why the PS3 may draw other arcs */
} job_t;

/* The line between an arc's ends: p0 + b t + c t^2 + d t^3 (a child's is straight: c = d = 0) */
typedef struct {
    __m128 p0, p1, out, in;
    __m128 dir;                         /* from end to end, unit length */
    float length;                       /* from end to end */
    float c0[3], b[3], c[3], d[3];      /* by coordinates */
} line_t;

/* ------------------------------------------------------------------------------------------------------------------ */
/* The jags                                                                                                            */
/* ------------------------------------------------------------------------------------------------------------------ */
/* The walks of the arcs that are alive, for all emitters. u: x over the last one's x; y, z: times reach (no |y| + |z| is above
 * it). `version` is odd while an entry is written; who sees it change makes the walk itself. */
typedef struct {
    uint32_t version, used;
    uint32_t key[5];
    float reach;
    int16_t u[ROOM], y[ROOM], z[ROOM];
} __attribute__((aligned(64))) kept_t;
enum { KEPT_SETS = 2048 };
static kept_t g_kept[KEPT_SETS][2];

typedef struct { float u[ROOM], y[ROOM], z[ROOM], reach; } shape_t;

/* a unit vector on the way from a to b, as near to a as its cosine with b allows */
FX_INLINE __m128 bend(__m128 a, __m128 b, float max_bend)
{
    const float cosine = fx_dot3(b, a), left = 1.0f - cosine;
    const float k = fx_clamp01((max_bend - cosine) / (left > 1.0e-4f ? left : 1.0e-4f));
    return fx_unit(fx_mad(_mm_sub_ps(b, a), fx_all(k), a), b);
}

/* The walk of n steps from (0,0,0) to (100,0,0). A main arc's steps head for the end; a child arc's go straight on. */
static __attribute__((noinline)) void make_shape(const job_t* j, uint32_t seed, uint32_t n, int to_the_end, kept_t* s)
{
    float way[4][ROOM], sum[3][ROOM];
    fx_random r;
    fx_random_start(&r, seed);
    for (uint32_t g = 0; g < GROUPS; g++) {
        /* random directions in x > 0, |y| < 1, |z| < 1; and how long the steps are */
        const f8 x = f8_add(f8_share(i8_draw(&r)), f8_all(1.0e-4f));
        const f8 y = f8_sub(f8_mul(f8_share(i8_draw(&r)), f8_all(2.0f)), f8_all(1.0f));
        const f8 z = f8_sub(f8_mul(f8_share(i8_draw(&r)), f8_all(2.0f)), f8_all(1.0f));
        const f8 k = f8_div(f8_all(1.0f), f8_root(f8_mad(x, x, f8_mad(y, y, f8_mul(z, z)))));
        f8_store(&way[0][8 * g], f8_mul(x, k));
        f8_store(&way[1][8 * g], f8_mul(y, k));
        f8_store(&way[2][8 * g], f8_mul(z, k));
        f8_store(&way[3][8 * g], f8_mad(f8_share(i8_draw(&r)), f8_all(j->step_range), f8_all(j->first_step)));
    }

    const __m128 goal = _mm_setr_ps(100.0f, 0, 0, 0), ahead = _mm_setr_ps(1.0f, 0, 0, 0);
    __m128 at = _mm_setzero_ps(), last = ahead, head_dir = ahead;
    float head_length = 100.0f / (float)n, reach = 0.0f;
    for (uint32_t i = 0; i < ROOM; i++) {                       /* (behind the last point: that one again) */
        float p[4];
        _mm_storeu_ps(p, at);
        sum[0][i] = p[0]; sum[1][i] = p[1]; sum[2][i] = p[2];
        const float off = __builtin_fabsf(p[1]) + __builtin_fabsf(p[2]);
        reach = off > reach ? off : reach;
        if (i >= n) continue;
        if (to_the_end) {
            const __m128 head = _mm_mul_ps(_mm_sub_ps(goal, at), fx_all(1.0f / (float)(n - i)));
            head_length = fx_root(fx_dot3(head, head));
            head_dir = head_length > 1.0e-6f ? _mm_mul_ps(head, fx_all(1.0f / head_length)) : ahead;
        }
        last = bend(bend(_mm_setr_ps(way[0][i], way[1][i], way[2][i], 0.0f), head_dir, j->max_bend), last, j->max_bend);
        at = fx_mad(last, fx_all(head_length * way[3][i]), at);
    }

    const float end = sum[0][ROOM - 1];
    const int goes = end > 0x1p-10f && reach < 1.0e6f;          /* else: a line without jags */
    s->reach = goes ? reach : 0.0f;
    const f8 per_end = f8_all(goes ? 32767.0f / end : 0.0f), per_reach = f8_all(goes && reach > 1.0e-6f ? 32767.0f / reach : 0.0f);
    for (uint32_t g = 0; g < GROUPS; g++) {
        int32_t u[8], y[8], z[8];
        i8_store(u, f8_whole(f8_mul(f8_clamp01(f8_mul(f8_load(&sum[0][8 * g]), f8_mul(per_end, f8_all(1.0f / 32767.0f)))), f8_all(32767.0f))));
        i8_store(y, f8_whole(f8_mul(f8_load(&sum[1][8 * g]), per_reach)));
        i8_store(z, f8_whole(f8_mul(f8_load(&sum[2][8 * g]), per_reach)));
        for (uint32_t k = 0; k < 8; k++) {
            const uint32_t i = 8 * g + k;
            s->u[i] = (int16_t)(goes ? u[k] : (int32_t)(32767u * (i < n ? i : n) / n));
            s->y[i] = (int16_t)y[k];
            s->z[i] = (int16_t)z[k];
        }
    }
}

static void get_shape(const job_t* j, uint32_t seed, uint32_t n, int to_the_end, shape_t* s)
{
    const uint32_t key[5] = { seed, n | (uint32_t)to_the_end << 8 | 0x10000u, fx_bits(j->first_step), fx_bits(j->step_range), fx_bits(j->max_bend) };
    kept_t* const set = g_kept[seed % KEPT_SETS];
    kept_t copy;
    int found = 0;
    for (uint32_t i = 0; i < 2 && !found; i++) {
        kept_t* const k = &set[i];
        const uint32_t version = __atomic_load_n(&k->version, __ATOMIC_ACQUIRE);
        if ((version & 1u) || k->key[0] != seed) continue;
        copy = *k;
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        found = __atomic_load_n(&k->version, __ATOMIC_RELAXED) == version && !memcmp(copy.key, key, sizeof key);
        if (found && copy.used != (uint32_t)j->now) __atomic_store_n(&k->used, (uint32_t)j->now, __ATOMIC_RELAXED);
    }
    if (__builtin_expect(!found, 0)) {
        make_shape(j, seed, n, to_the_end, &copy);
        memcpy(copy.key, key, sizeof key);
        /* in place of the one that nobody has asked for the longest */
        const uint32_t age0 = (uint32_t)j->now - __atomic_load_n(&set[0].used, __ATOMIC_RELAXED);
        const uint32_t age1 = (uint32_t)j->now - __atomic_load_n(&set[1].used, __ATOMIC_RELAXED);
        kept_t* const k = &set[!set[1].key[1] || (set[0].key[1] && age1 > age0)];
        uint32_t version = __atomic_load_n(&k->version, __ATOMIC_RELAXED);
        if (!(version & 1u) && __atomic_compare_exchange_n(&k->version, &version, version + 1u, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
            __atomic_thread_fence(__ATOMIC_RELEASE);
            k->used = (uint32_t)j->now;
            memcpy(k->key, copy.key, sizeof copy - offsetof(kept_t, key));
            __atomic_store_n(&k->version, version + 2u, __ATOMIC_RELEASE);
        }
    }
    s->reach = copy.reach;
    const f8 one = f8_all(1.0f / 32767.0f), reach = f8_all(copy.reach * (1.0f / 32767.0f));
    for (uint32_t i = 0; i < ROOM; i += 8) {
        f8_store(s->u + i, f8_mul(f8_of(i8_from16(_mm_loadu_si128((const __m128i*)(const void*)(copy.u + i)))), one));
        f8_store(s->y + i, f8_mul(f8_of(i8_from16(_mm_loadu_si128((const __m128i*)(const void*)(copy.y + i)))), reach));
        f8_store(s->z + i, f8_mul(f8_of(i8_from16(_mm_loadu_si128((const __m128i*)(const void*)(copy.z + i)))), reach));
    }
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The line of an arc                                                                                                  */
/* ------------------------------------------------------------------------------------------------------------------ */
/* An end direction of a main arc: turned away from itself by an angle that swings, around itself with a steady speed, its length
 * swinging too. waves: three pairs of speeds, turns per 1000 s; which: 0 the start's, 1 the end's. */
static __m128 swing(const job_t* j, float seconds, __m128 v, const uint8_t* waves, uint32_t which)
{
    const uint32_t turning = fx_u16(waves + 2 * which), angle_wave = fx_u16(waves + 4 + 2 * which), size_wave = fx_u16(waves + 8 + 2 * which);
    const float length = fx_root(fx_dot3(v, v)), lift = which ? -j->lift : j->lift;
    if (length < 1.0e-4f || (!angle_wave && !turning && !size_wave && !(__builtin_fabsf(lift) > 1.0e-4f))) return v;

    const __m128 axis = _mm_mul_ps(fx_xyz(v), fx_all(1.0f / length)), side = fx_across(axis), other = fx_cross(axis, side);
    __m128 turns = _mm_mul_ps(_mm_setr_ps((float)turning, (float)angle_wave, (float)size_wave, 0.0f), fx_all(seconds * 0.001f));
    turns = _mm_sub_ps(turns, _mm_cvtepi32_ps(_mm_cvtps_epi32(turns)));
    __m128 s, c;
    float sine[4];
    fx_sincos(_mm_mul_ps(turns, fx_all(6.28318531f)), &s, &c);
    _mm_storeu_ps(sine, s);
    const float cosine = fx_lane0(c);
    const float angle = (j->angle1 - j->angle0) * (sine[1] * 0.5f + 0.5f) + j->angle0;
    const float size = ((j->size1 - j->size0) * (sine[2] * 0.5f + 0.5f) + j->size0) * length;
    const __m128 away = fx_mad(side, fx_all(cosine), _mm_mul_ps(other, fx_all(sine[0])));
    fx_sincos(fx_all(angle), &s, &c);
    __m128 dir = fx_mad(c, axis, _mm_mul_ps(s, away));
    dir = _mm_add_ps(dir, _mm_setr_ps(0, 0, lift * seconds, 0));
    return _mm_mul_ps(dir, fx_all(size));
}

static void make_straight(line_t* l, __m128 p0, __m128 p1)
{
    const __m128 d = _mm_sub_ps(p1, p0);
    l->p0 = p0;
    l->p1 = p1;
    l->length = fx_root(fx_dot3(d, d));
    l->dir = l->length > 1.0e-4f ? _mm_mul_ps(d, fx_all(1.0f / l->length)) : _mm_setr_ps(1.0f, 0, 0, 0);
}
static void make_curve(line_t* l, __m128 out, __m128 in)
{
    float f[4];
    const __m128 way = _mm_sub_ps(l->p1, l->p0), both = _mm_add_ps(out, in);
    l->out = out;
    l->in = in;
#define PUT3(to_, v_) do { _mm_storeu_ps(f, v_); (to_)[0] = f[0]; (to_)[1] = f[1]; (to_)[2] = f[2]; } while (0)
    PUT3(l->c0, l->p0);
    PUT3(l->b, out);
    PUT3(l->c, _mm_sub_ps(_mm_sub_ps(_mm_mul_ps(way, fx_all(3.0f)), out), both));
    PUT3(l->d, _mm_sub_ps(both, _mm_mul_ps(way, fx_all(2.0f))));
#undef PUT3
}
/* the line of an arc that is `age` seconds old, and a main arc's directions */
static void arc_line(const job_t* j, const uint8_t* arc, float age, line_t* l)
{
    const uint8_t* const e = j->e;
    const int main_arc = arc[A_PARENT] == 0xFF, own_line = e[E_OWN_LINES] != 0;
    __m128 p0 = j->ends[0], p1 = j->ends[1];
    if (!main_arc || own_line) {
        p0 = fx_vec3(arc + A_START);
        p1 = fx_vec3(arc + A_END);
        if (own_line) { p0 = fx_placed(&j->place, p0); p1 = fx_placed(&j->place, p1); }
    }
    make_straight(l, p0, p1);
    if (!main_arc) return;
    __m128 out = j->ends[2], in = j->ends[3];
    if (own_line) { out = fx_vec3(arc + A_OUT); in = fx_vec3(arc + A_IN); }
    if (e[E_SWING_ARCS]) {                                      /* (else it is done, once for all) */
        out = swing(j, age, out, arc + A_WAVES, 0);
        in = swing(j, age + j->shift, in, arc + A_WAVES, 1);
    }
    make_curve(l, out, in);
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The points of an arc                                                                                                */
/* ------------------------------------------------------------------------------------------------------------------ */
enum { PIECES = 16 };                   /* that a curve's length is measured over */
typedef struct {
    line_t line;
    shape_t shape;
    uint32_t steps;
    int main_arc;
    float length;                       /* along the line */
    float from[PIECES], per[PIECES];    /* the length before each piece, and 1 / its own */
    float width[3];                     /* times the arc's size */
    uint32_t shake_seed;
} arc_t;
typedef struct { f8 x, y, z, w, dir_x, dir_y, dir_z; } points_t;

/* how long the curve is up to each sixteenth of t */
static void measure(arc_t* a)
{
    static const float k[PIECES] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
    const line_t* const l = &a->line;
    const float h = 1.0f / PIECES;
    f8 square[2] = { f8_zero(), f8_zero() };
    for (int i = 0; i < 3; i++) {                               /* p(t + h) - p(t), t = k h */
        const float q0 = h * (l->b[i] + h * (l->c[i] + h * l->d[i])), q1 = h * h * (2.0f * l->c[i] + 3.0f * h * l->d[i]), q2 = 3.0f * h * h * h * l->d[i];
        for (int g = 0; g < 2; g++) {
            const f8 t = f8_load(k + 8 * g), way = f8_mad(f8_mad(f8_all(q2), t, f8_all(q1)), t, f8_all(q0));
            square[g] = f8_mad(way, way, square[g]);
        }
    }
    __m128 before = _mm_setzero_ps();
    for (int g = 0; g < 2; g++) {
        const f8 part = f8_root(square[g]);
        f8_store(a->per + 8 * g, f8_div(f8_all(1.0f), f8_max(part, f8_all(1.0e-20f))));
        for (int half = 0; half < 2; half++) {
            const __m128 v = half ? f8_high(part) : f8_low(part);
            const __m128 two = _mm_add_ps(v, _mm_castsi128_ps(_mm_slli_si128(_mm_castps_si128(v), 4)));
            const __m128 sum = _mm_add_ps(_mm_add_ps(two, _mm_castsi128_ps(_mm_slli_si128(_mm_castps_si128(two), 8))), before);
            _mm_storeu_ps(a->from + 8 * g + 4 * half, _mm_move_ss(_mm_shuffle_ps(sum, sum, _MM_SHUFFLE(2, 1, 0, 0)), before));
            before = FX_ALL(sum, 3);
        }
    }
    a->length = fx_lane0(before);
}

/* Group g of eight points: where they are, how wide the ribbon is, which way it goes. */
FX_INLINE void eight_points(const job_t* j, const arc_t* a, uint32_t g, points_t* p)
{
    const line_t* const l = &a->line;
    const f8 u = f8_load(a->shape.u + 8 * g), y = f8_load(a->shape.y + 8 * g), z = f8_load(a->shape.z + 8 * g), one = f8_all(1.0f);
    float r[4], s0[4], v0[4];
    const __m128 side = fx_across(l->dir), up = fx_cross(side, l->dir);
    _mm_storeu_ps(r, l->dir); _mm_storeu_ps(s0, side); _mm_storeu_ps(v0, up);

    f8 at[3], dir[3], up_at[3], side_at[3];
    if (a->main_arc) {
        /* which piece, and where on the curve */
        const f8 want = f8_mul(u, f8_all(a->length));
        i8x piece = i8_all(0);
        for (int k = 1; k < PIECES; k++) piece = i8_sub(piece, i8_as(f8_gt(want, f8_all(a->from[k]))));
        const f8 in_it = f8_mul(f8_sub(want, f8_table16(a->from, piece)), f8_table16(a->per, piece));
        const f8 t = f8_clamp01(f8_mul(f8_add(f8_of(piece), in_it), f8_all(1.0f / PIECES)));

        f8 square = f8_zero(), along = one;                     /* along: 1 + the cosine with the chord */
        for (int i = 0; i < 3; i++) {
            const f8 b = f8_all(l->b[i]), c = f8_all(l->c[i]), d = f8_all(l->d[i]);
            at[i] = f8_mad(f8_mad(f8_mad(d, t, c), t, b), t, f8_all(l->c0[i]));
            dir[i] = f8_mad(f8_mad(f8_mul(d, f8_all(3.0f)), t, f8_add(c, c)), t, b);
            square = f8_mad(dir[i], dir[i], square);
        }
        const f8 is_long = f8_gt(square, f8_all(1.0e-20f)), per = f8_per_root(f8_max(square, f8_all(1.0e-20f)));
        f8 up_dir = f8_zero(), side_dir = f8_zero();
        for (int i = 0; i < 3; i++) {
            dir[i] = f8_pick(f8_all(r[i]), f8_mul(dir[i], per), is_long);
            along = f8_mad(dir[i], f8_all(r[i]), along);
            up_dir = f8_mad(dir[i], f8_all(v0[i]), up_dir);
            side_dir = f8_mad(dir[i], f8_all(s0[i]), side_dir);
        }
        /* the two directions across the chord, turned the shortest way with it */
        const f8 k = f8_div(one, f8_max(along, f8_all(0.02f)));
        up_dir = f8_mul(up_dir, k);
        side_dir = f8_mul(side_dir, k);
        for (int i = 0; i < 3; i++) {
            const f8 h = f8_add(dir[i], f8_all(r[i]));
            up_at[i] = f8_nms(h, up_dir, f8_all(v0[i]));
            side_at[i] = f8_nms(h, side_dir, f8_all(s0[i]));
        }
    } else {
        float p0[4], p1[4];
        _mm_storeu_ps(p0, l->p0);
        _mm_storeu_ps(p1, l->p1);
        for (int i = 0; i < 3; i++) {
            at[i] = f8_mad(u, f8_all(p1[i] - p0[i]), f8_all(p0[i]));
            dir[i] = f8_all(r[i]);
            up_at[i] = f8_all(v0[i]);
            side_at[i] = f8_all(s0[i]);
        }
    }

    /* the jags get smaller toward the ends */
    f8 jags = f8_all(a->length * 0.01f);
    if (j->near_scale != 0.0f) jags = f8_mul(jags, f8_min(f8_mul(u, f8_all(j->near_scale)), one));
    if (j->far_scale != 0.0f && a->main_arc) jags = f8_mul(jags, f8_min(f8_mul(f8_sub(one, u), f8_all(j->far_scale)), one));
    const f8 jag_y = f8_mul(jags, y), jag_z = f8_mul(jags, z);
    for (int i = 0; i < 3; i++) at[i] = f8_mad(jag_y, up_at[i], f8_mad(jag_z, side_at[i], at[i]));
    if (__builtin_expect(j->is_shaken, 0)) {
        fx_random random;
        fx_random_start(&random, a->shake_seed + g);
        const f8 by = f8_curve(j->shake, u);
        for (int i = 0; i < 3; i++) at[i] = f8_mad(by, f8_sub(f8_mul(f8_share(i8_draw(&random)), f8_all(2.0f)), one), at[i]);
    }
    p->x = at[0]; p->y = at[1]; p->z = at[2];
    p->w = f8_curve(a->width, u);
    p->dir_x = dir[0]; p->dir_y = dir[1]; p->dir_z = dir[2];
}

/* The box's corner farthest along each plane's normal is behind the plane, for one of the four planes. */
FX_INLINE int outside(const job_t* j, __m128 lo, __m128 hi, __m128 slack)
{
    const __m128 x = _mm_max_ps(_mm_mul_ps(j->plane_x, FX_ALL(lo, 0)), _mm_mul_ps(j->plane_x, FX_ALL(hi, 0)));
    const __m128 y = _mm_max_ps(_mm_mul_ps(j->plane_y, FX_ALL(lo, 1)), _mm_mul_ps(j->plane_y, FX_ALL(hi, 1)));
    const __m128 z = _mm_max_ps(_mm_mul_ps(j->plane_z, FX_ALL(lo, 2)), _mm_mul_ps(j->plane_z, FX_ALL(hi, 2)));
    return _mm_movemask_ps(_mm_cmplt_ps(_mm_add_ps(_mm_sub_ps(_mm_add_ps(_mm_add_ps(x, y), z), j->plane_w), slack), _mm_setzero_ps())) != 0;
}
FX_INLINE __m128 magnitude(__m128 v) { return _mm_andnot_ps(_mm_set1_ps(-0.0f), v); }

/* Is a main arc outside of the view, whatever its points are? The curve is inside of the box around its ends and the ends plus
 * and minus a third of the directions there. Its points are no farther from it than the greatest |y| + |z| of the jags, and a
 * ribbon is no wider than the sum of its curve's parts. */
FX_INLINE int surely_outside(const job_t* j, const arc_t* a)
{
    if (j->is_shaken || j->near_scale < 0.0f || j->far_scale < 0.0f) return 0;
    const line_t* const l = &a->line;
    const float widest = __builtin_fabsf(a->width[0]) + __builtin_fabsf(a->width[1]) + __builtin_fabsf(a->width[2]);
    const __m128 reach = fx_all((a->shape.reach * a->length * 0.01f + widest) * 1.01f), third = fx_all(1.0f / 3.0f);
    const __m128 p2 = fx_mad(l->out, third, l->p0), p3 = _mm_sub_ps(l->p1, _mm_mul_ps(l->in, third));
    const __m128 lo = _mm_sub_ps(_mm_min_ps(_mm_min_ps(l->p0, l->p1), _mm_min_ps(p2, p3)), reach);
    const __m128 hi = _mm_add_ps(_mm_max_ps(_mm_max_ps(l->p0, l->p1), _mm_max_ps(p2, p3)), reach);
    return outside(j, lo, hi, fx_all(1.0f));
}

/* The light of a main arc: a point near its end (0.87) counts, with the arc's opacity. */
FX_INLINE uint32_t light_point(uint32_t steps) { return (uint32_t)((float)steps * 0.87f); }
FX_INLINE __m128 one_of(const points_t* p, uint32_t i)          /* one of the eight: x y z */
{
    float x[8], y[8], z[8];
    f8_store(x, p->x); f8_store(y, p->y); f8_store(z, p->z);
    return _mm_setr_ps(x[i], y[i], z[i], 0.0f);
}
FX_INLINE void add_light(job_t* j, __m128 at, float alpha)
{
    j->light = _mm_add_ps(j->light, _mm_blend_ps(at, fx_all(alpha), 8));
    j->lights++;
}

/* All of an arc's points to j->out + 28 j->drawn. Eight are written at a time: there is room behind the last one. */
static void put_points(const job_t* j, const arc_t* a, const uint8_t* arc, const points_t* p, float scroll, float alpha)
{
    const uint8_t* const e = j->e;
    uint8_t* to = j->out + j->drawn * POINT;
    const float start = (float)arc[A_COLOUR] * (1.0f / 255.0f), rest = 1.0f - start, repeat = j->repeat * rest;
    const uint32_t keys = e[E_KEY_COUNT], one_colour = e[E_KEY_OF_ARC];
    uint32_t colours[8];
    memcpy(colours, e + E_KEYS, sizeof colours);
    const uint32_t only = colours[one_colour ? arc[A_KEY] & 7u : 0u];
    i8x colour = i8_all((int32_t)((only & 0x00FFFFFFu) | (uint32_t)((float)(only >> 24) * alpha + 0.5f) << 24));

    for (uint32_t g = 0; 8 * g <= a->steps; g++, p++) {
        const f8 u = f8_load(a->shape.u + 8 * g);
        if (!one_colour && keys > 1) {                          /* between two keys, each part of it on its own */
            const f8 at = f8_mul(f8_mad(f8_all(rest), u, f8_all(start)), f8_all((float)keys));
            const i8x last = i8_all((int32_t)keys - 1), below = f8_whole(at);
            const i8x above = i8_sub(below, i8_as(f8_gt(at, f8_of(below))));
            const i8x k0 = i8_min(below, last), c0 = i8_table8(colours, k0), c1 = i8_table8(colours, i8_min(above, last));
            colour = i8_faded(i8_mix_bytes(c0, c1, f8_clamp01(f8_sub(at, f8_of(k0)))), f8_all(alpha));
        }
        const i8x low = i8_all(0xFFFF);
        const i8x xy = i8_or(i8_left(f8_to_half(p->dir_x), 16), i8_and(f8_to_half(p->dir_y), low));
        const i8x zt = i8_or(i8_left(f8_to_half(p->dir_z), 16), i8_and(f8_to_half(f8_mad(f8_all(repeat), u, f8_all(scroll))), low));
        f8 row[8] = { f8_as(i8_swap(i8_as(p->x))), f8_as(i8_swap(i8_as(p->y))), f8_as(i8_swap(i8_as(p->z))), f8_as(i8_swap(i8_as(p->w))),
                      f8_as(i8_swap(xy)), f8_as(i8_swap(zt)), f8_as(colour), f8_zero() };
        f8_transpose(row);
        for (uint32_t i = 0; i < 8; i++, to += POINT) f8_store((float*)(void*)to, row[i]);     /* 32 bytes, the last 4 are the next one's */
    }
}

/* Child arcs start at the point they grow from, and are pushed up by the way it went. */
static void move_children(const job_t* j, const uint8_t* arc, const points_t* p, uint32_t steps)
{
    for (uint32_t i = 0; i < steps; i++) {
        const uint32_t child = arc[A_CHILDREN + i];
        if (child == 0xFF) continue;
        uint8_t* const c = j->arcs + ARC * child;
        const __m128 at = one_of(&p[i / 8], i % 8);
        const float up = _mm_cvtss_f32(FX_ALL(at, 2)) - fx_f32(c + A_START + 8);
        fx_put_vec3(c + A_START, at);
        if (up > 0.0f) fx_putf(c + A_END + 8, fx_f32(c + A_END + 8) + up);
    }
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* For the check (fx_check.h): the PS3's jags are others, so are the points, the light, the box and the places of the children. Which
 * arcs are drawn is the same unless one of these comes near a limit.                                                  */
/* ------------------------------------------------------------------------------------------------------------------ */
FX_COLD void check_opacity(const job_t* j, float alpha) { if (__builtin_fabsf(alpha * 255.0f - 1.0f) < 0.01f) j->unclear->why |= FX_CLOSE; }
/* (a child's place hangs on its parent's jags, so does all that is taken from there; alpha: by its age alone) */
FX_COLD void check_child(const job_t* j, __m128 from_eye, float alpha)
{
    const float left = j->fade_to - fx_root(fx_dot3(from_eye, from_eye)), jags = j->unclear->jags, least = (left - jags) * j->fade_scale * alpha;
    if (left < -jags) return;                                   /* too far away in any case */
    if (j->map || j->e[FX_VIEW_FOG] || least < 1.5f / 255.0f) j->unclear->why |= FX_RANDOM;
}
FX_COLD void check_box(const job_t* j, const arc_t* a, __m128 lo, __m128 hi)
{
    /* (a child goes any way, a main arc comes back to its line; settings that throw it further show in its own box) */
    const __m128 side = _mm_sub_ps(hi, lo), most = _mm_max_ps(_mm_max_ps(side, _mm_movehdup_ps(side)), _mm_movehl_ps(side, side));
    float by = (a->main_arc ? 0.65f : 2.0f) * a->length;
    by = (by > _mm_cvtss_f32(most) ? by : _mm_cvtss_f32(most)) + 1.0f;
    for (int i = 0; i < 3; i++) by += 2.0f * __builtin_fabsf(j->shake[i]);
    if (!a->main_arc) by += j->unclear->jags;
    else if (by > j->unclear->jags) j->unclear->jags = by;
    if (outside(j, lo, hi, fx_all(by)) != outside(j, lo, hi, fx_all(-by))) j->unclear->why |= FX_RANDOM;
}
FX_COLD void mark_state(uint8_t* m, const uint8_t* e)
{
    static const fx_field fields[] = { { E_LIGHT - E_PLACE, 12, FX_NOBODY }, { E_LIGHT_POWER - E_PLACE, 4, FX_FLOAT } };
    FX_MARK_RECORDS(m, 1, SETTINGS - E_PLACE, fields);
    if (fx_u16(e + E_POINTS)) memset(m + E_BOX - E_PLACE, FX_NOBODY, 24);
}
FX_COLD void mark_arcs(uint8_t* m, const uint8_t* arc, uint32_t n)
{
    for (; n; n--, m += ARC, arc += ARC) {
        const float scroll = fx_from_half(fx_u16(arc + A_SCROLL));
        fx_mark_halves(m + A_SCROLL, arc + A_SCROLL, 1, fx_is_near(scroll, 0.0f, 1.0e-3f) || fx_is_near(scroll, 1.0f, 1.0e-3f) ? 1.0e9f : 1.0e-6f);
        if (arc[A_PARENT] != 0xFF) memset(m + A_START, FX_NOBODY, 24);
    }
}
/* Of the points only a ribbon's ends are where the PS3 has them; its last one is up to 0.15 beside the arc's end, though. */
FX_COLD void mark_points(const uint8_t* e, const uint8_t* arc, uint32_t arcs, uint8_t* m, const uint8_t* p)
{
    const int plain = e[E_KEY_OF_ARC] || e[E_KEY_COUNT] == 1, shaken = fx_f32(e + E_SHAKE_CURVE) != 0.0f || fx_f32(e + E_SHAKE_CURVE + 4) != 0.0f || fx_f32(e + E_SHAKE_CURVE + 8) != 0.0f;
    for (; arcs; arcs--, arc += ARC) {
        const int main_arc = arc[A_PARENT] == 0xFF;
        for (uint32_t n = arc[A_POINTS], i = 0; i < n; i++, m += POINT, p += POINT) {
            const int is_end = i == 0 || i + 1 == n;
            memset(m, FX_NOBODY, POINT);
            if (is_end || plain) memset(m + 24, FX_NEAR, main_arc ? 4 : 3);
            if (!is_end) continue;
            if (main_arc && !shaken) {
                if (i == 0) memset(m, FX_FLOAT, 12);
                fx_mark_halves(m + 16, p + 16, 3, 1.0f / 1500.0f);
            }
            memset(m + 12, FX_FLOAT, 4);
            fx_mark_halves(m + 22, p + 22, 1, 1.0e-3f);
        }
    }
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* One arc                                                                                                             */
/* ------------------------------------------------------------------------------------------------------------------ */
static void draw_arc(job_t* j, uint32_t which)
{
    const uint8_t* const e = j->e;
    uint8_t* const arc = j->arcs + ARC * which;
    const uint32_t steps = arc[A_STEPS], birth = fx_u32(arc + A_BIRTH);
    const float age = (float)(int32_t)((uint32_t)j->now - birth) * TICK, life = (float)(int32_t)(fx_u32(arc + A_DEATH) - birth) * TICK;
    const float t = j->same_age ? j->age_of_all : life > 0.0f ? age / life : 0.0f;

    /* the texture moves on; only its place within one texture is kept */
    float scroll = fx_from_half(fx_u16(arc + A_SCROLL)) - fx_from_half(fx_u16(arc + A_SPEED)) * j->step;
    scroll -= (float)(int32_t)scroll;
    if (j->fair) scroll = fx_lane0(short_frame_fair(_mm_set_ss(scroll), fx_u32(arc + A_SEED) + which * ARC + ((uint32_t)j->now << 16)));
    const uint32_t scroll_kept = fx_to_half(scroll);
    fx_put16(arc + A_SCROLL, scroll_kept);
    scroll = fx_from_half(scroll_kept);
    if (t < 0.0f || !steps) return;

    /* opacity; what is fainter than 1 / 255 is not drawn. (Age first: that is cheap.) */
    const int checked = __builtin_expect(j->unclear != NULL, 0);
    const float by_age = fx_clamp01(fx_curve(j->alpha, t));
    float alpha = by_age;
    if (checked) check_opacity(j, alpha);
    if (alpha < 1.0f / 255.0f) return;
    arc_t a;
    arc_line(j, arc, age, &a.line);
    const __m128 from_eye = fx_xyz(_mm_sub_ps(_mm_mul_ps(_mm_add_ps(a.line.p0, a.line.p1), fx_all(0.5f)), j->eye));
    if (checked && arc[A_PARENT] != 0xFF) check_child(j, from_eye, by_age);
    alpha *= fx_clamp01((j->fade_to - fx_root(fx_dot3(from_eye, from_eye))) * j->fade_scale);
    if (alpha < 1.0f / 255.0f) return;
    if (j->map) alpha *= fx_seen_in_map(e, j->map, from_eye);
    if (e[FX_VIEW_FOG]) alpha *= fx_seen_in_fog(e, from_eye);
    if (checked) check_opacity(j, alpha);
    if (!(alpha >= 1.0f / 255.0f)) return;

    a.steps = steps;
    a.main_arc = arc[A_PARENT] == 0xFF;
    get_shape(j, fx_u32(arc + A_SEED), steps, a.main_arc, &a.shape);
    const float size = fx_curve(j->size, t) * fx_from_half(fx_u16(arc + A_SIZE));
    uint32_t has_children = 0;
    for (uint32_t i = 0; i < steps; i++) has_children |= arc[A_CHILDREN + i] ^ 0xFFu;
    if (a.main_arc) {
        for (int i = 0; i < 3; i++) a.width[i] = j->width[i] * size;
        measure(&a);
    } else {
        a.width[0] = size; a.width[1] = -size; a.width[2] = 0.0f;                   /* 1 - u */
        a.length = a.line.length;
    }
    a.shake_seed = fx_u32(e + E_SEED) + which * 0x9E3779B1u;

    points_t p[GROUPS];
    const uint32_t m = light_point(steps);
    if (a.main_arc && !has_children && !checked && surely_outside(j, &a)) {
        eight_points(j, &a, m / 8, &p[0]);
        add_light(j, one_of(&p[0], m % 8), alpha);
        return;
    }

    /* the points, and the box around the ribbon (what is behind the last point is that point again) */
    f8 lo[3], hi[3];
    for (uint32_t g = 0; 8 * g <= steps; g++) {
        points_t* const q = &p[g];
        eight_points(j, &a, g, q);
        const f8 at[3] = { q->x, q->y, q->z };
        for (int i = 0; i < 3; i++) {
            const f8 l = f8_sub(at[i], q->w), h = f8_add(at[i], q->w);
            lo[i] = g ? f8_min(lo[i], l) : l;
            hi[i] = g ? f8_max(hi[i], h) : h;
        }
    }
    const __m128 box_lo = _mm_setr_ps(f8_least(lo[0]), f8_least(lo[1]), f8_least(lo[2]), 0.0f);
    const __m128 box_hi = _mm_setr_ps(f8_most(hi[0]), f8_most(hi[1]), f8_most(hi[2]), 0.0f);
    if (_mm_movemask_ps(_mm_cmple_ps(magnitude(_mm_add_ps(box_lo, box_hi)), fx_all(1.0e30f))) != 15) return;     /* not numbers: a broken setting */
    if (has_children) move_children(j, arc, p, steps);
    if (a.main_arc) add_light(j, one_of(&p[m / 8], m % 8), alpha);
    if (checked) check_box(j, &a, box_lo, box_hi);
    if (outside(j, box_lo, box_hi, _mm_setzero_ps())) return;

    put_points(j, &a, arc, p, scroll, alpha);
    j->box_min = _mm_min_ps(j->box_min, box_lo);
    j->box_max = _mm_max_ps(j->box_max, box_hi);
    arc[A_POINTS] = (uint8_t)(steps + 1);
    j->drawn += steps + 1;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Births                                                                                                              */
/* ------------------------------------------------------------------------------------------------------------------ */
typedef struct { const uint8_t *shares, *places, *pairs; } births_t;

/* A child of `parent`, which has its point i at u on the line. */
static void begin_child(job_t* j, fx_random* r, const line_t* l, uint8_t* parent, uint32_t i, uint32_t seed)
{
    uint8_t* const e = j->e;
    const float u = (float)i / (float)parent[A_STEPS];
    const float size = fx_from_half(fx_u16(parent + A_SIZE)) * fx_curve(j->width, u) * fx_range(r, e + E_CHILD_SIZE);
    if (j->count >= CHILDREN_END || fx_f32(e + E_LEAST_CHILD) > size * j->size[0]) return;

    uint8_t* const c = j->arcs + ARC * j->count;
    memset(c, 0, ARC);
    memset(c + A_CHILDREN, 0xFF, MAX_STEPS);
    parent[A_CHILDREN + i] = (uint8_t)j->count++;
    fx_put32(c + A_SEED, seed);
    fx_put16(c + A_SIZE, fx_to_half(size));
    memcpy(c + A_BIRTH, parent + A_BIRTH, 4);
    const float reach = fx_range(r, e + E_CHILD_REACH);
    const float left = (float)(int32_t)(fx_u32(parent + A_DEATH) - (uint32_t)j->now) * TICK, wanted = fx_range(r, e + E_CHILD_LIFE);
    const float life = wanted > left ? left : wanted;
    fx_put32(c + A_DEATH, (uint32_t)j->now + (uint32_t)(int32_t)((life > 0.0f ? life : 0.0f) * 1440.0f + 0.5f));
    c[A_STEPS] = CHILD_STEPS;

    /* where it starts, and which way the parent goes there */
    float at[4] = { 0 }, way[4] = { 0 };
    for (int k = 0; k < 3; k++) {
        at[k] = ((l->d[k] * u + l->c[k]) * u + l->b[k]) * u + l->c0[k];
        way[k] = (3.0f * l->d[k] * u + 2.0f * l->c[k]) * u + l->b[k];
    }
    const __m128 dir = fx_unit(_mm_loadu_ps(way), _mm_setr_ps(1.0f, 0, 0, 0));
    /* a random direction whose angle with that one is in a range */
    const float x = fx_share(r) * 2.0f - 1.0f, y = fx_share(r) * 2.0f - 1.0f, z = fx_share(r) * 2.0f - 1.0f;
    __m128 to = fx_unit(_mm_setr_ps(x, y, z, 0.0f), dir);
    const float cosine = fx_dot3(dir, to), cos0 = fx_f32(e + E_CHILD_COS), cos1 = fx_f32(e + E_CHILD_COS + 4);
    if (cosine > cos0 || cos1 > cosine) {
        const __m128 across = fx_unit(_mm_sub_ps(to, _mm_mul_ps(dir, fx_all(cosine))), fx_across(dir));
        __m128 s, k;
        fx_sincos(fx_all(fx_f32(e + (cosine > cos0 ? E_CHILD_ANGLE : E_CHILD_ANGLE + 4))), &s, &k);
        to = fx_mad(dir, k, _mm_mul_ps(across, s));
    }
    const __m128 start = _mm_loadu_ps(at);
    fx_put_vec3(c + A_START, start);
    fx_put_vec3(c + A_END, fx_mad(to, fx_all(reach * l->length), start));

    /* its colours and its texture go on where the parent's are */
    const float parent_colour = (float)parent[A_COLOUR] * (1.0f / 255.0f), colour = (1.0f - parent_colour) * u + parent_colour;
    c[A_COLOUR] = (uint8_t)(colour * 255.0f + 0.5f);
    const float scroll = fx_from_half(fx_u16(parent + A_SCROLL)) + colour;
    fx_put16(c + A_SCROLL, fx_to_half(scroll - (float)(int32_t)scroll));
    memcpy(c + A_SPEED, parent + A_SPEED, 2);
    c[A_KEY] = parent[A_KEY];
}

/* 0 = it names places that are not there (nothing of the game's is changed then) */
static int begin_arcs(job_t* j, fx_random* r, const births_t* b)
{
    uint8_t* const e = j->e;
    const uint32_t born = e[E_BORN], first = j->count, places = fx_u16(e + E_PLACES), pairs = fx_u16(e + E_PAIRS);
    const int between_places = fx_u32(e + E_START_KIND) == 2;
    if (between_places && (!places || !pairs)) return 0;
    uint32_t seed = fx_draw(r) & 0x3FFFFFFFu;
    for (uint32_t i = 0; i < born; i++) {
        uint8_t* const a = j->arcs + ARC * (first + i);
        memset(a, 0, ARC);
        memset(a + A_CHILDREN, 0xFF, MAX_STEPS);
        fx_put32(a + A_SEED, seed++);
        a[A_PARENT] = 0xFF;
        a[A_STEPS] = MAX_STEPS;
        fx_put16(a + A_SIZE, 0x3C00u);                          /* 1 */
        const float life = fx_range(r, e + E_LIFE);
        fx_put32(a + A_BIRTH, (uint32_t)j->now);
        fx_put32(a + A_DEATH, (uint32_t)j->now + (uint32_t)(int32_t)((life > 0.0f ? life : 0.0f) * 1440.0f + 0.5f));
        fx_put16(a + A_SCROLL, fx_to_half(fx_range(r, e + E_NEW_SCROLL)));
        fx_put16(a + A_SPEED, fx_to_half(fx_range(r, e + E_NEW_SPEED)));
        const uint32_t pick = fx_draw(r) % 255u + 1u;
        a[A_KEY] = pick <= b->shares[0] ? 0 : pick <= b->shares[1] ? 1 : 2;
        if (between_places) {
            const uint8_t* const pair = b->pairs + 4u * (fx_draw(r) % pairs);
            const uint32_t from = fx_u16(pair), to = fx_u16(pair + 2);
            if (from >= places || to >= places) return 0;
            const __m128 p0 = fx_vec3(b->places + 16u * from), p1 = fx_vec3(b->places + 16u * to), way = _mm_mul_ps(_mm_sub_ps(p1, p0), fx_all(0.33f));
            fx_put_vec3(a + A_START, p0);
            fx_put_vec3(a + A_END, p1);
            fx_put_vec3(a + A_OUT, way);
            fx_put_vec3(a + A_IN, way);
        }
        static const uint16_t wave[6] = { E_NEW_WAVE_T, E_NEW_WAVE_T, E_NEW_WAVE_A, E_NEW_WAVE_A, E_NEW_WAVE_S, E_NEW_WAVE_S };
        for (uint32_t k = 0; k < 6; k++) {
            const float speed = fx_range(r, e + wave[k]) * 1000.0f;
            fx_put16(a + A_WAVES + 2 * k, speed > 0.0f ? (uint32_t)(int64_t)speed : 0u);
        }
    }
    j->count += born;

    float chance[3];
    for (int i = 0; i < 3; i++) chance[i] = fx_f32(e + E_CHILD_CURVE + 4 * i);
    if (chance[0] <= 0.0f && chance[1] <= 0.0f && chance[2] <= 0.0f) return 1;
    for (uint32_t i = 0; i < born; i++) {
        uint8_t* const a = j->arcs + ARC * (first + i);
        line_t l;
        arc_line(j, a, 0.0f, &l);
        for (uint32_t k = 0; k < MAX_STEPS; k++)
            if (fx_curve(chance, (float)k * (1.0f / MAX_STEPS)) > fx_share(r)) begin_child(j, r, &l, a, k, seed++);
    }
    return 1;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The whole step                                                                                                      */
/* ------------------------------------------------------------------------------------------------------------------ */
/* The settings that every arc needs */
static void prepare(job_t* j)
{
    const uint8_t* const e = j->e;
    float* const curves[4] = { j->size, j->alpha, j->width, j->shake };
    static const uint16_t at[4] = { E_SIZE_CURVE, E_ALPHA_CURVE, E_WIDTH_CURVE, E_SHAKE_CURVE };
    for (int k = 0; k < 4; k++)
        for (int i = 0; i < 3; i++) curves[k][i] = fx_f32(e + at[k] + 4 * i);
    j->is_shaken = j->shake[0] != 0.0f || j->shake[1] != 0.0f || j->shake[2] != 0.0f;
    j->eye = fx_vec(e + FX_VIEW_EYE);
    j->repeat = fx_f32(e + E_REPEAT);
    __m128 p[4];
    for (uint32_t i = 0; i < 4; i++) p[i] = fx_vec(e + FX_VIEW_PLANES + 16 * i);
    _MM_TRANSPOSE4_PS(p[0], p[1], p[2], p[3]);
    j->plane_x = p[0]; j->plane_y = p[1]; j->plane_z = p[2]; j->plane_w = p[3];
    j->place = fx_rows(e + E_PLACE);
    for (uint32_t i = 0; i < 4; i++) j->ends[i] = fx_vec3(e + E_LINE + 12 * i);
    j->angle0 = fx_f32(e + E_SWING_ANGLE); j->angle1 = fx_f32(e + E_SWING_ANGLE + 4);
    j->size0 = fx_f32(e + E_SWING_SIZE);   j->size1 = fx_f32(e + E_SWING_SIZE + 4);
    j->shift = fx_f32(e + E_SWING_SHIFT);  j->lift = fx_f32(e + E_LIFT);

    __m128 s, c;
    fx_sincos(fx_all(fx_f32(e + E_BEND)), &s, &c);
    j->max_bend = fx_lane0(c);
    j->first_step = fx_f32(e + E_STEP);
    j->step_range = fx_f32(e + E_STEP + 4) - j->first_step;
    const float near = fx_f32(e + E_TAPER_FROM), far = 1.0f - fx_f32(e + E_TAPER_TO);
    j->near_scale = __builtin_fabsf(near) >= 1.0e-4f ? 1.0f / near : 0.0f;
    j->far_scale = __builtin_fabsf(far) >= 1.0e-4f ? 1.0f / far : 0.0f;
    const float way = fx_f32(e + E_FADE_TO) - fx_f32(e + E_FADE_FROM);
    j->fade_scale = 1.0f / (way > 1.0f ? way : 1.0f);
    j->fade_to = fx_f32(e + E_FADE_TO);

    j->now = (int32_t)fx_u32(e + FX_VIEW_NOW);
    j->step = fx_f32(e + FX_VIEW_STEP);
    if (!e[E_SWING_ARCS]) {                                     /* one swing for all arcs; the births read it, too */
        const float seconds = (float)(int32_t)(fx_u32(e + E_SWING_FROM) - (uint32_t)j->now) * TICK;
        j->ends[2] = swing(j, seconds, j->ends[2], e + E_WAVES, 0);
        j->ends[3] = swing(j, seconds + j->shift, j->ends[3], e + E_WAVES, 1);
    }
}

/* All arcs shine for a while and pause for a while together: how old they are, in lives; below 0 = in a pause. */
static float common_age(job_t* j, fx_random* r)
{
    uint8_t* const e = j->e;
    float age = (float)(int32_t)((uint32_t)j->now - fx_u32(e + E_ALL_BIRTH)) * TICK, life = fx_f32(e + E_ALL_NOW);
    if (age > life) {
        if (j->unclear) j->unclear->why |= FX_RANDOM;
        /* the next time begins behind a pause */
        const float round = life + fx_range(r, e + E_ALL_PAUSE), next = fx_range(r, e + E_ALL_LIFE);
        const float rounds = round > 1.0e-4f ? __builtin_floorf((age - life) / round) + 1.0f : 1.0f;
        fx_put32(e + E_ALL_BIRTH, fx_u32(e + E_ALL_BIRTH) + (uint32_t)(int32_t)(rounds * round * 1440.0f + 0.5f));
        fx_putf(e + E_ALL_NOW, next);
        age = age - life - rounds * round;
        life = next;
    }
    return life > 0.0f ? age / life : 0.0f;
}

static int s_on, s_fair;
__attribute__((constructor)) static void read_switches(void) { s_on = fx_switch("arcs"); s_fair = short_frames_word("arcs"); }

/* Is the input what this file knows? `count` = the arcs that come with it */
static int is_known(const uint8_t* e)
{
    if (e[E_COUNT] + e[E_BORN] > ARCS_MAX || e[E_KEY_COUNT] > 8) return 0;
    return e[E_KEY_OF_ARC] || e[E_KEY_COUNT];
}
static int are_known(const uint8_t* arcs, uint32_t count)
{
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t* const a = arcs + ARC * i;
        if (a[A_STEPS] > MAX_STEPS) return 0;
        for (uint32_t k = 0; k < a[A_STEPS]; k++)
            if (a[A_CHILDREN + k] != 0xFF && a[A_CHILDREN + k] >= count) return 0;
    }
    return 1;
}

/* e, the arcs and `out` are changed in place; 0 = something is not there: they are not to be used. unclear: job_t */
static int step_all(uint8_t* e, uint8_t* arcs, uint8_t* out, const uint8_t* map, const births_t* births, uint32_t* points, unclear_t* unclear)
{
    job_t j;
    j.unclear = unclear;
    j.e = e; j.arcs = arcs; j.out = out; j.map = map;
    j.count = e[E_COUNT];
    j.drawn = 0;
    prepare(&j);
    j.fair = s_fair && !g_spu_jobrec_mode && !unclear && short_frame(j.step);
    fx_random r;
    fx_random_start(&r, fx_u32(e + E_SEED));
    if (e[E_BORN]) {
        if (!begin_arcs(&j, &r, births)) return 0;
        e[E_BORN] = 0;
        e[E_COUNT] = (uint8_t)j.count;
    }
    j.same_age = fx_f32(e + E_ALL_LIFE + 4) > 1.0e-4f;
    j.age_of_all = j.same_age ? common_age(&j, &r) : 0.0f;

    j.light = _mm_setzero_ps();
    j.lights = 0;
    j.box_min = fx_all(3.4e38f);
    j.box_max = fx_all(-3.4e38f);
    uint32_t alive = 0;
    for (uint32_t i = 0; i < j.count; i++) {
        uint8_t* const arc = arcs + ARC * i;
        arc[A_POINTS] = 0;
        if ((int32_t)fx_u32(arc + A_DEATH) <= j.now) continue;
        alive++;
        draw_arc(&j, i);
    }

    fx_put16(e + E_POINTS, j.drawn);
    e[E_ALIVE] = (uint8_t)alive;
    e[E_LIGHTS] = (uint8_t)j.lights;
    fx_put_vec3(e + E_LIGHT, j.light);
    fx_putf(e + E_LIGHT_POWER, _mm_cvtss_f32(FX_ALL(j.light, 3)));
    if (j.drawn) {
        fx_put_vec3(e + E_BOX, j.box_min);
        fx_put_vec3(e + E_BOX + 12, j.box_max);
    } else {                                                    /* none: the words the game knows for that */
        memset(e + E_BOX, 0xFF, 24);
        for (uint32_t i = 0; i < 3; i++) e[E_BOX + 4 * i] = 0x7F;
    }
    *points = j.drawn;
    return 1;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The job on the game's memory                                                                                        */
/* ------------------------------------------------------------------------------------------------------------------ */
typedef struct {
    uint8_t e[SETTINGS];
    uint8_t arcs[(ARCS_MAX + CHILDREN_END) * ARC];
    uint8_t out[(ARCS_MAX + CHILDREN_END) * (MAX_STEPS + 1) * POINT + 64];
    uint8_t seam[0x10000];              /* an input that lies in two pieces */
} work_t;
static work_t* get_work(void)
{
    static FX_TLS work_t* work;
    if (!work) work = (work_t*)_mm_malloc(sizeof *work, 64);
    return work;
}

static int run_arcs(wws_njob* nj, work_t* w)
{
    fx_input in;
    if (!nj->params || nj->params_len < 12) return fx_decline(nj, FX_PARAMS, 0, nj->params_len);
    const uint32_t state = fx_u32(nj->params + 8);
    if (!fx_open(&in, nj, 0)) return 0;
    uint8_t* const e = w->e;
    if ((state & 15u) || !fx_copy_part(&in, e, 0, SETTINGS)) return fx_decline(nj, FX_ADDRESS, state, in.size);
    if (!is_known(e)) return fx_decline(nj, FX_KIND, e[E_COUNT], e[E_BORN]);

    uint32_t at = SETTINGS, seam = 0;
    const uint8_t* map = NULL;
    births_t births = { NULL, NULL, NULL };
#define SEE(to, size) do {                                                                                              \
        (to) = fx_see(&in, at, (size), w->seam + seam, sizeof w->seam - seam);                                           \
        if (!(to)) return fx_decline(nj, FX_ADDRESS, at, (size));                                                        \
        if ((to) == w->seam + seam) seam += ((size) + 15u) & ~15u;                                                       \
        at += (size);                                                                                                    \
    } while (0)
    if (e[FX_VIEW_MAP]) SEE(map, FX_MAP_SIZE);
    if (e[E_BORN]) {
        SEE(births.shares, 16u);
        const uint32_t places = fx_u16(e + E_PLACES), pairs = fx_u16(e + E_PAIRS);
        if (places) {
            SEE(births.places, 16u * places);
            if (pairs) SEE(births.pairs, (4u * pairs + 15u) & ~15u);
        }
    }
#undef SEE
    const uint32_t count = e[E_COUNT], points_cursor = fx_u32(e + FX_VIEW_POINTS), arcs_cursor = fx_u32(e + FX_VIEW_RECORDS);
    if (!fx_copy_part(&in, w->arcs, at, count * ARC)) return fx_decline(nj, FX_ADDRESS, at, count * ARC);
    if (!are_known(w->arcs, count)) return fx_decline(nj, FX_NUMBER, at, count);
    if (!fx_cursor(nj, points_cursor) || !fx_cursor(nj, arcs_cursor)) return fx_decline(nj, FX_ADDRESS, points_cursor, arcs_cursor);
    const int checked = fx_is_checked(nj);
    unclear_t unclear = { checked && e[E_BORN] ? FX_RANDOM : 0, 0.0f };
    uint32_t points;
    if (!step_all(e, w->arcs, w->out, map, &births, &points, checked ? &unclear : NULL)) return fx_decline(nj, FX_NUMBER, at, count);
    if (unclear.why) return fx_decline(nj, unclear.why & FX_RANDOM ? FX_RANDOM : FX_CLOSE, state, count);

    /* from here on it is done */
    const uint32_t points_size = (points * POINT + 15u) & ~15u, arcs_size = e[E_COUNT] * ARC;
    memset(w->out + points * POINT, 0, points_size - points * POINT);
    const uint32_t points_at = fx_room(nj, points_cursor, fx_u32(e + FX_VIEW_POINTS_END), points_size);
    const uint32_t arcs_at = fx_room(nj, arcs_cursor, fx_u32(e + FX_VIEW_RECORDS_END), arcs_size);
    fx_put32(e + E_POINTS_AT, points_at);
    fx_put32(e + E_ARCS_AT, arcs_at);
    uint8_t* m = NULL;
    if (arcs_at) {
        m = fx_marks(nj, arcs_size);
        if (m) mark_arcs(m, w->arcs, e[E_COUNT]);
        fx_put(nj, arcs_at, w->arcs, arcs_size, m);
    }
    if (points_at) {
        m = fx_marks(nj, points_size);
        if (m) {
            mark_points(e, w->arcs, e[E_COUNT], m, w->out);
            memset(m + points * POINT, FX_NOBODY, points_size - points * POINT);
        }
        fx_put(nj, points_at, w->out, points_size, m);
    }
    m = fx_marks(nj, SETTINGS - E_PLACE);
    if (m) mark_state(m, e);
    fx_put_last(nj, state, e + E_PLACE, SETTINGS - E_PLACE, m);
    return 1;
}
static int run(wws_njob* nj)
{
    fx_run_begins(nj);
    work_t* const w = s_on ? get_work() : NULL;
    if (!w) return 0;
    const unsigned floats = fx_floats_on();
    const int done = run_arcs(nj, w);
    fx_floats_off(floats);
    return done;
}
SPU_NJOB(jobmod_153e826b5ad3_e64e0, "arcs", run, 0x1, WWS_NMOD_ANY_ORDER | WWS_NMOD_MARKED, .rel = 1e-5f, .abs = 0.005f, .reasons = fx_reasons)

/* an emitter with few arcs is no job: small_jobs.h. (An arc is up to 22 points; one of four is in view.) */
static uint32_t how_much(const uint8_t* state) { return 20u * (state[E_COUNT - E_PLACE] + state[E_BORN - E_PLACE]); }
const small_job small_job_arcs = { run, SETTINGS, E_PLACE, how_much };

/* ------------------------------------------------------------------------------------------------------------------ */
/* The same inside the translated job                                                                                  */
/* ------------------------------------------------------------------------------------------------------------------ */
/* 0x8438: r3 = E, r4 = a light map or 0, r5..r7 = for births, r8 = the arcs, r9 = room for the points. */
static int arcs_step(spu_context* ctx)
{
    const uint32_t e = ctx->gpr[3]._u32[0], map = ctx->gpr[4]._u32[0], arcs = ctx->gpr[8]._u32[0], out = ctx->gpr[9]._u32[0];
    const uint32_t shares = ctx->gpr[5]._u32[0], places = ctx->gpr[6]._u32[0], pairs = ctx->gpr[7]._u32[0], sp = ctx->gpr[1]._u32[0];
    enum { VARIABLES_END = 0xB380 };                            /* the module's own */
    if ((g_spu_jobrec_mode & SPU_JOBREC_RECORD) || fx_ps3_wanted()) return 0;     /* a recording is what the PS3's code does */
    if (((e | arcs | out | sp) & 15u) || e < VARIABLES_END || out < VARIABLES_END || arcs < VARIABLES_END || sp > 0x40000u - 32u ||
        e + SETTINGS > sp - 0x1000u || !is_known(ctx->ls + e)) return 0;
    const uint32_t count = ctx->ls[e + E_COUNT], born = ctx->ls[e + E_BORN], most = born ? count + born + CHILDREN_END : count;
    work_t* const w = get_work();
    if (!w || arcs + most * ARC > sp - 0x1000u || out + most * (MAX_STEPS + 1) * POINT > sp - 0x1000u) return 0;
    if (!fx_in_store(map, FX_MAP_SIZE) || !fx_in_store(shares, 16) || !fx_in_store(places, 16u * fx_u16(ctx->ls + e + E_PLACES)) ||
        !fx_in_store(pairs, 4u * fx_u16(ctx->ls + e + E_PAIRS)) || !are_known(ctx->ls + arcs, count)) return 0;

    memcpy(w->e, ctx->ls + e, SETTINGS);
    memcpy(w->arcs, ctx->ls + arcs, count * ARC);
    const births_t births = { ctx->ls + shares, ctx->ls + places, ctx->ls + pairs };
    const unsigned floats = fx_floats_on();
    uint32_t points = 0;
    const int done = step_all(w->e, w->arcs, w->out, ctx->ls[e + FX_VIEW_MAP] ? ctx->ls + map : NULL, &births, &points, NULL);
    fx_floats_off(floats);
    if (!done) return 0;
    memcpy(ctx->ls + e, w->e, SETTINGS);
    memcpy(ctx->ls + arcs, w->arcs, w->e[E_COUNT] * ARC);
    memcpy(ctx->ls + out, w->out, points * POINT);
    return 1;
}

SPU_NATIVE(jobmod_153e826b5ad3_e64e0, 0x8438, arcs_step)
