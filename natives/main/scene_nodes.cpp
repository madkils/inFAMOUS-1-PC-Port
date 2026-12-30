/* The scene graph's transforms: where a node is and how it moves; and the game's small matrix functions.
 *
 * A node may be attached to a joint of its parent. Its own place is a rotation, a scale and an offset relative
 * to that joint, taken around a pivot; its world matrix is kept in the node and made anew when it is ticked. */
#include "game_functions.h"
#include "scene_nodes.h"
#include "trail.h"

namespace game {

/* ---- where a node is ------------------------------------------------------------------------------------------ */

/* 003559D0 the plain node's getLocalMatrix(out, node) -> out */
bool node_get_local_matrix(ppu_context* c)
{
    const Addr out = argInt(c, 3);
    const Mat4 m = plainLocalMatrix(Node{argInt(c, 4)});
    if (!numbers(m)) return false;
    storeMat4(out, m);
    returnAddr(c, out);
    return true;
}

/* A result that is not a number is left to the game's version. Where a method of the node was called on the way (it only
 * works something out), the arguments have to be put back for that. */
struct Arguments {
    ppu_context* c;
    uint64_t r3, r4, r5, lr;
    explicit Arguments(ppu_context* ctx) : c(ctx), r3(ctx->gpr[3]), r4(ctx->gpr[4]), r5(ctx->gpr[5]), lr(ctx->lr) {}
    bool decline() const { c->gpr[3] = r3; c->gpr[4] = r4; c->gpr[5] = r5; c->lr = lr; return false; }
};

/* the world matrix computed now; false = declined */
PC_INLINE bool worldMatrix(ppu_context* c, Node n, uint32_t returnAddress, Mat4* world)
{
    const Arguments given(c);
    const Method own = method(n.at, kGetLocalMatrix);
    Mat4 local;
    if (LIKELY(own.code == kLocalMatrixCode)) local = plainLocalMatrix(n);
    else {
        StackFrame f(c, 64);
        c->gpr[3] = f.room();
        c->gpr[4] = n.at;
        call(c, own, returnAddress);
        local = loadMat4(f.room());
    }
    const Addr joint = n.parentJointMatrix();
    *world = joint ? compose(loadMat4(joint), local) : local;
    return numbers(*world) || given.decline();
}

/* 00355420 make the node's world matrix anew and keep it (node) */
bool updateWorldMatrix(ppu_context* c, Node n)
{
    static Trail<3, 11> nodes, pivots;                           /* hundreds a frame, in nearly the same order */
    if (mainThread(c)) {
        if (const Addr soon = nodes.visit(n.at)) { prefetch(soon); prefetch(soon + 0x40); prefetch(soon + 0x80); prefetch(soon + 0xC0); }
        if (const Addr soon = pivots.visit(n.pivotData())) prefetch(soon + 0x70);
    }
    Mat4 world;
    if (!worldMatrix(c, n, 0x00355470, &world)) return false;
    storeMat4(n.world(), world);
    const uint32_t serial = load32(kTransformSerial) + 1;
    store32(kTransformSerial, serial);
    store32(n.at + 0xF0, serial);
    return true;
}
bool node_update_world_matrix(ppu_context* c) { return updateWorldMatrix(c, Node{argInt(c, 3)}); }

/* 003576C8 the world matrix computed now (out, node) -> out */
bool node_get_world_matrix(ppu_context* c)
{
    const Addr out = argInt(c, 3);
    Mat4 world;
    if (!worldMatrix(c, Node{argInt(c, 4)}, 0x00357708, &world)) return false;
    storeMat4(out, world);
    returnAddr(c, out);
    return true;
}

/* 00355188 the node's place in the world (node) -> v2 */
bool node_get_position(ppu_context* c)
{
    const Node n = Node{argInt(c, 3)};
    const Addr joint = n.parentJointMatrix();
    Vec place = n.placeInParent();
    if (joint) {
        const Mat4 m = loadMat4(joint);
        place = transform(ready(m), m.pos, place);
    }
    if (!numbers(place)) return false;
    returnVec(c, flushed(place));
    return true;
}

/* ---- how a node moves -----------------------------------------------------------------------------------------
 * The motion of a body is a matrix too: the turning (each axis' velocity, a skew matrix) and the velocity of the
 * space's origin, so that motion * point = the velocity of that point. The game makes it in two halves and adds them. */

/* the half of a velocity: only a position row. (The game multiplies through the parent's matrix and its inverse; what is
 * left of that for finite numbers is the velocity turned into the world.) */
PC_INLINE Vec velocityInWorld(const Mat4* parent, Vec velocity)
{
    return w0(parent ? rotate(ready(w0(parent->x), w0(parent->y), w0(parent->z)), velocity) : add(velocity, zero()));
}

/* the skew matrix of a spin times a row of the inverse (x, y, z: the columns the game sums over) */
struct Skew { Wide straight; Vec crossed; };
PC_INLINE Skew skewOf(Vec spin)
{
    const Vec minus = negate(spin);
    /* straight: sy -sx sx 0; crossed: -sz sz -sy 0 */
    const Vec yx = _mm_unpacklo_ps(spin, minus);                                                  /* sx -sx sy -sy */
    const Vec s = w0(_mm_shuffle_ps(yx, yx, _MM_SHUFFLE(0, 0, 1, 2)));                            /* sy -sx sx 0 */
    const Vec z = _mm_unpackhi_ps(minus, spin);                                                   /* -sz sz . . */
    const Vec k = _mm_insert_ps(z, minus, 0x68);                                                  /* -sz sz -sy 0 */
    return Skew{widen(s), k};
}
PC_INLINE Vec turned(const Skew& k, Vec row)
{
    const Vec zzy = _mm_shuffle_ps(row, row, _MM_SHUFFLE(3, 1, 2, 2)), yxx = _mm_shuffle_ps(row, row, _MM_SHUFFLE(3, 0, 0, 1));
    return mulAdd(k.straight, widen(zzy), widen(mul(k.crossed, yxx)));
}

/* the half of a spin around the body's own place */
PC_INLINE Mat4 spinInWorld(Node n, const Mat4* parent, Vec spin)
{
    const Skew k = skewOf(spin);
    const Vec place = n.placeInParent();
    if (!parent) {                                               /* the parent space is the world: the matrix itself */
        const Vec back = add(negate(place), zero());
        return Mat4{w0(add(turned(k, _mm_setr_ps(1, 0, 0, 0)), zero())), w0(add(turned(k, _mm_setr_ps(0, 1, 0, 0)), zero())),
                    w0(add(turned(k, _mm_setr_ps(0, 0, 1, 0)), zero())), w0(turned(k, back))};
    }
    const Vec none = zero();
    const Vec x = add(parent->x, none), y = add(parent->y, none), z = add(parent->z, none);
    const Vec at = transform(ready(*parent), parent->pos, place);
    const Mat4 i = inverse(x, y, z, at);
    const Axes out = ready(w0(x), w0(y), w0(z));
    return Mat4{w0(rotate(out, turned(k, i.x))), w0(rotate(out, turned(k, i.y))), w0(rotate(out, turned(k, i.z))), w0(rotate(out, turned(k, i.pos)))};
}

/* the parent space of a node; false = the world */
PC_INLINE bool parentSpace(Node n, Mat4* m)
{
    const Addr joint = n.parentJointMatrix();
    if (!joint) return false;
    *m = loadMat4(joint);
    return true;
}

/* one body's motion */
PC_INLINE Mat4 bodyMotion(Addr body)
{
    const Node n = Node{load32(body + 4)};
    Mat4 parent;
    const Mat4* space = parentSpace(n, &parent) ? &parent : 0;
    Mat4 m = spinInWorld(n, space, loadVec(body + 0x20));
    m.x = add(m.x, zero()); m.y = add(m.y, zero()); m.z = add(m.z, zero());
    m.pos = w1(add(velocityInWorld(space, loadVec(body + 0x10)), m.pos));
    return m;
}

/* 00355D00 the motion of a velocity in v2 alone (out, node) -> out */
bool node_velocity_motion(ppu_context* c)
{
    const Addr out = argInt(c, 3);
    const Node n = Node{argInt(c, 4)};
    Mat4 parent;
    const bool attached = parentSpace(n, &parent);
    const Vec v = velocityInWorld(attached ? &parent : 0, argVec(c, 2));
    if (!finite(v) || (attached && !finite(parent.pos))) return false;
    storeMat4(out, Mat4{zero(), zero(), zero(), v});
    returnAddr(c, out);
    return true;
}
/* 00356820 the motion of a spin in v2 alone (out, node) -> out */
bool node_spin_motion(ppu_context* c)
{
    const Addr out = argInt(c, 3);
    const Node n = Node{argInt(c, 4)};
    Mat4 parent;
    const Mat4 m = spinInWorld(n, parentSpace(n, &parent) ? &parent : 0, argVec(c, 2));
    if (!numbers(m)) return false;
    storeMat4(out, m);
    returnAddr(c, out);
    return true;
}
/* 00351AA8 a body's motion (out, body) -> out */
bool body_get_motion(ppu_context* c)
{
    const Addr out = argInt(c, 3);
    const Mat4 m = bodyMotion(argInt(c, 4));
    if (!numbers(m) || !finite(m.pos)) return false;
    storeMat4(out, m);
    returnAddr(c, out);
    return true;
}

/* A node's motion for what hangs on its joint (-1: on the node itself). Three kinds of nodes answer in three ways; another one's own
 * method is called. */
static Mat4 nodeMotion(ppu_context* c, Node n);
static Mat4 objectMotion(ppu_context* c, Node n, int32_t joint);
static Mat4 parentMotion(ppu_context* c, Node n, uint32_t returnAddress);
static Mat4 motionOf(ppu_context* c, Addr node, int32_t joint, uint32_t returnAddress)
{
    const Method way = method(node, kGetMotion);
    if (LIKELY(way.code == kNodeMotionCode)) return nodeMotion(c, Node{node});
    if (way.code == kObjectMotionCode) return objectMotion(c, Node{node}, joint);
    if (way.code == kParentMotionCode) return parentMotion(c, Node{node}, 0x00356768);
    StackFrame f(c, 64);
    c->gpr[3] = f.room();
    c->gpr[4] = node;
    c->gpr[5] = (uint64_t)(int64_t)joint;
    call(c, way, returnAddress);
    return loadMat4(f.room());
}

/* its body's and its parent's, added */
static Mat4 nodeMotion(ppu_context* c, Node n)
{
    Mat4 m = Mat4{zero(), zero(), zero(), zero()};
    if (const Addr body = n.body()) {
        const Method way = method(body, 0x10);
        if (LIKELY(way.code == kBodyMotionCode)) m = bodyMotion(body);
        else {
            StackFrame f(c, 64);
            c->gpr[3] = f.room();
            c->gpr[4] = body;
            call(c, way, 0x00355B74);
            m = loadMat4(f.room());
        }
    }
    if (const Addr p = n.parent()) {
        const Mat4 q = motionOf(c, p, n.parentJoint(), 0x00355BF0);
        m = Mat4{w0(add(m.x, q.x)), w0(add(m.y, q.y)), w0(add(m.z, q.z)), w1(add(m.pos, q.pos))};
    }
    return m;
}
/* a node that never moves by itself: its parent's */
static Mat4 parentMotion(ppu_context* c, Node n, uint32_t returnAddress)
{
    const Addr p = n.parent();
    if (!p) return Mat4{zero(), zero(), zero(), zero()};
    const Mat4 q = motionOf(c, p, n.parentJoint(), returnAddress);
    return Mat4{w0(add(q.x, zero())), w0(add(q.y, zero())), w0(add(q.z, zero())), w1(add(q.pos, zero()))};
}

/* An object with a skeleton keeps two poses: +400, 96 bytes each, +0x188 which of them is the newer: +0 the object's matrix then,
 * +0x40 its animation (-1: none), +0x44 when (1440 a second), +0x48 its joints' matrices. What hangs on a joint moves with the
 * difference of the two, seen from the object, over the time between them, and with the object itself. */
static Mat4 objectMotion(ppu_context* c, Node n, int32_t joint)
{
    if (joint == -1) return nodeMotion(c, n);
    static const Addr kSecondsPerTick = 0x007699BC, kShortest = 0x007699C4;
    const uint32_t newer = load32(n.at + 0x188);
    const Addr now = n.at + 400 + 96 * newer, before = n.at + 400 + 96 * (1 - newer);
    const Mat4 none = Mat4{zero(), zero(), zero(), zero()};
    if (load32(before + 0x40) == ~0u) return none;
    const uint32_t made = LIKELY(!g_poseRate) ? load32(now + 0x44) : pose_time(n.at, load32(now + 0x44));
    const float seconds = (float)(int32_t)(made - load32(before + 0x44)) * loadFloat(kSecondsPerTick);
    if (seconds < loadFloat(kShortest)) return none;

    /* from the skeleton at rest to the joint: the inverse of its matrix there (three rows of four numbers) */
    const Addr skeleton = load32(load32(load32(n.at + 0x160) + 0x610)), rest = skeleton + load32(skeleton + 0x44) + 48 * (uint32_t)joint;
    Vec x = loadVec(rest), y = loadVec(rest + 16), z = loadVec(rest + 32), w = _mm_setr_ps(0, 0, 0, 1);
    _MM_TRANSPOSE4_PS(x, y, z, w);
    const Mat4 fromRest = inverse(x, y, z, w);
    const Mat4 a = compose(loadMat4(load32(now + 0x48) + ((uint32_t)joint << 6)), fromRest), b = compose(loadMat4(load32(before + 0x48) + ((uint32_t)joint << 6)), fromRest);
    const auto seenFrom = [](Addr pose, const Mat4& m) { return compose(inverse(loadVec(pose), loadVec(pose + 16), loadVec(pose + 32), loadVec(pose + 48)), m); };
    const Mat4 p = seenFrom(now, a), q = seenFrom(before, b);
    const Vec rate = splat(1.0f / seconds);
    const Mat4 change = Mat4{w0(mul(rate, sub(p.x, q.x))), w0(mul(rate, sub(p.y, q.y))), w0(mul(rate, sub(p.z, q.z))), w1(mul(rate, sub(p.pos, q.pos)))};
    const Mat4 turn = Mat4{loadVec(n.world()), loadVec(n.world() + 16), loadVec(n.world() + 32), _mm_setr_ps(0, 0, 0, 1)};
    const Mat4 m = compose(turn, compose(change, inverse(a.x, a.y, a.z, a.pos))), own = nodeMotion(c, n);
    return Mat4{w0(add(m.x, own.x)), w0(add(m.y, own.y)), w0(add(m.z, own.z)), w1(add(m.pos, own.pos))};
}

/* 00355B10 a plain node's getMotion(out, node) -> out; 003566D8 that of one which only follows; 00286658 an object's (out, node, joint) */
template <class Make> PC_INLINE bool motion(ppu_context* c, Make make)
{
    const Addr out = argInt(c, 3);
    const Arguments given(c);
    const Mat4 m = make(Node{argInt(c, 4)});
    if (!numbers(m)) return given.decline();
    storeMat4(out, m);
    returnAddr(c, out);
    return true;
}
bool node_get_motion(ppu_context* c) { return motion(c, [c](Node n) { return nodeMotion(c, n); }); }
bool parent_get_motion(ppu_context* c) { return motion(c, [c](Node n) { return parentMotion(c, n, 0x00356768); }); }
bool object_get_motion(ppu_context* c)
{
    const int32_t joint = (int32_t)argInt(c, 5);
    return motion(c, [c, joint](Node n) { return objectMotion(c, n, joint); });
}

/* 003810D0 a matrix' axes at right angles and of length 1: x stays, z = x cross y, y = z cross x */
PC_INLINE Vec unit(Vec v) { return mul(v, splat(inverseSqrt(dot3f(v, v)))); }

/* How fast a node goes (00355280: the velocity of the place it stands at) and how it turns (003582E0: around the three axes of the
 * world, w = z), out of one motion. false: not a number (nothing done) */
bool nodeVelocities(ppu_context* c, Node n, Vec* velocity, Vec* spin)
{
    const Addr joint = n.parentJointMatrix(), body = n.body();
    const Vec kPoint = _mm_setr_ps(0, 0, 0, 1);
    if (!n.parent() && method(n.at, kGetMotion).code == kNodeMotionCode && (!body || method(body, 0x10).code == kBodyMotionCode)) {
        const Vec turn = body ? w0(loadVec(body + 0x20)) : zero();
        if (!_mm_movemask_ps(_mm_cmpneq_ps(turn, zero()))) {     /* nothing turns: all of it goes as fast as the body */
            *velocity = body ? flushed(w1(add(loadVec(body + 0x10), zero()))) : kPoint;
            *spin = zero();
            return finite(*velocity);
        }
    }
    const Mat4 m = motionOf(c, n.at, -1, 0x00353ACC);
    Vec place = n.placeInParent();
    Vec turned;                                                  /* the numbers of the three axes that say how it turns */
    if (!joint) turned = _mm_setr_ps(first(lane<2>(m.y)), first(m.z), first(lane<1>(m.x)), 0.0f);
    else {
        const Mat4 parent = loadMat4(joint);
        place = transform(ready(parent), parent.pos, place);
        const Vec x = w0(parent.x), y = w0(parent.y), z = w0(parent.z);
        const Cofactors k = cofactors(x, y, z);
        const Vec r = w0(splat(reciprocal(k.determinant)));
        const Axes in = ready(mul(k.x, r), mul(k.y, r), mul(k.z, r));      /* the motion seen from the parent, .. */
        const Vec ox = w0(unit(x)), oz = w0(unit(cross(ox, y))), oy = w0(unit(cross(oz, ox)));
        const Axes out = ready(ox, oy, oz);                                 /* .. and back without its scale */
        turned = _mm_setr_ps(first(lane<2>(rotate(out, rotate(in, m.y)))), first(rotate(out, rotate(in, m.z))), first(lane<1>(rotate(out, rotate(in, m.x)))), 0.0f);
    }
    *velocity = flushed(w1(transform(ready(m), m.pos, place)));
    turned = flushed(add(turned, zero()));
    *spin = _mm_shuffle_ps(turned, turned, _MM_SHUFFLE(2, 2, 1, 0));
    return numbers(*velocity, *spin);
}

/* ---- small matrix functions ----------------------------------------------------------------------------------- */

/* 00470238 a matrix taken through its parent's (out, matrix, parent) -> out */
bool matrix_multiply(ppu_context* c)
{
    const Addr out = argInt(c, 3);
    const Mat4 m = compose(loadMat4(argInt(c, 5)), loadMat4(argInt(c, 4)));
    if (!numbers(m)) return false;
    storeMat4(out, m);
    returnAddr(c, out);
    return true;
}

/* 00487530 the matrix for directions that stand on surfaces: the inverse's axes transposed, the position kept (out, matrix) -> out */
bool matrix_for_normals(ppu_context* c)
{
    const Addr out = argInt(c, 3), in = argInt(c, 4);
    if (UNLIKELY(in != out && in - out + 63u < 127u)) return false;      /* partly on top of each other */
    const Mat4 m = loadMat4(in);
    const Mat4 i = inverse(m.x, m.y, m.z, m.pos);
    if (!numbers(i.x, i.y, i.z, i.pos) || !numbers(m.pos)) return false;
    Vec x = i.x, y = i.y, z = i.z, w = i.pos;
    _MM_TRANSPOSE4_PS(x, y, z, w);
    storeVec(out + 16, flushed(y));
    storeVec(out, flushed(x));
    storeVec(out + 32, flushed(z));
    storeVec(out + 48, w1(in == out ? w : m.pos));               /* (the game reads it after it wrote the fourth row) */
    returnAddr(c, out);
    return true;
}

/* 00385700 the box around a turned box (out: least and greatest corner; box; matrix) -> out */
bool box_through_matrix(ppu_context* c)
{
    const Addr out = argInt(c, 3), box = argInt(c, 4);
    Vec lo, hi;
    BoxTurn(loadMat4(argInt(c, 5))).turn(loadVec(box), loadVec(box + 16), &lo, &hi);
    if (!numbers(lo, hi)) return false;
    storeVec(out + 16, hi);
    storeVec(out, lo);
    returnAddr(c, out);
    return true;
}

/* 004B8B58 a part's matrix (out, part) -> out */
bool part_get_matrix(ppu_context* c)
{
    const Addr out = argInt(c, 3);
    Mat4 m;
    if (!partMatrix(argInt(c, 4), &m)) return false;
    storeVec(out, m.x); storeVec(out + 16, m.y); storeVec(out + 32, m.z); storeVec(out + 48, m.pos);
    returnAddr(c, out);
    return true;
}

/* 0037EFA8 are two matrices the same but for a little? (a, b, f1 for the axes, f2 for the position) -> 0 / 1 */
bool matrices_close(ppu_context* c)
{
    const Addr a = argInt(c, 3), b = argInt(c, 4);
    const Vec axes = splat((float)c->fpr[1]), place = splat((float)c->fpr[2]);
    const Vec x = _mm_cmplt_ps(absolute(sub(loadVec(a), loadVec(b))), axes), y = _mm_cmplt_ps(absolute(sub(loadVec(a + 16), loadVec(b + 16))), axes);
    const Vec z = _mm_cmplt_ps(absolute(sub(loadVec(a + 32), loadVec(b + 32))), axes), w = _mm_cmplt_ps(absolute(sub(loadVec(a + 48), loadVec(b + 48))), place);
    returnInt(c, _mm_movemask_ps(_mm_and_ps(_mm_and_ps(x, y), _mm_and_ps(z, w))) == 15);
    return true;
}

/* 003814A0 take a matrix apart (matrix, out position, out rotation, out scale; each out may be 0). A matrix whose axes are
 * not perpendicular once their lengths are taken out stays with the game's version. */
bool matrix_decompose(ppu_context* c)
{
    const Addr in = argInt(c, 3), position = argInt(c, 4), rotation = argInt(c, 5), scaleOut = argInt(c, 6);
    const Mat4 m = loadMat4(in);
    if (rotation || scaleOut) {
        if (UNLIKELY(position && position - in < 48u)) return false;
        /* the rows' numbers side by side: x of all rows, y, z (the fourth lane repeats the third row) */
        const Vec lo = _mm_unpacklo_ps(m.x, m.y), hi = _mm_unpackhi_ps(m.x, m.y);
        const Vec X = _mm_shuffle_ps(lo, m.z, _MM_SHUFFLE(0, 0, 1, 0)), Y = _mm_shuffle_ps(lo, m.z, _MM_SHUFFLE(1, 1, 3, 2)), Z = _mm_shuffle_ps(hi, m.z, _MM_SHUFFLE(2, 2, 1, 0));
        const Vec squared = add(add(mul(X, X), mul(Y, Y)), mul(Z, Z));
        const Vec r = _mm_div_ps(one(), _mm_sqrt_ps(squared));
        const Vec root = mulAdd(subMul(one(), squared, mul(r, r)), mul(r, splat(0.5f)), r);
        const Vec length = _mm_and_ps(mul(root, squared), _mm_cmpgt_ps(squared, splat(1.17549435e-38f)));
        if (rotation) {
            const Vec q = _mm_div_ps(one(), length), over = mulAdd(subMul(one(), q, length), q, q);
            const Vec nx = mul(X, over), ny = mul(Y, over), nz = mul(Z, over);
            /* the products of the rows with themselves have to be 1, with each other 0 (to 0.0001) */
            const Vec mx = _mm_shuffle_ps(nx, nx, _MM_SHUFFLE(3, 0, 2, 1)), my = _mm_shuffle_ps(ny, ny, _MM_SHUFFLE(3, 0, 2, 1)), mz = _mm_shuffle_ps(nz, nz, _MM_SHUFFLE(3, 0, 2, 1));
            const Wide wy = widen(ny), wz = widen(nz);
            const Vec same = mulAdd(wz, wz, wideMulAdd(wy, wy, widen(mul(nx, nx))));
            const Vec other = mulAdd(wz, widen(mz), wideMulAdd(wy, widen(my), widen(mul(nx, mx))));
            const Vec near = splat(9.99999975e-05f);
            const Vec good = _mm_and_ps(_mm_cmplt_ps(absolute(sub(same, one())), near), _mm_cmplt_ps(absolute(other), near));
            if ((_mm_movemask_ps(good) & 7) != 7) return false;
            if (position) storeVec(position, m.pos);
            storeMat4(rotation, Mat4{w0(mul(m.x, lane<0>(over))), w0(mul(m.y, lane<1>(over))), w0(mul(m.z, lane<2>(over))), _mm_setr_ps(0, 0, 0, 1)});
        } else {
            if (!numbers(length)) return false;
            if (position) storeVec(position, m.pos);
        }
        if (scaleOut) storeVec(scaleOut, flushed(length));
        return true;
    }
    if (position) storeVec(position, m.pos);
    return true;
}

}   /* namespace game */
