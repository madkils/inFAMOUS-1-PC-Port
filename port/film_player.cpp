/*
 * Somebody plays: for films of the port and for test runs on a COPY of a save. NEVER FOR PLAY: nothing here runs without PS3_FILM_PLAYER.
 *
 * PS3_FILM_PLAYER=<file> says what he does, one action a line, one after the other. "&" before an action: the next one does not wait for it.
 * How he does it is a person's way: the eyes lead the feet, a turn is quick in its middle, goes a little too far and is put right, the thumb
 * is never quite still, no two presses are alike. Who stands before a wall while he runs jumps at it, again and again, until he is up.
 *
 *   at x y z deg             he stands there (a cut: the game's own change of place, test_story.cpp)
 *   meet cm [reach] [up]     the same, beside the gang nearest to him (they come only where he has been near for a moment)
 *   view yaw pitch [s]       the camera, at once (before a film begins)
 *   run x y [near] [push]    he goes there, near = close enough, cm (250); eyes on what comes after it
 *   charge cm [reach] [s]    he goes to the nearest enemy, until so close (1500) or for so long (20)
 *   way deg s [push]         he runs that way for so long
 *   stop                     the thumb is off the stick
 *   jump [s]                 the button for so long            leap [s] [after]   a jump, and from its top on (or `after` s) the glide, s seconds at most
 *   ride s [push]            along the wire or rail he stands on, the eyes where it takes him
 *   train s                  on the roof of a train that goes: forward from car to car, then carried
 *   fight s [reach]          he fights the enemies within reach (cm, 4500)
 *   shoot n [every]          n shots where he looks
 *   look x y z [pace]        turn yaw pitch [pace]             glance yaw pitch s     a look aside while he goes on
 *   press what [s]  hold what  free what                       cross circle square triangle l1 r1 l2 r2 l3 r3 up down left right start select
 *   wait s [more]            until ground|air [s]              style hop 0.3          so many needless jumps a second while he runs
 *   roll name [pictures]     the film starts (PS3_PC_FILM=1, PS3_PC_FILM_DIR=<start of the names>)      cut     and ends
 *   menu word                the F2 menu: cheats (or another page), nav=down, focus=<row>, cheat=<id>=<value>, close (vk_overlay.h)
 *   set PS3_NAME value       say text    seed n    who [cm]    things class [cm]      who and what is there, into the log
 *   dump name                everything that has a place, into <PS3_PC_FILM_DIR>name.tsv: class, address, form, x, y, z
 *   poke xADDRESS n          a word of the game's memory      mem from to       that part of it (kilobytes), into a file
 * PS3_FILM_PLAYER_LOG=1      where he is, five times a second
 * PS3_FILM_PLAYER_HITS=0.12  only this share of the hits on him comes through (each one darkens the picture)
 */
#include "ppu_recomp.h"                     /* before the system's headers, as in main.cpp */

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "ps3emu/ps3_edition.h"
#include "ps3emu/ppu_hooks.h"
#include "ps3emu/ps3_settings.h"
#include "film_player.h"
#include "streets.h"

extern "C" {
extern volatile int g_gun_show_stick;                           /* cellPad.c: the left stick, x | y << 8, -1 = the player's own */
extern volatile unsigned g_film_buttons;                        /* cellPad.c: buttons that are down */
unsigned long long ps3_ms_now(void);
int  vk_film_roll(const char* file, int pictures);              /* 0: the last one is not written yet */
void vk_film_cut(void);
void vk_overlay_script_add(const char* what);
}

namespace {

const uint32_t kStep = EA(0x0010DBE8), kClock = EA(0x007BC650), kWorld = EA(0x00909600), kChanges = kWorld + 0x40, kLists = kWorld + 0xA06C;
const uint32_t kSaves = EA(0x007D5F80), kPlayTimes = kSaves + 0xFC, kFlight = EA(0x00728278);
enum { FIRST_BODY = 7, HERO = 10, LAST_BODY = 12, LAST_CLASS = 196 };
enum : uint32_t { FORM = 0x14, NEXT = 0x38, HIDDEN = 0x58, PLACE = 0xE0, HEALTH = 0x754, SIDE = 0x8AC, PARTS = 0x350, FIRST_PART = 0x80, NEXT_PART = 0x24, FLIES = 0xD4, FALLS = 0xDC };
enum : uint32_t { V_MATRIX = 0x470, V_EYE = 0x4B0 };
constexpr float kPi = 3.14159265f, kRad = kPi / 180.0f;

ppu_hook_fn s_before;
bool s_on, s_log;

bool address(uint32_t a) { return a >= 0x10000u && a < 0xC0000000u && !(a & 3u); }
uint32_t word(uint32_t a) { return address(a) ? vm_read32(a) : 0; }
float number(uint32_t a) { const uint32_t v = word(a); float f; memcpy(&f, &v, 4); return f; }
float wrap(float a) { return remainderf(a, 2 * kPi); }
float within(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
uint32_t s_rand = 0x2545F491u;
float chance() { s_rand ^= s_rand << 13; s_rand ^= s_rand >> 17; s_rand ^= s_rand << 5; return (float)(s_rand >> 8) / 16777216.0f; }
float about(float a, float b) { return a + (b - a) * chance(); }

struct V3 { float x, y, z; };
V3 placeOf(uint32_t thing) { return { number(thing + PLACE), number(thing + PLACE + 4), number(thing + PLACE + 8) }; }
float apart(const V3& a, const V3& b) { return sqrtf((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z)); }

/* ---- what he does */
struct Line { std::string what, word; float v[6] = {}; int n = 0; bool along = false; };
std::vector<Line> s_lines;
size_t s_at;
bool s_new = true;

/* ---- the world as he sees it */
float s_dt; double s_t;
V3 s_me, s_speed; float s_fast;                                 /* his place, cm/s, along the ground */
V3 s_eye; float s_yaw, s_pitch; bool s_sees;
int s_air;                                                      /* 1 he is in the air, 2 caught, else on something */

/* ---- his eyes */
enum { REST, WAY, POINT, ANGLE };
struct {
    int mode; V3 to; float yaw, pitch, pace;
    bool moves; float t, T, dy, dp, arc, done, wait, settled;   /* the turn he is in */
    float vy, vp, ny, np, side, up, glance;                     /* going somewhere: a soft pursuit and the thumb's unrest; a look aside */
} E;
void see(int mode, float pace) { E.mode = mode; E.pace = pace > 0 ? pace : 1; E.moves = false; E.settled = 0; E.wait = about(0.02f, 0.09f); }
void wants(float* y, float* p)
{
    if (E.mode == ANGLE || E.mode == WAY) { *y = E.yaw; *p = E.pitch; return; }
    const float dx = E.to.x - s_eye.x, dy = E.to.y - s_eye.y, dz = E.to.z - s_eye.z;
    *y = atan2f(dy, dx); *p = atan2f(dz, hypotf(dx, dy));
}
/* what he turns by in this picture */
void eyes(float* turnY, float* turnP)
{
    *turnY = *turnP = 0;
    if (E.mode == REST || !(s_dt > 0)) return;
    float gy, gp; wants(&gy, &gp);
    if (E.glance > 0) { E.glance -= s_dt; gy += E.side; gp += E.up; }
    gp = within(gp, -1.2f, 1.1f);
    const float dy = wrap(gy - s_yaw), dp = gp - s_pitch, off = hypotf(dy, dp);
    if (E.mode == WAY) {
        const float w = 5.2f / E.pace, most = 4.6f;
        E.ny += (-1.4f * E.ny) * s_dt + 0.090f * sqrtf(s_dt) * (chance() - 0.5f) * 3.4f; E.np += (-1.6f * E.np) * s_dt + 0.045f * sqrtf(s_dt) * (chance() - 0.5f) * 3.4f;
        E.vy = within(E.vy + (w * w * (dy + E.ny) - 1.7f * w * E.vy) * s_dt, -most, most);
        E.vp = within(E.vp + (w * w * (dp + E.np) - 1.8f * w * E.vp) * s_dt, -most, most);
        *turnY = E.vy * s_dt; *turnP = E.vp * s_dt; E.moves = false; E.settled = off < 0.15f ? E.settled + s_dt : 0; E.wait = 0.02f;
        return;
    }
    E.vy = E.vp = 0;
    if (E.moves) {
        E.t += s_dt;
        const float u = within(E.t / E.T, 0, 1), s = u * u * u * (10 + u * (-15 + 6 * u)), by = s - E.done, len = fmaxf(hypotf(E.dy, E.dp), 1e-4f);
        const float b = E.arc * kPi * cosf(kPi * u) * s_dt / E.T;                                    /* no turn is quite straight */
        *turnY = E.dy * by - b * E.dp / len; *turnP = E.dp * by + b * E.dy / len; E.done = s;
        if (u >= 1) { E.moves = false; E.wait = about(0.03f, 0.10f); }
        return;
    }
    if (off < 0.012f) { E.settled += s_dt; return; }
    if (off < 0.10f) {                                                                              /* close: he follows it */
        const float k = 1 - expf(-s_dt * 9.0f); *turnY = dy * k; *turnP = dp * k; E.settled += s_dt; return;
    }
    if ((E.wait -= s_dt) > 0) return;
    const float gain = off > 0.25f ? about(0.93f, 1.07f) : about(0.95f, 1.03f);
    E.moves = true; E.t = E.done = 0; E.dy = dy * gain; E.dp = dp * gain * about(0.93f, 1.03f); E.arc = off * about(-0.07f, 0.07f);
    E.T = within((0.11f + 0.085f * log2f(1.0f + off / 0.09f)) * E.pace, 0.10f, 1.8f);
}

/* ---- his hands */
V3 s_goal; float s_near = 250, s_push = 1, s_way, s_wayFor, s_stick[2], s_sway, s_hop; bool s_goes, s_goesWay;
float s_blocked, s_nextTry; double s_hopAt;
unsigned s_held, s_tap; float s_tapFor;
void tap(unsigned b, float s) { s_tap = b; s_tapFor = s; }

const V3* following()                                           /* where he goes after this */
{
    for (size_t i = s_at; i < s_lines.size() && i < s_at + 6; i++) {
        const Line& l = s_lines[i];
        if (l.what == "run" && (l.v[0] != s_goal.x || l.v[1] != s_goal.y)) { static V3 v; v = { l.v[0], l.v[1], 0 }; return &v; }
        if (l.what == "at" || l.what == "meet" || l.what == "fight" || l.what == "cut") break;
    }
    return nullptr;
}
void feet()
{
    float x = 0, y = 0, to = 0; bool goes = false;
    if (s_goes) {
        const float dx = s_goal.x - s_me.x, dy = s_goal.y - s_me.y, d = hypotf(dx, dy);
        if (d < s_near) s_goes = false; else { to = atan2f(dy, dx); goes = true; }
        if (goes && E.mode == WAY) {                            /* the eyes are on the way, and on what comes after it before he is there */
            float look = to; const V3* n = following();
            if (n) { const float after = atan2f(n->y - s_goal.y, n->x - s_goal.x), k = within((1500.0f - d) / 1300.0f, 0, 0.85f); look = to + wrap(after - to) * k; }
            E.yaw = look;
        }
    } else if (s_goesWay) {
        if ((s_wayFor -= s_dt) <= 0) s_goesWay = false; else { to = s_way; goes = true; }
    }
    if (goes) {
        s_sway += (-1.0f * s_sway) * s_dt + 0.30f * sqrtf(s_dt) * (chance() - 0.5f) * 3.4f;
        const float r = wrap(to + s_sway * 0.6f - s_yaw);
        x = -sinf(r) * s_push; y = cosf(r) * s_push;
        s_blocked = s_fast < 170 && s_push > 0.6f ? s_blocked + s_dt : 0;
        if (s_blocked > 0.16f && s_t > (double)s_nextTry && s_tapFor <= 0) { tap(0x4000, about(0.05f, 0.11f)); s_nextTry = (float)s_t + about(0.20f, 0.38f); }
        else if (s_hop > 0 && s_air != 1 && s_fast > 450 && s_t > s_hopAt && s_tapFor <= 0) { if (s_hopAt > 0) tap(0x4000, about(0.05f, 0.16f)); s_hopAt = s_t + (double)(about(0.45f, 1.7f) / s_hop); }
    } else s_blocked = 0;
    const float k = 1.0f - expf(-s_dt / 0.045f); s_stick[0] += (x - s_stick[0]) * k; s_stick[1] += (y - s_stick[1]) * k;
    const float m = hypotf(s_stick[0], s_stick[1]);
    g_gun_show_stick = m < 0.03f && !goes ? -1 : (int)within(128 + 127 * s_stick[0], 0, 255) | (int)within(128 - 127 * s_stick[1], 0, 255) << 8;
}
void runsWay(float yaw, float s, float push) { s_goes = false; s_goesWay = true; s_way = yaw; s_wayFor = s; s_push = push; }

unsigned button(const std::string& w)
{
    static const struct { const char* n; unsigned m; } k[] = { { "cross", 0x4000 }, { "circle", 0x2000 }, { "square", 0x8000 }, { "triangle", 0x1000 }, { "l1", 0x400 }, { "r1", 0x800 },
        { "l2", 0x100 }, { "r2", 0x200 }, { "l3", 2 }, { "r3", 4 }, { "up", 0x10 }, { "right", 0x20 }, { "down", 0x40 }, { "left", 0x80 }, { "start", 8 }, { "select", 1 } };
    for (const auto& b : k) if (w == b.n) return b.m;
    fprintf(stderr, "[film] no button: %s\n", w.c_str());
    return 0;
}

/* ---- who is there */
uint32_t nameOf(uint32_t thing)                                 /* the number of its name in cache/oid_manifest.txt (census.cpp, namesOf) */
{
    uint32_t form = word(thing + FORM), kind = 0;
    for (int depth = 0; address(form) && depth < 8; depth++) {
        const uint32_t name = word(form + 0xC); if (name != 0xFFFFFFFFu && name < 0x01000000u) kind = name;
        const uint32_t model = word(form + 0x20), pack = address(model) ? word(model) : 0; const int which = (int16_t)(word(form + 0x24) >> 16);
        if (!address(pack) || which < 0) break;
        const uint32_t entry = word(word(pack + 0x10) + 4 * (uint32_t)which), next = address(entry) ? word(entry) : 0;
        if (!next || next == form) break;
        form = next;
    }
    return kind;
}
template <class F> void each(int cls, F f)
{
    int n = 0;
    for (uint32_t t = word(kLists + 8 * (uint32_t)cls); address(t) && n < 4000; t = word(t + NEXT), n++) f(t);
}
/* whose side somebody is on: names again, faction_hero 144, bud 145, cop 146, badcop 147, ped 148, reaper 149, boss 150, minion 151, firegang 152, junkgang 153 */
bool foe(uint32_t who)
{
    const uint32_t side = word(who + SIDE);
    return (side == 147 || (side >= 149 && side <= 153)) && number(who + HEALTH) > 0.0f && !vm_read8(who + HIDDEN);
}
void who(float reach)
{
    for (int cls = FIRST_BODY; cls <= LAST_BODY; cls++) each(cls, [&](uint32_t t) {
        const V3 p = placeOf(t); const float d = apart(p, s_me); if (d > reach) return;
        fprintf(stderr, "[film] who: class %d %08X side %u name %u health %.0f at %.0f %.0f %.0f, %.0f away%s%s\n", cls, t, word(t + SIDE), nameOf(t), (double)number(t + HEALTH),
                (double)p.x, (double)p.y, (double)p.z, (double)d, foe(t) ? ", a foe" : "", vm_read8(t + HIDDEN) ? ", hidden" : "");
    });
}
void things(int cls, float reach)
{
    int n = 0;
    if (cls > 1 && cls <= LAST_CLASS) each(cls, [&](uint32_t t) {
        const V3 p = placeOf(t); if (apart(p, s_me) > reach || n++ > 300) return;
        fprintf(stderr, "[film] thing: class %d %08X form %u at %.0f %.0f %.0f\n", cls, t, nameOf(t), (double)p.x, (double)p.y, (double)p.z);
    });
    fprintf(stderr, "[film] class %d: %d within %.0f\n", cls, n, (double)reach);
}

/* ---- a fight: short pieces, one going over into the next, none twice in a row, never standing still */
struct Fight {
    enum Kind { BURST, AIR, GRENADE, HAMMER, WAVE, DASH, MOVE, ARC, CHASE };
    uint32_t target = 0; float had = 0; double since = 0, piece = 0, shot = 0, strafe = 0, drop = -9, last[9] = { -9, -9, -9, -9, -9, -9, -9, -9, -9 }; Kind kind = MOVE; int shots = 0, phase = 0; float left = 0, missed = 0;
    struct { uint32_t who; double until; } bored[8] = {}; int bores = 0;
} F;
void pick(float reach)                                          /* the nearest one, those in view first; who was not hit for a while is left alone */
{
    uint32_t best = 0; float most = 1e9f;
    for (int cls = FIRST_BODY; cls <= LAST_BODY; cls++) if (cls != HERO) each(cls, [&](uint32_t t) {
        if (!foe(t)) return;
        for (const auto& b : F.bored) if (b.who == t && s_t < b.until) return;
        const V3 p = placeOf(t); const float d = apart(p, s_me); if (d > reach || fabsf(p.z - s_me.z) > 0.55f * d + 120) return;      /* nobody shoots straight up for long */
        const float cost = d + 1100.0f * fabsf(wrap(atan2f(p.y - s_eye.y, p.x - s_eye.x) - s_yaw)) + 5.0f * fmaxf(fabsf(p.z - s_me.z) - 250.0f, 0);
        if (cost < most) { most = cost; best = t; }
    });
    if (best != F.target) { F.target = best; F.had = best ? number(best + HEALTH) : 0; F.since = s_t; F.missed = 0; if (best) see(POINT, about(0.85f, 1.15f)); }
}
void strafe(float d, float to)
{
    if (s_t < F.strafe) return;
    static float side = 1; side = chance() < 0.72f ? -side : side;
    const float a = d > 2200 ? about(0.25f, 0.8f) : d > 900 ? about(0.9f, 1.5f) : about(1.5f, 2.4f);      /* far: towards him; near: round him, away */
    runsWay(to + side * a, 9, about(0.85f, 1)); F.strafe = s_t + (double)about(0.32f, 0.95f);
}
void fight(float reach)
{
    const float gone = F.target ? number(F.target + HEALTH) : 0;
    if (F.target && (gone <= 0 || !foe(F.target))) F.target = 0;
    else if (F.target && gone < F.had) { F.had = gone; F.since = s_t; F.missed = 0; }
    else if (F.target && s_t - F.since > 5.5) { F.bored[F.bores++ & 7] = { F.target, s_t + 4 }; F.target = 0; }
    if (!F.target) pick(reach);
    V3 p = F.target ? placeOf(F.target) : V3{ s_me.x + 2000 * cosf(s_yaw), s_me.y + 2000 * sinf(s_yaw), s_me.z };
    const float d = apart(p, s_me), to = atan2f(p.y - s_me.y, p.x - s_me.x);
    if (F.target) { E.to = { p.x, p.y, p.z + about(88, 118) }; if (E.mode != POINT) see(POINT, 1); }
    const bool on = F.target && (E.settled > 0.02f || (!E.moves && E.wait < 0.02f));
    if (s_t >= F.piece || (F.kind != Fight::MOVE && !F.target)) {      /* the next piece */
        s_held &= ~0xE00u; F.phase = 0; F.shots = 0;
        float w[8] = { 4.2f, 2.8f, d > 600 && d < 2600 ? 2.2f : 0.2f, d > 900 ? 2.0f : 0, d < 1300 ? 2.8f : 0, d < 1300 ? 1.0f : 0.1f, 0.1f, d < 2400 ? 2.4f : 0 };
        const double rest[8] = { 0, 0.5, 2.0, 2.8, 1.8, 3.0, 2.5, 2.5 };
        float sum = 0; for (int i = 0; i < 8; i++) { if (s_t - F.last[i] < rest[i] || (i == F.kind && i != Fight::BURST)) w[i] = 0; if (!F.target && i != Fight::MOVE) w[i] = 0; sum += w[i]; }
        float r = chance() * sum; int k = 0; while (k < 7 && (r -= w[k]) > 0) k++;
        if (sum <= 0) k = Fight::MOVE;
        F.kind = (Fight::Kind)k; F.last[k] = s_t;
        const float len[8] = { about(0.7f, 1.4f), 1.1f, 0.62f, 0.72f, 0.5f, about(0.6f, 1.0f), about(0.3f, 0.5f), about(0.8f, 1.3f) };
        F.piece = s_t + (double)len[k]; F.drop = s_t; F.shot = s_t + (double)about(0.12f, 0.2f);
        if (s_log) fprintf(stderr, "[film] %.2f fights: %d, %08X %.0f away\n", s_t, k, F.target, (double)d);
    }
    /* a while without a hit: something is between them. He stops shooting and runs to where he sees him */
    if (F.target && F.missed > 1.0f && fabsf(p.z - s_me.z) > 380 && fabsf(p.z - s_me.z) > 0.4f * d) { F.bored[F.bores++ & 7] = { F.target, s_t + 6 }; F.target = 0; }
    if (on && (F.kind == Fight::BURST || F.kind == Fight::AIR || F.kind == Fight::ARC)) F.missed += s_dt;
    if (F.target && F.kind != Fight::CHASE && F.missed > 1.1f && d > 500) {
        s_held &= ~0xE00u; F.kind = Fight::CHASE; F.last[8] = s_t; F.drop = s_t; F.phase = 0; F.piece = s_t + (double)about(0.6f, 0.95f); F.missed = 0.35f;
        if (s_log) fprintf(stderr, "[film] %.2f fights: 8, %08X %.0f away\n", s_t, F.target, (double)d);
    }
    const double t = s_t - F.drop;
    if (F.kind != Fight::CHASE) strafe(d, to);
    const auto fire = [&](float every) { if (on && s_t >= F.shot) { tap(0x800, about(0.045f, 0.075f)); F.shots++; F.shot = s_t + (double)(every * about(0.75f, 1.35f)); } };
    switch (F.kind) {
    case Fight::BURST: s_held |= 0x400; fire(0.19f); break;
    case Fight::AIR:
        if (!F.phase && t > 0.03) { tap(0x4000, about(0.10f, 0.17f)); F.phase = 1; }
        if (t > 0.24) { s_held |= 0x400; fire(0.16f); }
        break;
    case Fight::GRENADE: s_held |= 0x400; E.to.z += d * 0.04f; if (!F.phase && t > 0.22 && on) { tap(0x8000, 0.08f); F.phase = 1; } break;
    case Fight::HAMMER: s_held |= 0x400; if (!F.phase && t > 0.24 && on) { tap(0x1000, 0.08f); F.phase = 1; } break;
    case Fight::ARC: s_held |= 0x400; if (on || F.phase) { s_held |= 0x200; F.phase = 1; } break;
    case Fight::WAVE: s_held |= 0x400; if (!F.phase && t > 0.15 && on) { tap(0x4000, 0.08f); F.phase = 1; } break;
    case Fight::DASH:
        runsWay(to, 0.3f, 1); F.strafe = 0;
        if (!F.phase && d > 700 && t > 0.12) { tap(chance() < 0.5f ? 0x2000u : 0x4000u, 0.08f); F.phase = 1; }
        if (d < 330 && s_t >= F.shot) { tap(0x8000, about(0.05f, 0.09f)); F.shot = s_t + (double)about(0.22f, 0.36f); F.piece = fmax(F.piece, s_t + 0.5); }
        break;
    case Fight::CHASE:
        runsWay(to, 0.3f, 1); F.strafe = 0;
        if (!F.phase && t > 0.2 && chance() < 0.02f) { tap(0x4000, about(0.09f, 0.16f)); F.phase = 1; }
        break;
    case Fight::MOVE:
        if (!F.target) { if (!F.phase) { F.phase = 1; F.left = about(-0.9f, 0.9f); E.yaw = s_yaw + F.left; E.pitch = about(-0.12f, 0.02f); see(WAY, 0.9f); runsWay(E.yaw, 0.6f, 1); if (chance() < 0.5f) tap(0x4000, 0.1f); } }
        break;
    }
}
void fightEnds() { s_held &= ~0xE00u; F.target = 0; F.kind = Fight::MOVE; F.piece = 0; }

/* ---- the actions */
int roll(const std::string& name, int pictures)
{
    const char* dir = getenv("PS3_PC_FILM_DIR");
    if (!dir || !*dir) return 1;
    char f[600]; snprintf(f, sizeof f, "%s%s.raw", dir, name.c_str());
    return vk_film_roll(f, pictures > 0 ? pictures : 7200);
}
bool act(const Line& l, double t, bool fresh)                   /* true: done */
{
    const float* v = l.v; const std::string& w = l.what; static double s_a; static int s_n; static float s_b;
    if (w == "at") {
        static bool left;
        if (fresh) { char p[96]; snprintf(p, sizeof p, "%.0f,%.0f,%.0f,%.0f", (double)v[0], (double)v[1], (double)v[2], (double)v[3]); test_story_ask("", p); left = false; s_goes = s_goesWay = false; s_held = 0; E.mode = REST; s_a = 0; }
        const float d = hypotf(s_me.x - v[0], s_me.y - v[1]);
        if (!left && d < 600) { left = true; s_a = t; }
        return (left && t - s_a > (double)(l.n > 4 ? v[4] : 1.2f)) || t > 40;
    }
    if (w == "meet") {                                          /* beside the gang nearest to him: between its nearest two, if they are close together */
        static bool left; static V3 there;
        if (fresh) {
            uint32_t one = 0, two = 0; float a = l.n > 1 ? v[1] : 12000, b = 2600; left = false;
            for (int cls = FIRST_BODY; cls <= LAST_BODY; cls++) if (cls != HERO) each(cls, [&](uint32_t x) { const float d = apart(placeOf(x), s_me); if (foe(x) && d < a) { a = d; one = x; } });
            if (!one) { fprintf(stderr, "[film] meet: nobody\n"); return true; }
            const V3 p = placeOf(one);
            for (int cls = FIRST_BODY; cls <= LAST_BODY; cls++) if (cls != HERO) each(cls, [&](uint32_t x) { const float d = apart(placeOf(x), p); if (x != one && foe(x) && d < b) { b = d; two = x; } });
            const V3 q = two ? placeOf(two) : s_me; const float to = atan2f(q.y - p.y, q.x - p.x), far = two ? fminf(b * 0.5f, v[0]) : v[0];
            there = { p.x + far * cosf(to), p.y + far * sinf(to), p.z + (l.n > 2 ? v[2] : 60) };
            fprintf(stderr, "[film] meet: %08X at %.0f %.0f %.0f, %s\n", one, (double)p.x, (double)p.y, (double)p.z, two ? "two of them" : "alone");
            char at[96]; snprintf(at, sizeof at, "%.0f,%.0f,%.0f,%.0f", (double)there.x, (double)there.y, (double)there.z, (double)((to + kPi) / kRad)); test_story_ask("", at);
            s_goes = s_goesWay = false; s_held = 0; E.mode = REST; s_a = 0;
        }
        if (!left && hypotf(s_me.x - there.x, s_me.y - there.y) < 600) { left = true; s_a = t; }
        return (left && t - s_a > 0.25) || t > 40;
    }
    if (w == "view") { E.mode = ANGLE; if (fresh) { E.yaw = v[0] * kRad; E.pitch = v[1] * kRad; see(ANGLE, 0.5f); E.wait = 0; } return t > (double)(l.n > 2 ? v[2] : 0.8f); }
    if (w == "run") {
        if (fresh) { s_goal = { v[0], v[1], 0 }; s_near = l.n > 2 && v[2] > 0 ? v[2] : 250; s_push = l.n > 3 ? v[3] : 1; s_goes = true; s_goesWay = false; if (E.mode != POINT || E.settled > 0) { if (E.mode != WAY) see(WAY, 1); E.pitch = about(-0.16f, -0.06f); } }
        if (E.mode != WAY && E.settled > 0.35f) { see(WAY, 1); E.pitch = -0.1f; }
        return !s_goes || t > 25;
    }
    if (w == "charge") {                                        /* he goes to the nearest enemy himself; near = there (cm), far = as far as he looks for one */
        const float close = l.n ? v[0] : 1500, far = l.n > 1 ? v[1] : 12000;
        if (fresh) { s_a = -1; s_n = 0; if (E.mode != WAY) see(WAY, 1); E.pitch = -0.1f; }
        if (t - s_a > 0.5) {
            uint32_t one = 0; float best = far; s_a = t;
            for (int cls = FIRST_BODY; cls <= LAST_BODY; cls++) if (cls != HERO) each(cls, [&](uint32_t x) { const V3 p = placeOf(x); const float d = apart(p, s_me) + 1.5f * fabsf(p.z - s_me.z); if (foe(x) && d < best) { best = d; one = x; } });
            if (one) {
                const V3 p = placeOf(one); if (E.mode == WAY) E.yaw = atan2f(p.y - s_me.y, p.x - s_me.x); s_goal = { p.x, p.y, 0 }; s_near = 200; s_push = 1; s_goes = true; s_goesWay = false;
                if (!s_n++) fprintf(stderr, "[film] charge: %08X, %.0f away\n", one, (double)apart(p, s_me));
                if (apart(p, s_me) < close) return true;
            } else if (t > 4) { fprintf(stderr, "[film] charge: nobody\n"); return true; }
        }
        return t > (double)(l.n > 2 ? v[2] : 20);
    }
    if (w == "way") { if (fresh) { runsWay(v[0] * kRad, v[1], l.n > 2 ? v[2] : 1); see(WAY, 1); E.yaw = v[0] * kRad; E.pitch = about(-0.14f, -0.06f); } return t > (double)v[1]; }
    if (w == "stop") { s_goes = s_goesWay = false; return true; }
    if (w == "jump") { if (fresh) tap(0x4000, l.n ? v[0] : about(0.10f, 0.18f)); return t > 0.12; }
    if (w == "leap") {                                          /* phase 0 on the ground, 1 up, 2 the glide */
        if (fresh) { tap(0x4000, about(0.13f, 0.2f)); s_n = 0; s_b = l.n > 1 ? v[1] : 0; }
        if (!s_n && s_air == 1 && t > 0.1) s_n = 1;
        if (s_n == 1 && (s_b > 0 ? t > (double)s_b : s_speed.z < 60)) { s_n = 2; s_a = t; s_held |= 0x800; }
        if (!s_goes) runsWay(E.mode == WAY ? E.yaw : s_yaw, 0.3f, 1);      /* the thumb stays forward */
        const bool over = (s_n && s_air != 1 && t > 0.35) || (s_n == 2 && t - s_a > (double)(l.n ? v[0] : 2)) || t > 8 || (!s_n && t > 0.7);
        if (over) s_held &= ~0x800u;
        return over;
    }
    if (w == "ride") {
        if (fresh) { see(WAY, 1.1f); s_goes = false; s_b = 0; }
        const float fast = hypotf(s_speed.x, s_speed.y), a = fast > 150 ? atan2f(s_speed.y, s_speed.x) : s_yaw;
        if (l.n < 2 || v[1] > 0) runsWay(a, 0.3f, l.n > 1 ? v[1] : 1); else s_goesWay = false;
        E.yaw = a; E.pitch = within(atan2f(s_speed.z, fmaxf(fast, 300)) * 0.6f - 0.13f, -0.5f, 0.2f);
        s_blocked = 0;
        return t > (double)v[0];
    }
    if (w == "train") {                                         /* on the roof of a train that goes: from car to car towards its front, then he stands and lets it carry him */
        if (fresh) { see(WAY, 1); s_goes = false; }
        const float fast = hypotf(s_speed.x, s_speed.y), a = fast > 300 ? atan2f(s_speed.y, s_speed.x) : s_yaw;
        V3 to{}; float best = 1e9f;
        each(66, [&](uint32_t x) { const V3 p = placeOf(x); const float on = (p.x - s_me.x) * cosf(a) + (p.y - s_me.y) * sinf(a), side = fabsf((p.y - s_me.y) * cosf(a) - (p.x - s_me.x) * sinf(a)); if (on > 500 && on < 3900 && side < 1500 && fabsf(p.z - s_me.z) < 700 && on < best) { best = on; to = p; } });
        E.yaw = a; E.pitch = -0.11f; s_blocked = 0;
        uint32_t under = 0; float close = 1500;                 /* hanging on its side: a moment of that, then up */
        each(66, [&](uint32_t x) { const float d = apart(placeOf(x), s_me); if (d < close) { close = d; under = x; } });
        if (fresh) s_b = 0;
        if (under && s_air != 1 && s_me.z - placeOf(under).z < 260) { s_b += s_dt; if (s_b > 1.7f) { tap(0x4000, 0.12f); s_b = 0.9f; } } else s_b = 0;
        if (best < 1e8f) { const float d = atan2f(to.y - s_me.y, to.x - s_me.x); runsWay(d, 0.3f, 1); E.yaw = a + 0.5f * wrap(d - a); } else s_goesWay = false;
        return t > (double)v[0];
    }
    if (w == "fight") { fight(l.n > 1 ? v[1] : 4500); if (t > (double)v[0]) { fightEnds(); return true; } return false; }
    if (w == "shoot") {
        if (fresh) { s_n = 0; s_a = 0.05; }
        if (t >= s_a && s_n < (int)v[0]) { s_n++; tap(0x800, about(0.045f, 0.075f)); s_a = t + (double)((l.n > 1 ? v[1] : 0.2f) * about(0.75f, 1.35f)); }
        return s_n >= (int)v[0] && t >= s_a;
    }
    if (w == "look") { if (fresh) { E.to = { v[0], v[1], v[2] }; see(POINT, l.n > 3 ? v[3] : 1); } return E.settled > 0.03f || t > 4; }
    if (w == "turn") { if (fresh) { E.yaw = v[0] * kRad; E.pitch = v[1] * kRad; see(ANGLE, l.n > 2 ? v[2] : 1); } return E.settled > 0.03f || t > 5; }
    if (w == "glance") { E.side = v[0] * kRad; E.up = v[1] * kRad; E.glance = v[2]; return true; }
    if (w == "press") { if (fresh) { s_b = l.n ? v[0] : about(0.06f, 0.11f); tap(button(l.word), s_b); } return t > (double)s_b; }
    if (w == "hold") { s_held |= button(l.word); return true; }
    if (w == "free") { s_held &= ~button(l.word); return true; }
    if (w == "wait") { if (fresh) s_b = v[0] + (l.n > 1 ? v[1] * chance() : 0); return t >= (double)s_b; }
    if (w == "until") { const bool is = l.word == "air" ? s_air == 1 : s_air != 1; return (is && t > 0.08) || t > (double)(l.n ? v[0] : 6); }
    if (w == "style") { s_hop = v[0]; return true; }
    if (w == "roll") return roll(l.word, (int)v[0]) || t > 4;
    if (w == "cut") { vk_film_cut(); return true; }
    if (w == "set") {
        std::string k = l.word; const size_t gap = k.find(' ');
        if (gap != std::string::npos) ps3_setting_apply(k.substr(0, gap).c_str(), k.substr(gap + 1).c_str());
        return true;
    }
    if (w == "menu") { vk_overlay_script_add(l.word.c_str()); return true; }
    if (w == "seed") { s_rand = 0x2545F491u ^ (uint32_t)v[0] * 0x9E3779B9u; return true; }
    if (w == "who") { who(l.n ? v[0] : 6000); return true; }
    if (w == "dump") {                                          /* everything that has a place: a map of the town */
        const char* dir = getenv("PS3_PC_FILM_DIR"); FILE* f = dir ? fopen((std::string(dir) + l.word + ".tsv").c_str(), "wb") : nullptr;
        for (int cls = 4; f && cls <= 104; cls++) each(cls, [&](uint32_t t) { const V3 p = placeOf(t); fprintf(f, "%d\t%08X\t%u\t%.0f\t%.0f\t%.0f\n", cls, t, nameOf(t), (double)p.x, (double)p.y, (double)p.z); });
        if (f) fclose(f);
        return true;
    }
    if (w == "mem") {                                           /* the game's memory from .. to (kilobytes), to look things up in */
        const char* dir = getenv("PS3_PC_FILM_DIR"); FILE* f = dir ? fopen((std::string(dir) + l.word + ".mem").c_str(), "wb") : nullptr;
        for (uint32_t at = (uint32_t)v[0] * 1024u, to = (uint32_t)v[1] * 1024u; f && at < to; at += 4) { const uint32_t x = vm_read32(at); const unsigned char b[4] = { (unsigned char)(x >> 24), (unsigned char)(x >> 16), (unsigned char)(x >> 8), (unsigned char)x }; fwrite(b, 1, 4, f); }
        if (f) fclose(f);
        return true;
    }
    if (w == "poke") { const uint32_t at = (uint32_t)strtoul(l.word.c_str() + 1, nullptr, 16); if (address(at)) vm_write32(at, (uint32_t)v[0]); return true; }      /* poke x<address> <number> */
    if (w == "things") { things((int)v[0], l.n > 1 ? v[1] : 1e9f); return true; }
    if (w != "say") fprintf(stderr, "[film] not known: %s\n", w.c_str());
    return true;
}

/* PS3_FILM_PLAYER_HITS=<0 .. 1>: this share of the hits on him comes through; the others were dodged */
ppu_hook_fn s_hurtBefore; float s_hits = 1;
void hurt(ppu_context* c, ppu_hook_body body)
{
    if (s_t > 0 && (uint32_t)c->gpr[3] == word(kLists + 8 * HERO) && chance() >= s_hits) { c->gpr[3] = 0; return; }
    if (s_hurtBefore) s_hurtBefore(c, body); else ppu_hook_call(c, body);
}
void frame(ppu_context* c, ppu_hook_body body)
{
    if (s_before) s_before(c, body); else ppu_hook_call(c, body);
    static uint32_t s_ticks; static V3 s_was; static double s_began, s_told; static double s_stood;
    const uint32_t ticks = vm_read32(kClock + 4), hero = word(kLists + 8 * HERO);
    const float dt = (float)(int32_t)(ticks - s_ticks) / 1440.0f; s_ticks = ticks;
    const bool begins = s_at < s_lines.size() && (s_lines[s_at].what == "at" || s_lines[s_at].what == "meet");
    if (!vm_read32(kPlayTimes + 0) && !vm_read32(kPlayTimes + 4) && !vm_read32(kPlayTimes + 8)) return;
    if (!address(hero) || vm_read32(kChanges) || !(dt > 0 && dt < 0.5f)) { g_film_buttons = 0; g_gun_show_stick = -1; if (!begins) s_dt = 0; return; }
    s_dt = fminf(dt, 0.05f); s_t += (double)s_dt;
    s_me = placeOf(hero);
    const V3 v = { (s_me.x - s_was.x) / dt, (s_me.y - s_was.y) / dt, (s_me.z - s_was.z) / dt }; s_was = s_me;
    if (fabsf(v.x) + fabsf(v.y) + fabsf(v.z) < 9000) { const float k = 1 - expf(-s_dt / 0.06f); s_speed.x += (v.x - s_speed.x) * k; s_speed.y += (v.y - s_speed.y) * k; s_speed.z += (v.z - s_speed.z) * k; }
    s_fast = hypotf(s_speed.x, s_speed.y);
    s_air = 0;
    for (uint32_t i = 0; i < 3 && !s_air; i++) {
        uint32_t part = word(word(hero + PARTS + 4 * i) + FIRST_PART);
        for (int n = 0; address(part) && n < 64; n++, part = word(part + NEXT_PART)) if (word(part) == kFlight) { const int is = (int)word(part + FLIES); s_air = is == 1 ? 1 : is == 2 ? 2 : -1; break; }
    }
    if (!s_stood) s_stood = s_t;
    if (s_t - s_stood < 1.0) return;                            /* the world has to stand first */
    if (s_tapFor > 0) s_tapFor -= s_dt; else s_tap = 0;
    for (int guard = 0; s_at < s_lines.size() && guard < 30; guard++) {
        const Line& l = s_lines[s_at]; const bool fresh = s_new;
        if (fresh) { s_began = s_t; s_new = false; fprintf(stderr, "[film] ms %llu, %.2f s: %s %s%.0f %.0f %.0f (at %.0f %.0f %.0f, %.0f cm/s, %d)\n", ps3_ms_now(), s_t, l.what.c_str(), l.word.empty() ? "" : (l.word + " ").c_str(),
                                                            (double)l.v[0], (double)l.v[1], (double)l.v[2], (double)s_me.x, (double)s_me.y, (double)s_me.z, (double)s_fast, s_air); }
        const bool done = act(l, s_t - s_began, fresh);
        if (!done && !l.along) break;
        s_at++; s_new = true;
    }
    feet();
    g_film_buttons = s_held | s_tap;
    if (s_log && s_t - s_told > 0.2) {
        s_told = s_t;
        fprintf(stderr, "[film] %.2f at %.0f %.0f %.0f, %.0f cm/s, up %.0f, air %d, view %.0f %.0f, buttons %04X\n", s_t, (double)s_me.x, (double)s_me.y, (double)s_me.z, (double)s_fast, (double)s_speed.z, s_air,
                (double)(s_yaw / kRad), (double)(s_pitch / kRad), (unsigned)g_film_buttons);
    }
}

}   /* namespace */

bool film_player_on(void) { return s_on; }

/* mouse_camera.cpp, once a picture, for the camera that is shown: by how much he turns it, radians (left and up are +) */
void film_player_look(uint32_t view, float* yaw, float* pitch)
{
    const V3 ahead = { number(view + V_MATRIX + 12), number(view + V_MATRIX + 28), number(view + V_MATRIX + 44) };       /* (place - eye) -> clip w: how far ahead */
    s_eye = { number(view + V_EYE), number(view + V_EYE + 4), number(view + V_EYE + 8) };
    s_yaw = atan2f(ahead.y, ahead.x); s_pitch = atan2f(ahead.z, hypotf(ahead.x, ahead.y)); s_sees = true;
    eyes(yaw, pitch);
}

void film_player_init(void)
{
    const char* file = getenv("PS3_FILM_PLAYER");
    FILE* f = file && *file ? fopen(file, "rb") : nullptr;
    if (!f) return;
    char text[512];
    while (fgets(text, sizeof text, f)) {
        char* p = text + strspn(text, " \t"); Line l;
        if (*p == '&') { l.along = true; p++; p += strspn(p, " \t"); }
        if (*p == '#' || *p == ';' || *p == '\r' || *p == '\n' || !*p) continue;
        const size_t n = strcspn(p, " \t\r\n"); l.what.assign(p, n); p += n; p += strspn(p, " \t");
        if (l.what == "set" || l.what == "say") l.word.assign(p, strcspn(p, "\r\n"));
        else {
            if (l.what == "style") p += strcspn(p, " \t\r\n");
            if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z')) { const size_t k = strcspn(p, " \t\r\n"); l.word.assign(p, k); p += k; }
            for (char* end; l.n < 6; p = end) { const float x = strtof(p, &end); if (end == p || !std::isfinite(x)) break; l.v[l.n++] = x; }
        }
        s_lines.push_back(l);
    }
    fclose(f);
    if (!ppu_hook_exists(kStep)) { fprintf(stderr, "[film] no hook slot at %08X: not used\n", kStep); return; }
    const char* e = getenv("PS3_FILM_PLAYER_LOG"); s_log = e && *e == '1';
    test_story_init(true);
    s_before = ppu_hook_get(kStep); ppu_hook_set(kStep, frame);
    if ((e = getenv("PS3_FILM_PLAYER_HITS")) && *e && ppu_hook_exists(EA(0x00127CB0))) { s_hits = strtof(e, nullptr); s_hurtBefore = ppu_hook_get(EA(0x00127CB0)); ppu_hook_set(EA(0x00127CB0), hurt); }
    s_on = true;
    fprintf(stderr, "[film] NOT FOR PLAY: somebody plays, %u actions\n", (unsigned)s_lines.size());
}
