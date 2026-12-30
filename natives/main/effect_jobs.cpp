/* An effect's block of particles or arcs on its way to the next step: the list of what the step reads and writes.
 *
 * The list lives until the job has been made out of it (or has been done at once, small_jobs.h), so it stands on the stack; the game opened a
 * scope of memory for it, under a lock, 160 times a frame. */
#include "game_functions.h"

namespace game {

namespace {

const Addr kQueue = 0x00915C4C;
enum : uint32_t { kReads = 1, kWrites = 2 };

/* {bytes, address, reads | writes}: how job_submit wants them */
struct JobList {
    Addr at;
    uint32_t count;
    void add(uint32_t bytes, Addr what, uint32_t way)
    {
        const Addr entry = at + 12 * count++;
        store32(entry, bytes);
        store32(entry + 4, what);
        store32(entry + 8, way);
    }
    bool submit(ppu_context* c, Addr out, uint32_t kind, uint32_t returnAddress) const
    {
        c->gpr[3] = out;
        c->gpr[4] = kQueue;
        c->gpr[5] = kind;
        c->gpr[6] = count;
        c->gpr[7] = at;
        c->gpr[8] = ~0ull;
        callFunction(c, func_002CF5C8, returnAddress);
        returnAddr(c, out);
        return true;
    }
};

}   /* namespace */

/* 002235C0 a block of particles (r7) -> r3 the job. r4 what all effects share, r5 and r6 the emitter's settings, r8 the level's
 * colliders, r9 the surface it moves on, r10 a path with its points (stack +0x74) and links (+0x7C), a list of forces (+0x84, how many
 * +0x8C), the newly born ones (+0x94), and where the vertices go (+0x9C) */
bool particles_send(ppu_context* c)
{
    const Addr stack = argInt(c, 1), out = argInt(c, 3), settings = argInt(c, 5), block = argInt(c, 7);
    const uint32_t forces = load32(stack + 0x8C);
    if (UNLIKELY(forces > 64)) return false;
    StackFrame f(c, (12 * (12 + forces) + 15) & ~15u);
    JobList list = {f.room(), 0};
    list.add(320, argInt(c, 4), kReads);
    list.add(144, settings, kReads);
    list.add(192, argInt(c, 6), kReads);
    list.add(160, block, kReads | kWrites);
    if (const Addr colliders = argInt(c, 8)) list.add(9216, colliders, kReads);
    if (const Addr surface = argInt(c, 9)) list.add(144, surface, kReads);
    if (const Addr path = argInt(c, 10)) {
        list.add(208, path, kReads);
        if (const uint32_t points = load16(settings + 0x84)) {
            list.add(points * 16, load32(stack + 0x74), kReads);
            list.add((load16(settings + 0x86) * 12 + 15) & ~15u, load32(stack + 0x7C), kReads);
        }
    }
    uint32_t n = 0;
    for (Addr force = load32(stack + 0x84); force; force = load32(force + 0x2C)) {
        if (UNLIKELY(n++ == forces)) return false;
        list.add(48, force, kReads);
    }
    if (const Addr born = load32(stack + 0x94)) list.add(load32(block + 0x88) * 32, born, kReads);
    list.add(0, load32(stack + 0x9C), kReads | kWrites);
    list.add(16240, 0, kWrites);
    return list.submit(c, out, 0, 0x00223964);
}

/* 0022E680 a block of arcs (r7) -> r3 the job. r4 what all effects share (+0x7C: with colliders, r8), r5 and r6 the emitter's settings, r9 a
 * path, r10 its points, its links (stack +0x74) */
bool arcs_send(ppu_context* c)
{
    const Addr stack = argInt(c, 1), out = argInt(c, 3), shared = argInt(c, 4), settings = argInt(c, 5), arcs = argInt(c, 7);
    StackFrame f(c, 12 * 12);
    JobList list = {f.room(), 0};
    list.add(320, shared, kReads);
    list.add(144, settings, kReads);
    list.add(224, argInt(c, 6), kReads);
    list.add(192, arcs, kReads | kWrites);
    if (load8(shared + 0x7C)) list.add(9216, argInt(c, 8), kReads);
    if (const Addr path = argInt(c, 9)) {
        list.add(16, path, kReads);
        if (const uint32_t points = load16(settings + 0x84)) {
            list.add(points * 16, argInt(c, 10), kReads);
            list.add((load16(settings + 0x88) * 4 + 15) & ~15u, load32(stack + 0x74), kReads);
        }
    }
    if (const Addr old = load32(arcs + 0xAC)) list.add(load8(arcs + 0xB6) * 112u, old, kReads);
    list.add(39424, 0, kWrites);
    return list.submit(c, out, 4, 0x0022E950);
}

}   /* namespace game */
