/* The once-a-frame update of an object: ask its method, or its animation, whether it is done; when it is, everything that
 * hangs on its joints follows them. The step of a scene node: its body moves it, its world matrix is made anew, and it is
 * decided whether it moves at all. And the pass over the world's own lists of things to update.
 *
 * A node's methods are called directly where they are the usual ones; a class with a method of its own keeps that. */
#include "frame_time.h"
#include "game_functions.h"
#include "pose_rate.h"
#include "scene_nodes.h"
#include "ps3emu/mover_lines.h"
#include "ps3emu/pc_city_inf1.h"
#include "../spu/kept_boxes.h"

namespace game {
namespace {

/* ---- what follows a joint ------------------------------------------------------------------------------------- */

/* One entry of a table kept in blocks of 128 entries of 72 bytes: +0 what it is, +24 a matrix of four rows of three numbers */
PC_INLINE Addr tableEntry(Addr table, int32_t index)
{
    return load32(load32(table) + (uint32_t)(index / 128) * 4) + (uint32_t)(index % 128) * 72;
}
/* 48 bytes, three numbers of each row */
PC_INLINE void storeRows(Addr to, Addr matrix)
{
    const uint8_t* const m = vm_base + (matrix & ~15u);
    if (LIKELY(plainPages(to, 48))) {
        const __m128 a = _mm_loadu_ps((const float*)m), b = _mm_loadu_ps((const float*)(m + 16));
        const __m128 d = _mm_loadu_ps((const float*)(m + 32)), e = _mm_loadu_ps((const float*)(m + 48));
        float* const out = (float*)(vm_base + to);               /* x x x y   y y z z   z w w w */
        _mm_storeu_ps(out, _mm_blend_ps(a, _mm_shuffle_ps(b, b, _MM_SHUFFLE(0, 0, 0, 0)), 8));
        _mm_storeu_ps(out + 4, _mm_shuffle_ps(b, d, _MM_SHUFFLE(1, 0, 2, 1)));
        _mm_storeu_ps(out + 8, _mm_blend_ps(_mm_shuffle_ps(e, e, _MM_SHUFFLE(2, 1, 0, 0)), _mm_shuffle_ps(d, d, _MM_SHUFFLE(2, 2, 2, 2)), 1));
        storedPages(to, 48);
        return;
    }
    for (uint32_t row = 0; row < 4; row++)
        for (uint32_t k = 0; k < 3; k++) store32(to + row * 12 + k * 4, load32((matrix & ~15u) + row * 16 + k * 4));
}

static const Addr kTables = 0x00914E80;                         /* two of them, at +12 and +68 */

/* the engine's table; and in it the marks for the still shadow maps (null: an engine without them) */
const pc_city_host* s_city;
mover_lines* s_shadowLines;
__attribute__((cold, noinline)) void findHost()
{
    const pc_city_host* const h = pc_city_host_table();
    if (h->size >= offsetof(pc_city_host, shadow_lines) + sizeof h->shadow_lines) s_shadowLines = h->shadow_lines;
    s_city = h;
}

PC_INLINE void attachmentFollow(Addr self)
{
    if (load8(self + 0x9B)) return;                              /* left alone */
    const uint8_t state = load8(self + 0x96);
    if (state) {
        if ((load8(self + 0x97) & 1) && state == 2) {
            const Addr matrix = jointMatrix(load32(self + 4), (int16_t)load16(self + 0x94));
            const int32_t index = (int32_t)load32(self + 0x44);
            if (UNLIKELY(!s_city)) findHost();
            const Addr one = tableEntry(kTables + 12, index);
            if (load8(one) == 11) {
                const pc_city_host* const city = s_city;
                uint8_t was[48];
                memcpy(was, vm_base + one + 24, 48);
                storeRows(one + 24, matrix);
                if ((city->level | g_kept_on) && memcmp(was, vm_base + one + 24, 48)) {
                    if (UNLIKELY(city->level != 0)) city->moved(self);      /* (the static city takes what stands still) */
                    kept_boxes_line(one - (uint32_t)index % 128 * 72, (uint32_t)index % 128);       /* (so does the scene walk) */
                }
            }
            const Addr two = tableEntry(kTables + 68, index);
            if (load8(two) == 11) {
                uint8_t was[48];
                memcpy(was, vm_base + two + 24, 48);
                storeRows(two + 24, matrix);
                mover_lines* const lines = s_shadowLines;
                if ((g_kept_on || (lines && lines->on)) && memcmp(was, vm_base + two + 24, 48)) {
                    kept_boxes_line(two - (uint32_t)index % 128 * 72, (uint32_t)index % 128);
                    if (lines) mover_lines_mark(lines, (uint32_t)index);           /* (and so do the still shadow maps) */
                }
            }
        }
        if (!load8(self + 0x9A)) return;
    }
    store8(self + 0x98, 0);
}

/* ---- surfaces that hang on joints ----------------------------------------------------------------------------- */

/* The surfaces of an owner: {the first, how many} at +24, 192 bytes each. A surface: +0 its matrix as last seen, +0x40 its
 * matrix now, +0x80 its sphere, +0x90 the thing whose bounds it is a part of, +0x9C -> +0x14 the node, +0xA0 its shape,
 * +0xA4 and +0xA8 the stamps of the node both were made at, +0xAC left alone, +0xAD the node's class wants to know */
enum { kSurfaceBytes = 192 };

struct Hung { Addr node, matrix; };
PC_INLINE Hung hung(Addr surface)
{
    const Addr node = load32(load32(surface + 0x9C) + 0x14);
    return Hung{node, jointMatrix(node, (int32_t)load32(load32(surface + 0xA0) + 0x64) >> 22)};
}

/* 0037EEE0 the length of a matrix' longest axis */
PC_INLINE float longestAxis(const Mat4& m)
{
    const float x = dot3f(m.x, m.x), y = dot3f(m.y, m.y), z = dot3f(m.z, m.z);
    const float xy = x > y ? x : y;
    return lengthOf(xy > z ? xy : z);
}

/* 00202D98 a surface follows its joint; false: not a number (nothing done) */
PC_INLINE bool surfaceFollow(ppu_context* c, Addr s)
{
    const Addr node = load32(load32(s + 0x9C) + 0x14);
    const uint32_t stamp = load32(node + 0xF0);
    if (load32(s + 0xA4) == stamp) return true;                  /* it has not moved */
    if (UNLIKELY(g_poseRate == 2)) pose_asked(node, (int32_t)load32(load32(s + 0xA0) + 0x64) >> 22, POSE_SURFACE);
    const Addr from = hung(s).matrix;
    const Mat4 m = loadMat4(from);
    const Vec ball = loadVec(load32(s + 0xA0));
    const Vec sphere = _mm_blend_ps(transform(ready(m), m.pos, ball), mul(splat(longestAxis(m)), lane<3>(ball)), 8);
    if (!numbers(sphere)) return false;
    copyMatrix(s + 64, from);
    store32(s + 0xA4, stamp);
    storeVec(s + 0x80, flushed(sphere));
    const Addr thing = load32(s + 0x90);
    if (thing && LIKELY(!g_rehearsal)) {                         /* its bounds have to be made anew */
        c->gpr[3] = thing;
        callFunction(c, func_001FFCC8, 0x00202F00);
    }
    return true;
}
PC_INLINE bool surfacesFollow(ppu_context* c, Addr owner)
{
    uint32_t at = 0;
    for (int32_t k = 0; k < (int32_t)load32(owner + 28); k++, at += kSurfaceBytes) {
        const Addr s = load32(owner + 24) + at;
        if (load8(s + 0xAC) || LIKELY(surfaceFollow(c, s))) continue;
        if (g_rehearsal) return false;
        c->gpr[3] = s;
        callFunction(c, func_00202D98, 0x00202F00);
    }
    return true;
}

/* ---- the object's animation ----------------------------------------------------------------------------------- */

/* 000285A0 -> 1: done. +0x694: its job runs */
PC_INLINE int32_t animationUpdate(ppu_context* c, Addr self)
{
    if (load8(self + 0x694)) {
        c->gpr[3] = self + 1668;
        if (UNLIKELY(g_checking)) callFunction(c, func_004015D8, 0x000285D4);      /* so that it is compared */
        else job_is_done(c);                                     /* (it never declines) */
        if ((uint8_t)c->gpr[3]) {
            store8(self + 0x694, 0);
            if (UNLIKELY(g_poseRate != 0)) pose_ready(load32(self + 0x614));
            return 1;
        }
    } else {
        const Addr owner = load32(self + 0x614);
        c->gpr[3] = owner;
        call(c, method(owner, 0x8C), 0x00028634);
        if (LIKELY(!g_poseRate) || !pose_leave(c, self, owner)) {        /* (somebody in no view may do without in this picture) */
            c->gpr[3] = self;
            callFunction(c, func_000282C8, 0x00028640);
            if (UNLIKELY(g_poseRate != 0)) pose_made(self, owner);
        }
        c->gpr[3] = self;
        callFunction(c, func_00023B00, 0x00028648);
    }
    return load8(self + 0x694) ^ 1;
}

/* ---- the step of a node --------------------------------------------------------------------------------------- */

/* virtual methods of a node by their place in the table, and the usual ones */
enum : uint32_t { kGetClass = 0x08, kGetPlaceAbove = 0x70, kStep = 0x74, kBodyStep = 0x78, kSetState = 0x80, kPlaced = 0x84, kFollow = 0x88, kBegin = 0x8C, kMakeMatrix = 0x90,
                  kFollowMore = 0xEC };
enum : uint32_t { kNodeAboveCode = 0x00354780, kNodeBodyStepCode = 0x00354418, kObjectBodyStepCode = 0x00280DC8, kNodeFollowCode = 0x00353868, kObjectFollowCode = 0x00280FB0,
                  kNodeBeginCode = 0x003546A0, kObjectBeginCode = 0x00280E28, kNodeMatrixCode = 0x00355420,
                  kBodyRestsCode = 0x00351360, kBodyMoveCode = 0x00351000 };
static const Addr kClock = 0x007BC650;                           /* +8 the seconds of this frame */

PC_INLINE void callMethod(ppu_context* c, Addr object, Method m, uint32_t returnAddress)
{
    c->gpr[3] = object;
    call(c, m, returnAddress);
}
/* a function of this folder run directly; through its hook where the check has to see it, and where it declines */
template <bool (*Pc)(ppu_context*)> PC_INLINE void run(ppu_context* c, void (*translated)(ppu_context*), Addr self, uint32_t returnAddress)
{
    c->gpr[3] = self;
    if (UNLIKELY(g_checking) || UNLIKELY(!Pc(c))) callFunction(c, translated, returnAddress);
}

/* the number of a node's class (0: none known). The method gives back a constant of its table's class: asked once for each table. */
PC_INLINE uint32_t classNumber(ppu_context* c, Addr node)
{
    static struct { Addr table, info; } s_known[256];
    const Addr table = load32(node);
    auto& k = s_known[(table >> 3 ^ table >> 11) & 255];
    if (LIKELY(k.table == table) && LIKELY(mainThread(c))) return load32(k.info + 4);
    const Method way = method(node, kGetClass);
    callMethod(c, node, way, 0x00354EC4);
    const Addr info = argInt(c, 3);
    if (mainThread(c) && way.code - 0x00397700u < 0x2B80u) k = {table, info};        /* (all of these give back a constant) */
    return load32(info + 4);
}

/* 00351928 where the body will be at the end of the frame, from a push in the space of the node's parent */
PC_INLINE bool bodyAdvance(Addr body, Vec push)
{
    const Node n = Node{load32(body + 4)};
    const Vec dt = splat(loadFloat(kClock + 8)), velocity = loadVec(body + 0x10);
    const Vec next = mulAdd(push, dt, velocity), way = mul(add(velocity, next), mul(dt, splat(0.5f))), place = add(n.placeInParent(), way);
    if (!numbers(next, place)) return false;
    storeVec(body + 0x30, flushed(next));
    storeVec(body + 0x50, flushed(place));
    return true;
}
/* 00351000 the body's step: +0x10 velocity and +0x20 spin, +0x30 and +0x40 the next ones, +0x50 and +0x60 the next place and rotation */
PC_INLINE void bodyStep(ppu_context* c, Addr body)
{
    const Method way = method(body, 0xC);
    if (UNLIKELY(way.code != kBodyMoveCode)) { callMethod(c, body, way, 0x0035473C); return; }
    const Addr node = load32(body + 4);
    const Method own = method(node, kBodyStep);
    c->gpr[4] = body;
    if (own.code == kNodeBodyStepCode || own.code == kObjectBodyStepCode) {
        const bool pushed = own.code == kObjectBodyStepCode && (int32_t)load32(node + 0x150) > 1;
        const Vec push = pushed ? loadVec(node + 288) : zero();
        const Node moved = Node{load32(body + 4)};
        if (moved.parentJointMatrix() || !bodyAdvance(body, w0(add(push, zero())))) {
            c->gpr[3] = body;
            returnVec(c, push);
            callFunction(c, func_003530A0, 0x00354444);
        }
        c->gpr[3] = body;
        returnVec(c, zero());
        callFunction(c, func_003524A8, 0x00354454);
    } else callMethod(c, node, own, 0x0035103C);
    storeVec(body + 0x20, loadVec(body + 0x40));
    storeVec(body + 0x10, loadVec(body + 0x30));
    const Node n = Node{load32(body + 4)};
    storeVec(n.at + 0x90, flushed(sub(loadVec(body + 0x50), w0(loadVec(n.pivotData() + 0x80)))));      /* (00353A00) */
    storeVec(n.at + 0x80, loadVec(body + 0x60));                                                        /* (00353610) */
}

PC_INLINE void makeMatrix(ppu_context* c, Addr node, uint32_t returnAddress)
{
    const Method way = method(node, kMakeMatrix);
    if (LIKELY(way.code == kNodeMatrixCode)) run<node_update_world_matrix>(c, func_00355420, node, returnAddress);
    else callMethod(c, node, way, returnAddress);
}
/* 003546A0 the plain step: the body moves the node, its world matrix is made anew */
PC_INLINE void nodeBegin(ppu_context* c, Addr node)
{
    const Addr body = load32(node + 0xF4);
    if (body && load32(node + 0xA8) == 1) bodyStep(c, body);
    makeMatrix(c, node, 0x003546FC);
}
/* 00280E28 an object's: before that its surfaces are remembered, and what follows it from outside (+0x148) is told how it moves */
PC_INLINE void objectBegin(ppu_context* c, Addr self)
{
    if (const Addr follower = load32(self + 0x148)) {
        run<surfaces_remember>(c, func_00202D00, self + 288, 0x00280E64);
        if (load32(follower + 0xA8) == self) {
            Vec velocity, spin;
            if (LIKELY(nodeVelocities(c, Node{self}, &velocity, &spin))) {
                storeVec(follower + 48, velocity);
                storeVec(follower + 64, spin);
            } else {
                c->gpr[3] = self;
                callFunction(c, func_00355280, 0x00280EAC);
                storeVec(follower + 48, argVec(c, 2));
                c->gpr[3] = self;
                callFunction(c, func_003582E0, 0x00280EC0);
                storeVec(follower + 64, argVec(c, 2));
            }
        }
    }
    nodeBegin(c, self);
}
/* the method at 0x8C, whichever it is -> its answer */
PC_INLINE int32_t begin(ppu_context* c, Addr node, uint32_t returnAddress)
{
    const Method way = method(node, kBegin);
    if (way.code == kObjectBeginCode) { objectBegin(c, node); return 1; }
    if (way.code == kNodeBeginCode) { nodeBegin(c, node); return 1; }
    callMethod(c, node, way, returnAddress);
    return (int32_t)c->gpr[3];
}

/* 00354D88 does the node move? +0xA8: 1 it does, 0 only its joints do, -1 nothing does */
PC_INLINE void decideState(ppu_context* c, Addr node)
{
    const auto bodyRests = [c, node](Addr body) {
        const Method way = method(body, 8);
        if (UNLIKELY(way.code != kBodyRestsCode)) { callMethod(c, body, way, 0x00354DDC); return (uint8_t)c->gpr[3] != 0; }
        const Vec v = loadVec(body + 0x10), w = loadVec(body + 0x20);
        const bool stands = !load8(body + 8) && dot3f(v, v) < 0.000625000044f && dot3f(w, w) < 6.24999941e-10f;
        /* at more than 30 frames a second a step may be too short to be seen: it has to stand for a PS3 frame (`rests` in frame_time.cpp).
         * +0xC is not used by the game (0x350F30 does not set it). Asked only of what is stepped: the others stand because nothing steps them */
        if (LIKELY(g_restsWhole) && load32(node + 0xA8) == 1 && LIKELY(!g_checking) && mainThread(c)) {
            if (stands) return frame_time_may_rest(body + 0xC);
            if (load32(body + 0xC)) store32(body + 0xC, 0);
        }
        return stands;
    };
    /* does what it hangs on move? -> the place of its state (+8), or 0 */
    const auto above = [c, node]() -> Addr {
        const Method way = method(node, kGetPlaceAbove);
        if (UNLIKELY(way.code != kNodeAboveCode)) { callMethod(c, node, way, 0x00354E6C); return argInt(c, 3); }
        const Addr p = load32(node + 0x1C);
        return p && load32(p + 0xA8) != ~0u ? p + 160 : 0;
    };
    const Addr body = load32(node + 0xF4);
    int32_t state = 1;
    if (!body || bodyRests(body)) {
        const Addr place = above();
        const int32_t enough = load32(node + 0x60) == ~0u;       /* on the parent itself: it has to move; on a joint of it: that is enough */
        if (!place || (int32_t)load32(place + 8) < enough) {
            const uint32_t kind = classNumber(c, node);
            const Addr animation = kind - 5u < 64u ? load32(node + 0x160) : 0;
            state = animation && load32(animation + 0x618) && load32(animation + 0x628) && load32(animation + 0x610) ? 0 : -1;      /* (00024018) */
        }
    }
    if ((int32_t)load32(node + 0xA8) == state) return;
    c->gpr[4] = (uint64_t)(int64_t)state;
    callMethod(c, node, method(node, kSetState), 0x00354E24);
}

/* 0031F6B8 an object is drawn into a view: what stands at it (+0x11C), then the lamps that hang on it (classes 113 .. 115), if the
 * view wants them. Most of what hangs on an object is something else: its class is looked at before it is asked for being shown. */
PC_INLINE void objectDraw(ppu_context* c, Addr self, Addr view)
{
    callMethod(c, self, method(self, 0x104), 0x0031F700);
    if (!(uint8_t)c->gpr[3]) return;
    c->gpr[3] = load32(self + 0x11C);
    c->gpr[4] = view;
    c->gpr[5] = c->gpr[6] = 0;
    callFunction(c, func_00114F60, 0x0028045C);
    if (!(load32(view + 0x284) & 1)) return;
    for (Addr child = load32(self + 0x110); child; child = load32(child + 0x20)) {
        if (LIKELY(classNumber(c, child) - 113u > 2u) || !shown(child)) continue;
        /* (0031BBC8) how bright: all lamps' share, times the animation's value for its joint */
        float bright = load8(self + 0x2B8) ? loadFloat(0x00569280 + 4 * load32(0x007D5F80 + 0x10C)) : loadFloat(0x0076BB90);
        const Addr joints = load32(self + 0x14) + 0x1F0;         /* {joint, number of the value}, how many */
        for (int32_t k = 0, n = (int32_t)load32(joints + 4); k < n; k++) {
            const Addr one = load32(joints) + 8 * (Addr)k;
            if (load32(one) != load32(child + 0x60)) continue;
            bright = bright * loadFloat(load32(load32(self + 0x160) + 0x640) + 4 * load32(one + 4));
            break;
        }
        c->gpr[3] = child;
        c->fpr[1] = bright;
        callFunction(c, func_002DA3C0, 0x0031F7D8);
    }
}

/* 00280FB0 an object that was put somewhere else follows at once, with everything on its joints and all objects that hang on it
 * (+0x110 the first, +0x118 what stands behind the last, +0x20 of each the next one) */
void objectFollow(ppu_context* c, Addr self)
{
    makeMatrix(c, self, 0x00353894);
    callMethod(c, self, method(self, kFollowMore), 0x00281000);
    const Addr animation = load32(self + 0x160);
    if (animation && load32(animation + 0x62C)) {
        c->gpr[4] = 0;
        callMethod(c, self, method(self, kPlaced), 0x00281144);
    }
    if (shown(self)) {
        run<attachment_follow>(c, func_00114250, load32(self + 0x11C), 0x00281108);
        run<surfaces_follow>(c, func_00202E98, self + 288, 0x00281118);
    }
    for (Addr link = self + 0x110;;) {
        const Addr child = load32(link);
        if (child == load32(self + 0x118)) return;
        link = child + 0x20;
        if (!child) continue;
        if (classNumber(c, child) - 4u > 100u) continue;
        const Method way = method(child, kFollow);
        if (way.code == kObjectFollowCode) objectFollow(c, child);
        else callMethod(c, child, way, 0x002810B8);
    }
}

}   /* namespace */

/* 00114250 what a joint carries gets its matrix (attachment) */
bool attachment_follow(ppu_context* c)
{
    attachmentFollow(argInt(c, 3));
    return true;
}

/* 00202D00 the matrices surfaces were last seen at (owner of the surfaces) */
bool surfaces_remember(ppu_context* c)
{
    const Addr owner = argInt(c, 3);
    uint32_t at = 0;
    for (int32_t k = 0; k < (int32_t)load32(owner + 28); k++, at += kSurfaceBytes) {
        const Addr s = load32(owner + 24) + at;
        if (load8(s + 0xAC)) continue;
        const Hung h = hung(s);
        const bool tell = load8(s + 0xAD) != 0;
        store32(s + 0xA8, load32(h.node + 0xF0));
        copyMatrix(s, h.matrix);
        if (!tell) continue;
        Suspended rehearsal;
        c->gpr[3] = h.node;
        c->gpr[4] = s;
        call(c, method(h.node, 0xCC), 0x00202948);
    }
    return true;
}

/* 00202E98 the surfaces of an owner follow their joints */
bool surfaces_follow(ppu_context* c) { return surfacesFollow(c, argInt(c, 3)); }

/* 00114BC0 the box around all parts of a thing: +32 {parts, how many}, 32 bytes each (thing) */
bool parts_update_bounds(ppu_context* c)
{
    static const Addr kMost = 0x0078EDE8;                        /* the largest number */
    const Addr self = argInt(c, 3), parts = load32(self + 32);
    const int32_t count = (int32_t)load32(self + 36);
    Vec lo = splat(loadFloat(kMost)), hi = splat(-loadFloat(kMost));
    for (int32_t k = 0; k < count; k++) {
        const Addr p = parts + (uint32_t)k * 32;
        if (load8(p) & 0x40) continue;
        const Addr part = load32(p + 0x10), box = load32(part + 0xC) + 16;
        Mat4 m;
        if (!partMatrix(part, &m)) return false;
        Vec a, b;
        BoxTurn(m).turn(loadPoint(box), loadPoint(box + 12), &a, &b);
        if (!numbers(a, b)) return false;
        lo = least(lo, a);
        hi = greatest(hi, b);
    }
    store8(self + 0x98, 1);
    storeVec(self + 0x50, lo);
    storeVec(self + 0x60, hi);
    return true;
}

/* 000285A0 an animation's step (animation) -> 1: done */
bool animation_update(ppu_context* c)
{
    returnInt(c, animationUpdate(c, argInt(c, 3)));
    return true;
}

/* 0027FDF0 an object's step in the pass (object) -> 1: done */
bool object_update(ppu_context* c)
{
    const Addr self = argInt(c, 3);
    const uint32_t other = load32(self + 0x258);
    const Addr animation = other ? 0 : load32(self + 0x160);
    int32_t done;
    if (animation) done = animationUpdate(c, animation);
    else if (LIKELY(!other)) done = begin(c, self, 0x0027FE44);
    else {
        callMethod(c, self, method(self, 0x9C), 0x0027FE44);
        done = (int32_t)c->gpr[3];
    }
    if (done == 1) {
        decideState(c, self);
        if (shown(self)) {
            if (UNLIKELY(g_checking)) {                          /* so that these two are compared */
                c->gpr[3] = load32(self + 0x11C);
                callFunction(c, func_00114250, 0x0027FED8);
                c->gpr[3] = self + 288;
                callFunction(c, func_00202E98, 0x0027FEE8);
            } else {
                attachmentFollow(load32(self + 0x11C));
                surfacesFollow(c, self + 288);
            }
        }
    }
    returnInt(c, done);
    return true;
}

/* 003546A0, 00280E28 the first part of a step, as other classes' methods call it (node) -> 1 */
bool node_begin(ppu_context* c) { nodeBegin(c, argInt(c, 3)); returnInt(c, 1); return true; }
bool object_begin(ppu_context* c) { objectBegin(c, argInt(c, 3)); returnInt(c, 1); return true; }
/* 00354D88 does it move? (node) */
bool node_decide_state(ppu_context* c) { decideState(c, argInt(c, 3)); return true; }
/* 00354F20 a node's whole step (node) -> what its method says */
bool node_step(ppu_context* c)
{
    const Addr node = argInt(c, 3);
    const int32_t done = begin(c, node, 0x00354F54);
    decideState(c, node);
    returnInt(c, done);
    return true;
}
/* 0031F6B8 (object, view) */
bool object_draw(ppu_context* c) { objectDraw(c, argInt(c, 3), argInt(c, 4)); return true; }
/* 00280FB0 (object) */
bool object_follow(ppu_context* c) { objectFollow(c, argInt(c, 3)); return true; }

/* 003243F8 the world's three lists of things that are updated every frame (world). A thing may leave its list, and take
 * others with it, while the list is walked: it leaves a 0, and the last one moves there. */
bool world_update_lists(ppu_context* c)
{
    const Addr world = argInt(c, 3), state = world + 0x10000;
    const Addr nowList = state - 0x4540, nowThing = state - 0x453C;
    const Addr others = load32((Addr)c->gpr[2] - (kToc - 0x00784478));
    store32(nowList, 0);
    for (uint32_t k = 0; k < 3; k++) {
        const Addr list = state - 17716 + 20 * k;                /* {things, how many} */
        for (int32_t i = 0; i < (int32_t)load32(list + 4);) {
            const Addr things = load32(list);
            Addr thing = load32(things + (uint32_t)i * 4);
            if (UNLIKELY(!thing)) {
                int32_t count = (int32_t)load32(list + 4);
                while (count > 0 && !load32(things + (uint32_t)(count - 1) * 4)) store32(list + 4, (uint32_t)--count);
                if (count <= i) break;
                thing = load32(things + (uint32_t)(count - 1) * 4);
                store32(things + (uint32_t)i * 4, thing);
                store32(thing + 4, (uint32_t)i);
                store32(list + 4, load32(list + 4) - 1);
            }
            if (i + 4 < (int32_t)load32(list + 4)) prefetch(load32(things + (uint32_t)i * 4 + 16));      /* (they lie anywhere) */
            i++;
            store32(nowThing, load32(thing + 4));
            c->gpr[3] = thing;
            call(c, method(thing, 8), 0x00324498);
        }
        if (k == 0) { c->gpr[3] = load32(others - 0x8000); callFunction(c, func_001DF328, 0x003245F8); }
        if (k == 1) { c->gpr[3] = load32(others - (0x00773D24 - 0x0076BD28)); callFunction(c, func_00181BD8, 0x00324614); }
        store32(nowList, k + 1);
    }
    store32(nowThing, 0xFFFFFFFFu);
    c->gpr[3] = world;
    callFunction(c, func_002BF550, 0x003245B0);
    c->gpr[3] = load32(others - (0x00773D24 - 0x0076BD2C));
    callFunction(c, func_0010E5F0, 0x003245BC);
    return true;
}

}   /* namespace game */
