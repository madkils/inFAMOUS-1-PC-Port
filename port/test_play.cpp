/*
 * Orders to a running game, and a line now and then about how it goes. FOR TESTS ONLY, never for play: tools/endings.ps1 and
 * tools/long_play.ps1 need the game to save and to load at a moment they choose, with nobody at the controller.
 *
 * PS3_TEST_ORDERS=<file>   The file holds one order, "<number> <word>"; a new number is a new order (one that is there at the start is an
 *                          old one). It is looked at four times a second.
 *                            save    the game's own autosave (0x050078)
 *                            load    the newest save, as Continue does it, without a question (0x0500B0); then the world begins again, as
 *                                    after a load from the pause menu: the save manager's byte +0x8AB1 says so
 *                            begin   the world begins again at its last start point, as after a death (0x055B70)
 *                            new     a new game (0x04FF98). In play the game first asks whether to save, the cursor on No, and plays on until
 *                                    somebody answers: No and Yes go on (the world begins again, called at 0x10DEE0), Circle drops it
 *                          These are carried out at the save manager's step (0x10DBE8, once a frame on the main thread, in the pause menu too)
 *                          when a game is loaded and the manager is free. The log says when it was given and when the manager was free again.
 *                            quit    what the F2 menu's Quit does, at once, whatever the game is doing
 *                            restart what the F2 menu's Restart does, the same way
 *                            mission <mission>[:<checkpoint>], warp <x>,<y>,<z>[,<degrees>]     test_story.cpp
 * PS3_TEST_WATCH=<file>    Every PS3_TEST_WATCH_S seconds (60) a line, tabs between: seconds since the start, frames, the middle, the
 *                          99 % and the longest frame of the main thread in ms, the longest one that was not within 5 s of a world that
 *                          began again, how often the world began again, saves and loads carried out since the start.
 *
 * With either of them, every call of 0x2C5078 (the world begins again: a death, a load, a mission that is started once more) is in the log.
 */
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#include "ps3emu/ps3_edition.h"
#include "ppu_recomp.h"
#include "ps3emu/ppu_hooks.h"
#include "player_options.h"
#include "streets.h"

extern "C" void ps3_indirect_call_to(ppu_context* ctx, uint32_t target);
extern "C" void ps3_host_quit(const char* why);
extern "C" void ps3_host_restart(const char* why);

namespace {

const uint32_t kSaves = EA(0x007D5F80), kBusy = kSaves + 0x8AB0, kBeginsAgain = kSaves + 0x8AB1, kPlayTimes = kSaves + 0xFC;
const uint32_t kScenario = EA(0x00915DB0);
const uint32_t kStep = EA(0x0010DBE8), kWorldBegins = EA(0x002C5078);
struct Order { const char* word; uint32_t function; bool busy, world; };                /* busy: the save manager is, from the call on */
const Order kOrder[] = { { "save", EA(0x00050078), true, false }, { "load", EA(0x000500B0), true, true }, { "begin", EA(0x00055B70), false, false }, { "new", EA(0x0004FF98), true, false } };
enum { ORDERS = sizeof kOrder / sizeof *kOrder, SAVE = 0, LOAD = 1 };
enum { BUCKETS = 2000 };                                        /* a tenth of a millisecond each; the last one: longer */

std::atomic<int> s_order{ -1 };                                 /* the next one, until the game's thread takes it */
std::atomic<int> s_number;
std::atomic<uint32_t> s_begun, s_done[ORDERS];
std::atomic<uint32_t> s_bucket[BUCKETS], s_longest, s_longestInPlay;     /* the latter two in us */
ppu_hook_fn s_stepBefore, s_worldBefore;

uint64_t now()
{
    return (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
void go(ppu_context* c, ppu_hook_body body, ppu_hook_fn before) { if (before) before(c, body); else ppu_hook_call(c, body); }
void atLeast(std::atomic<uint32_t>& a, uint32_t v) { if (v > a.load(std::memory_order_relaxed)) a.store(v, std::memory_order_relaxed); }

bool loaded()
{
    if (!vm_read32(kScenario)) return false;
    for (uint32_t i = 0; i < 3; i++) { const uint32_t t = vm_read32(kPlayTimes + 4 * i); if (t && t < 0x7F800000u) return true; }
    return false;
}

uint64_t s_worldAt;                                             /* this and the next are the main thread's */

void step(ppu_context* c, ppu_hook_body body)
{
    static uint64_t s_last, s_given;
    static int s_running = -1;
    const uint64_t t = now();
    if (s_last) {
        const uint32_t us = (uint32_t)(t - s_last > 0xFFFFFFFFu ? 0xFFFFFFFFu : t - s_last);
        s_bucket[us / 100 < BUCKETS ? us / 100 : BUCKETS - 1].fetch_add(1, std::memory_order_relaxed);
        atLeast(s_longest, us);
        if (t - s_worldAt > 5000000) atLeast(s_longestInPlay, us);
    }
    s_last = t;
    if (s_running >= 0 && !vm_read8(kBusy)) {
        fprintf(stderr, "[test] order %d (%s) carried out after %.2f s\n", s_number.load(), kOrder[s_running].word, (double)(t - s_given) / 1e6);
        s_done[s_running].fetch_add(1, std::memory_order_relaxed);
        s_worldAt = t;
        s_running = -1;
    }
    go(c, body, s_stepBefore);
    const int order = s_order.load(std::memory_order_acquire);
    if (order < 0 || s_running >= 0 || vm_read8(kBusy) || !loaded()) return;
    s_order.store(-1, std::memory_order_relaxed);
    fprintf(stderr, "[test] order %d: %s\n", s_number.load(), kOrder[order].word);
    const ppu_context keep = *c;
    c->gpr[2] = GAME_TOC;
    ps3_indirect_call_to(c, kOrder[order].function);
    *c = keep;
    if (kOrder[order].busy && !vm_read8(kBusy)) { fprintf(stderr, "[test] order %d (%s) was not taken by the game\n", s_number.load(), kOrder[order].word); return; }
    if (kOrder[order].world) vm_write8(kBeginsAgain, 1);
    s_running = order;
    s_given = s_worldAt = t;
}

void worldBegins(ppu_context* c, ppu_hook_body body)
{
    s_worldAt = now();
    fprintf(stderr, "[test] the world begins again (%u), asked for at %08X\n", s_begun.fetch_add(1) + 1, (uint32_t)c->lr);
    go(c, body, s_worldBefore);
}

void readOrders(const char* path, bool first)
{
    static int s_last;
    FILE* f = fopen(path, "r");
    if (!f) return;
    int number = 0;
    char word[16] = "", what[128] = "";
    const int n = fscanf(f, "%d %15s %127s", &number, word, what);
    fclose(f);
    if (n < 2 || number == s_last) return;
    s_last = number;
    if (first) return;                      /* it was for the game before this one: "restart" would never end */
    if (!strcmp(word, "quit") || !strcmp(word, "restart")) {
        fprintf(stderr, "[test] order %d: %s\n", number, word);
        if (*word == 'q') ps3_host_quit("a test's order"); else ps3_host_restart("a test's order");
        return;
    }
    if (!strcmp(word, "mission") || !strcmp(word, "warp")) {
        fprintf(stderr, "[test] order %d: %s %s\n", number, word, what);
        test_story_ask(*word == 'm' ? what : "", *word == 'm' ? "" : what);
        return;
    }
    for (int i = 0; i < ORDERS; i++)
        if (!strcmp(word, kOrder[i].word)) { s_number.store(number); s_order.store(i, std::memory_order_release); return; }
    fprintf(stderr, "[test] order %d: '%s' is none\n", number, word);
}

/* takes what was counted since the last line */
void writeLine(FILE* f, double seconds)
{
    uint32_t n[BUCKETS], all = 0;
    for (int i = 0; i < BUCKETS; i++) all += n[i] = s_bucket[i].exchange(0, std::memory_order_relaxed);
    const auto at = [&](double part) {
        uint32_t left = (uint32_t)(part * all);
        for (int i = 0; i < BUCKETS; i++) { if (n[i] > left) return (i + 0.5) / 10.0; left -= n[i]; }
        return 0.0;
    };
    fprintf(f, "%.0f\t%u\t%.2f\t%.2f\t%.1f\t%.1f\t%u\t%u\t%u\n", seconds, all, all ? at(0.5) : 0.0, all ? at(0.99) : 0.0,
            s_longest.exchange(0) / 1000.0, s_longestInPlay.exchange(0) / 1000.0, s_begun.load(), s_done[SAVE].load(), s_done[LOAD].load());
    fflush(f);
}

void watch(const char* orders, FILE* lines, double every)
{
    const uint64_t t0 = now();
    double next = every;
    if (orders) readOrders(orders, true);
    for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        if (orders) readOrders(orders, false);
        const double t = (double)(now() - t0) / 1e6;
        if (lines && t >= next) { writeLine(lines, t); while (next <= t) next += every; }
    }
}

}   /* namespace */

void test_play_init(void)
{
    const char* orders = getenv("PS3_TEST_ORDERS");
    const char* lines = getenv("PS3_TEST_WATCH");
    const char* e = getenv("PS3_TEST_WATCH_S");
    if (orders && !*orders) orders = nullptr;
    if (lines && !*lines) lines = nullptr;
    test_story_init(orders != nullptr);
    if (!orders && !lines) return;
    if (!ppu_hook_exists(kStep)) { fprintf(stderr, "[test] PS3_TEST_ORDERS, PS3_TEST_WATCH: no hook slot at %08X, this game module was built from an older hooks.txt: not used\n", kStep); return; }
    FILE* f = lines ? fopen(lines, "w") : nullptr;
    if (lines && !f) fprintf(stderr, "[test] PS3_TEST_WATCH: %s cannot be written\n", lines);
    if (f) { fprintf(f, "seconds\tframes\tmiddle\t99 %%\tlongest\tlongest in play\tworld began again\tsaves\tloads\n"); fflush(f); }
    s_stepBefore = ppu_hook_get(kStep);
    ppu_hook_set(kStep, step);
    if (ppu_hook_exists(kWorldBegins)) { s_worldBefore = ppu_hook_get(kWorldBegins); ppu_hook_set(kWorldBegins, worldBegins); }
    else fprintf(stderr, "[test] no hook slot at %08X: a world that begins again is not counted\n", kWorldBegins);
    fprintf(stderr, "[test] NOT FOR PLAY: orders from %s, lines to %s\n", orders ? orders : "nowhere", f ? lines : "nowhere");
    const double every = e ? atof(e) : 0.0;
    std::thread(watch, orders, f, every > 0.0 ? every : 60.0).detach();
}
