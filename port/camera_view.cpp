/*
 * The camera of the picture, for motion vectors: DLSS, DLAA, FSR 2/3 and the temporal SMAA need it (ps3emu/title_camera.h).
 *
 * The game has a list of views, each a node with a camera in it. Drawing one ends in 0x0B1730 (r3 = view + 0x380), which writes the
 * commands of its classes, and the first thing that one does is to call 0x0B1470. The commands of a view therefore begin behind the
 * hook here, and that is where the engine is told whose picture it is: a mark in the command stream, with the view as it was then.
 *
 * What is read of a view (row vectors, the camera's space is x right, y up, z ahead, clip z from -w to w):
 *   +0x284  its kinds: bit 0 a picture (not a shadow map's)       +0x2C2  a byte: 1 = in the list of pictures (0x332940)
 *   +0x470  (place - eye) -> clip, +0x4B0 the eye. They are the copies the draw list jobs get, of +0x180 and +0x170: what 0x334AD8
 *           makes from the camera's place (+0x70), its shaking and the projection (+0xF0)
 *   +0x288 / +0x28C near and far (10 and 1,000,000), +0x2A0 / +0x2A4 the tangents of half the picture's angles. 0x335388 makes the
 *           projection of nothing else but these and the part of the picture shown (+0x2AC: -1 -1 1 1)
 *
 * A cut: 0x3321B8 (r3 the view, r4 = 1) is how all of the game's cameras say that the view does not go on from where it was: the
 * game then forgets the camera's speed, which its own motion blur is made from. The flag is gone (0x334EF0) when the picture is
 * drawn, so it is noted when it is set. The engine asks the numbers as well (engine/libs/video/title_camera_math.h).
 *
 * The picture is put together by the class of 0x0B8BA0: its program reads the scene from texture unit 1 and the particles' layer from
 * unit 2 (their strength is its alpha), which is what the upscalers' mask for smoke and lightning asks for. The scene's stencil
 * buffer names nobody here (0 to 7, the lamps' business), so the mask by stencil bit stays off; things
 * with a moving texture can have a bit of their own (PS3_PC_MOVING_TEX), televisions the same one (PS3_PC_FILM_MASK), and water has one (PS3_PC_WATER_MASK).
 *
 *   PS3_PC_CAMERA=0          the engine is told nothing: FSR 1 and native resolution only, as before
 *   PS3_PC_SKIN_MV=0         people have the camera's motion vectors only, not their limbs' own (engine/libs/video/vk_skin_pose.inc)
 *   PS3_PC_PLACE_MV=0        pieces without bones have the camera's as well (natives/spu/j2e6aac_gpu.h)
 *   PS3_PC_MOVER_MV=0        cars and other things that move in one piece as well (natives/spu, job 220: +0x10 / +0x1C of the geometry is
 *                            its box; engine/libs/video/vk_mover_motion.h)
 *   PS3_PC_MOVING_TEX=0.6    signs, screens and what else scrolls or plays a sheet are in the mask, so strongly, and temporal SMAA
 *                            takes as much of the new picture there (default 0: not; ps3emu/title_camera.h)
 *   PS3_PC_FILM_MASK=0.6     televisions, and textures the game writes anew again and again, the same way (default 0: not;
 *                            engine/libs/video/rsx_film_seen.inc)
 *   PS3_PC_WATER_MASK=0.5    the same for water, by itself (default 0.5; 0: not)
 *   PS3RECOMP_UP_CAMLOG=1    a line for each picture's camera
 */
#include "ppu_recomp.h"                     /* before the system's headers, as in main.cpp */

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "ps3emu/ps3_edition.h"
#include "ps3emu/ppu_hooks.h"
#include "ps3emu/ps3_settings.h"
#include "ps3emu/title_camera.h"

extern "C" void ps3_indirect_call_to(ppu_context* ctx, uint32_t target);

namespace {

const uint32_t
    kClassesBegin = EA(0x000B1470),             /* r3 = view + 0x380 */
    kViewCut = EA(0x003321B8),                  /* r3 = view, r4 = 0 none, 1 a cut, 2 goes over in some time */
    kMakeRoom = EA(0x003AA4C0),                 /* the command buffer is full: r3 the buffer, r4 how many words are wanted */
    kCommands = EA(0x009689A4);                 /* -> {begin, end, next} */
enum : uint32_t {
    V_KIND = 0x284, V_NEAR = 0x288, V_FAR = 0x28C, V_TAN_X = 0x2A0, V_TAN_Y = 0x2A4, V_LISTED = 0x2C2, V_CLASSES = 0x380,
    V_MATRIX = 0x470, V_EYE = 0x4B0,
};
const uint32_t kNop = 0x00080100;           /* NO_OPERATION with two words */
const uint32_t kAskFor = 3;                 /* the pictures after a cut in which a smaller step counts as one: it is said a frame ahead */

ppu_hook_fn s_was_begin, s_was_cut;
struct { uint32_t view, left; } s_cut[4];   /* views that were cut (the game's main thread) */
uint32_t s_last;                            /* the view of the last picture */
uint32_t s_noroom;

bool good(uint32_t a) { return a >= 0x10000u && a < 0xC0000000u; }
float number(uint32_t a) { const uint32_t v = vm_read32(a); float f; memcpy(&f, &v, 4); return f; }

void view_cut(ppu_context* ctx, ppu_hook_body body)
{
    const uint32_t view = (uint32_t)ctx->gpr[3], kind = (uint32_t)ctx->gpr[4];
    if (s_was_cut) s_was_cut(ctx, body); else ppu_hook_call(ctx, body);
    if (kind != 1) return;
    int at = 0;
    for (int i = 0; i < 4; i++) {
        if (s_cut[i].view == view) { at = i; break; }
        if (s_cut[i].left < s_cut[at].left) at = i;
    }
    s_cut[at].view = view; s_cut[at].left = kAskFor;
}
uint32_t asked(uint32_t view)               /* 1 = the game cut to this view, or shows another one now */
{
    uint32_t cut = view != s_last;
    s_last = view;
    for (auto& c : s_cut) if (c.view == view && c.left) { c.left--; cut = 1; }
    return cut;
}

/* a mark in the command stream; the hook runs at a function's entry, so every register goes back to what it was */
bool mark(ppu_context* ctx, const title_camera& camera)
{
    const uint32_t b = vm_read32(kCommands), bytes = 12;
    if (!good(b)) return false;
    if (vm_read32(b + 8) + bytes > vm_read32(b + 4)) {
        const ppu_context keep = *ctx;
        ctx->gpr[3] = b; ctx->gpr[4] = 3;
        ps3_indirect_call_to(ctx, kMakeRoom);
        *ctx = keep;
        if (vm_read32(b + 8) + bytes > vm_read32(b + 4)) return false;
    }
    const uint32_t at = vm_read32(b + 8);
    if (!good(at)) return false;
    vm_write32(at, kNop); vm_write32(at + 4, TCAM_TOKEN); vm_write32(at + 8, title_camera_send(&camera));
    vm_write32(b + 8, at + bytes);
    return true;
}

void classes_begin(ppu_context* ctx, ppu_hook_body body)
{
    const uint32_t view = (uint32_t)ctx->gpr[3] - V_CLASSES;
    if (good(view) && (vm_read32(view + V_KIND) & 1u) && vm_read8(view + V_LISTED) == 1) {
        title_camera c;
        for (uint32_t i = 0; i < 16; i++) c.vp[i] = number(view + V_MATRIX + 4 * i);
        for (uint32_t i = 0; i < 3; i++) c.eye[i] = number(view + V_EYE + 4 * i);
        c.znear = number(view + V_NEAR); c.zfar = number(view + V_FAR);
        c.tan_x = number(view + V_TAN_X); c.tan_y = number(view + V_TAN_Y);
        c.number = 0; c.cut = asked(view);
        if (!mark(ctx, c) && s_noroom++ < 4) fprintf(stderr, "[camera] no room for a picture's mark in the command buffer\n");
    }
    if (s_was_begin) s_was_begin(ctx, body); else ppu_hook_call(ctx, body);
}

void unless_set(const char* name, const char* value)
{
    const char* e = getenv(name);
    if (!(e && *e)) ps3_setting_setenv(name, value);
}
double part(const char* name, double without)       /* 0 to 0.9; all of the new picture would be no smoothing at all */
{
    const char* const e = getenv(name);
    const double v = e && *e ? strtod(e, nullptr) : without;
    return v > 0.0 ? v < 0.9 ? v : 0.9 : 0.0;
}
bool told()
{
    const char* e = getenv("PS3_UP_CAMERA");
    return e && !strcmp(e, "title");
}

}   /* namespace */

/* before the backend starts, with and without --prepare-shaders: it asks once whether this title names its camera */
void camera_view_announce(void)
{
    const char* e = getenv("PS3_PC_CAMERA");
    const char* set = getenv("PS3_UP_CAMERA");
    const char* scene = getenv("PS3_ASPECT_HUD_AFTER");     /* (picture.cpp) without the end of the scene there is no place for them */
    if (!(e && *e == '0') && !(set && *set) && scene && *scene) ps3_setting_setenv("PS3_UP_CAMERA", "title");
    if (told()) {
        unless_set("PS3_UP_FX_UNITS", "2,1");
        unless_set("PS3_UP_FX_JITTER", "512x288");
        /* the mask by the stencil: this game has no bit for people, things with a moving texture get one (title_camera.h) */
        const double slides = part("PS3_PC_MOVING_TEX", 0.0), films = part("PS3_PC_FILM_MASK", 0.0);     /* one bit, one share: the larger */
        const double share = slides > films ? slides : films, water = part("PS3_PC_WATER_MASK", 0.5);
        char react[48] = "0", marks[24];
        if (share > 0.0 || water > 0.0) {
            snprintf(react, sizeof react, "0x%X,%.2f,0x%X,%.2f", share > 0.0 ? TITLE_STENCIL_SLIDES : 0u, share, water > 0.0 ? TITLE_STENCIL_WATER : 0u, water);
            unless_set("PS3RECOMP_SMAAT_SLIDES", react);    /* the temporal smoothing has no mask, but the same bits */
            snprintf(marks, sizeof marks, "0x%X,0x%X", (share > 0.0 ? TITLE_STENCIL_SLIDES : 0u) | (water > 0.0 ? TITLE_STENCIL_WATER : 0u),
                     share > 0.0 ? TITLE_STENCIL_SLIDES | TITLE_STENCIL_WATER : 0u);
            unless_set("PS3RECOMP_STENCIL_MARKS", marks);
        }
        unless_set("PS3RECOMP_UP_FSR2_REACT", react);
        unless_set("PS3_UP_METER", "100");              /* a unit is a centimetre */
        unless_set("PS3_PC_SKIN_MV", "1");
    }
    fprintf(stderr, "[camera] the picture's camera (PS3_PC_CAMERA): %s\n", told() ? "the engine gets it, for motion vectors" : "not told, no temporal upscaler or smoothing");
}
void camera_view_init(void)
{
    if (!told()) return;
    if (!ppu_hook_exists(kClassesBegin)) {
        fprintf(stderr, "[camera] the game module has no hook slot 0x%08X: no motion vectors\n", kClassesBegin);
        return;
    }
    s_was_begin = ppu_hook_get(kClassesBegin);      /* the city's */
    ppu_hook_set(kClassesBegin, classes_begin);
    if (ppu_hook_exists(kViewCut)) { s_was_cut = ppu_hook_get(kViewCut); ppu_hook_set(kViewCut, view_cut); }
    else fprintf(stderr, "[camera] the game module has no hook slot 0x%08X: cuts are found by the numbers only\n", kViewCut);
}
