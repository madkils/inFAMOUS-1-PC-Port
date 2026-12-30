/*
 * Two options of the game's own that the F2 menu shows too: subtitles and the camera's speed (ps3_game_options.h).
 *
 *   PS3_PC_GAME_OPTIONS=0   leaves them to the game's own menu
 *
 * The game keeps its options in the state that its saves hold (0x007D5F80): +0x108 subtitles, one byte, and +0xB8 the camera's
 * speed, 0 .. 2; what uses them reads them there every time. They are changed by the functions the game's own menu calls for it
 * (r4 the value), on the main thread, so the game also notes that there is something to save, as it does for its own menu.
 *
 * That note is why nothing is changed before a game is loaded: the game would save the state it starts with. A game is loaded when
 * the pointer at 0x00915DB0 is set and one of the three play times of the state (+0xFC, one a difficulty) has begun to count.
 * That makes the rows wait through the first minutes of a new game, too.
 */
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include "ps3emu/ps3_edition.h"
#include "ppu_recomp.h"
#include "ps3emu/ps3_game_options.h"
#include "player_options.h"

namespace {

const uint32_t kState = EA(0x007D5F80), kSubtitles = 0x108, kCameraSpeed = 0xB8, kPlayTimes = 0xFC;
const uint32_t kScenario = EA(0x00915DB0);
const uint32_t kSetSubtitles = EA(0x0004FD88), kSetCameraSpeed = EA(0x0004FE48);

enum { SUBTITLES, CAMERA_SPEED, OPTIONS };
std::atomic<int> s_asked[OPTIONS] = { { -1 }, { -1 } };  /* the player's wish, until the game's thread has it */
std::atomic<bool> s_any, s_runs;                         /* s_runs: the game's memory is there to be read */

bool loaded()
{
    if (!s_runs.load(std::memory_order_acquire) || !vm_read32(kScenario)) return false;
    for (uint32_t i = 0; i < 3; i++) {
        const uint32_t t = vm_read32(kState + kPlayTimes + 4 * i);
        if (t && t < 0x7F800000u) return true;           /* a float above 0 */
    }
    return false;
}
int now(int option)
{
    if (!loaded()) return -1;
    const int asked = s_asked[option].load(std::memory_order_relaxed);
    if (asked >= 0) return asked;
    if (option == SUBTITLES) return vm_read8(kState + kSubtitles) != 0;
    const uint32_t speed = vm_read32(kState + kCameraSpeed);
    return speed < 3u ? (int)speed : 0;
}
void ask(int option, int value)
{
    s_asked[option].store(value, std::memory_order_relaxed);
    s_any.store(true, std::memory_order_release);
}

int  subtitles_now(void)        { return now(SUBTITLES); }
void subtitles_ask(int value)   { ask(SUBTITLES, value != 0); }
int  camera_now(void)           { return now(CAMERA_SPEED); }
void camera_ask(int value)      { ask(CAMERA_SPEED, value < 0 ? 0 : value > 2 ? 2 : value); }

const char* const kOffOn[] = { "Off", "On" };
const char* const kSpeeds[] = { "Normal", "Faster", "Fastest" };
const ps3_game_option kOption[OPTIONS] = {
    { "subs", "Subtitles", "The words of the dialogue and the movies on the screen.", kOffOn, 2, 0, subtitles_now, subtitles_ask },
    { "camspeed", "Camera speed", "How fast the right stick turns the camera.", kSpeeds, 3, 0, camera_now, camera_ask },
};

}   /* namespace */

extern "C" void ps3_indirect_call_to(ppu_context* ctx, uint32_t target);

void game_options_frame(ppu_context* ctx)
{
    if (!s_runs.load(std::memory_order_relaxed)) s_runs.store(true, std::memory_order_release);
    if (!s_any.load(std::memory_order_relaxed) || !s_any.exchange(false, std::memory_order_acquire)) return;
    static const uint32_t set[OPTIONS] = { kSetSubtitles, kSetCameraSpeed };
    const bool may = loaded();
    for (int i = 0; i < OPTIONS; i++) {
        const int value = s_asked[i].exchange(-1, std::memory_order_relaxed);
        if (value < 0 || !may) continue;
        const ppu_context keep = *ctx;
        ctx->gpr[2] = GAME_TOC;
        ctx->gpr[3] = kState;
        ctx->gpr[4] = (uint32_t)value;
        ps3_indirect_call_to(ctx, set[i]);
        *ctx = keep;
        fprintf(stderr, "[options] %s: %s\n", kOption[i].label, kOption[i].value[value]);
    }
}

void game_options_init(void)
{
    const char* on = getenv("PS3_PC_GAME_OPTIONS");
    if (on && on[0] == '0' && !on[1]) { fprintf(stderr, "[options] the game's own stay in its own menu (PS3_PC_GAME_OPTIONS=0)\n"); return; }
    for (const ps3_game_option& o : kOption) ps3_game_option_register(&o);
    fprintf(stderr, "[options] the F2 menu has the game's own: subtitles, camera speed\n");
}
