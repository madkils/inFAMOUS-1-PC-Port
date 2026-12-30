/*
 * The frame limit and the length of a frame.
 *
 * The game has no frame limit of its own: it measures each frame (the clock object at 0x7BC650, set on by 0x78AA0 at the start of
 * the main loop: time base now less the stamp at +0x88, at most 1/30 s, or 1/15 s while the byte 0x8F8696 is set) and moves
 * everything by that length. On the PS3 the display's 60 Hz was the ceiling. Here it is
 *
 *   PS3RECOMP_FPS_CAP=<frames a second>   30, 60, 90, 120 or any other number; 60 when nothing is set
 *                    =display             the refresh rate of the main display
 *                    =off (or 0)          no limit; tools/run.ps1 sets this for tests and measurements
 *
 * The limit itself is the engine's (rsx_vulkan_backend.c vk_frame_limit, live in the menu too). All of its code reads the
 * variable as a number, so the words are turned into one here, before anybody has read it.
 *
 *   PS3_PC_FRAMECLOCK=0   leaves out what is below
 *
 * The wait for the next beat belongs before the clock's tick. Without a hook the engine waits where the game reads the pad, right
 * behind the tick: a frame's measured length is then the beat plus this frame's building time less the last one's, while the
 * pictures come at an even beat. The tick also gets its length from the flywheel of inf2_frameclock.h (it follows the calls, no
 * time is lost or made). Both only while a limit is on: without one the game measures and waits as it always did.
 *
 * Scenes. What a frame takes longer than the game's 1/30 s is dropped: the world falls behind, and in play nobody can tell. In a scene the
 * people's movements and lips fall behind their voices, which play in real time: 70 ms for each frame of 100 ms, and it adds up until
 * the scene is over. Here a frame of a scene may be 1/15 s long (the game's own byte 0x8F8696, which nothing in it sets), and what is
 * dropped even then is given back at a quarter more speed (inf2_frameclock.h, `owed`). More than 0.25 s is dropped as before: a load.
 * A scene is what neither of the two cameras the player can turn shows (their tables of methods, as in mouse_camera.cpp).
 *
 * A frame that waits for the graphics card (no limit, or a limit the card does not reach). The end of a frame, 0x1167C8, waits until the
 * draw thread is done with the frame before: time between the controller's reading and the picture. The engine measures it by the wait's
 * polls and lets the next frame begin, and read the controller, later by as much (cellPad.c, PS3_INPUT_PACE=2); it knows the polls by
 * their return address. That loop has no call in it, so the address is that of the function's last call before it, 0x116820. inFAMOUS 2 has
 * a second such wait, for its light job. Here nothing else of the main thread's sleeps in a poll: the program's fourteen other places are
 * loading, sound, films and message boxes.
 *
 *   PS3_PC_SCENE_TIME=0   scenes lose that time, as on the PS3
 *   PS3_INPUT_PACE=1      frames are not begun later for the graphics card; 0: nor for the limit
 *
 * For tests only (tools/frame_rates.ps1):
 *
 *   PS3_TEST_STEP=<rate>  every frame counts as exactly 1/rate s, however long it takes, so a PC shows what the game does at 300
 *                         frames a second without reaching them, and no frame is longer than its neighbour. The w-times of
 *                         PAD_SCRIPT go by the same clock: 0 is the world's first step, and an input at T acts on the steps from T on at
 *                         every rate (give times that are a whole number of frames in all of them: multiples of 1/6 s). The random
 *                         numbers begin the same in every run. Sound, loads and waits stay in real time.
 *   PS3_TEST_SEED=<n>     with it: another row of random numbers (0 = not set). What chance decides needs several runs of each rate
 */
#include "ppu_recomp.h"                     /* before the system's headers, as in main.cpp */

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef _WIN32
#include <windows.h>
#endif

#include "ps3emu/ps3_edition.h"
#include "ps3emu/ppu_hooks.h"
#include "ps3emu/ps3_settings.h"
#include "../engine/libs/game/inf2_frameclock.h"

extern "C" {
uint64_t ppu_timebase_now(void);                    /* sys_timer.c: the game's time base */
uint64_t ppu_timebase_framestep_us(void);           /* sys_timer.c: not 0 = the stepped clock of a measurement is on */
extern volatile unsigned g_ps3_input_pace_us;       /* cellPad.c: the length of a beat, 0 = no limit */
void ps3_pace_frame_start(void);                    /* cellPad.c: waits for the beat, once a frame */
void ppu_timebase_pin(uint64_t tb);                 /* sys_timer.c: what this thread reads as the time; 0 = the clock */
extern volatile int g_ps3_script_own_clock;         /* cellPad.c: PAD_SCRIPT's w-times go by the next one */
extern volatile long long g_ps3_script_world_us;
}

namespace {

const uint32_t kClockTick = EA(0x00078AA0), kMainLoopTick = EA(0x00192E30);      /* the tick, and where its only call returns to */
const uint32_t kStamp = 0x88;                                            /* clock: time base of the last tick, 8 bytes */
const double kTimeBase = 79800000.0;                                     /* its steps a second */

/* The display's rate as a number. Windows gives whole numbers: 59 is 59.94, 119 is 119.88. */
double display_rate()
{
    double hz = 0.0;
#ifdef _WIN32
    DEVMODEW dm;
    memset(&dm, 0, sizeof dm);
    dm.dmSize = sizeof dm;
    if (EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &dm)) hz = (double)dm.dmDisplayFrequency;
    if (hz == 23.0 || hz == 29.0 || hz == 59.0 || hz == 119.0) hz = (hz + 1.0) * 1000.0 / 1001.0;
#endif
    return hz >= 23.0 && hz <= 1000.0 ? hz : 60.0;
}

/* Is the picture taken by another camera than the one behind him and the one while he aims? No picture at all is no scene. */
const uint32_t kView = EA(0x00914DBC), kViewCamera = 0x308;                  /* the view; the camera that has it */
const uint32_t kFreeCameraMethods = EA(0x00723F68), kAimCameraMethods = EA(0x007248E8);
const uint32_t kLongFrames = EA(0x008F8696);                                 /* byte: a frame may be 1/15 s long, not 1/30 */
bool g_scenes = true;

bool in_scene()
{
    const uint32_t view = vm_read32(kView);
    if (view < 0x10000u || (view & 3)) return false;
    const uint32_t camera = vm_read32(view + kViewCamera);
    if (camera < 0x10000u || (camera & 3)) return false;
    const uint32_t methods = vm_read32(camera);
    return methods != 0 && methods != kFreeCameraMethods && methods != kAimCameraMethods;
}

bool same_word(const char* a, const char* b)
{
    for (; *a && *b; a++, b++) if ((*a | 0x20) != *b) return false;
    return *a == *b;
}

/* The test clock: frames of exactly 1/g_step s */
double g_step;
uint32_t g_seed;
const uint32_t kRandom = EA(0x00967BB0);         /* the random numbers: {a, b, c, 256 words, how many of the results are used, 256 results} */

void same_random_numbers()
{
    uint32_t v = 0x2545F491u + g_seed * 0x9E3779B9u;
    if (!v) v = 1;                           /* (0 would stay 0) */
    for (uint32_t i = 0; i < 3; i++) vm_write32(kRandom + 4 * i, 0);
    for (uint32_t i = 0; i < 256; i++) {
        v ^= v << 13; v ^= v >> 17; v ^= v << 5;
        vm_write32(kRandom + 12 + 4 * i, v);
    }
    vm_write32(kRandom + 0x40C, 256);        /* all used: the next one asked for makes 256 new ones */
}

void step_tick(ppu_context* ctx, ppu_hook_body body)
{
    static uint64_t steps;                   /* of the world, since its first */
    const uint32_t clock = (uint32_t)ctx->gpr[3];
    if (__atomic_load_n(&g_ps3_input_pace_us, __ATOMIC_ACQUIRE)) ps3_pace_frame_start();
    const uint64_t now = ppu_timebase_now();
    vm_write64(clock + kStamp, now - (uint64_t)(kTimeBase / g_step + 0.5));
    ppu_timebase_pin(now);
    ppu_hook_call(ctx, body);
    ppu_timebase_pin(0);
    const uint32_t world = vm_read32(clock + 8);
    if (!steps && (int32_t)world <= 0) return;                    /* (a float: no step of the world yet) */
    if (!steps) same_random_numbers();
    g_ps3_script_world_us = (long long)((double)steps * 1e6 / g_step + 500.0);      /* where this step begins, half a ms early for the rounding */
    steps++;
}

void clock_tick(ppu_context* ctx, ppu_hook_body body)
{
    static fclk f;
    static uint64_t left;                    /* the stamp the last tick left */
    static bool longer;                      /* the byte is ours */
    const uint32_t clock = (uint32_t)ctx->gpr[3];
    if (ctx->thread_id != 1 || (uint32_t)ctx->lr != kMainLoopTick) { ppu_hook_call(ctx, body); return; }
    if (g_step > 0.0) { step_tick(ctx, body); return; }

    const bool scene = g_scenes && !ppu_timebase_framestep_us() && in_scene();
    if (scene != longer && (!scene || !vm_read8(kLongFrames))) {
        static int told;
        vm_write8(kLongFrames, scene ? 1 : 0);
        longer = scene;
        if (told < 40) {                     /* a camera of ordinary play among them would show here */
            told++;
            const uint32_t view = vm_read32(kView), camera = view >= 0x10000u ? vm_read32(view + kViewCamera) : 0;
            fprintf(stderr, "[frametime] %s (the camera's methods: %08X)\n", scene ? "a scene: frames of up to 1/15 s, and what is dropped is given back" : "the player's camera again",
                    camera >= 0x10000u ? vm_read32(camera) : 0);
        }
    }
    if (!__atomic_load_n(&g_ps3_input_pace_us, __ATOMIC_ACQUIRE) || ppu_timebase_framestep_us()) f.run = 0;
    else {
        ps3_pace_frame_start();
        const uint64_t stamp = vm_read64(clock + kStamp);
        if (stamp != left) f.run = 0;        /* the game has set its clock anew (0x786B0, after a load): that length is the game's */
        const uint32_t w = vm_read32(clock);
        float used;                          /* what the game made of the last length: never more than its 1/30 or 1/15 s */
        memcpy(&used, &w, 4);
        fclk_used(&f, (double)used, scene);
        const uint64_t now = ppu_timebase_now();
        const double want = fclk_step(&f, (double)now / kTimeBase, scene);
        if (want >= 0.0 && want < 1.0) vm_write64(clock + kStamp, now - (uint64_t)(want * kTimeBase));
    }
    ppu_hook_call(ctx, body);
    left = vm_read64(clock + kStamp);
}

}   /* namespace */

/* main(), after the settings file was read and before anything has asked for the limit */
void frame_limit_init(void)
{
    const char* e = getenv("PS3RECOMP_FPS_CAP");
    if (!e || !*e) ps3_setting_setenv("PS3RECOMP_FPS_CAP", "60");
    else if (same_word(e, "off")) ps3_setting_setenv("PS3RECOMP_FPS_CAP", "0");
    else if (same_word(e, "display")) {
        char b[16];
        snprintf(b, sizeof b, "%.5g", display_rate());
        ps3_setting_setenv("PS3RECOMP_FPS_CAP", b);
    }
    const char* polls = getenv("PS3_INPUT_PACE_WAIT_LR");
    if (!polls || !*polls) ps3_setting_setenv("PS3_INPUT_PACE_WAIT_LR", "116824");
}

/* main(), before the game starts */
void frame_time_init(void)
{
    const char* on = getenv("PS3_PC_FRAMECLOCK");
    const char* scenes = getenv("PS3_PC_SCENE_TIME");
    const char* step = getenv("PS3_TEST_STEP");
    g_scenes = !(scenes && scenes[0] == '0' && !scenes[1]);
    if (step && atof(step) >= 30.0 && atof(step) <= 2000.0) {
        g_step = atof(step);
        if (const char* seed = getenv("PS3_TEST_SEED")) g_seed = (uint32_t)strtoul(seed, nullptr, 10);
        g_ps3_script_own_clock = 1;
        fprintf(stderr, "[frametime] PS3_TEST_STEP: every frame counts as 1/%g s, however long it takes (a test)\n", g_step);
        ppu_hook_set(kClockTick, clock_tick);
        return;
    }
    if (!(on && on[0] == '0' && !on[1])) ppu_hook_set(kClockTick, clock_tick);
}
