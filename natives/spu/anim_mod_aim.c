/* anim_mod_aim.c -- a chain of joints turns towards a point: a head and a neck look at someone, an arm aims (relocmod_00675580).
 *
 * What it is for. The game names a point, and up to a handful of joints from the body outwards, each with a share of the turn and
 * with limits for its three angles. Every frame each of them turns some way from the animation towards the point.
 *
 * What it computes, for one joint after the other:
 *   1. The direction it points in now and the direction of the target, both in its parent's space; the turn from one to the
 *      other that keeps "up" up.
 *   2. The joint's rotation with that turn, seen from its rest rotation, as three angles (first about x, then y, then z).
 *   3. The limits, divided by the joint's share. At a limit the side is kept for a while (18 seconds of the game's clock): what
 *      stands behind a character does not make the head jump from one shoulder to the other. One joint of the chain, the main
 *      one, has instead an ellipse for y, and takes x from z: the head tilts as it turns.
 *   4. The angles move from where they were in the frame before, at a speed that grows and slows down, all three arriving together.
 *   5. The share of that rotation goes into the pose, and the next joint starts from there.
 * The result, for the game: the angles of each joint, the speed, and which side is kept until when.
 *
 * Arguments: the parameters, the result, and two addresses in the job's work memory: at +0 the pose, at +10 the joint matrices.
 *
 * What is not done any more. The way to the new angle is worked out once, for the angle that has the farthest to go: it is the one
 * the other two wait for; the original does it for all three. The frame of the old direction is turned back by swapping
 * rows and columns, not by an inverse. The matrix after the last joint is not made. If the whole is switched off (a weight of 0)
 * the pose is not touched.
 *
 * Limits. Angles in the result agree with the original's to about 0.0001, and to 0.01 for the main joint's y at the very tip of its
 * ellipse, where the last bit of z decides it; the pose to 0.0003. The angles go into the next frame, but as a starting point that
 * is pulled to the target, so nothing adds up. Which side is kept, and until when, is the same but for a target exactly at a limit.
 * If a direction cannot be worked out (a scale of 0, a NaN) the joint stays as the animation has it, and its angles as they were.
 *
 * Declines (return 0, nothing written): an address that is not there, more than MOST joints. */
#include "native.h"
#include "anim_module.h"
#include "anim_mod_math.h"

enum {
    /* a joint of the chain */
    POINTS = 0x00, UP = 0x10, REST = 0x20,          /* direction in its own space; up in its parent's; rest rotation */
    LIMIT_X = 0x30, LIMIT_Y = 0x38, LIMIT_Z = 0x40, /* smallest and largest angle, for a share of 1 */
    SHARE = 0x48, JOINT = 0x4C, PARENT = 0x4E, WIDE = 0x50,     /* WIDE: the parent's scale is in the joint's matrix */
    LINK = 0x60, MOST = 4,
    /* behind them */
    WAS = 0x180,                                    /* the result of the frame before: angles, speed */
    KEPT_UNTIL = 0x1C0, KEPT_SIDE = 0x1C4,
    TARGET = 0x1D0, TILT = 0x1E0, NOD = 0x1E4, SPEED = 0x1F0, WEIGHT = 0x1F4, FRAME = 0x1F8, NOW = 0x1FC,
    COUNT = 0x200, MAIN = 0x204, ONLY_MAIN = 0x206,
    PARAMS = 0x210,
    /* the result */
    NEW_UNTIL = 0x40, NEW_SIDE = 0x44, RESULT = 0x48,
    KEEP_FOR = 1080, SIDE_NONE = 0, SIDE_LOW = 1, SIDE_HIGH = 2,
    STACK = 0x700
};

typedef struct { float low, high; } range;

AM_FN range limits(const uint8_t* p, float by)
{
    const range r = { am_f32(p, 0) * by, am_f32(p + 4, 0) * by };
    return r;
}
/* the nearest angle inside; the range may go across half a turn */
AM_FN float inside(range r, float a)
{
    const float middle = 0.5f * (r.low + r.high), half = 0.5f * (r.high - r.low);
    float d = am_half_turn(a - middle);
    d = d > half ? half : d < -half ? -half : d;
    return am_half_turn(middle + d);
}
/* where in the range: 0 at the low end, 1 at the high one */
AM_FN float part_of(range r, float a)
{
    const float width = r.high - r.low;
    return width < 0.0001f ? (a > r.low ? 1.0f : 0.0f) : (a - r.low) / width;
}

typedef struct { uint32_t side; int32_t until; } kept_side;

/* the nearest angle inside, but at a limit the side of before stays for a while. 1 = *kept is new */
AM_FN int inside_kept(range r, float* a, kept_side* kept, int32_t now)
{
    const float part = part_of(r, *a);
    *a = inside(r, *a);
    if (part > 0.0f && part < 1.0f) return 0;
    const uint32_t side = part > 0.5f ? SIDE_HIGH : SIDE_LOW;
    if (side == kept->side) return 1;
    if (kept->until > now) {
        if (kept->side != SIDE_NONE) { *a = side == SIDE_HIGH ? r.low : r.high; return 1; }
    } else {
        kept->until = (int32_t)((uint32_t)now + KEEP_FOR);
    }
    kept->side = side;
    return 1;
}

/* How much of a way is left after a frame. It is gone at `speed`, and the last bit of it, what takes 0.4 seconds, ever slower */
AM_FN float way_left(float way, float speed, float frame)
{
    if (speed < 0.0001f) return way;
    const float slow = 0.2f * speed, by = 2.5f * 0.5f * speed;
    if (way > slow) {
        const float until = (way - slow) / speed;
        if (frame <= until) return way - speed * frame;
        frame -= until;
        way = slow;
    }
    const float t = _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(way / by))) - frame;
    return t > 0.0f ? by * t * t : 0.0f;
}

AM_FN __m128 unit_or(__m128 v, __m128 other)
{
    const __m128 d = am_dot3(v, v);
    return _mm_blendv_ps(other, _mm_div_ps(v, _mm_sqrt_ps(d)), _mm_cmpgt_ps(d, _mm_set1_ps(1e-30f)));
}
/* x along v, y across it and `up` */
AM_FN am_rows facing(__m128 v, __m128 up)
{
    am_rows r;
    r.x = unit_or(v, _mm_setr_ps(1.0f, 0.0f, 0.0f, 0.0f));
    r.y = unit_or(am_cross(up, r.x), _mm_setr_ps(0.0f, 1.0f, 0.0f, 0.0f));
    r.z = unit_or(am_cross(r.x, r.y), _mm_setr_ps(0.0f, 0.0f, 1.0f, 0.0f));
    return r;
}

AM_FN int aim(const anim_call* c, const int host)
{
    const uint8_t* const p = anim_read(c, anim_arg_address(c, 0), PARAMS);
    uint8_t* const result = anim_write(c, anim_arg_address(c, 1), RESULT);
    const uint8_t* const lists = anim_read(c, anim_arg_address(c, 2), 0x14);
    if (!p || !result || !lists) return 0;
    const uint32_t count = am_u32(p + COUNT), main_one = am_u16(p + MAIN);
    if (count > MOST) return 0;

    uint32_t joints = 0;
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t a = am_u16(p + LINK * i + JOINT), b = am_u16(p + LINK * i + PARENT);
        if (a + 1 > joints) joints = a + 1;
        if (b + 1 > joints) joints = b + 1;
    }
    uint8_t* const pose = joints ? anim_write(c, anim_work_u32(c, lists), AM_POSE * joints) : 0;
    const uint8_t* const places = joints ? anim_read(c, anim_work_u32(c, lists + 0x10) + AM_JOINT, AM_JOINT * joints) : 0;
    if (joints && (!pose || !places)) return 0;

    const float frame = am_f32(p + FRAME, 0), weight = am_f32(p + WEIGHT, 0), full_speed = am_f32(p + SPEED, 0);
    const int32_t now = (int32_t)am_u32(p + NOW);
    const int moves = fabsf(weight) >= 0.0001f;
    float speed = am_f32(p + WAS + 12, 0);
    if (fabsf(speed - full_speed) >= 0.0001f) {                 /* full speed after a quarter of a second */
        const float more = 4.0f * full_speed * frame;
        if (full_speed > speed) speed = speed + more < full_speed ? speed + more : full_speed;
        else speed = speed - more > full_speed ? speed - more : full_speed;
    }
    kept_side kept_now = { SIDE_NONE, INT32_MIN };
    const kept_side kept_was = { p[KEPT_SIDE], (int32_t)am_u32(p + KEPT_UNTIL) };

    am_place at = { { { 0 } } }, under = at;                    /* the joint, and what it hangs on */
    const __m128 target = am_load_be(p + TARGET);
    float angles[MOST][4];
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t* const e = p + LINK * i;
        uint8_t* const joint = pose + AM_POSE * am_u16(e + JOINT);
        const __m128 turn = am_load(joint + AM_POSE_TURN, host), parent_scale = am_load(pose + AM_POSE * am_u16(e + PARENT) + AM_POSE_SCALE, host);
        if (i == 0) {
            at = am_joint(places + AM_JOINT * am_u16(e + JOINT), host);
            under = am_joint(places + AM_JOINT * am_u16(e + PARENT), host);
        } else {
            under = at;
            am_rows own = am_quat_rows(turn);
            if (e[WIDE]) own = am_scaled(&own, parent_scale);
            at.r = am_mul(&own, &under.r);
            at.t = am_move(_mm_mul_ps(am_load(joint + AM_POSE_AT, host), parent_scale), &under);
        }
        float* const a = angles[i];
        memset(a, 0, 16);
        const float share = am_f32(e + SHARE, 0);
        if (fabsf(share) < 0.0001f) continue;

        const __m128 rest = am_load_be(e + REST), back = am_quat_back(rest);
        const uint8_t* const was = p + WAS + 16 * i;
        if (!p[ONLY_MAIN] || i == main_one) {
            /* 1. */
            const am_rows wide = am_scaled(&under.r, parent_scale), into = am_inverse(&wide);
            const __m128 up = am_load_be(e + UP);
            const __m128 points = am_turn(_mm_mul_ps(am_load_be(e + POINTS), am_load(joint + AM_POSE_SCALE, host)), &at.r);
            const am_rows is = facing(am_turn(points, &into), up), to = facing(am_turn(_mm_sub_ps(target, at.t), &into), up);
            const am_rows is_back = am_flip(is.x, is.y, is.z), by = am_mul(&is_back, &to);
            /* 2. */
            _mm_storeu_ps(a, am_quat_angles(am_quat_mul(back, am_quat_mul(am_rows_quat(&by), turn))));
            /* 3. the axis that is nearest to up is the one the joint turns about from side to side */
            const am_rows rested = am_quat_rows(rest);
            const __m128 upright = _mm_setr_ps(_mm_cvtss_f32(am_dot3(up, rested.x)), _mm_cvtss_f32(am_dot3(up, rested.y)),
                                               _mm_cvtss_f32(am_dot3(up, rested.z)), 0.0f);
            float u[4];
            _mm_storeu_ps(u, upright);
            const int about = u[2] > (u[1] > u[0] ? u[1] : u[0]) ? 2 : u[1] > u[0] ? 1 : 0;
            const float by_share = 1.0f / share;
            const range rz = limits(e + LIMIT_Z, by_share);
            if (about == 2) {
                kept_side k = { kept_was.side, kept_was.until };
                if (inside_kept(rz, &a[2], &k, now)) kept_now = k;
            } else {
                a[2] = inside(rz, a[2]);
            }
            range ry = limits(e + LIMIT_Y, by_share);
            const float across = part_of(rz, a[2]);
            if (i == main_one) {
                /* A range that goes across half a turn can leave z outside of the ellipse. The original's root of a negative
                 * number is minus twice the root without the sign; chains are set up with that, so it is kept. */
                const float off = 2.0f * across - 1.0f, left = 1.0f - off * off, root = _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(fabsf(left))));
                const float high = left < 0.0f ? -2.0f * root : root;
                ry.low *= 0.2f + 0.8f * high;
                ry.high *= 0.05f + 0.95f * high;
            }
            a[1] = inside(ry, a[1]);
            if (i == main_one) {
                const float tilt = am_f32(p + TILT, 0) * by_share, most = fabsf(tilt);
                a[0] = (tilt < 0.0f ? -1.0f : 1.0f) * (across * across * 2.0f * most - most);
                a[1] += am_f32(p + NOD, 0);
            } else {
                const range rx = limits(e + LIMIT_X, by_share);
                kept_side k = kept_was;                         /* which side is kept is only noted for z */
                if (about == 0) inside_kept(rx, &a[0], &k, now);
                else a[0] = inside(rx, a[0]);
            }
        } else {
            _mm_storeu_ps(a, am_quat_angles(am_quat_mul(back, turn)));
        }
        const __m128 old = am_load_be(was), wanted = _mm_loadu_ps(a);
        if (!am_is_finite(wanted)) { _mm_storeu_ps(a, old); continue; }
        __m128 turned = turn;
        if (moves) {
            /* 4. */
            const __m128 way = am_abs(_mm_sub_ps(wanted, old));
            const float farthest = _mm_cvtss_f32(_mm_max_ss(_mm_max_ss(way, AM_ALL(way, 1)), AM_ALL(way, 2)));
            if (farthest >= 0.0001f)
                _mm_storeu_ps(a, am_lerp(old, wanted, _mm_set1_ps(1.0f - way_left(farthest, speed, frame) / farthest)));
            /* 5. */
            turned = am_slerp(turn, am_quat_mul(rest, am_angles_quat(_mm_loadu_ps(a))), _mm_set1_ps(share * weight));
            if (!am_is_finite(turned)) { _mm_storeu_ps(a, old); continue; }
            am_store(joint + AM_POSE_TURN, turned, host);
        }
        if (i + 1 < count) {
            am_rows own = am_quat_rows(turned);
            if (e[WIDE]) own = am_scaled(&own, parent_scale);
            at.r = am_mul(&own, &under.r);
            at.t = am_move(_mm_mul_ps(am_load(joint + AM_POSE_AT, host), parent_scale), &under);
        }
    }
    for (uint32_t i = 0; i < count; i++) {
        angles[i][3] = speed;
        am_store(result + 16 * i, _mm_loadu_ps(angles[i]), 0);
    }
    const uint32_t until = __builtin_bswap32((uint32_t)kept_now.until);
    memcpy(result + NEW_UNTIL, &until, 4);
    result[NEW_SIDE] = (uint8_t)kept_now.side;
    return 1;
}

int anim_mod_aim(const anim_call* c) { return c->mem->host_order ? aim(c, 1) : aim(c, 0); }
ANIM_MODULE(0x00675580, "aim", anim_mod_aim)

static int aim_ls(spu_context* ctx) { return am_in_ls(ctx, anim_mod_aim, STACK); }
SPU_NATIVE(relocmod_00675580, 0x3070, aim_ls)
