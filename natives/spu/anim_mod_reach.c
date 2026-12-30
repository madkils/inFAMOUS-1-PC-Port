/* anim_mod_reach.c -- two bones from a rest pose until their end points at a target (relocmod_00670100).
 *
 * What it is for. The simple brother of anim_mod_limb.c: an arm or a leg whose end has to get to a joint that is animated on its own (hands on
 * a wheel or a gun). The upper bone starts from a rest rotation the game gives, not from the animation; there is no
 * weight, no stretching, and the end itself is not turned.
 *
 * What it computes.
 *   1. The middle joint's angle from the three lengths, about the axis it bends on.
 *   2. Where the end is with that, and the upper bone at rest; the turn that brings it into the direction of the target.
 *   3. The turn about that direction by a number from the animation: where the elbow or knee points.
 * Written: the rotations of the two bones' joints.
 *
 * Arguments: the parameters, the pose, the joint matrices, the loose floats.
 *
 * What is not done any more. No angle is taken from a cosine only to take its cosine again. Seven products and two inverses of 4 x 4 matrices
 * became two products and two inverses of 3 x 3.
 *
 * Limits: rotations agree with the original's to 0.0001: angles near 0 the original takes from an arc cosine of nearly 1. Nothing is
 * kept from frame to frame. With numbers that lead nowhere (a scale of 0, a NaN) the pose stays as the animation made it.
 *
 * Declines (return 0, nothing written): an address that is not there, a joint number of 0 for one of the two it writes. */
#include "native.h"
#include "anim_module.h"
#include "anim_mod_math.h"

/* numbers of joints + 1 (0 = the character itself) */
enum {
    PARENT = 0, UPPER = 2, MIDDLE = 4, END = 6, TARGET = 8,
    REST = 0x10 /* a matrix, rows for row vectors */, HINGE = 0x50, TWIST = 0x60 /* which loose float: a quadword's number, a lane */, PARAMS = 0x64,
    STACK = 0x780
};

/* a turn from `a` to `b` where the two are parallel: about the axis that is farthest from them */
AM_FN __m128 any_axis(__m128 a)
{
    float f[4];
    _mm_storeu_ps(f, am_abs(a));
    const __m128 other = f[0] > f[1] ? (f[1] > f[2] ? _mm_setr_ps(0.0f, 0.0f, 1.0f, 0.0f) : _mm_setr_ps(0.0f, -1.0f, 0.0f, 0.0f))
                                     : (f[0] > f[2] ? _mm_setr_ps(0.0f, 0.0f, 1.0f, 0.0f) : _mm_setr_ps(1.0f, 0.0f, 0.0f, 0.0f));
    return am_unit3(am_cross(a, am_cross(a, other)));
}

int anim_mod_reach(const anim_call* c)
{
    const int host = c->mem->host_order;
    const uint8_t* const p = anim_read(c, anim_arg_address(c, 0), PARAMS);
    if (!p) return 0;
    const uint32_t pose = anim_arg_address(c, 1), joints = anim_arg_address(c, 2), upper = am_u16(p + UPPER), middle = am_u16(p + MIDDLE);
    if (!upper || !middle) return 0;
    const uint8_t* const parent_m = anim_read(c, joints + AM_JOINT * am_u16(p + PARENT), AM_JOINT);
    const uint8_t* const upper_m = anim_read(c, joints + AM_JOINT * upper, AM_JOINT);
    const uint8_t* const middle_m = anim_read(c, joints + AM_JOINT * middle, AM_JOINT);
    const uint8_t* const end_m = anim_read(c, joints + AM_JOINT * am_u16(p + END), AM_JOINT);
    const uint8_t* const target_m = anim_read(c, joints + AM_JOINT * am_u16(p + TARGET), AM_JOINT);
    uint8_t* const upper_p = anim_write(c, pose + AM_POSE * (upper - 1), AM_POSE);
    uint8_t* const middle_p = anim_write(c, pose + AM_POSE * (middle - 1), AM_POSE);
    const uint8_t* const twist_p = anim_read(c, anim_arg_address(c, 3) + 16 * am_u16(p + TWIST) + 4 * p[TWIST + 2], 4);
    if (!parent_m || !upper_m || !middle_m || !end_m || !target_m || !upper_p || !middle_p || !twist_p) return 0;

    const am_place parent = am_joint(parent_m, host), knee = am_joint(middle_m, host);
    const am_rows parent_wide = am_scaled(&parent.r, am_joint_scale(parent_m, host)), into = am_inverse(&parent_wide);
    const __m128 start = _mm_add_ps(am_turn(_mm_add_ps(am_load(upper_p + AM_POSE_AT, host), am_load_be(p + REST + 48)), &parent_wide), parent.t);
    const __m128 to = _mm_sub_ps(am_joint_at(target_m, host), start), end_at = am_joint_at(end_m, host);

    /* 1. */
    const float l1 = _mm_cvtss_f32(am_len3(_mm_sub_ps(knee.t, am_joint_at(upper_m, host))));
    const float l2 = _mm_cvtss_f32(am_len3(_mm_sub_ps(end_at, knee.t))), distance = _mm_cvtss_f32(am_len3(to));
    float bend = (distance * distance - l1 * l1 - l2 * l2) / (2.0f * l1 * l2 + AM_TINY);
    bend = bend > 1.0f ? 1.0f : bend > -1.0f ? bend : -1.0f;
    const __m128 cb = _mm_set1_ps(bend), sb = _mm_sqrt_ps(_mm_sub_ps(_mm_set1_ps(1.0f), _mm_mul_ps(cb, cb)));
    const am_rows hinge = am_about(am_load_be(p + HINGE), cb, sb);

    /* 2. */
    const am_rows rest = { am_load_be(p + REST), am_load_be(p + REST + 16), am_load_be(p + REST + 32) };
    const am_rows knee_wide = am_scaled(&knee.r, am_joint_scale(middle_m, host)), knee_into = am_inverse(&knee_wide);
    const __m128 lower = am_turn(_mm_sub_ps(end_at, knee.t), &knee_into);
    const __m128 bent = _mm_mul_ps(_mm_add_ps(am_turn(lower, &hinge), am_load(middle_p + AM_POSE_AT, host)), am_load(upper_p + AM_POSE_SCALE, host));
    const __m128 now = am_turn(am_turn(bent, &rest), &parent_wide);
    const float now_long = _mm_cvtss_f32(am_len3(now));
    am_rows hip = rest;
    if (now_long >= 0.0001f && distance >= 0.0001f) {
        const __m128 by = _mm_set1_ps(1.0f / (now_long * distance)), across = am_cross(now, to), far = am_len3(across);
        const __m128 axis = _mm_cvtss_f32(far) > 1e-8f ? across : any_axis(now);
        const am_rows turn = am_about(am_unit3(am_turn(axis, &into)), _mm_mul_ps(am_dot3(now, to), by), _mm_mul_ps(far, by));
        hip = am_mul(&hip, &turn);
    }

    /* 3. */
    __m128 cosine;
    const __m128 sine = am_sincos(_mm_set1_ps(am_f32(twist_p, host)), &cosine);
    const am_rows twist = am_about(am_unit3(am_turn(to, &into)), cosine, sine);
    hip = am_mul(&hip, &twist);

    __m128 q[4];
    am_rows_quat4(&hip, &hinge, &hinge, &hinge, q);
    const float a = _mm_cvtss_f32(am_dot4(q[0], q[0])), b = _mm_cvtss_f32(am_dot4(q[1], q[1]));
    if (a > 0.5f && a < 2.0f && b > 0.5f && b < 2.0f) {
        am_store(upper_p + AM_POSE_TURN, q[0], host);
        am_store(middle_p + AM_POSE_TURN, q[1], host);
    }
    return 1;
}
ANIM_MODULE(0x00670100, "reach", anim_mod_reach)

static int reach_ls(spu_context* ctx) { return am_in_ls(ctx, anim_mod_reach, STACK); }
SPU_NATIVE(relocmod_00670100, 0x14D8, reach_ls)
