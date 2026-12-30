/* A step of the animation job by a program of its own (003F33A8) next to the translated one: random parameters of all kinds, a memory
 * manager that has room, none, or a hole somewhere else. */
// pc: animation_commands.cpp pose_rate.cpp
// translated: 003F33A8 003F4C20 003F2EA0 003F0BD0 003F0A90 003EFF90 003F0800 003F0900 003FF4E8 003FF320 003FF168 003FE690 003FE5D0 003FE7E8 003FE770 003EFFA0 003F1948
#include "translated_harness.h"

using namespace harness;

int main(int argc, char** argv)
{
    start(argc > 1 ? argv[1] : 0);
    s_memory[0].bytes = 0x18000;
    uint64_t ticks[2] = {};
    static uint64_t *s_ticks;
    s_ticks = ticks;
    for (int round = 0; round < 60000; round++) {
        clearArena();
        const Addr job = room(0xA0), commands = room(0x400), entries = room(0x800), commandsBefore = room(0x400), entriesBefore = room(0x400);
        const Addr manager = room(0x80), methods = room(16), code = room(16), memory = room(0x4000);
        const bool tight = !rnd(30);
        w32(manager, methods); w32(methods + 8, code); w32(code, 0x003FF4E8); w32(code + 4, 0x0078BFC0);
        w32(manager + 0x10, memory); w32(manager + 0x14, tight ? rnd(600) : 0x4000);
        if (!rnd(12)) {                                          /* a finished list that lies lower than the next one will: the game puts that one in between */
            w32(manager + 0x10, memory + 0x100); w32(manager + 0x14, tight ? rnd(600) : 0x3F00);
            w32(memory + 4, memory); w32(memory + 8, 0x40); w32(memory + 12, memory + 16);
            w32(manager + 0x6C, memory); w32(manager + 0x70, memory);
        }
        w32(job, 0xF000); w32(job + 0xC, manager + 4); w32(job + 0x10, manager); w32(job + 0x14, manager);
        const uint32_t used = 8 * rnd(6), lists[2][8] = {{3, 16 * rnd(9), used, commands + 2 * rnd(9), entries, 0x800, commands, 0x400}, {2, 16, 24, commandsBefore, entriesBefore, 0x400, commandsBefore, 0x400}};
        for (int k = 0; k < 8; k++) { w32(job + 0x18 + 4 * k, lists[0][k]); w32(job + 0x48 + 4 * k, lists[1][k]); }
        w32(job + 0x78, (rnd(2) ? 0x80000000u : 0) + rnd(100));
        const Addr given = room(0x21C + 12 * 9);
        const uint32_t count = rnd(9);
        uint32_t bytes = 16, transfers = 1;
        w32(given, count);
        for (uint32_t i = 0; i < count; i++) {
            const Addr item = given + 0x21C + 12 * i;
            const uint32_t how = rnd(40) ? (rnd(3) ? rnd(3) : 4 + rnd(2)) : 7 + rnd(3);
            const auto block = [&](uint32_t size) { const Addr at = room(size + 32); for (uint32_t k = 0; k < size + 16; k += 4) w32(at + k, rnd() ^ rnd() << 16); return at; };
            w32(item, how);
            if (how == 1 || how == 2) {
                const uint32_t size = rnd(40) ? 16 * (1 + rnd(12)) - (rnd(3) ? 0 : rnd(13)) : 1 + rnd(20000);
                w32(item + 4, how == 2 && size > 1000 ? 48 : size);
                w32(item + 8, block(how == 1 && size > 1000 ? 16 : size > 1000 ? 48 : size) + (rnd(60) ? 0 : 8));
                bytes += (r32(item + 4) + 15) & ~15u; transfers += (r32(item + 4) + 0x3FFF) >> 14;
            } else if (how == 4 || how == 5) {
                const uint32_t parts = rnd(4);
                const Addr all = room(8 * parts + 8);
                for (uint32_t k = 0; k < parts || k < 1; k++) {
                    const uint32_t size = 16 * (1 + rnd(9));
                    w32(all + 8 * k, size); w32(all + 8 * k + 4, block(size));
                    bytes += size; transfers++;
                }
                w32(item + 4, all); w32(item + 8, parts);
            } else { w32(item + 4, rnd() << 16 | rnd(0x10000)); w32(item + 8, rnd()); }
        }
        w32(given + 4, bytes); w32(given + 16, transfers); w32(given + 20, 0);
        ppu_context c;
        cleanContext(&c);
        c.gpr[3] = job; c.gpr[4] = 16 * rnd(4096); c.gpr[5] = given;
        compare("module_command", [](ppu_context* p) { const uint64_t t = __rdtsc(); const bool r = game::module_command(p); s_ticks[0] += __rdtsc() - t; return r; },
                [](ppu_context* p) { const uint64_t t = __rdtsc(); func_003F33A8(p); s_ticks[1] += __rdtsc() - t; }, c, true, false);
    }
    printf("%llu ticks instead of %llu\n", (unsigned long long)(ticks[0] / 60000), (unsigned long long)(ticks[1] / 60000));
    return finish("module_command");
}
