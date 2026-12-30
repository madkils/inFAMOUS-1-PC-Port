/* A segment through a surface: a solid cut by planes, kept as a tree of them (shared by ground_contacts.cpp and
 * collision.cpp). */
#pragma once
#include "math3d.h"

namespace game {

/* one stretch of the segment inside the solid: where it goes in and out, through which planes */
struct Stretch {
    Vec in, out, inPlane, outPlane;
    float tIn, tOut;
    Addr inPlaneAt, outPlaneAt;                                  /* 0 = the segment's own end */
};
/* all of them, written as the game's records of 112 bytes */
struct Records {
    Addr at;
    bool begin(int i, const Stretch& x)
    {
        const Addr r = at + 112u * (uint32_t)i;
        storeVec(r, flushed(x.in)); storeVec(r + 16, flushed(x.out));
        storeVec(r + 32, x.inPlane); storeVec(r + 48, x.outPlane);
        storeVec(r + 64, zero()); storeVec(r + 80, zero()); storeVec(r + 96, zero());
        storeFloat(r + 0x40, x.tIn); storeFloat(r + 0x44, x.tOut);
        store32(r + 0x4C, x.inPlaneAt); store32(r + 0x50, x.outPlaneAt);
        return false;
    }
    void longer(int i, Vec out, Vec plane, float t, Addr planeAt)
    {
        const Addr r = at + 112u * (uint32_t)i;
        storeVec(r + 16, flushed(out)); storeVec(r + 48, plane);
        storeFloat(r + 0x44, t); store32(r + 0x50, planeAt);
    }
};

struct Tree {
    Addr planes, nodes, end;                                     /* end: a node at or behind it does not count */
    Addr node(int32_t index) const
    {
        if (index < 0) return 0;
        const Addr n = nodes + 6u * (uint32_t)index;
        return n < end ? n : 0;
    }
    Addr front(Addr n) const { return node((int16_t)load16(n + 4)); }
    Addr back(Addr n) const { return node((int16_t)load16(n + 2)); }
};

/* -> how many stretches (at most max); -1 = not for this code */
template <class Out> PC_INLINE int traceSegment(Addr tree, Addr end, Vec from, Vec to, int max, Out& out)
{
    if (!finite(from) || !finite(to)) return -1;
    struct Rest { Vec plane; Addr node, planeAt; float t; uint32_t solid; };       /* the stretch from t on lies in node */
    enum { kDeep = 96 };
    Rest rest[kDeep];
    const Tree s = {load32(tree), load32(tree + 8), end};
    /* both ends side by side: x x y y, z z */
    const Vec xy = _mm_unpacklo_ps(from, to), zz = _mm_unpackhi_ps(from, to), yy = _mm_movehl_ps(xy, xy);
    const Vec least = splat(1.17549435e-38f), minus = splat(-1.17549435e-38f);
    Rest now = {zero(), s.node((int16_t)load16(tree + 0x18)), 0, 0.0f, 0};
    int deep = 0, n = 0;
    float lastOut = 0.0f;
    rest[0] = Rest{zero(), 0, 0, 1.0f, 0};
    for (;;) {
        while (now.node) {
            const Addr planeAt = s.planes + 16u * load16(now.node);
            const Vec p = loadVec(planeAt);
            const Vec d = sub(add(add(_mm_mul_ps(xy, lane<0>(p)), _mm_mul_ps(yy, lane<1>(p))), _mm_mul_ps(zz, lane<2>(p))), lane<3>(p));
            const int above = _mm_movemask_ps(_mm_cmpge_ps(d, least)), below = _mm_movemask_ps(_mm_cmple_ps(d, minus));
            bool front;
            if (above & 1 ? below & 2 : (above & 2) && (below & 1)) {       /* the plane parts the two ends */
                const float d0 = first(d), d1 = first(_mm_shuffle_ps(d, d, 1)), t = d0 / (d0 - d1);
                const bool behind = !(above & 1);                /* it starts behind the plane */
                if (now.t >= t) front = behind;
                else if (rest[deep].t <= t) front = !behind;
                else {
                    if (UNLIKELY(++deep == kDeep)) return -1;
                    rest[deep] = Rest{p, behind ? s.front(now.node) : s.back(now.node), planeAt, t, behind ? 0u : 1u};
                    front = !behind;
                }
            } else {
                front = above & 1 ? true : (above & 2) != 0;
            }
            now.node = front ? s.front(now.node) : s.back(now.node);
            now.solid = front ? 0u : 1u;
        }
        const Rest& next = rest[deep];
        if (now.solid) {
            const Vec leave = mulAdd(from, splat(1.0f - next.t), mul(to, splat(next.t)));
            if (n && now.t == lastOut) out.longer(n - 1, leave, next.plane, next.t, next.planeAt);
            else {
                if (n >= max) return max;
                const Vec enter = mulAdd(from, splat(1.0f - now.t), mul(to, splat(now.t)));
                if (out.begin(n++, Stretch{enter, leave, now.plane, next.plane, now.t, next.t, now.planeAt, next.planeAt})) return n;
            }
            lastOut = next.t;
        }
        if (!deep) return n;
        now = next;
        deep--;
    }
}

/* Between the world and the space a surface's planes are in. */
struct SurfaceSpace {
    Mat4 matrix, back;                                           /* back: into the surface's space */
    SurfaceSpace() {}
    explicit SurfaceSpace(const Mat4& m) : matrix(m), back(inverse(m.x, m.y, m.z, m.pos)) {}
    bool good() const { return numbers(back); }
    /* a plane (its normal, w = how far from the origin) of the surface, in the world */
    Vec planeInWorld(Vec plane) const
    {
        Vec x = back.x, y = back.y, z = back.z, unused = zero();
        _MM_TRANSPOSE4_PS(x, y, z, unused);
        const Vec normal = w0(rotate(ready(x, y, z), plane));
        const Vec r = _mm_blend_ps(normal, add(lane<3>(plane), dot3(w1(matrix.pos), normal)), 8);
        const float l2 = dot3f(r, r);
        return add(flushed(!(__builtin_fabsf(l2) < 9.99999975e-05f) ? mul(r, splat(inverseSqrt(l2))) : r), zero());     /* (+ 0: the game has no -0 here) */
    }
};

}   /* namespace game */
