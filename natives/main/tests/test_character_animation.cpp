/* A character's whole job (003F6FB8) next to the translated one, from the begin to the finished lists: skeletons with joints, floats,
 * programs of their own, inputs and outputs; steps of every kind that write commands or fail; matrices to several places. What
 * the tree writes is made up here (test_pose_trees.cpp has it). Every byte has to be the same, but for what lies behind the end
 * of a list in the buffers that are used again. */
// pc: animation_commands.cpp pose_rate.cpp command_lists.cpp
// translated: 003F6FB8 003F6160 003F72F8 003F88C8 003F78D0 003EF6C0 003EE530 003EF2D0 003F15C0 003F7758 003EE6C8 003F6C28 003F6450 003F6218 003F60A8 003F9460
// translated: 003F36A8 003F1A00 003F93D8 003EFDF8 003F7570 003F7528 003F74E0 003F7648 003F75B8 003F7600 003F7498 003F99C8 003F8DA8 003F9540 003F7E90 003F9E08
// translated: 003F9FA8 003FACD8 003F91B8 003FD7F0 003FDEF8 003FDB38 003F8318 003F8990 003F8B90 003F7D30 003F7BD8 003F7B08 003F7808 003EFFA0 003F0118 000286D8
// translated: 003F2EA0 003F0BD0 003F0A90 003EFF90 003F0BA0 003F0800 003F0900 003F1920 003F2E58 003F22E0 003F0660 003F04A8 003F02F0 003F0148 003F1948
// translated: 003FF4E8 003FFC10 003FED18 003FE350 003FE3A0 004FCC18 004FCC40 004FCC10 004FCC38 004FCC00 004FCC08 003FF320 003FF168 003FE690 003FE5D0 003FE7E8
// translated: 003FE770 003FE4A8 003FE540 003EE730 003EF048 003EF188 003EEBF8 003EEBD0 003EEA48 003EE598 003EE588 003EEE28 003EF698 003EF740
#include "translated_harness.h"

using namespace harness;

enum : uint32_t { kFirstTable = 0x0075EFC8, kSecondTable = 0x0075EFEC, kPlaces = 120, kSteps = 0x0002B000 };
static Addr s_context, s_job, s_manager, s_skeleton, s_out;
static uint32_t s_dice, s_trouble;
static int s_results[3], s_jobs, s_left;

static uint32_t dice(uint32_t address, uint32_t number) { uint32_t v = (s_dice ^ address * 2654435761u ^ number * 40503u) * 2246822519u; v ^= v >> 15; return v * 3266489917u >> 8; }
static void command(uint32_t halfwords, uint32_t bytes, uint32_t transfers, uint32_t before)
{
    ppu_context c;
    cleanContext(&c);
    c.gpr[1] -= 0x3000;
    c.gpr[3] = s_job; c.gpr[4] = halfwords; c.gpr[5] = bytes; c.gpr[6] = transfers; c.gpr[7] = before; c.gpr[8] = before * 4; c.gpr[9] = before != 0;
    func_003F2EA0(&c);
    Addr at = r32(s_job + 0x24);
    for (uint32_t k = 0; k < halfwords; k++) w16(at + 2 * k, (uint16_t)(0x100 + k));
    w32(s_job + 0x24, at + 2 * halfwords);
    for (uint32_t k = 0; k < transfers; k++) { const Addr e = r32(s_job + 0x28) + r32(s_job + 0x20); w32(e, 16); w32(e + 4, 0x30001000 + 16 * k); w32(s_job + 0x20, r32(s_job + 0x20) + 8); w32(s_job + 0x1C, r32(s_job + 0x1C) + 16); }
    w32(s_job + 0x78, r32(s_job + 0x78) | 0x80000000u);
}
/* the tree and the steps: some commands, the pose's places */
static uint64_t answer(ppu_context*, uint32_t address, int number)
{
    const uint32_t d = dice(address, (uint32_t)number);
    if (address == 0x003FD620) {
        const uint32_t joints = r16(s_skeleton + 0xC), channels = r16(s_skeleton + 0x12);
        for (int k = 0; k < 2; k++) {
            const uint32_t n = k ? channels : joints;
            if (!n || d % 400 == (uint32_t)k) continue;
            ppu_context c;
            cleanContext(&c);
            c.gpr[1] -= 0x3000;
            c.gpr[3] = s_context; c.gpr[4] = k ? 4 * ((n + 3) & ~3u) : 48 * n; c.gpr[5] = k + 1; c.gpr[7] = d % 300 == 7 ? n + 1 : n;
            func_003EF188(&c);
            w16(s_context + 0xF4 + 2 * k, (uint16_t)c.gpr[3]);
        }
        for (uint32_t k = 0; k < d % 9; k++) command(11, 100 + (d >> k & 0x1FF), 1 + (d >> k & 1), k == 1 ? 8 : 0);
    } else if (address - kSteps < 0x1000 && d % 3) command(3 + d % 7, d >> 4 & 0x7FF, d >> 9 & 3, 0);
    const uint32_t luck = dice(address + 1, (uint32_t)number) % s_trouble;
    return luck == 0 ? 0xC00A0001u + d % 3 : luck < 4 ? 0x800A0001u + d % 5 : 0;
}

static Addr skeleton()
{
    const Addr at = room(0x100);
    const uint32_t joints = rnd(12) ? 1 + rnd(rnd(4) ? 120 : 700) : 0, channels = rnd(3) ? rnd(60) : 0, floats = rnd(4) ? 1 + rnd(40) : 0;
    const uint32_t first = rnd(3), next = rnd(3), all = first + next + rnd(3);
    w16(at + 0xC, (uint16_t)joints); w16(at + 0xE, (uint16_t)rnd(20)); w16(at + 0x10, (uint16_t)joints); w16(at + 0x12, (uint16_t)channels);
    w8(at + 0x16, (uint8_t)all); w8(at + 0x17, (uint8_t)first); w8(at + 0x18, (uint8_t)next);
    w16(at + 0x1A, (uint16_t)floats); w16(at + 0x1C, (uint16_t)(rnd(2) ? 1 + rnd(8) : 0)); w16(at + 0x1E, (uint16_t)(rnd(3) ? 0 : 16 * (1 + rnd(20))));
    const uint32_t in = floats ? rnd(5) : 0, out = floats ? rnd(4) : 0;
    w8(at + 0x20, (uint8_t)in); w8(at + 0x21, (uint8_t)out); w16(at + 0x22, (uint16_t)rnd(2)); w16(at + 0x26, (uint16_t)(channels ? rnd(channels + 1) : 0));
    const Addr inputs = room(12 * in + 16), outputs = room(12 * out + 16), blocks = room(8 * all + 16);
    for (uint32_t k = 0; k < in; k++) { const Addr e = inputs + 12 * k; w16(e, (uint16_t)(rnd(3) ? 0x2B : rnd(3) ? 0x802B : 7)); w16(e + 2, (uint16_t)rnd(30)); w16(e + 4, (uint16_t)(64 + 16 * rnd(30))); w16(e + 6, (uint16_t)(4 * rnd(40))); w32(e + 8, 0x5000 + 16 * rnd(40)); }
    for (uint32_t k = 0; k < out; k++) { const Addr e = outputs + 12 * k; w16(e, (uint16_t)(rnd(4) ? 0x2E : 5)); w16(e + 2, (uint16_t)rnd(30)); w16(e + 6, (uint16_t)(4 * rnd(40))); }
    for (uint32_t k = 0; k < all; k++) { w16(blocks + 8 * k + 2, (uint16_t)(16 * (1 + rnd(rnd(5) ? 100 : 2500)))); w32(blocks + 8 * k + 4, 0x6000 + 16 * rnd(300)); }
    w32(at + 0x38, inputs - at); w32(at + 0x3C, outputs - at); w32(at + 0x4C, blocks - at); w32(at + 0x44, 0x7000 + 16 * rnd(50));
    return at;
}

/* The buffers are free again at the end. And a finished list of commands is filled up to sixteen bytes behind its end mark (0 or 1) with
 * what was in the buffer: the game's copy of the transfers takes 128 bytes where there are fewer than sixteen. */
static int s_filled;
static bool behindTheEnd(Addr at, uint32_t game, uint32_t pc)
{
    for (uint32_t k = 0; k < 3; k++) if (at - (r32(s_manager + 0x38 + 4 * k) + 16) < 0x3000) return true;      /* (the job is through: nothing in them is alive) */
    if (at - (r32(s_manager + 0x10)) >= r32(s_manager + 0x14) + 0x10000) return false;
    const Addr begin = at & ~15u, first = at + (game >> 16 == pc >> 16 ? 2 : 0);
    for (Addr h = begin; h < first; h += 2) if (r16(h) < 2) { s_filled++; return true; }
    return false;
}
static uint64_t s_ticks[2];
static bool pc(ppu_context* c)
{
    const ppu_context in = *c;
    const uint64_t t = __rdtsc();
    if (!game::character_animation(c)) { *c = in; s_left++; func_003F6FB8(c); }
    s_ticks[0] += __rdtsc() - t;
    return true;
}
static void translated(ppu_context* c) { const uint64_t t = __rdtsc(); func_003F6FB8(c); s_ticks[1] += __rdtsc() - t; }

int main(int argc, char** argv)
{
    start(argc > 1 ? argv[1] : 0);
    s_answer = answer;
    s_arguments = 4;
    s_unread = [](uint32_t address, int argument) { return address == 0x003FD620 && argument > 2; };
    s_memory[0].bytes = 0x40000;
    watch(0x009A2230, 32);
    int steps = 0;
    for (int round = 0; round < 30000; round++) {
        clearArena();
        s_dice = rnd();
        s_trouble = rnd(3) ? 100000 : 40;
        s_context = room(0x120); s_job = s_context + 0x58; s_out = room(32);
        s_manager = room(0x80);
        w32(s_manager, kFirstTable); w32(s_manager + 4, kSecondTable);
        const Addr memory = room(0x10000);
        w32(s_manager + 0x10, memory); w32(s_manager + 0x14, 0x10000);
        for (uint32_t k = 0; k < 3; k++) { const Addr b = room(0x3010); w32(b + 4, b); w32(b + 8, 0x3010); w32(b + 12, b + 16); w32(s_manager + 0x38 + 4 * k, b); }
        w32(s_manager + 0x20, 0x1F); w32(s_manager + 0x34, 0x400 << rnd(2)); w32(s_manager + 0x44, rnd(20) ? 0x1000 : 0);
        w32(s_job, rnd(6) ? 0xD000 : 0x2000); w32(s_job + 0xC, s_manager + 4); w32(s_job + 0x10, s_manager);
        for (int k = 0x18; k < 0x98; k += 4) if (k < 0x28 || (k > 0x64 && k < 0x84)) w32(s_job + k, rnd());      /* what the last one left */
        for (int k = 0xF4; k < 0x10C; k += 2) w16(s_context + k, (uint16_t)rnd());
        /* no places are taken; the entries are a list */
        const Addr entries = room(32 * kPlaces), table = room(4 * kPlaces);
        for (uint32_t k = 0; k < kPlaces; k++) w32(entries + 32 * k + 0x1C, k + 1 < kPlaces ? entries + 32 * (k + 1) : 0);
        w32(s_context, entries); w32(s_context + 4, entries); w32(s_context + 8, table);
        const uint32_t size = rnd(8) ? 0x1C000 : 0x4000, fields[] = {size, 3, 0, size, 0, 0, kPlaces};
        for (int k = 0; k < 7; k++) w32(s_context + 0x14 + 8 * k, fields[k]);

        s_skeleton = skeleton();
        const Addr job = room(0x20), tree = room(16), given = room(64), direct = room(16);
        w8(tree + 3, 1);
        w32(direct, 0x000286D8); w32(direct + 4, 0x0078BFC0);
        const uint32_t count = rnd(4) ? rnd(14) : 0, others = rnd(4);
        const Addr list = room(16 * count + 16), to = room(16 * others + 16);
        static const uint8_t kOrder[] = {0, 4, 1, 2, 3, 5, 6, 7, 8};
        for (uint32_t k = 0, order = 0; k < count; k++, steps++) {
            const Addr object = room(16), methods = room(32), code = room(16);
            w32(object, methods); w32(methods + 0x14, code); w32(code, kSteps + 16 * k); w32(code + 4, 0x0078BFC0);
            if (order < 8) order += rnd(3) ? 0 : 1 + rnd(8 - order > 3 ? 3 : 8 - order);
            w32(list + 16 * k, kOrder[order]);
            w32(list + 16 * k + 4, rnd(6) ? direct : code); w32(list + 16 * k + 12, object);
        }
        for (uint32_t k = 0; k < others; k++) {
            const Addr e = to + 16 * k, matrix = room(64);
            for (int i = 0; i < 16; i++) wf(matrix + 4 * i, rndf(-9, 9));
            w32(e, rnd(12) ? rnd(3) : rnd(7)); w32(e + 4, rnd(3) ? matrix : 0); w32(e + 8, 0x41230000 + 16 * rnd(1000)); w16(e + 12, (uint16_t)(rnd(3) ? 0 : rnd(100))); w16(e + 14, (uint16_t)(rnd(8) ? 1 + rnd(800) : 0));
        }
        w32(job, tree); w32(job + 4, rnd(2) ? given : 0); w32(job + 8, rnd(3) ? 0 : 0x42000000 + 16 * rnd(100)); w32(job + 12, others); w32(job + 16, to);
        w32(job + 0x14, count); w32(job + 0x18, count ? list : 0);
        memset(vm_base + 0x009A2230, 0, 32);
        w32(0x009A2244, s_context);

        ppu_context in;
        cleanContext(&in);
        in.gpr[3] = s_out; in.gpr[4] = job; in.gpr[5] = s_skeleton; in.gpr[6] = 0;
        compare("character_animation", pc, translated, in, true, false, behindTheEnd);
        const uint32_t r = (uint32_t)s_after[1].gpr[3];
        s_results[!r ? 0 : r & 0x40000000 ? 2 : 1]++;
        s_jobs += r32(s_job + 0x18);
    }
    printf("%d characters fine, %d with something missing, %d given up; %d steps, %d more jobs; %d left to the game; %d words of filling; %llu ticks instead of %llu\n", s_results[0], s_results[1], s_results[2], steps, s_jobs, s_left, s_filled,
           (unsigned long long)(s_ticks[0] / (uint64_t)s_run), (unsigned long long)(s_ticks[1] / (uint64_t)s_run));
    return finish("whole characters");
}
