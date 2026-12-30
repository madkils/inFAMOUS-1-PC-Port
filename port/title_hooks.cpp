/*
 * The PC code that runs at the entry of game functions (titles/BCUS98119.hooks.txt has the list; most of it is in
 * natives/main, set when the module was loaded: what is timed here is that version, if there is one).
 *
 * Measuring: with PS3_FTRACE on, the time the game's main thread spends in its waits for the SPUs is written to the
 * timeline as PS3_FT_MAIN_WAIT spans (who = 1 the job-group wait, 2 the pass over all objects, 3 the loader's slice; a = the
 * caller's return address; b = the marker waited for). Without PS3_FTRACE the first two hooks are not set.
 *
 * The loader's slice, func_0009D0D8, is the main loop's one call a frame into the streaming of the world (r3 = the loader:
 * +8 the slice's deadline, +768 / +776 / +784 the heads of its three queues). It is the same function as inFAMOUS 2's
 * 0xB1388 and has the same twin without a deadline, func_0009C9C0 (inFAMOUS 2's 0xB0644), so the same two things are done:
 *   - a frame of the main thread begins there: the play log's mainw= / main= fields, and with the play log (or PS3_SLOWFRAME=1)
 *     a line for every slow frame of the main thread (PS3_SLOWFRAME=0: none, PS3_SLOWFRAME_MS its limit);
 *   - PS3_IO_WAIT / PS3_PC_LOAD_ONCE (engine/libs/game/inf2_iowait.c): the loops' usleep(3) polls wait for the thread that reads
 *     files instead of spinning, the 30 ms slice of a stopped clock ends when nothing is queued, and in play the loader looks once a
 *     frame instead of waiting up to 3.3 ms of it. PS3_IO_WAIT=0 PS3_PC_LOAD_ONCE=0: the game's loops as they were;
 *   - PS3_PC_LOAD_STEPS bit 4: the time it may work goes with the length of a frame (slice_share; bits 1 and 2: natives/main/pack_loading.cpp).
 *
 * Skipping a movie (movies/cutscene/): engine/libs/game/inf2_movie_skip.c, by holding START or CROSS until its ring is full
 * (PS3_MOVIE_SKIP=0: off; PS3_MOVIE_SKIP_AUTO=splash: a test run needs no button for the 11.8 s before the title screen loads).
 * No hook; it only has to know where this game keeps its movies' requests: the streaming manager is at 0x008EB1E0, a request's
 * cancel is func_001879E8 (+84 = -132 if it was 0), "is it over" func_00187950 (+84 set or +28 over 4).
 */
#include <cstdint>
#include <cstdlib>
#include <chrono>
#include <cmath>
#include <thread>

#include "ps3emu/ps3_edition.h"
#include "ppu_recomp.h"
#include "ps3emu/ppu_hooks.h"
#include "ps3emu/ps3_ftrace.h"
#include "ps3emu/ps3_framechain.h"
#include "ps3emu/pc_stats.h"
#include "ps3emu/ps3_slowframe.h"
#include "ps3emu/inf2_frame.h"
#include "ps3emu/inf1_archive.h"
#include "ps3emu/inf2_movie.h"
#include "cheats.h"
#include "mouse_camera.h"
#include "player_options.h"
#include "saves.h"
#include "spoons_probe.h"
#include "film_player.h"
#include "streets.h"
#include "wide_view.h"

void camera_view_init(void);                       /* port/camera_view.cpp */
extern "C" void inf1_shadowcache_install(void);    /* engine/libs/game/inf1_shadowcache.c */
extern "C" void inf1_shadowstill_install(void);    /* engine/libs/game/inf1_shadowstill.c */

extern "C" void pc_city_game_install(void);

static ppu_hook_fn s_group_wait, s_object_pass;      /* the module's own versions */

static void timed(ppu_context* ctx, ppu_hook_body body, ppu_hook_fn pc, uint32_t who, uint32_t b)
{
    const uint32_t lr = (uint32_t)ctx->lr;
    const uint64_t t0 = PS3_FT_ON() ? ps3_ft_now() : 0;
    if (pc) pc(ctx, body);
    else ppu_hook_call(ctx, body);
    if (t0) ps3_ft_span(PS3_FT_MAIN_WAIT, who, lr, b, t0, ps3_ft_now());
}

static void group_wait(ppu_context* ctx, ppu_hook_body body)
{
    timed(ctx, body, s_group_wait, 1, vm_read16((uint32_t)ctx->gpr[3] + 0x2A));
}

static void object_pass(ppu_context* ctx, ppu_hook_body body)
{
    timed(ctx, body, s_object_pass, 2, 0);
}

/* The clock object (func_0009D0D8 reads it through the same pointer): +8 the last frame's length in seconds, 0 while the world
 * stands still, +0x44 the clock's rate, 0 when stopped. */
const uint32_t CLOCK_PTR = EA(0x00761F1C), CLOCK_RATE = 0x44;
static bool s_slow_frames;
static struct { bool saves, cheats, options, volumes, shape; } s_has;       /* the parts of the port that this edition of the game has */
extern "C" unsigned long long ps3_qpc_us(void);

/* PS3_LOAD_LOG=1: when the clock stops and goes on, and what is left in the loader's three queues after a slice of 5 ms or more. An
 * entry: +8 its queue, +20 the next one, +36 its package, whose +168 is the state it is in (func_000A84F8) and +169 the next. */
static bool s_load_log;
static void slice_note(uint32_t loader, uint32_t clock, unsigned long long us)
{
    static unsigned long long s_since;
    static int s_stands = -1;
    const unsigned long long now = ps3_qpc_us();
    const int stands = clock >= 0x10000u && clock < 0xC0000000u && (vm_read32(clock + CLOCK_RATE) & 0x7FFFFFFFu) == 0;
    if (stands != s_stands) {
        fprintf(stderr, "[load] the clock %s, %.1f ms after its last change\n", stands ? "stands" : "goes", s_since ? (double)(now - s_since) / 1e3 : 0.0);
        s_stands = stands;
        s_since = now;
    }
    if (us < 5000) return;
    char line[512];
    int n = 0, left = 0;
    for (uint32_t q = 0; q < 3; q++)
        for (uint32_t e = vm_read32(loader + 768 + 8 * q); e >= 0x10000u && e < 0xC0000000u && left < 200; e = vm_read32(e + 20), left++) {
            const uint32_t p = vm_read32(e + 36);
            if (n < (int)sizeof line - 64)
                n += snprintf(line + n, sizeof line - (size_t)n, " %u:%08X/%u>%u", q, p, p ? vm_read8(p + 168) : 0u, p ? vm_read8(p + 169) : 0u);
        }
    line[n] = 0;
    fprintf(stderr, "[load] a slice of %.1f ms, the clock %s; left %d:%s\n", (double)us / 1e3, stands ? "stands" : "goes", left, line);
}

/* In play the loader may work a tenth of a PS3 frame, 3.33 ms, in every frame: 100 ms a second there, 800 ms a second at 240 pictures, most
 * of each frame. Here it gets a quarter of what the frame takes without it, 0.5 ms at least and never more than 3.33 ms. A second of loading
 * still holds two and a half times the PS3's time, and each of them does several times as much. 00761F20 is the tenth, read by 0009D0D8 only. */
const uint32_t SLICE_TENTH = EA(0x00761F20);
static bool s_share;
static void slice_share(unsigned long long now, unsigned long long last_begin, unsigned long long last_took)
{
    if (!last_begin) {                                           /* the first frame: is it the number this was made for? */
        const uint32_t tenth = vm_read32(SLICE_TENTH);
        s_share = tenth == 0x3DCCCCCDu;
        if (s_share) fprintf(stderr, "[load] in play the loader gets a quarter of a frame, 3.33 ms at most (PS3_PC_LOAD_STEPS)\n");
        else fprintf(stderr, "[load] in play the loader gets 3.33 ms of every frame: %08X at %08X is not the expected tenth\n", tenth, SLICE_TENTH);
        return;
    }
    const unsigned long long frame = now - last_begin;
    const float without = frame > last_took ? (float)(frame - last_took) : 0.f;      /* us */
    float share = without * 0.25f / (1e6f / 30.f);
    share = share < 0.015f ? 0.015f : share < 0.1f ? share : 0.1f;
    uint32_t bits; memcpy(&bits, &share, 4);
    vm_write32(SLICE_TENTH, bits);
}

static void loader_slice(ppu_context* ctx, ppu_hook_body body)
{
    const uint32_t clock = vm_read32(CLOCK_PTR), loader = (uint32_t)ctx->gpr[3];
    const bool goes = clock >= 0x10000u && clock < 0xC0000000u && (int32_t)vm_read32(clock + 8) > 0;
    inf2_frame_title_begin(goes);
    ps3_fc_main_frame(goes);
    if (s_slow_frames) ps3_sf_main_frame();
    if (s_has.volumes) sound_volumes_frame(ctx);
    if (s_has.options) game_options_frame(ctx);
    if (s_has.shape) wide_view_frame(ctx, goes);
    if (s_has.saves) saves_frame(goes);
    if (s_has.cheats) cheats_frame(ctx);
    static unsigned long long s_began, s_took;
    const unsigned long long t0 = s_load_log || s_share ? ps3_qpc_us() : 0;
    if (s_share) slice_share(t0, s_began, s_took);
    timed(ctx, body, nullptr, 3, 0);
    if (t0) { s_began = t0; s_took = ps3_qpc_us() - t0; }
    if (s_load_log) slice_note(loader, clock, s_took);
    inf2_frame_title_slice_done();
}

static bool is_set(const char* name)
{
    const char* e = getenv(name);
    return e && *e && !(e[0] == '0' && !e[1]);
}

/* 003AA840, the end of a frame's commands: it lets the old end of the stream go on into them, then moves `put`. It is the only
 * place that does after the start, so the thread that reads the commands sleeps until it has run (cellGcmSys.c). */
extern "C" void cellGcm_doorbell(void);
static void commands_kick(ppu_context* ctx, ppu_hook_body body)
{
    ppu_hook_call(ctx, body);
    cellGcm_doorbell();
}

/* 00558AE0 ends the sound driver (r3): it clears bit 1 of the driver's state, waits for its first thread, the one the timer wakes, and
 * then for the second, which sleeps on the queue at +84 until the first tells it how many blocks to mix. The first goes round once
 * more after the state changed and tells it only if a block was read since its last round. If not, the second is never woken and the
 * game never ends. The timer beats once a block, the sound card takes two at a time: every other time the game hung here and was
 * ended after 3 s. So the second gets a word of its own once the state is changed: no blocks, look at the state. */
extern "C" int sys_event_queue_push_by_id(uint32_t queue_id, uint64_t source, uint64_t data1, uint64_t data2, uint64_t data3);
static void sound_end(ppu_context* ctx, ppu_hook_body body)
{
    const uint32_t driver = (uint32_t)ctx->gpr[3], queue = vm_read32(driver + 84);
    if ((vm_read32(driver) & 3) == 3 && queue != 0xFFFFFFFFu)
        std::thread([driver, queue] {
            for (int ms = 0; (vm_read32(driver) & 3) == 3 && ms < 5000; ms++) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            sys_event_queue_push_by_id(queue, 0, 0, 0, 0);
        }).detach();
    ppu_hook_call(ctx, body);
}

/* PS3_LOAD_LOG=1: when the sequence that brings the player into the world (a load, a new start after a death) enters each of its
 * states, and how long the one before took. 002C31F0 and 002C7930 are the only places that change the state (+0x14) of its two kinds. */
static void load_state(ppu_context* ctx, ppu_hook_body body, const char* kind)
{
    static unsigned long long s_last;
    const uint32_t who = (uint32_t)ctx->gpr[3], was = vm_read32(who + 0x14), next = (uint32_t)ctx->gpr[4];
    if (was != next) {
        const unsigned long long now = ps3_qpc_us();
        fprintf(stderr, "[load] %s %08X: state %u -> %u, %.0f ms after the last change\n", kind, who, was, next, s_last ? (double)(now - s_last) / 1e3 : 0.0);
        s_last = now;
    }
    ppu_hook_call(ctx, body);
}
static void load_state_a(ppu_context* ctx, ppu_hook_body body) { load_state(ctx, body, "start"); }
static void load_state_b(ppu_context* ctx, ppu_hook_body body) { load_state(ctx, body, "move"); }

/* The screen shown while the world loads (one object, 008FA160): {s32 quote, -1 = none; ...; +0x250 brightness; +0x254 phase: 0 off,
 * 1 waits for black, 2 comes, 3 stands, 4 goes; +0x25C since when, 1440ths of a second}. It has times of its own: without a quote 2 s of
 * black, 2 to come, 1 to stand and half a second to go. The console loads for longer than that; here the world is there after a good
 * second and the player would wait for the rest. 0023F6A0 is what the game calls, in every frame, once everything is loaded: from
 * then on the screen goes, from the brightness it has.
 * PS3_PC_LOAD_SCREEN: 1 (default) with a quote it stays as long as the game wants, for that is the time to read it; 2: that one goes at
 * once too; 0: the game's own times. */
const uint32_t SCREEN_CLOCK_PTR = EA(0x007687C8), SCREEN_LIGHT = 0x250, SCREEN_PHASE = 0x254, SCREEN_SINCE = 0x25C;
static int s_load_screen = 1;
static void screen_go(ppu_context* ctx, ppu_hook_body body)
{
    const uint32_t me = (uint32_t)ctx->gpr[3];
    ppu_hook_call(ctx, body);
    const uint32_t phase = vm_read32(me + SCREEN_PHASE), clock = vm_read32(SCREEN_CLOCK_PTR);
    if ((phase != 2 && phase != 3) || clock < 0x10000u || clock >= 0xC0000000u) return;
    const bool quote = (int32_t)vm_read32(me) != -1;
    const uint32_t now = vm_read32(clock + 0x24), bits = vm_read32(me + SCREEN_LIGHT);
    float light; memcpy(&light, &bits, 4);
    if (s_load_log) {
        static uint32_t said;
        if (said != vm_read32(me + SCREEN_SINCE)) {
            said = vm_read32(me + SCREEN_SINCE);
            fprintf(stderr, "[load] screen: everything is loaded; %s, phase %u for %.0f ms, brightness %.2f\n", quote ? "a quote" : "no quote", phase,
                    (double)(int32_t)(now - said) / 1.44, (double)light);
        }
    }
    if (!s_load_screen || (quote && s_load_screen != 2) || !(light >= 0.f && light <= 1.f)) return;
    /* it goes along 1 - (3 x^2 - 2 x^3) in half a second: x where that is the brightness it has now */
    const float x = phase == 3 ? 0.f : 0.5f - sinf(asinf(2.f * light - 1.f) / 3.f);
    vm_write32(me + SCREEN_PHASE, 4u);
    vm_write32(me + SCREEN_SINCE, now - (uint32_t)(x * 720.f));
}

/* PS3_STATS_LOG=<frames>: every so many frames all counters (pc_stats.h) that are not 0 go to the log, "[stats] group | name |
 * a frame | worst | since the start". Averages and worst are those of the last PC_STATS_WINDOW frames. */
static uint64_t s_stats_every;
static void stats_log(void)
{
    const uint64_t f = pc_stats_frames();
    if (!f || f % s_stats_every) return;
    fprintf(stderr, "[stats] frame %llu\n", (unsigned long long)f);
    for (int i = 0; i < pc_stats_count(); i++) {
        struct pc_stat_view v;
        if (pc_stats_get(i, &v) && v.total)
            fprintf(stderr, "[stats] %s | %s | %.1f | %.0f | %llu\n", v.group, v.name, v.avg, v.worst, (unsigned long long)v.total);
    }
}

/* Nothing but the files keeps the game from going on: a loading screen, or its clock stands (loader_slice's CLOCK_RATE). */
static int waits_for_files(void)
{
    if (inf2_frame_loading()) return 1;
    const uint32_t clock = vm_read32(CLOCK_PTR);
    return clock >= 0x10000u && clock < 0xC0000000u && vm_read32(clock + CLOCK_RATE) == 0;
}

void title_hooks_init(void)
{
    s_has = { !!ps3_edition_has("saves"), !!ps3_edition_has("cheats"), !!ps3_edition_has("options"), !!ps3_edition_has("volumes"), !!ps3_edition_has("shape") };
    const char* every = getenv("PS3_STATS_LOG");
    s_stats_every = every ? strtoull(every, nullptr, 10) : 0;
    if (s_stats_every) pc_stats_on_frame(stats_log);

    const char* slow = getenv("PS3_SLOWFRAME");
    s_slow_frames = slow && *slow ? is_set("PS3_SLOWFRAME") : is_set("PS3RECOMP_PLAYLOG");
    const char* steps = getenv("PS3_PC_LOAD_STEPS");
    s_share = !steps || !*steps || (atoi(steps) & 4);
    ppu_hook_set(EA(0x0009D0D8), loader_slice);
    static const inf2_iowait_at loops = { EA(0x0009C9C0), EA(0x0009CA58), EA(0x0009D0D8), EA(0x0009D27C), 768, CLOCK_PTR, CLOCK_RATE };
    if (ps3_edition_has("loading")) inf2_iowait_install_at(&loops);     /* (its hook goes around loader_slice) */

    if (ps3_edition_has("archive")) inf1_archive_install(waits_for_files);  /* PS3_PC_ARCHIVE: the archives' blocks are read and unpacked by PC code */

    static const inf2_movie_at movies = { { EA(0x00760C84), EA(0x00762480) }, 64, 68, 28, 64, 84 };
    if (ps3_edition_has("films-ahead")) inf2_movie_install_at(&movies);

    ppu_hook_set(EA(0x003AA840), commands_kick);
    if (ps3_edition_has("sound-end")) ppu_hook_set(EA(0x00558AE0), sound_end);
    if (ps3_edition_has("volumes")) sound_volumes_init();
    if (ps3_edition_has("options")) game_options_init();
    if (ps3_edition_has("city")) pc_city_game_install();             /* PS3_PC_CITY: the static city (engine/libs/game/pc_city_game_inf1.c) */
    if (ps3_edition_has("shadows-kept")) inf1_shadowcache_install();         /* PS3_PC_SHADOW_CACHE: the far part of the sun's shadow map is kept */
    if (ps3_edition_has("shadows-kept")) inf1_shadowstill_install();         /* PS3_PC_SHADOW_STILL: still casters are drawn once. After the line above: it is asked first and hands on */

    if (ps3_edition_has("mouse")) mouse_camera_init();                /* PS3_MOUSE_CAM_HOOK: the mouse turns the camera itself */
    if (ps3_edition_has("saves")) saves_init();                       /* the play time and the pictures of the saves. After the mouse: its hooks go around those */
    if (ps3_edition_has("motion")) camera_view_init();                 /* PS3_PC_CAMERA: each picture's camera for the engine. After the city: it hands on to it */

    if (getenv("PS3_FTRACE") && ps3_edition_has("notes")) {
        s_group_wait = ppu_hook_get(EA(0x0041FC38));
        s_object_pass = ppu_hook_get(EA(0x00287058));
        ppu_hook_set(EA(0x0041FC38), group_wait);
        ppu_hook_set(EA(0x00287058), object_pass);
    }
    if (const char* e = getenv("PS3_PC_LOAD_SCREEN"); e && *e) s_load_screen = atoi(e);
    if (!ps3_edition_has("load-screen")) s_load_screen = 0;
    s_load_log = is_set("PS3_LOAD_LOG") && ps3_edition_has("notes");
    if ((s_load_screen || s_load_log) && ps3_edition_has("load-screen")) ppu_hook_set(EA(0x0023F6A0), screen_go);
    if (s_load_log) {
        ppu_hook_set(EA(0x002C31F0), load_state_a);
        ppu_hook_set(EA(0x002C7930), load_state_b);
    }
    if (ps3_edition_has("streets")) streets_init();
    if (ps3_edition_has("test-play")) test_play_init();
    if (ps3_edition_has("films")) film_player_init();
    if (ps3_edition_has("census")) census_init();
    if (ps3_edition_has("probe")) spoons_probe_init();                /* its hooks go around these */
    if (ps3_edition_has("cheats")) cheats_init();                      /* the F2 menu's Cheats page. Last: what is switched on goes around all of them */
}
