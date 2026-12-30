/* The names of the game's packages: which one is this?
 *
 * The program holds a list of 647 names (16-bit characters). Whenever a file of the city is opened, and for some of the
 * things in it, the game asks for the place of a name in that list and compares it with one name after the other, letter
 * by letter: nearly half of the main thread's own work while the city is read. Here the list goes into a table once. */
#include "game_functions.h"
#include <stdlib.h>

namespace game {

namespace {

enum : uint32_t { kNames = 647, kPlaces = 2048 };                /* a power of two, a good deal more than names */
enum : int32_t { kListInToc = 0x007845E0 - (int32_t)kToc, kList = 0x0076E668 - 0x00775DE4 };   /* 00397670: where the list's address stands */
enum : uint32_t { kReadOnlyEnd = 0x00718C48, kLongest = 512 };

struct NameTable {
    Addr list;
    uint16_t place[kPlaces];                                     /* number + 1; 0 = free */
};
NameTable* g_names;                                              /* made once, never changed after */

PC_INLINE uint32_t small(uint32_t letter) { return letter - 65u <= 25u ? letter + 32u : letter; }

/* false: longer than any name the game could have */
bool hashOf(Addr name, uint32_t& hash)
{
    uint32_t h = 2166136261u;
    for (uint32_t k = 0; k < kLongest; k++) {
        const uint32_t letter = small(load16(name + 2 * k));
        if (!letter) { hash = h ^ h >> 15; return true; }
        h = (h ^ letter) * 16777619u;
    }
    return false;
}

bool same(Addr a, Addr b)
{
    for (;; a += 2, b += 2) {
        const uint32_t x = small(load16(a));
        if (x != small(load16(b))) return false;
        if (!x) return true;
    }
}

const NameTable* makeTable(Addr list)
{
    NameTable* t = (NameTable*)calloc(1, sizeof(NameTable));
    if (!t) return 0;
    t->list = list;
    for (uint32_t i = 0; i < kNames; i++) {
        const Addr name = load32(list + 4 * i);
        uint32_t h;
        if (!name || name >= kReadOnlyEnd || !hashOf(name, h)) { free(t); return 0; }      /* not the list this was written for */
        uint32_t p = h & (kPlaces - 1);
        for (; t->place[p]; p = (p + 1) & (kPlaces - 1))
            if (same(load32(list + 4 * (t->place[p] - 1u)), name)) break;                    /* twice: the first one counts */
        if (!t->place[p]) t->place[p] = (uint16_t)(i + 1);
    }
    NameTable* before = 0;
    if (!__atomic_compare_exchange_n(&g_names, &before, t, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) { free(t); return before; }
    return t;
}

}   /* namespace */

/* 00195E68 name_find(name) -> its number in the list, or -1. Capital letters count as small ones. */
bool name_find(ppu_context* c)
{
    const Addr name = argInt(c, 3), list = load32(load32((Addr)c->gpr[2] + kListInToc) + kList);
    const NameTable* t = __atomic_load_n(&g_names, __ATOMIC_ACQUIRE);
    if (UNLIKELY(!t)) t = makeTable(list);
    if (UNLIKELY(!t || t->list != list)) return false;
    uint32_t h;
    if (UNLIKELY(!name)) { returnInt(c, -1); return true; }
    if (UNLIKELY(!hashOf(name, h))) return false;
    for (uint32_t p = h & (kPlaces - 1); t->place[p]; p = (p + 1) & (kPlaces - 1)) {
        const uint32_t i = t->place[p] - 1u;
        if (same(load32(list + 4 * i), name)) { returnInt(c, (int32_t)i); return true; }
    }
    returnInt(c, -1);
    return true;
}

}   /* namespace game */
