/* Which things may touch: the boxes of all things in the touch world, sorted along the three axes.
 *
 * Every thing has two ends on each axis: where its box begins and where it ends. The game keeps the ends of an axis sorted, by
 * insertion: a begin that moves past an end (or the other way) is a pair of boxes that begins or stops to overlap. The pass runs
 * twice a frame over the ends of all things of the city, though only a few things moved. Here the few are noted where their new
 * ends are written (002075F0), and the pass looks at those places only. All ends are looked at (four at a time) when it is not
 * known which moved: the first time, after ends were added or taken away, or when more than kMost things moved.
 *
 * What stays with the game's code: the ends of new things (0020A340), making and ending a pair (00206DC0, 002077D8) and what
 * the things say to each other about it. The pairs come in the game's order. */
#include <stdio.h>

#include "game_functions.h"
#include "math3d.h"
#include "ps3emu/pc_stats.h"
#include "../spoons.h"

namespace game {
namespace {

/* The touch world: +100 / +284 .. lists, +220 three axes of 16 bytes {ends, how many}, +0x13C a box has changed, +320 how many
 * things were taken away. An end: +0 it is the greater one, +2 it is new, +4 where, +8 the thing. A thing: +0 and +16 its box,
 * +32 its sphere, +112 the places of its six ends (16 bits: axis 0 begin, end, axis 1 ..), +168 its owner, +172 its pairs */
enum : uint32_t { kEndBytes = 12, kAxes = 220, kChanged = 0x13C, kTakenAway = 320, kPlaces = 112, kOwner = 168, kPairs = 172, kThings = 284 };
static const Addr kPassNumber = 0x00787980 + 16;                 /* the number of this pass: a pair is asked about once in each */

PC_INLINE Addr axisEnds(Addr world, uint32_t axis) { return load32(world + kAxes + 16 * axis); }

/* ---- the things that moved since the ends were sorted ---- */
struct Moved {
    enum { kMost = 160 };
    Addr world;
    bool known;                                                  /* the ends are sorted but for these */
    int32_t ends, count;
    Addr thing[kMost];
} s_moved;
bool s_noting;                                                   /* 002075F0 runs here (it may be switched off by itself) */
bool s_elsewhere;                                                /* another thread moved a thing: the list is no longer trusted */

/* ---- one pair ------------------------------------------------------------------------------------------------- */

/* do two boxes overlap? (00381B88) */
PC_INLINE bool overlap(Addr a, Addr b)
{
    const Vec p = _mm_cmpgt_ps(loadVec(a + 16), loadVec(b)), q = _mm_cmpgt_ps(loadVec(b + 16), loadVec(a));
    return (_mm_movemask_ps(_mm_and_ps(p, q)) & 7) == 7;
}
/* a's owner is told or asked about b's */
PC_INLINE int32_t tell(ppu_context* c, Addr a, Addr b, uint32_t slot, uint32_t returnAddress)
{
    const Addr owner = load32(a + kOwner);
    c->gpr[4] = load32(b + kOwner);
    c->gpr[3] = owner;
    call(c, method(owner, slot), returnAddress);
    return (int32_t)c->gpr[3];
}
enum : uint32_t { kPairChanges = 0xC4, kNeverTouches = 0xD4, kOnlyNear = 0xD8 };

/* 002078F8 two things have come near each other, or gone apart */
__attribute__((noinline)) void pairChanged(ppu_context* c, Addr world, Addr a, Addr b, uint32_t pass)
{
    Addr pair = 0;                                               /* (00204EE8) the pairs of a: next, the pair, the other one */
    for (Addr p = load32(a + kPairs); p; p = load32(p))
        if (load32(p + 8) == b) { pair = load32(p + 4); break; }
    if (pair && load32(pair + 0x1C) == pass && pass != ~0u) return;
    bool meet = overlap(a, b);
    if (meet) {
        const int32_t x = tell(c, a, b, kNeverTouches, 0x00207A68), y = tell(c, b, a, kNeverTouches, 0x00207A98);
        meet = !((x > y ? x : y) & 1);
    }
    const auto call3 = [&](void (*f)(ppu_context*), uint32_t back) { c->gpr[3] = world; c->gpr[4] = a; c->gpr[5] = b; callFunction(c, f, back); };
    const auto call2 = [&](void (*f)(ppu_context*), uint32_t back) { c->gpr[3] = world; c->gpr[4] = pair; callFunction(c, f, back); };
    if (!meet) {
        if (!pair) return;
        tell(c, a, b, kPairChanges, 0x002079B0);
        tell(c, b, a, kPairChanges, 0x002079DC);
        if (load32(pair)) call3(func_002056E0, 0x002079FC);
        call2(func_002077D8, 0x00207A3C);
        return;
    }
    if (!pair) {
        call3(func_00206DC0, 0x00207C68);
        pair = argInt(c, 3);
    }
    const int32_t x = tell(c, a, b, kOnlyNear, 0x00207AE4), y = tell(c, b, a, kOnlyNear, 0x00207B14);
    const uint32_t near = (uint32_t)(x > y ? x : y) & 1;
    if (load8(pair + 0x24) != (near ^ 1)) {
        store8(pair + 0x24, (uint8_t)(near ^ 1));
        if (near) {
            tell(c, a, b, kPairChanges, 0x00207BF4);
            tell(c, b, a, kPairChanges, 0x00207C20);
            if (load32(pair)) { call3(func_002056E0, 0x00207C40); call2(func_0035A1D8, 0x00207C4C); }
        }
    }
    store32(pair + 0x1C, pass);
}

/* ---- the ends of one axis ------------------------------------------------------------------------------------- */

struct Axis {
    ppu_context* c;
    Addr world, ends;
    uint32_t axis, pass;
    int32_t count;

    float where(int32_t k) const { return loadFloat(ends + (uint32_t)k * kEndBytes + 4); }
    Addr place(Addr thing, uint8_t greater) const { return thing + kPlaces + 2 * (2 * axis + greater); }

    /* the end at i goes down to where it belongs (it is less than the one before it) */
    __attribute__((noinline)) void sink(int32_t i) const
    {
        const Addr from = ends + (uint32_t)i * kEndBytes;
        const float at = loadFloat(from + 4);
        int32_t k = i - 1;
        do {
            const Addr e = ends + (uint32_t)k * kEndBytes;
            if (load8(e) != load8(from)) pairChanged(c, world, load32(from + 8), load32(e + 8), pass);
            store16(place(load32(e + 8), load8(e)), (uint16_t)(k + 1));
        } while (--k >= 0 && where(k) > at);
        const Addr to = ends + (uint32_t)(k + 1) * kEndBytes;
        const uint32_t w0 = load32(from), w1 = load32(from + 4), w2 = load32(from + 8);
        for (Addr e = from; e != to; e -= kEndBytes) {
            store32(e, load32(e - 12)); store32(e + 4, load32(e - 8)); store32(e + 8, load32(e - 4));
        }
        store32(to, w0); store32(to + 4, w1); store32(to + 8, w2);
        store16(place(w2, (uint8_t)(w0 >> 24)), (uint16_t)(k + 1));
    }

    /* every end next to the one before it, four at a time -> the first from i on that is less, or the count */
    int32_t nextLess(int32_t i) const
    {
        const uint8_t* p = vm_base + ends + (size_t)i * kEndBytes;
        for (; i + 4 <= count; i += 4, p += 4 * kEndBytes) {
            const auto keys = [](const uint8_t* e) {
                const __m128i a = _mm_loadu_si128((const __m128i*)e), b = _mm_loadu_si128((const __m128i*)(e + 16)), d = _mm_loadu_si128((const __m128i*)(e + 32));
                const __m128i k = _mm_blend_epi16(_mm_blend_epi16(b, a, 0x0C), d, 0x30);             /* second, first, fourth, third */
                return _mm_castsi128_ps(_mm_shuffle_epi8(k, _mm_setr_epi8(7, 6, 5, 4, 3, 2, 1, 0, 15, 14, 13, 12, 11, 10, 9, 8)));
            };
            _mm_prefetch((const char*)p + 1024, _MM_HINT_T0);
            const int less = _mm_movemask_ps(_mm_cmplt_ps(keys(p), keys(p - kEndBytes)));
            if (UNLIKELY(less)) return i + __builtin_ctz((unsigned)less);
        }
        for (; i < count; i++) if (where(i) < where(i - 1)) return i;
        return count;
    }
    void sortAll() const
    {
        for (int32_t i = nextLess(1); i < count; i = nextLess(i + 1)) sink(i);
    }

    /* only around the ends of the things that moved. (An end that did not move and follows one that did not is in order.) */
    void sortMoved(const Moved& m) const
    {
        uint16_t at[2 * Moved::kMost], other[2 * Moved::kMost];
        uint32_t n = 0;
        for (int32_t k = 0; k < m.count; k++)
            for (uint32_t e = 0; e < 2; e++) {
                const uint16_t p = load16(m.thing[k] + kPlaces + 2 * (2 * axis + e));
                if (p < count) at[n++] = p;                      /* (a thing that is gone, or new, may say anything) */
            }
        if (n > 24) {                                            /* in the order of their places: by the low, then the high byte */
            for (uint32_t shift = 0; shift < 16; shift += 8) {
                uint16_t first[257] = {0};
                uint16_t *const from = shift ? other : at, *const to = shift ? at : other;
                for (uint32_t k = 0; k < n; k++) first[(from[k] >> shift & 255) + 1]++;
                for (uint32_t k = 0; k < 256; k++) first[k + 1] = (uint16_t)(first[k + 1] + first[k]);
                for (uint32_t k = 0; k < n; k++) to[first[from[k] >> shift & 255]++] = from[k];
            }
        } else
            for (uint32_t k = 1; k < n; k++) {
                const uint16_t p = at[k];
                uint32_t j = k;
                for (; j && at[j - 1] > p; j--) at[j] = at[j - 1];
                at[j] = p;
            }
        int32_t next = 1;                                        /* everything before it is in order */
        for (uint32_t k = 0; k < n; k++) {
            if (k + 4 < n) prefetch(ends + at[k + 4] * kEndBytes);
            int32_t i = at[k] > next ? at[k] : next;
            for (; i < count; i++) {
                if (where(i) < where(i - 1)) sink(i);
                else if (i > at[k]) { i++; break; }
            }
            next = i;
        }
    }
    bool sorted() const { return nextLess(1) == count; }
};

/* 00205798 the ends of things that are gone are taken out */
void takeOut(Addr world)
{
    if (!load32(world + kTakenAway)) return;
    for (uint32_t axis = 0; axis < 3; axis++) {
        const Addr head = world + kAxes + 16 * axis, ends = load32(head);
        const int32_t count = (int32_t)load32(head + 4);
        int32_t left = 0;
        for (int32_t k = 0; k < count; k++) {
            const Addr e = ends + (uint32_t)k * kEndBytes, thing = load32(e + 8);
            if (!thing) continue;
            if (left != k) {
                const Addr to = ends + (uint32_t)left * kEndBytes;
                store16(thing + kPlaces + 2 * (2 * axis + load8(e)), (uint16_t)left);
                store32(to, load32(e)); store32(to + 4, load32(e + 4)); store32(to + 8, thing);
            }
            left++;
        }
        store32(head + 4, (uint32_t)left);
    }
    store32(world + kTakenAway, 0);
}

}   /* namespace */

/* a thing's ends are where they may not belong any more (from the check, too, when the game's version of 002075F0 ran) */
void touch_thing_moved(const ppu_context* c, Addr world, Addr thing)
{
    Moved& m = s_moved;
    s_noting = true;
    if (UNLIKELY(!mainThread(c))) { s_elsewhere = true; return; }
    if (world != m.world || m.count >= Moved::kMost) m.known = false;
    else if (!m.count || m.thing[m.count - 1] != thing) m.thing[m.count++] = thing;
}

/* 002075F0 a thing's new box: the places of its ends (touch world, thing) */
bool ends_follow_box(ppu_context* c)
{
    const Addr world = argInt(c, 3), thing = argInt(c, 4);
    store8(world + kChanged, 1);
    bool moved = false;
    for (uint32_t axis = 0; axis < 3; axis++) {
        const Addr ends = axisEnds(world, axis);
        for (uint32_t e = 0; e < 2; e++) {
            const Addr at = ends + (uint32_t)((int16_t)load16(thing + kPlaces + 2 * (2 * axis + e)) * (int32_t)kEndBytes) + 4;
            const uint32_t now = load32(thing + 16 * e + 4 * axis);
            if (load32(at) == now) continue;
            store32(at, now);
            moved = true;
        }
    }
    if (moved) touch_thing_moved(c, world, thing);
    return true;
}

/* 0020A930 the ends are sorted, and who meets whom is told (touch world) */
bool world_sort_ends(ppu_context* c)
{
    const Addr world = argInt(c, 3);
    if (!load8(world + kChanged)) return true;
    const uint64_t back = c->lr;
    const bool gone = load32(world + kTakenAway) != 0;
    store8(world + kChanged, 0);
    takeOut(world);
    const int32_t count = (int32_t)load32(world + kAxes + 4);
    const Moved m = s_moved;                                     /* (what the things do while they are told is noted for the next pass) */
    s_moved.world = world; s_moved.known = false; s_moved.ends = count; s_moved.count = 0;
    if (count <= 3) return true;
    int32_t old = count;                                         /* the new ones stand behind the others */
    for (const Addr ends = axisEnds(world, 0); old > 0; old--) {
        const Addr isNew = ends + (uint32_t)(old - 1) * kEndBytes + 2;
        if (!load8(isNew)) break;
        store8(isNew, 0);
    }
    const uint32_t pass = load32(kPassNumber) + 1;
    store32(kPassNumber, pass);
    const bool few = s_noting && !s_elsewhere && m.known && m.world == world && m.ends == old && !gone && mainThread(c);
    s_moved.known = count == old && mainThread(c);
    for (uint32_t axis = 0; old > 0 && axis < 3; axis++) {
        const Axis a = {c, world, axisEnds(world, axis), axis, pass, old};
        if (few) {
            a.sortMoved(m);
            if (UNLIKELY(g_checking) && !a.sorted()) { fprintf(stderr, "[main1-check] world_sort_ends: axis %u is not in order\n", axis); a.sortAll(); }
        } else a.sortAll();
    }
    if (count == old) return true;
    c->gpr[3] = world;
    c->gpr[4] = (uint64_t)(int64_t)(int32_t)pass;
    c->gpr[5] = (uint64_t)(int64_t)old;
    c->gpr[6] = (uint64_t)(int64_t)(count - old);
    callFunction(c, func_0020A340, (uint32_t)back);
    return true;
}

/* ---- the things at a place ------------------------------------------------------------------------------------ */
namespace {

/* The PS3 has room for 512 surfaces near a shape; whatever comes after them is not touched, not hurt, not seen. Here the list gets twice
 * the room when it is full (PS3_PC_SPOONS, word `near`), four times at most: from the frame's memory, 16 KB in all for the longest. */
enum : int32_t { kMostFound = 512, kMostFoundHere = 2048 };
bool s_grows;
uint64_t *s_nearRoom, *s_nearMost;
__attribute__((constructor)) void beginNear()
{
    s_grows = spoons_word("near") != 0;
    s_nearRoom = pc_stat_slot("Room", "surfaces near a shape, places", "room of the list at most", PC_STAT_LEVEL);
    s_nearMost = pc_stat_slot("Room", "surfaces near a shape, most", "the longest list since the start", PC_STAT_LEVEL);
    pc_stat_set(s_nearRoom, s_grows ? kMostFoundHere : kMostFound);
}

/* room for what is found, from the frame's memory; what moved gets its box first */
PC_INLINE void beginSearch(ppu_context* c, Addr world, Addr list, uint32_t returnAddress, uint32_t boundsReturn)
{
    if (LIKELY(!g_rehearsal)) {
        static const Addr kFrameMemory = 0x00925944;
        store32(list + 12, kMostFound);
        StackFrame f(c, 16);
        const Addr want = f.room();
        store32(want, kMostFound * 4);                           /* {bytes, alignment} */
        store32(want + 4, 16);
        c->gpr[3] = kFrameMemory;
        c->gpr[4] = want;
        call(c, method(kFrameMemory, 0), returnAddress);
        store32(list, argInt(c, 3));
    }
    Suspended rehearsal;
    while (const Addr thing = load32(world + 292)) {             /* (00205B38) */
        c->gpr[3] = thing;
        callFunction(c, func_00204138, boundsReturn);
    }
}
/* a full list of n: twice the room for it */
__attribute__((noinline)) bool longerList(ppu_context* c, Addr list, int32_t n, uint32_t returnAddress)
{
    static bool said;
    const int32_t room = (int32_t)load32(list + 12);
    if (n < room) return true;
    if (!s_grows || g_checking || room < kMostFound || room * 2 > kMostFoundHere) {
        if (!said) {
            said = true;
            fprintf(stderr, "[spoons] more than %d surfaces near a shape: the rest is left out (said once)\n", n);
        }
        return false;
    }
    StackFrame f(c, 16);
    store32(f.room(), (uint32_t)room * 8);
    store32(f.room() + 4, 16);
    c->gpr[3] = 0x00925944;
    c->gpr[4] = f.room();
    call(c, method(0x00925944, 0), returnAddress);
    const Addr to = argInt(c, 3), from = load32(list);
    if (!to) return false;
    for (int32_t i = 0; i < n; i++) store32(to + 4 * i, load32(from + 4 * i));
    store32(list, to);
    store32(list + 12, (uint32_t)room * 2);
    return true;
}
/* Things (+136 the next one) and their surfaces (+128 the first, +148 the next one, +128 of a surface its sphere): those that are
 * near go into the list, in this order, if the caller's function has nothing against it */
template <class ThingNear, class SurfaceNear>
PC_INLINE void collect(ppu_context* c, Addr world, Addr wanted, uint32_t argument, Addr list, uint32_t returnAddress, ThingNear thingNear, SurfaceNear surfaceNear)
{
    for (Addr thing = load32(world + kThings), next; thing; thing = next) {
        next = load32(thing + 136);
        if (next) { prefetch(next); prefetch(next + 128); }
        if (!thingNear(thing)) continue;
        for (Addr s = load32(thing + 128); s; s = load32(s + 148)) {
            if (!surfaceNear(loadVec(s + 128))) continue;
            if (wanted) {
                Suspended rehearsal;
                c->gpr[3] = argument;
                c->gpr[4] = s;
                call(c, Method{load32(wanted), load32(wanted + 4)}, returnAddress);
                if (!(uint8_t)c->gpr[3]) continue;
            }
            if (UNLIKELY(g_rehearsal != 0)) {
                if (g_rehearsal->asked < kMostFound) g_rehearsal->note(0, s);
                continue;
            }
            const int32_t n = (int32_t)load32(list + 4);
            if (UNLIKELY(n >= kMostFound) && !longerList(c, list, n, returnAddress)) return;
            store32(list + 4, (uint32_t)n + 1);
            store32(load32(list) + (uint32_t)n * 4, s);
        }
    }
    if (UNLIKELY(load32(list + 4) > *s_nearMost) && !g_rehearsal) pc_stat_set(s_nearMost, load32(list + 4));
}

}   /* namespace */

/* 00208300 the surfaces in a box (touch world, .. v2, v3 two corners, r9 the caller's function or 0, r10 its argument; on the
 * stack the list {surfaces, how many, .., room}) */
bool world_find_in_box(ppu_context* c)
{
    const Addr world = argInt(c, 3), wanted = argInt(c, 9), list = load32(argInt(c, 1) + 0x74);
    const uint32_t argument = argInt(c, 10);
    const Vec p = argVec(c, 2), q = argVec(c, 3);
    if (!numbers(p, q)) return false;
    const Vec lo = _mm_min_ps(p, q), hi = _mm_max_ps(p, q);
    beginSearch(c, world, list, 0x002083C8, 0x00205B60);
    collect(c, world, wanted, argument, list, 0x00208464,
            [&](Addr t) { return (_mm_movemask_ps(_mm_and_ps(_mm_cmpgt_ps(loadVec(t + 16), lo), _mm_cmpgt_ps(hi, loadVec(t)))) & 7) == 7; },
            [&](Vec ball) {
                const Vec d = sub(ball, _mm_max_ps(lo, _mm_min_ps(hi, ball)));
                const float r = first(lane<3>(ball));
                return r * r > dot3f(d, d);
            });
    return true;
}

/* 00208E90 the surfaces in a sphere (touch world, .. v2 the sphere, r7 the caller's function or 0, r8 its argument, r9 the list) */
bool world_find_in_sphere(ppu_context* c)
{
    const Addr world = argInt(c, 3), wanted = argInt(c, 7), list = argInt(c, 9);
    const uint32_t argument = argInt(c, 8);
    const Vec ball = argVec(c, 2);
    const auto near = [&](Vec other) {
        const Vec d = sub(ball, other);
        const float r = first(lane<3>(add(ball, other)));
        return r * r > dot3f(d, d);
    };
    beginSearch(c, world, list, 0x00208F6C, 0x00205B60);
    collect(c, world, wanted, argument, list, 0x00209040, [&](Addr t) { return near(loadVec(t + 32)); }, near);
    return true;
}

}   /* namespace game */
