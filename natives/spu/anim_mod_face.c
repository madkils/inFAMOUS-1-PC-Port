/* anim_mod_face.c -- a chain of joints turns until its first one is turned as the game wants it (relocmod_00673e80).
 *
 * What it is for. A head has to look that way, a hand has to lie flat on that wall. The game says how the joint should be turned in the
 * character's space; the way from how it is turned now is shared out among up to four joints (hand, forearm, upper arm), each a part of it.
 *
 * What it computes.
 *   1. The turn that leads from the first joint's matrix to the wanted one: an axis and an angle, the short way round.
 *   2. For each joint its share of the angle about that same axis (by a flag: the first joint alone, the whole of it); what that means
 *      for the joint's rotation under the joint it hangs on.
 *   3. The pose goes there by a weight: 0 = the animation as it is, 1 = the whole of it.
 * The joints are worked out from the matrices as they are at the start: a share that an upper joint has taken is not counted in below it.
 *
 * Arguments: the parameters; two addresses in the job's work memory (at +0 the pose, at +10 the joint matrices).
 *
 * What is not done any more. For each joint three general inverses and four products of 4 x 4 matrices, of which the positions were
 * thrown away. The turn is the same one in the character's space for all joints but for its angle: it is taken apart once, and a joint
 * costs one inverse and two products of 3 x 3. The sines, the quaternions and the ways into the pose are done for all joints side by side. A weight of 0 costs nothing.
 *
 * Limits: rotations agree with the original's to 0.000002, without FMA to 0.00002. Nothing is kept from frame to
 * frame. A joint that is squeezed flat (a scale of 0), or with something that is not a number, keeps its rotation.
 *
 * Declines (return 0, nothing written): more than four joints, the same joint twice, an address that is not there. */
#include "native.h"
#include "anim_module.h"
#include "anim_mod_math.h"

enum {
    MOST = 4,
    WANTED = 0, WEIGHT = 0x40, JOINTS = 0x44, PARENTS = 0x4C, SHARES = 0x54, COUNT = 0x64, ALONE = 0x68, PARAMS = 0x6C,
    STACK = 0x880
};

int anim_mod_face(const anim_call* c)
{
    const int host = c->mem->host_order;
    const uint8_t* const p = anim_read(c, anim_arg_address(c, 0), PARAMS);
    const uint8_t* const lists = anim_read(c, anim_arg_address(c, 1), 0x14);
    if (!p || !lists) return 0;
    const int count = p[ALONE] ? 1 : (int32_t)am_u32(p + COUNT);
    const float weight = am_f32(p + WEIGHT, 0);
    if (count <= 0 || weight == 0.0f) return 1;
    if (count > MOST) return 0;
    const uint32_t pose_at = anim_work_u32(c, lists), joints_at = anim_work_u32(c, lists + 0x10) + AM_JOINT;    /* behind the character's */
    uint8_t* turn_of[MOST];
    const uint8_t *matrix_of[MOST], *parent_of[MOST];
    for (int i = 0; i < count; i++) {
        const uint32_t joint = am_u16(p + JOINTS + 2 * i);
        turn_of[i] = anim_write(c, pose_at + AM_POSE * joint + AM_POSE_TURN, 16);
        matrix_of[i] = anim_read(c, joints_at + AM_JOINT * joint, AM_JOINT);
        parent_of[i] = anim_read(c, joints_at + AM_JOINT * am_u16(p + PARENTS + 2 * i), AM_JOINT);
        if (!turn_of[i] || !matrix_of[i] || !parent_of[i]) return 0;
        for (int k = 0; k < i; k++) if (turn_of[k] == turn_of[i]) return 0;
    }

    /* 1. */
    const am_place first = am_joint(matrix_of[0], host);
    const am_rows wide = am_scaled(&first.r, am_joint_scale(matrix_of[0], host)), into = am_inverse(&wide);
    const am_rows way = am_square_up(am_turn(am_load_be(p + WANTED), &into), am_turn(am_load_be(p + WANTED + 16), &into));
    __m128 q = am_unit4(am_rows_quat(&way));
    if (_mm_movemask_ps(q) & 8) q = am_neg(q);
    const __m128 along = am_len3(q);
    const __m128 axis = _mm_cvtss_f32(along) > 1e-15f ? _mm_div_ps(q, along) : _mm_setr_ps(1.0f, 0.0f, 0.0f, 0.0f);

    /* 2. A turn about an axis is cos * one + sin * across + (1 - cos) * onto; both of those as the character's space sees them. */
    const am_rows across_own = am_about(axis, _mm_setzero_ps(), _mm_set1_ps(1.0f));     /* = across + onto */
    const am_rows wide_axis = { _mm_mul_ps(AM_ALL(axis, 0), axis), _mm_mul_ps(AM_ALL(axis, 1), axis), _mm_mul_ps(AM_ALL(axis, 2), axis) };
    const am_rows both = am_mul(&across_own, &wide), onto = am_mul(&wide_axis, &wide);
    const am_rows both_at = am_mul(&into, &both), onto_at = am_mul(&into, &onto);

    __m128 cosine;
    __m128 angle = _mm_mul_ps(_mm_set1_ps(2.0f), am_atan2(along, AM_ALL(q, 3)));
    if (!p[ALONE]) angle = _mm_mul_ps(angle, am_load_be(p + SHARES));
    const __m128 sine = am_sincos(angle, &cosine);
    float s[4], k[4];
    _mm_storeu_ps(s, sine);
    _mm_storeu_ps(k, cosine);
    am_rows local[MOST];
    __m128 was[MOST], turned[MOST];
    for (int i = 0; i < MOST; i++) {
        if (i >= count) { local[i] = local[0]; was[i] = was[0]; continue; }
        const __m128 cs = _mm_set1_ps(k[i]), sn = _mm_set1_ps(s[i]), rest = _mm_set1_ps(1.0f - k[i] - s[i]);
        am_rows by = { am_mad(both_at.x, sn, _mm_mul_ps(onto_at.x, rest)), am_mad(both_at.y, sn, _mm_mul_ps(onto_at.y, rest)),
                       am_mad(both_at.z, sn, _mm_mul_ps(onto_at.z, rest)) };
        by.x = _mm_blend_ps(by.x, _mm_add_ps(by.x, cs), 1);
        by.y = _mm_blend_ps(by.y, _mm_add_ps(by.y, cs), 2);
        by.z = _mm_blend_ps(by.z, _mm_add_ps(by.z, cs), 4);
        const am_place m = am_joint(matrix_of[i], host), under = am_joint(parent_of[i], host);
        const am_rows own = am_scaled(&m.r, am_joint_scale(matrix_of[i], host)), above = am_scaled(&under.r, am_joint_scale(parent_of[i], host));
        const am_rows back = am_inverse(&above), there = am_mul(&own, &by);
        local[i] = am_mul(&there, &back);
        was[i] = am_load(turn_of[i], host);
    }

    /* 3. */
    __m128 goal[4];
    am_rows_quat4(&local[0], &local[1], &local[2], &local[3], goal);
    for (int i = 0; i < count; i++) goal[i] = am_unit4(goal[i]);
    for (int i = count; i < MOST; i++) goal[i] = goal[0];
    am_slerp4(was, goal, _mm_set1_ps(weight), turned);
    for (int i = 0; i < count; i++) {
        const float size = _mm_cvtss_f32(am_dot4(turned[i], turned[i]));
        if (size > 0.5f && size < 2.0f) am_store(turn_of[i], turned[i], host);
    }
    return 1;
}
ANIM_MODULE(0x00673E80, "face", anim_mod_face)

static int face_ls(spu_context* ctx) { return am_in_ls(ctx, anim_mod_face, STACK); }
SPU_NATIVE(relocmod_00673e80, 0x1450, face_ls)
