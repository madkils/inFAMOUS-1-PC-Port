/*
 * PS3_TEX_AHEAD (on by default, 0 = off): a package's textures are ready before anything that uses them exists.
 *
 * How this game loads: a package (r3 of 0xA84F8) goes through numbered states, the byte at +0xA8. In state 8 its reads end, in 9 the
 * SPUs finish unpacking, in 10 every entry is handed to its kind (0xA7778), in 12 it waits until the packages it needs are in
 * (0xA7720); objects are made from it only after that. Two of these get a hook:
 *
 *   0xA43A8 (package, entry)   the texture entries of state 10. The texture is [[[entry+0xC]]], +0xC of it the address of its 11 words
 *                              for the RSX. Its pixels are complete, nothing uses it yet: the draw engine gets the words, and its
 *                              thread starts to convert (engine/libs/video/rsx_tex_ahead.inc).
 *   0xA7720 (package)          state 12: while the package's textures are not ready the function is not called, which leaves the package
 *                              where it is, as it stays there for a package it needs. Ready is: in video memory; or, on a loading
 *                              screen, converted, for then the upload needs no frame of its own and comes before the next picture.
 *
 * A package waits LONGEST at most, whatever happens to the draw thread, and never while the game itself stands still until everything is
 * loaded (0x9C9C0: loader+4 is 1): no picture is drawn then, so nothing would be uploaded either.
 */
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <mutex>

#include "ps3emu/ps3_edition.h"
#include "ppu_recomp.h"
#include "ps3emu/inf2_frame.h"
#include "ps3emu/pc_stats.h"
#include "ps3emu/ppu_hooks.h"

extern "C" {    /* rsx_draw_engine.h */
int      rsx_draw_engine_tex_ahead_start(void);
uint32_t rsx_draw_engine_tex_ahead(const uint32_t words[11], int loading);
int      rsx_draw_engine_tex_ahead_ready(uint32_t number, int uploaded);
}

namespace {

const uint32_t TEXTURE_ENTRY = EA(0x000A43A8), PACKAGE_WAITS = EA(0x000A7720);
const uint32_t LOADER_PTR = EA(0x0076205C), LOADER_DRAINS = 4;
const uint32_t CLOCK_PTR = EA(0x00761F1C), CLOCK_RATE = 0x44;       /* the clock's rate, a float: 0 while the world stands still */

using steady = std::chrono::steady_clock;
constexpr auto LONGEST = std::chrono::milliseconds(500);

struct waiting {
    uint32_t package = 0, last = 0;     /* the number of its last texture */
    bool held = false;
    steady::time_point since;           /* when it was first held; before that, when its last texture came */
};
waiting s_waiting[64];                  /* packages between state 10 and 13; more at once: the oldest is not held (counted) */
std::mutex s_lock;
ppu_hook_fn s_next_entry, s_next_waits; /* what was hooked there before */
uint64_t *s_held, *s_given_up, *s_no_place;

bool is_guest(uint32_t a) { return a >= 0x10000u && a < 0xD0000000u; }
uint32_t follow(uint32_t a) { return is_guest(a) ? vm_read32(a) : 0; }

void go_on(ppu_context* ctx, ppu_hook_body body, ppu_hook_fn next)
{
    if (next) next(ctx, body);
    else ppu_hook_call(ctx, body);
}

bool no_world_on_screen()
{
    const uint32_t clock = vm_read32(CLOCK_PTR);
    return (is_guest(clock) && !(vm_read32(clock + CLOCK_RATE) & 0x7FFFFFFFu)) || inf2_frame_loading();
}

void remember(uint32_t package, uint32_t number)
{
    const std::lock_guard<std::mutex> hold(s_lock);
    waiting* place = &s_waiting[0];
    for (waiting& w : s_waiting) {
        if (w.package == package) { place = &w; break; }
        if (place->package && (!w.package || w.since < place->since)) place = &w;
    }
    if (place->package && place->package != package) pc_stat_add(s_no_place, 1);
    *place = { package, number, false, steady::now() };
}

void texture_entry(ppu_context* ctx, ppu_hook_body body)
{
    const uint32_t package = (uint32_t)ctx->gpr[3], entry = (uint32_t)ctx->gpr[4];
    go_on(ctx, body, s_next_entry);

    const uint32_t texture = follow(follow(follow(entry + 0xC)));
    const uint32_t at = is_guest(texture) ? follow(texture + 0xC) : 0;
    if (!is_guest(at)) return;
    uint32_t words[11];
    for (uint32_t i = 0; i < 11; i++) words[i] = vm_read32(at + 4 * i);
    if (const uint32_t number = rsx_draw_engine_tex_ahead(words, no_world_on_screen())) remember(package, number);
}

/* true: the package's textures are not ready, it stays in state 12 */
bool stays(uint32_t package)
{
    const std::lock_guard<std::mutex> hold(s_lock);
    for (waiting& w : s_waiting) {
        if (w.package != package) continue;
        const uint32_t loader = vm_read32(LOADER_PTR);
        const bool drains = is_guest(loader) && vm_read32(loader + LOADER_DRAINS);
        if (!drains && !rsx_draw_engine_tex_ahead_ready(w.last, !no_world_on_screen())) {
            const steady::time_point now = steady::now();
            if (!w.held) { w.held = true; w.since = now; pc_stat_add(s_held, 1); }
            if (now - w.since < LONGEST) return true;
            pc_stat_add(s_given_up, 1);
        }
        w = {};
        return false;
    }
    return false;
}

void package_waits(ppu_context* ctx, ppu_hook_body body)
{
    if (!stays((uint32_t)ctx->gpr[3])) go_on(ctx, body, s_next_waits);
}

}  // namespace

/* before the game runs (main.cpp) */
void texture_ahead_init(void)
{
    if (!rsx_draw_engine_tex_ahead_start()) return;
    s_held = pc_stat_slot("Textures", "packages kept back", "loaded packages that waited for their textures", PC_STAT_COUNT);
    s_given_up = pc_stat_slot("Textures", "packages kept back too long", "their textures were not ready after half a second: made at a draw", PC_STAT_COUNT);
    s_no_place = pc_stat_slot("Textures", "packages not kept back", "more than 64 were loading at once", PC_STAT_COUNT);
    s_next_entry = ppu_hook_get(TEXTURE_ENTRY);
    s_next_waits = ppu_hook_get(PACKAGE_WAITS);
    ppu_hook_set(TEXTURE_ENTRY, texture_entry);
    ppu_hook_set(PACKAGE_WAITS, package_waits);
}
