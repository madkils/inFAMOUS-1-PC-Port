/* anim_mod_flinch.c -- a body gives way where it is hit (relocmod_00681e00).
 *
 * What it is for. Somebody is hit by a shot, a blast or a fist. On top of whatever animation runs, up to four joints of a chain (the
 * spine, say) are pushed away from the blow and come back: a quick jerk, 15 % of the time, and then a slow return.
 *
 * What it computes.
 *   1. Only in the frame of the hit: about which axis the blow pushes each joint (as a lever: from the end of the joint's bone to the
 *      point of the hit, across the direction of the blow), and which joint was hit: the last one whose end the point lies beyond, -1 = below them all.
 *   2. The strength now: 0 up to 1 and down to 0 again.
 *   3. For each joint how far it may turn: its own number, less the farther it is from the joint that was hit. The turn it has kept
 *      from the last frame grows by a part of that, up to the whole of it. While the strength grows the kept turn goes there; afterwards it is
 *      a part of it, down to nothing.
 *   4. The joint's rotation in the pose gets that turn.
 * Handed over to the next frame: the joint that was hit, the axes, the turns.
 *
 * Arguments: the parameters; two addresses in the job's work memory (at +0 the pose, at +10 the joint matrices); the state that is
 * written for the next frame; the point and the direction of the hit (three floats each, only read in the frame of the hit).
 *
 * What is not done any more. The original writes the new state into the parameters and copies it from there; here they are only read.
 * Whether a turn has reached its limit is seen from sines and cosines instead of an arc tangent.
 *
 * Limits: turns agree with the original's to 0.000002, without FMA to 0.00002. As in the original the turn grows a step
 * a frame, so it is at its limit 10 to 30 ms sooner at high frame rates.
 * A joint that is squeezed flat (a scale of 0), or with something that is not a number, keeps its rotation.
 *
 * Declines (return 0, nothing written): more than four joints, an address that is not there. */
#include "native.h"
#include "anim_module.h"
#include "anim_mod_math.h"

enum {
    MOST = 4,
    IS_NEW = 0, AGE = 4, JOINTS = 8, LARGEST = 0x10, COUNT = 0x20,              /* AGE 0..1; JOINTS halfwords, LARGEST angles, for each */
    STATE = 0x30, PARAMS = 0xC0,                                                /* the state of the last frame */
    HIT = 0, AXES = 0x10, TURNS = 0x50, STATE_SIZE = 0x90,
    STACK = 0x480
};

AM_FN __m128 three_floats(const uint8_t* p) { return _mm_setr_ps(am_f32(p, 0), am_f32(p + 4, 0), am_f32(p + 8, 0), 0.0f); }

int anim_mod_flinch(const anim_call* c)
{
    const int host = c->mem->host_order;
    const uint8_t* const p = anim_read(c, anim_arg_address(c, 0), PARAMS);
    const uint8_t* const lists = anim_read(c, anim_arg_address(c, 1), 0x14);
    uint8_t* const next = anim_write(c, anim_arg_address(c, 2), STATE_SIZE);
    if (!p || !lists || !next) return 0;
    const int count = (int16_t)am_u16(p + COUNT), is_new = p[IS_NEW] != 0;
    if (count > MOST) return 0;
    const uint32_t pose_at = anim_work_u32(c, lists), joints_at = anim_work_u32(c, lists + 0x10) + AM_JOINT;    /* behind the character's */
    uint8_t* turn_of[MOST];
    const uint8_t* matrix_of[MOST];
    for (int i = 0; i < count; i++) {
        const uint32_t joint = am_u16(p + JOINTS + 2 * i);
        turn_of[i] = anim_write(c, pose_at + AM_POSE * joint + AM_POSE_TURN, 16);
        matrix_of[i] = anim_read(c, joints_at + AM_JOINT * joint, AM_JOINT);
        if (!turn_of[i] || !matrix_of[i]) return 0;
    }

    int hit = (int16_t)am_u16(p + STATE + HIT);
    __m128 axis[MOST], kept[MOST];
    for (int i = 0; i < MOST; i++) {
        axis[i] = am_load_be(p + STATE + AXES + 16 * i);
        kept[i] = am_load_be(p + STATE + TURNS + 16 * i);
    }
    if (is_new) {
        hit = -1;
        if (count > 0) {
            const uint8_t *const a = anim_read(c, anim_arg_address(c, 3), 12), *const b = anim_read(c, anim_arg_address(c, 4), 12);
            if (!a || !b) return 0;
            const __m128 point = three_floats(a), blow = three_floats(b);
            __m128 end = am_joint_at(matrix_of[0], host);
            __m128 bone = _mm_setr_ps(am_f32(matrix_of[0], host), am_f32(matrix_of[0] + 16, host), am_f32(matrix_of[0] + 32, host), 0.0f);
            for (int i = 0; i < count; i++) {
                if (i + 1 < count) {
                    const __m128 to = am_joint_at(matrix_of[i + 1], host);
                    bone = _mm_sub_ps(to, end);
                    end = to;
                }
                const __m128 lever = _mm_sub_ps(point, end), across = am_cross(lever, blow);
                axis[i] = _mm_shuffle_ps(across, across, _MM_SHUFFLE(2, 2, 1, 0));
                if (_mm_cvtss_f32(am_dot3(lever, bone)) > 0.0f) hit = i;
            }
        }
    }

    if (count > 0) {
        const float age = am_f32(p + AGE, 0);
        const int grows = age < 0.15f;
        const float strength = grows ? age * (1.0f / 0.15f) : 1.0f - (age - 0.15f) * (1.0f / 0.85f);
        const __m128 none = _mm_setr_ps(0.0f, 0.0f, 0.0f, 1.0f);

        /* half of what each may turn, and half of what it turns in this frame */
        float half[MOST] = { 0 }, limit_s[4], limit_c[4], step_s[4], step_c[4];
        for (int i = 0; i < count; i++) {
            const int away = i > hit ? i - hit : hit - i;
            half[i] = 0.5f * am_f32(p + LARGEST + 4 * i, 0) / (float)(away + 1);
        }
        __m128 cosine;
        const __m128 limit = _mm_loadu_ps(half);
        _mm_storeu_ps(limit_s, am_sincos(limit, &cosine));
        _mm_storeu_ps(limit_c, cosine);
        _mm_storeu_ps(step_s, am_sincos(_mm_mul_ps(limit, _mm_set1_ps(strength)), &cosine));
        _mm_storeu_ps(step_c, cosine);

        __m128 from[MOST] = { none, none, none, none }, to[MOST] = { none, none, none, none }, now[MOST];
        for (int i = 0; i < count; i++) {
            if (!(_mm_cvtss_f32(am_dot4(kept[i], kept[i])) > 0.25f)) kept[i] = none;
            const am_place m = am_joint(matrix_of[i], host);
            const am_rows wide = am_scaled(&m.r, am_joint_scale(matrix_of[i], host)), into = am_inverse(&wide);
            const __m128 own_axis = am_unit3(am_turn(axis[i], &into));          /* as the joint sees it */
            const __m128 step = am_unit4(_mm_blend_ps(_mm_mul_ps(own_axis, _mm_set1_ps(step_s[i])), _mm_set1_ps(step_c[i]), 8));
            __m128 all = am_quat_mul(step, kept[i]);
            const float along = _mm_cvtss_f32(am_len3(all)), w = _mm_cvtss_f32(AM_ALL(all, 3));
            /* farther than it may: the sine of the difference is above 0. No half angle is larger than half a turn. */
            if (half[i] < 0.0f || (half[i] <= 3.14159274f && along * limit_c[i] > w * limit_s[i])) {
                const __m128 about = along > 1e-15f ? _mm_div_ps(all, _mm_set1_ps(along)) : _mm_setr_ps(1.0f, 0.0f, 0.0f, 0.0f);
                all = _mm_blend_ps(_mm_mul_ps(about, _mm_set1_ps(limit_s[i])), _mm_set1_ps(limit_c[i]), 8);
            }
            to[i] = all;
            if (grows) from[i] = kept[i];
        }
        am_slerp4(from, to, _mm_set1_ps(strength), now);
        for (int i = 0; i < count; i++) {
            const __m128 turned = am_quat_mul(am_load(turn_of[i], host), now[i]);
            if (!am_is_finite(turned)) { kept[i] = none; continue; }
            kept[i] = now[i];
            am_store(turn_of[i], turned, host);
        }
    }

    next[HIT] = (uint8_t)((uint32_t)hit >> 8);
    next[HIT + 1] = (uint8_t)hit;
    for (int i = 0; i < MOST; i++) {
        am_store(next + AXES + 16 * i, axis[i], 0);
        am_store(next + TURNS + 16 * i, kept[i], 0);
    }
    return 1;
}
ANIM_MODULE(0x00681E00, "flinch", anim_mod_flinch)

static int flinch_ls(spu_context* ctx) { return am_in_ls(ctx, anim_mod_flinch, STACK); }
SPU_NATIVE(relocmod_00681e00, 0xE78, flinch_ls)
