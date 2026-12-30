/* Which parts of the things that can break does a box touch? A blow, a shot, an explosion and a car ask it, each of all things that
 * have such parts, and nearly all of them are elsewhere.
 *
 * The work for one of them is a few dozen instructions; getting at it was slow: the record, the thing, its shape and its bone lie in
 * four or five places of the memory, and each is found out of the one before. The list stays the same from one question to the next.
 * So the places are kept, by place in the list, and fetched some records ahead; what is computed always comes from the list itself.
 *
 * LIMITS: 1,024 parts for one question; the game takes room for 256 and does not look, it wrote on behind it (PS3_PC_SPOONS, word `lists`). */
#include "game_functions.h"
#include "scene_nodes.h"
#include "../spoons.h"

namespace game {

namespace {

const Addr kScratchAt = 0x00766BF8;                              /* -> the memory for the length of a function */
enum : uint32_t {
    /* a record: +0 the thing, +4 its shape, +8 1 = to be looked at, +0x10 a byte for each part: gone, +0x14 the next record */
    kShape = 4, kActive = 8, kGone = 0x10, kNext = 0x14,
    /* a thing: +8 who refers to it, +0xA8 what it hangs on, +0xF8 its bones: 64 bytes each, the first is number -1 */
    kReferences = 8, kHangsOn = 0xA8, kBones = 0xF8, kState = 0x150,
    /* a shape: +0 its parts, +0x10 its groups and how many. A group: its bone, the end of its parts, its box; a part: its box at +0x10 */
    kGroups = 0x10, kGroup = 32, kPart = 40,
    kGames = 256, kHit = 12,
    kAhead = 6, kKept = 1024,                                    /* records */
};
const uint32_t s_most = spoons_word("lists") ? 1024 : kGames;

struct Places { Addr record, thing, shape, groups, bone; };
Places s_places[kKept];                                          /* only a guess what will be needed; nothing is read through it */

/* A box ready to be held against the game's, which are six floats in a row: least x y z, greatest x y z. */
struct Query {
    Vec most, least;                                             /* x y z _; _ x y z */
    Query(Vec lo, Vec hi) : most(hi), least(_mm_shuffle_ps(lo, lo, _MM_SHUFFLE(2, 1, 0, 0))) {}
    __attribute__((always_inline)) static Vec four(Addr a) { return _mm_castsi128_ps(swapWords(_mm_loadu_si128((const __m128i*)(vm_base + a)))); }
    __attribute__((always_inline)) bool touches(Addr box) const
    {
        return !(~_mm_movemask_ps(_mm_cmpgt_ps(most, four(box))) & 7) && !(~_mm_movemask_ps(_mm_cmpgt_ps(four(box + 8), least)) & 14);
    }
};

}   /* namespace */

/* 001C5E30 r3 -> the first record, r4 the box {least, greatest corner}, v2 a time by which the things are to be moved back (the box is made
 * longer by their way), r7 where the answer goes: {parts, how many, -, room}, a part = {thing, record, where its byte is} */
bool parts_in_box(ppu_context* c)
{
    const Addr out = argInt(c, 7), box = argInt(c, 4);
    const Vec time = argVec(c, 2), least = loadVec(box), greatest = loadVec(box + 16);
    const bool moving = (_mm_movemask_ps(_mm_cmpneq_ps(time, zero())) & 7) != 0;
    Addr record = load32(argInt(c, 3));

    StackFrame frame(c, 16);
    Addr hits = 0;
    uint32_t count = 0;
    if (LIKELY(!g_rehearsal)) {
        const Addr scratch = load32(kScratchAt);
        store32(frame.room(), s_most * kHit);
        store32(frame.room() + 4, 16);
        c->gpr[3] = scratch; c->gpr[4] = frame.room();
        call(c, method(scratch, 0), 0x001C5F54);
        hits = argInt(c, 3);
        store32(out, hits);
        store32(out + 12, kGames);
    }
    for (uint32_t i = 0; record; i++) {
        Places* const kept = i < kKept ? &s_places[i] : 0;
        if (i + kAhead < kKept) {
            const Places& p = s_places[i + kAhead];
            prefetch(p.record);
            prefetch(p.thing + kHangsOn); prefetch(p.thing + kBones); prefetch(p.thing + kState);
            prefetch(p.shape); prefetch(p.groups); prefetch(p.bone);
        }
        const Addr self = record, thing = load32(self);
        record = load32(self + kNext);
        if (!load8(self + kActive)) {
            if (kept) *kept = Places{self, 0, 0, 0, 0};
            continue;
        }
        const Addr shape = load32(self + kShape), groups = load32(shape + kGroups), bones = load32(thing + kBones) + 64;
        const int32_t groupCount = (int32_t)load32(shape + kGroups + 4);
        if (kept) *kept = Places{self, thing, shape, groups, groupCount > 0 ? bones + load32(groups) * 64 : 0};
        if ((int32_t)load32(thing + kState) > 1 && load32(thing + kHangsOn) != 0xFFFFFFFFu) continue;

        Vec from = least, to = greatest;
        if (UNLIKELY(moving)) {
            c->gpr[3] = thing;
            callFunction(c, func_00355280, 0x001C5FD0);          /* how fast it moves */
            const Vec back = mul(negate(time), argVec(c, 2));
            from = add(from, _mm_min_ps(back, zero()));
            to = add(to, _mm_max_ps(back, zero()));
        }
        uint32_t turnedFor = 0;
        Query query(zero(), zero());
        for (int32_t g = 0; g < groupCount; g++) {
            const Addr group = groups + (uint32_t)g * kGroup;
            const uint32_t bone = load32(group);
            if (!g || bone != turnedFor) {                       /* the box in the bone's own space, and a box around that */
                const Mat4 m = loadMat4(bones + bone * 64);
                Vec lo, hi;
                BoxTurn(inverse(m.x, m.y, m.z, m.pos)).turn(from, to, &lo, &hi);
                query = Query(lo, hi);
                turnedFor = bone;
            }
            if (LIKELY(!query.touches(group + 8))) continue;
            const Addr gone = load32(self + kGone), parts = load32(shape);
            for (int32_t p = g ? (int32_t)load32(group - kGroup + 4) : 0, end = (int32_t)load32(group + 4); p < end; p++) {
                if (load8(gone + (uint32_t)p) || !query.touches(parts + (uint32_t)p * kPart + 16)) continue;
                if (UNLIKELY(g_rehearsal != 0)) { g_rehearsal->note(0, gone + (uint32_t)p); continue; }
                if (UNLIKELY(count == s_most)) return true;
                const Addr hit = hits + count * kHit;
                store32(out + 4, ++count);
                store32(hit, thing);
                store32(hit + 4, 0);
                store32(hit + 8, 0);
                c->gpr[3] = thing + kReferences; c->gpr[4] = hit;        /* the thing knows who refers to it */
                callFunction(c, func_0037CC78, 0x001C636C);
                store32(hit + 4, self);
                store32(hit + 8, gone + (uint32_t)p);
            }
        }
    }
    return true;
}

}   /* namespace game */
