/* anim_mod_between.c -- a joint is turned to somewhere between two others (relocmod_00680c80).
 *
 * What it is for. A joint that has to share the turn of its neighbours (a twist joint in an arm, a strap between two bones) gets a
 * rotation between two: each is a source joint's rotation in the pose, taken over from the joint the source hangs on to the one the
 * written joint hangs on. The same as anim_mod_follow.c, twice, and then a part of the way from the one to the other.
 *
 * Arguments: the parameters; two addresses in the job's work memory (at +0 the pose, at +10 the joint matrices); a factor, a float in
 * the argument itself. Parameters: the joint that is written, the one it hangs on, then twice a source and what that hangs on
 * (halfwords, counted from 0), and a second factor. The part of the way is the product of the two factors.
 *
 * What is not done any more: a general inverse of a 4 x 4 matrix and the products' positions, which nobody read.
 *
 * Limits: rotations agree with the original's to 0.000002, without FMA to 0.00002. Nothing is kept from frame to frame. If a joint is squeezed flat (a scale of 0) or something is not a number
 * the pose stays as it is. Declines (return 0, nothing written): an address that is not there. */
#include "native.h"
#include "anim_module.h"
#include "anim_mod_math.h"

enum { WRITTEN = 0, UNDER = 2, SOURCE = 4 /* then what it hangs on; two of them */, PART = 12, PARAMS = 16, STACK = 0x480 };

int anim_mod_between(const anim_call* c)
{
    const int host = c->mem->host_order;
    const uint8_t* const p = anim_read(c, anim_arg_address(c, 0), PARAMS);
    const uint8_t* const lists = anim_read(c, anim_arg_address(c, 1), 0x14);
    if (!p || !lists) return 0;
    const uint32_t pose_at = anim_work_u32(c, lists), joints_at = anim_work_u32(c, lists + 0x10) + AM_JOINT;    /* behind the character's */
    uint8_t* const written = anim_write(c, pose_at + AM_POSE * am_u16(p + WRITTEN) + AM_POSE_TURN, 16);
    const uint8_t* const under = anim_read(c, joints_at + AM_JOINT * am_u16(p + UNDER), AM_JOINT);
    if (!written || !under) return 0;

    const am_place own = am_joint(under, host);
    const am_rows own_wide = am_scaled(&own.r, am_joint_scale(under, host)), into = am_inverse(&own_wide);
    am_rows seen[2];
    __m128 was[2], q[4];
    for (int i = 0; i < 2; i++) {
        const uint8_t* const source = anim_read(c, pose_at + AM_POSE * am_u16(p + SOURCE + 4 * i) + AM_POSE_TURN, 16);
        const uint8_t* const hangs_on = anim_read(c, joints_at + AM_JOINT * am_u16(p + SOURCE + 4 * i + 2), AM_JOINT);
        if (!source || !hangs_on) return 0;
        const am_place m = am_joint(hangs_on, host);
        const am_rows wide = am_scaled(&m.r, am_joint_scale(hangs_on, host));
        seen[i] = am_square_up(am_turn(wide.x, &into), am_turn(wide.y, &into));
        was[i] = am_load(source, host);
    }
    am_rows_quat4(&seen[0], &seen[1], &seen[1], &seen[1], q);
    const __m128 part = _mm_set1_ps(am_f32(c->args + 4, 0) * am_f32(p + PART, 0));
    const __m128 turn = am_slerp(am_quat_mul(q[0], was[0]), am_quat_mul(q[1], was[1]), part);
    const float size = _mm_cvtss_f32(am_dot4(turn, turn));
    if (size > 0.5f && size < 2.0f) am_store(written, turn, host);
    return 1;
}
ANIM_MODULE(0x00680C80, "between", anim_mod_between)

static int between_ls(spu_context* ctx) { return am_in_ls(ctx, anim_mod_between, STACK); }
SPU_NATIVE(relocmod_00680c80, 0xEA0, between_ls)
