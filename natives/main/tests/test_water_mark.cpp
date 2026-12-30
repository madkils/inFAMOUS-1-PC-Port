/* The bit that water gets in the stencil buffer (draw_materials.cpp, PS3_PC_WATER_MASK), against what the chip's registers hold: the game's own
 * functions set up the picture (0xBA628) and the lamps' group (0xBA040), then the water's material is drawn. Looked at: the test while
 * its parts are drawn, what stands in the registers behind it, and that nothing is written for another material or without a temporal method.
 *
 *   python -P natives/main/tests/against_translated.py test_water_mark.cpp --port <work/port of a finished build> */
// pc: draw_materials.cpp
// translated: 000BA628 000BA040 0041BE80 004198F0 004199A0 00419860 004196B0 00419380 0025AA18 003D6130 0041A1B0 003AA4C0
#include "translated_harness.h"
#include "material_records.h"
#include "ps3emu/pc_city_inf1.h"
#include "ps3emu/title_camera.h"

using namespace harness;
namespace game {                                                 /* what other steps of a material want from elsewhere */
bool patch_block(const ppu_context*, Addr, uint32_t, int32_t, const uint32_t (*)[4]) { return false; }
void material_begun(Addr) {}
const pcr_vprog* vertex_record(const ppu_context*, Addr) { return 0; }
void vertex_words(uint32_t) {}
uint32_t begun_program(const ppu_context*, Addr) { return 0; }
void program_copied(uint32_t) {}
}
static volatile uint32_t s_method;                               /* a temporal method runs */
static pc_city_host s_engine;
extern "C" const pc_city_host* pc_city_host_table(void) { return &s_engine; }

enum : uint32_t { kCommands = 0x008E40D4, kNever = 0xEEEEEEEE };
static uint32_t s_now[0x800], s_drawn[0x800];
static Addr s_read, s_buffer;
static int s_draws, s_bad;
#define CHECK(x) do { if (!(x)) { if (s_bad++ < 20) fprintf(stderr, "line %d: %s\n", __LINE__, #x); } } while (0)
static uint32_t reg(const uint32_t* g, uint32_t method) { return g[method >> 2]; }

/* the chip reads what was written since the last time */
static uint32_t chip()
{
    const Addr to = r32(kCommands + 8), from = s_read;
    while (s_read < to) {
        const uint32_t h = r32(s_read), n = h >> 18 & 0x7FF;
        for (uint32_t k = 0; k < n; k++) s_now[((h & 0x1FFC) >> 2) + k] = r32(s_read + 4 + 4 * k);
        s_read += 4 + 4 * n;
    }
    return to - from;
}
static void run(void (*f)(ppu_context*)) { ppu_context c; cleanContext(&c); f(&c); chip(); }

/* the material with one group that draws nothing: 0xB0720 is called for it, in the place of a draw */
static uint32_t draw(uint32_t methods)
{
    const Addr material = room(0x400), kind = room(0x80), list = room(16), head = room(16), group = room(0x60);
    w32(material, methods);
    w32(material + 8, kind);
    w32(material + 0x304, ~0u);
    w32(kind + 0x4C, list); w32(kind + 0x50, 1);
    w32(0x007CD084, head); w32(head, material); w32(head + 8, group);
    ppu_context c;
    cleanContext(&c);
    c.gpr[3] = material;
    s_draws = 0;
    CHECK(game::material_draw(&c));
    CHECK(s_draws == 1);
    return chip();
}

int main(int argc, char** argv)
{
    start(argc > 1 ? argv[1] : 0);
    s_answer = [](ppu_context*, uint32_t address, int) {
        if (address == 0x000B0720) { chip(); memcpy(s_drawn, s_now, sizeof s_drawn); s_draws++; }
        return (uint64_t)0;
    };
    s_engine.size = sizeof s_engine; s_engine.movers = &s_method;
    clearArena();
    s_buffer = room(0x8000);
    s_read = s_buffer;
    w32(0x009689A4, kCommands); w32(kCommands, s_buffer); w32(kCommands + 4, s_buffer + 0x7F00); w32(kCommands + 8, s_buffer);
    for (uint32_t& v : s_now) v = kNever;
    const Addr targets = room(0x40);                             /* the renderer's: -> {the depths' and normals' target, the scene's} */
    w32(0x007CD4A0, targets); w32(targets, room(0x200)); w32(targets + 4, room(0x200));
    w32(0x007CD080, room(0x800));                                /* the camera */

    const uint32_t kWater = 0x007259C8, others[] = {0x00725A28, 0x00725998, 0x00725938, 0x00725968, 0x007259F8};
    for (int picture = 0; picture < 4; picture++) {
        s_method = picture & 1 ? 16 : 0;
        run(func_000BA628);
        CHECK(reg(s_now, 0x328) == 1 && reg(s_now, 0x330) == 0x207 && reg(s_now, 0x334) == 0 && reg(s_now, 0x32C) == 7 && reg(s_now, 0x34C) == 7);
        CHECK(reg(s_now, 0x33C) == 0x1E00 && reg(s_now, 0x340) == 0x1E00 && reg(s_now, 0x344) == 0x1E01);
        run(func_000BA040);
        CHECK(reg(s_now, 0x328) == 0 && reg(s_now, 0x348) == 0);
        static uint32_t before[0x800];
        uint32_t plain = 0;
        for (const uint32_t m : others) {                        /* the kinds that draw into the water's own picture */
            plain = draw(m);
            CHECK(reg(s_drawn, 0x328) == 0 && reg(s_drawn, 0x348) == 0 && reg(s_drawn, 0x32C) == 0 && reg(s_drawn, 0x34C) == 0);
        }
        memcpy(before, s_now, sizeof before);
        const uint32_t bytes = draw(kWater);
        if (!s_method) CHECK(bytes == plain && !memcmp(before, s_now, sizeof before) && reg(s_drawn, 0x328) == 0);
        else {
            for (uint32_t side : {0u, 0x20u}) {                  /* front and back: compare, value, its mask, the three results, the write mask */
                CHECK(reg(s_drawn, 0x328 + side) == 1 && reg(s_drawn, 0x32C + side) == TITLE_STENCIL_WATER);
                CHECK(reg(s_drawn, 0x330 + side) == 0x207 && reg(s_drawn, 0x334 + side) == TITLE_STENCIL_WATER && reg(s_drawn, 0x338 + side) == 0xFF);
                CHECK(reg(s_drawn, 0x33C + side) == 0x1E00 && reg(s_drawn, 0x340 + side) == 0x1E00 && reg(s_drawn, 0x344 + side) == 0x1E01);
            }
            for (uint32_t k = 0; k < 0x800; k++) {               /* behind it only the comparison is another one, and the test is off */
                const uint32_t at = 4 * k;
                if (before[k] != s_now[k]) CHECK((at >= 0x330 && at <= 0x338) || (at >= 0x350 && at <= 0x358));
            }
            CHECK(reg(s_now, 0x328) == 0 && reg(s_now, 0x348) == 0 && reg(s_now, 0x32C) == 0 && reg(s_now, 0x34C) == 0);
            printf("water: %u bytes of commands, %u without the bit\n", bytes, plain);
        }
        const uint32_t left = r32(kCommands + 8) - s_buffer;
        CHECK(left < 0x7000);
    }
    printf("water_mark: %d wrong\n", s_bad);
    return s_bad != 0;
}
