/* inf1_shadowcache.c -- the far part of the sun's shadow map stays in video memory (PS3_PC_SHADOW_CACHE).
 * Title knowledge for inFAMOUS, BCUS98119 disc 1.00. What the game does is in docs/SHADOWS.md.
 *
 * The game draws its sun cascades from nothing in every frame, one after the other into one 1024x1024 depth map, each read
 * right after it was drawn. The far one (30 - 200 m) is three quarters of all casters. Here it is drawn 30 times a second at
 * most. In the frames between, its map comes from the draw engine ([shcache] in rsx_draw_engine.c, shared with the other title;
 * the idea is that of inf2_shadowcache.c), and nothing is done for its casters:
 *
 *   not done for a kept map                                  where
 *   every moving object asks whether it is in the view       main thread, 0x114F60 for each entry of scene+0xB800
 *   scene walk, a job (205) for each cell                    0x251490 -> 0x338680
 *   draw lists, jobs (220) for each material                 0x0B0ED0 -> 0x298A50
 *   hidden parts, six jobs (211)                             0x0B2468 -> 0x2A49A0
 *   the wait for these, and patching their lists in          0x0B20D0 (it only looks at views that were kicked)
 *   geometry jobs (202) of characters in the map             0x14D858, called while a view's lists are written
 *   the draws
 *   still done: the box (0x257790, needed to see how far the camera moved), the readers' matrix, the pass without casters.
 *
 * All but the last two are inside one call, 0x2541E8. The game leaves it out itself for a cascade nobody can see, so a view
 * that was not kicked is nothing new to those who come after it. Nothing is kept of the lists: the call in a frame that draws
 * the map does the whole work, so its list is complete.
 *
 * With the still maps (inf1_shadowstill.c, whose hooks come first) a frame that draws the map lays the still casters and draws what
 * moves on top, as without this file; the copy its readers get is kept, and in the frames between neither is done.
 *
 * Hooks (titles/BCUS98119.hooks.txt), in the order a frame reaches them:
 *   0x257790  fits a cascade's box: r3 view, r4 light, r5 the camera's view. Calls the next one if there is something to see.
 *   0x255D70  makes the readers' matrix (view+0xA10) from the light's matrix and the camera's position: r3 view. The decision
 *             falls at its start. The matrix is relative to the camera, so a kept map needs it made anew from its own matrix.
 *   0x2541E8  kicks a shadow view: r3 scene, r4 view, r5 light
 *   0x253CF8  the pass, after the clear: viewport and the casters' lists: r3 view. A marker word goes in front of them.
 *
 * What a kept map must have: the game clears and draws only inside the receivers' bounds, and lists only casters inside the outline
 * of the camera's view as seen from the sun. Both are opened by a margin when a map is made that is to be kept, as wide as
 * the camera's movement asks for. It is used as long as no corner of the camera's view has moved further over the map than that, and
 * the receivers are not over the map's border. A camera that moves faster than the widest margin gets the game's own frames.
 * Nothing here compares command words or lists: numbers in them that change every frame do not matter.
 *
 *   PS3_PC_SHADOW_FAR_HZ=<n>        drawn n times a second at most (30, as on the PS3; with "Far shadow detail: Reduced", PS3RECOMP_SHADOW_LOD
 *                                   above 1, 20). Below about 1.6 n pictures a second it is drawn in every one. 0: in every picture
 *   PS3_PC_SHADOW_CACHE=<n>         0 or 1: off, all of this file. From 2 on: every n-th frame at most, whatever the time (for tests)
 *   PS3_PC_SHADOW_CACHE_TEXELS=<t>  the widest margin, in texels of the 1024 map (64; every n-th frame: 24; one is 38 cm)
 *   PS3_PC_SHADOW_CACHE_KICK=1      to find a fault: the casters are listed and drawn as ever, only the readers get the kept map
 *   PS3_PC_SHADOW_CACHE_LOG=<0|1|2> a line every ten seconds (1); 2: the draw engine's events too
 *   PS3_PC_SHADOW_CACHE_FAULTS=<n>  after n frames without their map no reuse for a while (5) */
#include "../../include/ps3emu/ps3_edition.h"
#include "../../runtime/ppu/ppu_context.h"
#include "../../include/ps3emu/ppu_hooks.h"
#include "../../include/ps3emu/pc_stats.h"
#include "../../include/ps3emu/ps3_settings.h"
#include "inf1_shadow_hold.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32                       /* (by hand: windows.h takes the names far, near and POINTS) */
__declspec(dllimport) int __stdcall QueryPerformanceCounter(int64_t*);
__declspec(dllimport) int __stdcall QueryPerformanceFrequency(int64_t*);
#endif

extern uint8_t* vm_base;
void ppu_lean_st32(uint32_t ea, uint32_t v);                        /* a store of the game's */
void ps3_indirect_call_to(ppu_context* ctx, uint32_t addr);

/* what the draw engine did with the markers */
extern volatile uint32_t g_shc_saves, g_shc_pins, g_shc_save_miss, g_shc_restores, g_shc_restore_hits, g_shc_restore_miss,
    g_shc_broken;

static inline int gok(uint32_t ea) { return ea >= 0x10000u && ea < 0xC0000000u; }
static inline uint32_t g32(uint32_t ea) { uint32_t v; memcpy(&v, vm_base + ea, 4); return __builtin_bswap32(v); }
static inline float gf(uint32_t ea) { const uint32_t v = g32(ea); float f; memcpy(&f, &v, 4); return f; }
static inline void pf(uint32_t ea, float f) { uint32_t v; memcpy(&v, &f, 4); ppu_lean_st32(ea, v); }

#define H_FIT        EA(0x00257790)
#define H_MATRIX     EA(0x00255D70)
#define H_KICK       EA(0x002541E8)
#define H_PASS       EA(0x00253CF8)
#define F_ROOM       EA(0x003AA4C0)         /* makes room in the command buffer: r3 buffer, r4 words */
#define COMMANDS     EA(0x009689A4)         /* -> the command buffer {begin, end, now, ..} */
#define SETTINGS     EA(0x00789954)         /* {float how far the shadows go, cascades, texels} */
#define SCENE_MOVING EA(0x00914E04)         /* scene 0x909600 +0xB804: how many moving objects ask each shadow view */
enum {

    /* a light */
    L_KIND = 0x14,                  /* -> its description: +0xC4 0 = the sun's kind, +0x154 2 = no shadow, 3 = a blurred map */
    L_OWN_LIST = 0x27D,             /* it has a caster list of its own */
    /* a view */
    V_EYE = 0x170,                  /* the camera's position */
    V_FIT = 0x130, V_FIT_END = 0x200,   /* what the fit writes: world -> map, its origin, a copy, the inverse */
    V_CLIP = 0x180,                 /* a camera's view: relative to its position -> clip space (row vector times matrix) */
    V_FLAGS = 0x284,                /* 2 = a cascade */
    V_PLANES = 0x80C,               /* {array, count} of 32 byte nodes, the plane first: inside when n.p >= d */
    V_LISTS = 0x384,                /* {array, count} of the groups of things to draw */
    V_JOBS = 0x700,                 /* {array, count}: 80 bytes a draw list job, +0x18 the draws it made */
    V_WALKS = 0x8A8,                /* scene walk jobs of the last kick */
    V_BOUNDS = 0xA50,               /* the receivers in the map, -1..1: {x0, y0, z0, -}, {x1, y1, z1, -} */
    V_CASCADE = 0xA74,
    HIDDEN_PARTS_JOBS = 6,

    /* count-0 method headers, nothing to the graphics chip; cellGcmSys.c hands them to the draw engine */
    MARK_KEEP = 0x00001FF0,         /* the copy of this map that its readers get is kept */
    MARK_SERVE = 0x00001FF4,        /* until its next clear the map's readers get the kept copy */

    SETTLE = 10,                    /* frames a new light, view or camera is left alone */
    WAIT = 120,                     /* and frames after the draw engine did not have the map */
    EDGE = 4,                       /* texels the receivers may reach over the kept map's border (1.5 m, 200 m away) */
    POINTS = 5
};
enum { NOTHING, DRAWN, KEPT };
enum { W_AGE, W_MOVED, W_FAST, W_EDGE, W_SUN, W_NEW, W_NO_MAP, W_WAIT, W_PLAIN, W_SLOW, W_COUNT };
static const char* const kWhy[W_COUNT] = { "age", "camera moved", "camera too fast", "edge of the map", "sun turned", "new light, view or camera", "no map", "waits after a fault",
                                           "a shape this file does not know", "no more pictures than maps" };

typedef struct { float eye[3], p[POINTS][3]; } sight;      /* the camera's view: its position and the four corners at the far end */
typedef struct { float x[3], y[3], sx, sy, tx, ty; } sun_map;   /* the map's two directions: -1..1 for each unit of the world, their lengths; its origin */

static struct {
    int period, log, max_faults, kick; float texels;        /* period: 0 = by the clock */
    hold_clock clock; double now, drawn_s;                  /* seconds: this picture, the one the map was drawn in */
    ppu_hook_fn was[4];
    uint32_t fit_view, fit_light, fit_camera;               /* the far cascade 0x257790 is at work on, else 0 */
    /* the map */
    uint32_t view, light, camera;
    int fresh, have, decision, passes, age;                 /* age: frames since it was drawn, this one included */
    uint64_t drawn_at;                                      /* the same on the screen's count, for a light that was away for a while */
    int uncounted;                                          /* the view was kicked, casters and jobs are still those of the kick before */
    float margin;                                           /* texels it was opened by */
    uint8_t fit[V_FIT_END - V_FIT];
    sun_map sun;
    sight at, last;                                         /* the camera when it was drawn, and in the last frame */
    int have_last;
    uint32_t casters, jobs;                                 /* of its last kick */
    /* the draw engine's answers */
    uint32_t seen_miss, seen_lost, seen_broken;
    int wait, faults, counted, rests; uint32_t good; time_t rest_until;
    /* the log */
    uint64_t frames, drawn, kept, why[W_COUNT], unmarked, no_casters, no_jobs, sum_listed, n_listed; double moved, opened; uint64_t n_moved; float moved_max;
    time_t said;
} S;
static uint64_t *s_views, *s_casters, *s_jobs, *s_objects, *s_draws, *s_listed, *s_started;

/* maps a second; the menu's thread writes it */
static double s_hz = 30.0;
static double by_reduced(void) { char b[16]; const char* e = ps3_setting_read("PS3RECOMP_SHADOW_LOD", b, sizeof b); return e && atof(e) > 1.0 ? 20.0 : 30.0; }
static int hz_apply(const char* v)
{
    double hz = v && *v ? atof(v) : by_reduced();
    if (!(hz >= 1.0)) hz = 0.0;
    __atomic_store(&s_hz, &hz, __ATOMIC_RELAXED);
    return 1;
}
static int reduced_apply(const char* v)                     /* (a rate of the player's own stays) */
{
    char b[16]; const char* e = ps3_setting_read("PS3_PC_SHADOW_FAR_HZ", b, sizeof b);
    if (e && *e) return 1;
    double hz = v && atof(v) > 1.0 ? 20.0 : 30.0;
    __atomic_store(&s_hz, &hz, __ATOMIC_RELAXED);
    return 1;
}
#ifdef SHADOW_HOLD_TEST
double shadow_hold_test_seconds(void);
#endif
double inf1_shadow_seconds(void)                       /* a steady clock (inf1_shadowstill.c asks it, too) */
{
#ifdef SHADOW_HOLD_TEST
    return shadow_hold_test_seconds();
#elif defined(_WIN32)
    static double f;
    int64_t c;
    if (f == 0.0) { QueryPerformanceFrequency(&c); f = 1.0 / (double)c; }
    QueryPerformanceCounter(&c);
    return (double)c * f;
#else
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + 1e-9 * (double)t.tv_nsec;
#endif
}

static void go_on(int h, ppu_context* c, ppu_hook_body body) { if (S.was[h]) S.was[h](c, body); else ppu_hook_call(c, body); }

/* ---- the camera over the map ---- */

static float dot3(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

static int see(uint32_t camera, sight* s)
{
    float m[16];
    for (int i = 0; i < 16; i++) { m[i] = gf(camera + V_CLIP + 4u * (uint32_t)i); if (!isfinite(m[i])) return 0; }
    for (int i = 0; i < 3; i++) { s->eye[i] = gf(camera + V_EYE + 4u * (uint32_t)i); if (!isfinite(s->eye[i])) return 0; }
    const float x[3] = { m[0], m[4], m[8] }, y[3] = { m[1], m[5], m[9] }, w[3] = { m[3], m[7], m[11] };
    const float xx = dot3(x, x), yy = dot3(y, y), ww = dot3(w, w), far = gf(SETTINGS);
    /* a perspective view round its own position, else its corners are not what is worked out here */
    if (!(xx > 1e-4f) || !(yy > 1e-4f) || !(ww > 0.9f && ww < 1.1f) || !(far > 1e3f && far < 1e6f)) return 0;
    if (fabsf(m[12]) > 1e-2f || fabsf(m[13]) > 1e-2f || fabsf(m[15]) > 1e-2f) return 0;
    for (int k = 0; k < 3; k++) {
        const float f = w[k] / ww, r = x[k] / xx, u = y[k] / yy;
        s->p[0][k] = s->eye[k] + far * (f - r - u);
        s->p[1][k] = s->eye[k] + far * (f + r - u);
        s->p[2][k] = s->eye[k] + far * (f - r + u);
        s->p[3][k] = s->eye[k] + far * (f + r + u);
        s->p[4][k] = s->eye[k];
    }
    return 1;
}

/* a parallel map (the game also has a perspective one, for the figure near the camera) */
static int plain_map(uint32_t view, sun_map* s)
{
    float m[16];
    for (int i = 0; i < 16; i++) { m[i] = gf(view + V_FIT + 4u * (uint32_t)i); if (!isfinite(m[i])) return 0; }
    if (fabsf(m[3]) > 1e-7f || fabsf(m[7]) > 1e-7f || fabsf(m[11]) > 1e-7f || fabsf(m[15] - 1.f) > 1e-5f) return 0;
    for (int k = 0; k < 3; k++) { s->x[k] = m[4 * k]; s->y[k] = m[4 * k + 1]; }
    s->tx = m[12]; s->ty = m[13];
    s->sx = sqrtf(dot3(s->x, s->x)); s->sy = sqrtf(dot3(s->y, s->y));
    return s->sx > 1e-7f && s->sx < 1e-2f && s->sy > 1e-7f && s->sy < 1e-2f;
}

/* how far the camera's view has moved over the map, in texels of 1024: its corner that moved most. Everything the cascade
 * shows lies between these five points, so nothing of it has moved further */
static float moved(const sun_map* s, const sight* a, const sight* b)
{
    float most = 0.f;
    for (int i = 0; i < POINTS; i++) {
        const float d[3] = { b->p[i][0] - a->p[i][0], b->p[i][1] - a->p[i][1], b->p[i][2] - a->p[i][2] };
        const float x = dot3(d, s->x), y = dot3(d, s->y), t = 512.f * sqrtf(x * x + y * y);
        if (!(t <= most)) most = t;                         /* (not a number: most of all) */
    }
    return most;
}
/* the same for the sun: how far a shadow 200 m long would end from where it ended */
static float turned(const sun_map* a, const sun_map* b)
{
    float dx = 0.f, dy = 0.f;
    for (int k = 0; k < 3; k++) {
        const float x = b->x[k] / b->sx - a->x[k] / a->sx, y = b->y[k] / b->sy - a->y[k] / a->sy;
        dx += x * x; dy += y * y;
    }
    return 512.f * gf(SETTINGS) * sqrtf(dx > dy ? dx : dy) * (a->sx > a->sy ? a->sx : a->sy);
}

/* How many texels the receivers of this frame (their bounds in this frame's map) reach over the border of the kept map.
 * Outside a map everything counts as lit. Both maps have the same directions (else the sun has turned) */
static float over_edge(uint32_t view, const sun_map* now, const sun_map* kept)
{
    float most = 0.f;
    for (int k = 0; k < 2; k++) {
        const float t = k ? now->ty : now->tx, u = k ? kept->ty : kept->tx, f = k ? kept->sy / now->sy : kept->sx / now->sx;
        const float a = (gf(view + V_BOUNDS + 4u * (uint32_t)k) - t) * f + u, b = (gf(view + V_BOUNDS + 16u + 4u * (uint32_t)k) - t) * f + u;
        const float o = 512.f * (-1.f - a > b - 1.f ? -1.f - a : b - 1.f);
        if (!(o <= most)) most = o;
    }
    return most;
}

/* Opens the receivers' bounds and the outline by so many texels. 0: they are not what this file takes them for, nothing changed */
static int open_up(uint32_t view, const sun_map* s, const sight* at, float texels)
{
    const uint32_t nodes = g32(view + V_PLANES), n = g32(view + V_PLANES + 4u);
    float middle[3], b[4];
    if (!gok(nodes) || n < 3u || n > 64u) return 0;
    /* the middle of the five points is well inside the camera's view: inside every plane, or the planes mean something else */
    for (int k = 0; k < 3; k++) middle[k] = 0.2f * (at->p[0][k] + at->p[1][k] + at->p[2][k] + at->p[3][k] + at->p[4][k]);
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t e = nodes + 32u * i;
        const float q[3] = { gf(e), gf(e + 4u), gf(e + 8u) };
        if (!(dot3(q, middle) >= gf(e + 12u)) || !(dot3(q, q) > 0.f)) return 0;
    }
    for (int k = 0; k < 2; k++) {
        b[k] = gf(view + V_BOUNDS + 4u * (uint32_t)k); b[2 + k] = gf(view + V_BOUNDS + 16u + 4u * (uint32_t)k);
        if (!(b[k] <= b[2 + k]) || !(b[k] > -16.f) || !(b[2 + k] < 16.f)) return 0;
    }
    const float ndc = texels / 512.f, world = ndc / (s->sx < s->sy ? s->sx : s->sy);
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t e = nodes + 32u * i;
        const float q[3] = { gf(e), gf(e + 4u), gf(e + 8u) };
        pf(e + 12u, gf(e + 12u) - world * sqrtf(dot3(q, q)));
    }
    for (int k = 0; k < 2; k++) {       /* (0x253BD8 keeps the scissor inside the map) */
        pf(view + V_BOUNDS + 4u * (uint32_t)k, b[k] - ndc);
        pf(view + V_BOUNDS + 16u + 4u * (uint32_t)k, b[2 + k] + ndc);
    }
    return 1;
}

/* ---- drawn or kept ---- */

static void say(time_t now)
{
    if (S.log <= 0) return;
    if (!S.said) S.said = now;
    if (now - S.said < 10 || !S.frames) return;
    S.said = now;
    char why[256]; int o = 0; why[0] = 0;
    for (int i = 0; i < W_COUNT; i++)
        if (S.why[i] && o < (int)sizeof why) o += snprintf(why + o, sizeof why - (size_t)o, "%s%s %llu", o ? ", " : "", kWhy[i], (unsigned long long)S.why[i]);
    const double k = S.kept ? (double)S.kept : 1.0;
    fprintf(stderr, "[shcache] %llu frames: far shadow map drawn %llu (%s) with %.0f casters each, reused %llu | left out in a reused frame: %.0f casters,"
            " %.0f jobs | camera moved %.1f texels, at most %.1f; margin %.1f | without a marker %llu | engine: kept %u pinned %u"
            " lost %u, served %u (reads %u, misses %u), broken %u\n",
            (unsigned long long)S.frames, (unsigned long long)S.drawn, why,
            S.n_listed ? (double)S.sum_listed / (double)S.n_listed : 0.0, (unsigned long long)S.kept,
            (double)S.no_casters / k, (double)S.no_jobs / k, S.n_moved ? S.moved / (double)S.n_moved : 0.0, (double)S.moved_max,
            S.drawn ? S.opened / (double)S.drawn : 0.0, (unsigned long long)S.unmarked, g_shc_saves, g_shc_pins, g_shc_save_miss,
            g_shc_restores, g_shc_restore_hits, g_shc_restore_miss, g_shc_broken);
    S.frames = S.drawn = S.kept = S.unmarked = S.no_casters = S.no_jobs = S.n_moved = S.sum_listed = S.n_listed = 0;
    S.moved = S.opened = 0.0; S.moved_max = 0.f;
    memset(S.why, 0, sizeof S.why);
}

/* The draw engine runs a frame or two behind: what it could not do stops reuse for a while. A map nobody read (a menu, a
 * load) costs the wait only; a picture that did not get its map is a fault, and too many of them stop reuse for half a minute,
 * each time twice as long, up to eight */
static int engine_says_wait(time_t now)
{
    const uint32_t miss = g_shc_save_miss, lost = g_shc_restore_miss, broken = g_shc_broken;
    const int fault = lost != S.seen_lost || broken != S.seen_broken;
    if (S.wait > 0 && !--S.wait) S.counted = 0;
    if (fault || miss != S.seen_miss) {
        S.seen_miss = miss; S.seen_lost = lost; S.seen_broken = broken;
        S.have = 0; S.wait = WAIT; S.good = 0;
        if (fault && !S.counted) {
            S.counted = 1;
            if (++S.faults >= S.max_faults) {
                const int seconds = 30 << (S.rests < 4 ? S.rests : 4);
                S.rests++; S.faults = S.max_faults - 1; S.rest_until = now + seconds;
                fprintf(stderr, "[shcache] the draw engine did not have the far shadow map too often: drawn every frame for %d s\n", seconds);
            }
        }
    } else if (++S.good >= 3600u) { S.good = 0; if (S.faults > 0) S.faults--; else S.rests = 0; }
    return S.wait > 0 || now < S.rest_until;
}

/* what the last kick of the view came to (a frame later: its jobs are done) */
static void count_kick(void)
{
    if (!S.uncounted) return;
    S.uncounted = 0; S.casters = S.jobs = 0;
    const uint32_t e = g32(S.view + V_JOBS), n = g32(S.view + V_JOBS + 4u);
    if (!gok(e) || n > 4096u) return;
    for (uint32_t i = 0; i < n; i++) S.casters += g32(e + 80u * i + 0x18u);
    S.jobs = n + g32(S.view + V_WALKS) + HIDDEN_PARTS_JOBS;
    pc_stat_add(s_listed, S.casters); pc_stat_add(s_started, S.jobs);
    S.sum_listed += S.casters; S.n_listed++;
}

static void decide(uint32_t view, uint32_t light, uint32_t camera)
{
    const time_t now = time(NULL);
    sight at; sun_map sun;
    int why = -1;
    float step = 0.f, away = 0.f;
    double hz; __atomic_load(&s_hz, &hz, __ATOMIC_RELAXED);
    const int timed = S.period < 2, lasts = timed ? hold_pictures(&S.clock, hz > 0.0 ? hz : 1e9) : S.period;

    if (view != S.view || light != S.light || camera != S.camera) {
        S.view = view; S.light = light; S.camera = camera;
        S.fresh = SETTLE; S.have = S.have_last = 0;
    }
    S.frames++;
    say(now);
    const int wait = engine_says_wait(now);
    const int plain = plain_map(view, &sun) && see(camera, &at);
    if (!plain) { S.have = S.have_last = 0; why = W_PLAIN; }
    else {
        if (S.have_last) step = moved(&sun, &S.last, &at);
        S.last = at; S.have_last = 1;
        if (S.have) {
            away = moved(&S.sun, &S.at, &at);
            S.moved += away; S.n_moved++; if (away > S.moved_max) S.moved_max = away;
        }
        if (S.fresh > 0) { S.fresh--; why = W_NEW; }
        else if (wait) why = W_WAIT;
        else if (timed && !hold_worth(&S.clock, hz)) why = W_SLOW;
        else if (!(step <= S.texels)) why = W_FAST;         /* the next frame could not use the map: no margin, nothing kept */
        else if (!S.have) why = W_NO_MAP;
        else if (timed ? hold_due(&S.clock, hz, S.now, S.drawn_s) : S.age >= S.period || pc_stats_frames() - S.drawn_at > (uint64_t)S.period + 4u) why = W_AGE;
        else if (!(away <= S.margin)) why = W_MOVED;
        else if (!(turned(&S.sun, &sun) <= 2.f)) why = W_SUN;
        else if (!(over_edge(view, &sun, &S.sun) <= EDGE)) why = W_EDGE;
    }
    if (why < 0) {                                          /* kept: its own matrix, before the readers' one is made from it */
        for (uint32_t i = 0; i < sizeof S.fit; i += 4u)
            if (memcmp(vm_base + view + V_FIT + i, S.fit + i, 4)) {
                uint32_t v; memcpy(&v, S.fit + i, 4);
                ppu_lean_st32(view + V_FIT + i, __builtin_bswap32(v));
            }
        S.kept++; S.decision = KEPT;
        return;
    }
    S.why[why]++; S.drawn++;
    pc_stat_add(s_draws, 1);
    S.have = 0;
    if (why == W_PLAIN || why == W_NEW || why == W_WAIT || why == W_FAST || why == W_SLOW) return;    /* the game's own frame */
    /* room for as many frames as the map is to last, if the camera goes on like this, and half as much again */
    float margin = 1.5f * step * (float)(lasts - 1);
    if (!(margin >= 4.f)) margin = 4.f;
    if (margin > S.texels) margin = S.texels;
    memcpy(S.fit, vm_base + view + V_FIT, sizeof S.fit);
    if (!open_up(view, &sun, &at, margin + 2.f)) { S.why[why]--; S.why[W_PLAIN]++; return; }   /* (2: what the readers' filter takes) */
    S.margin = margin; S.opened += margin;
    S.sun = sun; S.at = at; S.age = 0; S.drawn_at = pc_stats_frames(); S.drawn_s = S.now; S.decision = DRAWN;
}

/* the far cascade of a sun with a depth map */
static int is_far(uint32_t view, uint32_t light, uint32_t camera)
{
    if (!gok(view) || !gok(light) || !gok(camera)) return 0;
    const uint32_t kind = g32(light + L_KIND), n = g32(SETTINGS + 4u);
    if (!gok(kind) || g32(kind + 0xC4u) != 0u || g32(kind + 0x154u) == 2u || g32(kind + 0x154u) == 3u) return 0;
    return !vm_base[light + L_OWN_LIST] && n >= 2u && n <= 8u && g32(view + V_FLAGS) == 2u && g32(view + V_CASCADE) == n - 1u;
}

/* the view is the far cascade and its casters are not wanted in this frame (to find a fault they are drawn all the same) */
int inf1_shadowcache_kept(uint32_t view) { return S.decision == KEPT && view == S.view && !S.kick; }

/* ---- the hooks ---- */

static void hook_fit(ppu_context* c, ppu_hook_body body)
{
    const uint32_t view = (uint32_t)c->gpr[3], light = (uint32_t)c->gpr[4], camera = (uint32_t)c->gpr[5];
    if (c->thread_id != 1 || !is_far(view, light, camera)) { go_on(0, c, body); return; }
    if (S.decision == DRAWN && !S.passes) S.have = 0;       /* the last map was never drawn */
    S.decision = NOTHING; S.passes = 0; S.age++;            /* (nobody may see the cascade in this frame: then nothing is decided) */
    S.now = inf1_shadow_seconds(); hold_tick(&S.clock, S.now);
    count_kick();
    S.fit_view = view; S.fit_light = light; S.fit_camera = camera;
    go_on(0, c, body);
    S.fit_view = 0;
}

static void hook_matrix(ppu_context* c, ppu_hook_body body)
{
    if (c->thread_id == 1 && S.fit_view && (uint32_t)c->gpr[3] == S.fit_view) decide(S.fit_view, S.fit_light, S.fit_camera);
    go_on(1, c, body);
}

static void hook_kick(ppu_context* c, ppu_hook_body body)
{
    const uint32_t view = (uint32_t)c->gpr[4];
    if (c->thread_id != 1 || !S.view || view != S.view) { go_on(2, c, body); return; }
    if (S.decision == KEPT) {
        pc_stat_add(s_views, 1);
        if (!S.kick) {
            pc_stat_add(s_casters, S.casters); pc_stat_add(s_jobs, S.jobs); pc_stat_add(s_objects, g32(SCENE_MOVING));
            S.no_casters += S.casters; S.no_jobs += S.jobs;
            return;
        }
    }
    S.uncounted = 1;
    go_on(2, c, body);
}

/* a word into the command buffer. The game's own function is asked for room, as its writers do */
static int mark(ppu_context* c, uint32_t word)
{
    const uint32_t b = g32(COMMANDS);
    if (!gok(b)) return 0;
    if (g32(b + 8u) + 4u > g32(b + 4u)) {
        const uint64_t r2 = c->gpr[2], r3 = c->gpr[3], r4 = c->gpr[4], lr = c->lr;
        c->gpr[3] = b; c->gpr[4] = 1;
        ps3_indirect_call_to(c, F_ROOM);
        c->gpr[2] = r2; c->gpr[3] = r3; c->gpr[4] = r4; c->lr = lr;
        if (g32(b + 8u) + 4u > g32(b + 4u)) return 0;
    }
    const uint32_t at = g32(b + 8u);
    if (!gok(at)) return 0;
    ppu_lean_st32(at, word);
    ppu_lean_st32(b + 8u, at + 4u);
    return 1;
}

/* All lists of the view are empty (they were written in the frame that drew the map, nobody has added to them since). The pass would
 * take every group apart and the next kick would build them again: how many there are, to be hidden from it; else 0 */
static uint32_t empty_groups(uint32_t view)
{
    const uint32_t a = g32(view + V_LISTS), n = g32(view + V_LISTS + 4u);
    if (!gok(a) || !n || n > 4096u) return 0;
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t group = g32(a + 4u * i);
        if (!gok(group)) return 0;
        int left = 4096;
        for (uint32_t l = g32(group + 8u); l; l = g32(l + 8u))
            if (!gok(l) || g32(l + 0x14u) || !--left) return 0;
    }
    return n;
}

static void hook_pass(ppu_context* c, ppu_hook_body body)
{
    const uint32_t view = (uint32_t)c->gpr[3];
    if (c->thread_id != 1 || S.decision == NOTHING || view != S.view) { go_on(3, c, body); return; }
    const int first = !S.passes++;
    if (S.decision == DRAWN) {
        if (first && !(S.have = mark(c, MARK_KEEP))) S.unmarked++;
        go_on(3, c, body);
        return;
    }
    if (S.kick) {                                           /* the draws go to waste: the marker comes behind them */
        go_on(3, c, body);
        if (!mark(c, MARK_SERVE)) { S.unmarked++; S.have = 0; }
        return;
    }
    if (!mark(c, MARK_SERVE)) { S.unmarked++; S.have = 0; }
    const uint32_t n = empty_groups(view);
    if (n) ppu_lean_st32(view + V_LISTS + 4u, 0u);
    go_on(3, c, body);
    if (n && !g32(view + V_LISTS + 4u)) ppu_lean_st32(view + V_LISTS + 4u, n);
}

void inf1_shadowcache_install(void)
{
    const uint32_t at[4] = { H_FIT, H_MATRIX, H_KICK, H_PASS };
    static const ppu_hook_fn fn[4] = { hook_fit, hook_matrix, hook_kick, hook_pass };
    const char* e = getenv("PS3_PC_SHADOW_CACHE");
    if (e && *e && atoi(e) < 2) return;
    S.period = e && *e ? atoi(e) : 0;
    if (S.period > 60) S.period = 60;
    const float widest = S.period ? 24.f : 64.f;            /* (by the clock with the still maps: a margin costs only what moves in it) */
    e = getenv("PS3_PC_SHADOW_CACHE_TEXELS"); S.texels = e && *e ? (float)atof(e) : widest;
    if (!(S.texels >= 4.f && S.texels <= 256.f)) S.texels = widest;
    hz_apply(getenv("PS3_PC_SHADOW_FAR_HZ"));
    ps3_setting_register("PS3_PC_SHADOW_FAR_HZ", hz_apply);
    ps3_setting_register("PS3RECOMP_SHADOW_LOD", reduced_apply);
    e = getenv("PS3_PC_SHADOW_CACHE_KICK"); S.kick = e && *e && *e != '0';
    e = getenv("PS3_PC_SHADOW_CACHE_LOG"); S.log = e && *e ? atoi(e) : 1;
    e = getenv("PS3_PC_SHADOW_CACHE_FAULTS"); S.max_faults = e && *e ? atoi(e) : 5;
    if (S.max_faults < 1) S.max_faults = 1;
    for (int i = 0; i < 4; i++)
        if (!ppu_hook_exists(at[i])) {
            fprintf(stderr, "[shcache] far shadow map: drawn every frame, this build has no hook at 0x%08X\n", at[i]);
            return;
        }
    s_views = pc_stat_slot("Shadows", "views kept", "shadow views whose map was kept: not walked, not listed, not drawn", PC_STAT_COUNT);
    s_casters = pc_stat_slot("Shadows", "casters not listed", "shadow casters of the kept views (as many as when the map was drawn)", PC_STAT_COUNT);
    s_jobs = pc_stat_slot("Shadows", "jobs not started", "scene walk, draw list and hidden parts jobs of the kept views", PC_STAT_COUNT);
    s_objects = pc_stat_slot("Shadows", "objects not asked", "moving objects the main thread did not test against a kept view", PC_STAT_COUNT);
    s_listed = pc_stat_slot("Shadows", "casters listed (far)", "shadow casters listed and drawn for the far map", PC_STAT_COUNT);
    s_started = pc_stat_slot("Shadows", "jobs started (far)", "scene walk, draw list and hidden parts jobs of the far map", PC_STAT_COUNT);
    s_draws = pc_stat_slot("Shadows", "far maps drawn", "far shadow maps drawn anew", PC_STAT_COUNT);
    for (int i = 0; i < 4; i++) { S.was[i] = ppu_hook_get(at[i]); ppu_hook_set(at[i], fn[i]); }
    char often[48];
    if (S.period) snprintf(often, sizeof often, "every %d frames", S.period); else snprintf(often, sizeof often, "%.0f times a second", s_hz);
    fprintf(stderr, "[shcache] far shadow map: drawn %s at most, at once when the camera's view moved past its margin (4 to %.0f"
            " texels)%s\n", often, S.texels, S.kick ? "; its casters are listed and drawn all the same (PS3_PC_SHADOW_CACHE_KICK)" : "");
}
