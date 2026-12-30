/* The touch world's pass over the ends of all boxes, next to the translated one: things move, come and go; the same pairs have to be
 * told in the same order, and the ends have to stand the same. */
// pc: touch_pairs.cpp
// translated: 0020A930 00205798 00207D10 002078F8 00204EE8 00204F40 00381B88 002075F0 00208300 00208E90 00382398 00381C80 00205B38 004A8038
#include "translated_harness.h"

namespace game { bool ends_follow_box(ppu_context*); bool world_sort_ends(ppu_context*); bool world_find_in_box(ppu_context*); bool world_find_in_sphere(ppu_context*); }
using namespace harness;
extern "C" uint64_t* pc_stat_slot(const char*, const char*, const char*, int) { static uint64_t n[8]; static int k; return &n[k++ & 7]; }

enum : uint32_t { kMost = 1000 };
static Addr s_world, s_things, s_owners, s_table, s_surfaces;
static int32_t s_count;
static Addr thing(int k) { return s_things + 256 * k; }

static Addr s_give;                                              /* not 0: every list gets new memory */
static uint64_t answer(ppu_context* c, uint32_t address, int)
{
    if (address == 0x00010000 && s_give) { const Addr at = s_give; s_give += r32((uint32_t)c->gpr[4]); return at; }
    const uint32_t a = (uint32_t)c->gpr[3], b = (uint32_t)c->gpr[4], d = (uint32_t)c->gpr[5];
    const uint32_t h = (a * 2654435761u ^ b * 40503u) >> 7;
    switch (address) {
    case 0x000100D4: return (h & 7) == 0;                        /* never touches */
    case 0x000100D8: return (h & 3) == 0;                        /* only near */
    case 0x00206DC0: {                                           /* a new pair: into both lists */
        const Addr n = r32(s_world + 1000), pair = kArena + 0x160000 + 64 * (n % 0x2000);
        w32(s_world + 1000, n + 1);
        for (int k = 0; k < 64; k += 4) w32(pair + k, 0);
        w32(pair, n & 1); w32(pair + 8, pair); w32(pair + 12, a);
        w32(pair + 16, r32(b + 172)); w32(pair + 20, pair); w32(pair + 24, d); w32(b + 172, pair + 16);
        w32(pair + 4, r32(d + 172)); w32(pair + 8, pair); w32(pair + 12, b); w32(d + 172, pair + 4);
        return pair;
    }
    case 0x002077D8: {                                           /* taken out of both */
        for (const Addr owner : {r32(b + 12), r32(b + 24)})
            for (Addr p = owner + 172; r32(p); p = r32(p))
                if (r32(p) == b + 4 || r32(p) == b + 16) { w32(p, r32(r32(p))); break; }
        return 0;
    }
    case 0x0020A340: {                                           /* the new ends go in (any correct order) */
        const uint32_t count = (uint32_t)(d + c->gpr[6]);
        for (uint32_t axis = 0; axis < 3; axis++) {
            const Addr ends = r32(a + 220 + 16 * axis);
            for (uint32_t i = 1; i < count; i++)
                for (uint32_t k = i; k && rf(ends + k * 12 + 4) < rf(ends + k * 12 - 8); k--)
                    for (uint32_t w = 0; w < 12; w += 4) { const uint32_t x = r32(ends + k * 12 + w); w32(ends + k * 12 + w, r32(ends + k * 12 - 12 + w)); w32(ends + k * 12 - 12 + w, x); }
            for (uint32_t k = 0; k < count; k++) w16(r32(ends + k * 12 + 8) + 112 + 2 * (2 * axis + r8(ends + k * 12)), (uint16_t)k);
        }
        return 0;
    }
    case 0x00010000: return kArena + 0x1F0000;                   /* memory for a list */
    case 0x00020000: return (b >> 8 & 3) != 0;                   /* the caller's choice */
    default: return 0;
    }
}
static void box(Addr t, float spread)
{
    const float x = rndf(-spread, spread), y = rndf(-spread, spread), z = rndf(-20, 20), r = rndf(0.5f, 6);
    const float q = (rnd(4) == 0) ? 0.25f : 0.0f;                /* (some ends at the same place) */
    const auto snap = [q](float v) { return q > 0 ? (float)(int)(v / q) * q : v; };
    w3(t, snap(x - r), snap(y - r), snap(z - r)); w3(t + 16, snap(x + r), snap(y + r), snap(z + r)); w3(t + 32, x, y, z, r * 1.7f);
}
static void add(int k, float spread)
{
    const Addr t = thing(k);
    memset(vm_base + t, 0, 256);
    box(t, spread);
    w32(t + 168, s_owners + 16 * k); w32(s_owners + 16 * k, s_table);
    w32(t + 136, r32(s_world + 284)); w32(s_world + 284, t);
    for (int j = 0, n = rnd(3); j < n; j++) {
        const Addr s = s_surfaces + (k * 3 + j) * 192;
        w32(s + 148, r32(t + 128)); w32(t + 128, s);
        w3(s + 128, rf(t + 32) + rndf(-2, 2), rf(t + 36) + rndf(-2, 2), rf(t + 40), rndf(0.2f, 3));
    }
    for (uint32_t axis = 0; axis < 3; axis++) {
        const Addr head = s_world + 220 + 16 * axis;
        for (uint32_t e = 0; e < 2; e++) {
            const uint32_t n = r32(head + 4);
            const Addr at = r32(head) + n * 12;
            w32(at, e << 24 | 0x100); w32(at + 4, r32(t + 16 * e + 4 * axis)); w32(at + 8, t);
            w16(t + 112 + 2 * (2 * axis + e), (uint16_t)n);
            w32(head + 4, n + 1);
        }
    }
    w8(s_world + 0x13C, 1);
}
static ppu_context args(uint32_t a, uint32_t b = 0) { ppu_context c; cleanContext(&c); c.gpr[3] = a; c.gpr[4] = b; return c; }
static void setv(ppu_context* c, int r, float x, float y, float z, float w) { game::setVec(c, r, _mm_setr_ps(x, y, z, w)); }

int main(int argc, char** argv)
{
    start(argc > 1 ? argv[1] : 0);
    s_answer = answer;
    game::g_checking = true;                                     /* the PS3's room: 512 surfaces near a shape */
    s_unread = [](uint32_t address, int argument) { return address == 0x002056E0 && !argument; };
    watch(0x00787980, 32);
    int fast = 0;
    for (int round = 0; round < 12; round++) {
        clearArena();
        s_world = room(2048); s_table = room(256); s_owners = room(16 * kMost); s_things = room(256 * kMost); s_surfaces = room(192 * 3 * kMost);
        const Addr codes = room(1024);
        for (uint32_t slot = 0; slot < 256; slot += 4) { w32(s_table + slot, codes + 2 * slot); w32(codes + 2 * slot, 0x00010000 + slot); }
        w32(0x00925944, s_table);
        for (uint32_t axis = 0; axis < 3; axis++) w32(s_world + 220 + 16 * axis, room(12 * 2 * kMost + 64) + 4 * axis);
        const float spread = round % 3 == 0 ? 30.0f : 400.0f;
        s_count = round < 3 ? 1 + round * 3 : 100 + rnd(600);
        for (int k = 0; k < s_count; k++) add(k, spread);
        for (int frame = 0; frame < 60; frame++) {
            const int movers = rnd(8) == 0 ? rnd(s_count) : rnd(30);
            for (int m = 0; m < movers; m++) {
                const Addr t = thing(rnd(s_count));
                if (!r32(t + 168)) continue;
                if (rnd(6) == 0) box(t, spread);
                else { const float d[3] = {rndf(-1, 1), rndf(-1, 1), rndf(-1, 1)}; for (int k = 0; k < 11; k++) if ((k & 3) != 3) wf(t + 4 * k, rf(t + 4 * k) + d[k & 3]); }
                compare("ends_follow_box", game::ends_follow_box, func_002075F0, args(s_world, t), false, false);
            }
            if (rnd(9) == 0) {                                   /* some go */
                for (int n = rnd(4); n >= 0; n--) {
                    const Addr t = thing(rnd(s_count));
                    if (!r32(t + 168) || r32(t + 172)) continue;
                    for (uint32_t axis = 0; axis < 3; axis++)
                        for (uint32_t e = 0; e < 2; e++) w32(r32(s_world + 220 + 16 * axis) + r16(t + 112 + 2 * (2 * axis + e)) * 12 + 8, 0);
                    w32(t + 168, 0); w32(s_world + 320, r32(s_world + 320) + 1);
                    for (Addr p = s_world + 284; r32(p); p = r32(p) + 136) if (r32(p) == t) { w32(p, r32(t + 136)); break; }
                }
                w8(s_world + 0x13C, 1);
            }
            if (rnd(9) == 0 && s_count + 4 < (int)kMost) for (int n = rnd(4); n >= 0; n--) add(s_count++, spread);
            compare("world_sort_ends", game::world_sort_ends, func_0020A930, args(s_world), false, false);
            for (int k = 0; k < 2; k++) {
                const Addr list = room(16);
                ppu_context c = args(s_world);
                w32((uint32_t)c.gpr[1] + 0x74, list);
                c.gpr[10] = 0x1234; c.gpr[9] = k ? codes + 512 : 0; w32(codes + 512, 0x00020000);
                const float x = rndf(-spread, spread), y = rndf(-spread, spread), r = rndf(1, 40);
                setv(&c, 2, x + r, y - r, -9, 0); setv(&c, 3, x - r, y + r, 9, 0);
                compare("world_find_in_box", game::world_find_in_box, func_00208300, c, false, false);
                const Addr other = room(16);
                c = args(s_world);
                c.gpr[7] = k ? codes + 512 : 0; c.gpr[8] = 0x1234; c.gpr[9] = other;
                setv(&c, 2, x, y, 1, r);
                compare("world_find_in_sphere", game::world_find_in_sphere, func_00208E90, c, false, false);
                fast += r32(list + 4) + r32(other + 4);
            }
        }
    }
    /* a crowd of surfaces: the first 512 are the PS3's, the rest follows in the same order, up to 2,048 */
    game::g_checking = false;
    int longer = 0, wrong = 0;
    for (int round = 0; round < 40; round++) {
        const int32_t many = r32(s_world + 284) ? 200 + rnd(700) : 0;
        const Addr list = room(16), first = room(16), all = kArena + 0x180000;
        ppu_context c = args(s_world);
        s_count = 0;
        w32(s_world + 284, 0);
        for (uint32_t axis = 0; axis < 3; axis++) w32(s_world + 224 + 16 * axis, 0);
        for (int k = 0; k < many; k++) add(s_count++, 20);
        const float r = rndf(20, 60);
        int n = 0;                                               /* what there is */
        const auto nearBall = [&](Addr ball) { const float x = rf(ball), y = rf(ball + 4), z = rf(ball + 8) - 1, s = r + rf(ball + 12); return s * s > x * x + y * y + z * z; };
        for (Addr t = r32(s_world + 284); t; t = r32(t + 136))
            if (nearBall(t + 32)) for (Addr s = r32(t + 128); s; s = r32(s + 148)) if (nearBall(s + 128)) w32(all + 4 * n++, s);
        c.gpr[8] = 0x1234; c.gpr[9] = list;
        setv(&c, 2, 0, 0, 1, r);
        s_give = kArena + 0x1A0000;
        ppu_context g = c;
        game::world_find_in_sphere(&c);
        s_give = 0;
        g.gpr[9] = first;
        func_00208E90(&g);
        const int found = r32(list + 4), was = r32(first + 4), want = n < 2048 ? n : 2048;
        longer += found > 512;
        if (found != want || was != (n < 512 ? n : 512) || memcmp(vm_base + r32(list), vm_base + all, 4 * found) || (int)r32(list + 12) < found) { wrong++; fprintf(stderr, "crowd %d: %d found of %d, the PS3 %d\n", round, found, n, was); }
    }
    printf("found %d; in a crowd %d lists longer than 512, %d wrong\n", fast, longer, wrong);
    s_failed += wrong;
    return finish("touch_pairs");
}
