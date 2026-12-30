/*
 * The Cheats page of the F2 menu (ps3_cheats.h) for this game. Everything is off at the start.
 *
 * What a cheat costs while it is off: nothing. A cheat that changes one of the game's functions puts its code into the hook slot of
 * that function when it is switched on, around the PC version that was there, and gives the slot back when it is switched off (Around).
 * A cheat that has to do something once a frame has a bit in g_cheats_each_frame; the main thread looks at that one number a frame.
 *
 * The menu calls apply() from its own thread, also before the game's memory is there: it stores the wish and sets hooks, no more.
 * The game's memory is read and written on the game's main thread only.
 *
 *   PS3_CHEATS="god=1,energy=1"   switched on once a game is loaded (tests); in the timed script of the menu: cheat=god=1
 *
 * What the save holds (XP, karma, powers) is changed by three cheats only, all marked for it (PS3_CHEAT_SAVES), through the game's own
 * functions; all others change what is answered or what stands in memory while they are on.
 *
 * With one or more on, the log says every 5 s of play what they did: "[cheats] so far: ...".
 */
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <mutex>

#include "ps3emu/ps3_edition.h"
#include "ppu_recomp.h"
#include "ps3emu/ppu_hooks.h"
#include "ps3emu/ps3_cheats.h"
#include "cheats.h"
#include "player_options.h"

extern "C" void ps3_indirect_call_to(ppu_context* ctx, uint32_t target);

volatile unsigned g_cheats_each_frame;

namespace {

/* what the save holds, and whether a game is loaded (as in game_options.cpp) */
const uint32_t kState = EA(0x007D5F80), kPlayTimes = kState + 0xFC, kScenario = EA(0x00915DB0);
const uint32_t kWorldChanges = EA(0x00909600) + 0x40;           /* not 0: the world is on its way to another place, or begins again */
const uint32_t kClock = EA(0x007BC650);                         /* +4 the world's ticks, 1440 a second */
constexpr uint32_t TICKS = 1440;
const uint32_t kHero = EA(0x00126C30);                          /* -> the hero, or 0 */
const uint32_t kWhoDidIt = EA(0x000B3238);                      /* r3 a damage record -> the character behind it, or 0 */

float asFloat(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
uint32_t asWord(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
float readFloat(uint32_t at) { return asFloat(vm_read32(at)); }
void writeFloat(uint32_t at, float f) { vm_write32(at, asWord(f)); }
bool address(uint32_t a) { return a >= 0x10000u && a < 0xC0000000u; }

bool loaded()
{
    if (!vm_read32(kScenario)) return false;
    for (uint32_t i = 0; i < 3; i++) { const uint32_t t = vm_read32(kPlayTimes + 4 * i); if (t && t < 0x7F800000u) return true; }
    return false;
}

/* A function of the game's is called between two of its steps; all registers are put back afterwards. */
struct Call {
    ppu_context* c;
    const ppu_context keep;
    explicit Call(ppu_context* context) : c(context), keep(*context) {}
    ~Call() { *c = keep; }
    uint32_t operator()(uint32_t function, int64_t a = 0, int64_t b = 0, int64_t d = 0, int64_t e = 0)
    {
        c->gpr[3] = (uint64_t)a; c->gpr[4] = (uint64_t)b; c->gpr[5] = (uint64_t)d; c->gpr[6] = (uint64_t)e;
        c->gpr[2] = GAME_TOC;
        ps3_indirect_call_to(c, function);
        return (uint32_t)c->gpr[3];
    }
    /* a vector register holds its bytes as they lie in the game's memory */
    void vector(float to[4]) { uint32_t w[4]; memcpy(w, &c->vr[2], sizeof w); for (int i = 0; i < 4; i++) to[i] = asFloat(__builtin_bswap32(w[i])); }
    void giveVector(const float from[4]) { uint32_t w[4]; for (int i = 0; i < 4; i++) w[i] = __builtin_bswap32(asWord(from[i])); memcpy(&c->vr[2], w, sizeof w); }
};
uint32_t heroNow(ppu_context* c)
{
    Call call(c);
    const uint32_t hero = call(kHero);
    return address(hero) ? hero : 0;
}

/* ---- a cheat's code around one of the game's functions ---- */
struct Around {
    uint32_t function;
    ppu_hook_fn mine;
    ppu_hook_fn before;                                         /* the PC version, or whatever else was there */
    bool on;
    void want(bool yes)
    {
        if (yes == on || !ppu_hook_exists(function)) return;
        if (yes) { before = ppu_hook_get(function); ppu_hook_set(function, mine); }
        else ppu_hook_set(function, before);
        on = yes;
    }
    void goOn(ppu_context* c, ppu_hook_body body) const { if (before) before(c, body); else ppu_hook_call(c, body); }
};
std::mutex s_lock;                                              /* over the hooks: menu, script and F7 are threads of their own */

/* bits of g_cheats_each_frame */
enum : unsigned { FIRST = 1, AT_LOAD = 2, REPORT = 4, ENERGY = 8, AIR = 0x10, SIDES = 0x20, ASKED = 0x40, BATTERY = 0x80, POWERS = 0x100, COLOUR = 0x200 };
void eachFrame(unsigned bit, bool on)
{
    if (on) __atomic_fetch_or(&g_cheats_each_frame, bit, __ATOMIC_RELEASE);
    else __atomic_fetch_and(&g_cheats_each_frame, ~bit, __ATOMIC_RELEASE);
}

std::atomic<bool> s_god, s_energy, s_oneHit, s_holdFire;
struct Did { std::atomic<uint32_t> kept, passed, killed, held, filled; } s_did;     /* for the log */
std::atomic<bool> s_runs;                                       /* the game's memory is there to be read, for the menu's thread */
bool inGame() { return s_runs.load(std::memory_order_acquire) && loaded(); }

/* ---- Invincibility and One-hit kills ----
 * 002AED80 (r3 somebody, f1 the health from now on, r5 what did it, or 0) is where all health goes down: +0x750 the most, +0x754 what
 * is left, +0x760 dead below this. The hero's hits come there from 00127CB0 (r3 he, r4 the damage: +0x84 its kind, +0x88 how much,
 * +0x8C 1 = it kills), those of a script from 0039DAF8 before that. The hit is carried out as always (he staggers, the screen reddens),
 * only his health stays. What goes through, so that nothing waits for ever for a death that does not come:
 *   - damage that kills by itself (out of the world, under a train);
 *   - water: there is no other end to it than his death or the shore;
 *   - what a script takes at one blow from somebody with full health, and what it goes on taking for more than 5 s;
 *   - health a script sets without a hit (0039D560, 004E1A88): that way does not come through 00127CB0. */
const uint32_t kHealthSet = EA(0x002AED80), kHeroHurt = EA(0x00127CB0), kScriptHurts = EA(0x0039DAF8);
constexpr uint32_t MOST = 0x750, HEALTH = 0x754, DEAD_BELOW = 0x760, IN_WATER = 0x1000;
constexpr uint32_t KIND = 0x84, AMOUNT = 0x88, KILLS = 0x8C, STEADY = 0x200;

struct GoesOn {                                                 /* hits without a second of peace between them */
    uint32_t began, last;
    bool any;
    bool longerThan(uint32_t now, uint32_t ticks)
    {
        if (!any || now - last > TICKS) began = now;
        any = true; last = now;
        return now - began > ticks;
    }
} s_script;

struct Hit { bool kills, water, script; int32_t amount; float most; };
bool keepsHim(const Hit& h, uint32_t now, GoesOn& script)
{
    if (h.kills || h.water) return false;
    if (!h.script) return true;
    return !script.longerThan(now, 5 * TICKS) && (float)h.amount < h.most;
}

thread_local uint32_t t_hero, t_damage;                         /* 00127CB0 is running for him with this */
thread_local bool t_byScript;
void heroHurt(ppu_context* c, ppu_hook_body body);
void scriptHurts(ppu_context* c, ppu_hook_body body);
void healthSet(ppu_context* c, ppu_hook_body body);
Around s_heroHurt = { kHeroHurt, heroHurt, nullptr, false };
Around s_scriptHurts = { kScriptHurts, scriptHurts, nullptr, false };
Around s_healthSet = { kHealthSet, healthSet, nullptr, false };

void heroHurt(ppu_context* c, ppu_hook_body body)
{
    const uint32_t hero = t_hero, damage = t_damage;
    t_hero = (uint32_t)c->gpr[3]; t_damage = (uint32_t)c->gpr[4];
    s_heroHurt.goOn(c, body);
    t_hero = hero; t_damage = damage;
}
void scriptHurts(ppu_context* c, ppu_hook_body body)
{
    const bool was = t_byScript;
    t_byScript = true;
    s_scriptHurts.goOn(c, body);
    t_byScript = was;
}
void healthSet(ppu_context* c, ppu_hook_body body)
{
    const uint32_t who = (uint32_t)c->gpr[3], record = (uint32_t)c->gpr[5];
    const float now = readFloat(who + HEALTH);
    if (c->fpr[1] < (double)now) {
        if (t_damage && who == t_hero) {
            if (s_god.load(std::memory_order_relaxed)) {
                const Hit h = { vm_read8(t_damage + KILLS) != 0, vm_read32(t_damage + KIND) == STEADY && vm_read32(who + IN_WATER) != 0, t_byScript,
                                (int32_t)vm_read32(t_damage + AMOUNT), readFloat(who + MOST) };
                if (keepsHim(h, vm_read32(kClock + 4), s_script)) { c->fpr[1] = (double)now; s_did.kept.fetch_add(1, std::memory_order_relaxed); }
                else s_did.passed.fetch_add(1, std::memory_order_relaxed);
            }
        } else if (record && s_oneHit.load(std::memory_order_relaxed)) {
            uint32_t hero, by;
            { Call call(c); hero = call(kHero); by = hero && hero != who ? call(kWhoDidIt, record) : 0; }
            const float dead = readFloat(who + DEAD_BELOW);
            if (by && by == hero && now >= dead) {              /* as the game does it with damage that kills (002AF090) */
                if (c->fpr[1] >= (double)dead) c->fpr[1] = (double)(dead - 1.0f);
                s_did.killed.fetch_add(1, std::memory_order_relaxed);
            }
        }
    }
    s_healthSet.goOn(c, body);
}

/* ---- Enemies hold fire ----
 * 001210E8 (r3 a gun): one shot of any gun, whoever holds it; the hero has none. +0x2B0 how many are left of the burst: they are taken off,
 * so that the one who shoots goes on as after a shot, with his pauses and his reloading. */
const uint32_t kGunFires = EA(0x001210E8), ROUNDS = 0x2B0;
void gunFires(ppu_context* c, ppu_hook_body body);
Around s_gunFires = { kGunFires, gunFires, nullptr, false };
void gunFires(ppu_context* c, ppu_hook_body body)
{
    if (!s_holdFire.load(std::memory_order_relaxed)) { s_gunFires.goOn(c, body); return; }
    const uint32_t gun = (uint32_t)c->gpr[3];
    const int32_t left = (int32_t)vm_read32(gun + ROUNDS);
    if (left > 0) vm_write32(gun + ROUNDS, (uint32_t)(left - 1));
    s_did.held.fetch_add(1, std::memory_order_relaxed);
}

/* ---- Infinite energy ----
 * The most and what is left, twice: +0xEB0 / +0xEB4 and +0xED0 / +0xED4. The game fills both this way itself in every frame in which his
 * powers cost nothing. */
void fillEnergy(uint32_t hero)
{
    for (const uint32_t at : { 0xEB0u, 0xED0u }) {
        const uint32_t most = vm_read32(hero + at);
        if (vm_read32(hero + at + 4) == most) continue;
        vm_write32(hero + at + 4, most);
        s_did.filled.fetch_add(1, std::memory_order_relaxed);
    }
}

/* ---- Super jump and Longer glide ----
 * What moves the hero through the air is one of the parts in his three lists (+0x350, each its first +0x80, the next +0x24), told by its
 * table of functions: +0x60 the pull downwards (z at +0x68), +0xD4 0 he takes off, 1 he is in the air, 2 he is caught, -1 neither, +0xD8 since
 * when, +0xDC 2 he glides, +0x114 0x40000 he only fell off something. In each frame the game plans the rest of the way anew from the speed he has
 * and that pull, so both can be changed once: the speed upwards when a jump begins (a height k times as great takes sqrt(k) times the
 * speed), the pull when a glide begins. The game sets the pull of a glide from its own numbers (+0x20C of them) each time one begins.
 * None of its functions is replaced: he is looked at once a frame. */
const uint32_t kFlight = EA(0x00728278), kFlightNumbers = EA(0x00566708), kSpeedOf = EA(0x00355280);     /* r3 a node -> v2 its speed, cm/s */
constexpr uint32_t PARTS = 0x350, FIRST_PART = 0x80, NEXT_PART = 0x24, PULL = 0x68, FLIES = 0xD4, FLIES_SINCE = 0xD8, FALLS = 0xDC, JUMP_KIND = 0x114, SET_SPEED = 0x54;
enum { AIRBORNE = 1, CAUGHT = 2, GLIDES = 2, FELL = 0x40000 };
std::atomic<float> s_jump{ 1.0f }, s_glide{ 1.0f };
float s_pullGiven;                                              /* what a glide got from here, 0 = nothing */

uint32_t flightOf(uint32_t hero)
{
    for (uint32_t i = 0; i < 3; i++) {
        const uint32_t list = vm_read32(hero + PARTS + 4 * i);
        uint32_t part = address(list) ? vm_read32(list + FIRST_PART) : 0;
        for (int n = 0; address(part) && n < 64; n++, part = vm_read32(part + NEXT_PART)) if (vm_read32(part) == kFlight) return part;
    }
    return 0;
}
/* the speed upwards at the moment a jump began, from the one he has `s` seconds later; and what has to be added to it */
float jumpAdds(float up, float pull, float s, float higher)
{
    const float began = up - pull * s;                          /* (the pull is below 0) */
    return up > 0.0f && higher > 1.0f ? (sqrtf(higher) - 1.0f) * began : 0.0f;
}
void air(ppu_context* c, uint32_t hero)
{
    static uint32_t s_flight, s_since, s_state;
    const float higher = s_jump.load(std::memory_order_relaxed), longer = s_glide.load(std::memory_order_relaxed);
    const uint32_t flight = flightOf(hero);
    if (!flight) { s_flight = 0; s_pullGiven = 0; if (higher == 1.0f && longer == 1.0f) eachFrame(AIR, false); return; }
    const uint32_t state = vm_read32(flight + FLIES), since = vm_read32(flight + FLIES_SINCE);
    if (flight != s_flight) { s_flight = flight; s_state = state; s_since = state == AIRBORNE ? since : since - 1; }
    if (state == AIRBORNE && since != s_since && s_state != CAUGHT && vm_read32(flight + JUMP_KIND) != FELL && higher > 1.0f) {
        const float s = (float)(int32_t)(vm_read32(kClock + 4) - since) / (float)TICKS;
        float speed[4];
        Call call(c);
        call(kSpeedOf, hero);
        call.vector(speed);
        const float add = s < 0.2f ? jumpAdds(speed[2], readFloat(flight + PULL), s < 0.0f ? 0.0f : s, higher) : 0.0f;
        const uint32_t set = vm_read32(vm_read32(hero) + SET_SPEED);
        if (add > 0.0f && address(set)) {
            const float was = speed[2];
            speed[2] += add;
            call.giveVector(speed);
            call(vm_read32(set), hero);
            fprintf(stderr, "[cheats] a jump %.1f times as high: upwards %.0f -> %.0f cm/s, %.3f s after it began\n", (double)higher, (double)was, (double)speed[2], (double)s);
        }
    }
    s_since = since; s_state = state;

    const float own = readFloat(kFlightNumbers + 0x20C);
    const float is = readFloat(flight + PULL);
    if (state == AIRBORNE && vm_read32(flight + FALLS) == GLIDES && (is == own || is == s_pullGiven)) {
        const float wanted = longer > 1.0f ? own / longer : own;
        if (is != wanted) {
            writeFloat(flight + PULL, wanted);
            fprintf(stderr, "[cheats] a glide: the pull downwards %.0f -> %.0f cm/s2\n", (double)is, (double)wanted);
        }
        s_pullGiven = wanted;
    } else s_pullGiven = 0;
    if (higher == 1.0f && longer == 1.0f) eachFrame(AIR, false);
}

/* ---- Experience and karma ----
 * Both are part of what the save holds. The game's own functions change them, on its own thread, so that it shows and notes everything
 * as if he had earned it. Karma: +0x18, -800 (evil) to 800 (good); 0010D568 (r3 the state, f1 what it is from now on, r5 why, -1 = without
 * a reason) sets it, also when a checkpoint is gone back to; 0010D5B0 (f1 what is added) is what he does in the streets and in the story. */
const uint32_t kAddXp = EA(0x00161530), kSetKarma = EA(0x0010D568), kAddKarma = EA(0x0010D5B0), KARMA = 0x18, XP = 0x1C;
std::atomic<int> s_xpAsked, s_rankAsked;
enum { BOTH_WAYS, HERO_ONLY, INFAMOUS_ONLY };
std::atomic<int> s_lockSide;
void karmaAdds(ppu_context* c, ppu_hook_body body);
Around s_karmaAdds = { kAddKarma, karmaAdds, nullptr, false };
void karmaAdds(ppu_context* c, ppu_hook_body body)
{
    const int side = s_lockSide.load(std::memory_order_relaxed);
    if ((side == HERO_ONLY && c->fpr[1] < 0.0) || (side == INFAMOUS_ONLY && c->fpr[1] > 0.0)) {
        fprintf(stderr, "[cheats] karma %+.0f not counted\n", c->fpr[1]);
        return;
    }
    s_karmaAdds.goOn(c, body);
}
/* the middle of each rank; the first entry of the menu changes nothing */
struct Rank { const char* name; float karma; };
constexpr Rank kRank[] = { { "Infamous", -650 }, { "Outlaw", -350 }, { "Thug", -100 }, { "Neutral", 0 }, { "Guardian", 100 }, { "Champion", 350 }, { "Hero", 650 } };
const char* rankName(float k) { return k < -500 ? "Infamous" : k < -200 ? "Outlaw" : k < 0 ? "Thug" : k == 0 ? "Neutral" : k <= 200 ? "Guardian" : k <= 500 ? "Champion" : "Hero"; }

/* Powers of both sides: this byte of the program is 1 and makes 00125348 answer "he does not have it" for what belongs to the other side or
 * to a higher rank. 0 lets him use all he owns. Only the answer changes, not what he owns or what is saved. */
const uint32_t kSideCounts = EA(0x00786C94);
std::atomic<bool> s_bothSides;
bool s_sideWas;
void sides()
{
    const bool on = s_bothSides.load(std::memory_order_relaxed);
    if (on && vm_read8(kSideCounts) == 1) { vm_write8(kSideCounts, 0); s_sideWas = true; }
    if (on) return;
    if (s_sideWas) { vm_write8(kSideCounts, 1); s_sideWas = false; }
    eachFrame(SIDES, false);
}

/* ---- Unlock all powers ----
 * +0x24 of what the save holds: a number for each of 20 powers, bit 0 he has it, the others what was bought for it; the game counts ten bits
 * of each. These are the bits that saves of a finished story have between them. 0010D898 (r3 the state, r4 which power, r5 bits, r6 the
 * hero) gives those that are missing and tells the rest of the game, once for each: one power a frame. */
const uint32_t kGivePower = EA(0x0010D898), POWER_BITS = 0x24;
constexpr uint32_t POWERS_ALL = 20;
constexpr uint16_t kAllBits[POWERS_ALL] = { 0x7F, 0x2FF, 0x3FF, 0x2FF, 0xB, 0xB, 0xF, 0x7, 0x7B, 0x1, 0x1, 0xB, 0xF, 0x1, 0xF, 0x1, 0xF, 0x3, 0xF, 0xF };
std::atomic<uint32_t> s_nextPower{ POWERS_ALL };
int bitsHeld(int* of)
{
    int held = 0, all = 0;
    for (uint32_t i = 0; i < POWERS_ALL; i++) { held += __builtin_popcount(vm_read32(kState + POWER_BITS + 4 * i) & kAllBits[i]); all += __builtin_popcount(kAllBits[i]); }
    if (of) *of = all;
    return held;
}
void givePowers(ppu_context* c, uint32_t hero)
{
    uint32_t i = s_nextPower.load(), missing = 0;
    for (; i < POWERS_ALL && !(missing = kAllBits[i] & ~vm_read32(kState + POWER_BITS + 4 * i)); i++) {}
    if (missing) { Call call(c); call(kGivePower, kState, i, missing, hero); i++; }
    s_nextPower = i;
    if (i < POWERS_ALL) return;
    int all;
    const int held = bitsHeld(&all);
    fprintf(stderr, "[cheats] powers and upgrades: %d of %d\n", held, all);
    eachFrame(POWERS, false);
}

/* ---- Max battery ----
 * +0xED0 of the hero is the most energy, +0xED8 the part of it that the blast shards gave: 00125A30 works it out from their number when he picks
 * one up and when he comes into the world: 15 for each of 12 steps, 60 from the story, and what always is (+0xEDC). It is not saved. Here he
 * gets the whole of it; switched off, that function works it out again. */
const uint32_t kWorksOutBattery = EA(0x00125A30), BATTERY_AT = 0xECC;
constexpr float SHARDS_GIVE = 12 * 15.0f + 60.0f;
std::atomic<bool> s_maxBattery;
void battery(ppu_context* c, uint32_t hero)
{
    const uint32_t at = hero + BATTERY_AT;                      /* what he can have, the most, what he has, what was added, what always is */
    if (s_maxBattery.load(std::memory_order_relaxed)) {
        const float more = readFloat(at + 16) + SHARDS_GIVE - readFloat(at + 12);
        if (!(more > 0.5f)) return;
        for (const uint32_t k : { 0u, 4u, 8u, 12u }) writeFloat(at + k, readFloat(at + k) + more);
        if (readFloat(at + 8) > readFloat(at + 4)) writeFloat(at + 8, readFloat(at + 4));      /* (the game had just taken it back: what he has stayed) */
        fprintf(stderr, "[cheats] the battery: %.0f more, %.0f in all\n", (double)more, (double)readFloat(at + 4));
        return;
    }
    eachFrame(BATTERY, false);                                  /* first: the menu may switch it on again at this very moment */
    if (s_maxBattery.load()) { eachFrame(BATTERY, true); return; }
    { Call call(c); call(kWorksOutBattery, hero); }
    if (readFloat(at + 8) > readFloat(at + 4)) writeFloat(at + 8, readFloat(at + 4));
    fprintf(stderr, "[cheats] the battery is his own again: %.0f in all\n", (double)readFloat(at + 4));
}

/* ---- Pace of the others ----
 * 00024A10 (r3 a step of an animation: +0 the animation, whose +0x614 is the one it moves) moves everything that plays on somebody on by the
 * length of the frame, +8 of the clock. For everybody but the hero that is another length while the function runs. Walks, blows and shots
 * hang on their animations; how they choose what to do goes by the world's time as before. Not in a scene of the story, whose camera is not
 * one of the player's two (as in frame_time.cpp). */
const uint32_t kAnimationGoesOn = EA(0x00024A10), WHOM = 0x614, kView = EA(0x00914DBC), VIEW_CAMERA = 0x308;
const uint32_t kFreeCamera = EA(0x00723F68), kAimCamera = EA(0x007248E8);
constexpr uint32_t FIRST_PERSON = 7, LAST_PERSON = 12, THE_HERO = 10;              /* the classes of those who walk */
std::atomic<float> s_pace{ 1.0f };
std::atomic<uint32_t> s_paced;
void animationGoesOn(ppu_context* c, ppu_hook_body body);
Around s_animation = { kAnimationGoesOn, animationGoesOn, nullptr, false };
uint32_t classOf(ppu_context* c, uint32_t who)
{
    static thread_local struct { uint32_t methods, number; } t_known[64];              /* (the method gives back a constant of its table) */
    const uint32_t methods = vm_read32(who);
    auto& k = t_known[(methods >> 3 ^ methods >> 9) & 63];
    if (k.methods != methods) {
        Call call(c);
        const uint32_t about = call(vm_read32(vm_read32(methods + 8)), who);
        k = { methods, vm_read32(about + 4) };
    }
    return k.number;
}
bool sceneRuns()
{
    const uint32_t view = vm_read32(kView), camera = address(view) ? vm_read32(view + VIEW_CAMERA) : 0;
    if (!address(camera)) return false;
    const uint32_t methods = vm_read32(camera);
    return methods != 0 && methods != kFreeCamera && methods != kAimCamera;
}
void animationGoesOn(ppu_context* c, ppu_hook_body body)
{
    const float pace = s_pace.load(std::memory_order_relaxed);
    const uint32_t animation = vm_read32((uint32_t)c->gpr[3]), who = address(animation) ? vm_read32(animation + WHOM) : 0;
    const uint32_t is = pace != 1.0f && address(who) ? classOf(c, who) : 0;
    if (is < FIRST_PERSON || is > LAST_PERSON || is == THE_HERO || sceneRuns()) { s_animation.goOn(c, body); return; }
    const uint32_t seconds = vm_read32(kClock + 8);
    vm_write32(kClock + 8, asWord(asFloat(seconds) * pace));
    s_animation.goOn(c, body);
    vm_write32(kClock + 8, seconds);
    s_paced.fetch_add(1, std::memory_order_relaxed);
}

/* ---- Lightning colour ----
 * The game's lightning exists twice, blue and red: 00219C78 (r3 an effect, r4 whose: 0 the hero's, -1 his if the effect does not say otherwise)
 * -> may this part of an effect begin? +0x118 of its form says for which side it is (-1 both, 0 evil, else good); and a table by rank says how what
 * flies off is coloured (three evil ranks, then four). Both are answered for the side that was chosen; karma itself stays what it is. */
const uint32_t kPartBegins = EA(0x00219C78), FORM = 0x14, FOR_SIDE = 0x118, SAYS_OTHERWISE = 0x64, kSparksByRank = EA(0x007879C9);
enum { AS_KARMA, BLUE, RED };
std::atomic<int> s_colour;
void partBegins(ppu_context* c, ppu_hook_body body);
Around s_partBegins = { kPartBegins, partBegins, nullptr, false };
void partBegins(ppu_context* c, ppu_hook_body body)
{
    const uint32_t effect = (uint32_t)c->gpr[3];
    const int32_t whose = (int32_t)c->gpr[4], side = (int32_t)vm_read32(vm_read32(effect + FORM) + FOR_SIDE);
    const int colour = s_colour.load(std::memory_order_relaxed);
    if (colour == AS_KARMA || side == -1 || !(whose == 0 || (whose == -1 && !vm_read8(effect + SAYS_OTHERWISE))) || !heroNow(c)) { s_partBegins.goOn(c, body); return; }
    c->gpr[3] = (uint64_t)((side == 0) == (colour == RED));
}
void sparks()
{
    static uint8_t s_was[28];
    static bool s_changed;
    eachFrame(COLOUR, false);                                   /* (nothing else writes there: once is enough. First, as with the battery) */
    const int colour = s_colour.load();
    if (colour != AS_KARMA || s_changed) {
        if (!s_changed) for (uint32_t i = 0; i < 28; i++) s_was[i] = vm_read8(kSparksByRank + i);
        for (uint32_t i = 0; i < 28; i++) vm_write8(kSparksByRank + i, s_was[colour == RED ? i & 3 : colour == BLUE ? 24 + (i & 3) : i]);
        s_changed = colour != AS_KARMA;
    }
}

/* ---- A saved spot ----
 * Where the hero stands and which way he looks (the first row of his matrix, +0xB0) is kept until the game is closed; it is in no save. He
 * comes back upright, also when he hung on a wall. Going back is the game's own change of place, as when a mission is given up and he is put back to its sign: a start point (276 bytes: the matrix twice, then names and
 * numbers, +0x94 the world) and how to change over (32 bytes). The world loads around him. Not while a mission runs, for its scripts wait
 * for him where they left him, and not in a scene or while he is dead. */
const uint32_t kWorld = EA(0x00909600), kLevelName = kWorld + 0xB69C, kStartPoint = EA(0x0033CCC0), kChangeWorld = EA(0x002C8B70);
const uint32_t kMissionRuns = kScenario + 0x64, kMissionEnds = kScenario + 0x6C, kSaveBusy = kState + 0x8AB0, MATRIX = 0xB0, kPlaceOf = EA(0x00355188);     /* r3 a node -> v2 */
enum { SPOT_NONE, SPOT_SAVE, SPOT_GO };
std::atomic<int> s_spotAsked;
struct Spot { uint32_t level; float place[4], turn; bool any; } s_spot;   /* the main thread's */
void spot(ppu_context* c)
{
    const int what = s_spotAsked.exchange(SPOT_NONE);
    if (what == SPOT_NONE) return;
    const uint32_t hero = heroNow(c);
    const char* said = nullptr;
    if (!hero || sceneRuns() || !(readFloat(hero + HEALTH) >= readFloat(hero + DEAD_BELOW))) said = "Not now.";
    else if (what == SPOT_SAVE) {
        s_spot.level = vm_read32(kLevelName);
        { Call call(c); call(kPlaceOf, hero); call.vector(s_spot.place); }
        s_spot.turn = atan2f(readFloat(hero + MATRIX + 4), readFloat(hero + MATRIX));
        s_spot.any = true;
        said = "Spot saved. F7 goes back to it.";
        fprintf(stderr, "[cheats] spot saved: %.0f, %.0f, %.0f\n", (double)s_spot.place[0], (double)s_spot.place[1], (double)s_spot.place[2]);
    }
    else if (!s_spot.any) said = "No spot is saved yet (F2, Cheats, Save this spot).";
    else if (vm_read32(kMissionRuns) || vm_read8(kMissionEnds)) said = "Not during a mission.";
    else if (s_spot.level != vm_read32(kLevelName)) said = "The saved spot is in another part of the game.";
    else if (vm_read8(kSaveBusy)) said = "The game is saving. Try again.";
    else {
        Call call(c);
        const uint32_t frame = ((uint32_t)c->gpr[1] - 0x400) & ~15u, start = frame + 0x100, how = frame + 0x300;      /* on the game's stack */
        vm_write64(frame, c->gpr[1]);
        c->gpr[1] = frame;
        call(kStartPoint, start);
        const float si = sinf(s_spot.turn), co = cosf(s_spot.turn);
        const float matrix[16] = { co, si, 0, 0, -si, co, 0, 0, 0, 0, 1, 0, s_spot.place[0], s_spot.place[1], s_spot.place[2], 1 };
        for (uint32_t i = 0; i < 32; i++) writeFloat(start + 4 * i, matrix[i & 15]);
        vm_write32(start + 0x94, s_spot.level);                 /* the world that is there: it keeps the name alive */
        const uint32_t words[8] = { 0, 0, 0, 0x21, 0, 0, 0xFFFFFFFFu, 0xFFFFFFFFu };
        for (uint32_t i = 0; i < 8; i++) vm_write32(how + 4 * i, words[i]);
        if (!(call(kChangeWorld, kWorld, start, how) & 0xFF)) said = "Not now.";
        else fprintf(stderr, "[cheats] back to the saved spot\n");
    }
    if (said) ps3_cheats_notice(said, 4.0);
    if (said && what == SPOT_GO) fprintf(stderr, "[cheats] not back to the saved spot: %s\n", said);
}

/* what buttons asked for */
void asked(ppu_context* c)
{
    eachFrame(ASKED, false);
    spot(c);
    if (const int xp = s_xpAsked.exchange(0)) {
        const uint32_t was = vm_read32(kState + XP);
        { Call call(c); call(kAddXp, 0, xp); }
        fprintf(stderr, "[cheats] experience %d -> %d\n", (int)was, (int)vm_read32(kState + XP));
    }
    if (const int rank = s_rankAsked.exchange(0)) {
        const float was = readFloat(kState + KARMA);
        { Call call(c); c->fpr[1] = (double)kRank[rank - 1].karma; call(kSetKarma, kState, 0, -1); }
        fprintf(stderr, "[cheats] karma %.0f -> %.0f\n", (double)was, (double)readFloat(kState + KARMA));
    }
}

/* ---- once a frame ---- */
void report()
{
    static uint32_t s_at, s_last;
    const uint32_t now = vm_read32(kClock + 4);
    if (now - s_at < 5 * TICKS) return;
    s_at = now;
    const auto n = [](const std::atomic<uint32_t>& a) { return a.load(std::memory_order_relaxed); };
    const uint32_t sum = n(s_did.kept) + n(s_did.passed) + n(s_did.killed) + n(s_did.held) + n(s_did.filled) + n(s_paced);
    if (sum == s_last) return;
    s_last = sum;
    fprintf(stderr, "[cheats] so far: %u hits without harm (%u went through), energy filled %u times, %u killed by one hit, %u shots not fired, "
                    "%u steps of animations at another pace\n",
            n(s_did.kept), n(s_did.passed), n(s_did.filled), n(s_did.killed), n(s_did.held), n(s_paced));
}

/* ---- the page ---- */
void hooksUpdate()
{
    std::lock_guard<std::mutex> hold(s_lock);
    s_heroHurt.want(s_god);
    s_scriptHurts.want(s_god);
    s_healthSet.want(s_god || s_oneHit);
    s_gunFires.want(s_holdFire);
    s_karmaAdds.want(s_lockSide != BOTH_WAYS);
    s_animation.want(s_pace != 1.0f);
    s_partBegins.want(s_colour != AS_KARMA);
    eachFrame(ENERGY, s_energy);
    eachFrame(REPORT, s_god || s_oneHit || s_holdFire || s_energy || s_pace != 1.0f);
}
int applyGod(ps3_cheat* c)      { s_god = c->value != 0.0; hooksUpdate(); return 1; }
int applyEnergy(ps3_cheat* c)   { s_energy = c->value != 0.0; hooksUpdate(); return 1; }
int applyOneHit(ps3_cheat* c)   { s_oneHit = c->value != 0.0; hooksUpdate(); return 1; }
int applyHoldFire(ps3_cheat* c) { s_holdFire = c->value != 0.0; hooksUpdate(); return 1; }

/* (switched off, the main thread puts back what it changed and then takes the bit away) */
constexpr float kHigher[] = { 1.0f, 1.5f, 2.0f, 3.0f, 4.0f, 5.0f }, kLonger[] = { 1.0f, 1.5f, 2.0f, 3.0f, 4.0f };
const char* const kHigherNames[] = { "Normal", "1.5x", "2x", "3x", "4x", "5x" };
const char* const kLongerNames[] = { "Normal", "1.5x as long", "2x as long", "3x as long", "4x as long" };
int applyJump(ps3_cheat* c)     { s_jump = kHigher[(int)c->value]; eachFrame(AIR, true); return 1; }
int applyGlide(ps3_cheat* c)    { s_glide = kLonger[(int)c->value]; eachFrame(AIR, true); return 1; }
int applySides(ps3_cheat* c)    { s_bothSides = c->value != 0.0; eachFrame(SIDES, true); return 1; }
int applyLock(ps3_cheat* c)     { s_lockSide = (int)c->value; hooksUpdate(); return 1; }

int onlyInGame()
{
    if (inGame()) return 1;
    ps3_cheats_notice("Load a game first.", 4.0);
    return 0;
}
int applyXp(ps3_cheat* c)
{
    if (!onlyInGame()) return 0;
    s_xpAsked.fetch_add((int)c->value);
    eachFrame(ASKED, true);
    return 1;
}
const char* const kRankNames[] = { "As it is", "Infamous", "Outlaw", "Thug", "Neutral", "Guardian", "Champion", "Hero" };
char s_rankHelp[200];
int applyRank(ps3_cheat* c)
{
    if (!onlyInGame()) { c->value = 0; return 0; }
    s_rankAsked = (int)c->value;
    eachFrame(ASKED, true);
    return 1;
}
constexpr float kPaces[] = { 1.0f, 0.0f, 0.25f, 0.5f, 2.0f };
const char* const kPaceNames[] = { "Normal", "Frozen", "Quarter speed", "Half speed", "Double speed" };
int applyPace(ps3_cheat* c)     { s_pace = kPaces[(int)c->value]; hooksUpdate(); return 1; }
int applyBattery(ps3_cheat* c)  { s_maxBattery = c->value != 0.0; eachFrame(BATTERY, true); return 1; }
char s_powersHelp[300];
int applyPowers(ps3_cheat*)
{
    if (!onlyInGame()) return 0;
    s_nextPower = 0;
    eachFrame(POWERS, true);
    return 1;
}
const char* const kColourNames[] = { "By karma", "Blue", "Red" };
int applyColour(ps3_cheat* c)   { s_colour = (int)c->value; hooksUpdate(); eachFrame(COLOUR, true); return 1; }
int applySpot(int what)
{
    if (!onlyInGame()) return 0;
    s_spotAsked = what;
    eachFrame(ASKED, true);
    return 1;
}
int applySpotSave(ps3_cheat*)   { return applySpot(SPOT_SAVE); }
int applySpotGo(ps3_cheat*)     { return applySpot(SPOT_GO); }
const char* const kLockNames[] = { "Off", "Hero (blue) only", "Infamous (red) only" };

ps3_cheat s_cheats[] = {
    { "god", "Invincibility", "Hits do not take Cole's health. Water, falls out of the world and the story can still kill him.",
      "Cole", PS3_CHEAT_TOGGLE, applyGod },
    { "energy", "Infinite energy", "Electricity refills every frame.", "Cole", PS3_CHEAT_TOGGLE, applyEnergy },
    { "onehit", "One-hit kills", "Anyone Cole hurts dies from that hit, people in the street too. Switch it off if a boss fight does not go on.",
      "Enemies", PS3_CHEAT_TOGGLE, applyOneHit },
    { "noattack", "Enemies hold fire", "Guns and turrets do not shoot, your friends' neither. Blows, grenades and the powers of others still come.",
      "Enemies", PS3_CHEAT_TOGGLE, applyHoldFire },
    { "jump", "Super jump", "How high Cole jumps.", "Cole", PS3_CHEAT_CHOICE, applyJump, 0, 0, 0, nullptr, kHigherNames, 6 },
    { "glide", "Longer glide", "Cole sinks more slowly while gliding (hold R1 in the air; needs Static Thrusters).", "Cole",
      PS3_CHEAT_CHOICE, applyGlide, 0, 0, 0, nullptr, kLongerNames, 5 },
    { "xp", "Add XP", "Experience to spend on powers (pause menu, Powers).", "Progress", PS3_CHEAT_ACTION, applyXp, 5000, 500, 50000, "%d XP",
      nullptr, 0, "Add XP", PS3_CHEAT_SAVES },
    { "karmarank", "Karma rank", s_rankHelp, "Karma", PS3_CHEAT_CHOICE, applyRank, 0, 0, 0, nullptr, kRankNames, 8, nullptr,
      PS3_CHEAT_SAVES | PS3_CHEAT_NO_REMEMBER },
    { "karmaside", "Karma lock", "Karma moves only towards the chosen side.", "Karma", PS3_CHEAT_CHOICE, applyLock, 0, 0, 0, nullptr, kLockNames, 3,
      nullptr, PS3_CHEAT_SAVES },
    { "bothkarma", "Karma powers of both sides", "Cole can use every power and upgrade he owns, whatever his karma. The held attack on R1 stays that of "
      "his own side. Nothing is saved: with this off, all is as before.", "Karma", PS3_CHEAT_TOGGLE, applySides },
    { "allpowers", "Unlock all powers", s_powersHelp, "Powers", PS3_CHEAT_ACTION, applyPowers, 0, 0, 0, nullptr, nullptr, 0, "Unlock all",
      PS3_CHEAT_SAVES },
    { "speed", "Enemy speed", "The pace of enemies and other people: their steps, blows and shots, outside the story's scenes. Set it to Normal if the story waits for somebody.",
      "Enemies", PS3_CHEAT_CHOICE, applyPace, 0, 0, 0, nullptr, kPaceNames, 5 },
    { "maxbat", "Max battery", "Cole's battery at its full size, as with all blast shards (not saved by the game).", "Cole", PS3_CHEAT_TOGGLE, applyBattery },
    { "arc_colour", "Lightning colour", "The colour of Cole's lightning, whatever his karma. The marks on the screen keep their colour. "
      "It changes nothing else, and trophies stay as they are.", "Powers", PS3_CHEAT_CHOICE, applyColour, 0, 0, 0, nullptr, kColourNames, 3, nullptr, PS3_CHEAT_NO_CASUAL },
    { "spotsave", "Save this spot", "Keeps where Cole stands, until the game is closed. It is not written into a save.", "Saved spot", PS3_CHEAT_ACTION,
      applySpotSave, 0, 0, 0, nullptr, nullptr, 0, "Save spot", PS3_CHEAT_NO_CASUAL },
    { "spotgo", "Go back to the saved spot", "F7 does it too, with the menu closed. The city loads around him for a moment. Not during a mission.",
      "Saved spot", PS3_CHEAT_ACTION, applySpotGo, 0, 0, 0, nullptr, nullptr, 0, "Go back", PS3_CHEAT_HOTKEY },
};
/* before the page is drawn, on the menu's thread */
void refresh()
{
    ps3_cheat* rank = nullptr;
    for (ps3_cheat& c : s_cheats) if (c.apply == applyRank) rank = &c;
    if (!s_rankAsked) rank->value = 0;                          /* done: the choice stands at "As it is" again */
    if (inGame()) { const float k = readFloat(kState + KARMA); snprintf(s_rankHelp, sizeof s_rankHelp, "Sets karma to the middle of a rank, or as far as the story lets it go yet. Now: %s (%.0f, from -800 to 800).", rankName(k), (double)k); }
    else snprintf(s_rankHelp, sizeof s_rankHelp, "Sets karma to the middle of a rank. Load a game first.");
    int all = 0;
    const int held = inGame() ? bitsHeld(&all) : 0;
    char now[64] = "";
    if (all) snprintf(now, sizeof now, " Now: %d of %d.", held, all);
    snprintf(s_powersHelp, sizeof s_powersHelp, "Every power and every upgrade, good and evil, and the trophies for them. They stay in the save. A mission of the story can take "
             "powers away again that come later in it: press once more.%s", now);
}
ps3_cheat* cheat(const char* id)
{
    for (ps3_cheat& c : s_cheats) if (!strcmp(c.id, id)) return &c;
    return nullptr;
}

}   /* namespace */

void cheats_frame_on(ppu_context* ctx)
{
    const unsigned what = __atomic_load_n(&g_cheats_each_frame, __ATOMIC_ACQUIRE);
    if (what & FIRST) { s_runs.store(true, std::memory_order_release); eachFrame(FIRST, false); }
    if (what & SIDES) sides();
    if (what & COLOUR) sparks();
    if (!loaded() || vm_read32(kWorldChanges)) return;
    if (what & AT_LOAD) { eachFrame(AT_LOAD, false); ps3_cheats_env(); }
    if (what & ASKED) asked(ctx);
    if (const uint32_t hero = what & (ENERGY | AIR | BATTERY | POWERS) ? heroNow(ctx) : 0) {
        if (what & BATTERY) battery(ctx, hero);
        if (what & POWERS) givePowers(ctx, hero);
        if (what & ENERGY) fillEnergy(hero);
        if (what & AIR) air(ctx, hero);
    }
    if (what & REPORT) report();
}

void cheats_init(void)
{
    static const struct { const char* id; uint32_t needs; } kNeeds[] = {
        { "god", kHealthSet }, { "god", kHeroHurt }, { "god", kScriptHurts }, { "onehit", kHealthSet }, { "noattack", kGunFires },
        { "karmaside", kAddKarma }, { "speed", kAnimationGoesOn }, { "arc_colour", kPartBegins } };
    for (const auto& n : kNeeds)
        if (!ppu_hook_exists(n.needs)) cheat(n.id)->unavailable = "Needs a game module built by this version.";
    for (ps3_cheat& c : s_cheats) ps3_cheat_register(&c);
    ps3_cheats_set_refresh(refresh);
    ps3_cheats_set_note("XP, karma and powers changed here are real: the game writes them into your save the next time it saves. "
                        "Copy your saves first, or start another game in a slot of its own, if you want to keep a clean one.");
    eachFrame(FIRST, true);
    const char* wish = getenv("PS3_CHEATS");
    if (wish && *wish) eachFrame(AT_LOAD, true);
}
