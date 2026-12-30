/* Bringing a piece of the world in and taking it out again: one step of a pack (cells of the city, characters, missions ...).
 *
 * A pack goes through numbered states (+0xA8). Entering a state does some of the work (000A5520 calls it), the function of the state the
 * rest. The game's step goes on for as long as the state changes, and looks at the clock only inside some of the states: from "read" to "in
 * the world" is one piece of up to 13 ms, and the frame it falls into is that much longer. Here (PS3_PC_LOAD_STEPS, bits):
 *   1  the loader's time is looked at between the states, too. A state in which nothing happened is nothing new: most of them wait for
 *      something in some frame. Putting a pack's objects into the world (state 17) begins only in a slice that is still young;
 *   2  taking a pack's objects out of the world (state 18) looks at the time after each object;
 *   4  (port/title_hooks.cpp) the loader's time in a frame goes with the frame's length.
 * Whoever waits for a pack (0009C9C0, loading screens) gets it as before: there the loader's time does not end, or the clock stands.
 *
 * Not cut up: the objects of one pack go into the world together. They look for each other when they are put in.
 *
 * PS3_LOAD_LOG=1: a line for every piece of 2 ms or more. */
#include "game_functions.h"
#include "ps3emu/pc_stats.h"
#include <stdio.h>
#include <stdlib.h>

extern "C" uint64_t ppu_timebase_now(void);

namespace game {

namespace {

enum : uint32_t { kGroup = 0xA0, kState = 0xA8, kWanted = 0xA9, kUsers = 0xB0, kThings = 0x54 };
enum : uint32_t { kAddThings = 17, kTakeThings = 18 };
const Addr kLoaderAt = 0x0076205C, kClockAt = 0x00762074;        /* pointers: the loader, +8 the time its slice ends; the game's clock */
constexpr uint64_t kTicksPerMs = 79800;
constexpr uint64_t kYoung = kTicksPerMs * 3 / 10;                /* a slice in which that much was done is no longer young */
constexpr int kPutOff = 3;                                       /* so many frames at most the objects wait for a young slice */

int s_bits;
bool s_log;
uint64_t *s_nCut, *s_nTaken, *s_longest, *s_longestAdd;

/* the slice the loader is in */
struct Slice {
    int64_t end;
    uint64_t began;
    bool ends;                                                   /* it is one of a frame in play */
} s_slice;

void lookAtSlice(Addr loader)
{
    const int64_t end = (int64_t)load64(loader + 8);
    if (end == s_slice.end) return;
    s_slice.end = end;
    s_slice.began = ppu_timebase_now();
    s_slice.ends = !g_checking && end != INT64_MAX && (load32(load32(kClockAt) + 0x44) & 0x7FFFFFFFu) != 0;
}
bool over() { return s_slice.ends && (int64_t)ppu_timebase_now() >= s_slice.end; }

Addr s_stepping;                                                 /* the pack whose step runs */
bool s_adding;                                                   /* ... and is at its objects now */
Addr s_waits;                                                    /* the pack whose objects wait for a young slice, and since how many */
int s_waited;

void use(Addr pack) { store32(pack + kUsers, load32(pack + kUsers) + 1); }
void letGo(ppu_context* c, Addr pack, uint32_t returnAddress)
{
    c->gpr[3] = pack;
    callFunction(c, func_00198220, returnAddress);
}

bool objectsWait(Addr pack)
{
    if (!s_slice.ends || ppu_timebase_now() - s_slice.began < kYoung) return false;
    if (s_waits != pack) { s_waits = pack; s_waited = 0; }
    return s_waited++ < kPutOff;
}

/* what a state does in every step; 2, 11, 13 and 14 do all of it on entering */
struct StateStep { void (*run)(ppu_context*); uint32_t returnAddress; };
StateStep stepOf(uint32_t state)
{
    switch (state) {
    case 0: return {func_000A5EE0, 0x000A866C};
    case 1: return {func_000A84B0, 0x000A868C};
    case 3: return {func_000A82E0, 0x000A86AC};
    case 4: return {func_000A80B0, 0x000A86CC};
    case 5: return {func_000A8040, 0x000A86EC};
    case 6: return {func_000A7CB0, 0x000A870C};
    case 7: return {func_000A7C58, 0x000A872C};
    case 8: return {func_000A7A58, 0x000A874C};
    case 9: return {func_000A7980, 0x000A876C};
    case 10: return {func_000A7778, 0x000A878C};
    case 12: return {func_000A7720, 0x000A87AC};
    case 15: return {func_000A73D0, 0x000A87CC};
    case 16: return {func_000A6290, 0x000A87EC};
    case kTakeThings: return {func_000A5C58, 0x000A880C};
    case 19: return {func_000A5F00, 0x000A85F4};
    }
    return {0, 0};
}

/* one piece of work: nothing looks at the time inside it (states 8, 10, 16 and 18 do, 16 after each object) */
void run(ppu_context* c, Addr pack, uint32_t state, void (*f)(ppu_context*), uint32_t returnAddress)
{
    static uint64_t most[2];
    const uint32_t objects = load32(pack + 0x7C);
    const uint64_t began = ppu_timebase_now();
    c->gpr[3] = pack;
    callFunction(c, f, returnAddress);
    const uint64_t took = ppu_timebase_now() - began;
    if (LIKELY(took < kTicksPerMs / 2)) return;
    const bool adds = state == kAddThings;
    if (s_slice.ends && took > most[adds]) {
        most[adds] = took;
        pc_stat_set(adds ? s_longestAdd : s_longest, took * 1000 / kTicksPerMs);
    }
    if (s_log && took >= 2 * kTicksPerMs)
        fprintf(stderr, "[load] %.1f ms: a pack of kind %u, state %u to %u, %u objects%s\n", (double)took / kTicksPerMs, load8(pack + 0xAB), state,
                load8(pack + kState), objects, s_slice.ends ? "" : " (nobody plays meanwhile)");
}

__attribute__((constructor)) void begin()
{
    const char* log = getenv("PS3_LOAD_LOG");
    s_log = log && *log && *log != '0';
    const char* e = getenv("PS3_PC_LOAD_STEPS");
    s_bits = e && *e ? atoi(e) : 7;
    s_nCut = pc_stat_slot("Loading", "steps put off to the next frame", "a pack's next state, or the rest of its objects, waited for the next frame", PC_STAT_COUNT);
    s_nTaken = pc_stat_slot("Loading", "objects taken out", "objects of packs that left the world", PC_STAT_COUNT);
    s_longest = pc_stat_slot("Loading", "longest piece in play, us", "of all but the next", PC_STAT_LEVEL);
    s_longestAdd = pc_stat_slot("Loading", "longest: a pack's objects put into the world, us", "in play", PC_STAT_LEVEL);
    if (s_bits != 7) fprintf(stderr, "[load] PS3_PC_LOAD_STEPS=%d%s\n", s_bits, s_bits & 3 ? "" : ": the steps of the world's packs are as long as the game makes them");
}

}   /* namespace */

/* 000A84F8 one step of a pack (r3) */
bool pack_step(ppu_context* c)
{
    if (!(s_bits & 3) || !mainThread(c)) return false;
    const Addr pack = argInt(c, 3), group = load32(pack + kGroup), loader = load32(kLoaderAt);
    lookAtSlice(loader);
    StackFrame f(c, 16);
    use(pack);
    if (group) use(group);
    c->gpr[3] = loader;
    c->gpr[4] = group;
    callFunction(c, func_000A14C0, 0x000A8564);                  /* what is made now belongs to this group */

    const Addr outer = s_stepping;
    s_stepping = pack;
    for (;;) {
        const uint8_t state = load8(pack + kState);
        if (state == kAddThings) {
            if ((s_bits & 1) && objectsWait(pack)) { pc_stat_add(s_nCut, 1); break; }
            s_waits = 0;
            s_adding = true;
            run(c, pack, state, func_000A5F68, 0x000A5740);
            s_adding = false;
        } else {
            const StateStep step = stepOf(state);
            if (step.run) run(c, pack, state, step.run, step.returnAddress);
        }
        if (load8(pack + kState) == state) break;
        if ((s_bits & 1) && over()) { pc_stat_add(s_nCut, 1); break; }
    }
    s_stepping = outer;

    c->gpr[3] = loader;
    c->gpr[4] = group;
    callFunction(c, func_000A1430, 0x000A8614);
    letGo(c, pack, 0x000A8620);
    if (group) letGo(c, group, 0x000A8630);
    return true;
}

/* 000A5F68 puts all objects of a pack (r3) into the world: what entering state 17 does. In a step of the pack it comes as a state of its own */
bool pack_add_things(ppu_context* c)
{
    return s_stepping && s_stepping == argInt(c, 3) && !s_adding;
}

/* 000A5C58 takes them out: the function of state 18. The rest of it finds the list empty */
bool pack_take_things(ppu_context* c)
{
    const Addr pack = argInt(c, 3);
    if (!(s_bits & 2) || s_stepping != pack || !s_slice.ends) return false;
    const uint64_t from = c->lr;
    bool any = false;                                            /* (at least one a frame) */
    for (Addr first; (first = load32(pack + kThings)) != 0; any = true) {
        if (any && over()) {
            pc_stat_add(s_nCut, 1);
            return true;                                         /* the state stays, the next frame goes on */
        }
        StackFrame f(c, 16);
        c->gpr[3] = load32(first + 4);
        callFunction(c, func_0016F240, 0x000A5CA4);
        pc_stat_add(s_nTaken, 1);
    }
    c->gpr[3] = pack;
    c->lr = from;
    return false;
}

}   /* namespace game */
