/* fx_birth.h -- where a new particle or spark begins, and how fast. Both jobs' settings blocks have the same words for it, and with
 * the births comes the same block about where the emitter is. */
#ifndef NATIVES_SPU_FX_BIRTH_H
#define NATIVES_SPU_FX_BIRTH_H

#include "fx_pc.h"

/* Where the random numbers come from: fx_pc.h, unless the job brings a generator of its own */
#ifndef FX_BIRTH_RANDOM
#define FX_BIRTH_RANDOM fx_random
#define FX_BIRTH_SHARE  fx_share
#endif

/* in the emitter's settings. f = float, w = word, h = 16 bits, b = byte */
enum {
    BIRTH_MIN       = 0x140,    /* 3f: the box (or point) of birth */
    BIRTH_MAX       = 0x14C,    /* 3f */
    BIRTH_DIRECTION = 0x158,    /* 3f: or the place that new ones fly away from (BIRTH_DIR_KIND 1) */
    BIRTH_SPEED     = 0x184,    /* 2f: a range, as the following ones */
    BIRTH_OFFSET    = 0x18C,    /* 2f: along the direction */
    BIRTH_CONE      = 0x194,    /* 2f: angle from the direction */
    BIRTH_LIFE      = 0x19C,    /* 2f: seconds */
    BIRTH_SHAPE     = 0x1AC,    /* w: 0 point, 1 box, 2 mesh */
    BIRTH_DIR_KIND  = 0x1B0,    /* w: 0 BIRTH_DIRECTION, 1 away from there, 2 the triangle's normal */
    BIRTH_SPACE     = 0x1B4,    /* w: what the birth speed is relative to: 0 what carries the emitter, 1 the same without its motion,
                                 * 2 the world, 3 the emitter itself; else there is none */
    BIRTH_SPREAD    = 0x1B8,    /* f: how far from even the directions are, 0..1 */
    BIRTH_FLATTEN   = 0x1BC,    /* f */
    BIRTH_MESH_AREA = 0x1C0,    /* f */
    BIRTH_MESH_POINTS = 0x1C4,  /* h */
    BIRTH_MESH_FACES = 0x1C6,   /* h */

    /* where the emitter is: */
    AT_PLACE        = 0x00,     /* 4 columns */
    AT_CARRIED      = 0x40,     /* 4 columns: a place -> its velocity, moving with what carries the emitter */
    AT_OWN_MOTION   = 0x80,     /* 4 columns: the same for the emitter's space */
    AT_AZIMUTH      = 0xC0,     /* f: the first one's angle around the direction */
    AT_AZIMUTH_STEP = 0xC4,     /* f */
    AT_TRANSFORM    = 0xC8,     /* b */
    AT_TRACK_SHARE  = 0xC9,     /* b[]: which share of 255 the colours up to this one have */
    AT_SIZE         = 0xD0,
};

typedef struct {
    const uint8_t *in, *points, *faces;
    uint32_t shape, dir_kind, space;
    int has_speed, has_offset, transform;
    float azimuth, around, cone, middle, spread, flatten;
    fx_place place, carried, own, into;
} fx_birth;

/* What a birth needs is known, and there. */
static inline int fx_birth_known(const uint8_t* in)
{
    const uint32_t shape = fx_u32(in + BIRTH_SHAPE);
    return shape <= 2 && fx_u32(in + BIRTH_DIR_KIND) <= 2 && (shape != 2 || (fx_u16(in + BIRTH_MESH_FACES) && fx_u16(in + BIRTH_MESH_POINTS)));
}
FX_INLINE int fx_is_range(const uint8_t* p) { return __builtin_fabsf(fx_f32(p)) >= 1.0e-4f || __builtin_fabsf(fx_f32(p + 4)) >= 1.0e-4f; }

/* into: the world -> the space the emitter's records are in */
static inline void fx_birth_start(fx_birth* b, const uint8_t* in, const uint8_t* at, const uint8_t* points, const uint8_t* faces, const fx_place* into)
{
    b->in = in; b->points = points; b->faces = faces;
    b->shape = fx_u32(in + BIRTH_SHAPE);
    b->dir_kind = fx_u32(in + BIRTH_DIR_KIND);
    b->space = fx_u32(in + BIRTH_SPACE);
    b->has_speed = fx_is_range(in + BIRTH_SPEED);
    b->has_offset = fx_is_range(in + BIRTH_OFFSET);
    b->transform = at[AT_TRANSFORM];
    b->azimuth = fx_f32(at + AT_AZIMUTH);
    b->around = fx_f32(at + AT_AZIMUTH_STEP);
    b->cone = fx_f32(in + BIRTH_CONE + 4) - fx_f32(in + BIRTH_CONE);
    b->middle = fx_f32(in + BIRTH_CONE) + b->cone * 0.5f;
    b->spread = fx_f32(in + BIRTH_SPREAD);
    b->flatten = fx_f32(in + BIRTH_FLATTEN);
    b->place = fx_columns(at + AT_PLACE);
    b->carried = fx_columns(at + AT_CARRIED);
    b->own = fx_columns(at + AT_OWN_MOTION);
    b->into = *into;
}

static inline float fx_birth_range(FX_BIRTH_RANDOM* r, const uint8_t* p) { const float lo = fx_f32(p), hi = fx_f32(p + 4); return (hi - lo) * FX_BIRTH_SHARE(r) + lo; }

/* A point on the mesh of triangles {f area, 3 h corners}, evenly spread. 0 = a corner that is not there */
static inline int fx_birth_on_mesh(const fx_birth* b, FX_BIRTH_RANDOM* r, __m128* at, __m128* normal)
{
    const uint32_t faces = fx_u16(b->in + BIRTH_MESH_FACES), points = fx_u16(b->in + BIRTH_MESH_POINTS);
    const uint8_t* face = b->faces;
    float left = fx_f32(b->in + BIRTH_MESH_AREA) * FX_BIRTH_SHARE(r) - fx_f32(face);
    for (uint32_t i = 1; i != faces && left > 0.0f; i++) {
        face += 12;
        left -= fx_f32(face);
    }
    const uint32_t k0 = fx_u16(face + 4), k1 = fx_u16(face + 6), k2 = fx_u16(face + 8);
    if (k0 >= points || k1 >= points || k2 >= points) return 0;
    const __m128 p0 = fx_vec3(b->points + 16 * k0), p1 = fx_vec3(b->points + 16 * k1), p2 = fx_vec3(b->points + 16 * k2);
    float u = FX_BIRTH_SHARE(r), v = FX_BIRTH_SHARE(r);
    if (u + v > 1.0f) { u = 1.0f - u; v = 1.0f - v; }           /* the other half of the parallelogram: turn it over */
    *at = fx_mad(p2, fx_all(1.0f - u - v), fx_mad(p0, fx_all(u), _mm_mul_ps(p1, fx_all(v))));
    *normal = fx_unit(fx_cross(_mm_sub_ps(p1, p0), _mm_sub_ps(p2, p0)), _mm_setr_ps(1.0f, 0, 0, 0));
    return 1;
}

/* The next one's place and velocity. 0 = the mesh is broken */
static inline int fx_birth_next(fx_birth* b, FX_BIRTH_RANDOM* r, __m128* place, __m128* velocity)
{
    const uint8_t* const in = b->in;
    const __m128 x_axis = _mm_setr_ps(1.0f, 0, 0, 0), y_axis = _mm_setr_ps(0, 1.0f, 0, 0);
    __m128 pos = fx_vec3(in + BIRTH_MIN), vel = _mm_setzero_ps(), normal = x_axis;
    if (b->shape == 1) {
        const float x = FX_BIRTH_SHARE(r), y = FX_BIRTH_SHARE(r), z = FX_BIRTH_SHARE(r);
        pos = fx_mad(_mm_sub_ps(fx_vec3(in + BIRTH_MAX), pos), _mm_setr_ps(x, y, z, 0.0f), pos);
    } else if (b->shape == 2 && !fx_birth_on_mesh(b, r, &pos, &normal)) return 0;

    if (b->has_speed) {
        __m128 d = fx_vec3(in + BIRTH_DIRECTION);
        if (b->dir_kind == 1) d = fx_unit(fx_xyz(_mm_sub_ps(pos, d)), x_axis);
        else if (b->dir_kind == 2) d = normal;
        if (b->has_offset) pos = fx_mad(d, fx_all(fx_birth_range(r, in + BIRTH_OFFSET)), pos);
        float az = b->azimuth, el = b->middle;
        if (b->spread != 0.0f) {
            az += b->spread * (FX_BIRTH_SHARE(r) - 0.5f) * b->around;
            el += b->spread * (FX_BIRTH_SHARE(r) - 0.5f) * b->cone;
        }
        const float speed = fx_birth_range(r, in + BIRTH_SPEED);
        __m128 s, c;
        float sine[4], cosine[4];
        fx_sincos(_mm_setr_ps(az, el, 0, 0), &s, &c);
        _mm_storeu_ps(sine, s);
        _mm_storeu_ps(cosine, c);
        const __m128 z = fx_unit(d, x_axis), across = fx_cross(x_axis, z);
        const __m128 x = fx_unit(fx_dot3(across, across) < 1.0e-4f ? fx_cross(y_axis, z) : across, y_axis), y = fx_cross(z, x);
        vel = fx_mad(z, fx_all(b->flatten * cosine[1]), _mm_mul_ps(fx_mad(x, fx_all(cosine[0]), _mm_mul_ps(y, fx_all(sine[0]))), fx_all(-sine[1])));
        vel = _mm_mul_ps(vel, fx_all(speed));
        b->azimuth += b->around;
    }

    if (b->transform) {
        const __m128 there = fx_placed(&b->place, pos);
        __m128 v = _mm_setzero_ps();
        if (b->space <= 1) v = fx_turned(&b->place, vel);
        else if (b->space <= 3) v = vel;
        if (b->space == 0) v = _mm_add_ps(v, fx_placed(&b->carried, there));
        if (b->space != 3) v = _mm_sub_ps(v, fx_placed(&b->own, there));
        pos = fx_placed(&b->into, there);
        vel = fx_turned(&b->into, v);
    }
    *place = pos;
    *velocity = vel;
    return 1;
}

/* Which of `count` colours, by a random number (its upper half) */
static inline uint8_t fx_birth_colour(const uint8_t* at, uint32_t count, uint32_t bits)
{
    const uint32_t pick = (bits >> 16) % 255u + 1u;
    uint32_t k = 0;
    while (k + 1 < count && pick > at[AT_TRACK_SHARE + k]) k++;
    return (uint8_t)k;
}

#endif
