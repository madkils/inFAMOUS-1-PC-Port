/*
 * Who lives in the world, and what do they do? FOR TESTS ONLY, never for play. A record of everything that stands in the game's own lists of
 * things, kept so that two runs can be laid side by side: what moves at 30 frames a second and stands at 300 (tools/census_compare.py; all
 * rates in one go: tools/census.ps1). The elevated trains stood still from 120 frames a second up, and nobody looked there.
 *
 * PS3_CENSUS=<seconds>       once in so many seconds of the world's time it goes through the lists; 1 = once a second. Not set or 0: nothing here
 *                            runs, no hook is set
 * PS3_CENSUS_FILE=<file>     where it goes; not set: census.tsv in the folder the game was started in (a run's own). Written anew every 10 s
 *                            of the world's time and at the end of each stay
 * PS3_CENSUS_PLAN=<stays>    <name>=<seconds>[=<where to>], ';' between: one stay after the other, a table for each. Where to: a mission (its
 *                            name or number, [:<checkpoint>]) or x,y,z[,degrees], as in test_story.cpp, which has to be on (PS3_TEST_STORY=1).
 *                            Not set: one stay without an end
 * PS3_CENSUS_QUIT=1          the game ends when the plan is done
 *
 * A stay begins when the world stands and the hero is in it. When the world begins again (a death) so does the stay, twice at most.
 *
 * The world has a list for each of the game's classes; all that stands in the world is of the classes 2 to 196:
 *   3 .. 133    has a place; 4 .. 104 a matrix, a state (1 it moves, 0 only its joints do, -1 at rest); 5 .. 68 objects, with an animation;
 *   7 .. 12     somebody, with health (10 the hero); 66 a car of the elevated trains; 103 an effect: its state here is 1 while it has emitters
 *   the others  (areas, paths, rules ...) have no place of their own that is known here: only that they are there
 * What it cannot see: what lives shorter than the time between two looks (effects, sounds and scripts are counted besides, at their hooks), joints
 * that move without an animation, what only the picture has (water, clouds, lights of the picture), and the cars on their lanes far away.
 *
 * It only reads. The main thread, between two of the game's own steps.
 */
#include "ppu_recomp.h"                     /* before the system's headers, as in main.cpp */

#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

#include "ps3emu/ps3_edition.h"
#include "ps3emu/ppu_hooks.h"
#include "streets.h"

extern "C" void ps3_host_quit(const char* why);

namespace {

const uint32_t kStep = EA(0x0010DBE8);                          /* the save manager's step: once a frame on the main thread, in menus too */
const uint32_t kClock = EA(0x007BC650);                         /* +4 ticks, +8 the seconds of the world in this frame */
const uint32_t kSaves = EA(0x007D5F80), kPlayTimes = kSaves + 0xFC, kStory = EA(0x00915DB0);
const uint32_t kWorld = EA(0x00909600), kChanges = kWorld + 0x40, kLists = kWorld + 0xA06C;      /* kLists: {first, last} for each class */
const uint32_t kScripts = EA(0x007D1E00);                       /* the number the next script gets, then the first and the last script */
const uint32_t kBirths = EA(0x002223C8), kVoice = EA(0x00289FB8), kScriptRuns = EA(0x000DF220);
const uint32_t kPackTable = EA(0x0072B028);                     /* the methods of a pack that is in the world: it has scripts, too */
enum { FIRST_CLASS = 2, FIRST_PLACED = 3, FIRST_NODE = 4, FIRST_OBJECT = 5, FIRST_BODY = 7, HERO = 10, LAST_BODY = 12, LAST_OBJECT = 68, EFFECT = 103, LAST_NODE = 104, LAST_PLACED = 133, LAST_CLASS = 196 };
/* a thing */
enum : uint32_t { FORM = 0x14, PACK = 0x18, PARENT = 0x1C, NEXT = 0x38, HIDDEN = 0x58, JOINT = 0x60, ATTACHED = 0x64, ROTATION = 0x80, OFFSET = 0x90, STATE = 0xA8, MATRIX = 0xB0,
                  JOINTS = 0xF8, ANIMATION = 0x160, HEALTH = 0x754, MOST_HEALTH = 0x750 };
/* an effect; an emitter; a script */
enum : uint32_t { E_PLACE = 0x150, E_EMITTERS = 0x170, E_PARENT = 0x178, E_JOINT = 0x17C, E_WORLD = 0x1AC, E_MATRIX = 0x1AE, EFFECT_BYTES = 0x1B0 };
enum : uint32_t { M_EFFECT = 0x34, M_BEGAN = 0x3C, M_PHASE = 0x40, M_NUMBER = 0xC4 };
enum : uint32_t { S_PROGRAM = 0x04, S_SCOPE = 0x48, S_STATE = 0x6C, S_NUMBER = 0x78, S_NEXT = 0x88, S_ENDED = 5 };
constexpr uint32_t kNobody = 0xFFFFFFFFu;
constexpr float kNear = 6000.0f;                                /* "near him": 60 m */
constexpr float kJump = 10000.0f;                               /* cm a second: faster than anything goes, so it was put there */
constexpr size_t kMostRows = 400000;

/* ---- the game's memory, read so that no wrong address can stop the game ---- */

#ifdef CENSUS_TEST_MEMORY
bool readBytes(uint32_t a, void* to, uint32_t n) { return CENSUS_TEST_MEMORY(a, to, n); }
#else
bool readBytes(uint32_t a, void* to, uint32_t n)
{
    if (a < 0x10000u || a >= 0xE0000000u || a + n < a) return false;
    const auto plain = [](uint32_t at) { return at < EA(0x009D0000) || (__atomic_load_n(&g_ppu_st_pmap[at >> 12], __ATOMIC_RELAXED) & 5) == 1; };      /* the program's own, or memory it was given */
    if (plain(a) && plain(a + n - 1)) { memcpy(to, vm_base + a, n); return true; }
#ifdef _WIN32
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), vm_base + a, to, n, &got) && got == n;
#else
    return false;
#endif
}
#endif
uint32_t swapped(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
float number(const uint8_t* p) { const uint32_t v = swapped(p); float f; memcpy(&f, &v, 4); return f; }
uint32_t word(uint32_t a) { uint8_t b[4]; return readBytes(a, b, 4) ? swapped(b) : 0; }
float real(uint32_t a) { uint8_t b[4]; return readBytes(a, b, 4) ? number(b) : 0.0f; }

struct Place { float v[3]; };
bool sound(const Place& p) { return std::isfinite(p.v[0]) && std::isfinite(p.v[1]) && std::isfinite(p.v[2]); }
float between(const Place& a, const Place& b)
{
    const float x = a.v[0] - b.v[0], y = a.v[1] - b.v[1], z = a.v[2] - b.v[2];
    return sqrtf(x * x + y * y + z * z);
}
/* four rows of a matrix, the last one the place */
bool through(uint32_t matrix, const float* p, Place* out)
{
    uint8_t m[64];
    if (!readBytes(matrix, m, sizeof m)) return false;
    for (int k = 0; k < 3; k++) out->v[k] = number(m + 4 * k) * p[0] + number(m + 16 + 4 * k) * p[1] + number(m + 32 + 4 * k) * p[2] + number(m + 48 + 4 * k);
    return sound(*out);
}

/* ---- names: a number is a line of cache/oid_manifest.txt ---- */

std::vector<std::string> s_names;
void readNames()
{
    const char* root = getenv("PS3_VFS_ROOT");
    FILE* f = root ? fopen((std::string(root) + "/PS3_GAME/USRDIR/cache/oid_manifest.txt").c_str(), "rb") : nullptr;
    if (!f) { fprintf(stderr, "[census] the game's list of names was not found: numbers only\n"); return; }
    std::string line;
    char part[65536];
    for (size_t n; (n = fread(part, 1, sizeof part, f)) != 0;)
        for (size_t i = 0; i < n; i++) {
            if (part[i] == '\n') { s_names.push_back(line); line.clear(); }
            else if (part[i] != '\r' && part[i] != '\t') line += part[i];
        }
    if (!line.empty()) s_names.push_back(line);
    fclose(f);
}
std::string named(uint32_t number)
{
    if (number == kNobody) return "-";
    if (number < s_names.size() && !s_names[number].empty()) return s_names[number];
    return "#" + std::to_string(number);
}

/* A form is what the level's data says about a thing: +0 its class, +0xC its name's number, -1 none; +0x20 -> the pack its model comes from and
 * +0x24 which one there (16 bits), so a thing without a name of its own has that of its model, and of the model's model */
struct Names { uint32_t own, kind; };
Names namesOf(uint32_t form)
{
    Names n = { kNobody, kNobody };
    for (int depth = 0; form && depth < 8; depth++) {
        uint8_t f[0x28];
        if (!readBytes(form, f, sizeof f)) break;
        const uint32_t name = swapped(f + 0xC);
        if (name != kNobody && name < 0x01000000u) { if (n.own == kNobody) n.own = name; n.kind = name; }
        const uint32_t model = swapped(f + 0x20), pack = model ? word(model) : 0;
        const int which = (int16_t)(f[0x24] << 8 | f[0x25]);
        if (!pack || which < 0) break;
        const uint32_t all = word(pack + 0x10), entry = all ? word(all + 4 * (uint32_t)which) : 0;
        const uint32_t next = entry ? word(entry) : 0;
        if (next == form) break;
        form = next;
    }
    return n;
}
/* the class by the form (what a thing is made by: 0x9BFB0) */
int classOf(uint32_t thing) { const uint32_t form = thing ? word(thing + FORM) : 0; return form ? (int)word(form) : 0; }
/* what a script belongs to: a thing, or a pack (its name at +0x28) */
Names ownerNames(uint32_t owner)
{
    if (!owner) return { kNobody, kNobody };
    if (word(owner) == kPackTable) { const uint32_t n = word(owner + 0x28); return { n, n }; }
    return namesOf(word(owner + FORM));
}

/* ---- the record ---- */

struct Row {
    uint32_t at, form, parent;
    int cls, on;                            /* on: the row of what it hangs on, -1 none */
    Names names;
    uint32_t pack;
    double first, last;                     /* seconds of the stay */
    bool gone, placed, turns;
    Place from, is;
    float axis[9];                          /* the matrix without its place, axes of length 1 (or a rotation of four numbers) */
    double way, turned, moving, turning, close;
    float fastest, nearest, seenFrom;       /* seenFrom: how far he was when it was first seen */
    int jumps, state, states, hidden, shows;
    uint32_t layer, animation;
    int animations;
    float played;                           /* where the animation is */
    double animated;
    float health, mostHealth;
    double lost;
    uint32_t walk;
};
struct Tally { uint32_t times = 0; double amount = 0; };
struct Stay { std::string name; double seconds; std::string where; };

double s_every, s_time, s_next, s_nextFile, s_lastWalk;
std::string s_file, s_done, s_head;
std::vector<Stay> s_plan;
size_t s_stay;
bool s_quit, s_finished;
enum { WAITS, ASKED, GOES, RECORDS } s_phase = WAITS;
double s_askedAt;
int s_again;
uint32_t s_walk, s_firstScript, s_broken;
std::vector<Row> s_rows;
std::unordered_map<uint32_t, int> s_byAddress;
std::vector<int> s_alive;
struct Step { double t; Place p; };
std::vector<Step> s_way;                    /* where he was */
std::unordered_map<std::string, Tally> s_births, s_voices, s_scripts;
struct Began { uint32_t effect, began, phase; };
std::unordered_map<uint32_t, Began> s_emitters;
std::unordered_map<uint32_t, uint32_t> s_voice;                 /* voice -> what it plays with */
std::unordered_map<uint32_t, std::string> s_running;            /* a script's number -> whose it is */
ppu_hook_fn s_beforeStep, s_beforeBirths, s_beforeVoice, s_beforeScript;

double now()
{
    return (double)std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() / 1e6;
}
void go(ppu_context* c, ppu_hook_body body, ppu_hook_fn before) { if (before) before(c, body); else ppu_hook_call(c, body); }
bool onMain(const ppu_context* c) { return c->thread_id == 1; }

/* what a look at a thing finds */
struct Look { bool placed, turns; Place at; float axis[9]; int state, hidden; uint32_t layer, animation; float played, health, mostHealth; };

bool lookAt(uint32_t thing, int cls, Look* l)
{
    uint8_t b[EFFECT_BYTES];
    const uint32_t bytes = cls == EFFECT ? EFFECT_BYTES : cls >= FIRST_OBJECT && cls <= LAST_OBJECT ? ANIMATION + 4 : cls >= FIRST_NODE && cls <= LAST_NODE ? 0x100
                         : cls >= FIRST_PLACED && cls <= LAST_PLACED ? 0xA0 : 0x60;
    if (!readBytes(thing, b, bytes)) return false;
    *l = Look();
    l->hidden = b[HIDDEN] != 0;
    if (cls < FIRST_PLACED || cls > LAST_PLACED) return true;
    if (cls == EFFECT) {
        const float own[3] = { number(b + E_PLACE), number(b + E_PLACE + 4), number(b + E_PLACE + 8) };
        const uint32_t parent = swapped(b + E_PARENT);
        const int kind = parent ? classOf(parent) : 0;
        l->state = swapped(b + E_EMITTERS) != 0;
        if (!b[E_WORLD] && kind >= FIRST_NODE && kind <= LAST_NODE) l->placed = through(word(parent + JOINTS) + ((swapped(b + E_JOINT) + 1) << 6), own, &l->at);
        else if (!b[E_WORLD] && b[E_MATRIX]) l->placed = through(thing + MATRIX, own, &l->at);
        else { memcpy(l->at.v, own, sizeof own); l->placed = sound(l->at); }
        return true;
    }
    if (cls <= LAST_NODE) {
        l->state = (int)swapped(b + STATE);
        for (int k = 0; k < 3; k++) l->at.v[k] = number(b + MATRIX + 48 + 4 * k);
        l->placed = sound(l->at);
        l->turns = true;
        for (int r = 0; r < 3 && l->turns; r++) {
            float a[3], n = 0;
            for (int k = 0; k < 3; k++) { a[k] = number(b + MATRIX + 16 * r + 4 * k); n += a[k] * a[k]; }
            if (!(n > 1e-12f && n < 1e12f)) { l->turns = false; break; }
            n = 1.0f / sqrtf(n);
            for (int k = 0; k < 3; k++) l->axis[3 * r + k] = a[k] * n;
        }
        if (cls >= FIRST_OBJECT && cls <= LAST_OBJECT) {
            const uint32_t animation = swapped(b + ANIMATION);
            uint8_t y[0x30];
            if (animation && (l->layer = word(animation + 0x618)) && readBytes(l->layer, y, sizeof y)) {         /* the first of its layers: +4 what plays, +0x28 where that is */
                l->animation = word(word(swapped(y + 4) + FORM) + 0xC);
                l->played = number(y + 0x28);
            } else l->layer = 0;
        }
        if (cls >= FIRST_BODY && cls <= LAST_BODY) { l->health = real(thing + HEALTH); l->mostHealth = real(thing + MOST_HEALTH); }
        return true;
    }
    /* lamps and the like: a place in what they hang on */
    float own[3];
    const uint32_t form = swapped(b + FORM), parent = swapped(b + PARENT);
    for (int k = 0; k < 3; k++) own[k] = number(b + OFFSET + 4 * k) + real(form + 0x80 + 4 * (uint32_t)k);
    const int kind = b[ATTACHED] && parent ? classOf(parent) : 0;
    if (kind >= FIRST_NODE && kind <= LAST_NODE) l->placed = through(word(parent + JOINTS) + ((swapped(b + JOINT) + 1) << 6), own, &l->at);
    else { memcpy(l->at.v, own, sizeof own); l->placed = sound(l->at); }
    return true;
}
/* by how many degrees did its axes turn? */
float angle(const float* a, const float* b)
{
    float trace = 0;
    for (int i = 0; i < 9; i++) trace += a[i] * b[i];
    const float c = (trace - 1.0f) * 0.5f;
    const float d = acosf(c > 1.0f ? 1.0f : c < -1.0f ? -1.0f : c) * 57.29578f;
    return d < 0.05f ? 0.0f : d;                                 /* (a float's last digits) */
}

void newRow(uint32_t thing, int cls, const Look& l, uint32_t form)
{
    Row r = Row();
    r.at = thing; r.form = form; r.cls = cls; r.on = -1;
    r.names = namesOf(form);
    r.parent = word(thing + (cls == EFFECT ? (uint32_t)E_PARENT : (uint32_t)PARENT));
    const uint32_t pack = word(thing + PACK);
    r.pack = pack ? word(pack + 0x28) : kNobody;
    r.first = r.last = s_time;
    r.placed = l.placed; r.turns = l.turns; r.from = r.is = l.at;
    memcpy(r.axis, l.axis, sizeof r.axis);
    r.state = l.state; r.hidden = l.hidden; r.layer = l.layer; r.animation = l.animation; r.played = l.played; r.health = l.health; r.mostHealth = l.mostHealth;
    r.nearest = r.seenFrom = l.placed && !s_way.empty() ? between(l.at, s_way.back().p) : -1.0f;
    r.walk = s_walk;
    s_byAddress[thing] = (int)s_rows.size();
    s_alive.push_back((int)s_rows.size());
    s_rows.push_back(r);
}
void goesOn(Row& r, const Look& l)
{
    const double dt = s_time - r.last;
    if (dt > 0 && l.placed && r.placed) {
        const float step = between(l.at, r.is), v = (float)(step / dt);
        if (v > kJump) r.jumps++;
        else {
            if (step > 0.05f) r.way += step;                     /* (less: a float's last digits, far from the middle of the map) */
            if (v > 1.0f) r.moving += dt;
            if (v > r.fastest) r.fastest = v;
        }
    }
    if (dt > 0 && l.turns && r.turns) {
        const float d = angle(l.axis, r.axis);
        r.turned += d;
        if (d / dt > 0.5) r.turning += dt;
    }
    if (l.state != r.state) r.states++;
    if (l.hidden != r.hidden) r.shows++;
    if (l.layer || r.layer) {
        if (l.animation != r.animation || !l.layer != !r.layer) r.animations++;
        else if (dt > 0 && l.played != r.played) r.animated += dt;
    }
    if (l.health < r.health) r.lost += r.health - l.health;
    r.is = l.at; r.placed = l.placed; r.turns = l.turns;
    memcpy(r.axis, l.axis, sizeof r.axis);
    r.state = l.state; r.hidden = l.hidden; r.layer = l.layer; r.animation = l.animation; r.played = l.played; r.health = l.health; r.mostHealth = l.mostHealth;
    if (l.placed && !s_way.empty()) {
        const float d = between(l.at, s_way.back().p);
        if (r.nearest < 0 || d < r.nearest) r.nearest = d;
        if (d < kNear) r.close += dt;
    }
    r.last = s_time;
    r.walk = s_walk;
}

void walk()
{
    s_walk++;
    const uint32_t hero = word(kLists + 8 * HERO);
    Look l;
    if (hero && lookAt(hero, HERO, &l) && l.placed) s_way.push_back({ s_time, l.at });
    for (int cls = FIRST_CLASS; cls <= LAST_CLASS; cls++) {
        uint32_t thing = word(kLists + 8 * (uint32_t)cls);
        for (int n = 0; thing && n < 100000; n++) {
            uint8_t head[NEXT + 4];
            if (!readBytes(thing, head, sizeof head) || !lookAt(thing, cls, &l)) { s_broken++; break; }
            const uint32_t form = swapped(head + FORM);
            const auto known = s_byAddress.find(thing);
            if (known != s_byAddress.end() && s_rows[(size_t)known->second].form == form && s_rows[(size_t)known->second].cls == cls) goesOn(s_rows[(size_t)known->second], l);
            else if (s_rows.size() < kMostRows) newRow(thing, cls, l, form);
            thing = swapped(head + NEXT);
        }
    }
    /* who is not there any more; who hangs on whom (an address says it only while both are there) */
    size_t kept = 0;
    for (const int i : s_alive) {
        Row& r = s_rows[(size_t)i];
        if (r.walk != s_walk) {
            r.gone = true;
            const auto known = s_byAddress.find(r.at);
            if (known != s_byAddress.end() && known->second == i) s_byAddress.erase(known);
            continue;
        }
        if (r.on < 0 && r.parent) { const auto p = s_byAddress.find(r.parent); if (p != s_byAddress.end()) r.on = p->second; }
        s_alive[kept++] = i;
    }
    s_alive.resize(kept);
    s_lastWalk = s_time;
}

/* ---- the table ---- */

void add(std::string& to, const char* format, ...)
{
    char text[512];
    va_list a;
    va_start(a, format);
    const int n = vsnprintf(text, sizeof text, format, a);
    va_end(a);
    if (n > 0) to.append(text, (size_t)(n < (int)sizeof text ? n : (int)sizeof text - 1));
}
/* the stay as text. whole: it lasted as long as it was to */
std::string table(bool whole, const char* why)
{
    const Stay& s = s_plan[s_stay];
    std::string t;
    uint32_t running = 0;
    for (uint32_t p = word(kScripts + 4); p && running < 100000; p = word(p + S_NEXT)) running++;
    add(t, "stay\t%s\t%.3f\t%.3f\t%d\t%d\t%u\t%u\t%u\t%u\t%s\n", s.name.c_str(), s_time, s.seconds, whole, s_again, s_walk, s_broken,
        s_firstScript == kNobody ? 0u : word(kScripts) - s_firstScript, running, why);
    for (const Step& h : s_way) add(t, "hero\t%s\t%.3f\t%.1f\t%.1f\t%.1f\n", s.name.c_str(), h.t, (double)h.p.v[0], (double)h.p.v[1], (double)h.p.v[2]);
    for (size_t i = 0; i < s_rows.size(); i++) {
        const Row& r = s_rows[i];
        add(t, "thing\t%s\t%u\t%d\t%d\t", s.name.c_str(), (unsigned)i, r.on, r.cls);
        t += named(r.names.own) + "\t" + named(r.names.kind) + "\t" + named(r.pack);
        add(t, "\t%.2f\t%.2f\t%d\t%d", r.first, r.last, r.gone, r.placed);
        for (const Place& p : { r.from, r.is }) for (const float v : p.v) add(t, "\t%.1f", (double)v);
        add(t, "\t%.1f\t%.1f\t%d\t%.1f\t%.2f\t%.2f\t%d\t%d\t%d\t%d\t", r.way, r.turned, r.jumps, (double)r.fastest, r.moving, r.turning, r.state, r.states, r.hidden, r.shows);
        t += r.layer ? named(r.animation) : "-";
        add(t, "\t%d\t%.2f\t%.1f\t%.1f\t%.1f\t%.0f\t%.0f\t%.2f\n", r.animations, r.animated, (double)r.health, (double)r.mostHealth, r.lost, (double)r.seenFrom, (double)r.nearest, r.close);
    }
    const auto tallies = [&](const char* what, const std::unordered_map<std::string, Tally>& all) {
        for (const auto& [name, n] : all) { add(t, "count\t%s\t%s\t", s.name.c_str(), what); t += name; add(t, "\t%u\t%.0f\n", n.times, n.amount); }
    };
    tallies("effect", s_births);
    tallies("sound", s_voices);
    tallies("script", s_scripts);
    return t;
}
void write(const std::string& stay)
{
    const std::string made = s_file + ".new";
    FILE* f = fopen(made.c_str(), "wb");
    if (!f) { fprintf(stderr, "[census] %s cannot be written\n", made.c_str()); return; }
    const bool all = fwrite(s_head.data(), 1, s_head.size(), f) == s_head.size() && fwrite(s_done.data(), 1, s_done.size(), f) == s_done.size() &&
                     fwrite(stay.data(), 1, stay.size(), f) == stay.size();
    if (fclose(f) || !all) { fprintf(stderr, "[census] %s could not be written to its end\n", made.c_str()); return; }
    remove(s_file.c_str());
    if (rename(made.c_str(), s_file.c_str())) fprintf(stderr, "[census] %s cannot be replaced\n", s_file.c_str());
}

/* ---- one stay after the other ---- */

void forget()
{
    s_rows.clear(); s_byAddress.clear(); s_alive.clear(); s_way.clear();
    s_births.clear(); s_voices.clear(); s_scripts.clear(); s_emitters.clear(); s_voice.clear(); s_running.clear();
    s_time = s_next = s_lastWalk = 0; s_nextFile = 10.0; s_walk = s_broken = 0; s_firstScript = word(kScripts);
}
void stayEnds(bool whole, const char* why)
{
    fprintf(stderr, "[census] stay '%s' %s: %.1f s, %u looks, %u things%s%s\n", s_plan[s_stay].name.c_str(), whole ? "done" : "NOT WHOLE", s_time, s_walk, (unsigned)s_rows.size(), *why ? ", " : "", why);
    s_done += table(whole, why);
    forget();
    s_again = 0;
    s_phase = WAITS;
    if (++s_stay == s_plan.size()) {
        s_finished = true;
        s_done += "end\n";
        fprintf(stderr, "[census] the plan is done\n");
    }
    write("");
    if (s_finished && s_quit) std::thread([] { ps3_host_quit("the census is done"); }).detach();
}
bool stands()
{
    if (!word(kStory) || word(kChanges) || !word(kLists + 8 * HERO)) return false;
    for (uint32_t i = 0; i < 3; i++) { const uint32_t t = word(kPlayTimes + 4 * i); if (t && t < 0x7F800000u) return true; }
    return false;
}

void step(ppu_context* c, ppu_hook_body body)
{
    go(c, body, s_beforeStep);
    if (s_finished || !onMain(c)) return;
    const Stay& s = s_plan[s_stay];
    const bool there = stands();
    if (s_phase == ASKED || s_phase == GOES) {                   /* on the way: the world has to change, and then to stand */
        if (s_phase == ASKED && word(kChanges)) s_phase = GOES;
        else if (s_phase == GOES && there) { forget(); s_phase = RECORDS; }
        else if (now() - s_askedAt > 60.0) stayEnds(false, "he never got there");
        return;
    }
    if (!there) {
        if (s_phase == RECORDS) {
            if (++s_again > 2) { stayEnds(false, "the world began again three times"); return; }
            forget();
            s_phase = WAITS;
        }
        return;
    }
    if (s_phase == WAITS) {
        if (!s.where.empty() && !s_again) {
            const bool place = s.where.find(',') != std::string::npos;
            test_story_ask(place ? "" : s.where.c_str(), place ? s.where.c_str() : "");
            s_askedAt = now();
            s_phase = ASKED;
            return;
        }
        forget();
        s_phase = RECORDS;
    }
    const float dt = real(kClock + 8);
    if (dt > 0 && dt < 1.0f) s_time += (double)dt;
    if (s_walk && !(dt > 0)) return;                             /* the world stands still: a menu */
    const bool last = s.seconds > 0 && s_time >= s.seconds - 1e-4;
    if (!s_walk || last || s_time >= s_next - 1e-4) {
        walk();
        while (s_next <= s_time + 1e-4) s_next += s_every;
    }
    if (last) { stayEnds(true, ""); return; }
    if (s_time >= s_nextFile) { s_nextFile += 10.0; write(table(false, "it goes on")); }
}

/* ---- what is too short for a look: counted where it happens. All of these on the main thread only ---- */

/* 0x2223C8 (r3 an emitter, r4 how many particles). A burst: the first births of a phase of an emitter */
void births(ppu_context* c, ppu_hook_body body)
{
    const uint32_t emitter = (uint32_t)c->gpr[3], n = (uint32_t)c->gpr[4];
    if (s_phase == RECORDS && onMain(c) && n && n < 1u << 20) {
        const uint32_t effect = word(emitter + M_EFFECT);
        const Began is = { effect, word(emitter + M_BEGAN), word(emitter + M_PHASE) };
        Began& was = s_emitters[emitter];
        Tally& t = s_births[named(namesOf(effect ? word(effect + FORM) : 0).own) + "/" + named(word(word(emitter + FORM) + M_NUMBER))];
        if (was.effect != is.effect || was.began != is.began || was.phase != is.phase) { t.times++; was = is; }
        t.amount += n;
    }
    go(c, body, s_beforeBirths);
}
/* 0x289FB8 (r3 a voice, once a frame while it sounds: +0x90 what the sound driver knows it by, +0xB8 the bank its sound is in, +0xBC which one) */
void voice(ppu_context* c, ppu_hook_body body)
{
    if (s_phase == RECORDS && onMain(c)) {
        const uint32_t it = (uint32_t)c->gpr[3], handle = word(it + 0x90);
        const auto known = s_voice.find(it);
        if (handle && (known == s_voice.end() || known->second != handle)) {
            s_voice[it] = handle;
            const uint32_t bank = word(it + 0xB8), number = bank ? word(bank + 0xC) : kNobody;
            s_voices[(number < s_names.size() ? named(number) : std::string("?")) + ":" + std::to_string((int)word(it + 0xBC))].times++;
        }
    }
    go(c, body, s_beforeVoice);
}
/* 0x0DF220 (r3 a script): it goes on until it waits or ends. times: begun, amount: ended */
void scriptRuns(ppu_context* c, ppu_hook_body body)
{
    const uint32_t it = (uint32_t)c->gpr[3];
    const bool counts = s_phase == RECORDS && onMain(c);
    uint32_t n = 0;
    if (counts) {
        n = word(it + S_NUMBER);
        if (n >= s_firstScript && !s_running.count(n)) {
            uint32_t owner = word(it + S_PROGRAM);
            if (!owner) owner = word(word(it + S_SCOPE) + 0x14);
            const std::string whose = named(ownerNames(owner).own);
            s_running[n] = whose;
            s_scripts[whose].times++;
        }
    }
    go(c, body, s_beforeScript);
    if (!counts || word(it + S_NUMBER) != n || word(it + S_STATE) != S_ENDED) return;
    const auto whose = s_running.find(n);
    if (whose == s_running.end() || s_scripts.find(whose->second) == s_scripts.end()) return;
    s_scripts[whose->second].amount++;
    whose->second.clear();                                       /* (counted; the number stays known) */
}

bool readPlan(const char* text)
{
    std::string part;
    for (const char* p = text;; p++) {
        if (*p && *p != ';') { part += *p; continue; }
        if (!part.empty()) {
            const size_t a = part.find('='), b = a == std::string::npos ? a : part.find('=', a + 1);
            if (a == std::string::npos || !a) return false;
            Stay s = { part.substr(0, a), atof(part.c_str() + a + 1), b == std::string::npos ? "" : part.substr(b + 1) };
            if (!(s.seconds > 0)) return false;
            s_plan.push_back(s);
            part.clear();
        }
        if (!*p) break;
    }
    return !s_plan.empty();
}

}   /* namespace */

/* after test_play_init(): test_story.cpp does the ways of the plan */
void census_init(void)
{
    const auto text = [](const char* v) { const char* e = getenv(v); return e && *e ? e : nullptr; };
    const char* every = text("PS3_CENSUS");
    if (!every || !(atof(every) > 0)) return;
    if (!ppu_hook_exists(kStep)) { fprintf(stderr, "[census] no hook slot at %08X, this game module was built from an older hooks.txt: not used\n", kStep); return; }
    s_every = atof(every);
    const char* plan = text("PS3_CENSUS_PLAN");
    if (plan && !readPlan(plan)) { fprintf(stderr, "[census] PS3_CENSUS_PLAN is no plan: %s\n", plan); s_plan.clear(); }
    if (s_plan.empty()) s_plan.push_back({ "here", 0, "" });
    s_file = text("PS3_CENSUS_FILE") ? text("PS3_CENSUS_FILE") : "census.tsv";
    const char* quit = text("PS3_CENSUS_QUIT");
    s_quit = quit && *quit != '0';
    readNames();
    const char* rate = text("PS3_TEST_STEP"); const char* cap = text("PS3RECOMP_FPS_CAP"); const char* seed = text("PS3_TEST_SEED");
    s_head = std::string("# census 1\n# rate\t") + (rate ? rate : cap ? cap : "0") + "\n# seed\t" + (seed ? seed : "0") + "\n# every\t" + every + "\n"
        "# stay\tname\tseconds\twanted\twhole\tbegan again\tlooks\tbroken lists\tscripts begun\tscripts running\twhy\n"
        "# hero\tstay\ts\tx\ty\tz\n"
        "# thing\tstay\trow\ton\tclass\tname\tkind\tpack\tfirst s\tlast s\tgone\tplaced\tx\ty\tz\tend x\tend y\tend z\tway\tturned\tjumps\tfastest\tmoving s\tturning s\tstate\tstates\thidden\tshows\t"
        "animation\tanimations\tanimated s\thealth\tmost health\tlost\tseen from\tnearest\tnear s\n"
        "# count\tstay\twhat\tname\ttimes\tamount\n";
    s_beforeStep = ppu_hook_get(kStep);
    ppu_hook_set(kStep, step);
    int counts = 0;
    const auto count = [&](uint32_t at, ppu_hook_fn f, ppu_hook_fn* before) {
        if (!ppu_hook_exists(at)) { fprintf(stderr, "[census] no hook slot at %08X: not counted\n", at); return; }
        *before = ppu_hook_get(at);
        ppu_hook_set(at, f);
        counts++;
    };
    count(kBirths, births, &s_beforeBirths);
    count(kVoice, voice, &s_beforeVoice);
    count(kScriptRuns, scriptRuns, &s_beforeScript);
    fprintf(stderr, "[census] NOT FOR PLAY: a look every %g s, %u stays, %d of 3 counts, %u names, into %s\n", s_every, (unsigned)s_plan.size(), counts, (unsigned)s_names.size(), s_file.c_str());
}
