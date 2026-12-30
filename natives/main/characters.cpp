/* What the people in the street decide, and which parts of people, cars and things a view draws (the second half).
 *
 * Here and there in the city are spots where somebody may stop and do something: lean on a wall, look into a window, sit
 * down. A spot (its fields as far as they are used here):
 *   +0x14 its kind: +0xA0 how many it is kept for at least, +0xAC it gets out of use    +0xBC how far away it is seen
 *   +0x12C {who is there: one word for each place, 0 = free, how many places}           +0x140 when to look again where it is
 *   +0x150 where it is                +0x160 when it was used last                      +0x168 the next spot */
#include "frame_time.h"
#include "game_functions.h"
#include "scene_nodes.h"
#include "seen_space.h"
#include "trail.h"

namespace game {
namespace {

static const Addr kClock = 0x007BC650;                           /* +4 the time now */
static const Addr kTemporary = 0x00925944;                       /* the allocator for what lives only for a moment */
static const Addr kWalks = 0x009B6D48;                           /* loops over lists that must hear when a member moves */
constexpr float kDays = 0.000694444461f;                         /* the clock in the unit of the spots' ages */

PC_INLINE int32_t now() { return (int32_t)load32(kClock + 4); }
PC_INLINE float age(Addr spot) { return (float)(int32_t)((uint32_t)now() - load32(spot + 0x160)) * kDays; }

/* 00387640 a random number from 1 to most */
PC_INLINE int32_t randomTo(ppu_context* c, int32_t most, uint32_t from)
{
    c->gpr[3] = 1;
    c->gpr[4] = (uint64_t)(int64_t)most;
    callFunction(c, func_00387640, from);
    return (int32_t)c->gpr[3];
}

/* 002B70F8 used not long ago: then only now and then */
PC_INLINE bool restedEnough(ppu_context* c, Addr spot)
{
    const float a = age(spot);
    if (a >= 0.75f) return true;
    return randomTo(c, 7 - _mm_cvttss_si32(_mm_set_ss(a * fromBits(0x41155556))), 0x002B7170) == 1;
}
/* 002B6CF8, 002B6D98 is there a free place, or one that is this one's already? */
PC_INLINE bool hasPlace(Addr spot, Addr who)
{
    if ((int32_t)load32(load32(spot + 0x14) + 0xA0) <= 0) return true;
    const Addr places = load32(spot + 0x12C);
    const int32_t n = (int32_t)load32(spot + 0x130);
    bool free = false, own = false;
    for (int32_t k = 0; k < n; k++) {
        const Addr there = load32(places + 4u * (uint32_t)k);
        free |= there == 0;
        own |= there == who;
    }
    return free || own;
}

enum { kMostSpots = 2048 };
/* all spots, four side by side */
struct Spots {
    Vec x[kMostSpots / 4], y[kMostSpots / 4], z[kMostSpots / 4], reach[kMostSpots / 4];         /* reach: squared */
    Addr at[kMostSpots];
    int32_t count;

    void put(int32_t k, Addr spot, Vec place, float r)
    {
        at[k] = spot;
        ((float*)x)[k] = first(place);
        ((float*)y)[k] = first(lane<1>(place));
        ((float*)z)[k] = first(lane<2>(place));
        ((float*)reach)[k] = r * r;
    }
    /* which of the four from k * 4 on are near enough to a place? */
    uint32_t near(int32_t k, Vec px, Vec py, Vec pz) const
    {
        const Vec dx = _mm_sub_ps(x[k], px), dy = _mm_sub_ps(y[k], py), dz = _mm_sub_ps(z[k], pz);
        const Vec d2 = _mm_add_ps(_mm_add_ps(_mm_mul_ps(dx, dx), _mm_mul_ps(dy, dy)), _mm_mul_ps(dz, dz));
        return (uint32_t)_mm_movemask_ps(_mm_cmpnge_ps(d2, reach[k]));
    }
};
Spots s_spots;                                                   /* the main thread's */
Trail<4, 11> s_nextSpots;

/* where all of them are; where a spot is, is asked anew only every 72 ticks of the clock */
void gather(ppu_context* c, Addr list)
{
    int32_t n = 0;
    for (Addr spot = load32(list); spot && n < kMostSpots; spot = load32(spot + 0x168), n++) {
        const Addr later = s_nextSpots.visit(spot);
        prefetch(later + 0x140);
        prefetch(later + 0xBC);
        if (now() > (int32_t)load32(spot + 0x140)) {
            c->gpr[3] = spot;
            callFunction(c, func_00355188, 0x002B70B8);
            const uint32_t next = (uint32_t)now() + 72;
            storeVec(spot + 0x150, argVec(c, 2));
            store32(spot + 0x140, next);
        }
        s_spots.put(n, spot, loadVec(spot + 0x150), loadFloat(spot + 0xBC));
    }
    s_spots.count = n;
    for (; n & 3; n++) { s_spots.put(n, 0, zero(), 0.0f); }      /* (nothing is nearer than 0) */
}

/* the best spot for one of them, or 0 */
Addr choose(ppu_context* c, Addr who)
{
    c->gpr[3] = who;
    callFunction(c, func_00355188, 0x002BAAEC);
    const Vec place = argVec(c, 2), px = lane<0>(place), py = lane<1>(place), pz = lane<2>(place);
    const float none = -loadFloat(0x0078EDC0 + 0x28);            /* what an impossible one is worth */
    Addr best = 0;
    float worth = -1.0f;
    int32_t equals = 0;
    for (int32_t four = 0; four * 4 < s_spots.count; four++)
        for (uint32_t near = s_spots.near(four, px, py, pz); near; near &= near - 1) {
            const Addr spot = s_spots.at[four * 4 + __builtin_ctz(near)];
            if (!spot || !restedEnough(c, spot)) continue;
            if (load8(load32(spot + 0x14) + 0xAC) && age(spot) > 2.0f) continue;
            if (!hasPlace(spot, who)) continue;
            c->gpr[3] = spot;
            c->gpr[4] = who;
            callFunction(c, func_002BA6F8, 0x002BAC1C);
            const float v = (float)c->fpr[1];
            if (v == none) continue;
            const float w = __builtin_fabsf(v);
            if (__builtin_fabsf(w - worth) < 0.00100000005f) {   /* as good as the best: by lot */
                if (randomTo(c, ++equals, 0x002BAD54) == 1) best = spot;
            } else if (w > worth) {
                worth = w; best = spot; equals = 1;
            }
        }
    return best;
}

/* the first of a list becomes its last. The list: {first, last}; the links in a member: +0xF18 {next, the one before} */
void toTheEnd(ppu_context* c, Addr list, Addr who)
{
    enum : uint32_t { kNext = 0xF18, kBefore = 0xF1C };
    if (load32(kWalks)) {                                        /* a loop stands on it */
        c->gpr[3] = list;
        c->gpr[4] = who;
        callFunction(c, func_004BF510, 0x002BA984);
    }
    const Addr next = load32(who + kNext), before = load32(who + kBefore);
    if (before) store32(before + kNext, next); else store32(list, next);
    if (next) store32(next + kBefore, before); else store32(list + 4, before);
    store32(who + kBefore, 0);
    store32(who + kNext, 0);
    const Addr last = load32(list + 4);
    if (last) {
        store32(last + kNext, who);
        store32(who + kBefore, last);
    } else {
        store32(list, who);
    }
    store32(list + 4, who);
}

}   /* namespace */

/* 001F2AC0 a character's spot (character, spot): nothing to do if it is the one it has */
bool character_set_spot(ppu_context* c)
{
    return load32(argInt(c, 3) + 0xF14) == argInt(c, 4);
}

/* 002BA8B0 every frame (of 1/30 s: frame_time.h) a third of the people choose a spot, those whose last time is the longest ago
 * (the street's people: +8 the spots, +0x10 how many, +0x14 the people, +0x1C how many) */
bool characters_choose_spots(ppu_context* c)
{
    const Addr self = argInt(c, 3), people = self + 0x14;
    if (!mainThread(c) || (int32_t)load32(self + 0x10) > kMostSpots) return false;
    Rehearsal* const rehearsal = g_rehearsal;
    const int32_t third = ((int32_t)load32(self + 0x1C) + 2) / 3, turns = rehearsal ? third : frame_time_turns(third);
    if (turns <= 0 && !rehearsal) return true;                   /* (a frame shorter than the PS3's: none of them is due) */
    Suspended real;                                              /* what is asked of others only looks */
    c->gpr[3] = kTemporary;
    callFunction(c, func_00362588, 0x002BA91C);

    bool gathered = false;
    Addr who = 0;
    for (int32_t k = 0; k < turns; k++) {
        who = rehearsal && k ? load32(who + 0xF18) : load32(people);
        if (!rehearsal) toTheEnd(c, people, who);
        const Addr mind = load32(who + 0x350);
        if (!mind) continue;
        c->gpr[3] = mind;                                        /* does it care for spots at all? */
        c->gpr[4] = 276;
        callFunction(c, func_0026D120, 0x002BAA10);
        if (!(uint32_t)c->gpr[3]) continue;
        if (!gathered) { gather(c, self + 8); gathered = true; }
        const Addr spot = choose(c, who);
        if (rehearsal) {                                         /* a spot really taken or left changes the next one's choice */
            rehearsal->note(who, spot);
            if (load32(who + 0xF14) == spot) continue;
            rehearsal->partly = true;
            break;
        }
        if (load32(who + 0xF14) == spot) continue;
        c->gpr[3] = who;
        c->gpr[4] = spot;
        callFunction(c, func_001F2AC0, 0x002BAC94);
    }

    c->gpr[3] = kTemporary;
    callFunction(c, func_00362820, 0x002BACB8);
    return true;
}

/* ---- what a view draws ------------------------------------------------------------------------------------------
 * Every frame each object is asked for each view (the picture, the shadows' views) which of its parts are to be drawn.
 * An object's model (fields as far as they are used here):
 *   +0 its shape: +0x68 a sphere of four 16-bit floats       +4 its node             +0x50, +0x60 its box in the world
 *   +0x20 its parts, 32 bytes each (+0 0x40: hidden, +0x10 the part), +0xC or +0x24 how many, by +0x96
 *   +0x2E, +0x2F from which distance to which it is drawn    +0x92 in which views    +0x98 the box is right   +0x99 always drawn
 * A part: +4 its model, +0xC what it is (+0 a number, +6 in which views, +0xC, +0xD its distances, +0x28 its middle),
 *   +0x10 its piece (+0x14 the mesh: +0x78 the looks, +0x88 the materials; +0x18 which look), +0x14 its pose (partMatrix).
 * A look: 20 numbers of materials, 255 = none: 0..3 as usual, 4..6 as told, 7 the hero, 8 as a ghost, 16 for shadows.
 * A view: +0x284 its bits (1 the picture, 2 and 4 shadows), +0x2C0 it draws all, +0x2E0 its camera (+0x2A8 a factor for
 *   distances, +0x9B0 where it is), +0x380 what it draws, +0x800 the space it sees. */
namespace {

static const Addr kDistances = 0x0078AD80;                       /* the steps the distances are given in */
static const Addr kFlatter = 0x00786C30;                         /* 0.6: height counts less */
static const Addr kDepthLimit = 0x0078A840;
static const Addr kHeroOwner = 0x007CD4B0;                       /* +0x1A58 the hero */
enum : uint32_t { kPartSortKey = 0x00324160, kTakePart = 0x00332570, kTakePart28 = 0x00253A70 };

/* The space a view sees is cut by planes that stand in a tree (space +4 the first). A plane: +0 it, +0x10 what comes next
 * behind it (0 = nothing is seen there), +0x14 before it (0 = all is seen there). */
/* 00337878 is some of a sphere seen? -1 = not for this code. Where a plane cuts it, only the smaller sphere around the cut
 * goes on to the other side. */
PC_INLINE int sphereSeen(Addr space, Vec sphere)
{
    struct { Vec sphere; Addr plane; } open[kMostOpen];
    int n = 0;
    Addr at = load32(space + 4);
    if (!at) return -1;
    for (;;) {
        const Vec plane = loadVec(at);
        const float d = dot3f(plane, sphere) - first(lane<3>(plane)), r = first(lane<3>(sphere));
        if (0.0f - r > d) {
            if ((at = load32(at + 0x10)) != 0) continue;
            if (!n) return 0;
            n--;
            sphere = open[n].sphere;
            at = open[n].plane;
            continue;
        }
        const Addr before = load32(at + 0x14);
        if (!before) return 1;                                   /* (what the game would keep for later decides nothing any more) */
        if (!(d > r)) {
            const Vec cut = _mm_blend_ps(sub(sphere, mul(splat(d), plane)), splat(lengthOf(r * r - d * d)), 8);
            if (const Addr behind = load32(at + 0x10)) {
                if (n == kMostOpen) return -1;
                open[n].plane = behind;
                open[n].sphere = d > 0.0f ? cut : sphere;
                n++;
            }
            if (d < 0.0f) sphere = cut;
        }
        at = before;
    }
}

/* 00324160 the sort key of a part: 0, or for a material that is drawn from the back to the front (+0x328 = 4) its middle's
 * depth in the picture. false = no number */
PC_INLINE bool sortKey(Addr material, Addr part, uint32_t* key)
{
    *key = 0;
    if (load32(material + 0x328) != 4) return true;
    const Addr pose = load32(part + 0x14), middle = load32(part + 0xC) + 40;
    const Addr own = load32(pose + 8), owner = load32(pose + 0xC) & ~15u;
    /* only the third row of the product of both matrices: x, y, z and the place */
    const Vec row = mulAdd(loadVec(own + 32), splat(loadFloat(owner + 40)),
                           mulAdd(loadVec(own + 16), splat(loadFloat(owner + 24)), mul(loadVec(own), splat(loadFloat(owner + 8)))));
    const float turned = mulAdd(first(lane<2>(row)), loadFloat(middle + 8),
                                mulAdd(first(lane<1>(row)), loadFloat(middle + 4), first(row) * loadFloat(middle) + 0.0f));
    float depth = (first(lane<3>(row)) + loadFloat(owner + 56)) + turned;
    const float limit = loadFloat(kDepthLimit);
    if (UNLIKELY(depth != depth)) return false;
    if (depth > limit) depth = limit;
    if (depth < -limit) depth = -limit;
    const float scale = 1.0e6f / (limit + limit);
    *key = (uint32_t)_mm_cvttss_si64(_mm_set_ss(scale * (depth + limit))) + 1u;
    return true;
}

/* What a view draws stands in groups of the same piece, material and sort key, found through a table {how many rows, the
 * rows}. In a row: +0 the four words of the name mixed, +4 the name, +0x14 the group, +0x18 the next.
 * A group: +0x50 its last block of parts {the parts, how many: at most 8}. -> that block, or 0 */
PC_INLINE Addr lastBlock(Addr table, uint32_t piece, uint32_t second, uint32_t material, uint32_t key)
{
    const uint32_t rows = load32(table), mixed = piece ^ second ^ material ^ key;
    if (!rows) return 0;
    for (Addr e = load32(load32(table + 4) + mixed % rows * 4); e; e = load32(e + 0x18))
        if (load32(e) == mixed && load32(e + 4) == piece && load32(e + 8) == second && load32(e + 0xC) == material && load32(e + 0x10) == key)
            return load32(load32(e + 0x14) + 0x50);
    return 0;
}
/* false: a new group or a new block is needed (the game's own code makes it) */
PC_INLINE bool addPart(Addr drawn, uint32_t piece, uint32_t second, uint32_t material, uint32_t key, Addr part)
{
    const Addr block = lastBlock(drawn + 36, piece, second, material, key);
    if (!block) return false;
    const int32_t n = (int32_t)load32(block + 4);
    if (n > 7) return false;
    const Addr parts = load32(block);
    store32(block + 4, (uint32_t)n + 1);
    store32(parts + (uint32_t)n * 4, part);
    return true;
}

struct View {
    Addr at;
    uint32_t bits, take;                                         /* take: its method that takes a part */
    explicit View(Addr a) : at(a), bits(load32(a + 0x284)), take(method(a, 0x54).code) {}
    bool plain() const { return take == kTakePart || take == kTakePart28; }

    /* 00253A70, 00332570 */
    void draw(ppu_context* c, Addr material, uint32_t key, Addr piece, Addr part, uint32_t from) const
    {
        if (take == kTakePart28 && load32(material + 0x324) != 28) return;
        if (UNLIKELY(g_rehearsal != 0)) { g_rehearsal->note(material, part); g_rehearsal->note(piece, key); return; }
        if (LIKELY(plain()) && LIKELY(addPart(at + 0x380, piece, 0, material, key, part))) return;
        c->gpr[3] = at; c->gpr[4] = material; c->gpr[5] = key; c->gpr[6] = piece; c->gpr[7] = 0; c->gpr[8] = part;
        call(c, method(at, 0x54), from);
    }
};

/* the number of an object's class. Its method 8 gives the class, always the same for the same table of methods. */
PC_INLINE int32_t classNumber(ppu_context* c, Addr object)
{
    static struct { Addr methods; int32_t number; } s_known[64];
    const Addr methods = load32(object);
    auto& known = s_known[methods >> 3 & 63];
    if (LIKELY(known.methods == methods)) return known.number;
    c->gpr[3] = object;
    call(c, method(object, 8), 0x0014C7B0);
    known.number = (int32_t)load32(argInt(c, 3) + 4);
    known.methods = methods;
    return known.number;
}
/* may an object change how its parts look? */
PC_INLINE bool changesLooks(ppu_context* c, Addr object)
{
    if (!object) return false;
    const int32_t number = classNumber(c, object);
    return number > 4 && number <= 68;
}
/* 0027F0A8 what an object, or what it hangs on, says about the look of the parts of this number: the most important word
 * (+0x25C the first; +0x40 how important, +0x44 which parts, -1 = all, +0x4C the next), or 0 */
PC_INLINE Addr wordOnLook(Addr object, int32_t number)
{
    for (; object; object = load32(object + 0x1C)) {
        Addr best = 0;
        int32_t most = INT32_MIN;
        for (Addr w = load32(object + 0x25C); w; w = load32(w + 0x4C)) {
            const int32_t whose = (int32_t)load32(w + 0x44), important = (int32_t)load32(w + 0x40);
            if ((whose == -1 || whose == number) && important > most) { most = important; best = w; }
        }
        if (best || !load8(object + 0x264)) return best;
    }
    return 0;
}

/* 0014C6F0 one part, with each of its materials */
PC_INLINE void drawPart(ppu_context* c, const View& view, Addr part, Addr what, uint32_t givenKey)
{
    const Addr piece = load32(part + 0x10), mesh = load32(piece + 0x14), look = load32(mesh + 0x78) + load32(piece + 0x18) * 20;
    const Addr object = load32(load32(part + 4) + 4);
    const auto material = [&](uint8_t number) { return load32(load32(mesh + 0x88) + number * 4u); };
    uint32_t k = 0, end = 4;
    if (!(view.bits & 1)) {
        if (!(view.bits & 6) || (changesLooks(c, object) && load8(object + 0x28C))) return;
        const uint8_t number = load8(look + 16);
        if (number != 255) view.draw(c, material(number), givenKey, piece, part, 0x0014C920);
        return;
    }
    if (changesLooks(c, object)) {
        if (const Addr word = wordOnLook(object, (int32_t)load32(what))) { k = load8(word + 0x3D) ? 4 : 0; end = 7; }
        if (load8(object + 0x28C)) {
            k = 8; end = 9;
        } else if (load32(kHeroOwner + 0x1A58) == object) {
            const uint8_t number = load8(look + 7);
            if (number != 255) view.draw(c, material(number), givenKey, piece, part, 0x0014CAE8);
        }
    }
    for (; k < end; k++) {
        const uint8_t number = load8(look + k);
        if (number == 255) continue;
        const Addr m = material(number);
        const Method sort = method(m, 0xC);
        uint32_t key;
        if (LIKELY(sort.code == kPartSortKey)) {
            if (view.take == kTakePart28 && load32(m + 0x324) != 28) continue;       /* the view does not want it */
        }
        if (sort.code != kPartSortKey || UNLIKELY(!sortKey(m, part, &key))) {
            c->gpr[3] = m; c->gpr[4] = part;
            call(c, sort, 0x0014C9CC);
            key = argInt(c, 3);
        }
        view.draw(c, m, key ? key : givenKey, piece, part, 0x0014CA10);
    }
}

/* The objects come in nearly the same order every frame, and all their data lies apart. Remembered for each of them: which
 * one came some steps later, and the lines of memory it was drawn from. A wrong memory costs a useless prefetch. */
struct Drawn { Addr later, node, line[6]; };
enum { kDrawnBits = 11, kStepsAhead = 4 };
alignas(64) Drawn s_drawn[1 << kDrawnBits];
Addr s_lastDrawn[kStepsAhead];
uint32_t s_drawnStep;

PC_INLINE Drawn& drawnOf(Addr model) { return s_drawn[(model >> 4) * 2654435761u >> (32 - kDrawnBits)]; }
PC_INLINE Drawn& lookAhead(Addr model)
{
    Drawn& own = drawnOf(model);
    if (s_lastDrawn[(s_drawnStep - 1) % kStepsAhead] == model) return own;         /* the same one for the next view */
    Addr& oldest = s_lastDrawn[s_drawnStep++ % kStepsAhead];
    drawnOf(oldest).later = model;
    oldest = model;
    if (const Addr later = own.later) {
        prefetch(later);
        prefetch(later + 0x40);
        prefetch(later + 0x80);
        const Drawn& needed = drawnOf(later);
        if (needed.node) {
            prefetch(needed.node + 0x10);
            prefetch(needed.node + 0x60);
            prefetch(needed.node + 0x90);
            for (const Addr line : needed.line) if (line) prefetch(line);
        }
    }
    own.node = 0;
    memset(own.line, 0, sizeof own.line);
    return own;
}

/* from its distance on, up to its other distance? (squares; no number passes) */
PC_INLINE bool inReach(Addr from, float factor, float d2)
{
    const float nearest = loadFloat(kDistances + load8(from) * 4u) * factor, farthest = loadFloat(kDistances + 4 + load8(from + 1) * 4u) * factor;
    return !(nearest * nearest > d2) && !(farthest * farthest < d2);
}
PC_INLINE float fromHalf(uint16_t h)
{
    const uint32_t power = h >> 10 & 31;
    return fromBits((uint32_t)(h & 0x8000) << 16 | (power ? (power + 112) << 23 | (uint32_t)(h & 0x3FF) << 13 : 0));
}

/* is some of a model in the space the view sees, or no farther from it than `margin`? -1 = not for this code */
PC_INLINE int modelSeen(Addr model, Addr view, float margin = 0.0f)
{
    const Addr shape = load32(model) + 0x68;
    const float radius = fromHalf(load16(shape + 6));
    if (!(radius > 0.0f)) return boxSeen(view + 0x800, sub(loadVec(model + 0x50), splat(margin)), _mm_add_ps(loadVec(model + 0x60), splat(margin)));
    /* 003855F8 the sphere through the node's matrix, as large as its longest axis makes it */
    const Mat4 m = loadMat4(load32(model + 4) + 0xB0);
    const float x = dot3f(m.x, m.x), y = dot3f(m.y, m.y), z = dot3f(m.z, m.z), xy = x > y ? x : y;
    const Vec middle = transform(ready(m), m.pos, _mm_setr_ps(fromHalf(load16(shape)), fromHalf(load16(shape + 2)), fromHalf(load16(shape + 4)), 0));
    const Vec sphere = _mm_blend_ps(middle, splat(radius * lengthOf(xy > z ? xy : z) + margin), 8);
    if (!numbers(m) || !numbers(sphere)) return -1;
    return sphereSeen(view + 0x800, flushed(sphere));
}

}   /* namespace */

/* 00324160 (material, part) */
bool part_sort_key(ppu_context* c)
{
    uint32_t key;
    if (!sortKey(argInt(c, 3), argInt(c, 4), &key)) return false;
    returnAddr(c, key);
    return true;
}

/* 00337878 (space, v2 the sphere) */
bool sphere_is_seen(ppu_context* c)
{
    const Vec sphere = argVec(c, 2);
    const int seen = numbers(sphere) ? sphereSeen(argInt(c, 3), sphere) : -1;
    if (seen < 0) return false;
    returnInt(c, seen);
    return true;
}
/* 00337030 (space, box) */
bool box_is_seen(ppu_context* c)
{
    const Addr box = argInt(c, 4);
    const int seen = boxSeen(argInt(c, 3), loadVec(box), loadVec(box + 16));
    if (seen < 0) return false;
    returnInt(c, seen);
    return true;
}

/* 000B0880 a view takes a part (what it draws, {material, sort key}, {piece, 0}, {part}): here only into a group with room */
bool view_add_part(ppu_context* c)
{
    const Addr look = argInt(c, 4), piece = argInt(c, 5);
    return addPart(argInt(c, 3), load32(piece), load32(piece + 4), load32(look), load32(look + 4), load32(argInt(c, 6)));
}
/* for the check: the block such a call would write to, or 0 */
Addr view_part_block(const ppu_context* c)
{
    const Addr look = argInt(c, 4), piece = argInt(c, 5);
    const Addr block = lastBlock(argInt(c, 3) + 36, load32(piece), load32(piece + 4), load32(look), load32(look + 4));
    return block && (int32_t)load32(block + 4) <= 7 ? block : 0;
}

/* 00114F60 which parts of a model does a view draw? (model, view, a sort key for parts without one, the way: 0 as usual, 1 and 2
 * for special pictures) -> is it any? */
bool model_draw(ppu_context* c)
{
    const Addr model = argInt(c, 3), viewAt = argInt(c, 4);
    const uint32_t key = argInt(c, 5), way = argInt(c, 6);
    const uint64_t lr = c->lr;
    if (!mainThread(c)) return false;
    const bool picture = load32(viewAt + 0x284) & 1;
    if (UNLIKELY(g_poseRate != 0)) pose_view(viewAt, picture);
    Drawn& remembered = lookAhead(model);
    if (!(load16(model + 0x92) & load32(viewAt + 0x284) & 7)) { returnInt(c, 0); return true; }
    const View view(viewAt);
    if (UNLIKELY(g_rehearsal != 0) && (way || !view.plain())) return false;

    const bool always = load8(viewAt + 0x2C0) || load8(model + 0x99);
    const Addr camera = load32(viewAt + 0x2E0), node = load32(model + 4);
    remembered.node = node;
    float d2 = 0.0f, factor = 0.0f;
    if (!always) {                                               /* how far away: 00355188 is where its node is */
        c->gpr[3] = node;
        callFunction(c, func_00355188, 0x00115020);
        const Vec d = sub(argVec(c, 2), loadVec(camera + 0x9B0));
        const float x = first(d), y = first(lane<1>(d)), z = first(lane<2>(d)) * loadFloat(kFlatter);
        d2 = (x * x + y * y) + z * z;
        factor = loadFloat(camera + 0x2A8);
    }
    if (!load8(model + 0x98)) {
        c->gpr[3] = model;
        callFunction(c, func_00114BC0, 0x0011527C);
    }
    if (!always) {
        if (!inReach(model + 0x2E, factor, d2)) { returnInt(c, 0); return true; }
        const int seen = modelSeen(model, viewAt);
        if (seen < 0) {                                          /* nothing is drawn yet: the game's own code can start anew */
            c->gpr[3] = model; c->gpr[4] = viewAt; c->gpr[5] = key; c->gpr[6] = way;
            c->lr = lr;
            if (UNLIKELY(g_poseRate != 0)) pose_seen(node, VIEW_NEAR);
            return false;
        }
        if (!seen) {                                             /* will it be soon? Then its pose is made in every picture */
            if (UNLIKELY(g_poseRate != 0) && picture) {
                const float margin = pose_margin(node, lengthOf(d2));
                if (margin > 0.0f && modelSeen(model, viewAt, margin) != 0) pose_seen(node, VIEW_NEAR, d2 / (factor * factor));
            }
            returnInt(c, 0);
            return true;
        }
    }
    if (UNLIKELY(g_poseRate != 0)) pose_seen(node, picture ? VIEW_PICTURE : VIEW_SHADOW, always ? 0.0f : d2 / (factor * factor));

    const int32_t count = (int32_t)load32(model + (load8(model + 0x96) ? 0xC : 0x24));
    remembered.line[0] = load32(model + 0x20);
    int32_t lines = 1;
    bool any = false;
    for (int32_t i = 0; i < count; i++) {
        const Addr entry = load32(model + 0x20) + (uint32_t)i * 32;
        if (load8(entry) & 0x40) continue;
        const Addr part = load32(entry + 0x10), what = load32(part + 0xC);
        if (lines < 5) { remembered.line[lines] = part; remembered.line[lines + 1] = what; lines += 2; }
        if (!(load16(what + 6) & view.bits & 7)) continue;
        /* 001122A8 a part has distances of its own */
        if (!always && !load8(load32(part + 4) + 0x99) && !inReach(what + 0xC, factor, d2)) continue;
        if (LIKELY(way == 0)) {
            drawPart(c, view, part, what, key);
        } else if (way <= 2) {
            c->gpr[3] = part; c->gpr[4] = viewAt; c->gpr[5] = key;
            if (way == 1) callFunction(c, func_0014C340, 0x00115264); else callFunction(c, func_0014BD70, 0x00115384);
        } else {
            continue;
        }
        any = true;
    }
    returnInt(c, any);
    return true;
}

}   /* namespace game */
