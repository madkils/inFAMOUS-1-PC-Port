/* anim_mod_plant.c -- two joints that can be held where they are in the world: planted feet (relocmod_0067fb80).
 *
 * What it is for. The character's own movement and the animation never fit exactly, and a foot on the ground would slide. While
 * the game says that a joint is held, it stays at the point of the world where it was when that began. When it is let go, what is
 * left between that point and the animation fades with a weight the game gives.
 *
 * What it computes, for each of the two:
 *     just held:    remember where the joint is in the world;                      it stays as the animation has it
 *     held:         that point, as seen from the character                         -> the joint's position
 *     just let go:  remember that point minus the animation's, seen from the character
 *     let go:       the animation's position + (1 - weight) * what is remembered   -> the joint's position; nothing at a weight of 1
 * What is remembered (32 bytes a joint: a byte "held", and at +10 the three numbers) comes in as one block and goes out as another.
 *
 * Arguments: the character's matrix with the two joints behind it, the block of the frame before, the new one, and two
 * addresses in the job's work memory: the one at +10 is the joint matrices.
 *
 * Only the three numbers of the position are touched; the original takes the whole joint matrix apart and puts it together again.
 * The character's inverse is only worked out if it is needed, once for both.
 *
 * Limits: positions agree with the original's to a few of its last digits of the world position (0.001 at 5000 units from the
 * origin). What is remembered is written once and then only copied, so it cannot drift. If the character's matrix has no
 * inverse the joint stays as the animation has it.
 *
 * Declines (return 0, nothing written): an address that is not there. */
#include "native.h"
#include "anim_module.h"
#include "anim_mod_math.h"

enum {
    FEET = 2, FOOT = 0x40, FOOT_SIZE = 8, FOOT_HELD = 2, FOOT_WEIGHT = 4, PARAMS = FOOT + FEET * FOOT_SIZE,
    KEPT_SIZE = 0x20, KEPT_POINT = 0x10, KEPT = FEET * KEPT_SIZE,
    STACK = 0x100
};

AM_FN void put_point(uint8_t* p, __m128 v, uint32_t step, int host)
{
    float f[4];
    _mm_storeu_ps(f, v);
    for (uint32_t i = 0; i < 3; i++) am_put_f32(p + step * i, f[i], host);
}

int anim_mod_plant(const anim_call* c)
{
    const int host = c->mem->host_order;
    const uint8_t* const p = anim_read(c, anim_arg_address(c, 0), PARAMS);
    const uint8_t* const before = anim_read(c, anim_arg_address(c, 1), KEPT);
    uint8_t* const kept = anim_write(c, anim_arg_address(c, 2), KEPT);
    const uint8_t* const lists = anim_read(c, anim_arg_address(c, 3), 0x14);
    if (!p || !before || !kept || !lists) return 0;
    uint8_t* joint[FEET];
    for (uint32_t i = 0; i < FEET; i++) {
        joint[i] = anim_write(c, anim_work_u32(c, lists + 0x10) + AM_JOINT * (1 + am_u16(p + FOOT + FOOT_SIZE * i)), AM_JOINT);
        if (!joint[i]) return 0;
    }

    const am_place character = { { am_load_be(p), am_load_be(p + 16), am_load_be(p + 32) }, am_load_be(p + 48) };
    am_rows into = character.r;
    int have_into = 0;
    memmove(kept, before, KEPT);
    for (uint32_t i = 0; i < FEET; i++) {
        const uint8_t* const foot = p + FOOT + FOOT_SIZE * i;
        uint8_t* const mine = kept + KEPT_SIZE * i;
        const uint8_t held = foot[FOOT_HELD];
        const int changed = mine[0] != held;
        mine[0] = held;
        const __m128 at = am_joint_at(joint[i], host);
        if (held && changed) {
            put_point(mine + KEPT_POINT, am_move(at, &character), 4, 0);
            continue;
        }
        __m128 point = am_load_be(mine + KEPT_POINT);
        if (held || changed) {
            if (!have_into) { into = am_inverse(&character.r); have_into = 1; }
            point = am_turn(_mm_sub_ps(point, character.t), &into);
        }
        if (!held) {
            if (changed) {
                point = _mm_sub_ps(point, at);
                put_point(mine + KEPT_POINT, point, 4, 0);
            }
            const float weight = am_f32(foot + FOOT_WEIGHT, 0);
            if (!(weight < 1.0f)) continue;
            point = am_mad(point, _mm_set1_ps(1.0f - weight), at);
        }
        if (am_is_finite(_mm_blend_ps(point, at, 8))) put_point(joint[i] + 12, point, 16, host);
    }
    return 1;
}
ANIM_MODULE(0x0067FB80, "plant", anim_mod_plant)

static int plant_ls(spu_context* ctx) { return am_in_ls(ctx, anim_mod_plant, STACK); }
SPU_NATIVE(relocmod_0067fb80, 0x6E0, plant_ls)
