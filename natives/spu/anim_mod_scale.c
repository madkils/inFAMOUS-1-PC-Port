/* anim_mod_scale.c -- makes joints larger or smaller, or multiplies loose numbers of the animation (relocmod_0067cf80).
 *
 * What it is for. The game can tell a character to scale single joints (a head, a weapon that grows into the hand), or to
 * multiply properties that the animation has besides its joints. This module does both with a list from the game, after the
 * animation is there and before the joint matrices are made.
 *
 * Arguments: the number of entries; the list; the pose; the loose floats. An entry is 32 bytes: at +0 a halfword, at +10 three
 * factors. Halfword below 0x8000: a joint, its scale is multiplied. Else, without its top bit: the first of three loose floats
 * that are multiplied by the factors.
 *
 * Limits: none, the products are the same but for the last bit's rounding.
 * Declines (return 0, nothing written): an address that is not there. */
#include "native.h"
#include "anim_module.h"
#include "anim_mod_math.h"

enum { ENTRY = 32, FACTORS = 16, LOOSE = 0x8000, STACK = 0x100 };

int anim_mod_scale(const anim_call* c)
{
    const int host = c->mem->host_order;
    const uint32_t count = anim_arg(c, 0);
    if (!count) return 1;
    const uint8_t* const list = anim_read(c, anim_arg_address(c, 1), ENTRY * count);
    if (!list) return 0;

    uint32_t joints = 0, floats = 0;                            /* how many of each there have to be */
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t what = am_u16(list + ENTRY * i), index = what & ~(uint32_t)LOOSE;
        if (what & LOOSE) { if (index + 3 > floats) floats = index + 3; }
        else if (index + 1 > joints) joints = index + 1;
    }
    uint8_t* const pose = joints ? anim_write(c, anim_arg_address(c, 2), AM_POSE * joints) : 0;
    uint8_t* const loose = floats ? anim_write(c, anim_arg_address(c, 3), 4 * floats) : 0;
    if ((joints && !pose) || (floats && !loose)) return 0;

    for (uint32_t i = 0; i < count; i++) {
        const uint32_t what = am_u16(list + ENTRY * i), index = what & ~(uint32_t)LOOSE;
        /* the fourth means nothing: the game leaves 0 or a NaN there, and 0 is what the pose then has */
        const __m128 by = _mm_blend_ps(am_load_be(list + ENTRY * i + FACTORS), _mm_setzero_ps(), 8);
        if (what & LOOSE) {
            float f[4];
            _mm_storeu_ps(f, by);
            for (int k = 0; k < 3; k++) am_put_f32(loose + 4 * (index + k), am_f32(loose + 4 * (index + k), host) * f[k], host);
        } else {
            uint8_t* const p = pose + AM_POSE * index + AM_POSE_SCALE;
            am_store(p, _mm_mul_ps(_mm_blend_ps(am_load(p, host), _mm_setzero_ps(), 8), by), host);
        }
    }
    return 1;
}
ANIM_MODULE(0x0067CF80, "scale", anim_mod_scale)

static int scale_ls(spu_context* ctx) { return am_in_ls(ctx, anim_mod_scale, STACK); }
SPU_NATIVE(relocmod_0067cf80, 0x1F0, scale_ls)
