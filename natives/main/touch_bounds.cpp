/* The box and the sphere around everything a thing can be touched at. */
#include "game_functions.h"
#include "math3d.h"

namespace game {
namespace {

struct Points {
    Addr at;
    int32_t count;
    explicit Points(Addr shape) : at(load32(shape + 16)), count((int32_t)load32(shape + 20)) {}
    Vec point(int32_t k) const { return w1(loadPoint(at + 12u * (uint32_t)k)); }
};

/* the parts of a thing: a list from +0x80 on */
struct Part {
    Addr at;
    Part next() const { return Part{load32(at + 0x94)}; }
    bool round() const { return load8(at + 0xAE) != 0; }         /* a sphere: +0x80, w the radius */
    Addr shape() const { return load32(at + 0xA0); }
    /* how many of the shape's last points move with a matrix of their own, at +0 of the part (the others: +0x40) */
    int32_t moving() const { return load32(at + 0xA4) != load32(at + 0xA8) ? (int32_t)((load32(shape() + 0x64) >> 16) & 63) : 0; }
};

/* calls each(point in the world) for all points of a part */
template <class Each> PC_INLINE void forPoints(Part p, Each each)
{
    if (!p.round()) {
        const Points v(p.shape());
        const Mat4 m = loadMat4(p.at + 0x40);
        const Axes a = ready(m);
        for (int32_t k = 0; k < v.count; k++) each(transform(a, m.pos, v.point(k)));
    }
    if (const int32_t moving = p.moving()) {
        const Points v(p.shape());
        const Mat4 m = loadMat4(p.at);
        const Axes a = ready(m);
        for (int32_t k = v.count - moving; k < v.count; k++) each(transform(a, m.pos, v.point(k)));
    }
}

}   /* namespace */

/* 00204138 make a thing's bounds anew: the box at +0 and +16, the sphere at +32; then tell those who keep them (thing) */
bool body_update_bounds(ppu_context* c)
{
    const Addr self = argInt(c, 3), owner = load32(self + 0xA8), given = load32(owner + 0x130), toc = (Addr)c->gpr[2];
    const uint32_t back = (uint32_t)c->lr;
    Vec lo, hi, middle;
    float radius = 0.0f;
    const Vec from = flushed(loadVec(given)), to = flushed(loadVec(given + 16));
    if ((_mm_movemask_ps(_mm_cmpge_ps(from, to)) & 7) != 7) {    /* the owner has a box of its own: that, turned */
        const Mat4 m = loadMat4(owner + 176);
        const Vec least = loadVec(given), greatest = loadVec(given + 16);
        const Vec half1 = mul(add(w1(least), w1(greatest)), splat(0.5f)), half = sub(greatest, half1);
        const Vec reach = add(add(mul(lane<0>(half), absolute(m.x)), mul(lane<1>(half), absolute(m.y))), mul(lane<2>(half), absolute(m.z)));
        const Vec at = transform(ready(m), m.pos, half1);
        lo = flushed(sub(at, reach)); hi = flushed(add(at, reach));
        middle = mulAdd(sub(hi, lo), splat(0.5f), lo);
        const Vec d = sub(middle, lo);
        radius = lengthOf(dot3f(d, d));
    } else {
        lo = splat(3.40282347e+38f); hi = splat(-3.40282347e+38f);
        for (Part p = {load32(self + 0x80)}; p.at; p = p.next()) {
            if (p.round()) {
                const Vec s = loadVec(p.at + 0x80), r = lane<3>(s);
                hi = greatest(hi, add(s, r)); lo = least(lo, sub(s, r));
            }
            forPoints(p, [&](Vec v) { lo = least(lo, v); hi = greatest(hi, v); });
        }
        lo = flushed(lo); hi = flushed(hi);
        middle = mulAdd(sub(hi, lo), splat(0.5f), lo);
        float near2 = 0.0f;                                      /* a point nearer than this cannot be the farthest one */
        for (Part p = {load32(self + 0x80)}; p.at; p = p.next()) {
            if (p.round()) {
                const Vec s = loadVec(p.at + 0x80), d = sub(s, middle);
                const float r = lengthOf(dot3f(d, d)) + first(lane<3>(s));
                if (r > radius) { radius = r; near2 = r * r * 0.9999f; }
            }
            forPoints(p, [&](Vec v) {
                const Vec d = sub(v, middle);
                const float d2 = dot3f(d, d);
                if (d2 < near2) return;
                const float r = lengthOf(d2);
                if (r > radius) { radius = r; near2 = r * r * 0.9999f; }
            });
        }
    }
    if (!numbers(lo, hi) || !numbers(middle, splat(radius))) return false;
    storeVec(self, lo);
    storeVec(self + 16, hi);
    storeVec(self + 32, flushed(_mm_blend_ps(middle, splat(radius), 8)));
    Rehearsal* const rehearsal = g_rehearsal;
    if (UNLIKELY(rehearsal && !rehearsal->methods)) return true;

    g_rehearsal = 0;                                             /* (what the method calls is no rehearsal) */
    c->gpr[3] = owner;
    call(c, method(owner, 0xC8), 0x002046E4);                    /* the owner may change the bounds */
    g_rehearsal = rehearsal;
    if (UNLIKELY(rehearsal != 0)) return true;
    c->gpr[3] = load32(load32(toc - (kToc - 0x007842FC)) - (0x0076F808 - 0x00767834));
    c->gpr[4] = self;
    callFunction(c, func_002075F0, 0x002046F4);
    c->gpr[3] = self;
    callFunction(c, func_001FFDF0, back);
    return true;
}

}   /* namespace game */
