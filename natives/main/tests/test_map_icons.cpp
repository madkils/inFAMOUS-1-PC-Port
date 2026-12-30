/* The icons on the map next to the translated layer: random kinds, icons that come, go, pulse, turn and are too far away, with the small map,
 * the large one and none. Compared is what each picture is drawn with (the lists themselves lie elsewhere), and what stays in the icons. */
// pc: map_icons.cpp
// translated: 0034CE38 004CF698 0048E9D0 0046DD88 00470010
#include "translated_harness.h"

using namespace harness;

static float s_scale, s_angle;
static Addr s_scratch, s_scratchAt;
struct Draw { Addr picture; float depth; int from, count; };
struct Drawn { int draws, quads; Draw draw[64]; uint32_t quad[1024][13]; } static s_drawn[2];
static Drawn* s_now;

static uint64_t answer(ppu_context* c, uint32_t address, int)
{
    const Addr r3 = (uint32_t)c->gpr[3], r4 = (uint32_t)c->gpr[4];
    switch (address) {
    case 0x00346830: c->fpr[1] = s_scale; return r3;
    case 0x0034CDD0: c->fpr[1] = s_angle; return r3;
    case 0x004447C0: c->fpr[1] = (float)__builtin_fmod((float)c->fpr[1], (float)c->fpr[2]); return r3;
    case 0x00362588: s_scratchAt = s_scratch; return 0;
    case 0x00361A30: { const Addr at = s_scratchAt; s_scratchAt += (r32(r4) + 15) & ~15u; memset(vm_base + at, 0xCD, r32(r4)); return at; }
    case 0x0034A358: w8(r4 + 64, 8); w32(r4 + 48, 0xFFFFFFFF); return 0;
    case 0x004D0D40: w32(r3 + 4, r4); return 0;
    case 0x00347780: {
        const Addr quads = r32((uint32_t)c->gpr[6]), list = r32((uint32_t)c->gpr[7]);
        const int count = (int)r32((uint32_t)c->gpr[7] + 4);
        if (!count) return 0;
        Draw& d = s_now->draw[s_now->draws++];
        d = Draw{r3, (float)c->fpr[1], s_now->quads, count};
        for (int k = 0; k < count; k++) memcpy(s_now->quad[s_now->quads++], vm_base + quads + 52 * r16(list + 2 * (uint32_t)k), 52);
        return 0;
    }
    }
    return 0;
}
/* (memory is asked for in fewer steps, a picture without icons is not drawn, the game's empty destructors are not called) */
static bool silent(uint32_t address) { return address != 0x0034A358 && address != 0x004D0D40; }
static bool run(ppu_context* c) { s_now = &s_drawn[0]; s_now->draws = s_now->quads = 0; const bool r = game::map_icons(c); s_now = &s_drawn[1]; s_now->draws = s_now->quads = 0; return r; }

int main(int argc, char** argv)
{
    start(argc > 1 ? argv[1] : 0);
    s_answer = answer;
    s_silent = silent;
    s_memory[0].bytes = 0x20000;
    s_scratch = kArena + 0x40000;
    ppu_context c;
    int quads = 0, draws = 0, gone = 0, edges = 0;
    uint64_t ticks[2] = {0, 0};
    for (int round = 0; round < 6000; round++) {
        clearArena();
        const Addr methods = room(16), code = room(16), map = room(0x300, 16), which = room(16), layer = room(0x100), owner = room(0x110);
        w32(0x00925944, methods); w32(methods, code); w32(code, 0x00361A30); w32(code + 4, 0x0078BFC0);
        const int way = (int)rnd(4);                             /* no map, the large one, the small one twice */
        w32(0x00922FA0 + 0x17E4, way ? map : 0);
        wf(0x00922FA0 + 0x17E0, rndf(0.001f, 2));
        w3(0x00922FA0 + 0x1A50, 0, 1, 1, 1);
        s_scale = rndf(0.2f, 3); s_angle = rndf(-3.2f, 3.2f);
        w32(map + 0x14, which); w32(which + 12, rnd(3));
        w3(map + 0x2C0, rndf(-3000, 3000), rndf(-3000, 3000), rndf(-900, 900), 1);
        wf(map + 0x2D0, rndf(10, 3000)); wf(map + 0x2E8, rnd(8) ? rndf(0.2f, 2) : -1.0f); w8(map + 0x2EC, way > 1 ? 1 : 0);
        const uint32_t now = rnd(0x7FFFFFF);
        w32(0x007BC650 + 0x24, now);

        const int kinds = 1 + (int)rnd(12), pictures = 1 + (int)rnd(10), icons = (int)rnd(rnd(3) ? 30 : 200);
        const Addr kind = room((uint32_t)kinds * 96), picture = room((uint32_t)pictures * 24), icon = room((uint32_t)icons * 68 + 4), of = room((uint32_t)kinds * 12);
        w32(layer + 0x14, owner); w32(owner + 0x100, kind);
        w32(layer + 0xA0, icon); w32(layer + 0xA4, (uint32_t)icons);
        w32(layer + 0xB0, of);
        w32(layer + 0xC0, picture); w32(layer + 0xC4, (uint32_t)pictures);
        w32(layer + 0xD0, rnd((uint32_t)icons + 1)); w32(layer + 0xD8, rnd(2) ? 0xFFFFFFFF : rnd()); w32(layer + 0xDC, now - rnd(400000));
        for (int k = 0; k < kinds; k++) {
            const Addr at = kind + 96 * (uint32_t)k;
            for (uint32_t e = 0; e < 24; e += 12) { wf(at + e, rndf(0, 1)); wf(at + e + 4, rndf(0, 80)); wf(at + e + 8, rnd(4) ? rndf(0, 2) : 0); }
            for (uint32_t e = 24; e < 48; e += 12) { wf(at + e, rndf(0, e == 24 ? 1.0f : 60.0f)); wf(at + e + 4, rnd(2) ? 0 : rndf(0, 2)); wf(at + e + 8, rndf(0.1f, 4)); }
            w32(at + 0x38, rnd(4) ? 0xFFFFFFFF : rnd(3));
            wf(at + 0x3C, rnd(2) ? -1 : rndf(0, 4000));
            wf(at + 0x40, rnd(9) ? rndf(-1, 1) : -0.0f);
            w8(at + 0x50, rnd(2)); w8(at + 0x51, rnd(3) == 0);
            for (uint32_t e = 0; e < 12; e += 4) w32(of + 12 * (uint32_t)k + e, rnd(8) ? picture + 24 * rnd((uint32_t)pictures) : 0);
        }
        for (int k = 0; k < icons; k++) {
            const Addr at = icon + 68 * (uint32_t)k;
            const bool near = rnd(2);
            w3(at, near ? rf(map + 0x2C0) + rndf(-900, 900) : rndf(-4000, 4000), near ? rf(map + 0x2C4) + rndf(-900, 900) : rndf(-4000, 4000), rndf(-1500, 1500));
            if (rnd(30) == 0) { w32(at, r32(map + 0x2C0)); w32(at + 4, r32(map + 0x2C4)); }
            wf(at + 0x20, rndf(1, 60)); wf(at + 0x24, rnd(3) ? -1 : rndf(0, 900)); wf(at + 0x28, rnd(20) ? rndf(-7, 7) : 0);
            w32(at + 0x2C, rnd()); w32(at + 0x34, now - (rnd(3) ? rnd(3000) : rnd(1000000))); w32(at + 0x38, rnd(3));
            w8(at + 0x40, (uint8_t)((rnd(5) == 0 ? 8 : 0) | (rnd(4) == 0 ? 4 : 0) | (rnd(3) == 0 ? 2 : 0) | rnd(2)));
            w8(at + 0x41, (uint8_t)rnd((uint32_t)kinds)); w8(at + 0x42, (uint8_t)rnd(256));
        }

        cleanContext(&c);
        c.gpr[3] = layer; c.gpr[4] = 0x30012340;
        s_now = &s_drawn[1];
        const int before = s_failed;
        compare("map_icons", run, func_0034CE38, c, false, false);
        const Drawn &p = s_drawn[0], &g = s_drawn[1];
        bool same = p.draws == g.draws && p.quads == g.quads && !memcmp(p.draw, g.draw, sizeof(Draw) * (size_t)g.draws);
        for (int k = 0; same && k < g.quads; k++) if (memcmp(p.quad[k], g.quad[k], 52)) {
            same = false;
            fprintf(stderr, "round %d (map %d): quad %d differs (game / pc):", round, way, k);
            for (int e = 0; e < 13; e++) if (p.quad[k][e] != g.quad[k][e]) fprintf(stderr, " [%d] %08X/%08X", e, __builtin_bswap32(g.quad[k][e]), __builtin_bswap32(p.quad[k][e]));
            fprintf(stderr, "\n");
        }
        if (!same) { s_failed++; fprintf(stderr, "round %d (map %d): %d draws with %d quads, the PC version %d with %d\n", round, way, g.draws, g.quads, p.draws, p.quads); }
        if (s_failed > before && s_failed > 6) break;
        quads += g.quads; draws += g.draws; gone += s_logs[1].n - 1; edges += way > 1;
        if (round % 4 == 0) {                                    /* how long they take, on what they left */
            for (int v = 0; v < 2; v++) {
                ppu_context t = c;
                s_drawn[1].draws = s_drawn[1].quads = 0;
                const uint64_t t0 = __rdtsc();
                if (v) func_0034CE38(&t); else game::map_icons(&t);
                ticks[v] += __rdtsc() - t0;
            }
        }
    }
    printf("%d runs, %d declined, %d different (%d draws, %d quads, %d icons gone); ticks a layer: %.0f, the PC version %.0f\n", s_run, s_declined, s_failed, draws, quads, gone,
           (double)ticks[1] / 1500, (double)ticks[0] / 1500);
    return s_failed != 0;
}
