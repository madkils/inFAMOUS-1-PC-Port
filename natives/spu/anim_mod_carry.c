/* anim_mod_carry.c -- joints are carried over from where the animation has them to where the game wants them (relocmod_00682f00).
 *
 * What it is for. A hand that has to arrive at a hold, a body part that has to end up exactly there: the game gives a joint, a
 * correction, and two times. Between them the correction grows from nothing to the whole, afterwards it stays. The first time
 * may also be the later one: then the correction fades out until it. Up to 16 of them, worked off in their order, because a later one
 * may hang on a joint an earlier one has moved.
 *
 * What it computes, for each whose time has come (t = the part of it that is used now):
 *     position + t * (position through the matrix SHIFT), which is a difference: target place minus place now;
 *     its rotation goes the same part of the way: to a given rotation (odd kinds), or by a rotation that depends on where the
 *     joint is (even kinds: a quaternion for each of x, y and z and a constant one, added up);
 *     the joint matrix is written, and what follows from it for the pose, as seen from the parent.
 *
 * Arguments: the time now (whole number, 1440 a second), the list, the pose, the joint matrices.
 *
 * What is not done any more. The way back from the parent and from the joint's own rotation were two general inverses of 4 x 4
 * matrices, and the turn went through three matrix products: now one 3 x 3 inverse and one product of quaternions.
 *
 * Limits: positions agree with the original's to 0.001 at 1000 units from the origin, rotations to 0.0001. Nothing is kept from frame to
 * frame. If the parent is squeezed flat (a scale of 0), or anything is not a number, the joint stays as it is.
 *
 * Declines (return 0, nothing written): more than MOST entries, an address that is not there. */
#include "native.h"
#include "anim_module.h"
#include "anim_mod_math.h"

enum {
    LIST = 0x10, ENTRY = 0x90, MOST = 16,
    KIND = 3, JOINT = 4, PARENT = 6, FROM = 8, UNTIL = 12, SHIFT = 0x10, TURN = 0x50,   /* PARENT -1 = the character itself */
    STACK = 0x700
};

/* how much of the correction holds now: 0 .. 1 */
AM_FN float part_now(const uint8_t* e, int32_t now)
{
    const int32_t from = (int32_t)am_u32(e + FROM), until = (int32_t)am_u32(e + UNTIL);
    const float gone = (float)(int32_t)((uint32_t)now - (uint32_t)from), whole = (float)(int32_t)((uint32_t)until - (uint32_t)from);
    if (whole == 0.0f) return gone > 0.0f ? 1.0f : 0.0f;
    const float t = gone / whole;
    return t > 1.0f ? 1.0f : t > 0.0f ? t : 0.0f;
}
/* the part t of a rotation */
AM_FN __m128 part_of_turn(__m128 q, __m128 t)
{
    const __m128 none = _mm_setr_ps(0.0f, 0.0f, 0.0f, 1.0f), p = am_lerp(none, q, t), d = am_dot4(p, p);
    return _mm_blendv_ps(none, _mm_div_ps(p, _mm_sqrt_ps(d)), _mm_cmpgt_ps(d, _mm_set1_ps(1e-30f)));
}

AM_FN int carry(const anim_call* c, const int host)
{
    const uint8_t* const clock = anim_read(c, anim_arg_address(c, 0), 4);
    const uint32_t list = anim_arg_address(c, 1), pose = anim_arg_address(c, 2), joints = anim_arg_address(c, 3) + AM_JOINT;
    const uint8_t* const head = anim_read(c, list, 4);
    if (!clock || !head) return 0;
    const int32_t count = (int32_t)am_u32(head), now = (int32_t)am_u32(clock);
    if (count <= 0) return 1;
    if (count > MOST) return 0;
    const uint8_t* const entries = anim_read(c, list + LIST, (uint32_t)count * ENTRY);
    if (!entries) return 0;

    struct { const uint8_t *e, *parent; uint8_t *joint, *pose; float t; } work[MOST];
    int n = 0;
    for (int32_t i = 0; i < count; i++) {
        const uint8_t* const e = entries + ENTRY * i;
        const float t = part_now(e, now);
        if (!(t > 0.0f)) continue;
        const int32_t joint = (int16_t)am_u16(e + JOINT), parent = (int16_t)am_u16(e + PARENT);
        work[n].e = e;
        work[n].t = t;
        work[n].parent = anim_read(c, joints + (uint32_t)(AM_JOINT * parent), AM_JOINT);
        work[n].joint = anim_write(c, joints + (uint32_t)(AM_JOINT * joint), AM_JOINT);
        work[n].pose = anim_write(c, pose + (uint32_t)(AM_POSE * joint), AM_POSE);
        if (!work[n].parent || !work[n].joint || !work[n].pose) return 0;
        n++;
    }

    for (int i = 0; i < n; i++) {
        const uint8_t* const e = work[i].e;
        const __m128 t = _mm_set1_ps(work[i].t);
        am_place at = am_joint(work[i].joint, host);
        const am_place under = am_joint(work[i].parent, host);
        const __m128 was = at.t;
        const am_place shift = { { am_load_be(e + SHIFT), am_load_be(e + SHIFT + 16), am_load_be(e + SHIFT + 32) }, am_load_be(e + SHIFT + 48) };
        const am_place turn = { { am_load_be(e + TURN), am_load_be(e + TURN + 16), am_load_be(e + TURN + 32) }, am_load_be(e + TURN + 48) };
        __m128 q;
        if (e[KIND] & 1) {
            const am_rows own = am_square_up(at.r.x, at.r.y);
            q = am_quat_mul(part_of_turn(am_rows_quat(&turn.r), t), am_quat_back(part_of_turn(am_rows_quat(&own), t)));
        } else {
            q = part_of_turn(am_move(was, &turn), t);
        }
        const am_rows by = am_quat_rows(q), wide = am_scaled(&under.r, am_joint_scale(work[i].parent, host)), into = am_inverse(&wide);
        at.r = am_mul(&at.r, &by);
        at.t = am_mad(am_move(was, &shift), t, was);

        const __m128 one = _mm_set1_ps(1.0f), place = am_turn(_mm_sub_ps(at.t, under.t), &into);
        const am_rows local = am_square_up(am_turn(at.r.x, &into), am_turn(at.r.y, &into));
        const __m128 rotation = am_rows_quat(&local);
        const float size = _mm_cvtss_f32(am_dot4(rotation, rotation));
        if (!(size > 0.5f && size < 2.0f) || !am_is_finite(_mm_blend_ps(place, one, 8)) || !am_is_finite(_mm_blend_ps(at.t, one, 8))) continue;

        const __m128 zero = _mm_setzero_ps();
        __m128 x = _mm_blend_ps(at.r.x, zero, 8), y = _mm_blend_ps(at.r.y, zero, 8), z = _mm_blend_ps(at.r.z, zero, 8), p = _mm_blend_ps(at.t, one, 8);
        _MM_TRANSPOSE4_PS(x, y, z, p);
        am_store(work[i].joint, x, host);
        am_store(work[i].joint + 16, y, host);
        am_store(work[i].joint + 32, z, host);
        am_store(work[i].pose + AM_POSE_TURN, rotation, host);
        am_store(work[i].pose + AM_POSE_AT, _mm_blend_ps(place, one, 8), host);
    }
    return 1;
}

int anim_mod_carry(const anim_call* c) { return c->mem->host_order ? carry(c, 1) : carry(c, 0); }
ANIM_MODULE(0x00682F00, "carry", anim_mod_carry)

static int carry_ls(spu_context* ctx) { return am_in_ls(ctx, anim_mod_carry, STACK); }
SPU_NATIVE(relocmod_00682f00, 0x11D0, carry_ls)
