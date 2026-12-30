/*
 * port/mouse_camera.cpp against a small model of the game's two cameras: what their code does with the pad and with the angles, as far
 * as the hooks depend on it (0x73AB8 with 0x72E30, 0x85440). It says nothing about whether the addresses are right: that needs the game.
 *
 *   clang++ -std=c++20 -Iport/tests -Iengine/include port/tests/test_mouse_camera.cpp -o t.exe && t.exe
 */
#include "../mouse_camera.cpp"

uint8_t* g_mem;
int g_writes;
bool film_player_on(void) { return false; }                    /* (nobody plays by himself here) */
void film_player_look(uint32_t, float*, float*) {}

namespace {

int s_fail;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); s_fail++; } } while (0)
bool near(float a, float b, float e = 2e-5f) { return fabsf(ps3_mouse_wrap_pi(a - b)) <= e; }

/* ---- the pad side ---- */
float s_dx, s_dy, s_sens = 1.0f, s_aim_sens = 1.0f;
int s_direct = 1, s_axes, s_ready, s_takes;
ppu_hook_fn s_free, s_turns, s_aim;

/* ---- the model ---- */
const uint32_t kD = 0x00A00000, kA = 0x00A10000, kView = 0x00A20000, kHero = 0x00A30000, kSticks = 0x00A40000, kNullPad = 0x008E84E0;
bool s_players = true;                      /* the level leaves the camera to the player */
int s_manual;                               /* frames the player's branch ran */
float s_seen[2];                            /* the stick as the camera read it, before it is squared */

float towards(float from, float to, float most) { const float d = to - from; return fabsf(d) <= most ? to : from + (d > 0 ? most : -most); }

void turns_body(ppu_context* c)
{
    const uint32_t d = (uint32_t)c->gpr[3];
    if (vm_read32(d + 0x1A8) == (uint32_t)c->gpr[4]) return;
    vm_write32(d + 0x1A8, (uint32_t)c->gpr[4]);
    for (uint32_t i = 0; i < 8; i += 4) { vm_write32(d + 0x1C0 + i, vm_read32(d + 0x180 + i)); put(d + 0x1D0 + i, 0.0f); }
}
void read_stick(uint32_t pad, float* x, float* y)
{
    *x = s_seen[0] = number(pad + 0x10); *y = s_seen[1] = number(pad + 0x14);
    *x *= fabsf(*x); *y *= fabsf(*y);
    if (vm_read8(0x7D6030)) *x = -*x;
    if (vm_read8(0x7D6031)) *y = -*y;
}
void free_body(ppu_context* c)
{
    const uint32_t d = (uint32_t)c->gpr[3], pad = vm_read32(kView + 0x308) == d && vm_read32(kView + 0x2FC) != ~0u ? 0x8E77E0 : kNullPad;
    const float dt = number(0x7BC668);
    if (s_players && (number(pad + 0x18) > 0.0f || (vm_read32(d + 0x1A8) == 1 && (number(d + 0x1D0) != 0.0f || number(d + 0x1D4) != 0.0f)))) {
        s_manual++;
        ppu_context n = *c;
        n.gpr[4] = 1; n.lr = 0x73FC0;
        if (s_turns) s_turns(&n, turns_body); else turns_body(&n);
        float yaw = number(d + 0x1C0), pitch = number(d + 0x1C4), x, y;
        read_stick(pad, &x, &y);
        const uint32_t off = vm_read32(d + 0x290);
        if (off & 1) x = 0.0f;
        if (off & 2) y = 0.0f;
        const float ry = towards(number(d + 0x1D0), -2.5f * 1.5f * x, 15.0f * dt), rp = towards(number(d + 0x1D4), -1.5f * y, 15.0f * dt);
        put(d + 0x1D0, ry); put(d + 0x1D4, rp);
        put(d + 0x1C0, ps3_mouse_wrap_pi(yaw + ry * dt));
        put(d + 0x1C4, ps3_mouse_clampf(pitch + rp * dt, number(0x565440), number(0x565444)));
    }
    else vm_write32(d + 0x1A8, 0);
    if (vm_read32(d + 0x1A8) != 1) return;
    for (uint32_t i = 0; i < 2; i++) {      /* the solver, then the target is taken back to the view */
        const uint32_t v = d + 0x180 + 4 * i, t = d + 0x1C0 + 4 * i;
        const float way = ps3_mouse_wrap_pi(number(t) - number(v)), most = number(0x5654F8 + 4 * i) * dt;
        put(v, ps3_mouse_wrap_pi(number(v) + towards(0.0f, way, most)));
        put(t, ps3_mouse_wrap_pi(number(v) + ps3_mouse_clampf(ps3_mouse_wrap_pi(number(t) - number(v)), -0.2f, 0.2f)));
    }
}
void aim_body(ppu_context* c)
{
    const uint32_t a = (uint32_t)c->gpr[3];
    const float dt = number(0x7BC668);
    float x, y;
    read_stick(vm_read32(kHero + 0x294), &x, &y);
    if (vm_read32(vm_read32(a + 0x1B0) + 4) > 1) return;
    if (x != 0.0f) put(a + 0x234, ps3_mouse_wrap_pi(number(a + 0x234) - x * dt));
    if (y != 0.0f) put(a + 0x238, ps3_mouse_clampf(number(a + 0x238) + 0.5f * y * dt, number(a + 0x140), number(a + 0x144)));
}

void reset(float dt)
{
    memset(g_mem, 0, 0x1000000);
    put(0x5654F8, 5.0f); put(0x5654FC, 5.0f); put(0x565500, 1000.0f);
    put(0x565440, -1.41372f); put(0x565444, 1.41372f);
    put(0x7BC650, dt); put(0x7BC668, dt);
    vm_write32(kD + 0x108, kView); vm_write32(kA + 0x108, kView);
    vm_write32(kView + 0x308, kD); vm_write32(kView + 0x978, kHero); put(kView + 0x2A4, tanf(0.45f));
    vm_write32(kHero + 0x294, 0x8E77E0);
    vm_write32(kA + 0x1B0, kSticks); put(kA + 0x140, -1.0f); put(kA + 0x144, 0.7f);
    s_dx = s_dy = 0.0f; s_axes = 0; s_players = true; s_direct = 1; s_sens = s_aim_sens = 1.0f; s_manual = 0;
    s_hold = 0.0f;
}
void stick(float x, float y) { put(0x8E77F0, x); put(0x8E77F4, y); put(0x8E77F8, sqrtf(x * x + y * y)); }
void frame(uint32_t camera, float dx, float dy, bool hooks = true)
{
    ppu_context c = {};
    c.gpr[3] = camera; c.thread_id = 1;
    s_dx = dx; s_dy = dy;
    const ppu_hook_fn h = camera == kD ? s_free : s_aim;
    const ppu_hook_body b = camera == kD ? free_body : aim_body;
    const ppu_hook_fn turns = s_turns;
    if (!hooks) s_turns = nullptr;
    if (hooks) h(&c, b); else b(&c);
    s_turns = turns;
}
bool speeds_are_the_games() { return number(0x5654F8) == 5.0f && number(0x5654FC) == 5.0f && number(0x565500) == 1000.0f; }

}   /* namespace */

float wide_view_tangent(float half) { return tanf(half); }

extern "C" {
int cellPad_host_mouse_direct_take(float* dx, float* dy, float* sens, float* aim)
{
    s_takes++;
    if (!s_direct) return 0;
    *dx = s_dx; *dy = s_dy; *sens = s_sens; *aim = s_aim_sens;
    return 1;
}
void cellPad_host_mouse_direct_provider(int level) { s_ready = level; }
int  cellPad_host_mouse_direct_ready(void) { return s_ready; }
int  cellPad_host_mouse_stick_axes(void) { return s_axes; }
int  cellPad_host_mouse_mode(void) { return s_direct; }
int  ppu_hook_exists(uint32_t) { return 1; }
int  ppu_hook_set(uint32_t a, ppu_hook_fn f)
{
    (a == 0x73AB8 ? s_free : a == 0x6D8E8 ? s_turns : s_aim) = f;
    return 1;
}
void ppu_hook_call(ppu_context* c, ppu_hook_body b) { b(c); }
}

int main()
{
    g_mem = (uint8_t*)calloc(1, 0x1000000);
    mouse_camera_init();
    CHECK(s_free && s_turns && s_aim);

    /* the same counts are the same angle: in one frame or in many, at any frame rate, and nothing comes after the mouse stopped */
    const float rates[] = {30.0f, 60.0f, 144.0f, 300.0f};
    const int parts[] = {1, 2, 7, 60};
    for (const float hz : rates) for (const int n : parts) {
        reset(1.0f / hz);
        for (int i = 0; i < n; i++) { frame(kD, 1680.0f / (float)n, 420.0f / (float)n); CHECK(speeds_are_the_games()); }
        CHECK(near(number(kD + 0x180), -1680.0f * 0.0008f) && near(number(kD + 0x184), 420.0f * 0.0008f));
        CHECK(s_manual == n);
        const float yaw = number(kD + 0x180), pitch = number(kD + 0x184);
        for (int i = 0; i < 20; i++) frame(kD, 0.0f, 0.0f);
        CHECK(near(number(kD + 0x180), yaw, 1e-6f) && near(number(kD + 0x184), pitch, 1e-6f));
        CHECK(number(0x8E77F0) == 0.0f && number(0x8E77F4) == 0.0f && number(0x8E77F8) == 0.0f);
    }
    /* the player's branch is kept for 0.75 s after the mouse, no longer */
    reset(1.0f / 60.0f);
    frame(kD, 10.0f, 0.0f);
    for (int i = 0; i < 120; i++) frame(kD, 0.0f, 0.0f);
    CHECK(s_manual > 40 && s_manual < 60 && vm_read32(kD + 0x1A8) == 0);

    /* the mouse's own stick does not turn the camera as well; the rest of the game still sees it */
    reset(1.0f / 60.0f);
    stick(1.0f, -0.5f); s_axes = 3;
    frame(kD, 100.0f, 0.0f);
    CHECK(near(number(kD + 0x180), -0.08f) && fabsf(s_seen[0]) <= 1.01e-4f && fabsf(s_seen[1]) <= 1.01e-4f);
    CHECK(number(0x8E77F0) == 1.0f && number(0x8E77F4) == -0.5f);

    /* limits, "invert", an axis the game switched off, a camera that is not the player's, a menu */
    reset(1.0f / 60.0f);
    frame(kD, 0.0f, 99999.0f);
    CHECK(near(number(kD + 0x184), 1.41372f));
    reset(1.0f / 60.0f);
    g_mem[0x7D6030] = g_mem[0x7D6031] = 1;
    frame(kD, 100.0f, 100.0f);
    CHECK(near(number(kD + 0x180), 0.08f) && near(number(kD + 0x184), -0.08f));
    reset(1.0f / 60.0f);
    vm_write32(kD + 0x290, 1);
    frame(kD, 100.0f, 100.0f);
    CHECK(number(kD + 0x180) == 0.0f && near(number(kD + 0x184), 0.08f));
    reset(1.0f / 60.0f);
    s_players = false;
    frame(kD, 100.0f, 100.0f);
    s_players = true;
    frame(kD, 0.0f, 0.0f);
    CHECK(number(kD + 0x180) == 0.0f && number(kD + 0x184) == 0.0f && s_manual == 0 && speeds_are_the_games());
    reset(1.0f / 60.0f);
    vm_write32(kView + 0x308, kA);
    s_takes = 0;
    frame(kD, 100.0f, 0.0f);
    CHECK(s_takes == 0 && number(kD + 0x180) == 0.0f);

    /* aiming: as much less as the picture is narrower, within the limits, only while the right stick aims */
    reset(1.0f / 60.0f);
    vm_write32(kView + 0x308, kA); put(kView + 0x2A4, tanf(0.25f)); s_aim_sens = 2.0f;
    stick(1.0f, 1.0f); s_axes = 3;
    frame(kA, 100.0f, 50.0f);
    const float k = 0.0008f * 2.0f * tanf(0.25f) / tanf(0.45f);
    CHECK(near(number(kA + 0x234), -100.0f * k) && near(number(kA + 0x238), -50.0f * k));
    CHECK(s_seen[0] == 0.0f && s_seen[1] == 0.0f && number(0x8E77F0) == 1.0f && number(0x8E77F4) == 1.0f);
    frame(kA, 0.0f, 99999.0f);
    CHECK(near(number(kA + 0x238), -1.0f));
    put(kA + 0x238, -1.2f);                 /* outside: it may come back, and not go further */
    frame(kA, 0.0f, 10.0f);
    CHECK(near(number(kA + 0x238), -1.2f));
    frame(kA, 0.0f, -10.0f);
    CHECK(number(kA + 0x238) > -1.2f);
    const float yaw = number(kA + 0x234);
    vm_write32(kSticks + 4, 2);
    frame(kA, 100.0f, 0.0f);
    CHECK(number(kA + 0x234) == yaw);

    /* a controller: with the hooks every byte is what it is without them, and they write nothing themselves */
    uint8_t* kept = (uint8_t*)malloc(0x1000000);
    for (const uint32_t camera : {kD, kA}) for (const int direct : {1, 0}) {
        int writes[2];
        for (int hooks = 0; hooks < 2; hooks++) {
            reset(1.0f / 60.0f);
            s_direct = direct;
            vm_write32(kView + 0x308, camera);
            g_writes = 0;
            for (int i = 0; i < 90; i++) {
                stick(i < 60 ? 0.7f : 0.0f, i < 40 ? -0.4f : 0.0f);
                frame(camera, 0.0f, 0.0f, hooks != 0);
            }
            writes[hooks] = g_writes;
            if (!hooks) memcpy(kept, g_mem, 0x1000000);
        }
        CHECK(!memcmp(kept, g_mem, 0x1000000) && writes[0] == writes[1]);
    }

    printf(s_fail ? "%d failed\n" : "mouse camera: all passed\n", s_fail);
    return s_fail != 0;
}
