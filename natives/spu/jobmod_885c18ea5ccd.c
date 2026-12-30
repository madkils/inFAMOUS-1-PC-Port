/* jobmod_885c18ea5ccd.c -- the sparks job: one emitter's sparks, one frame (entry 0x8AE8, module base 0x4000).
 *
 * WHAT THE JOB DOES
 * A spark is a point with a start, a speed and a time of birth; gravity bends its way. The game keeps an emitter as a
 * settings block (0x2A0 bytes, called IN here) and its sparks, 32 bytes each (384 at most). A job gets both and writes a
 * ribbon for each spark that can be seen: the way it flew in the last IN+0x200 seconds, in up to three pieces, 28 bytes
 * per point.
 *
 *   1. The view's position and four planes, and up to two planes to jump off, are brought into the emitter's space.
 *   2. New sparks are born (their number is at IN+0x278): fx_birth.h.
 *   3. Dead sparks are left out, the others move up in the list.
 *   4. A spark that has met one of the emitter's planes ends there, and a new one starts from that point.
 *   5. The points of the ribbon: place, speed, width, colour, and the time as the texture position. Nothing is written for a
 *      ribbon outside of the view, too far away, or behind the light map's or the fog's veil. A box around the others is kept.
 *
 * WHERE EVERYTHING IS
 * Buffer set 0, a DMA list: IN; a light map (FX_MAP_SIZE) if IN+0x7C is set; with births AT_SIZE bytes of where the emitter is and
 * the mesh's points (16 bytes each) and triangles (12); the sparks of the last frame. Out: IN+0x210 .. +0x2A0 where parameter 2
 * says, sparks and points into the frame's two buffers whose cursors IN names. All of it is computed first and written last.
 *
 * WHAT RUNS WHEN
 *   run          the whole job on the game's memory (njob.h). It declines only on what cannot be: more than ROOM sparks, a ribbon
 *                of no or more than three pieces, more than two planes, a kind of birth or a corner of a mesh that is not there,
 *                memory that is not there.
 *   sparks_step  0x5FD0 of the translated job, the same computation on the local store: when run() has declined or is off
 *                (PS3_PC_FX without `sparks`, fx_pc.h). PS3_SPU_NATIVE=0: the translated code does everything.
 *
 * HOW IT IS FAST
 * One pass over the sparks, eight at a time: who lives, who meets a plane, and the box around each ribbon. The living are copied
 * on as they are. Only the ribbons in view, collected until there are eight, get their points, directions and colours.
 *
 * WHAT DIFFERS FROM THE PS3
 *   - The numbers behind a birth and a jump come from another generator (fx_pc.h): the same ranges and distributions, not the same
 *     sparks. How many are born, how long they live and which die when is the same; so is what a plane does to a spark.
 *   - Sums are rounded, not cut off. A spark's way is computed from its start each time, so nothing adds up: a place is right to
 *     1 / 1000 of a unit, a direction to 1 in 2700, a colour to 1 of 255.
 */
#include "fx_birth.h"
#include "fx_check.h"
#include "small_jobs.h"

/* ------------------------------------------------------------------------------------------------------------------ */
/* Layouts                                                                                                             */
/* ------------------------------------------------------------------------------------------------------------------ */
enum {
    /* IN: the emitter's settings. f = float, w = word, b = byte. The first 0x138 bytes are the view (FX_VIEW_*); what births need
     * is in fx_birth.h. */
    IN_FADE_START   = 0x17C,    /* f, f: seen less and less between these distances */
    IN_FADE_END     = 0x180,
    IN_COLOURS      = 0x1D0,    /* 4 b each: r g b a */
    IN_WIDTH        = 0x1E0,    /* 3f: a + b s + c s^2; s: 0 = head, 1 = tail */
    IN_BOUNCE       = 0x1EC,    /* 2f: a range: how much of the speed into a plane comes back, */
    IN_FRICTION     = 0x1F4,    /* 2f: a range: and how much of the speed along it is lost */
    IN_SCATTER      = 0x1FC,    /* f: 0..1: how far from there to a random direction */
    IN_TRAIL        = 0x200,    /* f: seconds a ribbon is long */
    IN_PIECES       = 0x204,    /* b */
    IN_COLOUR_COUNT = 0x205,    /* b */
    IN_PLAIN        = 0x206,    /* b: 0: the colours run along the ribbon; else each spark has one of them */
    IN_PLACE        = 0x210,    /* 3 rows of 4f: the world -> the emitter's space. From here on IN is sent back. */
    IN_PLANES       = 0x240,    /* 2 planes to jump off */
    IN_PLANE_COUNT  = 0x260,    /* b */
    IN_POINTS_AT    = 0x264,    /* w: where the points went, 0 = no room */
    IN_POINTS       = 0x268,    /* w: how many */
    IN_SPARKS_AT    = 0x26C,    /* w: where the sparks went */
    IN_COUNT        = 0x270,    /* w */
    IN_SEED         = 0x274,    /* w */
    IN_BORN         = 0x278,    /* w */
    IN_BOX          = 0x27C,    /* 3f min, 3f max */
    IN_GRAVITY      = 0x294,    /* 3f */
    SETTINGS        = 0x2A0,

    /* a spark */
    SPARK           = 32,
    P_START         = 0x00,     /* 3f */
    P_SPEED         = 0x0C,     /* 3f */
    P_BIRTH         = 0x18,     /* w */
    P_LIFE          = 0x1C,     /* half float: seconds */
    P_COLOUR        = 0x1E,     /* b */
    SPARKS_MAX      = 384,      /* no spark jumps off a plane when there are so many */
    ROOM            = 1024,     /* (the emitter never has more than SPARKS_MAX) */

    POINT           = 28,       /* a point of a ribbon: 3f place, f width; halves: 3 direction, time; 4 b colour */
    PLANES_MAX      = 2,
    PIECES_MAX      = 3,
};

/* ------------------------------------------------------------------------------------------------------------------ */
/* One emitter                                                                                                         */
/* ------------------------------------------------------------------------------------------------------------------ */
/* What lies behind IN, each NULL if it is not there */
typedef struct { const uint8_t *map, *at, *points, *faces, *old; } parts_t;

/* Ribbons that are in view, until there are enough of them: an array for each quantity, eight written at a time */
enum { V_START, V_SPEED = 3, V_LO = 6, V_HI = 9, V_TIME = 12, V_STEP, V_TAIL, V_COLOUR, V_FIELDS, VISIBLE = 64 };

typedef struct {
    uint8_t* in;
    const uint8_t* map;
    int fog;
    uint32_t pieces, planes, plain, colours;
    int32_t now;
    float gravity[3], width[3], eye[3], view[4][4], plane[PLANES_MAX][4];
    float trail, per_trail, per_piece, fade_end, fade_scale;
    uint32_t colour[8];
    fx_random random;

    uint8_t* more;                      /* sparks that have jumped off a plane */
    uint32_t jumped, total;             /* total: the list with those and the dead ones */
    uint8_t* points;                    /* the next one's place */
    uint32_t drawn;
    __m128 lo[3], hi[3];                /* the box, by coordinates */
    uint32_t seen;                      /* in: */
    float visible[V_FIELDS][VISIBLE + 16];
} emitter;

static int s_on;
__attribute__((constructor)) static void read_switches(void) { s_on = fx_switch("sparks"); }

/* 1. The settings, in the emitter's space */
static void prepare(emitter* e, uint8_t* in, const parts_t* parts, const fx_place* into)
{
    const fx_place back = fx_inverse(into);
    float f[4];
    e->in = in;
    e->map = parts->map;
    e->fog = in[FX_VIEW_FOG];
    e->pieces = in[IN_PIECES];
    e->planes = in[IN_PLANE_COUNT];
    e->plain = in[IN_PLAIN];
    e->colours = in[IN_COLOUR_COUNT];
    e->now = (int32_t)fx_u32(in + FX_VIEW_NOW);
    _mm_storeu_ps(f, fx_placed(into, fx_vec(in + FX_VIEW_EYE)));
    for (int i = 0; i < 3; i++) {
        e->eye[i] = f[i];
        e->gravity[i] = fx_f32(in + IN_GRAVITY + 4 * i);
        e->width[i] = fx_f32(in + IN_WIDTH + 4 * i);
    }
    for (int i = 0; i < 4; i++) _mm_storeu_ps(e->view[i], fx_moved_plane(&back, into, fx_vec(in + FX_VIEW_PLANES + 16 * i)));
    for (uint32_t i = 0; i < e->planes; i++) {
        const __m128 p = fx_moved_plane(&back, into, fx_vec(in + IN_PLANES + 16 * i));
        _mm_storeu_ps(e->plane[i], p);
        fx_put_vec(in + IN_PLANES + 16 * i, p);                 /* (it goes back to the game like that) */
    }
    e->trail = fx_f32(in + IN_TRAIL);
    e->per_trail = e->trail != 0.0f ? 1.0f / e->trail : 0.0f;
    e->per_piece = 1.0f / (float)e->pieces;
    e->fade_end = fx_f32(in + IN_FADE_END);
    const float fade = e->fade_end - fx_f32(in + IN_FADE_START);
    e->fade_scale = 1.0f / (fade > 1.0f ? fade : 1.0f);
    memcpy(e->colour, in + IN_COLOURS, sizeof e->colour);
    e->jumped = e->drawn = e->seen = 0;
    for (int i = 0; i < 3; i++) { e->lo[i] = fx_all(3.4e38f); e->hi[i] = fx_all(-3.4e38f); }
}

/* 2. n new sparks at p; 0 = the mesh is broken */
static int begin_sparks(emitter* e, const parts_t* parts, const fx_place* into, uint8_t* p, uint32_t n)
{
    fx_birth birth;
    fx_birth_start(&birth, e->in, parts->at, parts->points, parts->faces, into);
    for (uint32_t i = 0; i < n; i++, p += SPARK) {
        __m128 pos, vel;
        if (!fx_birth_next(&birth, &e->random, &pos, &vel)) return 0;
        fx_put_vec3(p + P_START, pos);
        fx_put_vec3(p + P_SPEED, vel);
        fx_put32(p + P_BIRTH, (uint32_t)e->now);
        fx_put16(p + P_LIFE, fx_to_half(fx_range(&e->random, e->in + BIRTH_LIFE)));
        p[P_COLOUR] = fx_birth_colour(parts->at, e->colours, fx_draw(&e->random));
        p[P_COLOUR + 1] = 0;
    }
    return 1;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* 5. The ribbons in view                                                                                              */
/* ------------------------------------------------------------------------------------------------------------------ */
/* the emitter's colours along a ribbon, evenly spread; s: 0 = the first one, 1 = behind the last */
FX_INLINE i8x colours(const emitter* e, f8 s)
{
    const i8x last = i8_all((int32_t)(e->colours ? e->colours - 1 : 0));
    const f8 x = f8_max(f8_mul(s, f8_all((float)e->colours)), f8_zero());
    const i8x from = i8_min(f8_whole(x), last), to = i8_min(i8_add(from, i8_all(1)), last);
    return i8_mix_bytes(i8_table8(e->colour, from), i8_table8(e->colour, to), f8_clamp01(f8_sub(x, f8_of(from))));
}

/* the points of the `n` ribbons from number `first` on */
FX_INLINE void draw8(emitter* e, uint32_t first, uint32_t n)
{
#define FIELD(k) f8_load(&e->visible[k][first])
    const f8 one = f8_all(1.0f), half = f8_all(0.5f);
    f8 from_eye[3], d2 = f8_zero();
    for (int i = 0; i < 3; i++) {
        from_eye[i] = f8_sub(f8_mul(f8_add(FIELD(V_LO + i), FIELD(V_HI + i)), half), f8_all(e->eye[i]));
        d2 = f8_mad(from_eye[i], from_eye[i], d2);
    }
    f8 opacity = f8_clamp01(f8_mul(f8_sub(f8_all(e->fade_end), f8_root(d2)), f8_all(e->fade_scale)));
    if (__builtin_expect(e->map || e->fog, 0)) {
        float at[3][8], left[8] = { 0 };
        for (int i = 0; i < 3; i++) f8_store(at[i], from_eye[i]);
        for (uint32_t i = 0; i < n; i++) {
            const __m128 v = _mm_setr_ps(at[0][i], at[1][i], at[2][i], 0.0f);
            left[i] = e->map ? fx_seen_in_map(e->in, e->map, v) : 1.0f;
            if (e->fog) left[i] *= fx_seen_in_fog(e->in, v);
        }
        opacity = f8_mul(opacity, f8_load(left));
    }
    const f8 some = f8_and(f8_first(n), f8_ge(opacity, f8_all(1.0f / 255.0f)));
    const uint32_t mask = f8_mask(some);
    if (!mask) return;
    for (int i = 0; i < 3; i++) {
        const f8 lo = f8_pick(f8_all(3.4e38f), FIELD(V_LO + i), some), hi = f8_pick(f8_all(-3.4e38f), FIELD(V_HI + i), some);
        e->lo[i] = _mm_min_ps(e->lo[i], _mm_min_ps(f8_low(lo), f8_high(lo)));
        e->hi[i] = _mm_max_ps(e->hi[i], _mm_max_ps(f8_low(hi), f8_high(hi)));
    }

    const f8 time = FIELD(V_TIME), step = FIELD(V_STEP), tail = FIELD(V_TAIL), tail_step = f8_mul(step, f8_all(e->per_trail));
    const i8x low = i8_all(0xFFFF), own = i8_table8(e->colour, i8_and(i8_right(i8_as(FIELD(V_COLOUR)), 8), i8_all(7)));
    f8 row[PIECES_MAX + 1][8];
    for (uint32_t p = 0; p <= e->pieces; p++) {
        const f8 k = f8_all((float)p), t = f8_mad(step, k, time), s = f8_nms(tail_step, k, tail);
        f8 speed[3], v2 = f8_zero();
#define WORD(v) f8_as(i8_swap(i8_as(v)))
        for (int i = 0; i < 3; i++) {
            const f8 g = f8_all(e->gravity[i]), v = FIELD(V_SPEED + i);
            row[p][i] = WORD(f8_mad(f8_mad(f8_mul(g, half), t, v), t, FIELD(V_START + i)));
            speed[i] = f8_mad(g, t, v);
            v2 = f8_mad(speed[i], speed[i], v2);
        }
        const f8 flies = f8_gt(v2, f8_all(1.0e-20f)), per = f8_per_root(f8_max(v2, f8_all(1.0e-20f)));
        for (int i = 0; i < 3; i++) speed[i] = f8_pick(i ? f8_zero() : one, f8_mul(speed[i], per), flies);
#define HALVES(a, b) f8_as(i8_swap(i8_or(i8_left(f8_to_half(a), 16), i8_and(f8_to_half(b), low))))
        row[p][3] = WORD(f8_curve(e->width, s));
        row[p][4] = HALVES(speed[0], speed[1]);
        row[p][5] = HALVES(speed[2], f8_sub(one, s));
        row[p][6] = f8_as(i8_faded(e->plain ? own : colours(e, s), opacity));
        row[p][7] = f8_zero();
#undef HALVES
#undef WORD
        f8_transpose(row[p]);
    }
#undef FIELD
    for (uint32_t m = mask; m; m &= m - 1) {
        const uint32_t i = (uint32_t)__builtin_ctz(m);
        for (uint32_t p = 0; p <= e->pieces; p++, e->points += POINT) f8_store((float*)(void*)e->points, row[p][i]);   /* (the next one covers its last word) */
    }
    e->drawn += (uint32_t)__builtin_popcount(mask) * (e->pieces + 1);
}
static __attribute__((noinline)) void draw(emitter* e)
{
    for (uint32_t i = 0; i < e->seen; i += 8) draw8(e, i, e->seen - i < 8 ? e->seen - i : 8);
    e->seen = 0;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* 4. A spark meets a plane                                                                                            */
/* ------------------------------------------------------------------------------------------------------------------ */
/* When does a t^2 + b t + c become 0? `now`: it does not (nothing changes). A time that is not above 0: it never does. */
static float time_of_zero(float a, float b, float c, float now)
{
    if (__builtin_fabsf(a) < 1.0e-4f) return __builtin_fabsf(b) < 1.0e-4f ? now : -c / b;
    const float d = b * b - 4.0f * a * c;
    if (d < 0.0f) return 0.0f;
    const float per = 0.5f / a, r = fx_root(d) * per, middle = -b * per;
    if (__builtin_fabsf(r) < 1.0e-4f) return middle;
    const float x = middle + r, y = middle - r, first = x < y ? x : y;
    return first < 1.0e-4f ? (x < y ? y : x) : first;
}

/* The spark p, `age` old, is behind plane k and goes on. It ends where it met the plane, and one that jumps off begins there.
 * Returns when that was; its life (at `life`) ends then too.
 * The sums are cut off toward zero as on the PS3 (see meet): on which side of the plane the last digit puts the new one decides
 * whether a spark that hardly jumps any more ends here or jumps on. (A function of its own: no sum is moved out of that rounding.) */
static __attribute__((noinline)) float jump(emitter* e, const uint8_t* p, uint32_t k, float age, uint8_t* life)
{
    const __m128 start = fx_vec3(p + P_START), speed = fx_vec3(p + P_SPEED), plane = _mm_loadu_ps(e->plane[k]);
    const __m128 gravity = _mm_setr_ps(e->gravity[0], e->gravity[1], e->gravity[2], 0.0f);
    const float t = time_of_zero(fx_dot3(gravity, plane) * 0.5f, fx_dot3(speed, plane), fx_dot3(start, plane) - e->plane[k][3], age);
    if (!(t > 0.0f) || e->total >= SPARKS_MAX) { fx_put16(life, fx_to_half(age)); return age; }
    const float all = fx_from_half(fx_u16(p + P_LIFE));
    fx_put16(life, fx_to_half(t));

    const __m128 pull = _mm_mul_ps(gravity, fx_all(t));
    __m128 at = fx_mad(fx_mad(pull, fx_all(0.5f), speed), fx_all(t), start), v = _mm_add_ps(speed, pull);
    const float into = fx_dot3(plane, v);
    if (into > -1.0e-4f) return t;
    const __m128 in = _mm_mul_ps(fx_all(into), fx_xyz(plane)), along = _mm_sub_ps(v, in);
    const float keep = 1.0f - fx_range(&e->random, e->in + IN_FRICTION), back = fx_range(&e->random, e->in + IN_BOUNCE);
    v = _mm_sub_ps(_mm_mul_ps(along, fx_all(keep)), _mm_mul_ps(in, fx_all(back)));
    const float v2 = fx_dot3(v, v);
    if (v2 > 1.0e-4f) {                                         /* turned some way to a random direction away from the plane */
        const float x = fx_share(&e->random) - 0.5f, y = fx_share(&e->random) - 0.5f, z = fx_share(&e->random) - 0.5f;
        __m128 way = fx_unit(_mm_setr_ps(x, y, z, 0.0f), _mm_setr_ps(0, 0, 1.0f, 0));
        if (fx_dot3(way, plane) < 0.0f) way = _mm_sub_ps(_mm_setzero_ps(), way);
        v = fx_mad(_mm_sub_ps(_mm_mul_ps(way, fx_all(fx_root(v2))), v), fx_all(fx_f32(e->in + IN_SCATTER)), v);
    }
    uint8_t* const q = e->more + SPARK * e->jumped++;
    e->total++;
    fx_put_vec3(q + P_START, at);
    fx_put_vec3(q + P_SPEED, v);
    fx_put32(q + P_BIRTH, fx_u32(p + P_BIRTH) + (uint32_t)(int32_t)(t * 1440.0f + 0.5f));
    fx_put16(q + P_LIFE, fx_to_half(all - t));
    q[P_COLOUR] = p[P_COLOUR];
    q[P_COLOUR + 1] = 0;
    return t;
}

/* the sparks of the mask `hits` have met plane k */
static void meet(emitter* e, const uint8_t* from, uint32_t hits, uint32_t k, const float ages[8], float heads[8], uint8_t end[8][2])
{
    const unsigned rounding = _mm_getcsr();
    _mm_setcsr(rounding | _MM_ROUND_TOWARD_ZERO);
    for (; hits; hits &= hits - 1) {
        const uint32_t i = (uint32_t)__builtin_ctz(hits);
        heads[i] = jump(e, from + SPARK * i, k, ages[i], end[i]);
    }
    _mm_setcsr(rounding);
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* 3. All sparks                                                                                                       */
/* ------------------------------------------------------------------------------------------------------------------ */
/* n sparks at `from`; the living go to `to`, one behind the other. Returns the place behind them. */
static __attribute__((noinline)) uint8_t* step_all(emitter* e, const uint8_t* from, uint32_t n, uint8_t* to)
{
    const f8 zero = f8_zero(), half = f8_all(0.5f);
    uint8_t rest[8 * SPARK];
    for (uint32_t i = 0; i < n; i += 8, from += 8 * SPARK) {
        uint32_t valid = 255;
        if (n - i < 8) {
            memset(rest, 0, sizeof rest);
            memcpy(rest, from, (n - i) * SPARK);
            from = rest;
            valid = (1u << (n - i)) - 1u;
        }
        f8 w[8];
        for (uint32_t k = 0; k < 8; k++) w[k] = f8_as(i8_swap(i8_load(from + SPARK * k)));
        f8_transpose(w);
        const f8 *const start = w, *const speed = w + 3;
        const f8 age = f8_mul(f8_of(i8_sub(i8_all(e->now), i8_as(w[6]))), f8_all(1.0f / 1440.0f)), life = f8_from_half(i8_right(i8_as(w[7]), 16));
        const f8 lives = f8_gt(life, age);
        /* (the tail is there for a while after the head has died) */
        const uint32_t kept = valid & f8_mask(f8_or(lives, f8_gt(f8_add(life, f8_all(e->trail)), age)));
        if (!kept) continue;
        const uint32_t shown = kept & f8_mask(f8_ge(age, zero));
        f8 head = f8_pick(life, age, lives);

        uint32_t ended = 0;
        uint8_t end[8][2];
        if (e->planes) {
            f8 place[3], way[3];
            for (int k = 0; k < 3; k++) {
                const f8 g = f8_all(e->gravity[k]);
                place[k] = f8_mad(f8_mad(f8_mul(g, half), age, speed[k]), age, start[k]);
                way[k] = f8_mad(g, age, speed[k]);
            }
            for (uint32_t p = 0; p < e->planes; p++) {
                const float* const q = e->plane[p];
                const f8 a = f8_all(q[0]), b = f8_all(q[1]), c = f8_all(q[2]);
                const f8 behind = f8_gt(f8_all(q[3]), f8_mad(a, place[0], f8_mad(b, place[1], f8_mul(c, place[2]))));
                const f8 leaves = f8_gt(f8_mad(a, way[0], f8_mad(b, way[1], f8_mul(c, way[2]))), zero);
                uint32_t hits = f8_mask(f8_andnot(leaves, f8_and(behind, lives))) & shown & ~ended;
                if (__builtin_expect(!hits, 1)) continue;
                ended |= hits;
                float ages[8], heads[8];
                f8_store(ages, age);
                f8_store(heads, head);
                meet(e, from, hits, p, ages, heads, end);
                head = f8_load(heads);
            }
        }

        /* the box around each ribbon: from `trail` seconds ago, or its birth, to its head */
        const f8 time = f8_max(f8_sub(age, f8_all(e->trail)), zero), step = f8_mul(f8_sub(head, time), f8_all(e->per_piece));
        const f8 tail = f8_mul(f8_sub(age, time), f8_all(e->per_trail)), tail_step = f8_mul(step, f8_all(e->per_trail));
        f8 lo[3], hi[3];
        for (uint32_t p = 0; p <= e->pieces; p++) {
            const f8 k = f8_all((float)p), t = f8_mad(step, k, time), width = f8_curve(e->width, f8_nms(tail_step, k, tail));
            for (int c = 0; c < 3; c++) {
                const f8 place = f8_mad(f8_mad(f8_all(e->gravity[c] * 0.5f), t, speed[c]), t, start[c]), a = f8_sub(place, width), b = f8_add(place, width);
                lo[c] = p ? f8_min(lo[c], a) : a;
                hi[c] = p ? f8_max(hi[c], b) : b;
            }
        }
        f8 inside = f8_as(i8_all(-1));
        for (int k = 0; k < 4; k++) {                           /* its corner that is farthest in front of each plane */
            const float* const q = e->view[k];
            f8 reach = f8_zero();
            for (int c = 0; c < 3; c++) reach = f8_mad(f8_all(q[c]), q[c] > 0.0f ? hi[c] : lo[c], reach);
            inside = f8_and(inside, f8_ge(reach, f8_all(q[3])));
        }
        const uint32_t seen = f8_mask(inside) & shown;
        if (seen) {
            const uint32_t at = e->seen;
#define KEEP(field, value) f8_squeeze(&e->visible[field][at], value, seen)
            for (int c = 0; c < 3; c++) { KEEP(V_START + c, start[c]); KEEP(V_SPEED + c, speed[c]); KEEP(V_LO + c, lo[c]); KEEP(V_HI + c, hi[c]); }
            KEEP(V_TIME, time); KEEP(V_STEP, step); KEEP(V_TAIL, tail); KEEP(V_COLOUR, w[7]);
#undef KEEP
            e->seen = at + (uint32_t)__builtin_popcount(seen);
            if (e->seen > VISIBLE - 8) draw(e);
        }

        for (uint32_t k = 0; k < 8; k++) {                      /* (a dead one: the next one goes there) */
            memcpy(to, from + SPARK * k, SPARK);
            if (__builtin_expect(ended >> k & 1u, 0)) memcpy(to + P_LIFE, end[k], 2);
            to += (kept >> k & 1u) * SPARK;
        }
    }
    return to;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The whole step                                                                                                      */
/* ------------------------------------------------------------------------------------------------------------------ */
typedef struct {
    uint8_t in[SETTINGS];
    emitter e;
    uint8_t born[ROOM * SPARK], more[SPARKS_MAX * SPARK];
    uint8_t sparks[(ROOM + SPARKS_MAX + 8) * SPARK];
    uint8_t points[(ROOM + SPARKS_MAX) * (PIECES_MAX + 1) * POINT + 64];
    uint8_t seam[0x40000];              /* an input that lies in two pieces */
} work_t;
static work_t* get_work(void)
{
    static FX_TLS work_t* work;
    if (!work) work = (work_t*)_mm_malloc(sizeof *work, 64);
    return work;
}

/* Is the input what this file knows? */
static int is_known(const uint8_t* in)
{
    const uint32_t count = fx_u32(in + IN_COUNT), born = fx_u32(in + IN_BORN);
    if (count > ROOM || born > ROOM || count + born > ROOM || in[IN_PIECES] < 1 || in[IN_PIECES] > PIECES_MAX) return 0;
    if (in[IN_PLANE_COUNT] > PLANES_MAX || in[IN_COLOUR_COUNT] > 8) return 0;
    return !born || fx_birth_known(in);
}

/* w->in is changed in place; the results are in w->sparks and w->points (its last 16 bytes filled up with zeros). 0 = the mesh is
 * broken: they are not to be used */
static int step_emitter(work_t* w, const parts_t* parts, uint32_t* sparks, uint32_t* points)
{
    uint8_t* const in = w->in;
    emitter* const e = &w->e;
    const uint32_t count = fx_u32(in + IN_COUNT), born = fx_u32(in + IN_BORN);
    const fx_place into = fx_rows(in + IN_PLACE);
    prepare(e, in, parts, &into);
    fx_random_start(&e->random, fx_u32(in + IN_SEED));
    e->more = w->more;
    e->points = w->points;
    e->total = count + born;
    if (born && !begin_sparks(e, parts, &into, w->born, born)) return 0;
    uint8_t* to = step_all(e, parts->old, count, w->sparks);
    to = step_all(e, w->born, born, to);
    for (uint32_t done = 0; done < e->jumped;) {                /* (one that has jumped may have met the other plane by now) */
        const uint32_t n = e->jumped - done;
        to = step_all(e, w->more + SPARK * done, n, to);
        done += n;
    }
    draw(e);
    memset(e->points, 0, 32);

    *sparks = (uint32_t)(to - w->sparks) / SPARK;
    *points = e->drawn;
    fx_put32(in + IN_COUNT, *sparks);
    fx_put32(in + IN_POINTS, *points);
    fx_put32(in + IN_BORN, 0);
    for (uint32_t i = 0; i < 3; i++) {                          /* none: the words the game knows for that */
        fx_put32(in + IN_BOX + 4 * i, *points ? fx_bits(fx_least(e->lo[i])) : 0x7FFFFFFFu);
        fx_put32(in + IN_BOX + 12 + 4 * i, *points ? fx_bits(fx_most(e->hi[i])) : 0xFFFFFFFFu);
    }
    return 1;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* For the check (fx_check.h)                                                                                          */
/* ------------------------------------------------------------------------------------------------------------------ */
/* Are the same ribbons drawn, and does no spark jump, when the view is a little wider, the fade begins a little later and the planes to
 * jump off are a little nearer, and the other way round? What is there to say against it, or 0. w->in stays. */
FX_COLD uint32_t not_clear(work_t* w, const parts_t* parts)
{
    uint8_t kept[SETTINGS];
    uint32_t sparks[2], points[2], jumped = 0;
    int done = 1;
    memcpy(kept, w->in, SETTINGS);
    for (int k = 0; k < 2; k++) {
        const float by = k ? -0.02f : 0.02f;
        fx_widen_view(w->in, by);
        fx_putf(w->in + IN_FADE_START, fx_f32(kept + IN_FADE_START) + 2.0f * by);
        fx_putf(w->in + IN_FADE_END, fx_f32(kept + IN_FADE_END) + 2.0f * by);
        for (uint32_t i = 0; i < PLANES_MAX; i++) fx_putf(w->in + IN_PLANES + 16 * i + 12, fx_f32(kept + IN_PLANES + 16 * i + 12) + by);
        done &= step_emitter(w, parts, &sparks[k], &points[k]);
        jumped |= w->e.jumped;
        memcpy(w->in, kept, SETTINGS);
    }
    return jumped ? FX_RANDOM : !done || sparks[0] != sparks[1] || points[0] != points[1] ? FX_CLOSE : 0;
}
static const fx_field s_state_marks[] = { { IN_PLANES - IN_PLACE, 32, FX_FLOAT }, { IN_BOX - IN_PLACE, 24, FX_FLOAT } };
FX_COLD void mark_points(uint8_t* m, const uint8_t* p, uint32_t n)
{
    static const fx_field fields[] = { { 0, 16, FX_FLOAT }, { 24, 4, FX_NEAR } };
    FX_MARK_RECORDS(m, n, POINT, fields);
    for (; n; n--, m += POINT, p += POINT) {
        fx_mark_halves(m + 16, p + 16, 3, 1.0f / 1500.0f);
        fx_mark_halves(m + 22, p + 22, 1, 1.0e-5f);
    }
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The job on the game's memory                                                                                        */
/* ------------------------------------------------------------------------------------------------------------------ */
static int run_sparks(wws_njob* nj, work_t* w)
{
    fx_input input;
    if (!nj->params || nj->params_len < 12 || fx_u32(nj->params) != 1) return fx_decline(nj, FX_PARAMS, 0, nj->params_len);
    const uint32_t state = fx_u32(nj->params + 8);
    if (!fx_open(&input, nj, 0)) return 0;
    uint8_t* const in = w->in;
    if ((state & 15u) || !nj->read(nj, state, SETTINGS - IN_PLACE) || !fx_copy_part(&input, in, 0, SETTINGS)) return fx_decline(nj, FX_ADDRESS, state, input.size);
    if (!is_known(in)) return fx_decline(nj, FX_KIND, fx_u32(in + IN_COUNT), fx_u32(in + IN_BORN));

    uint32_t at = SETTINGS, seam = 0;
    parts_t parts = { NULL, NULL, NULL, NULL, NULL };
#define SEE(to, size) do {                                                                                              \
        (to) = fx_see(&input, at, (size), w->seam + seam, sizeof w->seam - seam);                                        \
        if (!(to)) return fx_decline(nj, FX_ADDRESS, at, (size));                                                        \
        if ((to) == w->seam + seam) seam += ((size) + 15u) & ~15u;                                                       \
        at += (size);                                                                                                    \
    } while (0)
    if (in[FX_VIEW_MAP]) SEE(parts.map, FX_MAP_SIZE);
    if (fx_u32(in + IN_BORN)) {
        const uint32_t points = fx_u16(in + BIRTH_MESH_POINTS), faces = fx_u16(in + BIRTH_MESH_FACES);
        SEE(parts.at, AT_SIZE);
        if (points) SEE(parts.points, 16u * points);
        if (faces) SEE(parts.faces, (12u * faces + 15u) & ~15u);
    }
    const uint32_t count = fx_u32(in + IN_COUNT), cursor = fx_u32(in + FX_VIEW_POINTS), cursor2 = fx_u32(in + FX_VIEW_RECORDS);
    if (count) SEE(parts.old, count * SPARK);
#undef SEE
    if (!fx_cursor(nj, cursor) || !fx_cursor(nj, cursor2)) return fx_decline(nj, FX_ADDRESS, cursor, cursor2);
    if (__builtin_expect(fx_is_checked(nj), 0)) {
        const uint32_t why = fx_u32(in + IN_BORN) ? FX_RANDOM : not_clear(w, &parts);
        if (why) return fx_decline(nj, why, state, count);
    }
    uint32_t sparks, points;
    if (!step_emitter(w, &parts, &sparks, &points)) return fx_decline(nj, FX_NUMBER, at, count);

    /* from here on it is done */
    const uint32_t point_bytes = (points * POINT + 15u) & ~15u;
    const uint32_t points_at = fx_room(nj, cursor, fx_u32(in + FX_VIEW_POINTS_END), point_bytes);
    const uint32_t sparks_at = fx_room(nj, cursor2, fx_u32(in + FX_VIEW_RECORDS_END), sparks * SPARK);
    fx_put32(in + IN_POINTS_AT, points_at);
    fx_put32(in + IN_SPARKS_AT, sparks_at);
    if (sparks_at) fx_put(nj, sparks_at, w->sparks, sparks * SPARK, NULL);
    uint8_t* m = NULL;
    if (points_at) {
        m = fx_marks(nj, point_bytes);
        if (m) {
            mark_points(m, w->points, points);
            memset(m + points * POINT, FX_NOBODY, point_bytes - points * POINT);
        }
        fx_put(nj, points_at, w->points, point_bytes, m);
    }
    m = fx_marks(nj, SETTINGS - IN_PLACE);
    if (m) FX_MARK_RECORDS(m, 1, SETTINGS - IN_PLACE, s_state_marks);
    fx_put_last(nj, state, in + IN_PLACE, SETTINGS - IN_PLACE, m);
    return 1;
}
static int run(wws_njob* nj)
{
    fx_run_begins(nj);
    work_t* const w = s_on ? get_work() : NULL;
    if (!w) return 0;
    const unsigned floats = fx_floats_on();
    const int done = run_sparks(nj, w);
    fx_floats_off(floats);
    return done;
}
SPU_NJOB(jobmod_885c18ea5ccd_e4ae8, "sparks", run, 0x1, WWS_NMOD_ANY_ORDER | WWS_NMOD_MARKED, .rel = 2e-6f, .abs = 0.005f, .reasons = fx_reasons)

/* an emitter with few sparks is no job: small_jobs.h */
static uint32_t how_much(const uint8_t* state) { return 2 * (fx_u32(state + IN_COUNT - IN_PLACE) + fx_u32(state + IN_BORN - IN_PLACE)); }
const small_job small_job_sparks = { run, SETTINGS, IN_PLACE, how_much };

/* ------------------------------------------------------------------------------------------------------------------ */
/* The same inside the translated job                                                                                  */
/* ------------------------------------------------------------------------------------------------------------------ */
enum { V_END = 0x09920 };               /* end of the module and its variables */

/* 0x5FD0: r3 = IN, r4 = a light map or 0, r5 = where the emitter is, r6 / r7 = the mesh's points / triangles (each 0 without
 * births), r8 = the sparks, r9 = room for the points. */
static int sparks_step(spu_context* ctx)
{
    const uint32_t in = ctx->gpr[3]._u32[0], map = ctx->gpr[4]._u32[0], at = ctx->gpr[5]._u32[0], points = ctx->gpr[6]._u32[0], faces = ctx->gpr[7]._u32[0];
    const uint32_t sparks = ctx->gpr[8]._u32[0], out = ctx->gpr[9]._u32[0], sp = ctx->gpr[1]._u32[0];
    if ((g_spu_jobrec_mode & SPU_JOBREC_RECORD) || fx_ps3_wanted()) return 0;     /* a recording is what the PS3's code does */
    if (((in | sparks | sp) & 15u) || (out & 3u) || in < V_END || sparks < V_END || out < V_END || sp > 0x40000u - 32u || in + SETTINGS > sp || !is_known(ctx->ls + in)) return 0;
    if (!fx_in_store(map, FX_MAP_SIZE) || !fx_in_store(at, AT_SIZE) || !fx_in_store(points, 16u * fx_u16(ctx->ls + in + BIRTH_MESH_POINTS)) ||
        !fx_in_store(faces, 12u * fx_u16(ctx->ls + in + BIRTH_MESH_FACES))) return 0;
    const uint32_t count = fx_u32(ctx->ls + in + IN_COUNT), born = fx_u32(ctx->ls + in + IN_BORN);
    const uint32_t most = count + born > SPARKS_MAX ? count + born : SPARKS_MAX, end = sp - 0x1400u;
    if (sparks > end - most * SPARK || out > end - most * (PIECES_MAX + 1) * POINT) return 0;
    if (born && (!at || (fx_u32(ctx->ls + in + BIRTH_SHAPE) == 2 && (!points || !faces)))) return 0;
    if (ctx->ls[in + FX_VIEW_MAP] && !map) return 0;
    work_t* const w = get_work();
    if (!w) return 0;
#define LS(a) ((a) ? ctx->ls + (a) : NULL)
    const parts_t parts = { ctx->ls[in + FX_VIEW_MAP] ? LS(map) : NULL, LS(at), LS(points), LS(faces), ctx->ls + sparks };
#undef LS
    memcpy(w->in, ctx->ls + in, SETTINGS);
    const unsigned floats = fx_floats_on();
    uint32_t kept = 0, drawn = 0;
    const int done = step_emitter(w, &parts, &kept, &drawn);
    fx_floats_off(floats);
    if (!done) return 0;
    memcpy(ctx->ls + in, w->in, SETTINGS);
    memcpy(ctx->ls + sparks, w->sparks, kept * SPARK);
    memcpy(ctx->ls + out, w->points, drawn * POINT);
    return 1;
}
SPU_NATIVE(jobmod_885c18ea5ccd_e4ae8, 0x5FD0, sparks_step)
