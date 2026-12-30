/* pc_playtime.c -- [saves] how long the player has played: real time in which the game's clock runs and there is a world to
 * play in. Not the title, no loading screen, no pause. The game itself counts only from when a difficulty was chosen (STATE, inf2_savestate.c), so an old save
 * says "at least". */
#include "../../include/ps3emu/ps3_title_view.h"
#include "../../include/ps3emu/pc_saves.h"
#include <stdint.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

extern uint8_t* vm_base;
extern unsigned long long ps3_ms_now(void);
#define CLOCK_STEP 0x00A2C508u               /* inFAMOUS 2 (pc_playtime_title: any other title says it itself): the game clock's frame length in seconds, 0 = it stands */

static volatile uint64_t s_us;               /* microseconds played */
static int s_world;                          /* the player has had the camera: this is no title screen */

static uint64_t now_us(void)
{
#ifdef _WIN32
    static LARGE_INTEGER f;
    LARGE_INTEGER t;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return (uint64_t)((double)t.QuadPart * 1e6 / (double)f.QuadPart);
#else
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
#endif
}

double pc_playtime(void) { return (double)__atomic_load_n(&s_us, __ATOMIC_RELAXED) * 1e-6; }

/* The main thread, once a frame: the clock runs, there is a world. A frame longer than a quarter of a second is a load, not play. */
static void one_frame(int runs, int world)
{
    static uint64_t last;
    const uint64_t t = now_us(), d = last ? t - last : 0;
    last = t;
    if (!world) s_world = 0;
    else if (ps3_title_view_gameplay(ps3_ms_now()) == 1) s_world = 1;
    if (runs && s_world && d < 250000u) __atomic_store_n(&s_us, s_us + d, __ATOMIC_RELAXED);
}
void pc_playtime_frame(void)
{
    if (!vm_base) return;
    uint32_t v;
    memcpy(&v, vm_base + CLOCK_STEP, 4);
    v = __builtin_bswap32(v);
    one_frame(v > 0 && v < 0x7F800000u, 1);
}
void pc_playtime_title(int runs, int world) { one_frame(runs, world); }
