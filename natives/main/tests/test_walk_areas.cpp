/* Which walking area is a point over, next to the translated one: random floors out of faces with random search trees; areas move, go
 * and come back, and others take their places in the list. */
// pc: walk_areas.cpp collision.cpp
// translated: 001D7E50 001D36F0 001E1358 0036C5C8 0036C3A8 001DFC50 001E0F38 0037B6C8 001E08B8 0037A040 00379CD8 00355420 003559D0
#include "translated_harness.h"

using namespace harness;
namespace game { void walk_area_changed(const ppu_context*, Addr); }

enum { kAreas = 90, kCells = 6 };
static Addr s_world, s_list, s_cells, s_entry[kAreas], s_area[kAreas], s_table;

static void place(Addr n, float spread)
{
    float q[4], len = 0;
    const bool flat = rnd(3) != 0;
    for (int k = 0; k < 4; k++) { q[k] = flat && k < 2 ? 0 : rndf(-1, 1); len += q[k] * q[k]; }
    len = 1 / __builtin_sqrtf(len + 1e-9f);
    w3(n + 0x80, q[0] * len, q[1] * len, q[2] * len, q[3] * len);
    w3(n + 0x90, rndf(-spread, spread), rndf(-spread, spread), rndf(-9, 9));
}
static int tree(Addr node, Addr* next, int depth, int faces)     /* fills the node; its children stand behind it */
{
    const float turn = rndf(-3.2f, 3.2f), x = 1 - turn * turn * 0.2f, y = rndf(-1, 1);
    wf(node, x); wf(node + 4, y); wf(node + 8, rndf(-8, 8));
    for (int side = 0; side < 2; side++) {
        int value;
        if (depth >= 5 || rnd(3) == 0) value = rnd(5) == 0 ? 0xFFFF : 0x8000 | rnd(faces);
        else { const Addr child = *next; *next += 16; value = (child - node) / 16; tree(child, next, depth + 1, faces); }
        w16(node + 0xC + 2 * side, (uint16_t)value);
    }
    return 0;
}
static Addr makeArea(float spread)
{
    const Addr n = room(0x180), form = room(0x100);
    w32(n, s_table); w32(n + 0x14, form);
    w32(n + 0x60, ~0u);
    w3(n + 0x70, 1, 1, 1);
    place(n, spread);
    const int faces = 1 + rnd(6);
    const Addr faceList = room(4 * faces), numbers = room(4 * 8 * faces), corners = room(16 * 64);
    const int many = 8 + rnd(56);
    for (int k = 0; k < many; k++) w3(corners + 16 * k, rndf(-8, 8), rndf(-8, 8), rndf(-1, 1), 1);
    int at = 0;
    for (int f = 0; f < faces; f++) {
        const int size = rnd(9) == 0 ? 2 : 3 + rnd(5);
        w16(faceList + 4 * f, (uint16_t)at); w16(faceList + 4 * f + 2, (uint16_t)(at + size));
        const int same = rnd(4) == 0;                            /* (corners on top of each other) */
        for (int k = 0; k < size; k++) w16(numbers + 4 * (at + k), (uint16_t)(same && k < 2 ? 0 : rnd(many)));
        at += size;
    }
    w32(form + 0x90, corners); w32(form + 0x94, many); w16(form + 0xBC, (uint16_t)rnd(many));
    w32(form + 0x98, faceList); w32(form + 0xA8, numbers);
    w8(form + 0xCC, rnd(8) == 0);
    const Addr root = room(16), search = room(16 * 80);
    Addr next = search + 16;
    tree(search, &next, 0, faces);
    w32(root, rnd(12) ? search : 0);
    w32(n + 0x104, root);
    return n;
}
static ppu_context args(uint32_t a) { ppu_context c; cleanContext(&c); c.gpr[3] = a; return c; }

int main(int argc, char** argv)
{
    start(argc > 1 ? argv[1] : 0);
    watch(0x009151A0, 16);
    s_memory[0].bytes = 0x80000;
    int found = 0, missed = 0;
    for (int round = 0; round < 30; round++) {
        clearArena();
        const Addr codes = room(16);
        s_table = room(0x100); w32(s_table + 0x40, codes); w32(codes, 0x003559D0); w32(codes + 4, 0x0078BFC0);
        s_world = room(0x300); s_list = room(4 * 3 * kAreas); s_cells = room(4 * (kCells + 1));
        w32(s_world + 0x208, s_list); w32(s_world + 0x218, s_cells);
        const float spread = round % 2 ? 12.0f : 60.0f;
        for (int k = 0; k < kAreas; k++) {
            s_entry[k] = room(32); s_area[k] = makeArea(spread);
            w32(s_entry[k] + 4, rnd(6) ? s_area[k] : 0);
            compare("area_update", game::area_update, func_001E08B8, args(s_area[k]), false, false);
            const ppu_context c = args(s_area[k]);
            game::walk_area_changed(&c, s_area[k]);
        }
        int n = 0;
        for (int cell = 0; cell < kCells; cell++) {
            w32(s_cells + 4 * cell, n);
            for (int k = cell == 1 ? 1 : rnd(40); k > 0; k--) w32(s_list + 4 * n++, rnd(20) ? s_entry[rnd(kAreas)] : 0);
        }
        w32(s_cells + 4 * kCells, n);
        w32(s_world + 0x20C, n);
        if (s_next > kArena + s_memory[0].bytes) abort();
        for (int frame = 0; frame < 60; frame++) {
            for (int m = rnd(4) ? rnd(4) : rnd(kAreas); m > 0; m--) {      /* some move */
                const int k = rnd(kAreas);
                place(s_area[k], spread);
                compare("area_update", game::area_update, func_001E08B8, args(s_area[k]), false, false);
            }
            if (rnd(5) == 0) w32(s_entry[rnd(kAreas)] + 4, 0);
            if (rnd(5) == 0) w32(s_entry[rnd(kAreas)] + 4, s_area[rnd(kAreas)]);
            if (rnd(9) == 0) w32(s_list + 4 * rnd(n), rnd(4) ? s_entry[rnd(kAreas)] : 0);
            for (int q = 0; q < 12; q++) {
                ppu_context c = args(s_world);
                c.gpr[7] = (uint64_t)(int64_t)(rnd(3) ? -1 : (int)rnd(kCells));
                game::setVec(&c, 2, _mm_setr_ps(rndf(-spread, spread), rndf(-spread, spread), rndf(-12, 12), rnd(2) ? 0 : 1));
                compare("walk_area_at", game::walk_area_at, func_001D7E50, c, true, false);
                ((uint32_t)s_after[1].gpr[3] ? found : missed)++;
            }
        }
    }
    printf("found %d, nothing there %d\n", found, missed);
    return finish("walk_areas");
}
