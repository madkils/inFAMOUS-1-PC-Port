/*
 * port/streets.cpp without the game: the three steps read their numbers from memory, as the game does, and the numbers a wish makes are looked
 * at while the level, a mission and the menu change them. It says nothing about whether the addresses are right: that needs the game.
 *
 *   clang++ -std=c++20 -Iport/tests -Iengine/include port/tests/test_streets.cpp -o t.exe && t.exe
 */
#include "../streets.cpp"
#include "ps3emu/ps3_settings.h"

uint8_t* g_mem;
int g_writes;

namespace {

int s_fail;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); s_fail++; } } while (0)
constexpr uint32_t PEDS = 0x100000, CARS = 0x110000, LOTS = 0x120000, MISSION = 0x130000, GROUP = 0x140000, PLACES = 0x150000, LIST = 0x160000, WHO = 0x170000;
ppu_hook_fn s_hook[3];
int s_seen[4];                                   /* people, cars, drivers, parked: what the steps read */
void peds_body(ppu_context* c) { s_seen[0] = (int)vm_read32((uint32_t)c->gpr[3] + 0x164); const uint32_t m = vm_read32(0x00915E18); const int n = m ? (int)vm_read32(m + 0x90) : -1; if (n >= 0 && n < s_seen[0]) s_seen[0] = n; }
void cars_body(ppu_context* c) { s_seen[1] = (int)vm_read32((uint32_t)c->gpr[3] + 0x60); s_seen[2] = (int)vm_read32((uint32_t)c->gpr[3] + 0x64); }
void lots_body(ppu_context* c) { s_seen[3] = (int)vm_read32((uint32_t)c->gpr[3] + 0xA0); }
void step()
{
    ppu_context c = {};
    c.gpr[3] = PEDS; s_hook[0](&c, peds_body);
    c.gpr[3] = CARS; s_hook[1](&c, cars_body);
    c.gpr[3] = LOTS; s_hook[2](&c, lots_body);
}
bool seen(int a, int b, int c, int d)
{
    step();
    if (s_seen[0] == a && s_seen[1] == b && s_seen[2] == c && s_seen[3] == d) return true;
    printf("people %d, cars %d with %d drivers, parked %d\n", s_seen[0], s_seen[1], s_seen[2], s_seen[3]);
    return false;
}
void level(uint32_t peds, uint32_t cars, uint32_t drivers, uint32_t parked)
{
    vm_write32(PEDS + 0x164, peds); vm_write32(CARS + 0x60, cars); vm_write32(CARS + 0x64, drivers); vm_write32(LOTS + 0xA0, parked);
}

}   /* namespace */

extern "C" {
int ppu_hook_exists(uint32_t) { return 1; }
ppu_hook_fn ppu_hook_get(uint32_t) { return nullptr; }
int ppu_hook_set(uint32_t a, ppu_hook_fn f) { s_hook[a == 0x00248BF0 ? 0 : a == 0x00306370 ? 1 : 2] = f; return 1; }
void ppu_hook_call(ppu_context* c, ppu_hook_body b) { b(c); }
}

int main()
{
    g_mem = (uint8_t*)calloc(1, 0x1000000);
    vm_write32(0x00917144, CARS);
    vm_write32(0x008FA4D0, GROUP); vm_write32(GROUP + 0xA0, PLACES); vm_write32(GROUP + 0xA4, 40);
    vm_write32(CARS + 0x120, LIST); vm_write32(CARS + 0x124, 40);
    for (uint32_t i = 0; i < 40; i++) vm_write32(LIST + i * 4, WHO + i * 0x400);
    streets_init();
    CHECK(ps3_setting_applier("PS3_STREETS"));

    /* nothing asked for: nothing is written */
    level(20, 15, 3, 30);
    g_writes = 0;
    CHECK(seen(20, 15, 3, 30) && !g_writes);

    ps3_setting_apply("PS3_STREETS", "200");
    CHECK(seen(40, 30, 6, 60) && seen(40, 30, 6, 60));
    ps3_setting_apply("PS3_STREETS", "300");
    CHECK(seen(60, 45, 9, 90));

    /* the level's numbers change, a restart sets them again */
    level(3, 0, 0, 30);
    CHECK(seen(9, 0, 0, 90));
    level(20, 15, 3, 30);
    CHECK(seen(60, 45, 9, 90));
    level(50, 25, 3, 50);
    CHECK(seen(75, 45, 5, 100));                 /* not more than was played with */
    level(100, 60, 6, 120);
    CHECK(seen(100, 60, 6, 120));                /* and never fewer than the game's */
    level(20, 15, 3, 30);
    CHECK(seen(60, 45, 9, 90));

    /* a mission with a number of its own, one without, and after it */
    vm_write32(0x00915E18, MISSION); vm_write32(MISSION + 0x90, 5);
    CHECK(seen(5, 15, 3, 30) && vm_read32(PEDS + 0x164) == 20 && vm_read32(MISSION + 0x90) == 5);
    vm_write32(MISSION + 0x90, 0xFFFFFFFFu);
    CHECK(seen(60, 45, 9, 90));
    vm_write32(0x00915E18, 0);
    CHECK(seen(60, 45, 9, 90));

    /* back to the game's: written once, then left alone */
    ps3_setting_apply("PS3_STREETS", "");
    CHECK(seen(20, 15, 3, 30));
    g_writes = 0;
    CHECK(seen(20, 15, 3, 30) && !g_writes);

    /* fewer: people and moving cars, the parked ones stay; a level's small number and a mission's own stay */
    ps3_setting_apply("PS3_STREETS", "75");
    CHECK(seen(15, 12, 2, 30) && seen(15, 12, 2, 30));
    level(20, 15, 3, 30);                        /* a restart sets them again */
    CHECK(seen(15, 12, 2, 30));
    ps3_setting_apply("PS3_STREETS", "10");
    CHECK(seen(10, 8, 2, 30));                   /* the least is half */
    level(8, 4, 1, 30);
    CHECK(seen(6, 4, 1, 30));
    level(20, 15, 3, 30);
    vm_write32(0x00915E18, MISSION); vm_write32(MISSION + 0x90, 18);
    CHECK(seen(18, 15, 3, 30));
    vm_write32(0x00915E18, 0);
    ps3_setting_apply("PS3_STREETS", "100");
    CHECK(seen(20, 15, 3, 30));
    g_writes = 0;
    CHECK(seen(20, 15, 3, 30) && !g_writes);

    /* the traffic is full of characters: no more cars, but not fewer than the game's */
    ps3_setting_apply("PS3_STREETS", "300");
    vm_write32(CARS + 0x120, 0x200000); vm_write32(CARS + 0x124, 1000);
    for (uint32_t i = 0; i < 1000; i++) vm_write32(0x200000 + i * 4, WHO);
    CHECK(seen(20, 15, 3, 90));

    printf(s_fail ? "%d FAILED\n" : "streets: ok\n", s_fail);
    return s_fail != 0;
}
