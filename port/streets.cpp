/*
 * How many people, cars and parked cars there are on the streets.
 *
 * PS3_STREETS=<percent>   the player's wish (F2, World, "People and cars"): 50 .. 300 % of the level's own numbers, 100 when not set. While
 *                         a mission has a number of people of its own the streets are the game's. At most as many as were played with:
 *                         75 people, 45 cars, 100 parked cars. Below 100 (the Quality level Low has 75): fewer people and moving cars, but
 *                         never fewer than FEWEST, or the level's own if that is less. Parked cars stay: they stand still, and are climbed on
 *
 * FOR TESTS ONLY, never for play: they make one thing in a scene more or less while the rest stays, for PS3_COUNTS_LOG
 * (spoons_probe.cpp) and tools/growth.ps1. A test value goes before the wish.
 * PS3_TEST_PEOPLE=<n>     PED_MAX of the spawner of people, 0 .. 128
 * PS3_TEST_TRAFFIC=<n>    VEHICLE_MAX of the traffic, 0 .. 240; DRIVER_MAX goes with it, in the level's proportion
 * PS3_TEST_PARKED=<n>     AUTO_MAX of the parked cars, 0 .. 512
 *
 * They are written right before each step of the three, which is the only place the game reads them in play. So the level's own
 * numbers are there first, and what a mission or a restart sets again does not stay. Fewer: nobody is taken away, no new ones
 * come, and the streets empty as the player moves on.
 *
 * What there is room for:
 * - People: the spawner's list has 128 places (it looks itself, 0x247668).
 * - Cars: the traffic's job (overlay 213, module c4539324c102) as PC code has room for 256 cars, and for 1,024 cars and characters
 *   together. The translated one puts them into one table of 128 (LS: its board +0x90 .. +0x490, 8 bytes each) and does not look
 *   whether there is room (0xCB5C). So cars and characters together stay below traffic_places() here, with 16 places kept free for
 *   those the game brings itself; the number in force goes down when it must.
 * - Parked cars: as many as the level has places. A look for free places has room for 512 and does not check (0x249D18); it gets a longer
 *   list here (natives/main/job_submit.cpp, area_ask). Without that the level's own number is used when more than 512 are free.
 * Districts without power have a number of their own for people, PED_MAX_POWER_OUT (+0x168, 3): it stays.
 * Save 29 held 75 people and 38 cars for two minutes; more was not tried.
 */
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <thread>

#include "ps3emu/ps3_edition.h"
#include "ppu_recomp.h"
#include "ps3emu/ppu_hooks.h"
#include "ps3emu/ps3_settings.h"
#include "streets.h"
#include "../natives/spoons.h"

namespace {

enum { PEOPLE, TRAFFIC, PARKED, KNOBS };
enum { KEPT_FREE = 16, FEWEST = 6 };
const uint32_t kTrafficManager = EA(0x00917144);                 /* -> the traffic, 0: none in this level */
const uint32_t kMission = EA(0x00915E18);                        /* -> the mission that runs, 0: none; +0x90 how many people it wants, -1: any */

struct Knob {
    const char *variable, *what;
    uint32_t step, field;                                        /* the function that reads it, where it is in its object (r3) */
    int32_t most, asked;                                         /* for tests; asked -1: not set */
    int32_t played;                                              /* as many as were played with: the most a wish makes */
    ppu_hook_fn before;
    uint32_t object;                                             /* the one that was written to, and what */
    int32_t wrote;
    bool wish;                                                   /* what stands there is a wish's, not the level's */
    std::atomic<int32_t> level, inForce, least;                  /* the level's own number, ours, the lowest ours has been */
} s_knobs[KNOBS] = {
    {"PS3_TEST_PEOPLE", "people", EA(0x00248BF0), 0x164, 128, -1, 75, nullptr, 0, 0, false, {-1}, {-1}, {-1}},
    {"PS3_TEST_TRAFFIC", "cars in traffic", EA(0x00306370), 0x60, 240, -1, 45, nullptr, 0, 0, false, {-1}, {-1}, {-1}},
    {"PS3_TEST_PARKED", "parked cars", EA(0x00249A30), 0xA0, 512, -1, 100, nullptr, 0, 0, false, {-1}, {-1}, {-1}},
};

uint32_t at32(uint32_t a) { return a >= 0x10000u && a < 0xD0000000u ? vm_read32(a) : 0; }

/* the characters of a list {data, count} the traffic has to look out for: one that left is 0, and those whose byte +0x264 is set
 * do not count (0x306370) */
uint32_t countCharacters(uint32_t list)
{
    const uint32_t data = at32(list), count = at32(list + 4);
    uint32_t n = 0;
    if (data && count < 4096)
        for (uint32_t i = 0; i < count; i++) {
            const uint32_t who = at32(data + i * 4);
            n += who >= 0x10000u && who < 0xD0000000u && !vm_read8(who + 0x264);
        }
    return n;
}

void go(const Knob& k, ppu_context* c, ppu_hook_body body)
{
    if (k.before) k.before(c, body);
    else ppu_hook_call(c, body);
}

/* a number that is not the one written last is the level's own -> true: it is new */
bool takeLevels(Knob& k, uint32_t object)
{
    const int32_t now = (int32_t)vm_read32(object + k.field);
    if (object == k.object && now == k.wrote) return false;
    k.object = object;
    k.wrote = now;
    k.level.store(now, std::memory_order_relaxed);
    k.least.store(-1, std::memory_order_relaxed);
    return true;
}
void put(Knob& k, int32_t n)
{
    vm_write32(k.object + k.field, (uint32_t)n);
    k.wrote = n;
    k.inForce.store(n, std::memory_order_relaxed);
    const int32_t least = k.least.load(std::memory_order_relaxed);
    if (least < 0 || n < least) k.least.store(n, std::memory_order_relaxed);
}
int32_t smaller(int32_t a, int32_t b) { return a < b ? a : b; }
int32_t larger(int32_t a, int32_t b) { return a > b ? a : b; }

std::atomic<int32_t> s_percent{100};                             /* the wish; the menu's thread writes it */

/* how many it should be: the test's number, or the wish's share of the level's, for which there is room -> false: the game's own stay */
bool wanted(Knob& k, uint32_t object, int32_t room, int32_t& n)
{
    if (k.asked >= 0) {
        takeLevels(k, object);
        n = smaller(k.asked, room > 0 ? room : 0);
        return true;
    }
    int32_t percent = s_percent.load(std::memory_order_relaxed);
    if (percent == 100 && !k.wish) return false;
    takeLevels(k, object);
    const uint32_t mission = at32(kMission);
    if (mission && (int32_t)vm_read32(mission + 0x90) >= 0) percent = 100;
    if (percent < 100 && &k == &s_knobs[PARKED]) percent = 100;
    const int32_t level = k.level.load(std::memory_order_relaxed);
    n = level;
    if (level > 0 && percent > 100) {
        const int32_t more = smaller(smaller((int32_t)((int64_t)level * percent / 100), k.played), room);
        if (more > level) n = more;
    }
    if (level > FEWEST && percent < 100) n = larger((int32_t)(((int64_t)level * percent + 99) / 100), FEWEST);
    const bool was = k.wish;
    k.wish = n != level;
    return was || k.wish;
}

/* 00248BF0 the spawner (r3): +0x1F0 its people {data, count}. It takes the mission's number when that is lower: for the time of
 * a test's step the mission has none */
void people(ppu_context* c, ppu_hook_body body)
{
    Knob& k = s_knobs[PEOPLE];
    const uint32_t self = (uint32_t)c->gpr[3], traffic = at32(kTrafficManager), mission = at32(kMission);
    if (k.asked < 0 && !k.wish && s_percent.load(std::memory_order_relaxed) == 100) { go(k, c, body); return; }
    int32_t n = 0, room = k.most;
    if (traffic) {
        const int32_t others = (int32_t)traffic_characters(traffic) - (int32_t)countCharacters(self + 0x1F0), theirs = (int32_t)vm_read32(traffic + 0x60);
        room = smaller(room, traffic_places() - KEPT_FREE - (theirs > 0 ? theirs : 0) - (others > 0 ? others : 0));
    }
    if (wanted(k, self, room, n)) put(k, n);
    const uint32_t its = mission && k.asked >= 0 ? vm_read32(mission + 0x90) : 0xFFFFFFFFu;
    if ((int32_t)its >= 0) vm_write32(mission + 0x90, 0xFFFFFFFFu);
    go(k, c, body);
    if ((int32_t)its >= 0 && vm_read32(mission + 0x90) == 0xFFFFFFFFu) vm_write32(mission + 0x90, its);
}

/* 00306370 the traffic (r3). Its list of cars may grow here: the job that writes to it was waited for in the frame before
 * (0x3033F8) */
void traffic(ppu_context* c, ppu_hook_body body)
{
    static int32_t s_drivers;                                    /* the level's own */
    Knob& k = s_knobs[TRAFFIC];
    const uint32_t self = (uint32_t)c->gpr[3];
    if (k.asked >= 0 || k.wish || s_percent.load(std::memory_order_relaxed) != 100) {
        if (takeLevels(k, self)) s_drivers = (int32_t)vm_read32(self + 0x64);
        const int32_t level = k.level.load(std::memory_order_relaxed);
        int32_t n;
        if (wanted(k, self, traffic_places() - KEPT_FREE - (int32_t)traffic_characters(self), n)) {
            put(k, n);
            if (level > 0 && s_drivers >= 0) vm_write32(self + 0x64, (uint32_t)((s_drivers * k.wrote + level / 2) / level));
        }
    }
    go(k, c, body);
}

/* 00249A30 the parked cars (r3). The places: groups from 008FA4D0 on, the next one at +0xB0, their places at +0xA0 {-, car} */
void parked(ppu_context* c, ppu_hook_body body)
{
    static const bool longList = spoons_word("lists") != 0;
    Knob& k = s_knobs[PARKED];
    if (k.asked < 0 && !k.wish && s_percent.load(std::memory_order_relaxed) <= 100) { go(k, c, body); return; }
    const uint32_t self = (uint32_t)c->gpr[3];
    takeLevels(k, self);
    uint32_t empty = 0, left = 4096;
    for (uint32_t group = vm_read32(EA(0x008FA4D0)); group && left; group = at32(group + 0xB0), left--) {
        const uint32_t data = at32(group + 0xA0), count = at32(group + 0xA4);
        if (data && count < 4096) for (uint32_t i = 0; i < count; i++) empty += !at32(data + i * 8 + 4);
    }
    const int32_t level = k.level.load(std::memory_order_relaxed);
    int32_t n;
    if (wanted(k, self, empty > 512 && level >= 0 && !longList ? level : k.most, n)) put(k, n);
    go(k, c, body);
}

/* says what is in force, not on the game's thread */
void report()
{
    int32_t level[KNOBS], least[KNOBS];
    for (int i = 0; i < KNOBS; i++) level[i] = least[i] = -1;
    for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        for (int i = 0; i < KNOBS; i++) {
            const Knob& k = s_knobs[i];
            const int32_t now = k.inForce.load(std::memory_order_relaxed), low = k.least.load(std::memory_order_relaxed), own = k.level.load(std::memory_order_relaxed);
            if (now < 0 || low < 0 || (own == level[i] && low == least[i])) continue;
            level[i] = own;
            least[i] = low;
            fprintf(stderr, "[test] TEST VALUE in force, not for play: %s at most %d (asked %d, lowest so far %d%s; the level's own: %d)\n", k.what, now, k.asked, low,
                    low < k.asked ? ", there is no room for more" : "", own);
        }
    }
}

}   /* namespace */

/* every character tells the traffic when it comes into the world (0x2B3128 -> 0x303620) and when it leaves */
uint32_t traffic_characters(uint32_t manager) { return countCharacters(manager + 0x120); }

/* (PS3_PC_FX: the job's own switch, fx_pc.h) */
int traffic_places(void)
{
    static const int places = [] {
        const char* fx = getenv("PS3_PC_FX");
        const bool pc = !fx || !*fx || !strcmp(fx, "1") || strstr(fx, "traffic");
        return pc && spoons_word("traffic") ? 1024 : 128;
    }();
    return places;
}

int test_people(void) { return s_knobs[PEOPLE].asked < 0 ? -1 : s_knobs[PEOPLE].inForce.load(std::memory_order_relaxed); }

/* the menu's thread, or the start */
static int streets_apply(const char* text)
{
    int n = text && *text ? atoi(text) : 100;
    n = n < 50 ? 50 : n > 300 ? 300 : n;
    if (s_percent.exchange(n, std::memory_order_relaxed) != n) fprintf(stderr, "[streets] people and cars: %d %% of the game's\n", n);
    return 1;
}

void streets_init(void)
{
    static const ppu_hook_fn steps[KNOBS] = {people, traffic, parked};
    bool any = false, hooks = true;
    for (int i = 0; i < KNOBS; i++) {
        Knob& k = s_knobs[i];
        if (!ppu_hook_exists(k.step)) { fprintf(stderr, "[streets] no hook slot at %08X, this game module was built from an older hooks.txt: %s stay the game's\n", k.step, k.what); hooks = false; continue; }
        k.before = ppu_hook_get(k.step);
        ppu_hook_set(k.step, steps[i]);
        const char* text = getenv(k.variable);
        if (!text || !*text) continue;
        char* end;
        const long n = strtol(text, &end, 10);
        if (*end || n < 0) { fprintf(stderr, "[test] %s=%s is no number from 0 on: not used\n", k.variable, text); continue; }
        k.asked = n > k.most ? k.most : (int32_t)n;
        fprintf(stderr, "[test] TEST VALUE, not for play: %s=%d%s\n", k.variable, k.asked, n > k.most ? " (the most there can be)" : "");
        any = true;
    }
    if (any) std::thread(report).detach();
    if (!hooks) return;                                          /* (without it the menu has no such row) */
    streets_apply(getenv("PS3_STREETS"));
    ps3_setting_register("PS3_STREETS", streets_apply);
}
