/* The lists for the steps of particles and arcs next to the translated ones: random blocks with and without all that may be missing. */
// pc: effect_jobs.cpp
// translated: 002235C0 0022E680
#include "translated_harness.h"

using namespace harness;

static struct Sent { uint32_t head[5], count, entry[128][3]; } s_sent[2];
static int s_which;
static Addr s_scratch;
static uint64_t answer(ppu_context* c, uint32_t address, int)
{
    if (address == 0x00361A30) return s_scratch;
    if (address == 0x002CF5C8) {
        Sent& s = s_sent[s_which];
        s.count = (uint32_t)c->gpr[6];
        for (int k = 0; k < 3; k++) s.head[k] = (uint32_t)c->gpr[3 + k];
        s.head[3] = (uint32_t)c->gpr[8];
        for (uint32_t k = 0; k < s.count && k < 128; k++) for (uint32_t e = 0; e < 3; e++) s.entry[k][e] = r32((uint32_t)c->gpr[7] + 12 * k + 4 * e);
        w32((uint32_t)c->gpr[3] + 8, s.count);
    }
    return 0;
}
static bool silent(uint32_t) { return true; }
static bool particles(ppu_context* c) { s_which = 0; const bool r = game::particles_send(c); s_which = 1; return r; }
static bool arcs(ppu_context* c) { s_which = 0; const bool r = game::arcs_send(c); s_which = 1; return r; }

int main(int argc, char** argv)
{
    start(argc > 1 ? argv[1] : 0);
    s_answer = answer;
    s_silent = silent;
    s_memory[0].bytes = 0x8000;
    s_scratch = kArena + 0x10000;
    ppu_context c;
    int entries = 0;
    for (int round = 0; round < 20000; round++) {
        clearArena();
        const Addr methods = room(16), code = room(16), out = room(16), shared = room(320), settings = room(0x100), block = room(0x100);
        w32(0x00925944, methods); w32(methods, code); w32(code, 0x00361A30); w32(code + 4, 0x0078BFC0);
        w8(shared + 0x7C, rnd(2));
        w16(settings + 0x84, rnd(2) ? rnd(90) : 0); w16(settings + 0x86, rnd(90)); w16(settings + 0x88, rnd(90));
        w32(block + 0x88, rnd(400)); w32(block + 0xAC, rnd(2) ? rnd() : 0); w8(block + 0xB6, (uint8_t)rnd(256));
        cleanContext(&c);
        const Addr stack = (uint32_t)c.gpr[1];
        c.gpr[3] = out; c.gpr[4] = shared; c.gpr[5] = settings; c.gpr[6] = rnd(); c.gpr[7] = block;
        for (int r = 8; r <= 10; r++) c.gpr[r] = rnd(2) ? rnd() : 0;
        for (uint32_t k = 0x70; k < 0xA0; k += 4) w32(stack + k, rnd(3) ? rnd() : 0);
        const int forces = rnd(3) ? 0 : (int)rnd(40);
        Addr last = stack + 0x84;
        for (int k = 0; k < forces; k++) { const Addr force = room(48); w32(last, force); last = force + 0x2C; }
        w32(last, 0);
        w32(stack + 0x8C, (uint32_t)forces);
        memset(s_sent, 0, sizeof s_sent);
        const bool first = round & 1;
        if (first) compare("particles_send", particles, func_002235C0, c, true, false);
        else compare("arcs_send", arcs, func_0022E680, c, true, false);
        if (memcmp(&s_sent[0], &s_sent[1], sizeof(Sent)) || !s_sent[0].count) { if (s_failed++ < 5) fprintf(stderr, "round %d: %u entries, the PC version %u, or others\n", round, s_sent[1].count, s_sent[0].count); }
        entries += (int)s_sent[1].count;
    }
    printf("%d runs, %d declined, %d different (%d entries)\n", s_run, s_declined, s_failed, entries);
    return s_failed != 0;
}
