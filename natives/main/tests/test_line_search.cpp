/* The search along a line through all bodies (002065C0) where the PC version leaves it to the game: a surface whose matrix has no inverse, and
 * in every second round a body whose box was not up to date, which a function of the game puts right first. The game's version begins anew, so
 * it has to find the world, the ends of the line and the question where they were. */
// pc: walk_areas.cpp collision.cpp
// translated: 002065C0
#include "translated_harness.h"

using namespace harness;

static Addr s_world;
static uint64_t answer(ppu_context* c, uint32_t address, int)
{
    if (address == 0x00204138) w32(s_world + 0x124, 0);          /* the body's box is up to date */
    for (int r = 4; r < 11; r++) c->gpr[r] = 0xDEAD0000u + (uint32_t)r;      /* as any function of the game may */
    memset(&c->vr[2], 0x55, 2 * sizeof c->vr[2]);
    return 1;
}
static Addr surface(Addr next, float scale)
{
    const Addr at = room(0xC0), shape = room(0x100);
    for (uint32_t i = 0; i < 4; i++) wf(at + 0x40 + 20 * i, i < 3 ? scale : 1.0f);
    w3(at + 0x80, 0, 0, 0, 50);
    w32(at + 0x94, next); w32(at + 0xA0, shape);
    return at;
}

int main(int argc, char** argv)
{
    start(argc > 1 ? argv[1] : 0);
    s_answer = answer;
    for (int round = 0; round < 64; round++) {
        clearArena();
        s_world = room(0x140);
        const Addr body = room(0x90);
        w3(body, -50, -50, -50); w3(body + 16, 50, 50, 50);
        w32(body + 0x80, surface(0, 0.0f));
        w32(s_world + 0x11C, body);
        if (round & 1) w32(s_world + 0x124, body);
        ppu_context c;
        cleanContext(&c);
        for (uint32_t i = 0; i < 0x40; i += 4) w32((Addr)c.gpr[1] + 0x70 + i, 0);
        c.gpr[3] = s_world; c.gpr[9] = 0; c.gpr[10] = 7;
        const float line[2][4] = {{-100, (float)round / 8, 1, 1}, {100, 2, 3, 1}};
        for (int k = 0; k < 2; k++) for (int i = 0; i < 4; i++) { uint32_t v; memcpy(&v, &line[k][i], 4); c.vr[2 + k].w[i] = __builtin_bswap32(v); }
        const ppu_context in = c;
        const bool taken = game::world_trace_line(&c);
        const bool same = !memcmp(&c.gpr[1], &in.gpr[1], 3 * sizeof c.gpr[0]) && !memcmp(&c.gpr[9], &in.gpr[9], 2 * sizeof c.gpr[0]) && !memcmp(&c.vr[2], &in.vr[2], 2 * sizeof c.vr[2]);
        s_run++;
        s_declined += !taken;
        if (taken || !same) {
            if (s_failed++ < 4) fprintf(stderr, "run %d: %s\n", round, taken ? "taken, with a matrix that has no inverse" : "left to the game with other arguments");
        }
    }
    return finish("a line through all bodies");
}
