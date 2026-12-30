/* What a character or a vehicle stands on.
 *
 * When two things come near each other in the once-a-frame pass (0020AB18), a character asks for each surface of the
 * other whether it is under its feet, a vehicle does so for each of its eight wheels: the surfaces' spheres first, then a
 * vertical line through the surface's tree of planes. A hit goes into a short list, the highest first. */
#include "ground_contacts.h"
#include "game_functions.h"
#include "plane_tree.h"

namespace game {
namespace {

/* only the first place where the segment goes in through a plane, out of the first two stretches */
struct FirstSurface {
    Vec in, plane;
    Addr planeAt;
    bool begin(int, const Stretch& x)                            /* -> true: enough */
    {
        in = x.in; plane = x.inPlane; planeAt = x.inPlaneAt;
        return planeAt != 0;
    }
    void longer(int, Vec, Vec, float, Addr) {}
};

/* ---- a list of contacts, the highest first -------------------------------------------------------------------- */

/* {the first entry, how many} at list + 16; at most eight of them. An entry:
 * +0 what was touched, +4 its node, +8 the surface, +0xC (16 bits) which plane, +0x10 the point, +0x20 the plane,
 * +0x30 the point in the space of the joint the surface hangs on */
enum { kEntryBytes = 64, kMostContacts = 8 };

PC_INLINE void copyEntry(Addr to, Addr from, bool whole)         /* (the 2 bytes at +0xE are no field: most copies leave them) */
{
    const uint32_t a = load32(from), b = load32(from + 4), k = load32(from + 8);
    const uint16_t plane = load16(from + 12), rest = load16(from + 14);
    const Vec p = loadVec(from + 16), q = loadVec(from + 32), r = loadVec(from + 48);
    store32(to, a); store32(to + 4, b); store32(to + 8, k); store16(to + 12, plane);
    if (whole) store16(to + 14, rest);
    storeVec(to + 16, p); storeVec(to + 32, q); storeVec(to + 48, r);
}
PC_INLINE void removeEntry(Addr entries, int32_t at, int32_t count)
{
    for (int32_t k = at + 1; k < count; k++) copyEntry(entries + (uint32_t)(k - 1) * kEntryBytes, entries + (uint32_t)k * kEntryBytes, false);
}
PC_INLINE Addr makeRoom(Addr entries, int32_t at, int32_t count)
{
    if (at != count) {
        copyEntry(entries + (uint32_t)count * kEntryBytes, entries + (uint32_t)(count - 1) * kEntryBytes, true);
        for (int32_t k = count - 1; k > at; k--) copyEntry(entries + (uint32_t)k * kEntryBytes, entries + (uint32_t)(k - 1) * kEntryBytes, false);
    }
    return entries + (uint32_t)at * kEntryBytes;
}

/* the game's version of one question */
void askGame(ppu_context* c, Addr list, Vec point, float least, float greatest, Surface s, Addr tree)
{
    c->gpr[3] = list;
    c->gpr[9] = s.at;
    c->gpr[10] = tree;
    setVec(c, 2, point);
    setVec(c, 3, _mm_setr_ps(least, greatest, greatest, greatest));
    callFunction(c, func_0011F230, 0x002AF40C);
}

/* a surface's matrices, made when the first line needs them and kept for the next ones */
struct Shared {
    SurfaceSpace space;
    bool known = false;
    const SurfaceSpace& of(Surface s)
    {
        if (!known) { space = SurfaceSpace(s.matrix()); known = true; }
        return space;
    }
};

/* false: not a number somewhere (nothing changed) */
PC_INLINE bool contact(ppu_context* c, Addr list, Vec point, float least, float greatest, Surface s, Addr tree, Shared& shared)
{
    if (!load32(tree + 0xC)) return true;                        /* no planes */
    /* the part of the line inside the surface's sphere */
    const Vec sphere = s.sphere(), d = sub(point, sphere), d2 = mul(d, d);
    const float radius = first(lane<3>(sphere));
    const float gap = (radius * radius - first(d2)) - first(lane<1>(d2));
    if (!(gap >= 0.0f)) return true;
    const float half = lengthOf(gap), dz = first(lane<2>(d));
    float lo = -half - dz, hi = half - dz;
    lo = lo < greatest ? lo : greatest; hi = hi < greatest ? hi : greatest;
    lo = lo > least ? lo : least; hi = hi > least ? hi : least;
    if (lo == hi) return true;

    /* the whole line in the surface's space */
    const SurfaceSpace& space = shared.of(s);
    if (!space.good()) return false;
    const Axes into = ready(space.back);
    const Vec up = _mm_setr_ps(0, 0, 1, 0);
    const Vec from = transform(into, space.back.pos, add(point, _mm_mul_ps(up, splat(greatest))));
    const Vec to = transform(into, space.back.pos, add(point, _mm_mul_ps(up, splat(least))));
    FirstSurface hit;
    const int n = traceSegment(tree, 0xFFFFFFFFu, from, to, 2, hit);
    if (n < 0) return false;
    if (n == 0 || !hit.planeAt) return true;

    /* back in the world */
    const Vec at = transform(ready(space.matrix), space.matrix.pos, w1(hit.in)), plane = space.planeInWorld(hit.plane);
    if (!numbers(at, plane)) return false;

    /* where the point is on what the surface hangs on */
    const Addr owner = load32(s.at + 0x9C), shape = s.shape(), node = load32(owner + 0x14);
    const Mat4 joint = loadMat4(load32(node + 0xF8) + (uint32_t)(((int32_t)load32(shape + 0x64) >> 22) + 1) * 64u);
    const Mat4 back = inverse(joint.x, joint.y, joint.z, joint.pos);
    const Vec local = transform(ready(back), back.pos, at);
    if (!numbers(local)) return false;

    /* into the list: once for each thing touched, the highest first */
    const Addr array = list + 16, entries = load32(array);
    int32_t count = (int32_t)load32(array + 4), place = 0;
    while (place < count && !(first(lane<2>(at)) > loadFloat(entries + (uint32_t)place * kEntryBytes + 24))) place++;
    const uint32_t what = load32(load32(owner + 0x28) + 0xA8);
    for (int32_t k = count - 1; k >= 0; k--) {
        if (load32(entries + (uint32_t)k * kEntryBytes) != what) continue;
        if (k < place) return true;                              /* it is there already, higher */
        removeEntry(entries, k, count);
        store32(array + 4, (uint32_t)--count);
        break;
    }
    if (count >= kMostContacts) store32(array + 4, (uint32_t)--count);
    const Addr e = makeRoom(entries, place, count);
    store32(array + 4, (uint32_t)count + 1);
    store32(e, what);
    store32(e + 8, s.at);
    store32(e + 4, node);
    storeVec(e + 16, flushed(at));
    storeVec(e + 32, flushed(plane));
    store16(e + 12, (uint16_t)((int32_t)(hit.planeAt - load32(shape + 0x30)) >> 4));
    storeVec(e + 48, flushed(local));
    if (place == 0 && LIKELY(!g_rehearsal)) {                    /* a new highest one */
        c->gpr[3] = list;
        callFunction(c, func_0011E850, 0x0011F7D4);
        shared.known = false;
    }
    return true;
}

}   /* namespace */

static void contactBelow(ppu_context* c, Addr list, Vec point, float least, float greatest, Surface s, Shared& shared)
{
    const Addr tree = s.shape() + 0x3C;
    if (UNLIKELY(g_rehearsal != 0)) { g_rehearsal->note(list, s.at); return; }
    if (UNLIKELY(!contact(c, list, point, least, greatest, s, tree, shared))) askGame(c, list, point, least, greatest, s, tree);
}
void contactBelow(ppu_context* c, Addr list, Vec point, float least, float greatest, Surface s)
{
    Shared once;
    contactBelow(c, list, point, least, greatest, s, once);
}

/* ---- the game's functions ------------------------------------------------------------------------------------- */

/* 00369118 a segment through a tree of planes (tree, end of its nodes, -, .., r9 = most records, r10 = records; v2, v3 its
 * ends) -> how many records */
bool tree_trace_segment(ppu_context* c)
{
    Records out = {argInt(c, 10)};
    const int most = (int32_t)argInt(c, 9);
    if (most < 0) return false;
    const int n = traceSegment(argInt(c, 3), argInt(c, 4), argVec(c, 2), argVec(c, 3), most, out);
    if (n < 0) return false;                                     /* (records written so far are written again) */
    returnInt(c, n);
    return true;
}

/* 0011F230 is a surface under a point? then into the list with it (list, .., r9 = surface, r10 = its tree; v2 = the point,
 * v3 = least and greatest height) */
bool contact_add_below(ppu_context* c)
{
    const Vec range = argVec(c, 3);
    if (!numbers(range)) return false;
    Shared once;
    return contact(c, argInt(c, 3), argVec(c, 2), first(range), first(lane<1>(range)), Surface{argInt(c, 9)}, argInt(c, 10), once);
}

/* the surfaces of a thing are a list from +0x80 on */
static const Addr kCharacterReach = 0x00789B74, kWheelReach = 0x0056947C;       /* {least, greatest} */

/* 002AF2F8 the surfaces under a character (character, thing) */
bool character_touch(ppu_context* c)
{
    const Addr self = argInt(c, 3), thing = argInt(c, 4);
    const Vec feet = loadVec(load32(self + 0xF8) + 0x70), sphere = loadVec(load32(self + 0x148) + 0x20);
    for (Surface s = {load32(thing + 0x80)}; s.at; s.at = s.next()) {
        if (LIKELY(!spheresMeet(sphere, s.sphere()))) continue;
        if (!(load32(s.shape() + 0x60) & 1)) continue;           /* not to stand on */
        contactBelow(c, self + 0x360, feet, loadFloat(kCharacterReach), loadFloat(kCharacterReach + 4), s);
    }
    return true;
}

/* 003305E0 the surfaces under a vehicle's wheels (vehicle, 0 = begin of a touch, thing) */
bool vehicle_touch(ppu_context* c)
{
    enum { kWheels = 8, kWheelBytes = 640 };
    const Addr self = argInt(c, 3), thing = argInt(c, 5);
    if (argInt(c, 4)) return true;
    const Addr other = load32(thing + 0xA8);
    if (other)                                                   /* what hangs on the vehicle itself does not carry it */
        for (Addr up = load32(other + 0x1C); ; up = load32(up + 0x1C)) {
            if (up == self) return true;
            if (!up) break;
        }
    if ((int32_t)load32(other + 0x150) > 0) return true;
    c->gpr[3] = other;
    call(c, method(other, 8), 0x0033070C);
    const int32_t kind = (int32_t)load32((Addr)c->gpr[3] + 4);
    if (kind == 28 || (kind > 19 && kind <= 25) || (kind > 55 && kind <= 58)) return true;

    const Vec sphere = loadVec(load32(self + 0x148) + 0x20);
    Vec wheel[kWheels], wheelX[2], wheelY[2];
    bool known = false;                                          /* the wheels' places: most things are out of reach */
    for (Surface s = {load32(thing + 0x80)}; s.at; s.at = s.next()) {
        if (LIKELY(!spheresMeet(sphere, s.sphere()))) continue;
        if (!(load32(s.shape() + 0x60) & 1)) continue;
        if (!known) {
            known = true;
            const Addr wheels = load32(self + 0x2E0);
            for (int k = 0; k < kWheels; k++) {
                const Node n = {load32(wheels + (uint32_t)(k * kWheelBytes) + 8)};
                if (!n.at) { wheel[k] = zero(); continue; }
                const Vec place = n.placeInParent();
                const Addr joint = n.parentJointMatrix();
                wheel[k] = place;
                if (joint) { const Mat4 m = loadMat4(joint); wheel[k] = transform(ready(m), m.pos, place); }
            }
            for (int k = 0; k < 2; k++) {
                const Vec *w = wheel + 4 * k, a = _mm_unpacklo_ps(w[0], w[1]), b = _mm_unpacklo_ps(w[2], w[3]);
                wheelX[k] = _mm_movelh_ps(a, b); wheelY[k] = _mm_movehl_ps(b, a);
            }
        }
        /* which wheels' vertical lines meet the surface's sphere at all? (as contact asks; the check wants to hear of all) */
        uint32_t wheels = 0xFF;
        if (LIKELY(!g_rehearsal)) {
            const Vec round = s.sphere(), radius = lane<3>(round), reach = mul(radius, radius);
            wheels = 0;
            for (int k = 0; k < 2; k++) {
                const Vec dx = sub(wheelX[k], lane<0>(round)), dy = sub(wheelY[k], lane<1>(round));
                const Vec gap = sub(sub(reach, mul(dx, dx)), mul(dy, dy));
                wheels |= (uint32_t)_mm_movemask_ps(_mm_cmpge_ps(gap, zero())) << (4 * k);
            }
        }
        Shared shared;
        for (; wheels; wheels &= wheels - 1) {
            const Addr w = load32(self + 0x2E0) + (uint32_t)__builtin_ctz(wheels) * kWheelBytes;
            if (load32(w + 8)) contactBelow(c, w + 96, wheel[__builtin_ctz(wheels)], loadFloat(kWheelReach), loadFloat(kWheelReach + 4), s, shared);
        }
    }
    return true;
}

}   /* namespace game */
