/* jobmod_d46637430ef9.c -- the particle job: one emitter's particles, one time step (entry 0x9BB8, module base 0x4000).
 *
 * WHAT THE JOB DOES
 * The game keeps an emitter in two pieces: a settings block (0x330 bytes, called IN here) and its particles, 32 bytes
 * each. A job moves the emitter on by one time step and writes the flat pictures ("sprites") that are in view:
 *
 *   1. The emitter's space moved since the last step (matrix at IN+0x290). The camera's axes and eye (IN+0xE0), the four
 *      planes of the view (IN+0xA0) and the shapes that push particles are brought into the new space.
 *   2. New particles are born (their number is at IN+0x31C): at a point, in a box, or on the triangles of a mesh; with
 *      a direction out of a cone, a speed, a life time, a size and a start angle out of ranges. Others (IN+0x31E) along trails.
 *   3. Every particle: thrown away at the end of its life (the ones behind it move up), else velocity = matrix x
 *      velocity, position += velocity x time. Up to four shapes can push it, and planes stop it. Its size follows from its age.
 *   4. The ones inside the four planes: colour from a track of up to four keys, opacity from age, distance, the light map and
 *      the fog, axis, picture number, and a 32-byte record for the GPU's program. A box around all of them is kept.
 *   5. The box and the two counts go into IN.
 *
 * WHERE EVERYTHING IS
 * Buffer set 0, a DMA list: IN; a light map (FX_MAP_SIZE) if IN+0x7C is set; 0x90 bytes of shapes if IN+0x322 is set; with births
 * 0xD0 bytes of where the emitter is and the mesh's points (16 bytes each) and triangles (12); the trails (48 bytes each); the
 * particles of the last frame. Out: IN+0x290 .. +0x330 where parameter 2 says, the particles where parameter 3 says, the sprites
 * into the frame's buffer whose cursor IN names. All of it is computed first and written last.
 *
 * WHAT RUNS WHEN
 *   run            the whole job on the game's memory (njob.h). It declines only on what cannot be: more than PARTICLES_MAX
 *                  particles, a kind of sprite, shape, birth or a corner of a mesh that is not there, memory that is not there.
 *   particle_step  0x6118 of the translated job, the same computation on the local store: when run() has declined or is off
 *                  (PS3_PC_FX without `particles`, fx_pc.h). PS3_SPU_NATIVE=0: the translated code does everything.
 *   particle_job   0x9BB8, the C start-up code of the translated job. It cleared 2.5 KB of variables and ran 9 constructors, of
 *                  which the translated 0x6118 reads two constants.
 *
 * HOW IT IS FAST
 * One pass over the particles: eight are read, turned into eight registers with a word of each, moved, and written behind the last
 * living one. What only a visible particle needs (rotation, colour, distance: more than half of the work; four of five are not in
 * view) is done for eight visible ones at a time: they are collected in between.
 *
 * WHAT DIFFERS FROM THE PS3
 *   - The numbers behind a birth come from another generator (fx_pc.h): the same ranges and distributions, not the same particles.
 *     How many are born, how long they live and which die when is the same.
 *   - Sums are rounded, not cut off: a position differs in its last places (below 1 / 100 of a unit in a particle's life).
 *     What is kept as half floats (velocity, angle) is cut off as it is there, since that is a drift one can see.
 *   - Unit vectors are right to 1 in 2700, a colour to 1 of 255.
 *
 * In frames shorter than 1/60 s step 3 rounds what it keeps by chance instead of cutting it off (short_frames.h says why;
 * PS3_PC_FRAME_TIME, word `particles`). And what the shapes and the wind add to a velocity is an amount per step, made for steps of
 * 1/30 s: in shorter ones it goes with the step's length (the same word).
 */
#include "fx_birth.h"
#include "fx_check.h"
#include "small_jobs.h"
#include "short_frames.h"

void spu_indirect_branch(spu_context* ctx);

/* ------------------------------------------------------------------------------------------------------------------ */
/* Layouts                                                                                                             */
/* ------------------------------------------------------------------------------------------------------------------ */
/* IN: the emitter's settings. f = float, w = word, h = 16 bits, b = byte. The first 0x138 bytes are the view (FX_VIEW_*); what
 * births need is in fx_birth.h. */
enum {
    IN_CAMERA       = 0x0E0,    /* side, up, forward, eye */
    IN_SIZE_CURVE   = 0x164,    /* 3f: a + b t + c t^2, t = age / life */
    IN_ALPHA_CURVE  = 0x170,    /* 3f */
    IN_FADE_END     = 0x17C,    /* f: not seen from this distance on; the length of the fade is the difference to the next one */
    IN_FADE_OTHER   = 0x180,    /* f */
    IN_SIZE         = 0x1A4,    /* 2f */
    IN_SPIN         = 0x1D0,    /* 2f: a range */
    IN_NO_MIRROR    = 0x1D8,    /* w */
    IN_RANDOM_ANGLE = 0x1DC,    /* b */
    IN_TRACKS       = 0x1E0,    /* 4 colour tracks of 4 keys {f time, 4 b colour} */
    IN_FRAME_RATE   = 0x260,    /* f */
    IN_KIND         = 0x264,    /* w: 0 upright, 1 stretched along its flight (IN_SPIN = by how many 1/60 s of it), 2 turning, 3 along
                                 * its flight, as long as a curve says (IN_SPIN .. IN_NO_MIRROR), 4 along an axis of its own */
    IN_TRACK_COUNT  = 0x26C,    /* b */
    IN_RANDOM_FRAME = 0x26D,    /* b */
    IN_GLOW_CURVE   = 0x270,    /* 3f */
    IN_MIX_CURVE    = 0x27C,    /* 3f */
    IN_MOVED        = 0x290,    /* 3 rows of 4f: this step's space -> the last one's. From here on IN is sent back. */
    IN_MOTION       = 0x2C0,    /* 3 rows of 4f: old velocity -> new velocity */
    IN_BOX          = 0x2F0,    /* 3f min, 3f max */
    IN_BLOWN        = 0x308,    /* 3f: added to each velocity if there are shapes */
    IN_SEED         = 0x314,    /* w */
    IN_COUNT        = 0x318,    /* w */
    IN_BORN         = 0x31C,    /* h */
    IN_BORN_TRAILS  = 0x31E,    /* h */
    IN_TRAILS_SIZE  = 0x320,    /* h */
    IN_SHAPES       = 0x322,    /* b */
    IN_DRAWN        = 0x324,    /* w */
    IN_SPRITES_AT   = 0x328,    /* w: where they went, 0 = no room */
    SETTINGS        = 0x330,
};

enum {
    TRAIL           = 48,       /* a piece of a trail: 4f from, 4f to, */
    T_FIRST         = 0x20,     /* half: where on it the first one is, 0..1, */
    T_STEP          = 0x22,     /* half: and how far the next, */
    T_ANGLE         = 0x24,     /* half: P_ANGLE */
    T_COUNT         = 0x26,     /* h */
    T_LIFE          = 0x28,     /* half */

    SHAPES_SIZE     = 0x90,     /* w count, 4 b kinds, then for each: */
    SHAPE           = 32,       /* kind 0: 4f plane, f reach; else 3f centre, 3f push, f reach, f turn */
    SHAPES_MAX      = 4,
};

/* A particle, and a sprite record. */
enum {
    PARTICLE    = 32,
    P_POS       = 0x00,         /* 3f */
    P_BIRTH     = 0x0C,         /* w */
    P_LIFE      = 0x10,         /* half floats: seconds, */
    P_VEL       = 0x12,         /* 3 */
    P_SIZE      = 0x18,
    P_ANGLE     = 0x1A,         /* kind 3: a length; kind 4: 3 b axis */
    P_SPIN      = 0x1C,         /* b: place in the range of spins */
    P_FRAME     = 0x1D,         /* b */
    P_TRACK     = 0x1E,         /* b */
    SPRITE      = 32,           /* 3f position, f picture; half: 3 axis, size; 4 b colour; half: glow, mix */
    PARTICLES_MAX = 8192,       /* an SPU's memory holds 6000 */
};

/* ------------------------------------------------------------------------------------------------------------------ */
/* One emitter                                                                                                         */
/* ------------------------------------------------------------------------------------------------------------------ */
/* What lies behind IN, each NULL if it is not there */
typedef struct { const uint8_t *map, *shapes, *at, *points, *faces, *trails, *old; } parts_t;

/* Particles that are in view, until there are enough of them: an array for each quantity, eight written at a time */
enum { V_X, V_Y, V_Z, V_T, V_AGE, V_SIZE, V_REACH, V_BYTES, V_SIZE_ANGLE, V_VX, V_VY, V_VZ, V_FIELDS, VISIBLE = 128 };

typedef struct { uint32_t kind; float a[4], push[3], reach, per_reach, turn, strength; } shape_t;

typedef struct {
    uint8_t* in;
    const uint8_t* map;
    uint32_t kind, shapes, tracks;
    int mirror;                         /* kind 2: what flies the other way turns the other way */
    int fair;                           /* a frame shorter than 1/60 s: half floats rounded by chance (short_frames.h) */
    float part;                         /* this step as a part of one of 1/30 s, which pushes are made for; 1 = the game's own */
    int fog;
    int32_t now;
    float dt;
    fx_place back;                      /* the last step's space -> this one's */
    float motion[3][4], blown[3], plane[4][4];
    float size[3], alpha[3], glow[3], mix[3], length[3];        /* curves over the age */
    float eye[3], up[3], old_up[3];
    float turn[3][3];                   /* a turned `up`: turn[0] cos + turn[1] sin + turn[2] */
    float fade_end, fade_scale, spin, spin_range, frame_rate, stretch;
    float key_time[4][16], key_per[16], last_time[16];          /* [n]: the keys 1..3's times for a track n; see colours() */
    uint32_t key_from[16], key_to[16];
    shape_t shape[SHAPES_MAX];

    uint8_t* sprites;                   /* the next one's place */
    uint32_t drawn;
    __m128 lo[3], hi[3];                /* the box, by coordinates */
    uint32_t seen;                      /* in: */
    float visible[V_FIELDS][VISIBLE + 16];
} emitter;

FX_INLINE void put3(float to[3], __m128 v) { float f[4]; _mm_storeu_ps(f, v); to[0] = f[0]; to[1] = f[1]; to[2] = f[2]; }

/* ------------------------------------------------------------------------------------------------------------------ */
/* 1. The settings, in the space of this step                                                                          */
/* ------------------------------------------------------------------------------------------------------------------ */
static void read_curve(float k[3], const uint8_t* p) { for (int i = 0; i < 3; i++) k[i] = fx_f32(p + 4 * i); }

/* The keys of a colour track: before the first one's time its colour, after the last one's the last; else between the first key
 * whose time is above t and the one before it. Entry 4 k + n: between the keys n - 1 and n of track k (n = 0: before the first). */
static void read_tracks(emitter* e)
{
    for (uint32_t k = 0; k < 4; k++) {
        const uint8_t* const p = e->in + IN_TRACKS + 32 * k;
        float time[4], up_to = fx_f32(p);
        for (uint32_t n = 0; n < 4; n++) time[n] = fx_f32(p + 8 * n);
        for (uint32_t n = 0; n < 4; n++) {
            const uint32_t from = n ? n - 1 : 0;
            const float way = time[n] - time[from];
            memcpy(&e->key_from[4 * k + n], p + 8 * from + 4, 4);
            memcpy(&e->key_to[4 * k + n], p + 8 * n + 4, 4);
            e->key_per[4 * k + n] = way > 0.0f ? 1.0f / way : 0.0f;
            e->last_time[4 * k + n] = time[from];
            up_to = n > 1 && time[n] < up_to ? up_to : time[n];  /* (keys out of order do not count) */
            e->key_time[n][k] = n == 3 ? time[3] : up_to;
        }
    }
    for (uint32_t n = 0; n < 4; n++) for (uint32_t k = 4; k < 16; k++) e->key_time[n][k] = e->key_time[n][k & 3];
}

static int s_on, s_short;
__attribute__((constructor)) static void read_switches(void) { s_on = fx_switch("particles"); s_short = short_frames_word("particles"); }

static void prepare(emitter* e, uint8_t* in, const parts_t* parts)
{
    const __m128 x_axis = _mm_setr_ps(1.0f, 0, 0, 0), y_axis = _mm_setr_ps(0, 1.0f, 0, 0);
    e->in = in;
    e->map = parts->map;
    e->fog = in[FX_VIEW_FOG];
    e->kind = fx_u32(in + IN_KIND);
    e->tracks = in[IN_TRACK_COUNT];
    e->mirror = e->kind == 2 && fx_u32(in + IN_NO_MIRROR) == 0;
    e->now = (int32_t)fx_u32(in + FX_VIEW_NOW);
    e->dt = fx_f32(in + FX_VIEW_STEP);
    const int may = s_short && !g_spu_jobrec_mode && !fx_ps3_is_next;
    e->fair = may && short_frame(e->dt);
    e->part = may ? short_frame_part(e->dt) : 1.0f;

    /* the inverse of IN_MOVED */
    const fx_place moved = fx_rows(in + IN_MOVED);
    e->back = fx_inverse(&moved);

    const __m128 old_up = fx_vec(in + IN_CAMERA + 16);
    const __m128 side = fx_unit(fx_xyz(fx_turned(&e->back, fx_vec(in + IN_CAMERA))), x_axis);
    const __m128 up = fx_unit(fx_xyz(fx_turned(&e->back, old_up)), y_axis);
    put3(e->old_up, fx_unit(fx_xyz(old_up), y_axis));
    put3(e->up, up);
    put3(e->eye, fx_placed(&e->back, fx_vec(in + FX_VIEW_EYE)));
    const __m128 along = _mm_mul_ps(side, fx_all(fx_dot3(side, up)));       /* the part of `up` that a turn around `side` leaves */
    put3(e->turn[0], _mm_sub_ps(up, along));
    put3(e->turn[1], fx_cross(side, up));
    put3(e->turn[2], along);

    for (uint32_t i = 0; i < 4; i++) _mm_storeu_ps(e->plane[i], fx_moved_plane(&moved, &e->back, fx_vec(in + FX_VIEW_PLANES + 16 * i)));
    for (uint32_t i = 0; i < 3; i++) _mm_storeu_ps(e->motion[i], fx_vec(in + IN_MOTION + 16 * i));
    read_curve(e->size, in + IN_SIZE_CURVE);
    read_curve(e->alpha, in + IN_ALPHA_CURVE);
    read_curve(e->glow, in + IN_GLOW_CURVE);
    read_curve(e->mix, in + IN_MIX_CURVE);
    read_curve(e->length, in + IN_SPIN);
    e->spin = fx_f32(in + IN_SPIN);
    e->spin_range = fx_f32(in + IN_SPIN + 4) - e->spin;
    e->stretch = e->spin * (-1.0f / 60.0f);
    e->frame_rate = fx_f32(in + IN_FRAME_RATE);
    e->fade_end = fx_f32(in + IN_FADE_END);
    const float fade = fx_f32(in + IN_FADE_OTHER) - e->fade_end;
    e->fade_scale = 1.0f / (fade > 1.0f ? fade : 1.0f);
    read_tracks(e);

    e->shapes = parts->shapes ? fx_u32(parts->shapes) : 0;
    read_curve(e->blown, in + IN_BLOWN);
    for (uint32_t i = 0; i < 3; i++) e->blown[i] *= e->part;
    for (uint32_t i = 0; i < e->shapes; i++) {
        const uint8_t* const p = parts->shapes + 8 + SHAPE * i;
        shape_t* const s = &e->shape[i];
        s->kind = parts->shapes[4 + i];
        if (s->kind == 0) {
            _mm_storeu_ps(s->a, fx_moved_plane(&moved, &e->back, fx_vec(p)));
            s->reach = fx_f32(p + 16);
            s->turn = s->strength = 0.0f;
            s->push[0] = s->push[1] = s->push[2] = 0.0f;
        } else {
            const __m128 push = _mm_mul_ps(fx_xyz(fx_turned(&e->back, fx_vec3(p + 12))), fx_all(e->part));
            _mm_storeu_ps(s->a, fx_placed(&e->back, fx_vec3(p)));
            put3(s->push, push);
            s->strength = fx_root(fx_dot3(push, push));
            s->reach = fx_f32(p + 24);
            s->turn = fx_f32(p + 28);
        }
        s->per_reach = s->reach > 0.0f ? 1.0f / s->reach : 0.0f;
    }

    e->drawn = e->seen = 0;
    for (int i = 0; i < 3; i++) { e->lo[i] = fx_all(3.4e38f); e->hi[i] = fx_all(-3.4e38f); }
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* 2. Births                                                                                                           */
/* ------------------------------------------------------------------------------------------------------------------ */
FX_INLINE void put_velocity(uint8_t* p, __m128 v)
{
    float f[4];
    _mm_storeu_ps(f, v);
    for (int i = 0; i < 3; i++) fx_put16(p + P_VEL + 2 * i, fx_to_half(f[i]));
}

FX_INLINE uint8_t axis_byte(float v) { const int32_t b = (int32_t)(v * 127.5f + 128.0f); return (uint8_t)(b < 0 ? 0 : b > 255 ? 255 : b); }

/* n new particles from p on; 0 = the mesh is broken */
static int begin_particles(const emitter* e, const parts_t* b, fx_random* r, uint8_t* p, uint32_t n)
{
    const uint8_t* const in = e->in;
    fx_birth birth;
    fx_birth_start(&birth, in, b->at, b->points, b->faces, &e->back);

    uint8_t axis[3] = { 0, 0, 0 };                              /* kind 4: the way the emitter flies */
    if (e->kind == 4) {
        const __m128 way = _mm_sub_ps(fx_placed(&birth.carried, birth.place.t), fx_placed(&birth.own, birth.place.t));
        float f[4];
        _mm_storeu_ps(f, fx_unit(fx_xyz(fx_turned(&e->back, way)), _mm_setr_ps(1.0f, 0, 0, 0)));
        for (int i = 0; i < 3; i++) axis[i] = axis_byte(f[i]);
    }

    for (uint32_t i = 0; i < n; i++, p += PARTICLE) {
        __m128 pos, vel;
        if (!fx_birth_next(&birth, r, &pos, &vel)) return 0;
        memset(p, 0, PARTICLE);
        fx_put_vec3(p + P_POS, pos);
        put_velocity(p, vel);
        fx_put32(p + P_BIRTH, (uint32_t)e->now);
        fx_put16(p + P_LIFE, fx_to_half(fx_range(r, in + BIRTH_LIFE)));
        fx_put16(p + P_SIZE, fx_to_half(fx_range(r, in + IN_SIZE)));
        const uint32_t bits = fx_draw(r);
        if (in[IN_RANDOM_FRAME]) p[P_FRAME] = (uint8_t)bits;
        if (e->kind == 2) {
            p[P_SPIN] = (uint8_t)(bits >> 8);
            if (in[IN_RANDOM_ANGLE]) fx_put16(p + P_ANGLE, fx_to_half(fx_between(r, -3.14159250f, 3.14159250f)));
        } else if (e->kind == 4) memcpy(p + P_ANGLE, axis, 3);
        p[P_TRACK] = fx_birth_colour(b->at, e->tracks, bits);
    }
    return 1;
}

/* Particles along trails; returns how many, or `room` + 1 if they are more than that */
static uint32_t begin_trails(const emitter* e, const uint8_t* t, uint32_t bytes, fx_random* r, uint8_t* p, uint32_t room)
{
    const uint8_t* const in = e->in;
    uint32_t n = 0;
    for (; bytes >= TRAIL; bytes -= TRAIL, t += TRAIL) {
        const uint32_t count = fx_u16(t + T_COUNT);
        if (count > room - n) return room + 1;
        const __m128 from = fx_vec3(t), way = _mm_sub_ps(fx_vec3(t + 16), from), dir = fx_unit(way, _mm_setr_ps(1.0f, 0, 0, 0));
        const float step = fx_from_half(fx_u16(t + T_STEP));
        float at = fx_from_half(fx_u16(t + T_FIRST));
        for (uint32_t i = 0; i < count; i++, n++, p += PARTICLE, at += step) {
            const float speed = fx_range(r, in + BIRTH_SPEED);
            memset(p, 0, PARTICLE);
            fx_put_vec3(p + P_POS, fx_mad(way, fx_all(at), from));
            put_velocity(p, _mm_mul_ps(dir, fx_all(speed > 1.0f ? speed : 1.0f)));
            fx_put32(p + P_BIRTH, (uint32_t)e->now);
            memcpy(p + P_LIFE, t + T_LIFE, 2);
            memcpy(p + P_ANGLE, t + T_ANGLE, 2);
            fx_put16(p + P_SIZE, fx_to_half(fx_range(r, in + IN_SIZE)));
        }
    }
    return n;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* 4. Those in view                                                                                                    */
/* ------------------------------------------------------------------------------------------------------------------ */
/* the colours at the ages t (0..1) of the tracks `track` */
FX_INLINE i8x colours(const emitter* e, i8x track, f8 t)
{
    i8x key = i8_left(track, 2), after = i8_all(0);
    f8 last;
    if (e->tracks > 1) {
        for (int n = 0; n < 3; n++) after = i8_sub(after, i8_as(f8_ge(t, f8_table16(e->key_time[n], track))));
        last = f8_ge(t, f8_table16(e->key_time[3], track));
    } else {
        for (int n = 0; n < 3; n++) after = i8_sub(after, i8_as(f8_ge(t, f8_all(e->key_time[n][0]))));
        last = f8_ge(t, f8_all(e->key_time[3][0]));
    }
    key = i8_add(key, i8_pick(after, i8_all(3), i8_as(last)));
    const f8 share = f8_clamp01(f8_mul(f8_sub(t, f8_table16(e->last_time, key)), f8_table16(e->key_per, key)));
    return i8_mix_bytes(i8_table16(e->key_from, key), i8_table16(e->key_to, key), f8_or(f8_and(share, f8_as(i8_eq(i8_as(last), i8_all(0)))), f8_and(last, f8_all(1.0f))));
}

/* the records of the `n` visible particles from number `first` on */
FX_INLINE void draw8(emitter* e, uint32_t first, uint32_t n)
{
#define FIELD(k) f8_load(&e->visible[k][first])
    const f8 one = f8_all(1.0f), pos[3] = { FIELD(V_X), FIELD(V_Y), FIELD(V_Z) }, t = FIELD(V_T), size = FIELD(V_SIZE), reach = FIELD(V_REACH);
    const i8x bytes = i8_as(FIELD(V_BYTES));

    /* opacity: by age, and by distance (none beyond the end of the fade) */
    f8 d2 = f8_zero();
    for (int i = 0; i < 3; i++) { const f8 d = f8_sub(pos[i], f8_all(e->eye[i])); d2 = f8_mad(d, d, d2); }
    const f8 fade = f8_clamp01(f8_mul(f8_sub(f8_all(e->fade_end), f8_root(d2)), f8_all(e->fade_scale)));
    f8 alpha = f8_mul(f8_clamp01(f8_curve(e->alpha, t)), fade);
    f8 glow = f8_add(f8_max(f8_curve(e->glow, t), f8_zero()), one);
    if (__builtin_expect(e->map || e->fog, 0)) {
        float at[3][8], left[8] = { 0 };
        for (int i = 0; i < 3; i++) f8_store(at[i], f8_sub(pos[i], f8_all(e->eye[i])));
        for (uint32_t i = 0; i < n; i++) {
            const __m128 v = _mm_setr_ps(at[0][i], at[1][i], at[2][i], 0.0f);
            left[i] = e->map ? fx_seen_in_map(e->in, e->map, v) : 1.0f;
            if (e->fog) left[i] *= fx_seen_in_fog(e->in, v);
        }
        alpha = f8_mul(alpha, f8_load(left));
        glow = f8_mul(glow, f8_load(left));
    }
    const i8x colour = i8_faded(colours(e, i8_and(i8_right(bytes, 8), i8_all(3)), t), alpha);
    const uint32_t mask = f8_mask(f8_and(f8_first(n), f8_as(i8_gt(i8_right(colour, 24), i8_all(0)))));
    if (!mask) return;

    f8 axis[3];
    if (e->kind == 0) {
        for (int i = 0; i < 3; i++) axis[i] = f8_mul(size, f8_all(e->up[i]));
    } else if (e->kind == 2) {
        f8 angle = f8_from_half(i8_as(FIELD(V_SIZE_ANGLE))), s, c;
        if (e->mirror) {
            const f8 along = f8_mad(f8_all(e->old_up[0]), FIELD(V_VX), f8_mad(f8_all(e->old_up[1]), FIELD(V_VY), f8_mul(f8_all(e->old_up[2]), FIELD(V_VZ))));
            angle = f8_xor(angle, f8_and(f8_gt(along, f8_zero()), f8_signs()));
        }
        f8_sincos(angle, &s, &c);
        for (int i = 0; i < 3; i++) axis[i] = f8_mul(size, f8_mad(c, f8_all(e->turn[0][i]), f8_mad(s, f8_all(e->turn[1][i]), f8_all(e->turn[2][i]))));
    } else if (e->kind == 4) {
        const i8x word = i8_as(FIELD(V_SIZE_ANGLE)), byte = i8_all(255), b[3] = { i8_and(i8_right(word, 8), byte), i8_and(word, byte), i8_right(bytes, 24) };
        for (int i = 0; i < 3; i++) axis[i] = f8_mul(f8_nms(f8_of(b[i]), f8_all(1.0f / 127.5f), one), size);
    } else {                                                    /* 1 and 3: along its flight */
        f8 v[3] = { FIELD(V_VX), FIELD(V_VY), FIELD(V_VZ) };
        if (e->kind == 1) for (int i = 0; i < 3; i++) axis[i] = f8_mul(v[i], f8_all(e->stretch));
        else {
            const f8 v2 = f8_mad(v[0], v[0], f8_mad(v[1], v[1], f8_mul(v[2], v[2]))), flies = f8_gt(v2, f8_all(1.0e-20f));
            const f8 per = f8_per_root(f8_max(v2, f8_all(1.0e-20f)));
            for (int i = 0; i < 3; i++) axis[i] = f8_mul(reach, f8_pick(f8_all(e->up[i]), f8_mul(v[i], per), flies));
        }
    }

    /* the picture: frames per second x age + its own offset, of 1 */
    const f8 frame = f8_mad(FIELD(V_AGE), f8_all(e->frame_rate), f8_mul(f8_of(i8_and(i8_right(bytes, 16), i8_all(255))), f8_all(1.0f / 256.0f)));
    f8 part = f8_sub(frame, f8_of(f8_whole(frame)));
    part = f8_add(part, f8_and(f8_gt(f8_zero(), part), one));
#undef FIELD

    const f8 in_mask = f8_first(n), some = f8_and(in_mask, f8_as(i8_gt(i8_right(colour, 24), i8_all(0)))), radius = f8_mul(reach, f8_all(0.707106769f));
    for (int i = 0; i < 3; i++) {
        const f8 lo = f8_pick(f8_all(3.4e38f), f8_sub(pos[i], radius), some), hi = f8_pick(f8_all(-3.4e38f), f8_add(pos[i], radius), some);
        e->lo[i] = _mm_min_ps(e->lo[i], _mm_min_ps(f8_low(lo), f8_high(lo)));
        e->hi[i] = _mm_max_ps(e->hi[i], _mm_max_ps(f8_low(hi), f8_high(hi)));
    }

    const i8x low = i8_all(0xFFFF);
#define HALVES(a, b) f8_as(i8_swap(i8_or(i8_left(f8_to_half(a), 16), i8_and(f8_to_half(b), low))))
#define WORD(v) f8_as(i8_swap(i8_as(v)))
    f8 row[8] = { WORD(pos[0]), WORD(pos[1]), WORD(pos[2]), WORD(part), HALVES(axis[0], axis[1]), HALVES(axis[2], size), f8_as(colour),
                  HALVES(glow, f8_clamp01(f8_curve(e->mix, t))) };
#undef HALVES
#undef WORD
    f8_transpose(row);
    for (uint32_t i = 0; i < 8; i++) {                          /* (one that is not drawn: the next one goes there) */
        f8_store((float*)(void*)e->sprites, row[i]);
        e->sprites += (mask >> i & 1u) * SPRITE;
    }
    e->drawn += (uint32_t)__builtin_popcount(mask);
}
static __attribute__((noinline)) void draw(emitter* e)
{
    for (uint32_t i = 0; i < e->seen; i += 8) draw8(e, i, e->seen - i < 8 ? e->seen - i : 8);
    e->seen = 0;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* 3. The steps                                                                                                        */
/* ------------------------------------------------------------------------------------------------------------------ */
FX_INLINE f8 dot8(const f8 a[3], const f8 b[3]) { return f8_mad(a[0], b[0], f8_mad(a[1], b[1], f8_mul(a[2], b[2]))); }
FX_INLINE f8 per_length(const f8 a[3]) { return f8_per_root(f8_max(dot8(a, a), f8_all(1.0e-20f))); }

/* What the shapes near p do to the velocity v */
static __attribute__((noinline)) void push8(const emitter* e, const f8 p[3], f8 v[3])
{
    const f8 one = f8_all(1.0f);
    for (int i = 0; i < 3; i++) v[i] = f8_add(v[i], f8_all(e->blown[i]));
    for (uint32_t k = 0; k < e->shapes; k++) {
        const shape_t* const s = &e->shape[k];
        const f8 a[3] = { f8_all(s->a[0]), f8_all(s->a[1]), f8_all(s->a[2]) }, push[3] = { f8_all(s->push[0]), f8_all(s->push[1]), f8_all(s->push[2]) };
        if (s->kind == 0) {                                     /* a plane: near it they fly along it, as fast as before */
            const f8 far = f8_andnot(f8_signs(), f8_sub(dot8(a, p), f8_all(s->a[3]))), near = f8_gt(f8_all(s->reach), far);
            if (!f8_mask(near)) continue;
            f8 share = f8_mul(far, f8_all(s->per_reach));
            if (e->part < 1.0f) share = f8_join(short_frame_left(f8_low(share), e->part), short_frame_left(f8_high(share), e->part));
            const f8 in = dot8(a, v), speed = f8_root(dot8(v, v));
            f8 on[3];
            for (int i = 0; i < 3; i++) on[i] = f8_nms(a[i], in, v[i]);
            const f8 scale = f8_mul(speed, per_length(on));
            for (int i = 0; i < 3; i++) {
                const f8 glide = f8_mul(on[i], scale);
                v[i] = f8_pick(v[i], f8_mad(f8_sub(v[i], glide), share, glide), near);
            }
            continue;
        }
        f8 to[3];
        for (int i = 0; i < 3; i++) to[i] = f8_sub(a[i], p[i]);
        const f8 far = f8_root(dot8(to, to));
        f8 by = f8_and(f8_nms(far, f8_all(s->per_reach), one), f8_gt(f8_all(s->reach), far));      /* most at the centre, 0 at the end of its reach */
        if (s->kind == 2) {                                     /* around an axis, and toward it or away from it */
            const f8 per = f8_mul(per_length(to), f8_all(s->turn < 0.0f ? -1.0f : 1.0f)), turn = f8_all(__builtin_fabsf(s->turn));
            f8 way[3];
            for (int i = 0; i < 3; i++) { const int m = (i + 1) % 3, n = (i + 2) % 3; way[i] = f8_sub(f8_mul(to[m], push[n]), f8_mul(to[n], push[m])); }
            const f8 around = per_length(way);
            for (int i = 0; i < 3; i++) { const f8 c = f8_mul(way[i], around); way[i] = f8_mad(f8_sub(f8_mul(to[i], per), c), turn, c); }
            by = f8_mul(f8_mul(by, f8_all(s->strength)), per_length(way));
            for (int i = 0; i < 3; i++) v[i] = f8_mad(way[i], by, v[i]);
            continue;
        }
        if (s->kind == 3) by = f8_xor(by, f8_and(f8_gt(dot8(to, push), f8_zero()), f8_signs()));   /* to either side of the centre */
        for (int i = 0; i < 3; i++) v[i] = f8_mad(push[i], by, v[i]);
    }
}
/* A plane between where a particle was and where it goes stops it there. */
static __attribute__((noinline)) void stop8(const emitter* e, const f8 was[3], f8 p[3])
{
    for (uint32_t k = 0; k < e->shapes; k++) {
        const shape_t* const s = &e->shape[k];
        if (s->kind) continue;
        const f8 n[3] = { f8_all(s->a[0]), f8_all(s->a[1]), f8_all(s->a[2]) }, d = f8_all(s->a[3]);
        const f8 d0 = f8_sub(dot8(n, was), d), d1 = f8_sub(dot8(n, p), d), way = f8_sub(d0, d1);
        const f8 other = f8_xor(f8_gt(f8_zero(), d0), f8_gt(f8_zero(), d1)), hits = f8_and(other, f8_gt(f8_andnot(f8_signs(), way), f8_all(1.0e-4f)));
        if (!f8_mask(hits)) continue;
        const f8 at = f8_div(d0, f8_pick(f8_all(1.0f), way, hits));
        for (int i = 0; i < 3; i++) p[i] = f8_pick(p[i], f8_mad(f8_sub(p[i], was[i]), at, was[i]), hits);
    }
}

/* 13 random bits in each lane, four times (short_frames.h) */
static __attribute__((noinline)) void chances8(i8x seed, i8x r[4])
{
    __m128i lo[4], hi[4];
    short_frame_chances(_mm_castps_si128(f8_low(f8_as(seed))), lo);
    short_frame_chances(_mm_castps_si128(f8_high(f8_as(seed))), hi);
    for (int i = 0; i < 4; i++) r[i] = i8_as(f8_join(_mm_castsi128_ps(lo[i]), _mm_castsi128_ps(hi[i])));
}

/* n particles at `from`; the living go to `to`, one behind the other. Returns the place behind them. */
static __attribute__((noinline)) uint8_t* step_all(emitter* e, const uint8_t* from, uint32_t n, uint8_t* to)
{
    const i8x now = i8_all(e->now), low = i8_all(0xFFFF);
    const uint32_t kind = e->kind;
    uint8_t rest[8 * PARTICLE];
    for (uint32_t i = 0; i < n; i += 8, from += 8 * PARTICLE) {
        uint32_t valid = 255;
        if (n - i < 8) {
            memset(rest, 0, sizeof rest);
            memcpy(rest, from, (n - i) * PARTICLE);
            from = rest;
            valid = (1u << (n - i)) - 1u;
        }
        f8 w[8];
        for (uint32_t k = 0; k < 8; k++) w[k] = f8_as(i8_swap(i8_load(from + PARTICLE * k)));
        f8_transpose(w);
        const i8x birth = i8_as(w[3]), life_vx = i8_as(w[4]), vy_vz = i8_as(w[5]), bytes = i8_as(w[7]);
        i8x size_angle = i8_as(w[6]);
        const f8 life = f8_from_half(i8_right(life_vx, 16));
        const i8x end = i8_add(f8_whole(f8_mad(life, f8_all(1440.0f), f8_all(0.5f))), birth);
        const uint32_t alive = valid & f8_mask(f8_as(i8_gt(end, now)));
        if (!alive) continue;

        const f8 old[3] = { f8_from_half(life_vx), f8_from_half(i8_right(vy_vz, 16)), f8_from_half(vy_vz) }, was[3] = { w[0], w[1], w[2] };
        f8 v[3], p[3];
        for (int k = 0; k < 3; k++) {
            const float* const m = e->motion[k];
            v[k] = f8_mad(f8_all(m[0]), old[0], f8_mad(f8_all(m[1]), old[1], f8_mad(f8_all(m[2]), old[2], f8_all(m[3]))));
        }
        if (__builtin_expect(e->in[IN_SHAPES], 0)) push8(e, was, v);
        for (int k = 0; k < 3; k++) p[k] = f8_mad(v[k], f8_all(e->dt), was[k]);
        if (__builtin_expect(e->in[IN_SHAPES], 0)) stop8(e, was, p);

        f8 keep[3] = { v[0], v[1], v[2] };
        i8x chance[4];
        if (__builtin_expect(e->fair, 0)) {
            const i8x place = i8_xor(i8_as(p[0]), i8_xor(i8_left(i8_as(p[1]), 7), i8_left(i8_as(p[2]), 14)));
            chances8(i8_add(i8_xor(place, bytes), i8_add(birth, i8_left(now, 16))), chance);
            for (int k = 0; k < 3; k++) keep[k] = f8_as(i8_add(i8_as(keep[k]), chance[k]));
        }

        /* age, size, angle */
        const uint32_t unborn = f8_mask(f8_as(i8_gt(birth, now)));
        const f8 age = f8_mul(f8_of(i8_sub(now, birth)), f8_all(1.0f / 1440.0f)), t = f8_div(age, f8_max(life, f8_all(1.0e-6f)));
        const f8 size = f8_mul(f8_from_half(i8_right(size_angle, 16)), f8_curve(e->size, t));
        f8 reach = size;
        if (kind == 2) {
            const f8 spin = f8_mad(f8_mul(f8_of(i8_right(bytes, 24)), f8_all(1.0f / 255.0f)), f8_all(e->spin_range), f8_all(e->spin));
            f8 a = f8_mad(spin, f8_all(e->dt), f8_from_half(size_angle));
            const f8 over = f8_gt(f8_andnot(f8_signs(), a), f8_all(3.14159250f));
            if (__builtin_expect(f8_mask(over) != 0, 0)) {      /* whole turns less */
                const f8 turns = f8_mad(a, f8_all(0.159154943f), f8_all(0.5f)), whole = f8_of(f8_whole(turns));
                a = f8_pick(a, f8_nms(f8_sub(whole, f8_and(f8_gt(whole, turns), f8_all(1.0f))), f8_all(6.28318501f), a), over);
            }
            if (__builtin_expect(e->fair, 0)) a = f8_as(i8_add(i8_as(a), chance[3]));
            /* (one that is still to be born does not turn) */
            size_angle = i8_pick(i8_or(i8_and(size_angle, i8_all((int32_t)0xFFFF0000u)), i8_and(f8_to_half(a), low)), size_angle, i8_gt(birth, now));
        } else if (kind == 1) reach = f8_mul(f8_root(dot8(v, v)), f8_all(__builtin_fabsf(e->stretch)));
        else if (kind == 3) reach = f8_mul(f8_from_half(size_angle), f8_curve(e->length, t));

        /* in view? */
        const f8 radius = f8_mul(reach, f8_all(0.707106769f));
        f8 inside = f8_as(i8_all(-1));
        for (int k = 0; k < 4; k++) {
            const float* const q = e->plane[k];
            inside = f8_and(inside, f8_ge(f8_add(f8_mad(f8_all(q[0]), p[0], f8_mad(f8_all(q[1]), p[1], f8_mul(f8_all(q[2]), p[2]))), radius), f8_all(q[3])));
        }
        const uint32_t seen = f8_mask(inside) & alive & ~unborn;
        if (seen) {
            const uint32_t at = e->seen;
#define KEEP(field, value) f8_squeeze(&e->visible[field][at], value, seen)
            KEEP(V_X, p[0]); KEEP(V_Y, p[1]); KEEP(V_Z, p[2]); KEEP(V_T, t); KEEP(V_AGE, age); KEEP(V_SIZE, size); KEEP(V_REACH, reach); KEEP(V_BYTES, w[7]);
            if (kind) { KEEP(V_SIZE_ANGLE, w[6]); KEEP(V_VX, v[0]); KEEP(V_VY, v[1]); KEEP(V_VZ, v[2]); }
#undef KEEP
            e->seen = at + (uint32_t)__builtin_popcount(seen);
            if (e->seen > VISIBLE - 8) draw(e);
        }

        w[0] = p[0]; w[1] = p[1]; w[2] = p[2];
        w[4] = f8_as(i8_or(i8_and(life_vx, i8_all((int32_t)0xFFFF0000u)), i8_and(f8_to_half(keep[0]), low)));
        w[5] = f8_as(i8_or(i8_left(f8_to_half(keep[1]), 16), i8_and(f8_to_half(keep[2]), low)));
        w[6] = f8_as(size_angle);
        f8_transpose(w);
        for (uint32_t k = 0; k < 8; k++) {                      /* (a dead one: the next one goes there) */
            i8_store(to, i8_swap(i8_as(w[k])));
            to += (alive >> k & 1u) * PARTICLE;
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
    uint8_t born[PARTICLES_MAX * PARTICLE];
    uint8_t records[(PARTICLES_MAX + 8) * PARTICLE];
    uint8_t sprites[(PARTICLES_MAX + 8) * SPRITE];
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
    const uint32_t count = fx_u32(in + IN_COUNT), born = fx_u16(in + IN_BORN), trails = fx_u16(in + IN_BORN_TRAILS);
    if (count > PARTICLES_MAX || count + born + trails > PARTICLES_MAX || fx_u32(in + IN_KIND) > 4 || in[IN_TRACK_COUNT] > 4) return 0;
    return !born || fx_birth_known(in);
}
static int are_shapes_known(const uint8_t* s)
{
    const uint32_t n = fx_u32(s);
    if (n > SHAPES_MAX) return 0;
    for (uint32_t i = 0; i < n; i++) if (s[4 + i] > 3) return 0;
    return 1;
}

/* w->in is changed in place; the results are in w->records and w->sprites. 0 = something is not there: they are not to be used */
static int step_emitter(work_t* w, const parts_t* parts, uint32_t* alive, uint32_t* drawn)
{
    uint8_t* const in = w->in;
    emitter* const e = &w->e;
    const uint32_t count = fx_u32(in + IN_COUNT), trails = fx_u16(in + IN_BORN_TRAILS);
    uint32_t born = fx_u16(in + IN_BORN);
    prepare(e, in, parts);
    e->sprites = w->sprites;
    if (born | trails) {
        fx_random r;
        fx_random_start(&r, fx_u32(in + IN_SEED));
        if (born && !begin_particles(e, parts, &r, w->born, born)) return 0;
        if (trails) {
            const uint32_t n = parts->trails ? begin_trails(e, parts->trails, fx_u16(in + IN_TRAILS_SIZE), &r, w->born + born * PARTICLE, trails) : 0;
            if (n > trails) return 0;
            born += n;
        }
    }
    uint8_t* to = step_all(e, parts->old, count, w->records);
    to = step_all(e, w->born, born, to);
    draw(e);

    *alive = (uint32_t)(to - w->records) / PARTICLE;
    *drawn = e->drawn;
    fx_put32(in + IN_COUNT, *alive);
    fx_put32(in + IN_BORN, 0);                                  /* and IN_BORN_TRAILS */
    fx_put32(in + IN_DRAWN, *drawn);
    for (uint32_t i = 0; i < 3; i++) {                          /* none: the words the game knows for that */
        fx_put32(in + IN_BOX + 4 * i, *drawn ? fx_bits(fx_least(e->lo[i])) : 0x7FFFFFFFu);
        fx_put32(in + IN_BOX + 12 + 4 * i, *drawn ? fx_bits(fx_most(e->hi[i])) : 0xFFFFFFFFu);
    }
    return 1;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* For the check (fx_check.h)                                                                                          */
/* ------------------------------------------------------------------------------------------------------------------ */
/* Are the same particles drawn when the view is a little wider and all a little brighter, and the other way round? w->in stays. */
FX_COLD int is_clear(work_t* w, const parts_t* parts)
{
    uint8_t kept[SETTINGS];
    uint32_t alive[2], drawn[2];
    int done = 1;
    memcpy(kept, w->in, SETTINGS);
    for (int k = 0; k < 2; k++) {
        fx_widen_view(w->in, k ? -0.02f : 0.02f);
        for (uint32_t i = 0; i < 3; i++) fx_putf(w->in + IN_ALPHA_CURVE + 4 * i, fx_f32(kept + IN_ALPHA_CURVE + 4 * i) * (k ? 0.99f : 1.01f));
        done &= step_emitter(w, parts, &alive[k], &drawn[k]);
        memcpy(w->in, kept, SETTINGS);
    }
    return done && drawn[0] == drawn[1];
}
static const fx_field s_state_marks[] = { { IN_BOX - IN_MOVED, 24, FX_FLOAT } };
FX_COLD void mark_records(const emitter* e, uint8_t* m, const uint8_t* p, uint32_t n)
{
    static const fx_field fields[] = { { P_POS, 12, FX_FLOAT } };
    FX_MARK_RECORDS(m, n, PARTICLE, fields);
    for (; n; n--, m += PARTICLE, p += PARTICLE) {
        /* (shapes push along unit vectors, each right to 1 in 2700) */
        fx_mark_halves(m + P_VEL, p + P_VEL, 3, e->shapes ? fx_greatest_half(p + P_VEL, 3) * (1.0f / 700.0f) : 1.0e-3f);
        if (e->kind == 2) fx_mark_halves(m + P_ANGLE, p + P_ANGLE, 1, fx_is_near(fx_from_half(fx_u16(p + P_ANGLE)), 3.14159265f, 0.01f) ? 1.0e9f : 1.0e-5f);
    }
}
FX_COLD void mark_sprites(uint8_t* m, const uint8_t* p, uint32_t n)
{
    static const fx_field fields[] = { { 0, 16, FX_FLOAT }, { 24, 4, FX_NEAR } };
    FX_MARK_RECORDS(m, n, SPRITE, fields);
    for (; n; n--, m += SPRITE, p += SPRITE) {
        const float picture = fx_f32(p + 12);
        if (fx_is_near(picture, 0.0f, 1.0e-3f) || fx_is_near(picture, 1.0f, 1.0e-3f)) memset(m + 12, FX_NOBODY, 4);
        fx_mark_halves(m + 16, p + 16, 3, fx_greatest_half(p + 16, 3) * (1.0f / 700.0f) + 1.0e-4f);
        fx_mark_halves(m + 22, p + 22, 1, 1.0e-5f);
        fx_mark_halves(m + 28, p + 28, 2, 1.0e-5f);
    }
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The job on the game's memory                                                                                        */
/* ------------------------------------------------------------------------------------------------------------------ */
static int run_particles(wws_njob* nj, work_t* w)
{
    fx_input input;
    if (!nj->params || nj->params_len < 16) return fx_decline(nj, FX_PARAMS, 0, nj->params_len);
    const uint32_t state = fx_u32(nj->params + 8), records = fx_u32(nj->params + 12);
    if (!fx_open(&input, nj, 0)) return 0;
    uint8_t* const in = w->in;
    if (((state | records) & 15u) || !fx_copy_part(&input, in, 0, SETTINGS)) return fx_decline(nj, FX_ADDRESS, state, input.size);
    if (!is_known(in)) return fx_decline(nj, FX_KIND, fx_u32(in + IN_COUNT), fx_u32(in + IN_KIND));

    uint32_t at = SETTINGS, seam = 0;
    parts_t parts = { NULL, NULL, NULL, NULL, NULL, NULL, NULL };
#define SEE(to, size) do {                                                                                              \
        (to) = fx_see(&input, at, (size), w->seam + seam, sizeof w->seam - seam);                                        \
        if (!(to)) return fx_decline(nj, FX_ADDRESS, at, (size));                                                        \
        if ((to) == w->seam + seam) seam += ((size) + 15u) & ~15u;                                                       \
        at += (size);                                                                                                    \
    } while (0)
    if (in[FX_VIEW_MAP]) SEE(parts.map, FX_MAP_SIZE);
    if (in[IN_SHAPES]) {
        SEE(parts.shapes, SHAPES_SIZE);
        if (!are_shapes_known(parts.shapes)) return fx_decline(nj, FX_KIND, at, SHAPES_SIZE);
    }
    if (fx_u16(in + IN_BORN)) {
        const uint32_t points = fx_u16(in + BIRTH_MESH_POINTS), faces = fx_u16(in + BIRTH_MESH_FACES);
        SEE(parts.at, AT_SIZE);
        if (points) SEE(parts.points, 16u * points);
        if (faces) SEE(parts.faces, (12u * faces + 15u) & ~15u);
    }
    if (fx_u16(in + IN_TRAILS_SIZE)) SEE(parts.trails, fx_u16(in + IN_TRAILS_SIZE));
    const uint32_t count = fx_u32(in + IN_COUNT), cursor = fx_u32(in + FX_VIEW_POINTS);
    if (count) SEE(parts.old, count * PARTICLE);
#undef SEE
    if (!fx_cursor(nj, cursor)) return fx_decline(nj, FX_ADDRESS, cursor, 4);
    const int checked = fx_is_checked(nj);
    if (__builtin_expect(checked, 0)) {
        if (fx_u32(in + IN_BORN)) return fx_decline(nj, FX_RANDOM, state, count);       /* (and IN_BORN_TRAILS) */
        if (!is_clear(w, &parts)) return fx_decline(nj, FX_CLOSE, state, count);
    }
    uint32_t alive, drawn;
    if (!step_emitter(w, &parts, &alive, &drawn)) return fx_decline(nj, FX_NUMBER, at, count);

    /* from here on it is done */
    const uint32_t sprites = fx_room(nj, cursor, fx_u32(in + FX_VIEW_POINTS_END), drawn * SPRITE);
    fx_put32(in + IN_SPRITES_AT, sprites);
    uint8_t* m = fx_marks(nj, alive * PARTICLE);
    if (m) mark_records(&w->e, m, w->records, alive);
    fx_put(nj, records, w->records, alive * PARTICLE, m);
    if (sprites) {
        m = fx_marks(nj, drawn * SPRITE);
        if (m) mark_sprites(m, w->sprites, drawn);
        fx_put(nj, sprites, w->sprites, drawn * SPRITE, m);
    }
    m = fx_marks(nj, SETTINGS - IN_MOVED);
    if (m) FX_MARK_RECORDS(m, 1, SETTINGS - IN_MOVED, s_state_marks);
    fx_put_last(nj, state, in + IN_MOVED, SETTINGS - IN_MOVED, m);
    return 1;
}
static int run(wws_njob* nj)
{
    fx_run_begins(nj);
    work_t* const w = s_on ? get_work() : NULL;
    if (!w) return 0;
    const unsigned floats = fx_floats_on();
    const int done = run_particles(nj, w);
    fx_floats_off(floats);
    return done;
}
SPU_NJOB(jobmod_d46637430ef9_e5bb8, "particles", run, 0x1, WWS_NMOD_ANY_ORDER | WWS_NMOD_MARKED, .rel = 2e-6f, .abs = 0.02f, .reasons = fx_reasons)

/* a block with few particles is no job: small_jobs.h */
static uint32_t how_much(const uint8_t* state)
{
    return fx_u32(state + IN_COUNT - IN_MOVED) + fx_u16(state + IN_BORN - IN_MOVED) + fx_u16(state + IN_BORN_TRAILS - IN_MOVED);
}
const small_job small_job_particles = { run, SETTINGS, IN_MOVED, how_much };

/* ------------------------------------------------------------------------------------------------------------------ */
/* The same inside the translated job                                                                                  */
/* ------------------------------------------------------------------------------------------------------------------ */
enum {
    V_MANAGER   = 0x0A320,      /* the job manager's table */
    V_STARTED   = 0x0A330,
    V_FIRST     = 0x0A340,      /* the variables that the start-up code clears */
    V_BOX_MAX   = 0x0A370,      /* where the box starts: -huge, +huge */
    V_BOX_MIN   = 0x0A380,
    V_ONCE      = 0x0A440,      /* 0x6118: a constant made at its first use */
    V_END       = 0x0AD00,
    IRQ_SAVE    = 0x3FE80,      /* where the manager's interrupt handler keeps r76..r79 of the code it interrupted */
    IRQ_SAVE_END = 0x3FEC0,
};

/* 0x6118: r3 = IN, r4 = a light map or 0, r5 = shapes or 0, r6 = where the emitter is (only with births), r7 / r8 = the mesh's
 * points / triangles or 0, r9 = trails or 0, r10 = the particles, r11 = room for the sprites. */
static int particle_step(spu_context* ctx)
{
    const uint32_t in = ctx->gpr[3]._u32[0], map = ctx->gpr[4]._u32[0], shapes = ctx->gpr[5]._u32[0], at = ctx->gpr[6]._u32[0];
    const uint32_t points = ctx->gpr[7]._u32[0], faces = ctx->gpr[8]._u32[0], trails = ctx->gpr[9]._u32[0];
    const uint32_t particles = ctx->gpr[10]._u32[0], out = ctx->gpr[11]._u32[0], sp = ctx->gpr[1]._u32[0];
    if ((g_spu_jobrec_mode & SPU_JOBREC_RECORD) || fx_ps3_wanted()) return 0;     /* a recording is what the PS3's code does */
    if (((in | particles | out | sp) & 15u) || in < V_END || out < V_END || sp > 0x40000u - 32u || in + SETTINGS > sp || !is_known(ctx->ls + in)) return 0;
    if (!fx_in_store(map, FX_MAP_SIZE) || !fx_in_store(shapes, SHAPES_SIZE) || !fx_in_store(at, AT_SIZE) || !fx_in_store(trails, fx_u16(ctx->ls + in + IN_TRAILS_SIZE)) ||
        !fx_in_store(points, 16u * fx_u16(ctx->ls + in + BIRTH_MESH_POINTS)) || !fx_in_store(faces, 12u * fx_u16(ctx->ls + in + BIRTH_MESH_FACES))) return 0;
    const uint32_t count = fx_u32(ctx->ls + in + IN_COUNT), born = fx_u16(ctx->ls + in + IN_BORN), more = fx_u16(ctx->ls + in + IN_BORN_TRAILS);
    const uint32_t bytes = (count + born + more) * PARTICLE;
    if (particles + bytes > sp - 0x1000u || out + bytes > sp - 0x1000u) return 0;
    if ((ctx->ls[in + IN_SHAPES] && (!shapes || !are_shapes_known(ctx->ls + shapes))) || (born && !at) ||
        (born && fx_u32(ctx->ls + in + BIRTH_SHAPE) == 2 && (!points || !faces))) return 0;
    work_t* const w = get_work();
    if (!w) return 0;
#define LS(a) ((a) ? ctx->ls + (a) : NULL)
    const parts_t parts = { ctx->ls[in + FX_VIEW_MAP] ? LS(map) : NULL, ctx->ls[in + IN_SHAPES] ? LS(shapes) : NULL, LS(at), LS(points), LS(faces), LS(trails), ctx->ls + particles };
#undef LS
    memcpy(w->in, ctx->ls + in, SETTINGS);
    const unsigned floats = fx_floats_on();
    uint32_t alive = 0, drawn = 0;
    const int done = step_emitter(w, &parts, &alive, &drawn);
    fx_floats_off(floats);
    if (!done) return 0;
    memcpy(ctx->ls + in, w->in, SETTINGS);
    memcpy(ctx->ls + particles, w->records, alive * PARTICLE);
    memcpy(ctx->ls + out, w->sprites, drawn * SPRITE);
    return 1;
}

/* 0x9BB8: r1 = stack, r3 = the job manager's table, r4 = 0. Returns the time around main in r3. */
static int particle_job(spu_context* ctx)
{
    enum { MAIN = 0x8060, BACK = 0x9C64 };
    if (ctx->gpr[4]._u32[0]) return 0;                          /* the original stops the SPU then */
    const uint32_t sp = ctx->gpr[1]._u32[0];
    const u128 r0 = ctx->gpr[0], r1 = ctx->gpr[1], r80 = ctx->gpr[80], r81 = ctx->gpr[81], r82 = ctx->gpr[82], r126 = ctx->gpr[126];
    ls_put_quad(ctx, sp + 16, spu__xl(r0));

    const u128 t0 = spu_rdch(ctx, SPU_RdDec);
    ls_put_quad(ctx, V_MANAGER, spu__xl(ctx->gpr[3]));
    ls_put_quad(ctx, V_STARTED, _mm_setzero_si128());
    /* of the 2.5 KB of variables, the translated 0x6118 needs these (if it has to run) */
    ls_put_quad(ctx, V_BOX_MAX, _mm_set1_epi32(-1));
    ls_put_quad(ctx, V_BOX_MIN, _mm_set1_epi32(0x7FFFFFFF));
    ls_put_quad(ctx, V_ONCE, _mm_setzero_si128());
    const u128 t1 = spu_rdch(ctx, SPU_RdDec);
    const u128 before = spu_sf(t1, t0);
    ctx->gpr[79] = t1;                                          /* an interrupt in main puts r79 into local store */

    /* main, as the translated code makes a call */
    ctx->gpr[1] = spu_ai(r1, -96);
    ls_put_quad(ctx, sp - 96, spu__xl(r1));                     /* the back chain */
    ctx->gpr[126] = spu_link(0);                                /* the module is where it was linked */
    spu_native_call(ctx, MAIN, BACK);

    const u128 t2 = spu_rdch(ctx, SPU_RdDec);
    const u128 after = spu_sf(spu_rdch(ctx, SPU_RdDec), t2);
    ctx->gpr[3] = spu_a(before, after);
    ctx->gpr[0] = r0; ctx->gpr[1] = r1;
    ctx->gpr[80] = r80; ctx->gpr[81] = r81; ctx->gpr[82] = r82; ctx->gpr[126] = r126;
    ctx->int_enable = 0;
    if (g_spu_jobrec_mode) {
        spu_native_dead_ls(V_FIRST, V_END);
        spu_native_dead_ls(sp > 0x1000u ? sp - 0x1000u : 0, sp & ~15u);
        spu_native_dead_ls(IRQ_SAVE, IRQ_SAVE_END);
    }
    return 1;
}

SPU_NATIVE(jobmod_d46637430ef9_e5bb8, 0x6118, particle_step)
SPU_NATIVE(jobmod_d46637430ef9_e5bb8, 0x9BB8, particle_job)
