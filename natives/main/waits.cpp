/* Where the main thread waits for the SPUs.
 *
 * On the PS3 these were loops: the main thread had its core to itself, asking cost nothing. A third of its time in a heavy
 * street went there. Here a wait looks at the job counters themselves for a short while, then sleeps until the SPU thread that
 * finishes the job wakes it (engine/libs/game/pc_line_wait.c, PS3_PC_WAITS; what the counters are: pc_wait_host.h).
 *
 * All of these run the game's own functions before and after the wait and leave the same data; only the asking differs. With
 * PS3_PC_WAITS=0 they decline. */
#include "game_functions.h"
#include "ps3emu/pc_stats.h"
#include "ps3emu/pc_wait_host.h"

namespace game {
namespace {

const pc_wait_host* s_waits;
uint64_t* s_nIdle;
__attribute__((constructor)) void takeTable()
{
    s_waits = pc_wait_host_table();
    s_nIdle = pc_stat_slot("Waits", "object passes without a wait", "nothing went on, and it is not only jobs they wait for: asked again at once", PC_STAT_COUNT);
    s_waits->fence_site(0x001167C8, 0x00116ADC);                 /* the end of a frame: until the draw thread has reached its fence */
}
PC_INLINE bool on() { return s_waits && s_waits->on; }

/* ---- job counters --------------------------------------------------------------------------------------------- */

enum { kRows = 0x40, kGroupRow = kRows + 3 * 16 };               /* groups of jobs use the last of a manager's four arrays */

PC_INLINE uint32_t counter(Addr a) { return __builtin_bswap16(__atomic_load_n((const uint16_t*)(vm_base + a), __ATOMIC_ACQUIRE)); }
/* 0041D028 are all jobs of a row before `target` done? (the next one to be taken first, then what each SPU works on) */
PC_INLINE bool reached(Addr row, uint32_t target)
{
    for (uint32_t k = 2; k < 16; k += 2)
        if (counter(row + k) < target) return false;
    return true;
}

/* ---- the pass over all objects -------------------------------------------------------------------------------- */

/* Memory for the length of a function: a stack of scopes (00362588 opens one, 00362820 frees it) in the game's scratch
 * allocator, and the game's arrays in it: {data, how many, kind of memory, room} */
struct Scratch {
    ppu_context* c;
    Addr allocator, request;                                     /* request: {bytes, alignment}, on the stack */
    void open(uint32_t from) const { c->gpr[3] = allocator; callFunction(c, func_00362588, from); }
    void close(uint32_t from) const { c->gpr[3] = allocator; callFunction(c, func_00362820, from); }
    Addr array(Addr at, uint32_t room, uint32_t bytes, uint32_t from) const
    {
        store32(at, 0); store32(at + 4, 0); store32(at + 8, 5); store32(at + 12, room);
        store32(request, bytes); store32(request + 4, 16);
        c->gpr[3] = allocator;
        c->gpr[4] = request;
        call(c, method(allocator, 0), from);
        const Addr data = argInt(c, 3);
        store32(at, data);
        return data;
    }
    void free(Addr at, void (*translated)(ppu_context*), uint32_t from) const { c->gpr[3] = at; callFunction(c, translated, from); }
};

/* What a pass over the objects that are not done has learned: is every one of them stuck behind a job, and which job ends
 * first? (they end in the order they were started in; a handle: generation << 16 | place) */
struct Stuck {
    bool moved = false, other = false, any = false;
    uint32_t first = 0;
    /* an object's step ended without "done"; it asked for jobs since `before` */
    void step(uint32_t before)
    {
        const JobAnswer& a = g_jobAnswer;
        if (a.questions - before != 1 || a.done) { other = true; return; }      /* it began something, or waits for something else */
        if (!any || a.handle < first) first = a.handle;
        any = true;
    }
};
/* Nothing in the last pass went on: the next one would be the same until that job is done. */
PC_INLINE void waitForFirst(ppu_context* c, const Stuck& s)
{
    if (s.moved) return;
    Addr row;
    uint32_t target;
    if (s.any && !s.other && job_counters(c, s.first, &row, &target)) s_waits->counters(row, target, PC_WAIT_FROM(0x00287058));
    else { pc_stat_add(s_nIdle, 1); _mm_pause(); }
}

/* The objects of a list in order, parents before their children ({_, objects, how many, kind, room}; an object: vtable +8
 * its step, +0xC its parent, field +4 its place in the list); then their steps until each has said "done" (1). */
void updateObjects(ppu_context* c, Addr list, Addr allocator)
{
    const uint32_t count = load32(list + 8);
    if (!count) return;
    StackFrame frame(c, 6 * 16);
    const Addr parentsAt = frame.room(), placesAt = parentsAt + 16, sortedAt = parentsAt + 32, waitingAt = parentsAt + 48, doneAt = parentsAt + 64;
    const Scratch scratch = {c, allocator, parentsAt + 80};

    scratch.open(0x0028713C);
    const Addr parents = scratch.array(parentsAt, count, count * 4, 0x00287194);     /* by new place: the parent's new place, -1: none */
    scratch.open(0x002871A4);
    const Addr places = scratch.array(placesAt, count, count * 4, 0x002871F4);       /* by old place: the new one, -1: not yet */
    for (int32_t i = 0; i < (int32_t)count; i++) store32(places + (uint32_t)i * 4, 0xFFFFFFFFu);
    const Addr sorted = scratch.array(sortedAt, count, count * 4, 0x00287264);
    const Addr waiting = scratch.array(waitingAt, 32, 128, 0x002872C4);              /* children whose parent goes first */
    uint32_t placed = 0, depth = 0;
    for (int32_t i = 0; i < (int32_t)count; i++) {
        Addr object = load32(load32(list + 4) + (uint32_t)i * 4);
        if (!object || (int32_t)load32(places + (uint32_t)i * 4) >= 0) continue;
        uint32_t now = (uint32_t)i;
        int32_t above = -1;
        for (;;) {                                               /* up, until one has no parent or a parent with a place */
            c->gpr[3] = object;
            call(c, method(object, 0xC), 0x00287344);
            const Addr parent = argInt(c, 3);
            if (!parent) break;
            const uint32_t index = load32(parent + 4);
            above = (int32_t)load32(places + index * 4);
            if (above >= 0) break;
            bool circle = false;                                 /* 0046E048 */
            for (uint32_t k = 0; k < depth && !circle; k++) circle = load32(waiting + k * 4) == now;
            if (circle) {
                now = load32(waiting + --depth * 4);
                above = (int32_t)load32(places + load32(waiting + depth * 4 - 4) * 4);
                break;
            }
            store32(waiting + depth++ * 4, now);
            now = index;
            object = parent;
        }
        for (;;) {                                               /* and down again */
            store32(places + now * 4, placed);
            store32(parents + placed * 4, (uint32_t)above);
            above = (int32_t)placed;
            store32(sorted + placed * 4, load32(load32(list + 4) + now * 4));
            placed++;
            if (!depth) break;
            now = load32(waiting + --depth * 4);
        }
    }
    store32(sortedAt + 4, placed);
    c->gpr[3] = list + 4;
    c->gpr[4] = sortedAt;
    callFunction(c, func_004BCBB8, 0x00287424);                  /* the list = sorted */
    const Addr objects = load32(list + 4);
    for (int32_t k = 0; k < (int32_t)load32(list + 8); k++) store32(load32(objects + (uint32_t)k * 4) + 4, (uint32_t)k);
    scratch.free(waitingAt, func_004A0FA0, 0x0028748C);
    scratch.free(sortedAt, func_004BCC58, 0x00287498);
    scratch.free(placesAt, func_004A0FA0, 0x002874A4);
    scratch.close(0x002874B0);

    const int32_t all = (int32_t)load32(list + 8);
    const Addr done = scratch.array(doneAt, (uint32_t)all, (uint32_t)all, 0x00287514);       /* a byte each */
    for (int32_t i = 0; i < all; i++) store8(done + (uint32_t)i, 0);
    for (int32_t first = 0, end = all; first < end;) {           /* each pass from the first to the last that is not done */
        int32_t lowest = 0x7FFFFFFF, last = -1;
        Stuck stuck;
        for (int32_t i = first; i < end; i++) {
            if (load8(done + (uint32_t)i)) {                     /* (most of a long list, after a few passes) */
                while (i + 8 < end && load64(done + (uint32_t)i + 1) == 0x0101010101010101ull) i += 8;
                continue;
            }
            const int32_t above = (int32_t)load32(parents + (uint32_t)i * 4);
            if (above < 0 || load8(done + (uint32_t)above)) {
                const Addr object = load32(load32(list + 4) + (uint32_t)i * 4);
                const uint32_t before = g_jobAnswer.questions;
                c->gpr[3] = object;
                call(c, method(object, 8), 0x0028771C);
                if ((uint32_t)c->gpr[3] == 1) {
                    store8(done + (uint32_t)i, 1);
                    stuck.moved = true;
                    continue;
                }
                stuck.step(before);
                if (i < lowest) lowest = i;
            }
            if (last < i + 1) last = i + 1;
        }
        first = lowest;
        end = last;
        if (first < end) waitForFirst(c, stuck);
    }
    scratch.free(doneAt, func_004A0FA0, 0x002875EC);
    scratch.free(parentsAt, func_004A0FA0, 0x002875F8);
    scratch.close(0x00287604);
}

}   /* namespace */

/* 0041FC38 wait for a group of jobs (its context: +0 the manager's memory, +0x2A the number of jobs up to its end) */
bool jobs_wait_for_group(ppu_context* c)
{
    if (UNLIKELY(!on())) return false;
    const Addr group = argInt(c, 3);
    const uint32_t end = load16(group + 0x2A);
    while (!reached(load32(group) + kGroupRow, end)) s_waits->counters(load32(group) + kGroupRow, end, PC_WAIT_FROM(c->lr));
    c->gpr[3] = group;
    callFunction(c, func_0041DC00, 0x0041FC88);                  /* until the SPUs have left the manager's workload */
    return true;
}

/* 002CFFE0 wait for what a token stands for, and clear it (queue: +0x58 it runs, +0x5C its number; token: {number of jobs, 16
 * bits; the group's context; the queue's number then}) */
bool jobs_wait_for_token(ppu_context* c)
{
    if (UNLIKELY(!on())) return false;
    const Addr queue = argInt(c, 3), token = argInt(c, 4);
    const uint32_t from = (uint32_t)c->lr;
    if (!load32(queue + 0x58) || !load32(token + 4)) return true;
    if (load32(token + 8) == load32(queue + 0x5C)) {
        for (uint32_t polls = 0;;) {
            const Addr row = load32(load32(token + 4)) + kGroupRow;
            const uint32_t end = load16(token);
            if (reached(row, end)) break;
            const uint32_t how = PC_WAIT_POLLED | (s_waits->polls ? 0 : PC_WAIT_SPIN);
            if (polls++ >= s_waits->polls && s_waits->counters(row, end, how | PC_WAIT_FROM(from))) break;
            c->lr = 0x002D0054;                                  /* usleep(1): what the engine does for a guest that sleeps goes on */
            c->gpr[11] = 141;
            c->gpr[3] = 1;
            lv2_syscall(c);
        }
        returnInt(c, 1);
    }
    store16(token, 0);
    store32(token + 4, 0);
    return true;
}

/* 00287058 the once-a-frame pass over all objects (world, more: the first list and what comes after it, too): most start a job
 * in their first step and are done when that is */
bool world_update_objects(ppu_context* c)
{
    if (UNLIKELY(!on())) return false;
    const Addr world = argInt(c, 3), state = world + 0x10000, globals = load32((Addr)c->gpr[2] - (kToc - 0x007843B8));
    const bool more = (uint8_t)c->gpr[4] != 0;
    const auto run = [c](void (*translated)(ppu_context*), Addr what, uint32_t from) { c->gpr[3] = what; callFunction(c, translated, from); };
    run(func_000BF150, load32(globals - (0x00771A40 - 0x00769A5C)), 0x002870D0);
    callFunction(c, func_00401698, 0x002870D8);                  /* the job ring starts anew */
    if (more) {
        run(func_0020AB18, state - 17500, 0x00287834);
        run(func_0006C9A0, world, 0x00287840);
        run(func_00181498, load32(globals - (0x00771A40 - 0x00769A60)), 0x0028784C);
    }
    for (uint32_t k = more ? 0 : 1; k < 2; k++) updateObjects(c, state - 17544 + 20 * k, load32(globals - (0x00771A40 - 0x00769A40)));
    callFunction(c, func_00401660, 0x00287614);
    callFunction(c, func_00401628, 0x0028761C);
    run(func_0006C9A0, world, 0x00287628);
    if (more) {
        c->gpr[4] = 1;
        run(func_00209DD8, state - 17500, 0x0028764C);
        run(func_0020AB18, state - 17500, 0x00287658);
        run(func_0006C9A0, world, 0x00287664);
        c->gpr[4] = 6;
        run(func_00209DD8, state - 17500, 0x00287674);
        run(func_000B3688, state - 17176, 0x00287688);
        run(func_00264DD8, state - 17088, 0x00287694);
    }
    return true;
}

}   /* namespace game */
