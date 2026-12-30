/* The heap and the memory areas next to the translated ones, on the same heap: random blocks of all sizes taken and given back in random
 * order, a heap that is nearly full, one that would shrink, a lock another thread has; scopes of areas inside each other. Then the areas by
 * themselves, with the blocks a closed scope leaves them: nobody gets memory somebody else has, and the heap is asked less often. */
// pc: memory_heap.cpp
// translated: 004541D0 00453480 00452F08 00453110 00453114 00453158 00452EC8 00361FD8 003621E0 00361FB0 00456428 00456458 003624D0 003622E0 003622B8 00362258 00361A30 00361CE0 00361B78 00362588 00362820 00362680 00362320 003621D8 004D12F0 004D1B88 004D1A78 004D1D18 004D1C00 00387D78
#include "translated_harness.h"
#include <process.h>
#include "memory_areas.h"

using namespace harness;

enum : uint32_t { kState = 0x009B61C8, kFixed = 0x00925810, kMe = 0x01000500 };
static const uint32_t kToc = 0x0078BFC0;
static int s_locks, s_waited;

static uint64_t answer(ppu_context* c, uint32_t address, int)
{
    const Addr at = (uint32_t)c->gpr[3];
    if (address == 0x0055D80C) {                                 /* the library's lock */
        s_locks++;
        const uint32_t owner = r32(at);
        if (owner == kMe) w32(at + 12, r32(at + 12) + 1);
        else { if (owner != 0xFFFFFFFF) s_waited++; w32(at, kMe); }
        return 0;
    }
    if (address == 0x0055D82C) {
        if (r32(at) != kMe) { fprintf(stderr, "a lock is given back that nobody has\n"); s_failed++; }
        if (r32(at + 12)) w32(at + 12, r32(at + 12) - 1); else w32(at, 0xFFFFFFFF);
        return 0;
    }
    if (address == 0x003727C8) { fprintf(stderr, "the heap is called broken\n"); exit(1); }
    return 0;
}
static bool silent(uint32_t address) { return address == 0x0055D80C || address == 0x0055D82C; }

/* (area_ask without its longer lists) */
static bool ask(ppu_context* c) { game::askForMemory(c, (uint32_t)c->gpr[3], r32((uint32_t)c->gpr[4]), r32((uint32_t)c->gpr[4] + 4)); return true; }

static void makeLock(Addr at) { w32(at, 0xFFFFFFFF); w32(at + 4, 0); w32(at + 8, 0x12); w32(at + 12, 0); w32(at + 16, 7); }
static Addr s_heapFrom, s_heapTo;
static void makeHeap(uint32_t bytes, uint32_t trimAt)
{
    const Addr from = room(bytes + 16, 4096) + 8;                /* (a chunk's memory starts 8 bytes behind it) */
    s_heapFrom = from; s_heapTo = from + bytes;
    memset(vm_base + kState, 0, 480);
    w32(kState + 12, bytes - 48);
    w32(kState + 16, from);
    w32(kState + 24, from);
    w32(kState + 28, trimAt);
    for (uint32_t i = 0; i < 32; i++) { w32(kState + 36 + 8 * i + 8, kState + 36 + 8 * i); w32(kState + 36 + 8 * i + 12, kState + 36 + 8 * i); }
    w32(from + 4, (bytes - 48) | 1);
    w32(from + bytes - 48 + 4, 48);
    w32(kState + 464, from);
    w32(kState + 468, bytes);
    w32(kState + 436, 0);
    makeLock(kState + 440);
    w32(0x009B61A8, 0x10000);                                    /* the step it grows and shrinks in */
    w32(0x009B61C0, 0);                                          /* no heap may grow */
}
static ppu_context s_regs;
static uint32_t sizeOf()
{
    switch (rnd(10)) {
    case 0: return rnd(12);
    case 1: case 2: case 3: return rnd(64);
    case 4: case 5: return rnd(256);
    case 6: return 16 * rnd(20) + 12;
    case 7: case 8: return rnd(2000);
    default: return rnd(16) ? rnd(30000) : 0xFFFFFF00u + rnd(256);
    }
}
struct Block { Addr at; uint32_t bytes; };
static Block s_block[4000];
static int s_blocks;
static bool inUse(Addr at, uint32_t bytes)
{
    for (int k = 0; k < s_blocks; k++) if (at < s_block[k].at + s_block[k].bytes && s_block[k].at < at + bytes) return true;
    return false;
}
static void runs(const char* name, bool (*pc)(ppu_context*), void (*game)(ppu_context*), bool returns)
{
    compare(name, pc, game, s_regs, returns, false);
}

/* an area with one block of the heap's memory, and its methods */
static Addr makeArea(uint32_t first, uint32_t least)
{
    const Addr area = room(0x40), methods = room(0x20), code = room(0x40);
    static const uint32_t kMethods[6] = {0x00361CE0, 0x00361A98, 0x00361B78, 0x00362680, 0x0031BBC0, 0x004D12F0};
    for (int k = 0; k < 6; k++) { w32(code + 8 * k, kMethods[k]); w32(code + 8 * k + 4, kToc); w32(methods + 4 * k, code + 8 * k); }
    w32(area, methods);
    w32(area + 0x20, least);
    const Addr blocks = room(12 * 64), scopes = room(8 * 64);
    w32(area + 12, blocks); w32(area + 16, first ? 1 : 0); w32(area + 24, 64);
    w32(area + 0x24, scopes); w32(area + 0x30, 64);
    if (first) { const Addr at = room(first, 128); w32(blocks, at); w32(blocks + 4, at + first); w32(blocks + 8, at); }
    return area;
}

static void makeWorld(uint32_t bytes, uint32_t trimAt)
{
    clearArena();
    const Addr thread = room(16), fixed = room(64);
    w32(thread + 4, kMe);
    s_regs.gpr[13] = thread + 0x7030;
    w32(kFixed, fixed); w32(kFixed + 4, fixed + 64); makeLock(kFixed + 8); w8(kFixed + 0x20, 1);
    w32(0x009EED50, 0); w32(0x009EED54, 0);
    makeHeap(bytes, trimAt);
}

/* The same frames with one version or the other: scopes inside each other, pieces of all sizes. Nobody may get what somebody else has, a
 * scope's end gives back what it got and nothing else. -> how many blocks the areas had to ask the heap for */
static int frames(bool pc)
{
    static struct Piece { Addr at; uint32_t bytes; int scope; } piece[4000];
    const auto run = [&](bool (*mine)(ppu_context*), void (*game)(ppu_context*)) {
        ppu_context c = s_regs;
        if (!pc || !mine(&c)) game(&c);
        return (uint32_t)c.gpr[3];
    };
    int blocks = 0;
    s_seed = 0x1234567890ABCDEFull;
    for (int round = 0; round < 40; round++) {
        makeWorld(0x80000, 0xFFFFFFFF);
        const Addr area[2] = {makeArea(2048, 512), makeArea(0, 4096)}, pair = kStack + 0x100;
        for (int frame = 0; frame < 40; frame++) {
            int stack[40], open = 0, pieces = 0;
            for (int step = 0; step < 120; step++) {
                const int what = (int)rnd(8), k = (int)rnd(2);
                if (what == 0 && open < 30) { s_regs.gpr[3] = area[k]; run(game::area_open, func_00362588); stack[open++] = k; }
                else if (what == 1 && open) {
                    const int whose = stack[--open];
                    s_regs.gpr[3] = area[whose];
                    run(game::area_close, func_00362820);
                    for (int i = pieces; i--;) if (piece[i].scope == open) piece[i] = piece[--pieces];
                    for (int i = 0; i < pieces; i++) for (uint32_t b = 0; b < piece[i].bytes; b += 16) if (r32((piece[i].at + b + 3) & ~3u) != piece[i].at) { fprintf(stderr, "a piece changed\n"); s_failed++; b = piece[i].bytes; }
                } else {
                    int whose = -1;                              /* the innermost scope of that area: whose piece it is */
                    for (int i = open; i-- && whose < 0;) if (stack[i] == k) whose = i;
                    if (whose < 0) continue;
                    const uint32_t bytes = 4 + rnd(rnd(4) ? 300 : rnd(4) ? 5000 : 40000);
                    w32(pair, bytes); w32(pair + 4, 16);
                    s_regs.gpr[3] = area[k]; s_regs.gpr[4] = pair;
                    const uint32_t had = r32(area[k] + 16);
                    const Addr at = run(ask, func_00361CE0);
                    blocks += (int)(r32(area[k] + 16) - had);
                    if (!at || (at & 15)) { fprintf(stderr, "no piece of %u bytes: %08X\n", bytes, at); s_failed++; return blocks; }
                    for (int i = 0; i < pieces; i++) if (at < piece[i].at + piece[i].bytes && piece[i].at < at + bytes) { fprintf(stderr, "a piece lies in another one\n"); s_failed++; break; }
                    for (uint32_t b = 0; b + 4 <= bytes; b += 4) w32(at + b, at);
                    piece[pieces++] = Piece{at, bytes & ~3u, whose};
                }
            }
            while (open) { s_regs.gpr[3] = area[stack[--open]]; run(game::area_close, func_00362820); }
        }
        for (int k = 0; k < 2; k++) {                            /* the heap is whole again without what the areas keep */
            const uint32_t first = k ? 0 : 1, count = r32(area[k] + 16);
            for (uint32_t i = first; i < count; i++) { s_regs.gpr[3] = r32(r32(area[k] + 12) + 12 * i); run(game::memory_delete, func_003621E0); }
        }
        if (r32(kState + 12) + r32(kState + 8) != 0x80000 - 48 && r32(kState + 12) != 0x80000 - 48) { fprintf(stderr, "memory is missing: %X + %X\n", r32(kState + 12), r32(kState + 8)); s_failed++; }
    }
    return blocks;
}

/* ticks for a block taken and given back, with some hundred others there */
static double pairs(bool pc)
{
    s_seed = 0xFEDCBA9876543210ull;
    makeWorld(0x100000, 0xFFFFFFFF);
    s_blocks = 0;
    ppu_context c = s_regs;
    const uint64_t t0 = __rdtsc();
    for (int step = 0; step < 400000; step++) {
        const uint32_t k = rnd(400), bytes = rnd(8) ? 16 + rnd(200) : rnd(3000);
        if ((int)k < s_blocks) {
            c.gpr[3] = s_block[k].at;
            if (pc) game::memory_delete(&c); else func_003621E0(&c);
        }
        c.gpr[3] = bytes;
        if (pc) game::memory_new(&c); else func_003624D0(&c);
        if ((int)k >= s_blocks) k == (uint32_t)s_blocks ? (void)(s_block[s_blocks++].at = (uint32_t)c.gpr[3]) : (void)(c.gpr[3] = (uint32_t)c.gpr[3], pc ? (void)game::memory_delete(&c) : func_003621E0(&c));
        else s_block[k].at = (uint32_t)c.gpr[3];
    }
    return (double)(__rdtsc() - t0) / 400000;
}

int main(int argc, char** argv)
{
    if (argc < 3) _putenv("PS3_PC_AREA_KEEP=0");                 /* the compared part: as the game does it */
    start(argc > 1 ? argv[1] : 0);
    s_answer = answer;
    s_silent = silent;
    cleanContext(&s_regs);
    if (argc >= 3) {
        const int game = frames(false), pc = frames(true);
        printf("areas ask the heap for %d blocks, with blocks that stay for %d, %d errors\n", game, pc, s_failed);
        const double a = pairs(false), b = pairs(true);
        printf("a block taken and given back: %.0f ticks (without the library's lock, four calls), PC version %.0f\n", a, b);
        return s_failed != 0;
    }
    s_memory[0].bytes = 0x60000;
    watch(0x009B6000, 0x1000);
    watch(0x00925800, 0x40);
    int takes = 0, gives = 0, full = 0, scopes = 0, asked = 0;

    /* the heap */
    for (int round = 0; round < 60; round++) {
        makeWorld(round % 3 == 0 ? 0x4000 : round % 3 == 1 ? 0x20000 : 0x40000, round % 4 == 0 ? 0x3000 : 0xFFFFFFFF);
        w32(0x009EED50, round % 7 == 6 ? 0x009EED60 : 0);
        const Addr fixed = r32(kFixed);
        s_blocks = 0;
        const int most = 10 + (int)rnd(round % 3 == 0 ? 60 : 400);
        for (int step = 0; step < 1200; step++) {
            const bool take = !s_blocks || rnd(100) < (s_blocks < most ? 65u : 35u);
            const uint32_t bytes = sizeOf(), way = rnd(5);
            if (rnd(50) == 0 && r32(kState + 28) == 0xFFFFFFFF && (!take || (bytes < 2000 && r32(kState + 12) > 4000))) w32(kState + 440, 0x01000777);      /* (the library waits for it) */
            if (take) {
                uint32_t wants = bytes;
                if (way == 0) { s_regs.gpr[3] = kState; s_regs.gpr[4] = bytes; runs("heap_take", game::heap_take, func_004541D0, true); }
                else if (way == 1) { s_regs.gpr[3] = bytes; wants = (int32_t)bytes < 4 ? 4 : bytes; runs("memory_new", game::memory_new, func_003624D0, true); }
                else if (way == 2) { s_regs.gpr[3] = bytes; s_regs.gpr[4] = 4u << rnd(3); wants = (int32_t)bytes < 4 ? 4 : bytes; runs("memory_new_aligned", game::memory_new_aligned, func_003622E0, true); }
                else {
                    const Addr pair = kStack + 0x100;
                    w32(pair, bytes); w32(pair + 4, 16);
                    s_regs.gpr[3] = pair;
                    runs("memory_new_pair", game::memory_new_pair, func_003622B8, true);
                }
                const Addr at = (uint32_t)s_after[1].gpr[3];
                takes++;
                if (!at) { full++; continue; }
                if (at < s_heapFrom || at + wants > s_heapTo || (at & 15) || inUse(at, wants)) { fprintf(stderr, "memory %08X (%u) is no good\n", at, wants); s_failed++; }
                for (uint32_t k = 0; k < wants && k < 64; k++) w8(at + k, (uint8_t)rnd());
                s_block[s_blocks++] = Block{at, wants};
            } else {
                const int k = rnd(4) ? (int)rnd((uint32_t)s_blocks) : s_blocks - 1;
                const Block one = s_block[k];
                s_block[k] = s_block[--s_blocks];
                gives++;
                s_regs.gpr[3] = kState; s_regs.gpr[4] = one.at;
                if (rnd(2)) runs("heap_release", game::heap_release, func_00453480, false);
                else {
                    s_regs.gpr[3] = one.at;
                    if (rnd(40) == 0) { s_regs.gpr[3] = rnd(2) ? 0 : fixed + 16; s_block[s_blocks++] = one; }      /* (nothing to give back) */
                    runs("memory_delete", game::memory_delete, func_003621E0, false);
                }
            }
        }
    }
    const int declined = s_declined;

    fprintf(stderr, "%d taken, %d given back, %d times no memory, %d waits for the lock, %d declined\n", takes, gives, full, s_waited, declined);
    /* a heap that has to grow or to shrink while another thread has its lock: the game's version, which does that, gets its arguments */
    for (int round = 0; round < 64; round++) {
        const bool take = round & 1;
        makeWorld(0x4000, take ? 0xFFFFFFFF : 0x100);
        ppu_context c = s_regs;
        c.gpr[3] = kState; c.gpr[4] = 64;
        if (!take) { game::heap_take(&c); c.gpr[4] = (uint32_t)c.gpr[3]; c.gpr[3] = kState; }
        else c.gpr[4] = 0x5000 + 16 * (uint32_t)round;
        w32(kState + 440, 0x01000777);
        const uint64_t r4 = c.gpr[4];
        const bool done = take ? game::heap_take(&c) : game::heap_release(&c);
        if (done || c.gpr[3] != kState || c.gpr[4] != r4) {
            if (s_failed++ < 4) fprintf(stderr, "%s: %s, r3 %X r4 %X\n", take ? "heap_take" : "heap_release", done ? "not left to the game" : "left with other arguments", (uint32_t)c.gpr[3], (uint32_t)c.gpr[4]);
        }
    }
    for (int round = 0; round < 120; round++) {
        makeWorld(0x30000, 0xFFFFFFFF);
        const Addr area[2] = {makeArea(round % 5 ? 2048 : 0, 512), makeArea(1024, 1024)};
        int stack[40], open = 0;
        for (int step = 0; step < 300; step++) {
            const int what = (int)rnd(10);
            const int k = (int)rnd(2);
            if (what < 2 && open < 40) { s_regs.gpr[3] = area[k]; runs("area_open", game::area_open, func_00362588, true); stack[open++] = k; scopes++; }
            else if (what < 4 && open) {
                const int whose = stack[--open];
                s_regs.gpr[3] = area[whose];
                runs("area_close", game::area_close, func_00362820, false);
            } else {
                const Addr pair = kStack + 0x100;
                w32(pair, rnd(12) ? rnd(rnd(4) ? 300 : 3000) : 0); w32(pair + 4, 4u << rnd(6));
                s_regs.gpr[3] = area[k]; s_regs.gpr[4] = pair;
                runs("area_ask", ask, k ? func_00361A30 : func_00361CE0, true);
                asked++;
                s_regs.gpr[4] = (uint32_t)s_after[1].gpr[3];
                runs("memory_return", game::memory_return, func_00361B78, false);
            }
        }
        while (open) { s_regs.gpr[3] = area[stack[--open]]; runs("area_close", game::area_close, func_00362820, false); }
        if (r32(kFixed + 8) != 0xFFFFFFFF || r32(kFixed + 20)) { fprintf(stderr, "the areas' lock is left over\n"); s_failed++; }
    }
    printf("%d runs, %d declined, %d different (%d scopes, %d pieces of areas)\n", s_run, s_declined, s_failed, scopes, asked);
    fflush(stdout);
    if (argc > 1) { _putenv("PS3_PC_AREA_KEEP="); if (_spawnl(_P_WAIT, argv[0], argv[0], argv[1], "areas", (char*)0)) s_failed++; }
    return s_failed != 0;
}
