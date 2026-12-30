/* anim_mod_lean.c -- a character leans, by two numbers of the game (relocmod_00680500).
 *
 * What it is for. Five joints are moved a little on top of the animation, by how strongly the character leans (`amount`) and to
 * which side (`side`): two are turned about their x axis, three are shifted.
 *
 * Arguments: the parameters (five joints as halfwords, then side at +10 and amount at +14), and the pose.
 * If both numbers are 0 nothing changes: the pose is not touched. Limits: the turn is exact to the last bits of a float.
 * Declines (return 0, nothing written): an address that is not there. */
#include "native.h"
#include "anim_module.h"
#include "anim_mod_math.h"

enum { SIDE = 0x10, AMOUNT = 0x14, PARAMS = 0x18, JOINTS = 5, STACK = 0x100 };

#define TURN      0.436332315f          /* 25 degrees for an amount of 1 ... */
#define TURN_SIDE 0.0872664601f         /* ... and 5 more for a side of 1 */

int anim_mod_lean(const anim_call* c)
{
    const int host = c->mem->host_order;
    const uint8_t* const p = anim_read(c, anim_arg_address(c, 0), PARAMS);
    if (!p) return 0;
    const float side = am_f32(p + SIDE, 0), amount = am_f32(p + AMOUNT, 0);
    uint32_t joint[JOINTS], count = 0;
    for (int i = 0; i < JOINTS; i++) {
        joint[i] = am_u16(p + 2 * i);
        if (joint[i] + 1 > count) count = joint[i] + 1;
    }
    uint8_t* const pose = anim_write(c, anim_arg_address(c, 1), AM_POSE * count);
    if (!pose) return 0;
    if (!(fabsf(side) + fabsf(amount) > 0.0f)) return 1;

    if (amount != 0.0f) {
        __m128 cosine;
        const __m128 sine = am_sincos(_mm_set1_ps(-0.5f * amount * (TURN + TURN_SIDE * fabsf(side))), &cosine);
        const __m128 lean = _mm_blend_ps(_mm_blend_ps(_mm_setzero_ps(), sine, 1), cosine, 8);
        for (int i = 0; i < 2; i++) {
            uint8_t* const q = pose + AM_POSE * joint[i] + AM_POSE_TURN;
            am_store(q, am_quat_mul(lean, am_load(q, host)), host);
        }
    }
    const float up = fabsf(side);
    const __m128 shift[3] = { _mm_setr_ps(0.0f, 0.0f, -10.0f * up, -10.0f * up), _mm_setr_ps(-15.0f * side, -30.0f * amount, 0.0f, 0.0f),
                              _mm_setr_ps(-15.0f * side, -30.0f * amount, 0.0f, 0.0f) };
    for (int i = 0; i < 3; i++) {
        uint8_t* const at = pose + AM_POSE * joint[2 + i] + AM_POSE_AT;
        am_store(at, _mm_add_ps(am_load(at, host), shift[i]), host);
    }
    return 1;
}
ANIM_MODULE(0x00680500, "lean", anim_mod_lean)

static int lean_ls(spu_context* ctx) { return am_in_ls(ctx, anim_mod_lean, STACK); }
SPU_NATIVE(relocmod_00680500, 0x4C0, lean_ls)
