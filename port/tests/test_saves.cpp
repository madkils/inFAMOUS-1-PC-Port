/*
 * port/saves.cpp: when the picture counts as the player's own, when a new game is told, what the play time gets. Not whether the addresses
 * are right: that needs the game.
 *
 *   clang++ -std=c++20 -Iport/tests -Iengine/include port/tests/test_saves.cpp -o t.exe && t.exe
 */
#include "../saves.cpp"

uint8_t* g_mem;
int g_writes;

namespace {
int s_fail, s_new, s_runs, s_world, s_installed, s_bodies, s_others;
unsigned long long s_now = 5000;
ppu_hook_fn s_slot[3];
bool s_there = true;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); s_fail++; } } while (0)
int slot(uint32_t a) { return a == 0x73AB8 ? 0 : a == 0x85440 ? 1 : a == 0x10DBE8 ? 2 : -1; }
void body(ppu_context*) { s_bodies++; }
void other(ppu_context* c, ppu_hook_body b) { s_others++; b(c); }          /* the mouse's, the frame time's */
void run(uint32_t a, uint32_t r3, uint32_t thread = 1) { ppu_context c{}; c.gpr[3] = r3; c.thread_id = thread; const int k = slot(a); if (s_slot[k]) s_slot[k](&c, body); else body(&c); }
}
unsigned long long ps3_ms_now(void) { return s_now; }
void ps3_savedata_new_game(void) { s_new++; }
void inf1_savestate_install(void) { s_installed++; }
void pc_playtime_title(int runs, int world) { s_runs = runs; s_world = world; }
int ppu_hook_exists(uint32_t a) { return s_there && slot(a) >= 0; }
int ppu_hook_set(uint32_t a, ppu_hook_fn f) { s_slot[slot(a)] = f; return 1; }
ppu_hook_fn ppu_hook_get(uint32_t a) { return s_slot[slot(a)]; }
void ppu_hook_call(ppu_context* c, ppu_hook_body b) { b(c); }

int main()
{
    g_mem = (uint8_t*)calloc(1, 0x1000000);
    s_there = false; saves_init(); CHECK(s_installed == 1 && !s_slot[0] && !s_slot[1] && !s_slot[2]);
    s_there = true; s_slot[0] = other; saves_init();
    const uint32_t cam = 0xA00000, view = 0xA20000;
    CHECK(ps3_title_view_gameplay(s_now) == -1);
    run(0x73AB8, cam); CHECK(ps3_title_view_gameplay(s_now) == -1 && s_bodies == 1 && s_others == 1);              /* no view */
    vm_write32(cam + 0x108, view); run(0x73AB8, cam); CHECK(ps3_title_view_gameplay(s_now) == -1);                /* another camera has the picture */
    vm_write32(view + 0x308, cam); run(0x73AB8, cam, 2); CHECK(ps3_title_view_gameplay(s_now) == -1);             /* not the main thread */
    run(0x73AB8, cam); CHECK(ps3_title_view_gameplay(s_now) == 1 && s_bodies == 4 && s_others == 4);
    s_now += 250; CHECK(ps3_title_view_gameplay(s_now) == 0);                                                     /* a scene: neither runs */
    run(0x85440, cam); CHECK(ps3_title_view_gameplay(s_now) == 1);
    run(0x73AB8, 0); run(0x73AB8, 0xFFFFFFF0u); CHECK(s_bodies == 7);

    const uint32_t m = 0x7D5F80;
    run(0x10DBE8, m); CHECK(!s_new);
    vm_write32(m + 0x12C, 3); vm_write32(m + 0x128, 1); run(0x10DBE8, m); CHECK(!s_new);                          /* still asks */
    vm_write32(m + 0x128, 3); run(0x10DBE8, m); CHECK(!s_new);                                                    /* he backed out */
    vm_write32(m + 0x128, 2); run(0x10DBE8, m); CHECK(s_new == 1);
    vm_write32(m + 0x12C, 4); run(0x10DBE8, m); CHECK(s_new == 1);                                                /* an autosave */

    saves_frame(true); CHECK(s_runs == 1 && !s_world);
    vm_write32(0x915DB0, 0xA30000); saves_frame(true); CHECK(s_runs == 1 && s_world == 1); saves_frame(false); CHECK(!s_runs);
    CHECK(g_writes == 8);                                                                                         /* all of them this test's */
    printf(s_fail ? "%d FAILED\n" : "all right\n", s_fail);
    return s_fail != 0;
}
