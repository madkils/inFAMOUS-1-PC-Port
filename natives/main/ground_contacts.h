/* What a character or a vehicle stands on (ground_contacts.cpp). */
#pragma once
#include "scene_nodes.h"

namespace game {

/* a surface the walk down from a point can meet */
struct Surface {
    Addr at;
    Addr next() const { return load32(at + 0x94); }
    Mat4 matrix() const { return loadMat4(at + 0x40); }
    Addr shape() const { return load32(at + 0xA0); }            /* +0x3C its tree, +0x60 what it is for */
    Vec sphere() const { return loadVec(at + 0x80); }           /* the middle, w the radius */
};

/* do two spheres (w = the radius) meet? */
PC_INLINE bool spheresMeet(Vec a, Vec b)
{
    const Vec t = _mm_blend_ps(sub(a, b), add(a, b), 8), q = _mm_mul_ps(t, t);
    const Vec d = _mm_add_ss(_mm_add_ss(q, _mm_shuffle_ps(q, q, 1)), _mm_movehl_ps(q, q));
    return _mm_comigt_ss(_mm_shuffle_ps(q, q, 3), d) != 0;
}

/* the surface under a point between two heights, kept in a list of contacts (0011F230) */
void contactBelow(ppu_context* c, Addr list, Vec point, float least, float greatest, Surface s);

}   /* namespace game */
