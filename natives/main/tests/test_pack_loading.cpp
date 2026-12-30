/* The step of a pack next to the translated one: random packs go through their states, each piece of work is a stub that takes some time.
 * Where nothing limits the time, both do the same calls in the same order. In play the same work is spread over frames. */
// pc: pack_loading.cpp
// translated: 000A84F8 000A5F00 000A5EE0 000A84B0
#define HARNESS_OWN_CLOCK
#include "translated_harness.h"
#include "ps3emu/pc_stats.h"

using namespace harness;
namespace game { bool pack_step(ppu_context*); bool pack_add_things(ppu_context*); bool pack_take_things(ppu_context*); }

extern "C" uint64_t* pc_stat_slot(const char*, const char*, const char*, int) { static uint64_t n[8]; static int k; return &n[k++ & 7]; }
static uint64_t s_now = 1000;
extern "C" uint64_t ppu_timebase_now(void) { return s_now; }

enum { kMs = 79800, kLoader = 0x30001000, kClock = 0x30009000 };
static bool s_pc;                                                /* the PC version runs: its hooks are reached */
static uint32_t s_cost[20], s_costObject;
static uint8_t s_next16;                                         /* how often state 16 needs another step */
static bool s_broken;
static uint32_t s_done[256];                                     /* the work, in order: state << 16 | what */
static int s_nDone;
static void did(uint32_t what) { if (s_nDone < 256) s_done[s_nDone++] = what; }

static void addThings(ppu_context* c, Addr pack);
static void enter(ppu_context* c, Addr pack, uint32_t state)
{
    w8(pack + 0xA8, (uint8_t)state);
    if (state == 17) {
        ppu_context n = *c;
        n.gpr[3] = pack;
        if (s_pc && game::pack_add_things(&n)) return;
        addThings(c, pack);
        return;
    }
    did(state << 16 | 1);
    s_now += s_cost[state] / 2;
    if (state == 13) enter(c, pack, 16);
}
static void addThings(ppu_context* c, Addr pack)
{
    if (r8(pack + 0xA8) != 17) s_broken = true;
    did(17 << 16 | 1);
    s_now += s_cost[17];
    enter(c, pack, 19);
}
static uint64_t answer(ppu_context* c, uint32_t address, int)
{
    const Addr a = (uint32_t)c->gpr[3];
    if (address == 0x000A5520) { enter(c, a, (uint32_t)c->gpr[4]); return 0; }
    if (address == 0x000A5F68) { addThings(c, a); return 0; }
    if (address == 0x00198220) { w32(a + 0xB0, r32(a + 0xB0) - 1); return 0; }
    if (address == 0x0016F240) {
        s_now += s_costObject;
        did(18 << 16 | (a & 0xFFFF));
        const Addr pack = r32(a + 4);
        if (r32(r32(pack + 0x54) + 4) != a) s_broken = true;     /* always the first of the list */
        w32(pack + 0x54, r32(r32(pack + 0x54)));
        return 0;
    }
    const auto step = [&](uint32_t state, uint32_t next) {
        if (r8(a + 0xA8) != state) s_broken = true;
        did(state << 16 | 2);
        s_now += s_cost[state];
        if (next != state) enter(c, a, next);
        return 0;
    };
    switch (address) {
    case 0x000A82E0: return step(3, 4);
    case 0x000A80B0: return step(4, 5);
    case 0x000A8040: return step(5, 6);
    case 0x000A7CB0: return step(6, 7);
    case 0x000A7C58: return step(7, 8);
    case 0x000A7A58: return step(8, 9);
    case 0x000A7980: return step(9, 10);
    case 0x000A7778: return step(10, 12);
    case 0x000A7720: return step(12, 13);
    case 0x000A73D0: return step(15, r8(a + 0xA9) == 2 ? 16 : 15);
    case 0x000A6290: { const bool more = s_next16 != 0; if (more) s_next16--; return step(16, more ? 16 : 17); }
    case 0x000A5C58: {
        ppu_context n = *c;
        if (s_pc && game::pack_take_things(&n)) return 0;
        while (r32(a + 0x54)) { n.gpr[3] = r32(r32(a + 0x54) + 4); stub(&n, 0x0016F240); }
        return step(18, r8(a + 0xA9) == 1 ? 15 : 14);
    }
    }
    return 0;
}

static Addr makePack(uint32_t state, uint32_t wanted, int objects)
{
    clearArena();
    s_next = 0x30010000;
    const Addr pack = room(0x200), group = rnd(3) ? room(0x200) : 0;
    w32(0x0076205C, kLoader); w32(0x00762074, kClock);
    w32(pack + 0xA0, rnd(4) ? group : pack); w32(pack + 0xB0, 1 + rnd(3));
    if (group) w32(group + 0xB0, 1);
    w8(pack + 0xA8, (uint8_t)state); w8(pack + 0xA9, (uint8_t)wanted);
    Addr before = pack + 0x54;
    for (int i = 0; i < objects; i++) {
        const Addr link = room(16), object = room(32);
        w32(before, link); w32(link + 4, object); w32(object + 4, pack);
        before = link;
    }
    for (uint32_t& t : s_cost) t = rnd(3) ? rnd(kMs / 5) : rnd(6 * kMs);
    s_costObject = rnd(kMs / 4);
    return pack;
}
static ppu_context stepOf(Addr pack) { ppu_context c; cleanContext(&c); c.gpr[3] = pack; return c; }

int main(int argc, char** argv)
{
    start(argc > 1 ? argv[1] : "");
    s_answer = answer;
    s_arguments = 1;
    s_unread = [](uint32_t address, int) { return address == 0x000A1430; };
    s_silent = [](uint32_t address) { return address == 0x000A5F68; };                     /* the game reaches it inside a stub */
    int wrong = 0, frames = 0, most = 0, late = 0;
    static const uint8_t kStates[] = {0, 1, 2, 3, 5, 6, 8, 9, 9, 9, 10, 11, 12, 13, 14, 15, 15, 16, 16, 18, 18, 19, 19, 20, 25};
    const auto endOfSlice = [](uint64_t t) { w32(kLoader + 8, (uint32_t)(t >> 32)); w32(kLoader + 12, (uint32_t)t); };
    for (int run = 0; run < 4000; run++) {
        const uint32_t state = kStates[rnd(sizeof kStates)], wanted = rnd(3) ? 2 : rnd(4) ? rnd(3) : 255;
        const int objects = rnd(2) ? (int)rnd(40) : 0;
        /* 1. nothing limits the time: a pack somebody waits for, or a clock that stands */
        Addr pack = makePack(state, wanted, objects);
        const bool stands = rnd(2) != 0;
        endOfSlice(stands ? s_now + 1000 : 0x7FFFFFFFFFFFFFFFull);
        wf(kClock + 0x44, stands ? 0.f : 1.f);
        const uint8_t again = (uint8_t)rnd(3);
        const ppu_context in = stepOf(pack);
        static bool (*const pc)(ppu_context*) = [](ppu_context* c) { s_pc = true; const bool taken = game::pack_step(c); s_pc = false; return taken; };
        s_next16 = again;
        s_nDone = 0;
        static uint8_t s_keep;
        s_keep = again;
        compare("pack_step", pc, [](ppu_context* c) { s_next16 = s_keep; s_nDone = 0; func_000A84F8(c); }, in, false, false);

        /* 2. in play: frame after frame until nothing happens any more, against the same without a limit */
        uint32_t whole[256];
        uint64_t seed = s_seed;
        pack = makePack(state, wanted, objects);
        endOfSlice(0x7FFFFFFFFFFFFFFFull); wf(kClock + 0x44, 1.f);
        s_next16 = again; s_nDone = 0;
        for (int i = 0; i < 8; i++) { ppu_context c = stepOf(pack); func_000A84F8(&c); if (r8(pack + 0xA8) == 15 && wanted != 2) break; }
        const int n = s_nDone;
        memcpy(whole, s_done, sizeof whole);
        const uint8_t end = r8(pack + 0xA8);
        const uint32_t users = r32(pack + 0xB0);
        s_seed = seed;
        pack = makePack(state, wanted, objects);
        wf(kClock + 0x44, 1.f);
        s_next16 = again; s_nDone = 0;
        int frame = 0;
        for (int still = 0; still < 12 && frame < 500; frame++) {
            const int did = s_nDone;
            const uint64_t slice = s_now + kMs / 2 + rnd(3 * kMs);
            endOfSlice(slice);
            if (rnd(2)) s_now += rnd(kMs / 2);                   /* other packs before it */
            ppu_context c = stepOf(pack);
            s_pc = true; game::pack_step(&c); s_pc = false;
            uint32_t longest = s_costObject;
            for (uint32_t t : s_cost) if (t > longest) longest = t;
            if (s_now > slice + 2ull * longest) late++;          /* (a step, and entering the states behind it) */
            still = s_nDone == did ? still + 1 : 0;
            s_now += 4 * kMs;
        }
        frames += frame;
        if (frame > most) most = frame;
        /* a pack that keeps doing the same (states that do not change) repeats its last piece: compared up to there */
        const int m = n < s_nDone ? n : s_nDone;
        if (memcmp(whole, s_done, 4 * m) || (s_nDone < n && s_nDone < 200 && r8(pack + 0xA8) != end) || r32(pack + 0xB0) != users || r8(pack + 0xA8) == 17) {
            if (wrong++ < 5) {
                fprintf(stderr, "run %d from state %u wanted %u: %d pieces of %d, state %u / %u, users %u / %u\n", run, state, wanted, s_nDone, n, r8(pack + 0xA8), end, r32(pack + 0xB0), users);
                for (int i = 0; i < m; i++) if (whole[i] != s_done[i]) { fprintf(stderr, "  piece %d: %X, was %X\n", i, s_done[i], whole[i]); break; }
            }
        }
    }
    printf("in play: %d frames, the longest load %d; %d with other work or another end, %d slices longer than their longest piece allows%s\n", frames, most, wrong, late, s_broken ? "; BROKEN order" : "");
    return finish("pack_loading") | (wrong != 0) | (late != 0) | s_broken;
}
