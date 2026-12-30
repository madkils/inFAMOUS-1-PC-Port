/* anim_mod_tweak.c -- the game changes single numbers of joints: moves, turns, scales, sways (relocmod_0067df00).
 *
 * What it is for. A list from the game, each entry for one number of one joint: its position, its angle or its scale, along or
 * about x, y or z. The number is
 *     kept but for a factor, about a centre (kind 0; a factor of 0 sets it),
 *     moved by an amount (kind 1),
 *     or moved by the mean of up to four sine waves of the time (kind 2: something trembles, breathes or sways).
 *
 * Arguments: the pose, the number of its first joint, the list, its length, and the time in seconds (a float in the place of
 * two arguments). An entry is 48 bytes: +0 joint, +4 which number (0..2 position, 3..5 angle, 6..8 scale), +8 kind, +C up to
 * four pairs (factor and centre; amount; height and frequency of a wave), +2C the number of waves. Unknown kinds and numbers
 * change nothing, as in the original.
 *
 * Angles. Kind 0 needs the joint's three angles: first about x, then y, then z. Kinds 1 and 2 add up to a turn that comes
 * before the joint's rotation, as an axis times an angle. The entries of a joint that follow each other are taken together.
 *
 * What is not done any more. The three angles are only taken out of the rotation, and put together again, if an entry of kind 0
 * asks for them; before, this happened for every entry of an angle, by way of four matrices. A rotation nothing has changed
 * is not written. The waves of an entry are worked out side by side.
 *
 * Limits. Positions and scales: the last bits of a float. Rotations: a few millionths. The waves' phase is taken from the
 * time with more digits than the original has: there it comes in steps that grow with the time (0.001 of a turn after some
 * hours), so the two may differ by such a step, times the height of the wave.
 *
 * Declines (return 0, nothing written): an address that is not there, a joint before the first one. */
#include "native.h"
#include "anim_module.h"
#include "anim_mod_math.h"

enum {
    ENTRY = 48, JOINT = 0, NUMBER = 4, KIND = 8, PAIRS = 12, WAVES = 44, MOST_WAVES = 4,
    AROUND = 0, MOVED = 1, SWAYS = 2,
    STACK = 0x480
};

typedef struct {
    uint8_t* joint;             /* in the pose */
    int      changed, apart;    /* its rotation has changed; `angles` counts, not the pose */
    float    angles[4];         /* about x, y, z */
    float    turn[4];           /* what comes before */
} turning;

/* the number after the entry */
AM_FN float tweaked(const uint8_t* e, uint32_t kind, float v, float time)
{
    if (kind == MOVED) return v + am_f32(e + PAIRS, 0);
    if (kind == AROUND) {
        const float centre = am_f32(e + PAIRS + 4, 0);
        return (v - centre) * am_f32(e + PAIRS, 0) + centre;
    }
    const int32_t waves = (int32_t)am_u32(e + WAVES);
    if (kind != SWAYS || waves <= 0) return v;
    const int n = waves < MOST_WAVES ? waves : MOST_WAVES;
    float height[4] = { 0 }, phase[4] = { 0 };
    for (int i = 0; i < n; i++) {
        const double turns = (double)time * am_f32(e + PAIRS + 8 * i + 4, 0);
        height[i] = am_f32(e + PAIRS + 8 * i, 0);
        phase[i] = turns > -1e9 && turns < 1e9 ? (float)((turns - (double)(int64_t)turns) * 6.283185307179586) : 0.0f;
    }
    __m128 unused_cos;
    const __m128 all = am_dot4(am_sincos(_mm_loadu_ps(phase), &unused_cos), _mm_loadu_ps(height));
    return v + _mm_cvtss_f32(all) / (float)n;
}

AM_FN void take_apart(turning* t, int host)
{
    _mm_storeu_ps(t->angles, am_quat_angles(am_load(t->joint + AM_POSE_TURN, host)));
    t->apart = 1;
}

AM_FN void finish(turning* t, int host)
{
    if (!t->changed) return;
    /* the usual sign either way: a blend later in the job must not see which way was taken */
    __m128 q = t->apart ? am_angles_quat(_mm_loadu_ps(t->angles)) : am_usual_sign(am_load(t->joint + AM_POSE_TURN, host));
    const __m128 v = _mm_loadu_ps(t->turn);
    const float angle = _mm_cvtss_f32(am_len3(v));
    if (angle >= 0.0001f) {
        __m128 c;
        const __m128 s = am_sincos(_mm_set1_ps(0.5f * angle), &c);
        q = am_quat_mul(q, _mm_blend_ps(_mm_mul_ps(v, _mm_div_ps(s, _mm_set1_ps(angle))), c, 8));
    }
    if (am_is_finite(q)) am_store(t->joint + AM_POSE_TURN, am_unit4(q), host);
}

AM_FN int tweak(const anim_call* c, const int host)
{
    const uint32_t first = anim_arg(c, 1), count = anim_arg(c, 3);
    const float time = am_f32(c->args + 8, 0);
    if (!count) return 1;
    const uint8_t* e = anim_read(c, anim_arg_address(c, 2), ENTRY * count);
    if (!e) return 0;
    uint32_t joints = 0;
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t j = am_u32(e + ENTRY * i + JOINT) - first;
        if (j > 0xFFFF) return 0;
        if (j + 1 > joints) joints = j + 1;
    }
    uint8_t* const pose = anim_write(c, anim_arg_address(c, 0), AM_POSE * joints);
    if (!pose) return 0;

    turning t = { 0 };
    uint32_t now = 0xFFFFFFFFu;
    for (uint32_t i = 0; i < count; i++, e += ENTRY) {
        const uint32_t j = am_u32(e + JOINT), number = am_u32(e + NUMBER), kind = am_u32(e + KIND);
        if (j != now) {
            if (t.joint) finish(&t, host);
            memset(&t, 0, sizeof t);
            t.joint = pose + AM_POSE * (j - first);
            now = j;
        }
        if (number - 3 <= 2) {
            float* const a = kind == MOVED || kind == SWAYS ? &t.turn[number - 3] : &t.angles[number - 3];
            if (kind > SWAYS) continue;
            if (kind == AROUND && !t.apart) take_apart(&t, host);
            const float v = am_half_turn(tweaked(e, kind, *a, time));
            if (v != *a) { *a = v; t.changed = 1; }
        } else if (number <= 8) {
            uint8_t* const p = t.joint + (number < 3 ? AM_POSE_AT + 4 * number : AM_POSE_SCALE + 4 * (number - 6));
            am_put_f32(p, tweaked(e, kind, am_f32(p, host), time), host);
        }
    }
    finish(&t, host);
    return 1;
}

int anim_mod_tweak(const anim_call* c) { return c->mem->host_order ? tweak(c, 1) : tweak(c, 0); }
ANIM_MODULE(0x0067DF00, "tweak", anim_mod_tweak)

static int tweak_ls(spu_context* ctx) { return am_in_ls(ctx, anim_mod_tweak, STACK); }
SPU_NATIVE(relocmod_0067df00, 0x19F8, tweak_ls)
