/*
 * To any mission, checkpoint or place of the game a few seconds after the world stands, and a line in the log whenever a mission begins,
 * reaches a checkpoint or ends. FOR TESTS ONLY, never for play: most of the story has never run here, and nobody can play all of it for
 * every change. tools/story_tour.ps1 goes from mission to mission with this.
 *
 * PS3_TEST_MISSION=<mission>[:<checkpoint>]   names as in cache/oid_manifest.txt, capitals do not matter, or their numbers there (0 = the first line)
 * PS3_TEST_WARP=<x>,<y>,<z>[,<degrees>]       the game's centimetres. He falls from there, which costs this hero nothing. A mission goes first
 * PS3_TEST_MISSION_S=8       so long the world has to stand first (with PS3_TEST_STEP in seconds of the world)
 * PS3_TEST_MISSION_FLAGS=0x02     how the game changes over. 0x02: as when a player starts a mission of the story at its sign. 0x23: the
 *                            world is loaded anew as well, as at the end of the first mission. 0x10 is never passed on: it lets the
 *                            script that asked wait for the end of the change, and here no script asks. The game then puts "no script"
 *                            into its list of those that can go on, and every script behind it there is lost for good: the first
 *                            mission stood still for that, its clock at 0 (in the log: [null-write] ... by guest-fn=0x000E2958)
 * PS3_TEST_TASKS=<file>      the whole story as the game has it in memory, a line for each mission and checkpoint, once the world stands
 * PS3_TEST_STORY=1           only the lines in the log. Every 10 s of play what went on in them: the world's own seconds, how many scripts began,
 *                            how far the hero and the camera went. "STANDS STILL" when one of the three (clock, scripts, anything that
 *                            moves) has been missing for 15 s outside a film, "goes on again" when all are back
 * PS3_TEST_KARMA=-100        what he is, -800 (evil) to 800 (good), for as long as the game runs. Below 0 he also gets the evil player's
 *                            attack on R1, the one that goes on for as long as it is held: none of the test saves has it (rates_tour.ps1)
 * Orders to a running game (PS3_TEST_ORDERS, test_play.cpp): "<number> mission <the same>", "<number> warp <the same>".
 *
 * It is the game's own way (0x0508E0 -> 0x2D7030, the function its scripts call WarpToCheckpoint, and the one behind a sign in the
 * street): the checkpoint is made available, and with it everything that has to be done before it counts as done, everything that comes
 * after it as not. The game then works out anew, from the same list, which powers he has, where the lights are on and whose each part of
 * the city is: a mission of the start takes powers away again, one of the end gives them. What was bought for a power, experience and
 * karma stay those of the save.
 */
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "ps3emu/ps3_edition.h"
#include "ppu_recomp.h"
#include "ps3emu/ppu_hooks.h"
#include "player_options.h"
#include "streets.h"

extern "C" void ps3_indirect_call_to(ppu_context* ctx, uint32_t target);
extern "C" volatile int g_ps3_script_own_clock;          /* cellPad.c: the test's clock of the world is in use, and its microseconds */
extern "C" volatile long long g_ps3_script_world_us;
extern "C" int inf2_movie_playing(void);                 /* inf2_movie_skip.c: a film over the whole screen is open */

namespace {

const uint32_t kStep = EA(0x0010DBE8);                          /* the save manager's step: once a frame on the main thread, in menus too */
const uint32_t kSaves = EA(0x007D5F80), kBusy = kSaves + 0x8AB0, kPlayTimes = kSaves + 0xFC;
const uint32_t kWorld = EA(0x00909600), kChanges = kWorld + 0x40, kLevelName = kWorld + 0xB69C;      /* kChanges: warps and starts that wait or run */
/* the story: tasks +8 (pointers), how many +0xC (16 bits), the mission that runs +0x64, it is being given up +0x6C */
const uint32_t kStory = EA(0x00915DB0);
/* a task: number +0, kind +4 (3 a mission or an event, 4 a checkpoint), the task it belongs to +6 (16 bits, -1 none), state +8 (0 not yet,
 * 1 can be played, 2 lost, 3 done), its place in the list +0xA, before it +0x14 and after it +0xC (16 bits each, then how many), what
 * hangs on it +0x1C (next +0, kind +4), a mission of the story +0x28 */
enum { MISSION = 3, CHECKPOINT = 4 };
/* the clock: +4 the world's ticks (1440 a second), +0x10 its pace, the product of 16 numbers from +0x34 on (0 a menu or a film, 2 the
 * display, 3 loading, 4 the change of the world, 10 what a script sets, 13 to 15 the hero) */
const uint32_t kClock = EA(0x007BC650), kNewestScript = EA(0x007D1E00), kViewAt = EA(0x00914DBC);  /* the number the next script gets; the camera, its eye +0xA0 */
constexpr uint32_t kCallerWaits = 0x10;
const uint32_t kWarpToCheckpoint = EA(0x000508E0), kHero = EA(0x00126C30), kWhere = EA(0x00355188), kStartPoint = EA(0x0033CCC0), kChangeWorld = EA(0x002C8B70);

struct Task { uint32_t at, number; int kind, parent, state; };
struct Wish { std::string mission, checkpoint, place; bool any() const { return !mission.empty() || !place.empty(); } };

ppu_hook_fn s_before;
std::mutex s_lock;                                              /* over s_wish: orders come from another thread */
Wish s_wish;
std::atomic<bool> s_wished;
double s_after = 8.0;
uint32_t s_flags = 0x02;
std::atomic<bool> s_watch;                                      /* tells in the log whether the game goes on */
std::string s_tasksFile;
bool s_setKarma;
float s_karma;
std::vector<std::string> s_names;

/* seconds: the world's own where every frame counts as exactly as long (PS3_TEST_STEP), so that he goes at the same second of it at
 * every frame rate and on every PC, as the buttons of PAD_SCRIPT do */
double now()
{
    if (g_ps3_script_own_clock) return g_ps3_script_world_us > 0 ? (double)g_ps3_script_world_us / 1e6 : 0.0;
    return (double)std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() / 1e6;
}
float asFloat(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
uint32_t asWord(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }

void readNames()
{
    const char* root = getenv("PS3_VFS_ROOT");
    if (!root) return;
    FILE* f = fopen((std::string(root) + "/PS3_GAME/USRDIR/cache/oid_manifest.txt").c_str(), "rb");
    if (!f) { fprintf(stderr, "[story] the game's list of names was not found: numbers only\n"); return; }
    std::string line;
    char part[65536];
    for (size_t n; (n = fread(part, 1, sizeof part, f)) != 0;)
        for (size_t i = 0; i < n; i++) {
            if (part[i] == '\n') { s_names.push_back(line); line.clear(); }
            else if (part[i] != '\r') line += part[i];
        }
    if (!line.empty()) s_names.push_back(line);
    fclose(f);
}
const char* name(uint32_t number) { return number < s_names.size() ? s_names[number].c_str() : "?"; }
bool sameName(const char* a, const char* b)
{
    const auto low = [](char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; };
    for (; *a && low(*a) == low(*b); a++, b++) {}
    return !*a && !*b;
}
bool isIt(uint32_t number, const std::string& wanted)
{
    char* end;
    const unsigned long n = strtoul(wanted.c_str(), &end, 10);
    return !*end && end != wanted.c_str() ? n == number : sameName(name(number), wanted.c_str());
}

int tasks() { return (int16_t)vm_read16(kStory + 0xC); }
Task task(int i)
{
    const uint32_t at = vm_read32(vm_read32(kStory + 8) + 4 * (uint32_t)i);
    return { at, vm_read32(at), vm_read8(at + 4), (int16_t)vm_read16(at + 6), (int8_t)vm_read8(at + 8) };
}
int findTask(int kind, int parent, const std::string& wanted)
{
    for (int i = 0, n = tasks(); i < n; i++) {
        const Task t = task(i);
        if (t.kind == kind && t.parent == parent && isIt(t.number, wanted)) return i;
    }
    return -1;
}

void writeTasks(const char* path)
{
    FILE* f = fopen(path, "w");
    if (!f) { fprintf(stderr, "[story] PS3_TEST_TASKS: %s cannot be written\n", path); return; }
    const auto list = [f](uint32_t at) {                        /* places in the list, 16 bits each */
        const uint32_t p = vm_read32(at), n = vm_read32(at + 4);
        fputc('\t', f);
        for (uint32_t i = 0; i < n && i < 1000; i++) fprintf(f, "%s%d", i ? "," : "", (int16_t)vm_read16(p + 2 * i));
    };
    fprintf(f, "place\tkind\tnumber\tname\tbelongs to\tstate\tof the story\tflags\tbefore it\tafter it\thangs on it (kind: words)\n");
    for (int i = 0, n = tasks(); i < n; i++) {
        const Task t = task(i);
        fprintf(f, "%d\t%d\t%u\t%s\t%d\t%d\t%d\t%04X", i, t.kind, t.number, name(t.number), t.parent, t.state, vm_read8(t.at + 0x28), vm_read16(t.at + 0x24));
        list(t.at + 0x14);
        list(t.at + 0xC);
        fputc('\t', f);
        int count = 0;
        for (uint32_t p = vm_read32(t.at + 0x1C); p && count < 64; p = vm_read32(p), count++)
            fprintf(f, "%s%d: %08X %08X", count ? "; " : "", vm_read8(p + 4), vm_read32(p + 8), vm_read32(p + 0xC));
        fputc('\n', f);
    }
    fclose(f);
    fprintf(stderr, "[story] %d tasks written to %s\n", tasks(), path);
}

bool loaded()
{
    if (!vm_read32(kStory)) return false;
    for (uint32_t i = 0; i < 3; i++) { const uint32_t t = vm_read32(kPlayTimes + 4 * i); if (t && t < 0x7F800000u) return true; }
    return false;
}

/* The game's functions are called between two of its own steps, with all registers put back afterwards. */
struct Call {
    ppu_context* c;
    const ppu_context keep;
    explicit Call(ppu_context* context) : c(context), keep(*context) {}
    ~Call() { *c = keep; }
    /* numbers with their sign, addresses (uint32_t) without */
    uint32_t operator()(uint32_t function, int64_t a = 0, int64_t b = 0, int64_t d = 0, int64_t e = 0, int64_t f = 0, int64_t g = 0)
    {
        const int64_t v[6] = { a, b, d, e, f, g };
        for (int i = 0; i < 6; i++) c->gpr[3 + i] = (uint64_t)v[i];
        c->gpr[2] = GAME_TOC;
        ps3_indirect_call_to(c, function);
        return (uint32_t)c->gpr[3];
    }
};

bool heroPlace(ppu_context* c, float at[3])
{
    Call call(c);
    const uint32_t hero = call(kHero);
    if (!hero) return false;
    call(kWhere, hero);                                         /* -> the vector register v2, its bytes as they lie in the game's memory */
    uint32_t word[4];
    memcpy(word, &c->vr[2], sizeof word);
    for (int i = 0; i < 3; i++) at[i] = asFloat(__builtin_bswap32(word[i]));
    return true;
}
/* where he stands, for the log */
std::string heroAt(ppu_context* c)
{
    char text[96] = "the hero is not there";
    float at[3];
    if (heroPlace(c, at)) snprintf(text, sizeof text, "the hero at %.0f, %.0f, %.0f", at[0], at[1], at[2]);
    return text;
}

/* ---- does the game go on? ---- */
struct Way {                                                    /* how far something went, in metres; a jump to another place is none */
    float was[3], metres; bool known;
    bool to(const float at[3])
    {
        const float x = at[0] - was[0], y = at[1] - was[1], z = at[2] - was[2], d = sqrtf(x * x + y * y + z * z);
        const bool went = known && d > 0.5f;                    /* half a centimetre in a frame: breathing and rounding are less */
        if (went && d < 1000.0f) metres += d / 100.0f;
        if (went || !known) memcpy(was, at, sizeof was);
        known = true;
        return went;
    }
};

double realNow() { return (double)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() / 1e3; }

/* Once a frame while the world stands and nothing changes over; `begins`: the first time after that */
void watch(ppu_context* c, bool begins)
{
    constexpr double kEvery = 10.0, kStill = 15.0;
    enum { CLOCK, SCRIPTS, MOVES, SIGNS };
    static const char* const kMissing[SIGNS] = { "the world's clock", "scripts that begin", "anything that moves" };
    static double s_began, s_line, s_seen[SIGNS];
    static uint32_t s_ticks, s_scripts, s_lineTicks, s_lineScripts;
    static Way s_hero, s_eye;
    static bool s_still;
    const double t = realNow();
    const uint32_t ticks = vm_read32(kClock + 4), scripts = vm_read32(kNewestScript);
    if (begins || !s_began) {
        if (s_still) fprintf(stderr, "[story] goes on again, %.0f s after the world stood: to another place\n", t - s_began);
        s_began = s_line = t;
        for (double& seen : s_seen) seen = t;
        s_ticks = s_lineTicks = ticks; s_scripts = s_lineScripts = scripts;
        s_hero = Way(); s_eye = Way();
        s_still = false;
    }
    float at[3];
    bool moved = heroPlace(c, at) && s_hero.to(at);
    if (const uint32_t view = vm_read32(kViewAt)) {
        for (uint32_t i = 0; i < 3; i++) at[i] = asFloat(vm_read32(view + 0xA0 + 4 * i));
        moved |= s_eye.to(at);
    }
    const bool film = inf2_movie_playing() != 0;
    if (film || ticks != s_ticks) s_seen[CLOCK] = t;
    if (film || scripts != s_scripts) s_seen[SCRIPTS] = t;
    if (film || moved) s_seen[MOVES] = t;
    s_ticks = ticks; s_scripts = scripts;

    double first = t;
    std::string missing;
    for (int i = 0; i < SIGNS; i++)
        if (t - s_seen[i] > (s_still ? 5.0 : kStill)) { first = fmin(first, s_seen[i]); missing += (missing.empty() ? "" : ", ") + std::string(kMissing[i]); }
    if (!missing.empty() && !s_still) {
        std::string held;                                       /* who holds the clock */
        for (uint32_t i = 0; i < 16; i++) if (vm_read32(kClock + 0x34 + 4 * i) != asWord(1.0f)) {
            char one[32]; snprintf(one, sizeof one, " %u:%.2f", i, asFloat(vm_read32(kClock + 0x34 + 4 * i))); held += one;
        }
        fprintf(stderr, "[story] STANDS STILL since %.0f s after the world stood: without %s; pace %.2f, not 1 in it:%s\n",
                first - s_began, missing.c_str(), asFloat(vm_read32(kClock + 0x10)), held.empty() ? " nothing" : held.c_str());
        s_still = true;
    } else if (missing.empty() && s_still) { fprintf(stderr, "[story] goes on again, %.0f s after the world stood\n", t - s_began); s_still = false; }

    if (t - s_line < kEvery) return;
    fprintf(stderr, "[story] at %.0f s, the last %.0f: world %.1f s, scripts begun %u, hero %.1f m, camera %.1f m%s\n", t - s_began, t - s_line,
            (double)(ticks - s_lineTicks) / 1440.0, scripts - s_lineScripts, s_hero.metres, s_eye.metres, film ? ", a film" : "");
    s_line = t; s_lineTicks = ticks; s_lineScripts = scripts;
    s_hero.metres = s_eye.metres = 0.0f;
}

enum Answer { TAKEN, LATER, NEVER };

Answer toMission(ppu_context* c, const Wish& w)
{
    const int m = findTask(MISSION, -1, w.mission);
    const int k = m < 0 || w.checkpoint.empty() ? -1 : findTask(CHECKPOINT, m, w.checkpoint);
    if (m < 0 || (k < 0 && !w.checkpoint.empty())) {
        fprintf(stderr, "[story] NOT FOUND: %s '%s'\n", m < 0 ? "mission" : "checkpoint", m < 0 ? w.mission.c_str() : w.checkpoint.c_str());
        return NEVER;
    }
    const Task t = task(m);
    const int64_t checkpoint = k < 0 ? -1 : (int64_t)task(k).number;                 /* -1: the game takes the first */
    uint32_t taken;
    { Call call(c); taken = call(kWarpToCheckpoint, 0, t.number, checkpoint, s_flags, 1, -1) & 0xFF; }
    if (!taken) return LATER;
    fprintf(stderr, "[story] on the way to mission %u %s, checkpoint %s, its state was %d\n", t.number, name(t.number), k < 0 ? "the first" : name((uint32_t)checkpoint), t.state);
    return TAKEN;
}

Answer toPlace(ppu_context* c, const std::string& where)
{
    float x, y, z, degrees = 0.0f;
    if (sscanf(where.c_str(), "%f,%f,%f,%f", &x, &y, &z, &degrees) < 3) { fprintf(stderr, "[story] NOT FOUND: place '%s', x,y,z is wanted\n", where.c_str()); return NEVER; }
    uint32_t taken;
    {
        Call call(c);
        /* a start point (276 bytes: two matrices, then names and numbers) and how to change over (32 bytes), on the game's stack */
        const uint32_t frame = ((uint32_t)c->gpr[1] - 0x400) & ~15u, start = frame + 0x100, how = frame + 0x300;
        vm_write64(frame, c->gpr[1]);
        c->gpr[1] = frame;
        call(kStartPoint, start);
        const float turn = degrees * 0.01745329252f, s = sinf(turn), o = cosf(turn);
        const float matrix[16] = { o, s, 0, 0, -s, o, 0, 0, 0, 0, 1, 0, x, y, z, 1 };
        for (uint32_t i = 0; i < 32; i++) vm_write32(start + 4 * i, asWord(matrix[i & 15]));
        vm_write32(start + 0x94, vm_read32(kLevelName));         /* the world that is there. It keeps the name alive: no count is needed */
        const uint32_t words[8] = { 0, 0, 0, 0x21, 0, 0, 0xFFFFFFFFu, 0xFFFFFFFFu };       /* as when a mission is given up and he is put back to its sign */
        for (uint32_t i = 0; i < 8; i++) vm_write32(how + 4 * i, words[i]);
        taken = call(kChangeWorld, kWorld, start, how) & 0xFF;
    }
    if (!taken) return LATER;
    fprintf(stderr, "[story] on the way to %.0f, %.0f, %.0f\n", x, y, z);
    return TAKEN;
}

/* which mission runs: the log hears of it when it changes */
void tellMission(ppu_context* c)
{
    static uint32_t s_mission, s_checkpoint;
    const uint32_t runs = vm_read32(kStory + 0x64);
    const uint32_t about = runs ? vm_read32(runs + 0x14) : 0;
    const uint32_t mission = about ? vm_read32(about + 0xC) : 0, checkpoint = about ? vm_read32(runs + 0x70) : 0;
    if (mission == s_mission && checkpoint == s_checkpoint) return;
    if (mission != s_mission && s_mission) {
        int at = -1;
        for (int i = 0, n = tasks(); i < n && at < 0; i++) { const Task t = task(i); if (t.kind == MISSION && t.number == s_mission) at = t.state; }
        fprintf(stderr, "[story] mission %u %s ends, the story has it as %s\n", s_mission, name(s_mission), at == 3 ? "done" : at == 2 ? "lost" : at == 1 ? "open" : "not yet open");
    }
    if (mission && mission != s_mission) fprintf(stderr, "[story] mission %u %s begins, checkpoint %u %s, %s\n", mission, name(mission), checkpoint, name(checkpoint), heroAt(c).c_str());
    else if (mission && checkpoint != s_checkpoint) fprintf(stderr, "[story] mission %u %s: checkpoint %u %s, %s\n", mission, name(mission), checkpoint, name(checkpoint), heroAt(c).c_str());
    s_mission = mission; s_checkpoint = checkpoint;
}

/* In the state that a save holds: karma +0x18, what he has of each attack from +0x24 on (1: he has it, 2: its first level). R1 is
 * attack 6 for an evil player, 8 for a good one, 7 for both before that (0x131FE0) */
void karma()
{
    if (vm_read32(kSaves + 0x18) == asWord(s_karma)) return;
    static int s_told;
    if (s_told++ < 5) fprintf(stderr, "[story] karma was %.0f, is %.0f%s\n", asFloat(vm_read32(kSaves + 0x18)), s_karma, s_karma < 0.0f ? ", with the attack that is held" : "");
    vm_write32(kSaves + 0x18, asWord(s_karma));
    if (s_karma < 0.0f) vm_write32(kSaves + 0x24 + 4 * 6, vm_read32(kSaves + 0x24 + 4 * 6) | 3);
}

void step(ppu_context* c, ppu_hook_body body)
{
    static double s_stands, s_first, s_next, s_went;            /* since when the world stands; the first and the next try; when the last one was taken */
    if (s_before) s_before(c, body); else ppu_hook_call(c, body);
    const double t = now();
    if (!loaded()) { s_stands = 0; return; }
    if (s_setKarma) karma();
    tellMission(c);
    if (vm_read32(kChanges) || vm_read8(kBusy)) {
        static double s_since;                                  /* a change that never ends is a standstill, too */
        static bool s_told;
        if (s_stands || !s_since) { s_since = realNow(); s_told = false; }
        if (!s_told && realNow() - s_since > 60.0) { s_told = true; fprintf(stderr, "[story] STANDS STILL since 0 s after the world stood: the change to another place has not ended for 60 s\n"); }
        s_stands = 0;
        return;
    }
    if (s_watch.load(std::memory_order_relaxed)) watch(c, !s_stands);
    if (!s_stands || t < s_stands) {                            /* (the world's own clock begins again with a new world) */
        s_stands = t;
        if (s_went) { fprintf(stderr, "[story] there after %.1f s, %s\n", t - s_went, heroAt(c).c_str()); s_went = 0; }
    }
    if (t - s_stands < s_after) return;
    if (!s_tasksFile.empty()) { writeTasks(s_tasksFile.c_str()); s_tasksFile.clear(); }
    if (!s_wished.load(std::memory_order_acquire) || t < s_next) return;
    if (vm_read8(kStory + 0x6C)) return;
    Wish w;
    { std::lock_guard<std::mutex> hold(s_lock); w = s_wish; }
    if (!s_first) s_first = t;
    const Answer a = !w.mission.empty() ? toMission(c, w) : toPlace(c, w.place);
    if (a == LATER && t - s_first < 30.0) { s_next = t + 1.0; return; }
    if (a == LATER) fprintf(stderr, "[story] REFUSED for 30 s: %s\n", w.mission.empty() ? w.place.c_str() : w.mission.c_str());
    if (a == TAKEN) s_went = t;
    s_first = s_next = 0;
    std::lock_guard<std::mutex> hold(s_lock);
    if (a == TAKEN && !w.mission.empty() && !w.place.empty()) s_wish.mission.clear();       /* the place comes after the mission */
    else { s_wish = Wish(); s_wished.store(false, std::memory_order_release); }
}

}   /* namespace */

void test_story_ask(const char* mission, const char* place)
{
    std::lock_guard<std::mutex> hold(s_lock);
    s_wish = Wish();
    if (mission && *mission) {
        const char* colon = strchr(mission, ':');
        s_wish.mission.assign(mission, colon ? (size_t)(colon - mission) : strlen(mission));
        if (colon) s_wish.checkpoint = colon + 1;
    }
    if (place) s_wish.place = place;
    if (s_wish.any()) s_watch.store(true, std::memory_order_relaxed);
    s_wished.store(s_wish.any(), std::memory_order_release);
}

/* also asked for by orders to a running game: then only the hook is wanted */
void test_story_init(bool orders)
{
    const auto text = [](const char* v) { const char* e = getenv(v); return e && *e ? e : nullptr; };
    const char* mission = text("PS3_TEST_MISSION"); const char* place = text("PS3_TEST_WARP"); const char* file = text("PS3_TEST_TASKS");
    const char* what = text("PS3_TEST_KARMA");
    if (!mission && !place && !file && !what && !text("PS3_TEST_STORY") && !orders) return;
    if (!ppu_hook_exists(kStep)) { fprintf(stderr, "[story] no hook slot at %08X, this game module was built from an older hooks.txt: not used\n", kStep); return; }
    if (const char* e = text("PS3_TEST_MISSION_S")) s_after = atof(e);
    if (const char* e = text("PS3_TEST_MISSION_FLAGS")) s_flags = (uint32_t)strtoul(e, nullptr, 0) & ~kCallerWaits;
    if (file) s_tasksFile = file;
    if (what) { s_setKarma = true; s_karma = fminf(fmaxf((float)atof(what), -800.0f), 800.0f); }
    if (text("PS3_TEST_STORY")) s_watch.store(true, std::memory_order_relaxed);
    readNames();
    test_story_ask(mission, place);
    s_before = ppu_hook_get(kStep);
    ppu_hook_set(kStep, step);
    fprintf(stderr, "[story] NOT FOR PLAY: mission %s, place %s, %.0f s after the world stands, %u names\n", mission ? mission : "-", place ? place : "-", s_after, (unsigned)s_names.size());
}
