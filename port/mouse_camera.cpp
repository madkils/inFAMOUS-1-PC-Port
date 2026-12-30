/*
 * The mouse turns the game's camera itself.
 *
 * Without this the mouse can only be a right stick: a speed with a dead zone and an end stop, squared by the game, brought up to
 * 3.75 radians a second at 15 radians/s^2 and running on for a quarter of a second. Here every count of the mouse is an angle, given
 * to the camera in the frame it was moved: no curve, no filter, nothing left over, the same at every frame rate. Pitch stays within
 * the camera's own limits, collisions, distance, height and everything the camera does by itself stay the game's.
 *
 * The game has two cameras the player can turn; both read the stick through 0x152240, which has no other caller:
 *
 *   0x73AB8 (r3 = D), the camera behind him. The player's stick moves a target (D+0x1C0 yaw, +0x1C4 pitch), the solver 0x72E30 takes
 *   the view (D+0x180) there at 5 radians/s and 1000 units/s at most (0x5654F8 .. 0x565500). 0x6D8E8 is called right before the target
 *   is read (0x73FBC), and there only when the camera is the player's: not in a menu or a scene, not on a camera path of the level. So
 *   the turn is put in there, and the three speeds are lifted until this frame of the camera is over. As a flick would otherwise be
 *   cut off: a target more than 0.2 radians from the view is taken back (0x746E8).
 *   That branch runs while the stick is out. While the mouse turns, and for 0.75 s after it, the stick is shown as pushed by
 *   next to nothing, or the camera would swing back behind him between two moves of the hand.
 *
 *   0x85440 (r3 = A), the camera while he aims: A+0x234 yaw, +0x238 pitch, limits at +0x140 (lowest, highest). The view and his aim
 *   are made from them later in the same call, so the turn goes in before it.
 *
 * An axis the mouse moves is hidden from these two (it would turn them a second time); the rest of the game still sees a right stick,
 * a tutorial that waits for it too. When neither camera runs (map, scenes, menus) the mouse is a right stick as before.
 *
 * A count is 0.0008 radians (0.046 degrees) at sensitivity 1; aiming turns less by as much as the picture is narrower.
 * With the mouse at rest nothing is written and both functions run as they are: a controller does not notice.
 *
 *   PS3_MOUSE_CAM_HOOK=0     no hooks: the mouse is a right stick everywhere
 *   PS3_MOUSE_MODE=stick     the same from the menu (Mouse camera: Like a stick)
 *   PS3_MOUSE_VIEW_LIMIT=1   the view keeps its 5 radians a second (to compare; a flick loses its rest)
 *   PS3_MOUSE_LOG=1          a line for every frame of a camera that the mouse turned
 */
#include "ppu_recomp.h"                     /* before the system's headers, as in main.cpp */

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "ps3emu/ps3_edition.h"
#include "ps3emu/ppu_hooks.h"
#include "ps3emu/ps3_mouse_camera.h"
#include "film_player.h"
#include "mouse_camera.h"
#include "wide_view.h"

namespace {

const uint32_t
    kFreeCamera = EA(0x00073AB8), kStickTurns = EA(0x0006D8E8), kAimCamera = EA(0x00085440),
    kAtTarget = EA(0x00073FC0),                 /* where the call of kStickTurns before the target is read returns to */
    kViewSpeeds = EA(0x005654F8),               /* floats: yaw, pitch, distance a second */
    kFreePitch = EA(0x00565440),                /* floats: lowest, highest */
    kClock = EA(0x007BC650),                    /* +0 seconds of this frame, +0x18 those the cameras move by (0: the world stands) */
    kOptions = EA(0x007D5F80),                  /* +0xB0 / +0xB1: the game's own "invert" for x / y */
    kPads = EA(0x008E77E0), kPadSize = 0x680, kPadCount = 2,
    kPadX = 0x10, kPadY = 0x14, kPadLength = 0x18;      /* the right stick, up is + */
/* both cameras */
enum : uint32_t { C_VIEW = 0x108 };
/* the view: the camera that has the picture, its pad's number (-1: none), tan of half the picture's height, who it follows */
enum : uint32_t { V_PAD = 0x2FC, V_CAMERA = 0x308, V_TAN = 0x2A4, V_HERO = 0x978 };
enum : uint32_t { H_PAD = 0x294 };
enum : uint32_t { D_VIEW = 0x180, D_TARGET = 0x1C0, D_AXES_OFF = 0x290 };
enum : uint32_t { A_LIMITS = 0x140, A_STICKS = 0x1B0, A_YAW = 0x234, A_PITCH = 0x238 };

const float kRadPerCount = 0.0008f;
const float kFreeHalf = 0.45f;              /* the free camera's picture is 0.9 radians high (0x73C10) */
const float kAlmostNothing = 1e-4f;         /* the game squares it */
const float kHold = 0.75f;

bool s_limit;                               /* PS3_MOUSE_VIEW_LIMIT */
int s_log;

/* the free camera's frame that runs now */
uint32_t s_camera;
float s_turn[2];                            /* yaw, pitch still to be given */
bool s_given;
uint32_t s_speeds[3];
bool s_lifted;

float s_hold;                               /* seconds the camera stays the mouse's after it stopped */
float s_way[2] = {1.0f, 0.0f};              /* its last direction, counts */

bool good(uint32_t a) { return a >= 0x10000u && a < 0xD0000000u; }
uint32_t at32(uint32_t a) { return good(a) ? vm_read32(a) : 0; }
float number(uint32_t a) { const uint32_t w = vm_read32(a); float f; memcpy(&f, &w, 4); return f; }
void put(uint32_t a, float f) { uint32_t w; memcpy(&w, &f, 4); vm_write32(a, w); }

/* The camera has the picture: only then the mouse is its own. */
bool shown(uint32_t camera)
{
    const uint32_t view = good(camera) ? vm_read32(camera + C_VIEW) : 0;
    return good(view) && vm_read32(view + V_CAMERA) == camera;
}

/* The mouse since the last frame, with the game's own "invert" too, as for its stick. */
bool take(uint32_t camera, float* dx, float* dy, float* sens, float* aim)
{
    if (film_player_on()) {                             /* a film: somebody else turns it, by an angle */
        float yaw, pitch;
        film_player_look(vm_read32(camera + C_VIEW), &yaw, &pitch);
        *dx = -yaw / kRadPerCount; *dy = -pitch / kRadPerCount; *sens = *aim = 1.0f;
        return true;
    }
    if (!cellPad_host_mouse_direct_take(dx, dy, sens, aim)) return false;
    if (vm_read8(kOptions + 0xB0)) *dx = -*dx;
    if (vm_read8(kOptions + 0xB1)) *dy = -*dy;
    return true;
}

/* A pad's right stick without what the mouse did to it, put back at the end of the block. */
class Stick {
public:
    Stick(uint32_t pad, bool almost) : pad_(0)
    {
        if (pad < kPads || pad >= kPads + kPadCount * kPadSize || (pad - kPads) % kPadSize) return;
        const int mine = cellPad_host_mouse_stick_axes();
        if (!mine && !almost) return;
        const float x0 = number(pad + kPadX), y0 = number(pad + kPadY);
        float x = mine & 1 ? 0.0f : x0, y = mine & 2 ? 0.0f : y0;
        if (almost && x == 0.0f && y == 0.0f) {
            const float most = fabsf(s_way[0]) > fabsf(s_way[1]) ? fabsf(s_way[0]) : fabsf(s_way[1]);
            x = kAlmostNothing * s_way[0] / most;
            y = -kAlmostNothing * s_way[1] / most;
        }
        else if (x == x0 && y == y0) return;
        for (uint32_t i = 0; i < 3; i++) was_[i] = vm_read32(pad + kPadX + 4 * i);
        pad_ = pad;
        put(pad + kPadX, x);
        put(pad + kPadY, y);
        put(pad + kPadLength, sqrtf(x * x + y * y));
    }
    ~Stick()
    {
        if (pad_) for (uint32_t i = 0; i < 3; i++) vm_write32(pad_ + kPadX + 4 * i, was_[i]);
    }
    Stick(const Stick&) = delete;
    Stick& operator=(const Stick&) = delete;
private:
    uint32_t pad_, was_[3];
};

void say_ready()
{
    if (cellPad_host_mouse_direct_ready() == 2) return;
    cellPad_host_mouse_direct_provider(2);  /* 2: hides the mouse from its own stick, which stays one for the rest of the game */
    fprintf(stderr, "[mouse] the camera takes the mouse directly (now: %s)\n", cellPad_host_mouse_mode() ? "direct" : "like a stick");
}

void free_camera(ppu_context* ctx, ppu_hook_body body)
{
    const uint32_t camera = (uint32_t)ctx->gpr[3];
    if (ctx->thread_id != 1 || s_camera || !shown(camera)) { ppu_hook_call(ctx, body); return; }
    say_ready();
    float dx, dy, sens, aim;
    if (!take(camera, &dx, &dy, &sens, &aim)) { s_hold = 0.0f; ppu_hook_call(ctx, body); return; }

    const bool moved = dx != 0.0f || dy != 0.0f;
    if (moved) {
        s_hold = kHold;
        s_way[0] = dx; s_way[1] = dy;
    }
    else if (s_hold > 0.0f) {
        const float dt = number(kClock);
        s_hold -= dt > 0.0005f ? dt : 0.0005f;          /* (a NaN too: it always ends) */
    }
    const uint32_t view = vm_read32(camera + C_VIEW);
    const float was[2] = {number(camera + D_VIEW), number(camera + D_VIEW + 4)};
    s_camera = camera;
    s_turn[0] = -dx * kRadPerCount * sens;
    s_turn[1] = dy * kRadPerCount * sens;
    s_given = false;
    {
        const uint32_t n = vm_read32(view + V_PAD);
        const Stick stick(n < kPadCount ? kPads + n * kPadSize : 0, s_hold > 0.0f);
        ppu_hook_call(ctx, body);
    }
    if (s_lifted) {
        for (uint32_t i = 0; i < 3; i++) vm_write32(kViewSpeeds + 4 * i, s_speeds[i]);
        s_lifted = false;
    }
    s_camera = 0;
    if (moved && !s_given) s_hold = 0.0f;               /* the camera is not the player's now: as for a stick, nothing */
    if (s_log && moved)
        fprintf(stderr, "[mouse] free d %g %g turn %.5f %.5f %s view %.5f %.5f -> %.5f %.5f\n", (double)dx, (double)dy, (double)(-dx * kRadPerCount * sens),
                (double)(dy * kRadPerCount * sens), s_given ? "given" : "dropped", (double)was[0], (double)was[1], (double)number(camera + D_VIEW), (double)number(camera + D_VIEW + 4));
}

/* r3 = D, r4 = 1: the stick turns the camera from here on. Its return is where the target is read. */
void stick_turns(ppu_context* ctx, ppu_hook_body body)
{
    const uint32_t camera = (uint32_t)ctx->gpr[3];
    const bool here = s_camera && camera == s_camera && (uint32_t)ctx->lr == kAtTarget && ctx->thread_id == 1;
    ppu_hook_call(ctx, body);
    if (!here || s_given) return;
    s_given = true;
    if (s_turn[0] == 0.0f && s_turn[1] == 0.0f) return;
    float yaw = number(camera + D_TARGET), pitch = number(camera + D_TARGET + 4);
    ps3_mouse_turn_whole(&s_turn[0], &s_turn[1], (int)(vm_read32(camera + D_AXES_OFF) & 3u), number(kFreePitch), number(kFreePitch + 4), &yaw, &pitch);
    put(camera + D_TARGET, yaw);
    put(camera + D_TARGET + 4, pitch);
    if (s_limit) return;
    for (uint32_t i = 0; i < 3; i++) {
        s_speeds[i] = vm_read32(kViewSpeeds + 4 * i);
        put(kViewSpeeds + 4 * i, 1e6f);
    }
    s_lifted = true;
}

void aim_camera(ppu_context* ctx, ppu_hook_body body)
{
    const uint32_t camera = (uint32_t)ctx->gpr[3];
    if (ctx->thread_id != 1 || !shown(camera)) { ppu_hook_call(ctx, body); return; }
    say_ready();
    float dx, dy, sens, aim;
    if (!take(camera, &dx, &dy, &sens, &aim)) { ppu_hook_call(ctx, body); return; }
    s_hold = 0.0f;                                      /* the camera behind him starts anew */

    const uint32_t view = vm_read32(camera + C_VIEW), pad = at32(at32(view + V_HERO) + H_PAD);
    const uint32_t sticks = vm_read32(camera + A_STICKS), role = good(sticks) ? vm_read32(sticks + 4) : ~0u;
    /* the right stick aims (0, and 1: with the game's help); other uses of it are not the mouse's */
    const bool aims = role <= 1 && pad >= kPads && pad < kPads + kPadCount * kPadSize && number(kClock + 0x18) > 0.0f;
    if (aims && (dx != 0.0f || dy != 0.0f)) {
        const float narrow = number(view + V_TAN) / wide_view_tangent(kFreeHalf);
        const float k = kRadPerCount * aim * (narrow > 0.05f && narrow < 1.5f && !film_player_on() ? narrow : 1.0f);
        const float yaw = number(camera + A_YAW), pitch = number(camera + A_PITCH);
        const float lowest = number(camera + A_LIMITS), highest = number(camera + A_LIMITS + 4);
        /* a pitch that is outside already (the limits change with what he does) may only come back */
        const float to = ps3_mouse_clampf(pitch - dy * k, pitch < lowest ? pitch : lowest, pitch > highest ? pitch : highest);
        put(camera + A_YAW, ps3_mouse_wrap_pi(yaw - dx * k));
        put(camera + A_PITCH, to);
        if (s_log) fprintf(stderr, "[mouse] aim d %g %g k %.6f yaw %.5f -> %.5f pitch %.5f -> %.5f\n", (double)dx, (double)dy, (double)k, (double)yaw,
                           (double)number(camera + A_YAW), (double)pitch, (double)to);
    }
    const Stick stick(aims ? pad : 0, false);
    ppu_hook_call(ctx, body);
}

}   /* namespace */

void mouse_camera_init(void)
{
    const char* e = getenv("PS3_MOUSE_CAM_HOOK");
    if (e && e[0] == '0') { fprintf(stderr, "[mouse] PS3_MOUSE_CAM_HOOK=0: the mouse is a right stick\n"); return; }
    if (!ppu_hook_exists(kFreeCamera) || !ppu_hook_exists(kStickTurns) || !ppu_hook_exists(kAimCamera)) {
        fprintf(stderr, "[mouse] the game module has no hook slots for the cameras (built before titles/BCUS98119.hooks.txt had them): the mouse is a right stick\n");
        return;
    }
    e = getenv("PS3_MOUSE_VIEW_LIMIT");
    s_limit = e && e[0] == '1';
    e = getenv("PS3_MOUSE_LOG");
    s_log = e ? atoi(e) : 0;
    ppu_hook_set(kFreeCamera, free_camera);
    ppu_hook_set(kStickTurns, stick_turns);
    ppu_hook_set(kAimCamera, aim_camera);
}
