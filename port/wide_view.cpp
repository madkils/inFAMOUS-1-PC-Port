/*
 * The shape of the picture and the field of view.
 *
 * The game's cameras ("views") hold how wide the picture is once, and all else is made from it: 0x334480, which makes a view, divides
 * two whole numbers, 1280 and 720, into +0x29C, and 0x332740, which sets the field of view, makes from that
 *
 *   +0x294 the field of view, up and down, in radians (0.9 on foot)     +0x2A4 = tan(+0x294 / 2)     +0x2A0 = +0x2A4 x +0x29C
 *
 * The projection, the planes of what is in view, the corners, the way from the world to the screen and what the shaders get all read
 * these three. So the shape is changed there, before the game runs: the view module's own pointer to the 1280 (0x0076C160; nobody else
 * reads it) goes to a number of ours, 720 x the picture's shape. The 1280 itself stays: it is the size of the targets and of the 2D screen.
 * The engine makes the targets as wide as the picture and keeps the HUD 16:9 in its middle (engine/docs/WIDESCREEN.md).
 *
 * Wider than 16:9: up and down as in the game, more to the sides. Narrower (16:10, 4:3): to the sides as in the game, more above and
 * below, so nothing that the game shows is lost at any shape. For the second the tangent itself is made larger. That, and the player's
 * field of view, happen in one place, the game's tangent function 0x445270, by who calls it:
 *
 *   0x33277C  0x332740, above                      0x2E52E8  the angle to the side in which people are looked for
 *   0x256304  the smallest frustum the shadows are laid out for: a fixed 0.45
 *   0x2E4438 and 0x2F5960: the planes beside which people and cars may appear and vanish, tan(+0x294 / 2 x +0x29C - margin). An angle is
 *             not wider by the factor the picture is: that is good enough at 16:9, 86 degrees instead of 60 at 32:9, and past 90, the
 *             wrong side, with a wider field of view. Here: the game's plane at 16:9, moved out as far as the picture is.
 *
 * 0x31DE98 puts a piece of the HUD where something in the world is: r3 the piece, v2 the place on the screen, -1 to 1 from edge to edge. The HUD
 * is 16:9 in the middle of the picture, so the place is stretched by what the picture is wider (or taller), and the engine is told, so that
 * it does not cut the piece at the middle's edge.
 *
 * The HUD's own places: health, energy and the minimap go to the sides, as far as on a 21:9 screen (at 32:9 the outer quarter of the
 * picture is far to look at). Which pieces those are only the game's drawing knows (natives/main/hud_places.h); how far is written here into
 * two words that it reads, and which pieces 0x31DE98 has placed: those stay where the thing is.
 *
 * While the game runs the shape may become another one: the window is dragged, goes to another screen or fills it, or the row in F2 is
 * changed. The engine says so (vk_postfx.c, ps3_aspect_follow). Our number is changed, for the views that are made from then on; a view that
 * exists has its shape in +0x29C and gets the new one there, then its field of view is set again by the game's own 0x332740, which makes
 * the rest. The views are known from that function: every one goes through it.
 *
 *   PS3RECOMP_ASPECT=auto         the screen's shape in fullscreen, else the window's; 16:9, 21:9, 32:9, 16:10, 4:3, <w>:<h>. At any time
 *                                 (F2, Display). Unset = auto
 *   PS3_ASPECT_FOLLOW=0           the shape of the start stays
 *   PS3_FOV=100                   percent of the game's field of view, 70 to 130, at any time (F2, Display)
 *   PS3_HUD_EDGES=1               health, energy and minimap at the sides; 0 = where they are at 16:9, in the middle. At any time (F2, Display)
 *   PS3_PC_WIDE=0                 none of this: 16:9 with bars, the game's field of view
 */
#include "ppu_recomp.h"                     /* before the system's headers, as in main.cpp */

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

#include "ps3emu/ps3_edition.h"
#include "ps3emu/ppu_hooks.h"
#include "ps3emu/ps3_settings.h"
#include "wide_view.h"

extern "C" int  ps3_aspect_wanted(unsigned* num, unsigned* den);        /* engine/libs/video/vk_postfx.c */
extern "C" void ps3_aspect_game_set(unsigned w, unsigned h);
extern "C" void ps3_aspect_live(void);
extern "C" unsigned ps3_aspect_asked(void);
extern "C" void ps3_indirect_call_to(ppu_context* ctx, uint32_t target);
extern "C" void rsx_draw_engine_wide_marker(float x, float y);          /* rsx_draw_engine.c */
extern "C" void ps3_hud_world_ticked(void);                             /* rsx_draw_engine.c: the world goes on, no menu holds it */

namespace {

const uint32_t
    kTangent = EA(0x00445270), kPlaceOnScreen = EA(0x0031DE98),
    kWidthAt = EA(0x0076C160), kHeightAt = EA(0x0076C164), kWidth = EA(0x00786C40), kHeight = EA(0x00786C3C),
    kOurWidth = EA(0x0071FFF0),                 /* between the program's two segments: nobody's */
    kHudWish = EA(0x0071FFE0), kMarkers = EA(0x0071FF80),       /* there, too: natives/main/hud_places.h */
    kView = EA(0x007CD080), kPlayersView = EA(0x00914DB4);      /* -> views */
enum : uint32_t { V_ANGLE = 0x294, V_SHAPE = 0x29C };
const uint32_t kSetFieldOfView = EA(0x00332740), kToc = EA(0x0078BFC0);
const uint32_t kViewClasses[] = { EA(0x00730188), EA(0x0072BDF8), EA(0x0072BD78) };     /* their tables of methods */
/* return addresses of the calls named above */
const uint32_t kSetAngle = EA(0x00332780), kPeopleAngle = EA(0x002E52EC), kShadowAngle = EA(0x00256308), kPeoplePlane = EA(0x002E443C), kCarPlane = EA(0x002F5964);
constexpr float kHudReach = 1.35f;          /* the pieces at the HUD's sides stand as on a screen this much wider than 16:9 at most: 21:9 with all its variants */
constexpr float kMargin = 0.1f;             /* 0x0076ACE0 for people, 0x0076AFF8 for cars */

bool s_on = true;
float s_wider = 1.0f, s_taller = 1.0f;      /* the picture against 16:9: one of them is 1 */
std::atomic<int> s_fov{ 100 };              /* percent */
int s_fov_seen = 100;
std::atomic<bool> s_hud_edges{ true };
uint32_t s_hud_wish[2];                     /* what the game's memory has */
bool s_follows = false;                     /* the cameras' width is ours, and may change */
uint32_t s_width = 1280;                    /* at 720 */
uint32_t s_views[32];                       /* views that had their field of view set */
float s_were[8];                            /* shapes the picture had */
uint32_t s_nviews = 0, s_nwere = 0;

bool good(uint32_t a) { return a >= 0x10000u && a < 0xC0000000u; }
float number(uint32_t a) { const uint32_t v = vm_read32(a); float f; memcpy(&f, &v, 4); return f; }
void put(uint32_t a, float f) { uint32_t v; memcpy(&v, &f, 4); vm_write32(a, v); }

float half_angle(float half)                /* the player's, from the game's: never flatter than 150 degrees */
{
    const float a = half * (float)s_fov.load(std::memory_order_relaxed) * 0.01f;
    return a < 1.309f ? a : half > 1.309f ? half : 1.309f;
}
float plane(float angle)                    /* angle = the game's half angle x the picture's shape - margin */
{
    const float shape = (16.0f / 9.0f) * s_wider / s_taller, half = (angle + kMargin) / shape;
    float side = half * (16.0f / 9.0f) - kMargin;
    if (!(side < 1.45f)) side = 1.45f;
    const float t = tanf(side) * s_wider;
    return s_fov.load(std::memory_order_relaxed) == 100 || !(half > 0.01f) ? t : t * tanf(half_angle(half)) / tanf(half);
}

/* 0x332740 has view r3 and is about to read its shape: one that was made for a picture of another shape gets this one's */
void note_view(uint32_t view, float half)
{
    if (!good(view) || (view & 3) || fabsf(number(view + V_ANGLE) * 0.5f - half) > 1e-4f) return;
    bool known = false;
    for (const uint32_t v : s_views) known = known || v == view;
    if (!known) s_views[s_nviews++ % 32] = view;
    if (!s_nwere) return;
    const float has = number(view + V_SHAPE), now = (float)s_width / 720.0f;
    if (has == now) return;
    for (uint32_t i = 0; i < 8 && i < s_nwere; i++) if (fabsf(has - s_were[i]) < 1e-4f) { put(view + V_SHAPE, now); return; }
}

void tangent(ppu_context* ctx, ppu_hook_body body)
{
    const float angle = (float)ctx->fpr[1];
    const uint32_t from = (uint32_t)ctx->lr;
    if (from == kSetAngle && s_follows) note_view((uint32_t)ctx->gpr[3], angle);
    if (from == kSetAngle || from == kPeopleAngle || from == kShadowAngle) ctx->fpr[1] = (double)(tanf(half_angle(angle)) * s_taller);
    else if (from == kPeoplePlane || from == kCarPlane) ctx->fpr[1] = (double)plane(angle);
    else ppu_hook_call(ctx, body);
}

/* the pieces that stand on something in the world (sixteen words): the HUD's move must never take one along */
void note_marker(uint32_t piece)
{
    static uint32_t s_known[16], s_next;
    for (const uint32_t p : s_known) if (p == piece) return;
    const uint32_t i = s_next++ & 15u;
    s_known[i] = piece;
    vm_write32(kMarkers + 4 * i, piece);
}

void place_on_screen(ppu_context* ctx, ppu_hook_body body)
{
    note_marker((uint32_t)ctx->gpr[3]);
    float at[2];
    for (int i = 0; i < 2; i++) { const uint32_t v = __builtin_bswap32(ctx->vr[2].w[i]); memcpy(&at[i], &v, 4); }
    at[0] *= s_wider; at[1] *= s_taller;
    rsx_draw_engine_wide_marker(at[0], at[1]);      /* near or past the HUD's edge: drawn whole; inside: its words do not go with a side's pieces */
    for (int i = 0; i < 2; i++) { uint32_t v; memcpy(&v, &at[i], 4); ctx->vr[2].w[i] = __builtin_bswap32(v); }
    ppu_hook_call(ctx, body);
}

int fov_apply(const char* value)
{
    const int v = value && *value ? atoi(value) : 100;
    s_fov.store(v < 70 ? 70 : v > 130 ? 130 : v, std::memory_order_relaxed);
    return 1;
}

void shape(uint32_t width)
{
    const float k = (float)width / 1280.0f;
    s_width = width;
    s_wider = k > 1.0f ? k : 1.0f; s_taller = k < 1.0f ? 1.0f / k : 1.0f;
    vm_write32(kOurWidth, width);
    ps3_aspect_game_set(width, 720);
    fprintf(stderr, "[wide] the cameras see %u x 720, %.2f times as much %s as at 16:9\n", width, (double)(k < 1.0f ? s_taller : s_wider),
            k < 1.0f ? "from top to bottom" : "from side to side");
}

/* on the game's main thread, between two frames */
void shape_again(ppu_context* ctx, uint32_t width)
{
    s_were[s_nwere++ % 8] = (float)s_width / 720.0f;
    if (s_nwere >= 16) s_nwere = 8 + s_nwere % 8;
    shape(width);
    const ppu_context keep = *ctx;
    int n = 0;
    for (const uint32_t view : s_views) {
        if (!view) continue;
        bool is = false;
        for (const uint32_t c : kViewClasses) is = is || vm_read32(view) == c;
        const float angle = number(view + V_ANGLE);
        if (!is || !(angle > 0.01f && angle < 3.1f)) continue;       /* gone: its memory is something else's */
        put(view + V_ANGLE, angle * 1.0001f);                       /* (the same angle again would be nothing to do) */
        ctx->gpr[2] = kToc; ctx->gpr[3] = view; ctx->fpr[1] = angle;
        ps3_indirect_call_to(ctx, kSetFieldOfView);
        *ctx = keep;
        n++;
    }
    fprintf(stderr, "[wide] %d views have the new shape\n", n);
}

int edges_apply(const char* value)
{
    s_hud_edges.store(!(value && value[0] == '0'), std::memory_order_relaxed);
    return 1;
}

/* which way the picture is larger, and what part of the free side the pieces at the sides go (hud_places.h) */
void hud_wish()
{
    static const bool tell = [] { const char* e = getenv("PS3RECOMP_WIDE_LOG"); return e && *e == '1'; }();
    const float more = s_wider > 1.0f ? s_wider : s_taller;
    uint32_t wish[2] = { 0, 0 };
    if (more > 1.0f) {
        wish[0] = (s_wider > 1.0f ? 1u : 2u) | (tell ? 0x100u : 0u);
        if (s_hud_edges.load(std::memory_order_relaxed)) wish[1] = (uint32_t)(32767.0f * ((more < kHudReach ? more : kHudReach) - 1.0f) / (more - 1.0f));
    }
    if (wish[0] == s_hud_wish[0] && wish[1] == s_hud_wish[1]) return;
    for (int i = 0; i < 2; i++) vm_write32(kHudWish + 4u * (uint32_t)i, s_hud_wish[i] = wish[i]);
    if (wish[0]) fprintf(stderr, "[wide] HUD: health and minimap %s\n", wish[1] ? "at the edges" : "in the middle");
}

}   /* namespace */

/* with the settings read, before anybody asks for the shape */
void wide_view_announce(void)
{
    const char* on = getenv("PS3_PC_WIDE");
    s_on = !(on && on[0] == '0' && !on[1]);
    if (!s_on) { ps3_setting_setenv("PS3RECOMP_ASPECT", "16:9"); fprintf(stderr, "[wide] off (PS3_PC_WIDE=0): 16:9, the game's field of view\n"); return; }
    const char* e = getenv("PS3RECOMP_ASPECT");
    const char* old = getenv("PS3_ASPECT");
    if (!(e && *e) && !(old && *old)) ps3_setting_setenv("PS3RECOMP_ASPECT", "auto");
    /* what covers the whole screen after the composite (fades, flashes, damage) goes from edge to edge: this game draws such quads
     * through one matrix, too. So do the black bars of scenes and the dark layers behind dialogs and menus (3; 2 = without those).
     * PS3RECOMP_WIDE_FILL=0: in the middle 16:9, as the rest of the HUD */
    if (!getenv("PS3RECOMP_WIDE_FILL")) ps3_setting_setenv("PS3RECOMP_WIDE_FILL", "3");
}

/* the program is in memory and has not run yet */
void wide_view_init(void)
{
    if (!s_on) return;
    if (!ppu_hook_exists(kTangent)) {
        fprintf(stderr, "[wide] the game module has no hook slot 0x%08X: 16:9, the game's field of view\n", kTangent);
        s_on = false;
        return;
    }
    ppu_hook_set(kTangent, tangent);
    fov_apply(getenv("PS3_FOV"));
    ps3_setting_register("PS3_FOV", fov_apply);

    bool empty = true;
    for (uint32_t a = kMarkers; a <= kOurWidth; a += 4) empty = empty && !vm_read32(a);
    if (!empty || vm_read32(kWidthAt) != kWidth || vm_read32(kHeightAt) != kHeight || vm_read32(kWidth) != 1280 || vm_read32(kHeight) != 720) {
        fprintf(stderr, "[wide] not the program this was written for: 16:9\n");
        return;
    }
    unsigned n = 16, d = 9;
    const bool other = ps3_aspect_wanted(&n, &d) && n && d;
    const char* follow = getenv("PS3_ASPECT_FOLLOW");
    const bool follows = !(follow && follow[0] == '0');
    if (!other && !follows) return;
    vm_write32(kWidthAt, kOurWidth);
    shape(other ? (uint32_t)((720ull * n * 2 / d + 1) / 2) : 1280);
    s_follows = true;
    if (follows) ps3_aspect_live();
    else fprintf(stderr, "[wide] the shape stays as it is at the start (PS3_ASPECT_FOLLOW=0)\n");
    if (ppu_hook_exists(kPlaceOnScreen)) ppu_hook_set(kPlaceOnScreen, place_on_screen);
    edges_apply(getenv("PS3_HUD_EDGES"));
    ps3_setting_register("PS3_HUD_EDGES", edges_apply);
    hud_wish();
}

/* once a frame on the game's main thread. The game sets a view's field of view when it is another one than the view has: after the
 * player's was changed, the views' own number is moved by a hair, and it is set again. */
void wide_view_frame(ppu_context* ctx, bool goes)
{
    if (goes) ps3_hud_world_ticked();
    if (s_follows) {
        if (const uint32_t width = ps3_aspect_asked()) shape_again(ctx, width);
        hud_wish();
    }
    const int fov = s_fov.load(std::memory_order_relaxed);
    if (fov == s_fov_seen) return;
    s_fov_seen = fov;
    uint32_t last = 0;
    for (const uint32_t at : { (uint32_t)kView, (uint32_t)kPlayersView }) {
        const uint32_t view = vm_read32(at);
        if (!good(view) || view == last) continue;
        const float angle = number(view + V_ANGLE);
        if (angle > 0.05f && angle < 3.0f) put(view + V_ANGLE, angle * 1.0001f);
        last = view;
    }
    fprintf(stderr, "[wide] field of view: %d%% of the game's\n", fov);
}

float wide_view_tangent(float half) { return s_on ? tanf(half_angle(half)) * s_taller : tanf(half); }
