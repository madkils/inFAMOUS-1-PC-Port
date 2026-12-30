/* The way from one face of the floor to another (001D8140): who walks somewhere asks for it.
 *
 * The floor is made of areas out of flat faces; a face knows its neighbours and what the step there costs, and an area's border
 * faces are linked to those of other areas. The search goes on from the face for which the way so far and the straight line to the
 * goal are shortest together, until that face is the goal.
 *
 * WHAT IS DIFFERENT FROM THE PS3 (PS3_PC_SPOONS, word `paths`; without it the PS3's numbers)
 *   - It looks at up to kPlaces faces, not at 512. The PS3 then stops to look further and hands out a straight line to the goal,
 *     through whatever is between. Searches with fewer faces have the same result.
 *   - A way with more than kPoints faces keeps its beginning. The PS3 keeps its end, so that whoever walks it sets out for a place
 *     in the middle, and with the most it hands out (126) the caller's list of 128 can become two places too long.
 *   - A link into an area that is not loaded is no way.
 *
 * Declined, nothing written: another thread, a search memory for other areas, a place that is not loaded or no number. */
#include <stdio.h>

#include "game_functions.h"
#include "math3d.h"
#include "ps3emu/pc_stats.h"
#include "../spoons.h"

namespace game {
namespace {

/* the search's own memory in the game: +0x4C the areas, +0x4BD4 how many faces the last search has looked at (read by the probe) */
const Addr kSearch = 0x00766EF0;
enum : uint32_t { kAreas = 0x4C, kSeen = 0x4BD4 };

/* The areas by number: +0x48 a list out of pieces: +4 how many are in the first piece, +0xC in each other one, +0x18 bytes of an entry,
 * +0x24 the pieces, +0x28 how many of these, +0x34 the first number.
 * An entry: +4 the area (0: not loaded), +8 what hangs together with it, +0x10 its links {other area, face, face there, cost: 16 bits
 * each}, +0x14 how many.
 * An area: +0x14 its form, +0xB0 its matrix. A form: +0x90 the middles of the faces (x, y, z, number of the face's first neighbour), +0xA0
 * the neighbours {face, cost: 16 bits each}, +0xC8 {first, behind the last} of the border faces */
enum : uint32_t { kPieces = 0x48, kFaces = 0x90, kNeighbours = 0xA0, kBorder = 0xC8 };

Addr entryOf(Addr areas, uint32_t id)                            /* 0037DEB8 */
{
    const Addr list = areas + kPieces;
    const int32_t n = ((int32_t)id >> 16) - (int32_t)load32(list + 0x34);
    const int32_t pieces = (int32_t)load32(list + 0x28), first = (int32_t)load32(list + 4), each = (int32_t)load32(list + 0xC);
    if (n < 0 || !pieces) return 0;
    const Addr piece = load32(list + 0x24);
    const uint32_t size = load32(list + 0x18);
    if (n < first) return load32(piece) + (uint32_t)n * size;
    if (each <= 0) return 0;
    const int32_t k = (n - first) / each + (first != 0);
    return k < pieces ? load32(piece + 4 * (uint32_t)k) + (uint32_t)((n - first) % each) * size : 0;
}

struct Face {
    Addr entry, area, form, at;
    bool find(Addr areas, uint32_t id)
    {
        entry = entryOf(areas, id);
        area = entry ? load32(entry + 4) : 0;
        if (UNLIKELY(!area)) return false;
        form = load32(area + 0x14);
        at = load32(form + kFaces) + 16 * (uint32_t)(int32_t)(int16_t)id;
        return true;
    }
    Vec middle() const                                           /* 001D6CD8 */
    {
        const Mat4 m = loadMat4(area + 0xB0);
        return transform(ready(m), m.pos, loadPoint(at));
    }
};

enum { kPlaces = 4096, kPs3Places = 512, kPoints = 124, kSlots = 4 * kPlaces };

struct Search {
    struct Place { uint32_t id, way, rest; int32_t from, heap; };   /* heap: where in the heap; -1: done */
    struct Slot { uint32_t serial, place; };
    Place place[kPlaces];
    int32_t heap[kPlaces];
    Slot slot[kSlots];
    uint32_t serial;
    int32_t places, open;
    Addr areas;
    Vec goal;
    bool good;

    uint32_t whole(int32_t p) const { return place[p].way + place[p].rest; }
    void put(int32_t h, int32_t p) { heap[h] = p; place[p].heap = h; }
    void up(int32_t p)                                           /* 001D34B8 */
    {
        const uint32_t f = whole(p);
        int32_t h = place[p].heap;
        for (; h > 0; h = (h - 1) / 2) {
            const int32_t above = heap[(h - 1) / 2];
            if (whole(above) <= f) break;
            put(h, above);
        }
        put(h, p);
    }
    int32_t take()                                               /* 001D3668, 001D34C8 */
    {
        const int32_t best = heap[0], p = heap[--open];
        place[best].heap = -1;
        if (best == p) return best;
        const uint32_t f = whole(p);
        int32_t h = 0;
        for (int32_t k; (k = 2 * h + 1) < open; h = k) {
            if (k + 1 == open) {
                if (whole(heap[k]) >= f) break;
            } else {
                const uint32_t a = whole(heap[k]), b = whole(heap[k + 1]);
                if (f <= a && f <= b) break;
                if (a >= b) k++;
            }
            put(h, heap[k]);
        }
        put(h, p);
        return best;
    }
    /* the place of a face, with a new one at the end of the heap; -1: it is done, or no way */
    int32_t at(uint32_t id)                                      /* 001D6F08 */
    {
        uint32_t s = (id * 2654435761u) >> 18;
        static_assert(kSlots == 1 << 14, "the shift goes with the number of slots");
        for (; slot[s].serial == serial; s = (s + 1) & (kSlots - 1)) {
            const int32_t p = (int32_t)slot[s].place;
            if (place[p].id == id) return place[p].heap < 0 ? -1 : p;
        }
        Face face;
        if (UNLIKELY(!face.find(areas, id))) return -1;
        const Vec d = sub(face.middle(), goal);
        const float far = lengthOf(dot3f(d, d));
        if (UNLIKELY(!(far < 1.0e9f))) { good = false; return -1; }
        const int32_t p = places++;
        place[p] = Place{id, ~0u, (uint32_t)(int32_t)far, -1, open};
        heap[open++] = p;
        slot[s] = Slot{serial, (uint32_t)p};
        return p;
    }
    void step(int32_t from, uint32_t id, uint32_t cost)
    {
        const int32_t p = at(id);
        const uint32_t way = place[from].way + cost;
        if (p < 0 || place[p].way <= way) return;
        place[p].way = way;
        place[p].from = from;
        up(p);
    }
    /* -> the goal's place; -1: there is no way, or it was not found within `most` places */
    int32_t run(uint32_t start, uint32_t end, int32_t most)
    {
        if (UNLIKELY(!++serial)) { memset(slot, 0, sizeof slot); serial = 1; }
        places = open = 0;
        const int32_t first = at(start);
        if (first < 0) { good = false; return -1; }
        place[first].way = 0;
        up(first);
        while (open) {
            const int32_t p = take();
            const uint32_t id = place[p].id;
            if (id == end) return p;
            Face f;
            if (UNLIKELY(!f.find(areas, id))) { good = false; return -1; }
            const Addr neighbours = load32(f.form + kNeighbours);
            for (int32_t k = (int32_t)load32(f.at + 0xC), last = (int32_t)load32(f.at + 0x1C); k < last && places < most; k++) {
                const Addr n = neighbours + 4 * (uint32_t)k;
                step(p, (id & 0xFFFF0000u) | load16(n), load16(n + 2));
            }
            const Addr border = load32(f.form + kBorder);
            const int32_t face = (int16_t)id;
            if (!border || (int16_t)load16(border) > face || (int16_t)load16(border + 2) <= face) continue;
            const Addr links = load32(f.entry + 0x10);
            for (int32_t k = 0, all = (int32_t)load32(f.entry + 0x14); k < all && places < most; k++) {
                const Addr n = links + 8 * (uint32_t)k;
                if ((int16_t)load16(n + 2) == face) step(p, (uint32_t)load16(n) << 16 | load16(n + 4), load16(n + 6));
            }
        }
        return -1;
    }
} s_search;

bool s_room;
uint64_t* s_seen;

__attribute__((constructor)) void begin()
{
    s_room = spoons_word("paths") != 0;
    s_seen = pc_stat_slot("Room", "paths, places", "faces of the floor one search may look at (the PS3: 512)", PC_STAT_LEVEL);
}

}   /* namespace */

/* 001D8140 (the areas, start, goal, room, the list) -> how many faces are in the list, the first and the last with them */
bool path_search(ppu_context* c)
{
    const Addr areas = argInt(c, 3), out = argInt(c, 7), memory = load32(kSearch);
    const uint32_t start = argInt(c, 4), end = argInt(c, 5);
    int32_t room = (int32_t)argInt(c, 6);
    if (UNLIKELY(!mainThread(c) || areas != memory + kAreas || room > 1024)) return false;
    Face from, to;
    if (UNLIKELY(!from.find(areas, start) || !to.find(areas, end))) return false;
    Search& s = s_search;
    const bool more = s_room && !g_checking;
    int32_t found = -1;
    s.areas = areas;
    s.goal = to.middle();
    s.good = true;
    if (load32(from.entry + 8) == load32(to.entry + 8)) {
        found = s.run(start, end, more ? kPlaces : kPs3Places);
        if (UNLIKELY(!s.good)) return false;
        store32(memory + kSeen, (uint32_t)s.places);
        pc_stat_set(s_seen, more ? kPlaces : kPs3Places);
        static bool said;
        if (UNLIKELY(more && s.places == kPlaces && !said)) {
            said = true;
            fprintf(stderr, "[spoons] paths: %d faces were not enough for one search (said once)\n", kPlaces);
        }
    }
    if (found < 0) {                                             /* straight on */
        store32(out, start);
        if (start != end) store32(out + 4, end);
        returnInt(c, start != end ? 2 : 1);
        return true;
    }
    int32_t length = 0;
    for (int32_t p = found; p >= 0; p = s.place[p].from) length++;
    if (more && room > kPoints) room = kPoints;
    if (room < 0) room = 0;
    const int32_t n = length < room ? length : room;
    int32_t skip = more ? length - n : 0;                        /* (from the goal's side) */
    for (int32_t p = found, k = n; k > 0; p = s.place[p].from) {
        if (skip > 0) { skip--; continue; }
        store32(out + 4 * (uint32_t)--k, s.place[p].id);
    }
    returnInt(c, n);
    return true;
}

}   /* namespace game */
