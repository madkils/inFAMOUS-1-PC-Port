/* One character's part of the animation job (003F6C28) next to the translated one: which functions it calls with what, in which
 * order, what it makes of their results, and the places of a pose nobody wants. */
// pc: animation_commands.cpp pose_rate.cpp
// translated: 003F6C28 000286D8 003F7648 003F7570 003EEBD0 003EEA48 003EE598 003EE730 003EE588
#include "translated_harness.h"

using namespace harness;

static uint32_t s_dice;
static uint64_t answer(ppu_context*, uint32_t address, int number)
{
    const uint32_t dice = (s_dice ^ address * 2654435761u ^ (uint32_t)number * 40503u) * 2246822519u >> 24;
    return dice < 6 ? 0xC00A0001u + dice % 3 : dice < 24 ? 0x800A0001u + dice % 5 : 0;
}

int main(int argc, char** argv)
{
    start(argc > 1 ? argv[1] : 0);
    s_answer = answer;
    s_arguments = 6;
    /* what the first ones take: the rest of the registers may hold anything */
    s_unread = [](uint32_t address, int argument) { return argument >= (address == 0x003FD620 ? 3 : address == 0x003F93D8 ? 1 : address == 0x003F6450 ? 6 : 4); };
    s_memory[0].bytes = 0x8000;
    watch(0x009A2230, 32);
    int unwanted = 0;
    for (int round = 0; round < 60000; round++) {
        clearArena();
        s_dice = rnd() ^ rnd() << 16;
        const Addr context = room(0x120), job = room(0x20), tree = room(16), skeleton = room(16), table = room(64), entries = room(64 * 32);
        w8(0x009A2230, (uint8_t)(rnd(100) != 0)); w32(0x009A2234, 0); w32(0x009A2244, context);
        w32(context + 0xF0, 1);                                  /* with statistics the game's own functions do what comes behind the tree (test_character_animation.cpp has the PC version) */
        w8(tree + 3, (uint8_t)(rnd(100) ? 1 + rnd(9) : 0));
        const uint32_t count = rnd(4) ? rnd(14) : 0;
        const Addr list = room(16 * count + 32), direct = room(16), other = room(16);
        w32(direct, 0x000286D8); w32(direct + 4, 0x0078BFC0);
        w32(other, 0x0002A000); w32(other + 4, 0x0078BFC0);
        for (uint32_t k = 0; k < count; k++) {
            const Addr object = room(16), methods = room(32), code = room(16);
            w32(object, methods); w32(methods + 0x14, code); w32(code, 0x0002B000 + 16 * k); w32(code + 4, 0x0078BFC0);
            w32(list + 16 * k, rnd(30) ? 0 : 1); w32(list + 16 * k + 4, rnd(6) ? direct : other); w32(list + 16 * k + 8, rnd()); w32(list + 16 * k + 12, object);
        }
        const bool wanted = rnd(4) != 0;
        w32(job, tree); w32(job + 4, rnd()); w32(job + 8, wanted ? rnd(3) : 0); w32(job + 12, wanted ? rnd(3) : 0); w32(job + 16, rnd());
        w32(job + 0x14, count); w32(job + 0x18, count || rnd(2) ? list : 0);
        /* the pose's places: joints, floats and something behind them */
        const uint32_t places = rnd(4), room16 = 64;
        uint32_t at = 0;
        for (uint32_t k = 0; k < places; k++) {
            const Addr e = entries + 32 * k;
            w32(e, k + 1); w32(e + 0x10, at); w32(e + 0x14, 16 + 16 * rnd(20)); w32(e + 0x1C, rnd());
            if (k < 2) w16(context + 0xF4 + 2 * k, (uint16_t)(at | 3));
            at += r32(e + 0x14);
            w32(table + 4 * k, e);
        }
        const uint32_t fields[] = {0x8000, 3, at, 0x8000, places, 0, room16 / 4};
        w32(context + 8, table); w32(context + 4, entries + 32 * places);
        for (int k = 0; k < 7; k++) w32(context + 0x14 + 8 * k, fields[k]);
        unwanted += !r32(job + 8) && !r32(job + 12);
        ppu_context c;
        cleanContext(&c);
        c.gpr[3] = job; c.gpr[4] = skeleton;
        compare("character_job", game::character_job, func_003F6C28, c, true, false);
    }
    printf("%d poses that nobody wants\n", unwanted);
    return finish("character_job");
}
