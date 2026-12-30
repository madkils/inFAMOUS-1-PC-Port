/* The order of a view's parts next to the library's qsort with the game's comparison: few and many different numbers, sorted
 * ones, backwards ones, and lists that make a quick sort go deep. */
// pc: part_order.cpp
// translated: 0044A5A8 00449FC0 00449D60 00449A38 00449898 00449B88 00449EC0 000B0608
#include "translated_harness.h"

using namespace harness;

static uint64_t s_ticks[2];
static bool pc(ppu_context* c) { const uint64_t t = __rdtsc(); const bool r = game::parts_sort(c); s_ticks[0] += __rdtsc() - t; return r; }
static void translated(ppu_context* c) { const uint64_t t = __rdtsc(); func_0044A5A8(c); s_ticks[1] += __rdtsc() - t; }

int main(int argc, char** argv)
{
    start(argc > 1 ? argv[1] : 0);
    s_memory[0].bytes = 0x20000;
    long parts = 0;
    for (int round = 0; round < 20000; round++) {
        clearArena();
        const uint32_t count = rnd(4) ? rnd(60) : rnd(3) ? rnd(400) : rnd(2000), kinds = 1 + rnd(rnd(2) ? 6 : 60), spread = 1 + rnd(rnd(2) ? 3 : 1000), shape = rnd(6);
        const Addr list = room(4 * count + 16), compareAt = room(16), all = room(8 * count + 16);
        const Addr materials = kArena + 0x20000;                 /* (only read) */
        w32(compareAt, 0x000B0608); w32(compareAt + 4, 0x0078BFC0);
        for (uint32_t k = 0; k < kinds; k++) {
            const Addr m = materials + k * 0x400;
            w32(m + 0x324, rnd(5) - 1); w32(m + 0x328, rnd(5) - 1); w32(m + 0x32C, rnd(spread));
        }
        for (uint32_t i = 0; i < count; i++) {
            const uint32_t k = shape == 0 ? i * kinds / count : shape == 1 ? (count - 1 - i) * kinds / count : shape == 2 ? (i < count / 2 ? i : count - i) % kinds : rnd(kinds);
            w32(all + 8 * i, materials + k * 0x400);
            w32(all + 8 * i + 4, shape < 3 ? i / 7 : rnd(spread));
            w32(list + 4 * i, all + 8 * i);
        }
        const bool wide = count > 1 && !rnd(200);
        if (wide) w32(all + 4, 0x7FFFFFF0);
        ppu_context c;
        cleanContext(&c);
        c.gpr[3] = list; c.gpr[4] = count; c.gpr[5] = 4; c.gpr[6] = compareAt;
        if (!rnd(3) && !wide) {                                  /* once more, sorted already */
            compare("parts_sort", pc, translated, c, false, false);
            cleanContext(&c);
            c.gpr[3] = list; c.gpr[4] = count; c.gpr[5] = 4; c.gpr[6] = compareAt;
        }
        compare("parts_sort", pc, translated, c, false, false);
        parts += count;
    }
    printf("%ld parts, %.1f ticks a part instead of %.1f\n", parts, (double)s_ticks[0] / (double)parts, (double)s_ticks[1] / (double)parts);
    return finish("parts_sort");
}
