/* anim_mod_follow.c -- a joint takes over how another one is turned, seen from a third (relocmod_0067d380).
 *
 * What it is for. A joint that is not under the one it should follow (a weapon's or a prop's joint, a twist joint) gets
 *     rotation = (joint B as seen from joint A) after (the source joint's rotation in the pose).
 *
 * Arguments: the parameters, four halfwords (the joint that is written, A, the source, B, counted from 0), and two addresses in
 * the job's work memory: at +0 the pose, at +10 the joint matrices.
 *
 * Only two rows of the matrix between A and B are worked out, the third follows from them. Limits: rotations agree with the
 * original's to a few millionths; nothing is kept from frame to frame. If A or B is squeezed flat (a scale of 0) the joint keeps
 * the source's rotation. Declines (return 0, nothing written): an address that is not there. */
#include "native.h"
#include "anim_module.h"
#include "anim_mod_math.h"

enum { WRITTEN = 0, FROM = 2, SOURCE = 4, SEEN = 6, PARAMS = 8, STACK = 0x280 };

int anim_mod_follow(const anim_call* c)
{
    const int host = c->mem->host_order;
    const uint8_t* const p = anim_read(c, anim_arg_address(c, 0), PARAMS);
    const uint8_t* const lists = anim_read(c, anim_arg_address(c, 1), 0x14);
    if (!p || !lists) return 0;
    const uint32_t pose_at = anim_work_u32(c, lists), joints_at = anim_work_u32(c, lists + 0x10) + AM_JOINT;    /* behind the character's */
    const uint8_t* const source = anim_read(c, pose_at + AM_POSE * am_u16(p + SOURCE) + AM_POSE_TURN, 16);
    uint8_t* const written = anim_write(c, pose_at + AM_POSE * am_u16(p + WRITTEN) + AM_POSE_TURN, 16);
    const uint8_t* const from = anim_read(c, joints_at + AM_JOINT * am_u16(p + FROM), AM_JOINT);
    const uint8_t* const seen = anim_read(c, joints_at + AM_JOINT * am_u16(p + SEEN), AM_JOINT);
    if (!source || !written || !from || !seen) return 0;

    const am_place a = am_joint(from, host), b = am_joint(seen, host);
    const am_rows a_wide = am_scaled(&a.r, am_joint_scale(from, host)), b_wide = am_scaled(&b.r, am_joint_scale(seen, host));
    const am_rows into = am_inverse(&a_wide);
    const am_rows between = am_square_up(am_turn(b_wide.x, &into), am_turn(b_wide.y, &into));
    const __m128 was = am_load(source, host), q = am_quat_mul(am_rows_quat(&between), was);
    const float size = _mm_cvtss_f32(am_dot4(q, q)), before = _mm_cvtss_f32(am_dot4(was, was));
    am_store(written, size > 0.5f * before && size < 2.0f * before ? q : was, host);
    return 1;
}
ANIM_MODULE(0x0067D380, "follow", anim_mod_follow)

static int follow_ls(spu_context* ctx) { return am_in_ls(ctx, anim_mod_follow, STACK); }
SPU_NATIVE(relocmod_0067d380, 0x930, follow_ls)
