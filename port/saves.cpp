/*
 * What the port's save list (engine/libs/system/savedata_pc.h, docs/SAVES.md) needs from the running game: how long it was played, when
 * the picture is the player's own, when a new game begins. Nothing of the game's is changed here.
 *
 * The time: real time while the game's clock runs, a game is loaded and the player has had the camera once. Not the title, a loading screen,
 * a pause. The game has a count of its own (in STATE), but it only starts when the difficulty was chosen.
 *
 * The picture: a save's picture is one of the world while it is played, never of a scene, so somebody has to say whose camera it is. The game
 * has two that the player can turn, 0x73AB8 behind him and 0x85440 while he aims (port/mouse_camera.cpp); a frame of either that has the
 * picture is one of the player's.
 *
 * A new game: the save manager (0x007D5F80) does its work on a thread of its own and its step on the main thread, 0x10DBE8, takes the
 * result. "New game" is an operation like a save (3, after the question whether to save first); when the step finds it done, the saves from
 * there on are of another playthrough.
 */
#include "ppu_recomp.h"                     /* before the system's headers, as in main.cpp */

#include <cstdint>
#include <cstdio>

#include "ps3emu/ps3_edition.h"
#include "ps3emu/pc_saves.h"
#include "ps3emu/ppu_hooks.h"
#include "ps3emu/ps3_title_view.h"
#include "saves.h"

extern "C" unsigned long long ps3_ms_now(void);      /* cellGcmSys.c */

namespace {

const uint32_t kFreeCamera = EA(0x00073AB8), kAimCamera = EA(0x00085440), kStep = EA(0x0010DBE8);
enum : uint32_t { C_VIEW = 0x108, V_CAMERA = 0x308 };                                    /* a camera's view; the camera that has the picture there */
const uint32_t kGame = EA(0x00915DB0), kSaves = EA(0x007D5F80), S_RESULT = 0x128, S_WHAT = 0x12C;
enum : uint32_t { DONE = 2, NEW_GAME = 3 };

ppu_hook_fn s_freeBefore, s_aimBefore, s_stepBefore;

bool good(uint32_t a) { return a >= 0x10000u && a < 0xD0000000u; }
void go(ppu_context* c, ppu_hook_body body, ppu_hook_fn before) { if (before) before(c, body); else ppu_hook_call(c, body); }

void camera(ppu_context* c, ppu_hook_body body, ppu_hook_fn before)
{
    const uint32_t me = (uint32_t)c->gpr[3], view = good(me) ? vm_read32(me + C_VIEW) : 0;
    if (c->thread_id == 1 && good(view) && vm_read32(view + V_CAMERA) == me) ps3_title_view_mark(1, ps3_ms_now());
    go(c, body, before);
}
void free_camera(ppu_context* c, ppu_hook_body body) { camera(c, body, s_freeBefore); }
void aim_camera(ppu_context* c, ppu_hook_body body) { camera(c, body, s_aimBefore); }

void step(ppu_context* c, ppu_hook_body body)
{
    if (vm_read32(kSaves + S_RESULT) == DONE && vm_read32(kSaves + S_WHAT) == NEW_GAME) {
        fprintf(stderr, "[saves] a new game: a new playthrough\n");
        ps3_savedata_new_game();
    }
    go(c, body, s_stepBefore);
}

void hook(uint32_t at, ppu_hook_fn fn, ppu_hook_fn* before, const char* without)
{
    if (!ppu_hook_exists(at)) { fprintf(stderr, "[saves] the game module has no hook slot 0x%08X: %s\n", at, without); return; }
    *before = ppu_hook_get(at);
    ppu_hook_set(at, fn);
}

}   /* namespace */

void saves_init(void)
{
    inf1_savestate_install();
    hook(kFreeCamera, free_camera, &s_freeBefore, "no pictures of saves, no play time");
    hook(kAimCamera, aim_camera, &s_aimBefore, "no pictures of saves while he aims");
    hook(kStep, step, &s_stepBefore, "a new game is only known by its experience");
}
void saves_frame(bool goes) { pc_playtime_title(goes, vm_read32(kGame) != 0); }
