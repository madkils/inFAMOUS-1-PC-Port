/* anim_mod_limb.c -- a leg or an arm reaches for its target (relocmod_00671880).
 *
 * What it is for. The animation says where a hand or a foot should be: there is a target joint in the skeleton that is animated
 * like any other. The game corrects that target (ground under a foot, a ledge under a hand), and this module bends the limb so
 * that its end gets there: upper bone, middle bone (knee, elbow), end (foot, hand) and toe or fingers. Called once per limb and
 * frame by command 6 of the animation job, in the older way as well as in the direct job (anim_module.h).
 *
 * What it computes.
 *   1. Where the end has to be: the target joint, less the way from the end to the toe in the rest pose.
 *   2. How far that is from the upper bone's start. Close to the full length of the limb the knee is stretched more and more
 *      slowly, so that it does not snap straight. If the target is out of reach the two bones are made longer, and thinner by
 *      the root of it.
 *   3. The knee's angle from the three lengths, about the axis it bends on.
 *   4. The turn of the upper bone that brings the end into the direction of the target, and then the turn about that direction
 *      (a number from the animation: where the knee points).
 *   5. The end is turned as the target is; the toe takes the target's own turn off again.
 *   6. All of it by a weight: 0 = the animation as it is, 1 = the whole of it.
 * Written: the rotations of the four joints and the scales of the two bones.
 *
 * What is not done any more. The rest place of the end cancels out of step 1, so its three matrix products are gone. No angle
 * is taken from a cosine only to take its cosine again: the knee, and the turn of step 4, are rows made from the cosine and
 * sine themselves. The second pass from the parent down to the end needs rotations only, the first one needs only a position
 * at its end. 15 matrix products of 4 x 4 became 6 of 3 x 3; four inverses became two; the four quaternions, and the four
 * turns by the weight, are done side by side.
 *
 * Limits. For ordinary skeletons the rotations agree with the original's to about 0.0001 (radians), and the end of the limb
 * lies in the direction of the target to 0.000003 of its distance, a little closer than before. Exceptions. Angles
 * near 0 the original takes from an arc cosine of nearly 1, right to 0.0003 to 0.0008 only: a tenth of a millimetre at the
 * end of a leg, in the turn of step 4 and in the knee of a limb at its full length. If the end was on the far side of the
 * joint from its target, that decides which way round it goes and may grow to 0.02 (seen in made-up poses only). And where a
 * rotation can be written as either of two quaternions with nearly the same right, the sign may be the other one; it is the
 * same rotation. Nothing is kept from frame to frame.
 *
 * With numbers that lead nowhere (a scale of 0, a NaN) the pose stays as the animation made it.
 *
 * Declines (return 0, nothing written): an address that is not there, a joint number of 0 for one of the joints it writes. */
#include "native.h"
#include "anim_module.h"
#include "anim_mod_math.h"

/* the parameters: numbers of joints + 1 (0 = the character itself), and the rest pose */
enum {
    PARENT = 0x00, UPPER = 0x02, MIDDLE = 0x04, END = 0x06, TOE = 0x08, TARGET = 0x0A,
    REST_UPPER = 0x10, REST_MIDDLE = 0x50, REST_TOE = 0x90,         /* matrices, rows for row vectors */
    HINGE = 0x110, REST_BEND = 0x120,
    TWIST = 0x124, WEIGHT = 0x128,                                  /* which loose float: a quadword's number, a lane */
    PARAMS = 0x130,
    STACK = 0x1400
};

AM_FN am_rows rest_rows(const uint8_t* p)
{
    const am_rows r = { am_load_be(p), am_load_be(p + 16), am_load_be(p + 32) };
    return r;
}

/* a loose float; 0 = its address is not there */
AM_FN int loose_float(const anim_call* c, uint32_t floats, const uint8_t* which, int host, float* f)
{
    const uint8_t* const p = anim_read(c, floats + 16 * am_u16(which) + 4 * which[2], 4);
    if (!p) return 0;
    *f = am_f32(p, host);
    return 1;
}

/* close to its full length a limb gives way slowly: from 98 % on, to the full length at 102 % */
AM_FN float soft_reach(float d, float length)
{
    const float soft = 0.98f * length, over = d - soft;
    if (!(over > 0.0f)) return d;
    if (d > 1.02f * length) return length;
    return d - over * over / (0.08f * length);
}

AM_FN int limb(const anim_call* c, const int host)
{
    const uint8_t* const p = anim_read(c, anim_arg_address(c, 0), PARAMS);
    const uint32_t floats = anim_arg_address(c, 3);
    float weight, twist;
    if (!p || !loose_float(c, floats, p + WEIGHT, host, &weight)) return 0;
    if (!(fabsf(weight) >= 0.0001f)) return 1;
    if (!loose_float(c, floats, p + TWIST, host, &twist)) return 0;

    const uint32_t parent = am_u16(p + PARENT), upper = am_u16(p + UPPER), middle = am_u16(p + MIDDLE);
    const uint32_t end = am_u16(p + END), toe = am_u16(p + TOE), target = am_u16(p + TARGET);
    if (!upper || !middle || !end || !toe) return 0;
    uint32_t last = parent, first = parent;
    const uint32_t others[5] = { upper, middle, end, toe, target };
    for (int i = 0; i < 5; i++) {
        if (others[i] > last) last = others[i];
        if (others[i] < first) first = others[i];
    }
    const uint32_t count = last - first + 1;
    uint8_t* const pose = anim_write(c, anim_arg_address(c, 1) + AM_POSE * first - AM_POSE, AM_POSE * count);
    const uint8_t* const joints = anim_read(c, anim_arg_address(c, 2) + AM_JOINT * first, AM_JOINT * count);
    if (!pose || !joints) return 0;
#define POSE(j, what)  (pose + AM_POSE * ((j) - first) + (what))
#define JOINT(j)       (joints + AM_JOINT * ((j) - first))

    const __m128 scale_upper = am_load(POSE(upper, AM_POSE_SCALE), host), scale_middle = am_load(POSE(middle, AM_POSE_SCALE), host);
    const am_place under = am_joint(JOINT(parent), host);
    const __m128 start = am_joint_at(JOINT(upper), host);
    const am_rows rest_toe = rest_rows(p + REST_TOE);

    /* 1. where the end goes: only the first two rows and the position are needed */
    am_place goal;
    {
        const am_place to = am_joint(JOINT(target), host);
        const am_rows aim = am_scaled(&to.r, am_joint_scale(JOINT(target), host));
        const am_rows back = am_inverse(&rest_toe);
        const __m128 scale_end = am_load(POSE(end, AM_POSE_SCALE), host), scale_toe = am_load(POSE(toe, AM_POSE_SCALE), host);
        const __m128 unscale = _mm_div_ps(_mm_set1_ps(1.0f), _mm_blend_ps(scale_toe, _mm_set1_ps(1.0f), 8));
        const am_rows to_aim = { am_turn(_mm_mul_ps(back.x, unscale), &aim), am_turn(_mm_mul_ps(back.y, unscale), &aim),
                                 am_turn(_mm_mul_ps(back.z, unscale), &aim) };
        const __m128 rest_at = am_load_be(p + REST_TOE + 48);
        goal.r.x = _mm_mul_ps(to_aim.x, AM_ALL(scale_end, 0));
        goal.r.y = _mm_mul_ps(to_aim.y, AM_ALL(scale_end, 1));
        const __m128 away = _mm_add_ps(_mm_mul_ps(am_load(POSE(toe, AM_POSE_AT), host), scale_end), rest_at);
        goal.t = _mm_sub_ps(to.t, am_turn(away, &to_aim));
    }

    /* 2. the lengths */
    const __m128 reach = _mm_sub_ps(goal.t, start);
    const __m128 knee_at = am_joint_at(JOINT(middle), host), end_at = am_joint_at(JOINT(end), host);
    const float l1 = _mm_cvtss_f32(am_len3(_mm_sub_ps(knee_at, start))), l2 = _mm_cvtss_f32(am_len3(_mm_sub_ps(end_at, knee_at)));
    const float length = l1 + l2, distance = _mm_cvtss_f32(am_len3(reach));
    __m128 stretch = _mm_set1_ps(1.0f);
    if (distance > length) {
        const float by = distance / (length + AM_TINY), thin = _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(1.0f / by)));
        stretch = _mm_setr_ps(by, thin, thin, 1.0f);
    }
    const float d = soft_reach(distance, length);

    /* 3. the knee: its angle less the one of the rest pose, as cosine and sine */
    __m128 cosines;
    const __m128 sines = am_sincos(_mm_setr_ps(am_f32(p + REST_BEND, 0), twist, 0.0f, 0.0f), &cosines);
    am_rows knee;
    {
        float bend = (d * d - l1 * l1 - l2 * l2) / (2.0f * l1 * l2 + AM_TINY);
        bend = bend > 1.0f ? 1.0f : bend < -1.0f ? -1.0f : bend;
        const __m128 cb = _mm_set1_ps(bend), sb = _mm_sqrt_ps(_mm_sub_ps(_mm_set1_ps(1.0f), _mm_mul_ps(cb, cb)));
        const __m128 cr = AM_ALL(cosines, 0), sr = AM_ALL(sines, 0);
        const am_rows by = am_about(am_load_be(p + HINGE), am_mad(cb, cr, _mm_mul_ps(sb, sr)), am_nmad(cb, sr, _mm_mul_ps(sb, cr)));
        const am_rows rest = rest_rows(p + REST_MIDDLE);
        knee = am_mul(&by, &rest);
    }

    /* 4. where the end is with that knee, and how the upper bone has to turn */
    const am_rows rest_upper = rest_rows(p + REST_UPPER);
    am_rows hip;
    {
        const am_rows u = am_mul(&rest_upper, &under.r), m = am_mul(&knee, &u);
        const __m128 u_at = am_move(_mm_mul_ps(am_load(POSE(upper, AM_POSE_AT), host), am_load(POSE(parent, AM_POSE_SCALE), host)), &under);
        const __m128 m_at = _mm_add_ps(am_turn(_mm_mul_ps(am_load(POSE(middle, AM_POSE_AT), host), scale_upper), &u), u_at);
        const __m128 e_at = _mm_add_ps(am_turn(_mm_mul_ps(am_load(POSE(end, AM_POSE_AT), host), scale_middle), &m), m_at);
        const __m128 now = _mm_sub_ps(e_at, start);

        const am_rows wide = am_scaled(&under.r, am_joint_scale(JOINT(parent), host));
        const am_rows square = am_square_up(wide.x, wide.y);
        const am_rows into = am_flip(square.x, square.y, square.z);         /* from the character's space into the parent's */
        const __m128 now_in = am_turn(now, &into), reach_in = am_turn(reach, &into);

        hip = rest_upper;
        const float now_long = _mm_cvtss_f32(am_len3(now));
        if (now_long >= 0.0001f && distance >= 0.0001f) {
            const __m128 by = _mm_set1_ps(1.0f / (now_long * distance));
            __m128 axis = am_cross(now_in, reach_in);
            const __m128 across = am_len3(axis);
            if (_mm_cvtss_f32(across) * _mm_cvtss_f32(by) > 1e-7f) axis = _mm_div_ps(axis, across);
            else axis = am_unit3(am_cross(now_in, _mm_cvtss_f32(am_abs(now_in)) < 0.7f * now_long ? _mm_setr_ps(1.0f, 0.0f, 0.0f, 0.0f)
                                                                                                 : _mm_setr_ps(0.0f, 1.0f, 0.0f, 0.0f)));
            const am_rows turn = am_about(axis, _mm_mul_ps(am_dot3(now_in, reach_in), by), _mm_mul_ps(across, by));
            hip = am_mul(&hip, &turn);
        }
        const am_rows point = am_about(am_unit3(reach_in), AM_ALL(cosines, 1), AM_ALL(sines, 1));
        hip = am_mul(&hip, &point);
    }

    /* 5. the end as the target is, the toe without it */
    const am_rows u = am_mul(&hip, &under.r), m = am_mul(&knee, &u), out = am_inverse(&m);
    const am_rows foot = am_square_up(am_turn(goal.r.x, &out), am_turn(goal.r.y, &out));
    const am_rows untarget = am_quat_rows(am_quat_back(target ? am_load(POSE(target, AM_POSE_TURN), host) : _mm_setr_ps(0.0f, 0.0f, 0.0f, 1.0f)));
    const am_rows toes = am_mul(&untarget, &rest_toe);

    __m128 turned[4];
    am_rows_quat4(&hip, &knee, &foot, &toes, turned);

    /* 6. by the weight */
    uint8_t* const to[4] = { POSE(upper, AM_POSE_TURN), POSE(middle, AM_POSE_TURN), POSE(end, AM_POSE_TURN), POSE(toe, AM_POSE_TURN) };
    if (fabsf(weight - 1.0f) >= 0.0001f) {
        const __m128 was[4] = { am_load(to[0], host), am_load(to[1], host), am_load(to[2], host), am_load(to[3], host) };
        const __m128 w = _mm_set1_ps(weight);
        am_slerp4(was, turned, w, turned);
        stretch = am_mad(_mm_sub_ps(stretch, _mm_set1_ps(1.0f)), w, _mm_set1_ps(1.0f));
    }
    const __m128 all = _mm_add_ps(_mm_add_ps(_mm_add_ps(turned[0], turned[1]), _mm_add_ps(turned[2], turned[3])), stretch);
    if (!am_is_finite(all)) return 1;
    for (int i = 0; i < 4; i++) am_store(to[i], turned[i], host);
    if (_mm_movemask_ps(_mm_cmpneq_ps(stretch, _mm_set1_ps(1.0f)))) {
        am_store(POSE(upper, AM_POSE_SCALE), _mm_mul_ps(scale_upper, stretch), host);
        am_store(POSE(middle, AM_POSE_SCALE), _mm_mul_ps(scale_middle, stretch), host);
    }
    return 1;
#undef POSE
#undef JOINT
}

int anim_mod_limb(const anim_call* c) { return c->mem->host_order ? limb(c, 1) : limb(c, 0); }
ANIM_MODULE(0x00671880, "limb", anim_mod_limb)

static int limb_ls(spu_context* ctx) { return am_in_ls(ctx, anim_mod_limb, STACK); }
SPU_NATIVE(relocmod_00671880, 0x2298, limb_ls)
