/*
 * port/cheats.cpp without the game: its functions are stood in for by small ones that do to a memory of numbers what the real ones do, and
 * the cheats are switched on and off around them. It says nothing about whether the addresses are right: that needs the game.
 *
 *   clang++ -std=c++20 -Iport/tests -Iengine/include port/tests/test_cheats.cpp -o t.exe && t.exe
 */
#include <initializer_list>
#include <map>
#include <vector>
#include "../cheats.cpp"

uint8_t* g_mem;
int g_writes;

namespace {

int s_fail;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); s_fail++; } } while (0)
constexpr uint32_t TABLE = 0x180000, SET = 0x181000, LIST = 0x182000, OTHER = 0x183000, FLIGHT = 0x184000;
constexpr uint32_t STEP = 0x185000, ANIMATION = 0x186000, METHODS = 0x188000, CAMERA = 0x18A000;     /* METHODS + 0x100 x class: a table of functions */
constexpr uint32_t HERO = 0x100000, ENEMY = 0x110000, RECORD = 0x120000, ARGS = 0x130000, GUN = 0x140000, STACK = 0x200000;

std::map<uint32_t, ppu_hook_fn> s_slot;
std::map<uint32_t, ppu_hook_body> s_game;
uint32_t s_by, s_heroIs = HERO;
float s_speed[4];
int s_speedSet, s_given, s_asked;
float s_moved;
int s_places, s_placeTaken = 1;
float s_place;
int s_pcRuns, s_hurtRuns, s_shots;

void run(ppu_context* c, uint32_t function)      /* as a call in the translated code: the slot first */
{
    const ppu_hook_body body = s_game.at(function);
    const ppu_hook_fn hook = s_slot.count(function) ? s_slot[function] : nullptr;
    if (hook) hook(c, body); else body(c);
}
void healthBody(ppu_context* c) { writeFloat((uint32_t)c->gpr[3] + HEALTH, (float)c->fpr[1]); }
void heroHurtBody(ppu_context* c)
{
    s_hurtRuns++;
    const uint32_t who = (uint32_t)c->gpr[3], record = (uint32_t)c->gpr[4];
    c->gpr[5] = record;
    c->fpr[1] = vm_read8(record + KILLS) ? (double)readFloat(who + DEAD_BELOW) - 1.0 : (double)readFloat(who + HEALTH) - (double)vm_read32(record + AMOUNT);
    run(c, kHealthSet);
    c->gpr[3] = 1;
}
void scriptBody(ppu_context* c)
{
    const uint32_t args = (uint32_t)c->gpr[4];
    vm_write32(RECORD + KIND, vm_read32(args)); vm_write32(RECORD + AMOUNT, vm_read32(args + 4)); vm_write8(RECORD + KILLS, vm_read8(args + 8));
    c->gpr[3] = HERO; c->gpr[4] = RECORD;
    run(c, kHeroHurt);
}
void gunBody(ppu_context* c) { s_shots++; vm_write32((uint32_t)c->gpr[3] + ROUNDS, vm_read32((uint32_t)c->gpr[3] + ROUNDS) - 1); }
void pcVersion(ppu_context* c, ppu_hook_body body) { s_pcRuns++; body(c); }      /* what natives/ has in the slot */

void karmaBody(ppu_context* c) { writeFloat((uint32_t)c->gpr[3] + KARMA, readFloat((uint32_t)c->gpr[3] + KARMA) + (float)c->fpr[1]); }
float karma(float by) { ppu_context c = {}; c.gpr[1] = STACK; c.gpr[3] = kState; c.gpr[5] = 41; c.fpr[1] = (double)by; run(&c, kAddKarma); return readFloat(kState + KARMA); }

void animationBody(ppu_context* c) { CHECK(vm_read32((uint32_t)c->gpr[3]) == ANIMATION); s_moved += readFloat(kClock + 8); }
float moves(uint32_t number)                     /* somebody of this class, for a frame */
{
    vm_write32(ENEMY, METHODS + 0x100 * number); vm_write32(ANIMATION + WHOM, ENEMY); vm_write32(STEP, ANIMATION);
    ppu_context c = {}; c.gpr[1] = STACK; c.gpr[3] = STEP;
    s_moved = 0; run(&c, kAnimationGoesOn);
    CHECK(readFloat(kClock + 8) == 0.02f);
    return s_moved;
}

bool s_evil;
void partBody(ppu_context* c)                    /* 00219C78 as it is */
{
    const uint32_t effect = (uint32_t)c->gpr[3];
    const int32_t side = (int32_t)vm_read32(vm_read32(effect + FORM) + FOR_SIDE), whose = (int32_t)c->gpr[4];
    const bool his = whose == 0 || (whose == -1 && !vm_read8(effect + SAYS_OTHERWISE));
    c->gpr[3] = side == -1 ? 1 : (uint64_t)((side != 0) != (his && s_heroIs && s_evil));
}
bool begins(int32_t side, int32_t whose, bool otherwise = false)
{
    vm_write32(OTHER + FORM, STEP); vm_write32(STEP + FOR_SIDE, (uint32_t)side); vm_write8(OTHER + SAYS_OTHERWISE, otherwise);
    ppu_context c = {}; c.gpr[1] = STACK; c.gpr[3] = OTHER; c.gpr[4] = (uint64_t)(int64_t)whose;
    run(&c, kPartBegins);
    return c.gpr[3] != 0;
}

void clear(uint32_t health = 400) { writeFloat(HERO + MOST, 400); writeFloat(HERO + HEALTH, (float)health); vm_write32(HERO + IN_WATER, 0); writeFloat(HERO + DEAD_BELOW, 1); }
float hit(uint32_t kind, uint32_t amount, bool kills = false)
{
    ppu_context c = {};
    vm_write32(RECORD + KIND, kind); vm_write32(RECORD + AMOUNT, amount); vm_write8(RECORD + KILLS, kills);
    c.gpr[1] = STACK; c.gpr[3] = HERO; c.gpr[4] = RECORD;
    run(&c, kHeroHurt);
    CHECK(c.gpr[3] == 1);
    return readFloat(HERO + HEALTH);
}
float script(uint32_t amount, bool kills = false)
{
    ppu_context c = {};
    vm_write32(ARGS, 8); vm_write32(ARGS + 4, amount); vm_write8(ARGS + 8, kills);
    c.gpr[1] = STACK; c.gpr[4] = ARGS;
    run(&c, kScriptHurts);
    return readFloat(HERO + HEALTH);
}
float enemy(float health, float after, uint32_t by, bool record = true)
{
    ppu_context c = {};
    writeFloat(ENEMY + MOST, 100); writeFloat(ENEMY + HEALTH, health); writeFloat(ENEMY + DEAD_BELOW, 1);
    s_by = by;
    c.gpr[1] = STACK; c.gpr[3] = ENEMY; c.gpr[5] = record ? RECORD : 0; c.fpr[1] = (double)after;
    run(&c, kHealthSet);
    CHECK(c.gpr[3] == ENEMY && c.gpr[5] == (record ? RECORD : 0));      /* the original finds its arguments */
    return readFloat(ENEMY + HEALTH);
}
void frame() { ppu_context c = {}; c.gpr[1] = STACK; cheats_frame(&c); }
void passes(uint32_t ticks) { vm_write32(kClock + 4, vm_read32(kClock + 4) + ticks); }
void set(const char* id, double v) { CHECK(ps3_cheat_set(ps3_cheat_find(id), v)); }
std::vector<uint8_t> save() { return std::vector<uint8_t>(g_mem + kState, g_mem + kState + 0x1000); }

}   /* namespace */

extern "C" {
int ppu_hook_exists(uint32_t) { return 1; }
ppu_hook_fn ppu_hook_get(uint32_t a) { return s_slot.count(a) ? s_slot[a] : nullptr; }
int ppu_hook_set(uint32_t a, ppu_hook_fn f) { s_slot[a] = f; return 1; }
void ppu_hook_call(ppu_context* c, ppu_hook_body b) { b(c); }
void ps3_indirect_call_to(ppu_context* c, uint32_t f)
{
    CHECK(c->gpr[2] == GAME_TOC);
    uint64_t r3 = 0;
    if (f == kHero) r3 = s_heroIs;
    else if (f == kWhoDidIt) r3 = s_by;
    else if (f == kSpeedOf) { CHECK((uint32_t)c->gpr[3] == HERO); for (int i = 0; i < 4; i++) c->vr[2].w[i] = __builtin_bswap32(asWord(s_speed[i])); }
    else if (f == 0x351234) { CHECK((uint32_t)c->gpr[3] == HERO); s_speedSet++; for (int i = 0; i < 4; i++) s_speed[i] = asFloat(__builtin_bswap32(c->vr[2].w[i])); }
    else if (f == kWorksOutBattery) { const uint32_t at = HERO + BATTERY_AT; const float own = readFloat(at + 16) + 30, more = own - readFloat(at + 12);
        writeFloat(at, readFloat(at) + more); writeFloat(at + 4, readFloat(at + 4) + more); writeFloat(at + 12, own); if (more > 0) writeFloat(at + 8, readFloat(at + 8) + more); }
    else if (f == kGivePower) { CHECK((uint32_t)c->gpr[3] == kState && (uint32_t)c->gpr[6] == HERO && c->gpr[4] < POWERS_ALL); s_given++;
        const uint32_t at = kState + POWER_BITS + 4 * (uint32_t)c->gpr[4]; CHECK(!(vm_read32(at) & (uint32_t)c->gpr[5])); vm_write32(at, vm_read32(at) | (uint32_t)c->gpr[5]); }
    else if (f == kPlaceOf) { const float at[4] = { s_place, s_place + 1, s_place + 2, 1 }; CHECK((uint32_t)c->gpr[3] == HERO);
        uint32_t w[4]; for (int i = 0; i < 4; i++) w[i] = __builtin_bswap32(asWord(at[i])); memcpy(&c->vr[2], w, sizeof w); }
    else if (f == kStartPoint) for (uint32_t i = 0; i < 276; i += 4) vm_write32((uint32_t)c->gpr[3] + i, 0x77777777);
    else if (f == kChangeWorld) {
        const uint32_t start = (uint32_t)c->gpr[4], how = (uint32_t)c->gpr[5];
        CHECK((uint32_t)c->gpr[3] == kWorld && start + 276 <= how && how + 32 <= STACK && c->gpr[1] < start && vm_read32(start + 0x94) == 0x4321 && vm_read32(how + 12) == 0x21);
        const float want[16] = { 0.6f, 0.8f, 0, 0, -0.8f, 0.6f, 0, 0, 0, 0, 1, 0, 1000, 1001, 1002, 1 };      /* upright, though he leant */
        for (uint32_t i = 0; i < 32; i++) CHECK(fabsf(readFloat(start + 4 * i) - want[i & 15]) < 1e-5f);
        s_places++; r3 = (uint64_t)s_placeTaken; }
    else if (f >= 0x350000 && f < 0x350020) { s_asked++; r3 = METHODS + 0x100 * (f - 0x350000) + 0x80; }
    else if (f == kAddXp) vm_write32(kState + XP, vm_read32(kState + XP) + (uint32_t)c->gpr[4]);
    else if (f == kSetKarma) { CHECK((uint32_t)c->gpr[3] == kState && (int)c->gpr[5] == -1); writeFloat(kState + KARMA, (float)c->fpr[1]); }
    else { printf("FAIL: an unknown function %08X is called\n", f); s_fail++; }
    for (int i = 0; i < 13; i++) if (i != 1) c->gpr[i] = 0xDEAD;          /* what a function may change, it changes */
    c->gpr[3] = r3;
}
}

int main()
{
    g_mem = (uint8_t*)calloc(1, 0x1000000);
    s_game = { { kHealthSet, healthBody }, { kHeroHurt, heroHurtBody }, { kScriptHurts, scriptBody }, { kGunFires, gunBody }, { kAddKarma, karmaBody }, { kAnimationGoesOn, animationBody }, { kPartBegins, partBody } };
    s_slot[kHeroHurt] = pcVersion; s_slot[kScriptHurts] = pcVersion;
    cheats_init();
    s_slot[kAddKarma] = nullptr; s_slot[kAnimationGoesOn] = pcVersion; s_slot[kPartBegins] = nullptr;
    CHECK(ps3_cheats_count() >= 4 && !ps3_cheats_any_on());
    CHECK(!ps3_cheat_set(ps3_cheat_find("xp"), 5000) && !ps3_cheat_set(ps3_cheat_find("karmarank"), 7));       /* no memory yet, no game */
    refresh();
    frame();
    CHECK(!g_cheats_each_frame && !ps3_cheat_set(ps3_cheat_find("xp"), 5000));                                 /* memory, no game */
    const std::map<uint32_t, ppu_hook_fn> untouched = s_slot;
    const auto asBefore = [&] { for (auto& s : s_slot) { const auto w = untouched.find(s.first); if (s.second != (w == untouched.end() ? nullptr : w->second)) return false; } return !g_cheats_each_frame; };
    CHECK(asBefore());

    /* off: the game's numbers, no writes of ours */
    clear();
    CHECK(hit(1, 50) == 350 && s_pcRuns == 1);
    CHECK(enemy(100, 90, HERO) == 90);
    g_writes = 0; frame(); CHECK(!g_writes);

    /* invincible, before a game is loaded and after */
    set("god", 1);
    clear(300);
    s_pcRuns = s_hurtRuns = 0;
    CHECK(hit(1, 50) == 300 && s_pcRuns == 1 && s_hurtRuns == 1);          /* carried out, by the PC version, without harm */
    CHECK(hit(1, 5000) == 300);
    CHECK(hit(STEADY, 20) == 300);                                         /* a shock on dry land */
    vm_write32(HERO + IN_WATER, 0x150000);
    CHECK(hit(STEADY, 20) == 280 && hit(1, 20) == 280);                    /* water goes through, a shot in the water does not */
    vm_write32(HERO + IN_WATER, 0);
    CHECK(hit(1, 1, true) == 0);                                           /* what kills by itself */
    clear();
    CHECK(script(30) == 400 && script(400) == 0);                          /* a script's hit, and its deadly one */
    clear();
    CHECK(script(5, true) == 0);
    clear();
    passes(10 * TICKS);
    for (int i = 0; i < 5 * 30; i++) { CHECK(script(1) == 400); passes(TICKS / 30); }
    passes(TICKS / 30);
    CHECK(script(1) == 399 && script(1) == 398);                           /* for more than 5 s on end: the story wants it */
    passes(2 * TICKS);
    CHECK(script(1) == 398);
    { ppu_context c = {}; c.gpr[3] = HERO; c.fpr[1] = 123; run(&c, kHealthSet); CHECK(readFloat(HERO + HEALTH) == 123); }      /* set by a script, no hit */
    { ppu_context c = {}; c.gpr[3] = HERO; c.fpr[1] = 200; run(&c, kHealthSet); CHECK(readFloat(HERO + HEALTH) == 200); }      /* healing */
    CHECK(enemy(100, 90, HERO) == 90);                                     /* the others are hurt as always */
    set("god", 0);
    CHECK(asBefore());
    clear();
    CHECK(hit(1, 50) == 350);

    /* one hit */
    set("onehit", 1);
    CHECK(enemy(100, 90, HERO) == 0 && enemy(100, 90, ENEMY) == 90 && enemy(100, 90, 0) == 90);
    CHECK(enemy(100, 90, HERO, false) == 90);                              /* no hit: a script sets it */
    CHECK(enemy(50, 80, HERO) == 80 && enemy(100, -20, HERO) == -20 && enemy(-3, -5, HERO) == -5);
    clear();
    CHECK(hit(1, 50) == 350);                                              /* not he */
    s_heroIs = 0;
    CHECK(enemy(100, 90, HERO) == 90);                                     /* a world without him */
    s_heroIs = HERO;

    /* both share one function: any order */
    set("god", 1); set("onehit", 0);
    clear();
    CHECK(hit(1, 50) == 400 && enemy(100, 90, HERO) == 90);
    set("onehit", 1); set("god", 0);
    CHECK(hit(1, 50) == 350 && enemy(100, 90, HERO) == 0);
    set("onehit", 0);
    CHECK(asBefore());

    /* guns */
    { ppu_context c = {}; c.gpr[3] = GUN;
      vm_write32(GUN + ROUNDS, 2);
      set("noattack", 1);
      for (uint32_t left : { 1u, 0u, 0u }) { run(&c, kGunFires); CHECK(vm_read32(GUN + ROUNDS) == left && !s_shots); }
      set("noattack", 0);
      vm_write32(GUN + ROUNDS, 5);
      run(&c, kGunFires); CHECK(s_shots == 1 && vm_read32(GUN + ROUNDS) == 4); }
    CHECK(asBefore());

    /* energy: only with a game loaded, a hero there and a world that stands; the save is not touched */
    const auto energy = [&](uint32_t a, uint32_t b) { vm_write32(HERO + 0xEB0, 100); vm_write32(HERO + 0xEB4, a); vm_write32(HERO + 0xED0, 200); vm_write32(HERO + 0xED4, b); };
    set("energy", 1);
    energy(10, 20); frame();
    CHECK(vm_read32(HERO + 0xEB4) == 10);
    vm_write32(kScenario, 0x180000); writeFloat(kPlayTimes + 4, 12.5f);
    const std::vector<uint8_t> before = save();
    vm_write32(kWorldChanges, 1); frame(); CHECK(vm_read32(HERO + 0xEB4) == 10);
    vm_write32(kWorldChanges, 0);
    s_heroIs = 0; frame(); CHECK(vm_read32(HERO + 0xEB4) == 10);
    s_heroIs = HERO; frame();
    CHECK(vm_read32(HERO + 0xEB4) == 100 && vm_read32(HERO + 0xED4) == 200);
    g_writes = 0; frame(); CHECK(!g_writes);
    set("energy", 0);
    energy(10, 20); frame(); CHECK(vm_read32(HERO + 0xEB4) == 10);
    CHECK(asBefore() && save() == before);

    /* jump: once a jump, however often he is looked at */
    writeFloat(kFlightNumbers + 0x20C, -250);
    vm_write32(HERO, TABLE); vm_write32(TABLE + SET_SPEED, SET); vm_write32(SET, 0x351234);
    vm_write32(HERO + PARTS + 4, LIST); vm_write32(LIST + FIRST_PART, OTHER); vm_write32(OTHER + NEXT_PART, FLIGHT); vm_write32(FLIGHT, kFlight);
    const auto flies = [&](int state, float up, uint32_t kind = 1) {
        vm_write32(FLIGHT + FLIES, (uint32_t)state); vm_write32(FLIGHT + FLIES_SINCE, vm_read32(kClock + 4)); vm_write32(FLIGHT + JUMP_KIND, kind);
        vm_write32(FLIGHT + FALLS, 0); writeFloat(FLIGHT + PULL, -1500);
        s_speed[0] = 30; s_speed[1] = 40; s_speed[2] = up; };
    const auto near = [](float a, float b) { return fabsf(a - b) < 0.5f; };
    flies(-1, 0); frame(); CHECK(!s_speedSet);
    set("jump", 2);                                                        /* 2x */
    for (int at : { 0, 48, 12, 5 }) {                                      /* at once, a 30th, a 120th, a 288th of a second later: the same jump */
        flies(-1, 0); frame(); passes(48);
        flies(0, 0); frame(); passes(144);
        flies(AIRBORNE, 780 - 1500 * (float)at / 1440); passes((uint32_t)at);
        s_speedSet = 0; frame();
        CHECK(s_speedSet == 1 && near(s_speed[2] + 1500 * (float)at / 1440, 780 * sqrtf(2)) && s_speed[0] == 30 && s_speed[1] == 40);
        passes(48); frame(); frame(); CHECK(s_speedSet == 1);
    }
    s_speedSet = 0;
    flies(-1, 0); frame(); passes(48); flies(AIRBORNE, -10); frame(); CHECK(!s_speedSet);                       /* down a step */
    flies(-1, 0); frame(); passes(48); flies(AIRBORNE, 200, FELL); frame(); CHECK(!s_speedSet);                 /* he fell */
    flies(CAUGHT, 0); frame(); passes(48); flies(AIRBORNE, 200); frame(); CHECK(!s_speedSet);
    flies(-1, 0); frame(); passes(48); flies(AIRBORNE, 780); passes(1); set("jump", 0); frame(); CHECK(!s_speedSet && asBefore());
    passes(48); set("jump", 5); frame(); CHECK(!s_speedSet);               /* switched on in the middle of a jump: from the next one on */
    set("jump", 0); frame(); CHECK(asBefore());

    /* glide */
    set("glide", 2);
    flies(AIRBORNE, -100); frame(); CHECK(readFloat(FLIGHT + PULL) == -1500);
    vm_write32(FLIGHT + FALLS, GLIDES); writeFloat(FLIGHT + PULL, -250); frame(); CHECK(readFloat(FLIGHT + PULL) == -125);
    g_writes = 0; frame(); CHECK(!g_writes);
    set("glide", 4); frame(); CHECK(readFloat(FLIGHT + PULL) == -62.5f);
    set("glide", 0); frame(); CHECK(readFloat(FLIGHT + PULL) == -250 && asBefore());
    CHECK(save() == before);

    /* what the save holds changes only by these */
    CHECK(ps3_cheat_set(ps3_cheat_find("xp"), 5000) && ps3_cheat_set(ps3_cheat_find("xp"), 700));
    CHECK(vm_read32(kState + XP) == 0); frame(); CHECK(vm_read32(kState + XP) == 5700); frame(); CHECK(vm_read32(kState + XP) == 5700 && asBefore());
    set("karmarank", 7); frame(); refresh();
    CHECK(readFloat(kState + KARMA) == 650 && ps3_cheat_find("karmarank")->value == 0 && asBefore() && strstr(s_rankHelp, "Hero (650"));
    for (int i = 0; i < 7; i++) CHECK(!strcmp(kRankNames[i + 1], kRank[i].name) && !strcmp(rankName(kRank[i].karma), kRank[i].name));
    set("karmaside", 1); CHECK(karma(-50) == 650 && karma(20) == 670);
    set("karmaside", 2); CHECK(karma(-50) == 620 && karma(20) == 620);
    set("karmaside", 0); CHECK(karma(-50) == 570 && karma(20) == 590 && asBefore());

    /* both sides: the byte of the program, back as it was */
    vm_write8(kSideCounts, 1);
    const std::vector<uint8_t> then = save();
    set("bothkarma", 1); frame(); CHECK(vm_read8(kSideCounts) == 0); g_writes = 0; frame(); CHECK(!g_writes);
    vm_write32(kScenario, 0); set("bothkarma", 0); frame(); CHECK(vm_read8(kSideCounts) == 1 && asBefore() && save() == then);      /* also without a game */
    vm_write32(kScenario, 0x180000);

    /* all powers: what is missing, once, a power a frame; what he had besides stays */
    vm_write32(kState + POWER_BITS + 4 * 2, 0x3BFFFFFF); vm_write32(kState + POWER_BITS + 4 * 9, 1); vm_write32(kState + POWER_BITS + 4 * 19, 0x100);
    vm_write32(kState + POWER_BITS + 4 * 20, 0x1234);
    CHECK(ps3_cheat_set(ps3_cheat_find("allpowers"), 0));
    for (int i = 0; i < 25; i++) { const int was = s_given; frame(); CHECK(s_given - was <= 1); }
    CHECK(s_given == 18 && asBefore() && vm_read32(kState + POWER_BITS + 4 * 2) == 0x3BFFFFFF && vm_read32(kState + POWER_BITS + 4 * 19) == 0x10F && vm_read32(kState + POWER_BITS + 4 * 20) == 0x1234);
    { int all; CHECK(bitsHeld(&all) == all); }
    CHECK(ps3_cheat_set(ps3_cheat_find("allpowers"), 0)); frame(); CHECK(s_given == 18 && asBefore());

    /* the battery: added, the most and what is left go up by the same; off: the game's own */
    { const uint32_t at = HERO + BATTERY_AT; const float own[5] = { 90, 90, 40, 40, 10 };
      for (uint32_t i = 0; i < 5; i++) writeFloat(at + 4 * i, own[i]);
      set("maxbat", 1); frame();
      CHECK(readFloat(at + 4) == 300 && readFloat(at + 8) == 250 && readFloat(at + 12) == 250 && readFloat(at + 16) == 10);
      g_writes = 0; frame(); CHECK(!g_writes);
      writeFloat(at + 8, 300);                                             /* a shard picked up meanwhile: the game works it out, the cheat comes after */
      { ppu_context c = {}; Call call(&c); call(kWorksOutBattery, HERO); }
      CHECK(readFloat(at + 4) == 90); frame(); CHECK(readFloat(at + 4) == 300 && readFloat(at + 8) == 300);
      set("maxbat", 0); frame();
      CHECK(readFloat(at) == 90 && readFloat(at + 4) == 90 && readFloat(at + 8) == 90 && readFloat(at + 12) == 40 && asBefore()); }

    /* pace: everybody who walks but the hero, not in a scene; the clock is as it was afterwards */
    writeFloat(kClock + 8, 0.02f);
    vm_write32(kView, CAMERA); vm_write32(CAMERA + VIEW_CAMERA, CAMERA + 0x400); vm_write32(CAMERA + 0x400, kFreeCamera);
    for (uint32_t k = 0; k < 20; k++) { const uint32_t t = METHODS + 0x100 * k; vm_write32(t + 8, t + 0x40); vm_write32(t + 0x40, 0x350000 + k); vm_write32(t + 0x84, k); }
    CHECK(moves(8) == 0.02f);
    set("speed", 3);
    for (uint32_t k = 0; k < 20; k++) CHECK(moves(k) == (k >= 7 && k <= 12 && k != 10 ? 0.01f : 0.02f));
    s_asked = 0; CHECK(moves(9) == 0.01f && moves(9) == 0.01f && s_asked <= 1);
    set("speed", 1); CHECK(moves(7) == 0);
    set("speed", 4); CHECK(moves(7) == 0.04f);
    vm_write32(CAMERA + 0x400, 0x00123456); CHECK(moves(7) == 0.02f);
    vm_write32(CAMERA + 0x400, kAimCamera); CHECK(moves(7) == 0.04f);
    set("speed", 0); CHECK(moves(7) == 0.02f && asBefore());

    /* a spot: saved, gone back to, refused where it must be */
    { const auto go = [&] { const int was = s_places; CHECK(ps3_cheat_set(ps3_cheat_find("spotgo"), 0)); frame(); CHECK(asBefore()); return s_places - was; };
      const auto put = [&](float v) { s_place = v; writeFloat(HERO + MATRIX, 0.3f); writeFloat(HERO + MATRIX + 4, v == 1000 ? 0.4f : 0.0f); writeFloat(HERO + MATRIX + 8, 0.7f); };
      clear(); vm_write32(kLevelName, 0x4321); put(1000);
      const std::vector<uint8_t> was = save();
      CHECK(go() == 0);                                                    /* none saved */
      CHECK(ps3_cheat_set(ps3_cheat_find("spotsave"), 0)); frame(); put(2000);
      CHECK(go() == 1 && go() == 1);
      vm_write32(kMissionRuns, 5); CHECK(go() == 0); vm_write32(kMissionRuns, 0);
      writeFloat(HERO + HEALTH, 0); CHECK(go() == 0); clear();
      vm_write32(CAMERA + 0x400, 0x00123456); CHECK(go() == 0); vm_write32(CAMERA + 0x400, kFreeCamera);
      vm_write32(kLevelName, 0x9999); CHECK(go() == 0); vm_write32(kLevelName, 0x4321);
      s_placeTaken = 0; CHECK(go() == 1); s_placeTaken = 1;
      CHECK(save() == was);
      for (ps3_cheat& c : s_cheats) if (c.kind == PS3_CHEAT_ACTION && (c.flags & PS3_CHEAT_HOTKEY)) { CHECK(!strcmp(c.id, "spotgo")); break; } }

    /* the lightning: blue is what a good hero has, red what an evil one has; nothing of others changes */
    { uint8_t was[28];
      for (uint32_t i = 0; i < 28; i++) { was[i] = (uint8_t)(i < 12 ? 255 : (i & 2) ? 255 : 0); vm_write8(kSparksByRank + i, was[i]); }
      for (const int colour : { BLUE, RED, BLUE, AS_KARMA, RED, AS_KARMA }) {
        for (const bool evil : { false, true }) {
            s_evil = evil; set("arc_colour", 0); frame();
            bool own[4][3][2];
            for (int side = -1; side < 3; side++) for (int whose = -1; whose < 2; whose++) for (int o = 0; o < 2; o++) own[side + 1][whose + 1][o] = begins(side, whose, o);
            set("arc_colour", colour); frame();
            for (int side = -1; side < 3; side++) for (int whose = -1; whose < 2; whose++) for (int o = 0; o < 2; o++) {
                const bool is = begins(side, whose, o);
                s_evil = colour == AS_KARMA ? evil : colour == RED;
                ppu_context c = {}; c.gpr[3] = OTHER; c.gpr[4] = (uint64_t)(int64_t)whose; partBody(&c);
                CHECK(is == (c.gpr[3] != 0));
                if (whose == 1 || side == -1 || (whose == -1 && o)) CHECK(is == own[side + 1][whose + 1][o]);
                s_evil = evil;
            }
            for (uint32_t i = 0; i < 28; i++) CHECK(vm_read8(kSparksByRank + i) == (colour == AS_KARMA ? was[i] : colour == RED ? was[i & 3] : was[24 + (i & 3)]));
        }
      }
      CHECK(asBefore()); }

    /* any order of on and off ends where it began */
    srand(7);
    for (int i = 0; i < 2000; i++) { static const char* const id[] = { "god", "onehit", "noattack", "energy" }; set(id[rand() % 4], rand() % 2); }
    for (const char* id : { "god", "onehit", "noattack", "energy" }) set(id, 0);
    frame();
    CHECK(asBefore());

    printf(s_fail ? "%d FAILED\n" : "all as expected\n", s_fail);
    return s_fail != 0;
}
