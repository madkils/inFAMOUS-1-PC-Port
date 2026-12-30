/* The formats of the vertex inputs that a material sets: one command here, sixteen in the game. What the chip's registers hold after
 * it is compared, not the bytes. */
// pc: draw_materials.cpp
// translated: 0025AA18 003D6130 0041A1B0 003AA4C0
#include "translated_harness.h"
#include "material_records.h"
#include "ps3emu/pc_city_inf1.h"

using namespace harness;
namespace game {                                                 /* what other steps of a material want from elsewhere */
bool patch_block(const ppu_context*, Addr, uint32_t, int32_t, const uint32_t (*)[4]) { return false; }
void material_begun(Addr) {}
const pcr_vprog* vertex_record(const ppu_context*, Addr) { return 0; }
void vertex_words(uint32_t) {}
uint32_t begun_program(const ppu_context*, Addr) { return 0; }
void program_copied(uint32_t) {}
}
extern "C" const pc_city_host* pc_city_host_table(void) { static pc_city_host none; return &none; }

struct Registers { uint32_t r[0x800]; uint32_t bytes; };
static void parse(Registers* g, Addr from, Addr to)
{
    for (uint32_t& v : g->r) v = 0xEEEEEEEE;
    g->bytes = to - from;
    while (from < to) {
        const uint32_t h = r32(from), n = h >> 18 & 0x7FF;
        for (uint32_t k = 0; k < n; k++) g->r[((h & 0x1FFC) >> 2) + k] = r32(from + 4 + 4 * k);
        from += 4 + 4 * n;
    }
}

int main(int argc, char** argv)
{
    start(argc > 1 ? argv[1] : 0);
    s_answer = [](ppu_context*, uint32_t, int) { return (uint64_t)0; };
    int bad = 0, runs = 0;
    uint64_t bytes[2] = {};
    for (; runs < 20000; runs++) {
        clearArena();
        const Addr material = room(0x400), kind = room(0x80), list = room(128), head = room(16), buffer = room(4096), was = 0x009689A4;
        w32(material + 8, kind);
        w32(material + 0x304, ~0u);
        const int many = rnd(50) == 0 ? 0 : rnd(50) == 0 ? 256 : 1 + rnd(16);
        w32(kind + 0x4C, list); w32(kind + 0x50, many);
        for (int k = 0; k < 16; k++) w32(list + 4 * k, rnd(16) << 16 | (rnd() & 0xFFFF));
        w32(0x007CD084, head); w32(head, 0); w32(head + 8, 0);
        static Registers g[2];
        const uint32_t mark = rnd(3) == 0;
        for (int pass = 0; pass < 2; pass++) {
            w32(was, 0x008E40D4); w32(0x008E40D4, buffer); w32(0x008E40D4 + 4, buffer + 4000); w32(0x008E40D4 + 8, buffer);
            w32(0x00906490 + 0x7D4, mark);
            ppu_context c;
            cleanContext(&c);
            c.gpr[3] = material;
            if (pass) func_0025AA18(&c); else if (!game::material_draw(&c)) { fprintf(stderr, "declined\n"); return 1; }
            parse(&g[pass], buffer, r32(0x008E40D4 + 8));
            bytes[pass] += g[pass].bytes;
            if (r32(0x00906490 + 0x7D4)) bad++;
        }
        if (memcmp(g[0].r, g[1].r, sizeof g[0].r) && bad++ < 4)
            for (int k = 0; k < 0x800; k++) if (g[0].r[k] != g[1].r[k]) fprintf(stderr, "run %d: %04X game %08X pc %08X\n", runs, 4 * k, g[1].r[k], g[0].r[k]);
    }
    printf("vertex_formats: %d runs, %d different; bytes of commands: %llu, the game's %llu\n", runs, bad, (unsigned long long)bytes[0], (unsigned long long)bytes[1]);
    return bad != 0;
}
