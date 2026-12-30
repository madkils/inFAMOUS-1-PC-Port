/* jobmod_c83dc5b0b7ee.c -- the debris job: one emitter's bits and pieces, one frame (entry 0xA790, module base 0x4000).
 *
 * WHAT THE JOB DOES
 * Chips of stone, wood and glass that fly, tumble, jump off the ground and lie about. The game keeps an emitter as a settings block
 * (0x320 bytes, called IN here) and its pieces, 80 bytes each. A job gets both, moves the pieces on by a frame, and writes for each one
 * that can be seen where the graphics card is to draw a copy of the emitter's model: a matrix of 3 rows and a colour, 52 bytes.
 *
 *   1. The eye, the view's four planes and up to two planes to jump off are brought into the emitter's space.
 *   2. New pieces are born (their number is at IN+0x314): fx_birth.h, then a way to lie and a spin, the faster the more.
 *   3. Dead pieces: the last one of the list takes the place.
 *   4. Speed and spin go through a matrix each (gravity and air, made by the game for the length of this frame), then turn and place follow.
 *   5. A piece is a ball for the planes: see bounce().
 *   6. What is in view and not faded out is written, and a box around it kept.
 *
 * WHERE EVERYTHING IS
 * Buffer set 0: IN; with births AT_SIZE bytes of where the emitter is and the mesh's points (16 bytes each) and triangles (12); the pieces.
 * Out: IN+0x200 .. +0x320 where parameter 2 says, pieces and matrices into the frame's two buffers whose cursors IN names. All of it is
 * computed first and written last.
 *
 * WHAT IS LEFT OUT
 *   - The PS3's ball turns with the push out of a plane, too: a push toward the centre of a ball turns nothing, it was the rounding of zero.
 *     What is left of three products of vectors each is two numbers (bounce()).
 *   - A second pass over the planes at the end of each piece, whose result nobody took.
 * run() declines on what cannot be (more than ROOM pieces, more than two planes, a broken mesh, memory that is not there) and on a block of
 * IN+0x31C bytes in front of the pieces, which has not been seen in use.
 *
 * WHAT DIFFERS FROM THE PS3
 * Sums are rounded, not cut off. The random numbers are the game's own ones in the same order, so births and jumps can be compared: against two
 * recorded jobs (20 births; 77 pieces that lie on the ground) places are off by 0.012 at 60,000 units from the origin (three steps of a
 * float there), speeds by 0.0002, turns by 0.0000002, and every count, address, time of death and random choice is the same.
 * Switch: PS3_PC_FX without `debris` (fx_pc.h), or PS3_PC_JOBS_OFF=debris.
 *
 * WHERE THE PIECES WERE
 * A piece that flies goes many pixels a picture, and nothing else in the game says so. While a temporal upscaler or anti-aliasing asks for what
 * moves (ps3emu/title_camera.h, "SMALL PIECES"), the places from before this step go in front of the matrices, 80 bytes and 16 for each piece
 * that has moved far enough to be seen, 64 at most; IN_DRAWN_AT names the matrices, as ever. PS3_PC_DEBRIS_MV=0: never. Not in a check or a
 * recording, whose bytes are compared.
 */
#include <math.h>
#include <stddef.h>
#include "../../engine/include/ps3emu/pc_city_inf1.h"       /* does somebody ask? */
#include "../../engine/include/ps3emu/title_camera.h"
#include "fx_pc.h"

/* ------------------------------------------------------------------------------------------------------------------ */
/* The game's random numbers: a linear generator, shuffled by a table                                                  */
/* ------------------------------------------------------------------------------------------------------------------ */
typedef struct { uint32_t next, last, table[32]; } game_random;
static uint32_t random_step(uint32_t x) { return x * 0x19660Du + 0x3C6EF35Fu; }
static void game_random_start(game_random* r, uint32_t seed)
{
    for (int i = 0; i < 8; i++) seed = random_step(seed);
    for (int i = 0; i < 32; i++) r->table[i] = seed = random_step(seed);
    r->next = r->last = seed;
}
static inline float game_share(game_random* r)                              /* 0 <= x < 1 */
{
    uint32_t* const place = &r->table[r->last & 31u];
    r->last = *place;
    *place = r->next = random_step(r->next);
    return (float)(int32_t)((r->last & 0x3FFFFFFFu) >> 6) * 0x1p-24f;
}
#define FX_BIRTH_RANDOM game_random
#define FX_BIRTH_SHARE  game_share
#include "fx_birth.h"
#include "fx_check.h"

/* ------------------------------------------------------------------------------------------------------------------ */
/* Layouts                                                                                                             */
/* ------------------------------------------------------------------------------------------------------------------ */
enum {
    /* IN: the emitter's settings. f = float, w = word, b = byte. The first 0x138 bytes are the view (FX_VIEW_*); what births need
     * is in fx_birth.h. */
    IN_SIZE         = 0x164,    /* 3f: a + b t + c t^2, times the piece's own size; t: 0 = birth, 1 = death */
    IN_ALPHA        = 0x170,    /* 3f: the same for how much of it can be seen */
    IN_FADE_START   = 0x17C,    /* f, f: seen less and less between these distances */
    IN_FADE_END     = 0x180,
    IN_SIZES        = 0x1A4,    /* 2f: a range: a new one's own size */
    IN_BOUNCE       = 0x1D0,    /* 2f: a range: how much of the speed into a plane comes back, */
    IN_FRICTION     = 0x1D8,    /* 2f: a range: and the friction there */
    IN_REACH        = 0x1E4,    /* f: a piece of size 1 reaches so far from its centre (what is in view) */
    IN_RADIUS       = 0x1E8,    /* f: and is a ball of this radius (what touches a plane) */
    IN_LIES_FLAT    = 0x1F0,    /* b: a piece that touches a plane turns its z axis upright */
    IN_ENDS_THERE   = 0x1F1,    /* b: or ends */
    IN_PLACE        = 0x200,    /* 4 columns: the emitter's space -> the world. From here on IN is sent back. */
    IN_SLOWER       = 0x240,    /* 4 columns: a speed -> the next frame's */
    IN_SPIN_SLOWER  = 0x280,    /* 4 columns: a spin -> the next frame's */
    IN_PLANES       = 0x2C0,    /* 2 planes to jump off */
    IN_PLANE_COUNT  = 0x2E0,    /* b */
    IN_COUNT        = 0x2E4,    /* w */
    IN_PIECES_AT    = 0x2E8,    /* w: where the pieces went, 0 = no room */
    IN_DRAWN_AT     = 0x2EC,    /* w: where the matrices went */
    IN_SEED         = 0x2F0,    /* w */
    IN_BOX          = 0x2F4,    /* 3f min, 3f max */
    IN_SENT         = 0x30C,    /* w: how many pieces were sent: with the ones that died in this frame, at the end */
    IN_DRAWN        = 0x310,    /* w */
    IN_BORN         = 0x314,    /* w */
    IN_MORE         = 0x31C,    /* w: bytes of a block in front of the pieces */
    SETTINGS        = 0x320,

    /* a piece */
    PIECE           = 80,
    P_TURN          = 0x00,     /* 4f: a quaternion */
    P_PLACE         = 0x10,     /* 3f */
    P_SIZE          = 0x1C,     /* f */
    P_SPEED         = 0x20,     /* 3f */
    P_SPIN          = 0x2C,     /* 3f: radians a second */
    P_BIRTH         = 0x38,     /* w */
    P_DEATH         = 0x3C,     /* w */
    P_TOUCHED       = 0x40,     /* b: a plane, in this frame. 3 bytes behind it are nothing. */
    P_WORD          = 0x44,     /* w: 0; 8 bytes behind it are nothing */
    ROOM            = 1024,     /* (a local store has room for no more than 600 with their matrices) */

    DRAWN           = 52,       /* 3 rows of 4f; 4 b: r g b a */
    PLANES_MAX      = 2,
};

/* ------------------------------------------------------------------------------------------------------------------ */
/* One emitter                                                                                                         */
/* ------------------------------------------------------------------------------------------------------------------ */
typedef struct { const uint8_t *at, *points, *faces, *old; } parts_t;       /* what lies behind IN, each NULL if it is not there */

typedef struct {
    uint8_t* in;
    int32_t now;
    float step, radius, reach, fade_end, fade_scale, size[3], alpha[3];
    __m128 eye, view[4], plane[PLANES_MAX];     /* view: x of all four planes, y, z, distance */
    uint32_t planes, touched;                   /* touched: how often a plane was, for the check */
    fx_place slower, spin_slower, into;
    game_random random;
} emitter;

typedef struct {
    _Alignas(64) uint8_t in[SETTINGS];
    uint8_t seam[0x8000];                       /* for parts of the input that are not in one piece */
    emitter e;
    _Alignas(64) uint8_t pieces[(ROOM + 1) * PIECE];
    uint32_t flew;                              /* how many of them have moved: */
    struct { _Alignas(16) tmov_piece piece[TMOV_PIECES_MAX]; tmov_pieces head; } front;     /* as they lie in front of `drawn`, the last ones used */
    _Alignas(64) uint8_t drawn[(ROOM + 1) * DRAWN + 16];
} work_t;
_Static_assert(DRAWN == TMOV_COPY && sizeof(tmov_pieces) == 80 && sizeof(tmov_piece) == 16, "title_camera.h");

static int s_on, s_tell;
__attribute__((constructor)) static void read_switches(void)
{
    const char* const e = getenv("PS3_PC_DEBRIS_MV");
    s_on = fx_switch("debris");
    s_tell = !(e && *e == '0');
}

/* 1. The settings, in the emitter's space */
static void prepare(emitter* e, uint8_t* in)
{
    const fx_place place = fx_columns(in + IN_PLACE);
    e->in = in;
    e->into = fx_inverse(&place);
    e->now = (int32_t)fx_u32(in + FX_VIEW_NOW);
    e->step = fx_f32(in + FX_VIEW_STEP);
    e->radius = fx_f32(in + IN_RADIUS);
    e->reach = fx_f32(in + IN_REACH);
    e->fade_end = fx_f32(in + IN_FADE_END);
    const float fade = e->fade_end - fx_f32(in + IN_FADE_START);
    e->fade_scale = 1.0f / (fade > 1.0f ? fade : 1.0f);
    for (int i = 0; i < 3; i++) {
        e->size[i] = fx_f32(in + IN_SIZE + 4 * i);
        e->alpha[i] = fx_f32(in + IN_ALPHA + 4 * i);
    }
    e->eye = fx_xyz(fx_placed(&e->into, fx_vec(in + FX_VIEW_EYE)));
    for (int i = 0; i < 4; i++) e->view[i] = fx_moved_plane(&place, &e->into, fx_vec(in + FX_VIEW_PLANES + 16 * i));
    _MM_TRANSPOSE4_PS(e->view[0], e->view[1], e->view[2], e->view[3]);
    e->planes = in[IN_PLANE_COUNT];
    e->touched = 0;
    for (uint32_t i = 0; i < e->planes; i++) {
        e->plane[i] = fx_moved_plane(&place, &e->into, fx_vec(in + IN_PLANES + 16 * i));
        fx_put_vec(in + IN_PLANES + 16 * i, e->plane[i]);       /* (goes back to the game like this) */
    }
    e->slower = fx_columns(in + IN_SLOWER);
    e->spin_slower = fx_columns(in + IN_SPIN_SLOWER);
}

/* a b of two quaternions x y z w */
FX_INLINE __m128 turned_by(__m128 a, __m128 b)
{
    const __m128 v = _mm_add_ps(fx_mad(a, FX_ALL(b, 3), _mm_mul_ps(b, FX_ALL(a, 3))), fx_cross(a, b));
    const float w = _mm_cvtss_f32(FX_ALL(a, 3)) * _mm_cvtss_f32(FX_ALL(b, 3)) - fx_dot3(a, b);
    return _mm_blend_ps(v, fx_all(w), 8);
}
FX_INLINE __m128 unit4(__m128 q)
{
    const __m128 l = _mm_dp_ps(q, q, 0xFF);
    return _mm_mul_ps(q, _mm_div_ps(fx_all(1.0f), _mm_sqrt_ps(l)));
}

/* The turn that a matrix of three columns is */
static __m128 turn_of(const fx_place* m)
{
    float c[3][4], q[4];
    _mm_storeu_ps(c[0], m->x); _mm_storeu_ps(c[1], m->y); _mm_storeu_ps(c[2], m->z);
    const float sum = c[0][0] + c[1][1] + c[2][2];
    if (sum > 0.0f) {
        const float s = fx_root(sum + 1.0f), f = 0.5f / s;
        q[3] = s * 0.5f;
        q[0] = (c[1][2] - c[2][1]) * f;
        q[1] = (c[2][0] - c[0][2]) * f;
        q[2] = (c[0][1] - c[1][0]) * f;
    } else {
        uint32_t i = c[1][1] > c[0][0];
        if (c[2][2] > c[i][i]) i = 2;
        const uint32_t j = i == 2 ? 0 : i + 1, k = j == 2 ? 0 : j + 1;
        const float s = fx_root(c[i][i] - (c[j][j] + c[k][k]) + 1.0f), f = s != 0.0f ? 0.5f / s : 0.0f;
        q[i] = s * 0.5f;
        q[3] = (c[j][k] - c[k][j]) * f;
        q[j] = (c[i][j] + c[j][i]) * f;
        q[k] = (c[i][k] + c[k][i]) * f;
    }
    return _mm_loadu_ps(q);
}
/* The shortest turn that brings direction a to direction b */
static __m128 turn_between(__m128 a, __m128 b)
{
    const __m128 across = fx_cross(a, b);
    const float along = fx_dot3(a, b);
    if (fx_dot3(across, across) > 1.0e-30f) return unit4(_mm_blend_ps(across, fx_all(fx_root(fx_dot3(a, a) * fx_dot3(b, b)) + along), 8));
    if (along >= 0.0f) return _mm_setr_ps(0, 0, 0, 1.0f);
    float v[4];                                 /* the other way round: about anything that lies across */
    _mm_storeu_ps(v, a);
    return fx_unit(__builtin_fabsf(v[0]) > __builtin_fabsf(v[1]) ? _mm_setr_ps(v[2], 0, -v[0], 0) : _mm_setr_ps(0, v[2], -v[1], 0), _mm_setr_ps(1.0f, 0, 0, 0));
}

/* 2. A new piece. 0 = the mesh is broken */
static int bear(emitter* e, const parts_t* parts, uint8_t* p, uint32_t count)
{
    fx_birth b;
    fx_birth_start(&b, e->in, parts->at, parts->points, parts->faces, &e->into);
    const fx_place turn = { fx_turned(&e->into, b.place.x), fx_turned(&e->into, b.place.y), fx_turned(&e->into, b.place.z), _mm_setzero_ps() };
    const __m128 lie = turn_of(&turn);
    for (; count; count--, p += PIECE) {
        __m128 place, speed;
        memset(p, 0, PIECE);
        if (!fx_birth_next(&b, &e->random, &place, &speed)) return 0;
        const float life = fx_birth_range(&e->random, e->in + BIRTH_LIFE), size = fx_birth_range(&e->random, e->in + IN_SIZES);
        const float spin = 10.0f * fx_clamp01(0.001f * fx_root(fx_dot3(speed, speed)));
        const float x = game_share(&e->random), y = game_share(&e->random), z = game_share(&e->random);
        fx_put_vec(p + P_TURN, lie);
        fx_put_vec3(p + P_PLACE, place);
        fx_putf(p + P_SIZE, size);
        fx_put_vec3(p + P_SPEED, speed);
        fx_put_vec3(p + P_SPIN, _mm_mul_ps(_mm_sub_ps(_mm_setr_ps(x, y, z, 0.5f), fx_all(0.5f)), fx_all(2.0f * spin)));
        fx_put32(p + P_BIRTH, (uint32_t)e->now);
        fx_put32(p + P_DEATH, (uint32_t)e->now + (uint32_t)(int32_t)(life * 1440.0f + 0.5f));
    }
    return 1;
}

/* One piece while it is worked on */
typedef struct { __m128 turn, place, speed, spin; } motion;

/* 5. The piece is a ball, and `deep` in the plane n (unit length): it is put onto it, and gets a push. Along n the push j turns the speed
 * into the plane round, but for a part. Friction acts on the speed of the point that touches, which has the spin in it: against it, with
 * f j at most, and with no more than what stops that point. A push k at the edge of a ball of radius r with its mass in it changes the
 * speed of the edge by k + 2.5 k: 1 by the ball's speed, 2.5 by its spin. */
static void bounce(emitter* e, motion* m, __m128 n, float deep, float radius)
{
    m->place = fx_mad(n, fx_all(deep), m->place);
    const float r = radius > 1.0f ? radius : 1.0f;
    const float back = fx_birth_range(&e->random, e->in + IN_BOUNCE), friction = fx_birth_range(&e->random, e->in + IN_FRICTION);
    const __m128 edge = fx_mad(fx_cross(n, m->spin), fx_all(r), m->speed);      /* speed + spin x (-r n) */
    const float into = fx_dot3(edge, n), j = -(1.0f + back) * into;
    const __m128 along = fx_mad(n, fx_all(-into), edge);
    const float slide = fx_root(fx_dot3(along, along)), most = 3.5f * friction * j;
    m->speed = fx_mad(n, fx_all(j), m->speed);
    if (!(slide > 1.0e-15f) || !(most * most >= 1.0e-4f)) return;
    const float k = fx_clamp01(slide / most) * friction * j;
    const __m128 t = _mm_mul_ps(along, fx_all(1.0f / slide));
    m->speed = fx_mad(t, fx_all(-k), m->speed);
    m->spin = fx_mad(fx_cross(n, t), fx_all(2.5f * k / r), m->spin);
}

/* 3 to 6. All of them, `count` in w->pieces. Returns how many live; *drawn: how many matrices are in w->drawn */
static uint32_t step_all(work_t* w, uint32_t count, uint32_t* drawn)
{
    emitter* const e = &w->e;
    const __m128 one = fx_all(1.0f);
    __m128 lo = _mm_castsi128_ps(_mm_set1_epi32(0x7F7FFFFF)), hi = _mm_xor_ps(lo, _mm_set1_ps(-0.0f));
    uint8_t* to = w->drawn;
    w->flew = 0;
    for (uint32_t i = 0; i < count; i++) {
        uint8_t* const p = w->pieces + PIECE * i;
        while ((int32_t)fx_u32(p + P_DEATH) <= e->now) {
            uint8_t dead[PIECE];
            uint8_t* const last = w->pieces + PIECE * --count;
            if (last == p) goto done;
            memcpy(dead, p, PIECE); memcpy(p, last, PIECE); memcpy(last, dead, PIECE);
        }
        const __m128 before = fx_vec3(p + P_PLACE);
        const int32_t birth = (int32_t)fx_u32(p + P_BIRTH), death = (int32_t)fx_u32(p + P_DEATH);
        motion m = { fx_vec(p + P_TURN), fx_vec3(p + P_PLACE), fx_xyz(fx_placed(&e->slower, fx_vec3(p + P_SPEED))), fx_xyz(fx_placed(&e->spin_slower, fx_vec3(p + P_SPIN))) };
        if (fx_dot3(m.spin, m.spin) > 1.0e-8f) {
            m.turn = unit4(_mm_add_ps(m.turn, turned_by(_mm_mul_ps(m.spin, fx_all(0.5f * e->step)), m.turn)));
            fx_put_vec(p + P_TURN, m.turn);
        }
        if (fx_dot3(m.speed, m.speed) > 1.0e-8f) m.place = fx_mad(m.speed, fx_all(e->step), m.place);

        const float t = (float)(e->now - birth) / (float)(death - birth);
        float size = fx_f32(p + P_SIZE) * fx_curve(e->size, t);
        size = size > 0.0f ? size : 0.0f;

        p[P_TOUCHED] = 0;
        const float radius = e->radius * size;
        for (uint32_t k = 0; k < e->planes; k++) {
            const __m128 n = fx_xyz(e->plane[k]);
            const float off = fx_dot3(n, m.place) - _mm_cvtss_f32(FX_ALL(e->plane[k], 3)) - radius;
            if (off > 0.0f) continue;
            p[P_TOUCHED] = 1;
            e->touched++;
            if (e->in[IN_LIES_FLAT]) {
                float q[4];
                _mm_storeu_ps(q, m.turn);
                const __m128 up = _mm_setr_ps(2.0f * (q[0] * q[2] + q[1] * q[3]), 2.0f * (q[1] * q[2] - q[0] * q[3]), 1.0f - 2.0f * (q[0] * q[0] + q[1] * q[1]), 0.0f);
                m.turn = turned_by(turn_between(up, n), m.turn);
                fx_put_vec(p + P_TURN, m.turn);
            }
            if (e->in[IN_ENDS_THERE]) {
                m.place = fx_mad(n, fx_all(-off), m.place);
                fx_put32(p + P_DEATH, (uint32_t)e->now);
                break;
            }
            bounce(e, &m, n, -off, radius);
        }
        fx_put_vec3(p + P_PLACE, m.place);
        fx_put_vec3(p + P_SPEED, m.speed);
        fx_put_vec3(p + P_SPIN, m.spin);
        if (birth > e->now) continue;

        /* can it be seen? */
        const __m128 far = _mm_sub_ps(m.place, e->eye);
        const float seen = fx_clamp01((e->fade_end - fx_root(fx_dot3(far, far))) * e->fade_scale), alpha = fx_clamp01(fx_curve(e->alpha, t)) * seen;
        if (alpha < 1.0f / 255.0f || seen < 1.0f / 255.0f) continue;
        const float reach = e->reach * size;
        const __m128 depth = _mm_sub_ps(fx_mad(e->view[2], FX_ALL(m.place, 2), fx_mad(e->view[1], FX_ALL(m.place, 1), _mm_mul_ps(e->view[0], FX_ALL(m.place, 0)))), e->view[3]);
        if (_mm_movemask_ps(_mm_cmplt_ps(_mm_add_ps(depth, fx_all(reach)), _mm_setzero_ps()))) continue;
        lo = _mm_min_ps(lo, _mm_sub_ps(m.place, fx_all(reach)));
        hi = _mm_max_ps(hi, _mm_add_ps(m.place, fx_all(reach)));

        /* its matrix: the turn's three columns times the size */
        const __m128 q = m.turn, q2 = _mm_add_ps(q, q), qw = _mm_mul_ps(FX_ALL(q, 3), q2);              /* 2wx 2wy 2wz */
        const __m128 same = _mm_mul_ps(q, q2), next = _mm_mul_ps(q, FX_YZX(q2));                       /* 2xx 2yy 2zz; 2xy 2yz 2zx */
        const __m128 diagonal = _mm_sub_ps(_mm_sub_ps(one, FX_YZX(same)), _mm_shuffle_ps(same, same, _MM_SHUFFLE(3, 1, 0, 2)));
        const __m128 turn3 = _mm_shuffle_ps(qw, qw, _MM_SHUFFLE(3, 1, 0, 2));                          /* 2wz 2wx 2wy */
        const __m128 s = fx_all(size);
        const __m128 a = _mm_mul_ps(diagonal, s), b = _mm_mul_ps(_mm_sub_ps(next, turn3), s), c = _mm_mul_ps(_mm_add_ps(next, turn3), s);
        /* a = 00 11 22, b = 01 12 20, c = 10 21 02 (row, column) */
        float d[4], u[4], l[4], at[4];
        _mm_storeu_ps(d, a); _mm_storeu_ps(u, b); _mm_storeu_ps(l, c); _mm_storeu_ps(at, m.place);
        fx_put_vec(to, _mm_setr_ps(d[0], u[0], l[2], at[0]));
        fx_put_vec(to + 16, _mm_setr_ps(l[0], d[1], u[1], at[1]));
        fx_put_vec(to + 32, _mm_setr_ps(u[2], l[1], d[2], at[2]));
        fx_put32(to + 48, 0xFFFFFF00u | (uint32_t)(int32_t)(alpha * 255.0f + 0.5f));
        const __m128 way = _mm_sub_ps(m.place, before);
        if (fx_dot3(way, way) > 2.5e-7f * fx_dot3(far, far) && w->flew < TMOV_PIECES_MAX) {        /* (about half a pixel of 1080 lines) */
            tmov_piece* const f = &w->front.piece[TMOV_PIECES_MAX - ++w->flew];
            _mm_storeu_ps(at, before);
            f->k = (uint32_t)(to - w->drawn) / DRAWN; f->was[0] = at[0]; f->was[1] = at[1]; f->was[2] = at[2];
        }
        to += DRAWN;
    }
done:
    *drawn = (uint32_t)(to - w->drawn) / DRAWN;
    memset(to, 0, 16);
    if (*drawn) {
        fx_put_vec3(w->in + IN_BOX, lo);
        fx_put_vec3(w->in + IN_BOX + 12, hi);
    } else {
        for (uint32_t i = 0; i < 3; i++) { fx_put32(w->in + IN_BOX + 4 * i, 0x7FFFFFFFu); fx_put32(w->in + IN_BOX + 12 + 4 * i, 0xFFFFFFFFu); }
    }
    return count;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The whole job                                                                                                       */
/* ------------------------------------------------------------------------------------------------------------------ */
static work_t* get_work(void)
{
    static FX_TLS work_t* work;
    if (!work) work = (work_t*)_mm_malloc(sizeof *work, 64);
    return work;
}
static int is_known(const uint8_t* in)
{
    const uint32_t count = fx_u32(in + IN_COUNT), born = fx_u32(in + IN_BORN);
    return count <= ROOM && born <= ROOM && count + born <= ROOM && in[IN_PLANE_COUNT] <= PLANES_MAX && !fx_u32(in + IN_MORE) && (!born || fx_birth_known(in));
}
/* w->in is changed in place; the results are in w->pieces and w->drawn. 0 = the mesh is broken: they are not to be used */
static int step_emitter(work_t* w, const parts_t* parts)
{
    uint8_t* const in = w->in;
    const uint32_t old = fx_u32(in + IN_COUNT), born = fx_u32(in + IN_BORN), count = old + born;
    uint32_t drawn;
    prepare(&w->e, in);
    game_random_start(&w->e.random, fx_u32(in + IN_SEED));
    if (old) memcpy(w->pieces, parts->old, old * PIECE);
    if (born && !bear(&w->e, parts, w->pieces + old * PIECE, born)) return 0;
    fx_put32(in + IN_COUNT, step_all(w, count, &drawn));
    fx_put32(in + IN_SENT, count);
    fx_put32(in + IN_DRAWN, drawn);
    fx_put32(in + IN_BORN, 0);
    return 1;
}

/* For the check (fx_check.h): does everything come out the same when the view is a little wider and the planes to jump off are a little
 * nearer, and the other way round? (Else a last digit decides how many random numbers are drawn, and all jumps after that one differ.) */
FX_COLD uint32_t not_clear(work_t* w, const parts_t* parts)
{
    uint8_t kept[SETTINGS];
    uint32_t result[2][3];
    int done = 1;
    memcpy(kept, w->in, SETTINGS);
    for (int k = 0; k < 2; k++) {
        const float by = k ? -0.03f : 0.03f;
        fx_widen_view(w->in, by);
        for (uint32_t i = 0; i < PLANES_MAX; i++) fx_putf(w->in + IN_PLANES + 16 * i + 12, fx_f32(kept + IN_PLANES + 16 * i + 12) + by);
        done &= step_emitter(w, parts);
        result[k][0] = fx_u32(w->in + IN_COUNT);
        result[k][1] = fx_u32(w->in + IN_DRAWN);
        result[k][2] = w->e.touched;
        memcpy(w->in, kept, SETTINGS);
    }
    return !done || memcmp(result[0], result[1], sizeof result[0]) ? FX_CLOSE : 0;
}
static const fx_field s_state_marks[] = { { IN_PLANES - IN_PLACE, 32, FX_FLOAT }, { IN_BOX - IN_PLACE, 24, FX_FLOAT } };
static const fx_field s_piece_marks[] = { { P_TURN, P_BIRTH, FX_FLOAT }, { P_TOUCHED + 1, 3, FX_NOBODY }, { P_WORD + 4, 8, FX_NOBODY } };
static const fx_field s_drawn_marks[] = { { 0, 48, FX_FLOAT }, { 48, 4, FX_NEAR } };

/* Does anybody ask where the pieces were, and is there room to say it? The bytes that go in front of the matrices, and w->front in order. */
static uint32_t in_front(wws_njob* nj, work_t* w, uint32_t cursor, uint32_t end, uint32_t drawn, uint32_t drawn_bytes)
{
    if (!s_tell || !w->flew || fx_is_checked(nj)) return 0;
    const pc_city_host* const h = pc_city_host_table();
    if (!h || h->size < offsetof(pc_city_host, movers) + sizeof h->movers || !h->movers || !*h->movers) return 0;
    const uint32_t bytes = (uint32_t)(w->flew * sizeof(tmov_piece) + sizeof(tmov_pieces));
    uint8_t word[4];
    if (!nj->read(nj, cursor, 4)) return 0;
    memcpy(word, nj->read(nj, cursor, 4), 4);
    const uint32_t at = fx_u32(word);                       /* (others take from it, too: far from the end only) */
    if (at > end || end - at < drawn_bytes + 0x10000u) return 0;
    const fx_place place = fx_columns(w->in + IN_PLACE);
    tmov_pieces* const p = &w->front.head;
    float v[4];
    p->magic = TMOV_PIECES; p->n = w->flew; p->copies = drawn; p->reach = w->e.reach; p->nothing = 0.0f;
    _mm_storeu_ps(v, place.x); memcpy(p->place[0], v, 12);
    _mm_storeu_ps(v, place.y); memcpy(p->place[1], v, 12);
    _mm_storeu_ps(v, place.z); memcpy(p->place[2], v, 12);
    _mm_storeu_ps(v, place.t); memcpy(p->place[3], v, 12);
    for (uint32_t i = 0; i < 3; i++) p->eye[i] = fx_f32(w->in + FX_VIEW_EYE + 4 * i);
    return bytes;
}

static int run_debris(wws_njob* nj, work_t* w)
{
    fx_input input;
    if (!nj->params || nj->params_len < 12 || fx_u32(nj->params) != 1) return fx_decline(nj, FX_PARAMS, 0, nj->params_len);
    const uint32_t state = fx_u32(nj->params + 8);
    if (!fx_open(&input, nj, 0)) return 0;
    uint8_t* const in = w->in;
    if ((state & 15u) || !nj->read(nj, state, SETTINGS - IN_PLACE) || !fx_copy_part(&input, in, 0, SETTINGS)) return fx_decline(nj, FX_ADDRESS, state, input.size);
    if (!is_known(in)) return fx_decline(nj, FX_KIND, fx_u32(in + IN_COUNT), fx_u32(in + IN_MORE));

    uint32_t at = SETTINGS, seam = 0;
    parts_t parts = { NULL, NULL, NULL, NULL };
#define SEE(to, size) do {                                                                                              \
        (to) = fx_see(&input, at, (size), w->seam + seam, sizeof w->seam - seam);                                        \
        if (!(to)) return fx_decline(nj, FX_ADDRESS, at, (size));                                                        \
        if ((to) == w->seam + seam) seam += ((size) + 15u) & ~15u;                                                       \
        at += (size);                                                                                                    \
    } while (0)
    if (fx_u32(in + IN_BORN)) {
        const uint32_t points = fx_u16(in + BIRTH_MESH_POINTS), faces = fx_u16(in + BIRTH_MESH_FACES);
        SEE(parts.at, AT_SIZE);
        if (points) SEE(parts.points, 16u * points);
        if (faces) SEE(parts.faces, (12u * faces + 15u) & ~15u);
    }
    const uint32_t count = fx_u32(in + IN_COUNT), cursor = fx_u32(in + FX_VIEW_POINTS), cursor2 = fx_u32(in + FX_VIEW_RECORDS);
    if (count) SEE(parts.old, count * PIECE);
#undef SEE
    if (!fx_cursor(nj, cursor) || !fx_cursor(nj, cursor2)) return fx_decline(nj, FX_ADDRESS, cursor, cursor2);
    if (__builtin_expect(fx_is_checked(nj), 0)) {
        const uint32_t why = not_clear(w, &parts);
        if (why) return fx_decline(nj, why, state, count);
    }
    if (!step_emitter(w, &parts)) return fx_decline(nj, FX_NUMBER, at, count);

    /* from here on it is done */
    const uint32_t drawn = fx_u32(in + IN_DRAWN), sent = fx_u32(in + IN_SENT), drawn_bytes = (drawn * DRAWN + 15u) & ~15u;
    const uint32_t front = in_front(nj, w, cursor, fx_u32(in + FX_VIEW_POINTS_END), drawn, drawn_bytes);
    const uint32_t front_at = fx_room(nj, cursor, fx_u32(in + FX_VIEW_POINTS_END), front + drawn_bytes), drawn_at = front_at ? front_at + front : 0;
    const uint32_t pieces_at = fx_room(nj, cursor2, fx_u32(in + FX_VIEW_RECORDS_END), sent * PIECE);
    fx_put32(in + IN_DRAWN_AT, drawn_at);
    fx_put32(in + IN_PIECES_AT, pieces_at);
    if (pieces_at) {
        uint8_t* const m = fx_marks(nj, sent * PIECE);
        if (m) FX_MARK_RECORDS(m, sent, PIECE, s_piece_marks);
        fx_put(nj, pieces_at, w->pieces, sent * PIECE, m);
    }
    if (drawn_at) {
        uint8_t* const m = fx_marks(nj, drawn_bytes);
        if (m) {
            FX_MARK_RECORDS(m, drawn, DRAWN, s_drawn_marks);
            memset(m + drawn * DRAWN, FX_NOBODY, drawn_bytes - drawn * DRAWN);
        }
        if (front) fx_put(nj, front_at, (const uint8_t*)&w->front + sizeof w->front - front, front, NULL);
        fx_put(nj, drawn_at, w->drawn, drawn_bytes, m);
    }
    uint8_t* const m = fx_marks(nj, SETTINGS - IN_PLACE);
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
    const int done = run_debris(nj, w);
    fx_floats_off(floats);
    return done;
}
SPU_NJOB(jobmod_c83dc5b0b7ee_e6790, "debris", run, 0x1, WWS_NMOD_ANY_ORDER | WWS_NMOD_MARKED, .rel = 2e-6f, .abs = 0.03f, .reasons = fx_reasons)
