/* A job that is full, or has no job before it yet: closed and a new one begun (roomFor), with the game's own memory manager and its
 * three buffers. Clips, blends and room for others are written one after the other into one job; every byte has to be the same. */
// pc: animation_commands.cpp pose_rate.cpp command_lists.cpp
// translated: 003FAE70 003FA538 003F2EA0 003F0BD0 003F0A90 003EFF90 003F0BA0 003F7318 003F7380 003F0800 003F0900 003F1920 003F2E58 003F22E0
// translated: 003F0660 003F04A8 003F02F0 003F0148 003F15C0 003F1A00 003FF4E8 003FFC10 003FED18 003FE350 003FE3A0 004FCC18 004FCC40 004FCC10 004FCC38 004FCC00 004FCC08
// translated: 003FF320 003FF168 003FE690 003FE5D0 003FE7E8 003FE770 003FE4A8 003FE540 003EE730 003EFDF8 003F1948
#include "translated_harness.h"

using namespace harness;

enum : uint32_t { kDepth = 4, kFirstTable = 0x0075EFC8, kSecondTable = 0x0075EFEC };
static Addr s_context, s_job, s_pose, s_set, s_places, s_masks, s_skeleton, s_manager;
static int s_closed;

static Addr clip()
{
    const Addr at = room(0x80), parts = at + 0x40;
    w32(at + 4, r32(s_skeleton + 4));
    w16(at + 0xC, 2);
    w32(at + 0x14, 0x40);
    const uint32_t frames = rnd(3) ? 1 + rnd(3) : 0;
    w16(at + 0x20, frames == 2 ? 0x20 : frames == 3 ? 0x10 : 0);
    w16(at + 0x22, 1 + rnd(200));
    w32(at + 0x10, 0x3000);
    for (int k = 0; k < 4; k++) {
        const uint32_t bytes = 32 + rnd(rnd(4) ? 400 : 3000);
        const Addr data = room(64);
        for (uint32_t i = 0; i < 32; i += 4) w32(data + i, rnd() | rnd());
        w32(parts + 16 * k, data - at); w16(parts + 16 * k + 4, (uint16_t)bytes); w32(parts + 16 * k + 8, 0x4000);
        w16(parts + 16 * k + 0xC, (uint16_t)rnd(40)); w16(parts + 16 * k + 0xE, (uint16_t)(frames ? 16 + rnd(300) : 0));
    }
    return at;
}
static Addr block(uint32_t bytes) { const Addr at = room(16 + bytes); w32(at + 4, at); w32(at + 8, bytes + 16); w32(at + 12, at + 16); return at; }

/* the manager as it is at the start of a character: one buffer or none is taken, the job begins with the game's own code */
static void makeJob()
{
    s_manager = room(0x80);
    w32(s_manager, kFirstTable); w32(s_manager + 4, kSecondTable);
    const Addr memory = room(0x10000);
    w32(s_manager + 0x10, memory); w32(s_manager + 0x14, 0x10000);
    const uint32_t size = 0x400 << rnd(3);
    const bool shorter = !rnd(6);                                /* buffers of before the longest list there was: the game makes new ones */
    for (uint32_t k = 0; k < 3; k++) w32(s_manager + 0x38 + 4 * k, block(shorter && rnd(3) ? 0x80 + rnd(0x800) : 0x2000));
    w32(s_manager + 0x20, 0x1F); w32(s_manager + 0x34, 0x200 << rnd(3)); w32(s_manager + 0x44, rnd(8) ? size : 0);
    s_job = s_context + 0x58;
    w32(s_job, 0x800 + rnd(rnd(2) ? 0x1800 : 0xF000)); w32(s_job + 0xC, s_manager + 4); w32(s_job + 0x10, s_manager); w32(s_job + 0x14, s_manager);

    ppu_context c;
    cleanContext(&c);
    c.gpr[3] = s_job;

    harness_running = &c;
    func_003F15C0(&c);
    harness_running = 0;
    const uint32_t number = rnd(5);
    if (rnd(2)) w32(s_job + 0x18, number);
    w16(s_context + 0xFC, 0x5503); w16(s_context + 0x102, 0x6000);
    w16(s_context + 0x104, (uint16_t)(rnd() & 0xF)); w16(s_context + 0x106, (uint16_t)(rnd() & 0xF0));
    w16(s_context + 0x108, (uint16_t)(r32(s_job + 0x18) - rnd(2)));
}

/* The buffers go round, and behind the end of a list there are bytes of an older one (the game copies whole sixteens): only what a list
 * has now is compared. */
static int s_behind;
static bool behindTheEnd(Addr at, uint32_t, uint32_t)
{
    bool buffer = false;
    for (uint32_t k = 0; k < 3; k++) buffer |= at - (r32(s_manager + 0x38 + 4 * k) + 16) < 0x2000;
    if (!buffer) return false;
    for (uint32_t list = s_job + 0x18; list <= s_job + 0x48; list += 0x30) {
        const Addr entries = r32(list + 16), commands = r32(list + 24);
        if (at - entries < r32(list + 8) || at - commands < r32(list + 12) - commands) return false;
    }
    s_behind++;
    return true;
}

/* as in the game: what the PC version leaves, perhaps in a new job, the game's own code goes on with. Nobody puts its arguments back:
 * they have to be what they were */
static int s_left, s_otherArguments;
template <bool (*kPc)(ppu_context*), void (*kGame)(ppu_context*)> static bool either(ppu_context* c)
{
    const ppu_context in = *c;
    if (kPc(c)) return true;
    const bool same = !memcmp(&c->gpr[3], &in.gpr[3], 8 * sizeof in.gpr[0]) && !memcmp(&c->fpr[1], &in.fpr[1], sizeof in.fpr[1]) && c->lr == in.lr && c->gpr[1] == in.gpr[1];
    if (!same && s_otherArguments++ < 4) printf("handed over with other arguments: r3 %08X r4 %08X r5 %08X, they were %08X %08X %08X\n",
                                               (unsigned)c->gpr[3], (unsigned)c->gpr[4], (unsigned)c->gpr[5], (unsigned)in.gpr[3], (unsigned)in.gpr[4], (unsigned)in.gpr[5]);
    *c = in;
    s_left++;
    kGame(c);
    return true;
}

int main(int argc, char** argv)
{
    start(argc > 1 ? argv[1] : 0);
    s_memory[0].bytes = 0x40000;
    int begun = 0;
    for (int round = 0; round < 6000; round++) {
        clearArena();
        s_context = room(0x120); s_pose = room(0x20); s_set = room(16); s_places = room(4 * kDepth); s_masks = room(32 * kDepth); s_skeleton = room(0x20);
        const uint32_t joints = rnd(5) ? 1 + rnd(100) : 0, floats = !joints || !rnd(3) ? 1 + rnd(100) : 0, parts = (joints != 0) + (floats != 0);
        w32(s_set, joints << 24 | floats << 16 | parts << 8);
        w32(s_pose, s_places); w32(s_pose + 4, s_masks); w32(s_pose + 8, s_skeleton); w32(s_pose + 12, s_set); w32(s_pose + 0x1C, kDepth);
        w32(s_skeleton + 4, 100u << 16 | 100); w32(s_skeleton + 0x10, 100u << 16 | 100);
        for (uint32_t k = 0; k < parts * kDepth; k++) w16(s_places + 2 * k, (uint16_t)(0x1003 + 0x200 * k));
        makeJob();
        for (int step = 0, steps = 1 + (int)rnd(12); step < steps; step++) {
            ppu_context in;
            cleanContext(&in);
            const uint32_t number = r32(s_job + 0x18), what = rnd(4);
            if (r32(s_job + 0x60) && !rnd(5)) {                  /* all sixteen places taken (only when there is a job before) */
                w16(s_context + 0x104, (uint16_t)(rnd(2) ? 0xFFFF : 0xFFF0)); w16(s_context + 0x106, 0xF); w16(s_context + 0x108, (uint16_t)number);
            }
            if (what < 2) {
                in.gpr[3] = s_context; in.gpr[4] = s_pose; in.gpr[5] = rnd(kDepth); in.gpr[6] = clip(); in.fpr[1] = rndf(0, 60);
                compare("clip_commands", either<game::clip_commands, func_003FAE70>, func_003FAE70, in, true, false, behindTheEnd);
            } else if (what == 2) {
                in.gpr[3] = s_context; in.gpr[4] = s_pose; in.gpr[5] = 0; in.gpr[6] = 1 + rnd(kDepth - 1); in.gpr[7] = rnd(2); in.gpr[8] = rnd(4); in.fpr[1] = rndf(0, 1);
                compare("blend_commands", either<game::blend_commands, func_003FA538>, func_003FA538, in, true, false, behindTheEnd);
            } else {
                in.gpr[3] = s_job; in.gpr[4] = rnd(20); in.gpr[5] = rnd(0x600); in.gpr[6] = rnd(4);
                if (rnd(2)) in.gpr[7] = rnd(9), in.gpr[8] = rnd(200), in.gpr[9] = rnd(3);
                compare("list_reserve", either<game::list_reserve, func_003F2EA0>, func_003F2EA0, in, true, false, behindTheEnd);
            }
            s_closed += r32(s_job + 0x18) != number;
        }
        begun++;
    }
    printf("%d jobs, %d times a new one, %d calls left to the game, %d words behind the end\n", begun, s_closed, s_left, s_behind);
    if (s_otherArguments) { printf("%d of them with other arguments: FAILED\n", s_otherArguments); return 1; }
    return finish("room in the job");
}
