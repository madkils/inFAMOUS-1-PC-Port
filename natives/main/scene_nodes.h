/* Scene nodes: their fields and their matrices (shared by scene_nodes.cpp and the other files here). */
#pragma once
#include "math3d.h"
#include "pose_rate.h"

namespace game {

struct Node {
    Addr at;
    Addr pivotData() const { return load32(at + 0x14); }        /* +0x70 the pivot, +0x80 its place in the parent */
    Addr parent() const { return load32(at + 0x1C); }
    int32_t parentJoint() const { return (int32_t)load32(at + 0x60); }
    bool attached() const { return load8(at + 0x64) != 0; }
    Vec scale() const { return loadVec(at + 0x70); }
    Vec rotation() const { return loadVec(at + 0x80); }
    Vec offset() const { return loadVec(at + 0x90); }
    Addr world() const { return at + 0xB0; }                    /* four rows; +0xF0 its stamp */
    Addr body() const { return load32(at + 0xF4); }             /* the body that moves it, or 0 */

    /* the matrix of the parent's joint the node hangs on (joint -1 = the parent itself), or 0 */
    Addr parentJointMatrix() const
    {
        if (!attached()) return 0;
        const Addr p = parent();
        if (!p) return 0;
        if (UNLIKELY(g_poseRate != 0)) pose_asked(p, parentJoint(), POSE_CHILD, at);
        return load32(p + 0xF8) + ((uint32_t)(parentJoint() + 1) << 6);
    }
    /* the node's place relative to its parent's joint (w as the game leaves it: the offset's) */
    Vec placeInParent() const { return add(offset(), w0(loadVec(pivotData() + 0x80))); }
};

/* virtual methods of a node, by their place in the table, and the usual ones, called directly */
enum { kGetLocalMatrix = 0x40, kGetMotion = 0x50 };
enum : uint32_t { kLocalMatrixCode = 0x003559D0, kNodeMotionCode = 0x00355B10, kBodyMotionCode = 0x00351AA8,
                kObjectMotionCode = 0x00286658, kParentMotionCode = 0x003566D8 };

static const Addr kTransformSerial = 0x009151A0;                /* one more for every world matrix made */

/* the plain node's own matrix: a rotation, a scale and an offset around a pivot (no fused steps in the position) */
PC_INLINE Mat4 plainLocalMatrix(Node n)
{
    Mat4 m = rotationScale(n.rotation(), n.scale());
    const Addr pivot = n.pivotData();
    const Vec back = negate(loadVec(pivot + 0x70));
    const Vec turned = add(add(mul(m.x, lane<0>(back)), mul(m.y, lane<1>(back))), mul(m.z, lane<2>(back)));
    m.pos = w1(add(add(turned, loadVec(pivot + 0x80)), n.offset()));
    return m;
}

/* scene_nodes.cpp, for the other files here; false = declined, nothing done */
bool updateWorldMatrix(ppu_context* c, Node n);
bool nodeVelocities(ppu_context* c, Node n, Vec* velocity, Vec* spin);

/* is a node shown? (0016DDD8: neither it nor anything it hangs on is hidden) */
PC_INLINE bool shown(Addr node)
{
    for (; node; node = load32(node + 0x1C))
        if (load8(node + 0x58)) return false;
    return true;
}

/* the matrix of a joint, as the things that hang on it name it (the number + 1: joint -1 is the node itself) */
PC_INLINE Addr jointMatrix(Addr node, int32_t joint) { return load32(node + 0xF8) + ((uint32_t)(joint + 1) << 6); }

/* A part's matrix: its 3 x 4 matrix (in columns) through its owner's, then moved to its own origin. false = no numbers */
PC_INLINE bool partMatrix(Addr part, Mat4* out)
{
    const Addr pose = load32(part + 0x14), origin = load32(part + 0xC) + 40;
    const Addr own = load32(pose + 8);
    const Mat4 owner = loadMat4(load32(pose + 0xC));
    Vec x = loadVec(own), y = loadVec(own + 16), z = loadVec(own + 32), w = _mm_setr_ps(0, 0, 0, 1);
    _MM_TRANSPOSE4_PS(x, y, z, w);
    const Axes a = ready(owner);
    Mat4 m = Mat4{rotate(a, x), rotate(a, y), rotate(a, z), transform(a, owner.pos, w)};
    if (!numbers(m)) return false;
    m = Mat4{flushed(m.x), flushed(m.y), flushed(m.z), m.pos};
    m.pos = flushed(w1(add(m.pos, rotate(ready(m), loadPoint(origin)))));
    *out = m;
    return numbers(m.pos);
}

/* A matrix made ready to turn boxes: what is around a turned box, as its least and greatest corner */
struct BoxTurn {
    Axes axes;
    Vec pos, x, y, z;                                            /* x, y, z: the axes without their signs */
    BoxTurn() {}
    explicit BoxTurn(const Mat4& m) : axes(ready(m)), pos(m.pos), x(absolute(m.x)), y(absolute(m.y)), z(absolute(m.z)) {}
    __attribute__((always_inline)) void turn(Vec least, Vec greatest, Vec* lo, Vec* hi) const
    {
        const Vec middle = mul(add(w1(least), w1(greatest)), splat(0.5f)), half = sub(greatest, middle);
        const Vec reach = add(add(mul(lane<0>(half), x), mul(lane<1>(half), y)), mul(lane<2>(half), z));
        const Vec at = transform(axes, pos, middle);
        *lo = flushed(sub(at, reach));
        *hi = flushed(add(at, reach));
    }
};

}   /* namespace game */
