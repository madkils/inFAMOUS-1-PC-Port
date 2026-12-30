/* anim_chain.c -- things that hang and swing on a character: hair, straps, cables (relocmod_00678a80).
 *
 * What it does. Command 6 of the animation job calls it once per chain and frame, in the older way as well as in the direct job
 * (anim_module.h). A chain is a row of up to a dozen joints. For each bone the game keeps where its end is and how fast it moves,
 * in the space of the character. A call moves the chain on by one frame, in two or more steps, from the first bone to the last.
 * For one bone and one step:
 *     a spring turns it back into the direction of the bone before it, its own speed is damped, and it falls;
 *     it gets its length back;
 *     its two angles in the space of the joint are held between limits, and so is the angle to the bone before it;
 *     its end is kept on one side of a plane, or outside (or inside) of a ball, that is fixed to some joint;
 *     from where its end is now follows the rotation of its joint, and from that where the next bone hangs.
 * Written: the rotation of every joint, into the pose, and the chain's state for the next frame.
 *
 * What is not done any more. What depends only on the rest pose, the joint matrices and the colliders is worked out once and not in
 * every step. A joint's new rotation is one product of two quaternions; the original made a matrix, multiplied it with the bone's,
 * made it straight again and took the quaternion from that. A bone's length needs only the places of the joints, not their matrices
 * in the chain's space. The angle to the bone before it is compared by its cosine. A plane is moved into the chain's space once, so
 * that a point needs one product and no matrix. What happens at a ball is worked out in the plane of the joint, the ball's middle
 * and the bone, without angles. The last bone's rotation is only needed after the last step.
 *
 * Limits. The original works in the space of the world, where a number like 20000 is only good to 0.002 (a unit is about a
 * centimetre). Here the chain's own origin is taken off first and put back at the end. Measured with 285 calls of the game against
 * the original's result for the same chain near the world's origin: a bone's end is off by 0.0002 as a rule and by 0.012 at most,
 * a rotation by 0.0005 at most. The original itself, at the place where the character stands, is off by 0.02 as a rule and by up to
 * 1.2. That much comes from the colliders: an end that just reaches a ball is put 0.1 away from it and one that just does not stays,
 * and the last bit decides. So a comparison with recorded results shows such differences, and more in the fourth words of the speeds,
 * which mean nothing. Of the 20 calls with more than 0.1 of a difference 18 come within 0.05 of this result, and two within 0.08, if
 * the last bits of the original's input are changed. Nothing drifts: spring and damping pull every difference in again. 300 frames on
 * end, each way with its own state, against the original near the world's origin: this one is off by 0.007 as a rule and by up to 3
 * for the few frames after such a decision, in the last frames no more than in the first; the original, where the character stands,
 * by 0.37 and up to 35.
 *
 * Kept from the original, though it looks odd: a bone that points nearly where it should (the two vectors' product shorter than
 * 0.0001) is turned about any axis at a right angle; the turn after the check against the bone before it goes about the bone
 * itself; a bone whose rest direction is straight back passes from the lower limit of its angle to the upper one there; where the
 * two circles at a ball do not meet, the root is -2 times that of the missing square.
 *
 * Steps. It looks the same at every frame rate, which it does not in the original: set_steps.
 *
 * Declines (return 0, nothing written): an address that is not there, more than 32 bones or 64 steps, a joint number out of
 * range, and numbers that are not finite. */
#include "native.h"
#include "anim_module.h"
#include "anim_mod_math.h"
#include "short_frames.h"

#define USUAL (1.0f / 60.0f)        /* the length of the game's steps, at 30 frames a second */
#define SHORT 9.99999975e-05f       /* a vector shorter than this has no direction */

enum {
    MAX_BONES = 32, MAX_STEPS = 64, MAX_JOINTS = 0x1000,
    CHAIN = 0x80, BONE = 0x80, COLLIDER = 0x1C, POINTERS = 0x14,
    HIT_NONE = 0, HIT_PLANE, HIT_BALL,
    WANT_PLACE = 0, WANT_ROTATION, WANT_NEXT,
    STACK = 0xB00
};

/* A single number is in all four lanes of an __m128. */
typedef struct {
    int    kind;                    /* HIT_... */
    int    flag;                    /* 0: keeps things in front of the plane, out of the ball; 1: behind it, inside */
    __m128 normal, on, back;        /* plane: how far a point is behind it = normal . (point - on); back: by 1, in the chain's space */
    __m128 along;                   /* some direction in the plane */
    __m128 ball;                    /* ball: its middle and its radius */
} collider;

typedef struct {
    am_rows  rest, unrest;          /* rest rotation under the joint before it, and back */
    __m128   turn;                  /* the same as a quaternion */
    __m128   aim, aim_length;       /* the bone's direction under the joint before it */
    __m128   length;                /* how long it is kept */
    __m128   own_length, angles;    /* the bone in its joint's space, and its two angles: about z, out of the x-y plane */
    __m128   low, high;             /* how far these may go */
    __m128   joint_at, scale[3];    /* its joint in the pose; the scale by column, for the next bone */
    collider hit;
} bone;

typedef struct {
    int    steps, bones;
    __m128 dt, fall, keep, drag, pull;
    __m128 lead, loose;             /* set_steps */
    int    along;                   /* what the chain is placed under moves within a frame like its first joint */
    float  most, most_cosine;       /* the largest angle between two bones */
} chain;

/* What a bone hangs on: the end of the bone before it. */
typedef struct {
    am_place under;                 /* the matrix its joint is placed under */
    __m128   at, speed;
    __m128   way, way_length;       /* the bone before it, from its joint to its end */
    __m128   rotation;              /* the new rotation of that bone's joint */
} link;

/* ---- small things ---------------------------------------------------------------------------------------------------- */
/* a x b; the fourth lane is z again. It goes along into the fourth word of the speeds, as in the original. */
AM_FN __m128 cross(__m128 a, __m128 b)
{
    const __m128 c = am_nmad(AM_YZX(a), b, _mm_mul_ps(a, AM_YZX(b)));
    return _mm_shuffle_ps(c, c, _MM_SHUFFLE(0, 0, 2, 1));
}
AM_FN __m128 all(float f) { return _mm_set1_ps(f); }
AM_FN float  first(__m128 v) { return _mm_cvtss_f32(v); }
AM_FN float  dot(__m128 a, __m128 b) { return first(am_dot3(a, b)); }
AM_FN float  root(float f) { return first(_mm_sqrt_ss(_mm_set_ss(f))); }
AM_FN __m128 xyz(__m128 v) { return _mm_blend_ps(v, _mm_setzero_ps(), 8); }
AM_FN __m128 pick(__m128 m, __m128 a, __m128 b) { return _mm_blendv_ps(b, a, m); }
/* 1 / v, and 0 for 0: a scale of 0 does not spread over the chain */
AM_FN __m128 one_by(__m128 v) { return _mm_and_ps(_mm_div_ps(all(1.0f), v), _mm_cmpneq_ps(v, _mm_setzero_ps())); }

/* Any direction at a right angle to v. */
static __attribute__((noinline, cold)) __m128 any_normal(__m128 v)
{
    float f[4], a[4];
    _mm_storeu_ps(f, v);
    _mm_storeu_ps(a, am_abs(v));
    const int with_z = a[0] > a[1] ? !(a[1] > a[2]) : !(a[0] > a[2]);
    const __m128 other = !with_z       ? _mm_setr_ps(f[1], -f[0], 0.0f, 0.0f)
                       : a[0] > a[1]   ? _mm_setr_ps(f[2], 0.0f, -f[0], 0.0f)
                                       : _mm_setr_ps(0.0f, f[2], -f[1], 0.0f);
    return am_unit3(am_cross(v, other));
}

/* The two angles of a direction: about z, and out of the x-y plane. + 0: straight back is half a turn, never minus that. */
AM_FN __m128 two_angles(__m128 v)
{
    const __m128 q = _mm_mul_ps(v, v), across = _mm_sqrt_ps(_mm_add_ps(q, AM_ALL(q, 1)));
    return am_atan2(_mm_add_ps(AM_YZX(v), _mm_setzero_ps()), _mm_unpacklo_ps(v, across));
}

/* The rotation of a bone's joint so that the bone, `aim` at rest, points along v: the short way round, after the rest rotation. */
AM_FN __m128 pointing(const bone* b, __m128 v)
{
    const __m128 side = am_cross(b->aim, v), on = am_dot3(b->aim, v);
    const __m128 lengths = _mm_sqrt_ps(_mm_unpacklo_ps(am_dot3(v, v), am_dot3(side, side)));
    const __m128 length = AM_ALL(lengths, 0), turned = AM_ALL(lengths, 1), both = _mm_mul_ps(length, b->aim_length);
    if (__builtin_expect(first(_mm_min_ss(length, b->aim_length)) < SHORT, 0)) return b->turn;
    __m128 arc = _mm_blend_ps(side, _mm_add_ps(both, on), 8);
    if (first(turned) <= SHORT) {
        const __m128 n = any_normal(b->aim);
        arc = first(on) >= 0.0f ? _mm_blend_ps(_mm_mul_ps(n, turned), _mm_add_ps(both, on), 8)
                                : _mm_blend_ps(_mm_mul_ps(n, _mm_sub_ps(both, on)), turned, 8);
    }
    return am_unit4(am_quat_mul(arc, b->turn));
}

/* ---- colliders ------------------------------------------------------------------------------------------------------- */
/* The line from a on, along `way`, leaves the ball around `middle` after this part of the way; *met = 0: it does not meet it. */
static float leaves_ball(__m128 a, __m128 way, __m128 middle, float r, int* met)
{
    const __m128 from = _mm_sub_ps(a, middle);
    const float w2 = dot(way, way), b = dot(way, from), q = b * b - w2 * (dot(from, from) - r * r);
    *met = q >= 0.0f && w2 >= SHORT;
    return ((q > 0.0f ? root(q) : 0.0f) - b) / (w2 + AM_TINY);
}

/* If the way from the joint to the bone's end goes through the plane, the end is put a millimetre off the plane, at the same
 * distance from the joint. */
AM_FN __m128 at_plane(const collider* h, __m128 joint, __m128 end)
{
    const float a = dot(h->normal, _mm_sub_ps(joint, h->on)), b = dot(h->normal, _mm_sub_ps(end, h->on));
    const int below = a < 0.0f;
    if (__builtin_expect(below == (b < 0.0f) || h->flag != below || fabsf(a - b) < SHORT, 1)) return end;

    const float off = below ? -0.001f : 0.001f;
    const __m128 reach = _mm_sub_ps(joint, end);
    const float r = root(dot(reach, reach));
    const __m128 p = am_mad(h->back, all(off - a), joint), way = _mm_sub_ps(am_mad(h->back, all(off - b), end), p);
    int met;
    const float part = leaves_ball(p, way, joint, r, &met);
    if (met) return am_mad(all(part), way, p);
    /* straight against the plane */
    return am_mad(all(leaves_ball(p, h->along, joint, r, &met)), h->along, p);
}

/* If the bone goes into the ball (or out of one that holds it), its end is moved around the joint, in the plane of the joint, the
 * ball's middle and the end, to where the bone touches the ball, or to where its end lies on it. */
static __attribute__((noinline)) __m128 on_ball(const collider* h, __m128 joint, __m128 end, int inside)
{
    const __m128 middle = _mm_sub_ps(h->ball, joint), reach = _mm_sub_ps(end, joint);
    const float r = first(AM_ALL(h->ball, 3)), far2 = dot(middle, middle), far = root(far2), length2 = dot(reach, reach), length = root(length2);
    /* in that plane: y to the middle, x to the side the bone is on */
    const __m128 y = am_unit3(middle);
    __m128 x = am_nmad(y, am_dot3(reach, y), reach);
    if (dot(x, x) <= 1e-12f * length2) x = am_cross(_mm_blend_ps(am_neg(_mm_shuffle_ps(y, y, _MM_SHUFFLE(3, 2, 0, 1))), _mm_shuffle_ps(y, _mm_setzero_ps(), _MM_SHUFFLE(0, 0, 1, 1)), 13), y);
    x = am_unit3(x);
    const float tangent2 = far2 - r * r, side = dot(reach, x), ahead = dot(reach, y);

    float to_x, to_y;
    if (inside || tangent2 > length2) {
        /* the end on the ball: where two circles meet */
        const float r1 = r + (inside ? -0.1f : 0.1f), r2 = r1 * r1, half = (length2 - r2 - far2) / (2.0f * far + AM_TINY);
        const float u2 = r2 - half * half, u = u2 < 0.0f ? -2.0f * root(-u2) : root(u2);
        const float v2 = r2 - u * u, v = v2 < 0.0f ? -2.0f * root(-v2) : root(v2);
        to_x = side * u > 0.0f ? u : -u;
        to_y = far - v;
    } else {
        /* the bone along the tangent */
        const float by = length / (far + AM_TINY);
        to_x = ahead < length ? r * by : -r * by;
        to_y = (tangent2 > 0.0f ? root(tangent2) : 0.0f) * by;
    }
    return _mm_blend_ps(am_mad(x, all(to_x), am_mad(y, all(to_y), joint)), end, 8);
}
AM_FN __m128 at_ball(const collider* h, __m128 joint, __m128 end)
{
    const __m128 way = _mm_sub_ps(end, joint), from = _mm_sub_ps(joint, h->ball);
    const float r = first(AM_ALL(h->ball, 3)), w2 = dot(way, way), c = dot(from, from) - r * r;
    float in = 0.0f, out = 1.0f;                            /* where the bone goes into the ball and out of it, as parts of it */
    if (w2 >= SHORT) {
        const float b = dot(way, from), q = b * b - w2 * c;
        if (!(q >= 0.0f)) return end;
        const float s = root(q), t0 = (-s - b) / w2, t1 = (s - b) / w2;
        in = t0 < 0.0f ? 0.0f : t0 > 1.0f ? 1.0f : t0;
        out = t1 < 0.0f ? 0.0f : t1 > 1.0f ? 1.0f : t1;
        if (in == out) return end;
    } else if (!(c < 0.0f)) return end;
    if (h->flag && in == 0.0f && out == 1.0f) return end;   /* all of it is in the ball that holds it */
    const int inside = in < 1e-5f;
    return h->flag == inside ? on_ball(h, joint, end, inside) : end;
}

/* ---- once per call --------------------------------------------------------------------------------------------------- */
/* A joint's matrix in the chain's space, with its scale. */
AM_FN am_place in_chain(const am_place* space, const uint8_t* joint, int host)
{
    const am_place j = am_joint(joint, host);
    const __m128 s = am_joint_scale(joint, host);
    const am_place r = { { _mm_mul_ps(am_turn(j.r.x, &space->r), AM_ALL(s, 0)), _mm_mul_ps(am_turn(j.r.y, &space->r), AM_ALL(s, 1)),
                           _mm_mul_ps(am_turn(j.r.z, &space->r), AM_ALL(s, 2)) }, am_move(j.t, space) };
    return r;
}

static void place_collider(collider* h, const am_place* space, const uint8_t* shape, const uint8_t* joint, int host)
{
    const uint32_t kind = am_u32(shape + 0x10);
    const __m128 s = am_load_be(shape);
    const am_place j = in_chain(space, joint, host);
    h->kind = kind == 0 ? HIT_PLANE : kind == 1 ? HIT_BALL : HIT_NONE;
    h->flag = shape[0x18];
    if (kind == 0) {
        const __m128 a = am_cross(j.r.y, j.r.z), b = am_cross(j.r.z, j.r.x), c = am_cross(j.r.x, j.r.y);
        const am_rows crossed = { a, b, c };
        h->normal = _mm_mul_ps(am_turn(s, &crossed), one_by(am_dot3(j.r.x, a)));
        h->back = am_turn(s, &j.r);
        /* the plane goes through the point that is its distance off the joint */
        h->on = am_mad(h->back, _mm_mul_ps(AM_ALL(s, 3), one_by(am_dot3(s, s))), j.t);
        float n[4];
        _mm_storeu_ps(n, s);
        const __m128 across = fabsf(n[2]) < SHORT ? _mm_setr_ps(-n[1], n[0], 0.0f, 0.0f)
                            : fabsf(n[1]) < SHORT ? _mm_setr_ps(-n[2], 0.0f, n[0], 0.0f) : _mm_setr_ps(0.0f, -n[2], n[1], 0.0f);
        h->along = am_turn(across, &j.r);
    } else if (kind == 1) {
        const __m128 most = _mm_max_ps(_mm_max_ps(am_dot3(j.r.x, j.r.x), am_dot3(j.r.y, j.r.y)), am_dot3(j.r.z, j.r.z));
        h->ball = _mm_blend_ps(am_move(s, &j), _mm_mul_ps(s, _mm_sqrt_ps(most)), 8);
    }
}

/* ---- one bone, one step in time -------------------------------------------------------------------------------------- */
/* at, speed: the bone's end and its velocity after the last step. in: the bone before this one. Everything the step gives goes to
 * *out, which is also what the next bone hangs on; `wanted` tells how much of it anyone will look at. */
AM_FN void bone_step(const chain* c, const bone* b, const link* in, __m128 at, __m128 speed, int wanted, link* out)
{
    const __m128 joint = in->at;

    /* The spring turns the bone back into the direction of the one before it. */
    const __m128 d0 = _mm_sub_ps(at, joint), side = cross(d0, in->way);
    const __m128 lengths = _mm_sqrt_ps(_mm_unpacklo_ps(am_dot3(d0, d0), am_dot3(side, side))), turned = AM_ALL(lengths, 1);
    __m128 v = am_mad(speed, c->keep, am_nmad(in->speed, c->drag, c->fall));
    if (__builtin_expect(first(_mm_min_ss(lengths, in->way_length)) >= SHORT, 1)) {
        const int straight = first(turned) <= 1e-8f;
        const __m128 axis = straight ? any_normal(d0) : _mm_div_ps(side, turned);
        const __m128 bend = am_atan2(turned, am_dot3(d0, in->way));
        v = am_mad(_mm_mul_ps(bend, c->pull), cross(axis, d0), v);
    }

    /* The bone keeps its length. */
    const __m128 d1 = am_mad(c->dt, am_mad(c->lead, am_nmad(speed, c->keep, v), v), d0), l1 = am_dot3(d1, d1);
    const __m128 dir = first(l1) > 1e-30f ? xyz(_mm_div_ps(d1, _mm_sqrt_ps(l1))) : _mm_setr_ps(1.0f, 0.0f, 0.0f, 0.0f);
    const __m128 p1 = _mm_add_ps(joint, am_mad(c->loose, am_nmad(b->length, dir, d1), _mm_mul_ps(b->length, dir)));

    /* Its two angles in the bone's own space stay between the limits. */
    const am_rows back = am_inverse(&in->under.r);
    const __m128 hangs = am_move(b->joint_at, &in->under);
    const __m128 off = _mm_sub_ps(two_angles(am_turn(am_turn(_mm_sub_ps(p1, hangs), &back), &b->unrest)), b->angles);
    __m128 co;
    const __m128 si = am_sincos(_mm_add_ps(pick(_mm_cmpgt_ps(b->low, off), b->low, _mm_min_ps(off, b->high)), b->angles), &co);
    const __m128 cs = _mm_unpacklo_ps(co, si), flat = _mm_mul_ps(cs, AM_ALL(co, 1));
    const __m128 own = _mm_mul_ps(_mm_shuffle_ps(flat, cs, _MM_SHUFFLE(3, 3, 1, 0)), b->own_length);
    __m128 p = _mm_add_ps(am_turn(am_turn(own, &b->rest), &in->under.r), hangs), d = _mm_sub_ps(p, joint);

    /* It bends no further than the chain allows. */
    __m128 length = am_len3(d);
    const float with = dot(d, in->way);
    if (__builtin_expect(with < c->most_cosine * first(_mm_mul_ss(length, in->way_length)) || c->most < 0.0f, 0)) {
        const int none = first(_mm_min_ss(length, in->way_length)) < SHORT;
        const __m128 a = none ? _mm_setzero_ps() : am_atan2(am_len3(am_cross(d, in->way)), all(with)), over = _mm_sub_ps(a, all(c->most));
        if (first(over) > 0.0f) {
            const __m128 s = am_sincos(over, &co);
            const am_rows r = am_about(dir, co, s);
            d = am_turn(d, &r);
            length = am_len3(d);
            p = _mm_add_ps(joint, d);
        }
    }

    /* Along the bone it moves like its joint. */
    out->speed = am_mad(dir, am_dot3(_mm_sub_ps(in->speed, v), dir), v);
    out->way = d;
    out->way_length = length;
    if (b->hit.kind == HIT_PLANE) p = at_plane(&b->hit, joint, p);
    else if (b->hit.kind == HIT_BALL) p = at_ball(&b->hit, joint, p);
    out->at = p;
    if (wanted == WANT_PLACE) return;

    /* The joint's new rotation, and the matrix the next bone hangs under. */
    out->rotation = pointing(b, am_turn(_mm_sub_ps(p, hangs), &back));
    if (wanted == WANT_ROTATION) return;
    const am_rows r = am_quat_rows(out->rotation);
    out->under.r.x = am_turn(_mm_mul_ps(r.x, b->scale[0]), &in->under.r);
    out->under.r.y = am_turn(_mm_mul_ps(r.y, b->scale[1]), &in->under.r);
    out->under.r.z = am_turn(_mm_mul_ps(r.z, b->scale[2]), &in->under.r);
    out->under.t = hangs;
}

/* All steps. end = where the chain's first joint is after the last one; it moves there evenly. */
static __attribute__((noinline)) void swing(const chain* c, const bone* b, const link* start, __m128 end, __m128* at, __m128* speed, __m128* rotation)
{
    for (int step = 0; step < c->steps; step++) {
        const int last_step = step + 1 == c->steps;
        link links[2];
        links[0] = *start;
        const __m128 to_go = _mm_mul_ps(_mm_mul_ps(start->speed, c->dt), all((float)(step + 1 - c->steps)));
        links[0].at = _mm_add_ps(end, to_go);
        if (c->along) links[0].under.t = _mm_add_ps(start->under.t, to_go);
        for (int i = 0; i < c->bones; i++) {
            link* const out = &links[(i & 1) ^ 1];
            const int wanted = i + 1 < c->bones ? WANT_NEXT : last_step ? WANT_ROTATION : WANT_PLACE;
            bone_step(c, &b[i], &links[i & 1], at[i], speed[i], wanted, out);
            at[i] = out->at;
            speed[i] = out->speed;
            if (last_step) rotation[i] = am_usual_sign(out->rotation);
        }
    }
}

/* ---- the length of a step ------------------------------------------------------------------------------------------- */
/* k to the power of x, 0 < x <= 1, by square roots: k^(1/2), k^(1/4), ... for the binary digits of x */
static double part_of_a_step(double k, double x)
{
    double r = 1.0;
    if (x >= 1.0) return k;
    for (int i = 0; i < 20 && x > 0.0; i++) {
        k = _mm_cvtsd_f64(_mm_sqrt_pd(_mm_set1_pd(k)));
        x *= 2.0;
        if (x >= 1.0) { r *= k; x -= 1.0; }
    }
    return r;
}

static int s_even = 1;
__attribute__((constructor)) static void read_switches(void) { s_even = short_frames_word("chains"); }

/* The game makes two steps of every frame, however short it is. At its 30 frames a second they are 1/60 s long, and with that its springs and
 * dampings were chosen. Three things in a step depend on how long it is, and at 300 frames a second a bone's end was 11 cm from where it is
 * at 30, as a mean while the character runs, and one chain stood out sideways instead of hanging:
 *   - `damping` times the step's length goes off a speed: 17 a second is as good as 20 in steps of 1/60 s, and 17.2 in steps of 1/600 s
 *   - in the first of the two steps the first joint is half way, but what the chain is placed under is where it will be at the end: that
 *     pushes the chain forward, the more the longer the frame. Here it is half way too, at every rate. (So this is not quite the
 *     original's picture at 30 either: with somebody running at 6 m/s, hair and straps lie some 5 cm further back.)
 *   - a bone is pulled back to its length in every step. Where a character's scale puts the next joint not quite at the bone's end (one chain
 *     of those looked at, by 5 cm), that also turns it, by the same angle in a short step as in a long one
 * So a step shorter than 1/60 s is made to be that part of one of 1/60 s: n of them bring speed and place to where the one step has them, as
 * long as nothing else changes. With K what the long step keeps of a speed, x the part, and f what a step adds:
 *     keep  = K^x                       pull, fall and drag: times (1 - keep) / (1 - K), so that the speed they lead to is the same
 *     place += dt * (v + lead * f)      the long step moves with the speed it ends with, the short ones would lag behind that
 *     length: only x of the way back to it (loose = 1 - x)
 * And no step needs to be shorter than 1/60 s: a frame of 1/60 s or less is one step, half the work.
 * PS3_PC_FRAME_TIME without the word `chains`, and recorded or replayed jobs: the game's way. */
static void set_steps(chain* c, const uint8_t* h, float time, int even)
{
    const double usual = (double)USUAL;
    if (even && time > 0.0f) {
        int enough = 1;                                     /* a frame a little longer than its 1/60 s is still one step */
        while (enough < c->steps && (double)time > ((double)enough + 0.1) * usual) enough++;
        c->steps = enough;
    }
    const float dt = time / (float)c->steps;
    const __m128 spring = am_load_be(h + 0x60), least = all(-1.0f), fall = am_load_be(h + 0x40);
    c->dt = all(dt);
    c->pull = _mm_mul_ps(c->dt, AM_ALL(spring, 1));
    c->drag = _mm_max_ps(_mm_mul_ps(c->dt, am_neg(AM_ALL(spring, 3))), least);
    c->keep = _mm_add_ps(_mm_add_ps(_mm_max_ps(_mm_mul_ps(c->dt, am_neg(AM_ALL(spring, 2))), least), all(1.0f)), c->drag);
    c->fall = _mm_mul_ps(fall, c->dt);
    c->lead = c->loose = _mm_setzero_ps();
    c->along = even;

    const double x = (double)dt / usual;
    if (!even || !(x > 0.0 && x < 1.0)) return;
    c->loose = all((float)(1.0 - x));
    const double damping = first(AM_ALL(spring, 2)), drag = first(AM_ALL(spring, 3)), whole = 1.0 - usual * (damping + drag);
    /* (nearly everything of a speed gone in one step, or none of it: there the game's way is as good) */
    if (!(damping >= 0.0 && drag >= 0.0 && whole > 0.05 && whole < 0.999)) return;
    const double keep = part_of_a_step(whole, x), share = usual * (1.0 - keep) / (1.0 - whole);
    const __m128 by = all((float)share);
    c->pull = _mm_mul_ps(by, AM_ALL(spring, 1));
    c->drag = am_neg(_mm_mul_ps(by, AM_ALL(spring, 3)));
    c->keep = all((float)keep);
    c->fall = _mm_mul_ps(fall, by);
    c->lead = all((float)((1.0 - whole * (1.0 - keep) / (x * keep * (1.0 - whole))) / (1.0 - keep)));
}

/* ---- the call -------------------------------------------------------------------------------------------------------- */
/* Arguments: { chain, bones, colliders?, [colliders,] state before, state after, pointers }.
 * chain:    +00 matrix from the space of the joint matrices into the chain's, +40 gravity and wind, +50 the bone if there is only
 *           one, +60 { number of steps, spring, damping, damping relative to the bone before it }, +70 { largest angle between two
 *           bones, length of the frame, number of bones }
 * a bone:   +00 rest rotation, +40 its direction, +50 and +60 smallest and largest angles { -, out of the plane, about z, - },
 *           +70 its joint, +74 the joint above it, +78 its collider or -1, +7C: the scale of the joint above does not count
 * collider: { normal, distance } or { middle, radius }, +10 kind, +14 joint, +18 side
 * pointers: +00 the pose, +10 the joint matrices, one in front of the first joint for the character itself
 * state:    the place of the first joint; then for each bone the place of its end, and its speed */
AM_FN int chain_call(const anim_call* call, const int host)
{
    const uint32_t k = anim_arg(call, 2) ? 1 : 0;           /* are there colliders? */
    if ((anim_arg(call, 0) | anim_arg(call, 1) | anim_arg(call, 3) | anim_arg(call, 4) | anim_arg(call, 5) | (k ? anim_arg(call, 6) : 0)) & 3u) return 0;
    const uint8_t* const h = anim_read(call, anim_arg_address(call, 0), CHAIN);
    const uint8_t* const pointers = anim_read(call, anim_arg_address(call, 5 + k), POINTERS);
    if (!h || !pointers) return 0;
    chain c;
    c.steps = (int)am_u32(h + 0x60);
    c.bones = (int)am_u32(h + 0x78);
    if (c.steps < 1 || c.steps > MAX_STEPS || c.bones < 1 || c.bones > MAX_BONES) return 0;
    const uint32_t n = (uint32_t)c.bones, state_size = 16 + 32 * n;
    const uint32_t pose = anim_work_u32(call, pointers), joints = anim_work_u32(call, pointers + 0x10) + AM_JOINT;
    const uint32_t hits = k ? anim_arg_address(call, 3) : 0;
    const uint8_t* const shapes = anim_read(call, anim_arg_address(call, 1), BONE * n);
    const uint8_t* const before = anim_read(call, anim_arg_address(call, 3 + k), state_size);
    if (!shapes || !before) return 0;

    const __m128 to = am_load_be(h + 0x30), here = xyz(to);
    const am_place space = { { am_load_be(h), am_load_be(h + 0x10), am_load_be(h + 0x20) }, _mm_sub_ps(to, here) };
    bone b[MAX_BONES];
    __m128 at[MAX_BONES], speed[MAX_BONES], rotation[MAX_BONES], joint_at[MAX_BONES];
    const uint8_t* matrix[MAX_BONES];
    uint8_t* turn[MAX_BONES];
    link start;

    for (uint32_t i = 0; i < n; i++) {
        const uint8_t* const s = shapes + BONE * i;
        const uint32_t joint = am_u32(s + 0x70), above = am_u32(s + 0x74), hit = am_u32(s + 0x78);
        if (joint + 1 > MAX_JOINTS || above + 1 > MAX_JOINTS) return 0;                 /* -1 = the character itself */
        uint8_t* const own = anim_write(call, pose + AM_POSE * joint, AM_POSE);
        matrix[i] = anim_read(call, joints + AM_JOINT * joint, AM_JOINT);
        if (!own || !matrix[i]) return 0;
        turn[i] = own + AM_POSE_TURN;
        joint_at[i] = am_joint_at(matrix[i], host);

        bone* const o = &b[i];
        o->rest.x = am_load_be(s);
        o->rest.y = am_load_be(s + 0x10);
        o->rest.z = am_load_be(s + 0x20);
        o->unrest = am_inverse(&o->rest);
        const __m128 axis = am_load_be(s + 0x40), low = am_load_be(s + 0x50), high = am_load_be(s + 0x60);
        o->aim = am_turn(axis, &o->rest);
        o->aim_length = am_len3(o->aim);
        o->own_length = am_len3(axis);
        o->angles = two_angles(axis);
        o->low = _mm_shuffle_ps(low, low, _MM_SHUFFLE(1, 2, 1, 2));
        o->high = _mm_shuffle_ps(high, high, _MM_SHUFFLE(1, 2, 1, 2));
        o->joint_at = am_load(own + AM_POSE_AT, host);

        __m128 unscale = all(1.0f);
        if (s[0x7C]) {
            const uint8_t* const p = anim_read(call, pose + AM_POSE * above, AM_POSE);
            if (!p) return 0;
            unscale = one_by(am_load(p + AM_POSE_SCALE, host));
        }
        const __m128 scale = am_load(own + AM_POSE_SCALE, host);
        unscale = xyz(unscale);
        o->scale[0] = _mm_mul_ps(unscale, AM_ALL(scale, 0));
        o->scale[1] = _mm_mul_ps(unscale, AM_ALL(scale, 1));
        o->scale[2] = _mm_mul_ps(unscale, AM_ALL(scale, 2));

        o->hit.kind = HIT_NONE;
        if (hit != 0xFFFFFFFFu) {
            const uint8_t* const shape = k && hit < 0x10000u ? anim_read(call, hits + COLLIDER * hit, COLLIDER) : 0;
            const uint32_t on = shape ? am_u32(shape + 0x14) : 0;
            const uint8_t* const its = shape && on + 1 <= MAX_JOINTS ? anim_read(call, joints + AM_JOINT * on, AM_JOINT) : 0;
            if (!its) return 0;
            place_collider(&o->hit, &space, shape, its, host);
        }
        if (i == 0) {
            const uint8_t* const p = anim_read(call, joints + AM_JOINT * above, AM_JOINT);
            if (!p) return 0;
            start.under = in_chain(&space, p, host);
        }
    }
    /* how long each bone is now: from its joint to the next one, in its joint's space; the last one goes on like the one before it */
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t next = i + 1 < n ? i + 1 : i;
        __m128 way = am_load_be(h + 0x50);
        if (n > 1) {
            const am_place j = am_joint(matrix[i], host);
            const am_rows into = am_inverse(&j.r);
            way = _mm_mul_ps(am_turn(_mm_sub_ps(joint_at[next], joint_at[next - 1]), &into), one_by(am_joint_scale(matrix[i], host)));
        }
        b[i].length = am_len3(way);
    }
    for (uint32_t i = 0; i < n; i += 4) {
        am_rows straight[4];
        __m128 q[4];
        for (uint32_t j = 0; j < 4; j++) straight[j] = i + j < n ? am_square_up(b[i + j].rest.x, b[i + j].rest.y) : straight[0];
        am_rows_quat4(&straight[0], &straight[1], &straight[2], &straight[3], q);
        for (uint32_t j = 0; j < 4 && i + j < n; j++) b[i + j].turn = q[j];
    }

    const float time = am_f32(h + 0x74, 0);
    set_steps(&c, h, time, s_even && !g_spu_jobrec_mode);
    c.most = am_f32(h + 0x70, 0);
    __m128 most_cosine;
    am_sincos(all(c.most), &most_cosine);
    c.most_cosine = c.most < 3.14159265f ? first(most_cosine) : -2.0f;

    const __m128 end = am_move(joint_at[0], &space);
    start.speed = _mm_mul_ps(_mm_sub_ps(end, _mm_sub_ps(am_load_be(before), here)), one_by(all(time)));
    start.way = am_turn(b[0].aim, &start.under.r);
    start.way_length = am_len3(start.way);
    for (uint32_t i = 0; i < n; i++) {
        at[i] = _mm_sub_ps(am_load_be(before + 16 + 32 * i), here);
        speed[i] = am_load_be(before + 32 + 32 * i);
    }
    swing(&c, b, &start, end, at, speed, rotation);

    __m128 sum = _mm_setzero_ps();                          /* a NaN or something infinite stays in it */
    for (uint32_t i = 0; i < n; i++) sum = _mm_add_ps(sum, _mm_add_ps(_mm_add_ps(am_abs(at[i]), am_abs(speed[i])), am_abs(rotation[i])));
    uint8_t* const after = am_is_finite(sum) ? anim_write(call, anim_arg_address(call, 4 + k), state_size) : 0;
    if (!after) return 0;
    am_store(after, _mm_add_ps(end, here), 0);
    for (uint32_t i = 0; i < n; i++) {
        /* 1 behind a place: the matrices may have any number in their fourth lanes, and it gets into at[] */
        am_store(after + 16 + 32 * i, _mm_blend_ps(_mm_add_ps(at[i], here), all(1.0f), 8), 0);
        am_store(after + 32 + 32 * i, speed[i], 0);
        am_store(turn[i], rotation[i], host);
    }
    return 1;
}

static int anim_chain(const anim_call* c) { return c->mem->host_order ? chain_call(c, 1) : chain_call(c, 0); }
ANIM_MODULE(0x00678A80, "hanging chain", anim_chain)

static int chain_ls(spu_context* ctx) { return am_in_ls(ctx, anim_chain, STACK); }
SPU_NATIVE(relocmod_00678a80, 0x4048, chain_ls)
