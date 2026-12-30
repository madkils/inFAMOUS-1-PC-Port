/* The way over the floor, next to the translated one: random floors out of areas with a grid of faces each, some steps missing or going
 * one way only, areas linked at their borders. With the PS3's numbers both must give the same list, also when 512 places are not enough
 * and when the way is longer than the list. With the PC's, a large floor: each step of the way must be a step there is. */
// pc: path_search.cpp
// translated: 001D8140 001D6CD8 001D3AA8 004A0F88 001D6F08 001D3370 0037DEB8 001D34B8 001D3668 001D34C8 001D3118 001D3140 001D33B8 001D6DC8
#include "translated_harness.h"

using namespace harness;
namespace game { bool path_search(ppu_context*); extern bool g_checking; }
extern "C" uint64_t* pc_stat_slot(const char*, const char*, const char*, int) { static uint64_t slot; return &slot; }

enum { kAreas = 12, kFirst = 100 };                              /* the areas' numbers begin at 100 */
static int s_wide, s_high, s_across, s_unloaded;                 /* faces in an area, areas in a row; some areas are not there */
static Addr s_memory_, s_out, s_entry[kAreas];

static bool silent(uint32_t address) { return address == 0x00357B98; }        /* (its answer is not used) */
static uint32_t idOf(int area, int x, int y) { return (uint32_t)(kFirst + area) << 16 | (uint32_t)(y * s_wide + x); }

static void buildFloor(int wide, int high, int across, int gaps)
{
    clearArena();
    s_wide = wide; s_high = high; s_across = across;
    s_memory_ = kArena + 0x180000;                               /* the search's own memory is not compared */
    memset(vm_base + s_memory_, 0, 0x20000);
    w32(0x00766EF0, s_memory_);
    const Addr m = s_memory_ + 880, list = s_memory_ + 76 + 72;
    w32(m + 16, s_memory_ + 0x8000); w32(m + 16464, s_memory_ + 0xD000); w32(m + 18528, s_memory_ + 0x10000);
    s_out = room(4 * 200);
    /* the list: pieces of 3 and 4 entries */
    const int first = rnd(3) ? 3 : 0, each = 4, bytes = 0x20;
    w32(list + 4, first); w32(list + 0xC, each); w32(list + 0x18, bytes); w32(list + 0x28, 4); w32(list + 0x34, kFirst);
    const Addr pieces = room(16);
    w32(list + 0x24, pieces);
    for (int k = 0; k < 4; k++) w32(pieces + 4 * k, room(bytes * 4));
    for (int a = 0; a < kAreas; a++) {
        const int k = a < first ? 0 : (a - first) / each + (first != 0), i = a < first ? a : (a - first) % each;
        s_entry[a] = r32(pieces + 4 * k) + bytes * i;
    }
    const float side = 100.0f;
    for (int a = 0; a < kAreas; a++) {
        const Addr area = room(0x180), form = room(0x100);
        const int faces = wide * high, ax = a % across, ay = a / across;
        w32(s_entry[a] + 4, s_unloaded && !rnd(6) ? 0 : area); w32(s_entry[a] + 8, rnd(30) ? 7 : 8);
        w32(area + 0x14, form);
        const float turn = rndf(-0.02f, 0.02f), c = 1 - turn * turn / 2;
        w3(area + 0xB0, c, turn, 0); w3(area + 0xC0, -turn, c, 0); w3(area + 0xD0, 0, 0, 1); w3(area + 0xE0, side * wide * ax, side * high * ay, rndf(-20, 20), 1);
        const Addr at = room(16 * (faces + 1)), next = room(4 * 5 * faces), border = room(16), links = room(8 * 4 * (wide + high));
        w32(form + 0x90, at); w32(form + 0xA0, next); w32(form + 0xC8, rnd(9) ? border : 0);
        w16(border, 0); w16(border + 2, (uint16_t)faces);
        int n = 0, l = 0;
        for (int y = 0; y < high; y++) for (int x = 0; x < wide; x++) {
            const Addr f = at + 16 * (y * wide + x);
            w3(f, side * x + rndf(-9, 9), side * y + rndf(-9, 9), rndf(-9, 9)); w32(f + 12, n);
            const int step[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}}, begin = rnd(4);
            for (int d = 0; d < 4; d++) {
                const int *s = step[(begin + d) & 3], u = x + s[0], v = y + s[1];
                if ((int)rnd(100) < gaps) continue;
                const int cost = rnd(3) ? 100 + rnd(40) : 100;       /* (many ways of the same length) */
                if (u >= 0 && u < wide && v >= 0 && v < high) { w16(next + 4 * n, (uint16_t)(v * wide + u)); w16(next + 4 * n++ + 2, (uint16_t)cost); continue; }
                const int bx = ax + s[0], by = ay + s[1], b = by * across + bx;
                if (bx < 0 || bx >= across || by < 0 || b >= kAreas) continue;
                w16(links + 8 * l, (uint16_t)(kFirst + b)); w16(links + 8 * l + 2, (uint16_t)(y * wide + x));
                w16(links + 8 * l + 4, (uint16_t)(((v + high) % high) * wide + (u + wide) % wide)); w16(links + 8 * l++ + 6, (uint16_t)cost);
            }
        }
        w32(at + 16 * faces + 12, n);
        w32(s_entry[a] + 0x10, links); w32(s_entry[a] + 0x14, l);
    }
    if (s_next > s_memory_) abort();
}
static uint32_t anywhere()
{
    for (;;) { const int a = rnd(kAreas); if (r32(s_entry[a] + 4)) return idOf(a, rnd(s_wide), rnd(s_high)); }
}
/* is there a step from one to the other? */
static bool isStep(uint32_t from, uint32_t to)
{
    const Addr entry = s_entry[(from >> 16) - kFirst], form = r32(r32(entry + 4) + 0x14), f = r32(form + 0x90) + 16 * (from & 0xFFFF);
    if (from >> 16 == to >> 16)
        for (uint32_t k = r32(f + 12); k < r32(f + 28); k++) if (r16(r32(form + 0xA0) + 4 * k) == (to & 0xFFFF)) return true;
    for (uint32_t k = 0; k < r32(entry + 0x14); k++) {
        const Addr l = r32(entry + 0x10) + 8 * k;
        if (r16(l) == to >> 16 && r16(l + 2) == (from & 0xFFFF) && r16(l + 4) == (to & 0xFFFF)) return true;
    }
    return false;
}
static ppu_context ask(uint32_t from, uint32_t to, int room)
{
    ppu_context c; cleanContext(&c);
    c.gpr[3] = s_memory_ + 76; c.gpr[4] = from; c.gpr[5] = to; c.gpr[6] = (uint64_t)(int64_t)room; c.gpr[7] = s_out;
    return c;
}

int main(int argc, char** argv)
{
    start(argc > 1 ? argv[1] : 0);
    s_memory[0].bytes = 0x180000;
    s_silent = silent;
    int full = 0, straight = 0, cut = 0, longest = 0;
    game::g_checking = true;                                     /* the PS3's numbers */
    for (int round = 0; round < 60; round++) {
        const int size = 2 + rnd(14);
        buildFloor(size, 2 + rnd(14), 3 + rnd(2), round % 5 * 9);
        for (int k = 0; k < 60; k++) {
            const uint32_t from = anywhere(), to = rnd(30) ? anywhere() : from;
            compare("path_search", game::path_search, func_001D8140, ask(from, to, rnd(4) ? 126 : (int)rnd(20)), true, false);
            const int n = (int)s_after[1].gpr[3], seen = (int)r32(s_memory_ + 0x4BD4);
            full += seen >= 512; straight += n == 2 && !isStep(from, to); cut += n && r32(s_out) != from;
            if (n > longest) longest = n;
        }
    }
    printf("the PS3's numbers: %d searches full, %d straight on, %d ways cut, the longest %d\n", full, straight, cut, longest);
    if (!full || !straight || !cut) s_failed++;

    game::g_checking = false;
    int found = 0, wide = 0, wrong = 0, ps3 = 0;
    for (int round = 0; round < 24; round++) {
        s_unloaded = round >= 20;                                /* (the translated one reads at address 0 then) */
        buildFloor(16, 16, 4, 6);
        for (int k = 0; k < 40; k++) {
            const uint32_t from = anywhere(), to = anywhere();
            ppu_context c = ask(from, to, 126);
            if (!s_unloaded) { func_001D8140(&c); ps3 += c.gpr[3] != 2 || isStep(from, to); }
            c = ask(from, to, 126);
            for (int i = 0; i < 126; i++) w32(s_out + 4 * i, 0);
            if (!game::path_search(&c)) { s_failed++; continue; }
            const int n = (int)c.gpr[3];
            wide += r32(s_memory_ + 0x4BD4) > 512;
            if (n == 2 && !isStep(from, to)) continue;
            found++;
            wrong += r32(s_out) != from || n > 124 || (n < 124 && r32(s_out + 4 * (n - 1)) != to);
            for (int i = 1; i < n; i++) wrong += !isStep(r32(s_out + 4 * (i - 1)), r32(s_out + 4 * i));
        }
    }
    printf("a large floor, 960 searches: %d ways found, %d by the PS3's; %d looked at more than 512 places; %d wrong steps\n", found, ps3, wide, wrong);
    if (wrong || !wide || found < ps3) s_failed++;
    return finish("path_search");
}
