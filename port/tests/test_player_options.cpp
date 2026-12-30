/*
 * port/sound_volumes.cpp and port/game_options.cpp without the game: a driver that notes what it is given, and the options' setters.
 * It says nothing about whether the addresses are right: that needs the game.
 *
 *   clang++ -std=c++20 -Iport/tests -Iengine/include port/tests/test_player_options.cpp -o t.exe && t.exe
 */
#include "../sound_volumes.cpp"
#include "../game_options.cpp"

uint8_t* g_mem;
int g_writes;

namespace {

int s_fail, s_calls;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); s_fail++; } } while (0)
ppu_hook_fn s_hook;
bool s_lifted = true;
float s_driver[33];

void driver_body(ppu_context* c) { s_driver[c->gpr[3]] = (float)c->fpr[1]; s_calls++; c->gpr[3] = 99; c->fpr[1] = -1.0; }
void game_sets(uint32_t group, float v) { ppu_context c = {}; c.gpr[3] = group; c.fpr[1] = v; if (s_hook) s_hook(&c, driver_body); else driver_body(&c); }
bool near(float a, float b) { return a - b < 1e-6f && b - a < 1e-6f; }

}   /* namespace */

extern "C" {
int ppu_hook_exists(uint32_t a) { return s_lifted && a == 0x00501C80; }
int ppu_hook_set(uint32_t a, ppu_hook_fn f) { CHECK(a == 0x00501C80); s_hook = f; return 1; }
void ppu_hook_call(ppu_context* c, ppu_hook_body b) { b(c); }
void ps3_indirect_call_to(ppu_context* c, uint32_t f)
{
    CHECK(c->gpr[2] == 0x0078BFC0 && c->gpr[1] == 0x1234);
    if (f == 0x00501C80) s_hook(c, driver_body);
    else if (f == 0x0004FD88) g_mem[0x007D6088] = (uint8_t)c->gpr[4];
    else if (f == 0x0004FE48) vm_write32(0x007D6038, (uint32_t)c->gpr[4]);
    else CHECK(!"a function nobody knows");
}
}

int main()
{
    g_mem = (uint8_t*)calloc(1, 0x1000000);
    ppu_context c = {};
    c.gpr[1] = 0x1234; c.gpr[3] = 7; c.fpr[1] = 5.0;

    /* a module without the hook: no rows */
    s_lifted = false; sound_volumes_init();
    CHECK(!s_hook && !ps3_setting_applier("PS3_MUSIC_VOLUME"));
    s_lifted = true;
    ps3_setting_setenv("PS3_VOICE_VOLUME", "50");
    sound_volumes_init();
    CHECK(s_hook && ps3_setting_applier("PS3_MUSIC_VOLUME") && ps3_setting_applier("PS3_EFFECTS_VOLUME"));

    /* a change before the driver has started calls nothing */
    sound_volumes_frame(&c);
    CHECK(!s_calls);
    for (uint32_t g = 0; g <= 32; g++) game_sets(g, 0.8f);
    for (uint32_t g = 0; g <= 32; g++) CHECK(near(s_driver[g], g == 2 || g == 22 ? 0.4f : 0.8f));

    /* the player's change: every group again, from the game's own value, and the registers as they were */
    CHECK(ps3_setting_apply("PS3_MUSIC_VOLUME", "25") == 1);
    game_sets(1, 0.4f);
    s_calls = 0; sound_volumes_frame(&c);
    CHECK(s_calls == 29 && near(s_driver[1], 0.1f) && near(s_driver[2], 0.4f) && near(s_driver[0], 0.8f) && near(s_driver[32], 0.8f));
    CHECK(c.gpr[3] == 7 && c.fpr[1] == 5.0 && c.gpr[2] == 0);
    s_calls = 0; sound_volumes_frame(&c); CHECK(!s_calls);
    ps3_setting_apply("PS3_MUSIC_VOLUME", "25"); sound_volumes_frame(&c); CHECK(!s_calls);
    ps3_setting_apply("PS3_MUSIC_VOLUME", "100"); ps3_setting_apply("PS3_EFFECTS_VOLUME", "0"); sound_volumes_frame(&c);
    CHECK(near(s_driver[1], 0.4f) && s_driver[0] == 0.0f && s_driver[21] == 0.0f && near(s_driver[23], 0.8f) && near(s_driver[24], 0.8f));
    ps3_setting_apply("PS3_EFFECTS_VOLUME", ""); sound_volumes_frame(&c); CHECK(near(s_driver[0], 0.8f));

    /* the game's options: nothing before a game is loaded */
    game_options_init();
    const ps3_game_option *subs = ps3_game_option_find("subs"), *speed = ps3_game_option_find("camspeed");
    CHECK(subs && speed && !ps3_game_option_find("nothing"));
    CHECK(subs->get() == -1);
    game_options_frame(&c);
    CHECK(subs->get() == -1);
    subs->set(1); game_options_frame(&c); CHECK(!g_mem[0x007D6088]);
    vm_write32(0x00915DB0, 0x00A00000); CHECK(subs->get() == -1);
    vm_write32(0x007D5F80 + 0x100, 0x41200000); CHECK(subs->get() == 0 && speed->get() == 0);
    game_options_frame(&c); CHECK(!g_mem[0x007D6088]);           /* what was asked for before is forgotten */
    subs->set(1); speed->set(2); CHECK(subs->get() == 1 && speed->get() == 2 && !g_mem[0x007D6088]);
    game_options_frame(&c);
    CHECK(g_mem[0x007D6088] == 1 && vm_read32(0x007D6038) == 2 && subs->get() == 1 && speed->get() == 2 && c.gpr[4] == 0);
    vm_write32(0x007D6038, 1); CHECK(speed->get() == 1);          /* changed in the game's own menu */

    printf(s_fail ? "%d FAILED\n" : "ok\n", s_fail);
    return s_fail != 0;
}
