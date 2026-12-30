/*
 * port/wide_view.cpp against a small guest memory: what the game's tangents become at each shape of the picture and with the player's
 * field of view, that nothing changes at 16:9 and 100 %, and where a piece of the HUD goes. Whether the addresses are right needs the game.
 *
 *   clang++ -std=c++20 -Iport/tests -Iengine/include port/tests/test_wide_view.cpp -o t.exe && t.exe
 */
#include "../wide_view.cpp"

uint8_t* g_mem;
int g_writes;

namespace {
int s_fail, s_bodies;
unsigned s_n = 16, s_d = 9, s_said, s_ask;
ppu_hook_fn s_tan, s_place;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); s_fail++; } } while (0)
void tan_body(ppu_context* c) { s_bodies++; c->fpr[1] = (double)tanf((float)c->fpr[1]); }
void place_body(ppu_context*) { s_bodies++; }
bool near_to(double a, double b, double e = 1e-4) { return fabs(a - b) <= e * (1.0 + fabs(b)); }
double call(uint32_t lr, double angle) { ppu_context c; memset(&c, 0, sizeof c); c.lr = lr; c.fpr[1] = (double)(float)angle; s_tan(&c, tan_body); return c.fpr[1]; }
/* 1280 / 720 as the game divides them, through its pointers */
double shape() { return (double)vm_read32(vm_read32(0x76C160)) / (double)vm_read32(vm_read32(0x76C164)); }
void start(unsigned n, unsigned d)
{
    s_n = n; s_d = d; s_said = 0; s_wider = s_taller = 1.0f; s_on = true;
    vm_write32(0x76C160, 0x786C40); vm_write32(0x76C164, 0x786C3C); vm_write32(0x786C40, 1280); vm_write32(0x786C3C, 720);
    for (uint32_t a = 0x71FF80; a < 0x720000; a += 4) vm_write32(a, 0);
    s_hud_wish[0] = s_hud_wish[1] = 0; s_nwere = 0; s_follows = false;
    wide_view_init();
}
}   /* namespace */

extern "C" {
void ps3_hud_world_ticked(void) {}
void rsx_draw_engine_wide_marker(float, float) {}
int ppu_hook_exists(uint32_t) { return 1; }
int ppu_hook_set(uint32_t a, ppu_hook_fn f) { CHECK(a == 0x445270 || a == 0x31DE98); (a == 0x445270 ? s_tan : s_place) = f; return 1; }
ppu_hook_fn ppu_hook_get(uint32_t) { return nullptr; }
void ppu_hook_call(ppu_context* c, ppu_hook_body b) { b(c); }
int ps3_aspect_wanted(unsigned* n, unsigned* d) { *n = s_n; *d = s_d; return s_n * 9 != s_d * 16; }
void ps3_aspect_game_set(unsigned w, unsigned h) { CHECK(h == 720); s_said = w; }
void ps3_aspect_live(void) {}
unsigned ps3_aspect_asked(void) { return s_ask != s_said ? s_ask : 0; }
/* 0x332740: a view's field of view, as the game does it */
void ps3_indirect_call_to(ppu_context* c, uint32_t target)
{
    CHECK(target == 0x332740 && (uint32_t)c->gpr[2] == 0x78BFC0);
    const uint32_t view = (uint32_t)c->gpr[3];
    const float angle = (float)c->fpr[1];
    if (number(view + 0x294) == angle) return;
    put(view + 0x294, angle);
    c->fpr[1] = angle * 0.5f; c->lr = 0x332780;
    s_tan(c, tan_body);
    put(view + 0x2A4, (float)c->fpr[1]); put(view + 0x2A0, (float)c->fpr[1] * number(view + 0x29C));
}
}

int main()
{
    g_mem = (uint8_t*)calloc(1, 0x1000000);
    const double wide = 16.0 / 9.0;

    start(16, 9);
    CHECK(s_said == 1280 && shape() == wide && !vm_read32(0x71FFE0) && !vm_read32(0x71FFE4));
    for (double fov = 0.2; fov < 1.3; fov += 0.1) {
        CHECK(near_to(call(0x332780, fov / 2), tan(fov / 2)));
        CHECK(near_to(call(0x2E443C, fov / 2 * wide - 0.1), tan(fov / 2 * wide - 0.1)));
        CHECK(near_to(call(0x2F5964, fov / 2 * wide - 0.1), tan(fov / 2 * wide - 0.1)));
    }
    s_bodies = 0; CHECK(near_to(call(0xC412C, 0.7), tan(0.7))); CHECK(s_bodies == 1);

    static const unsigned shapes[][3] = { { 4, 3, 960 }, { 16, 10, 1152 }, { 43, 18, 1720 }, { 64, 27, 1707 }, { 32, 9, 2560 }, { 5, 4, 900 } };
    for (const auto& s : shapes) {
        start(s[0], s[1]);
        CHECK(s_said == s[2] && vm_read32(0x786C40) == 1280);
        const double a = shape();
        for (const int percent : { 70, 100, 130 }) {
            char b[8]; snprintf(b, sizeof b, "%d", percent); fov_apply(b);
            const double y = call(0x332780, 0.45), x = y * a, y16 = tan(0.45 * percent / 100), x16 = y16 * wide;
            CHECK(y >= y16 * 0.999 && x >= x16 * 0.999);                    /* never less than 16:9 shows */
            CHECK(near_to(y, y16, 2e-3) || near_to(x, x16, 2e-3));          /* and more in one direction only */
            CHECK(near_to(wide_view_tangent(0.45f), y));
            for (const uint32_t who : { 0x2E443Cu, 0x2F5964u }) {           /* people and cars: just inside the edge, at every shape */
                const double plane = call(who, 0.45 * a - 0.1);
                CHECK(plane > 0.85 * x && plane < 1.15 * x);
            }
        }
        fov_apply("100");
        ppu_context c; memset(&c, 0, sizeof c);
        const float at[2] = { 0.5f, -0.25f };
        for (int i = 0; i < 2; i++) { uint32_t v; memcpy(&v, &at[i], 4); c.vr[2].w[i] = __builtin_bswap32(v); }
        s_place(&c, place_body);
        float to[2]; for (int i = 0; i < 2; i++) { const uint32_t v = __builtin_bswap32(c.vr[2].w[i]); memcpy(&to[i], &v, 4); }
        /* the HUD's 16:9 rectangle is as high as a wide picture, as wide as a narrow one */
        const double w = s[2], h = 720, rw = w * 9 > h * 16 ? h * wide : w, rh = w * 9 > h * 16 ? h : w / wide;
        CHECK(near_to(to[0] * rw / 2, at[0] * w / 2, 2e-3) && near_to(to[1] * rh / 2, at[1] * h / 2, 2e-3));
    }

    /* the field of view while playing: each view once, by a hair */
    static ppu_context none;
    s_ask = s_said;
    vm_write32(0x7CD080, 0xA00000); vm_write32(0x914DB4, 0xA00000); put(0xA00000 + 0x294, 0.9f);
    wide_view_frame(&none, true); CHECK(number(0xA00294) == 0.9f);
    fov_apply("120"); wide_view_frame(&none, true); CHECK(number(0xA00294) != 0.9f && near_to(number(0xA00294), 0.9, 2e-4));
    const float once = number(0xA00294); wide_view_frame(&none, true); CHECK(number(0xA00294) == once);
    fov_apply("100"); wide_view_frame(&none, true);

    /* the window becomes another one while playing: two of the picture's views, a square one, and one whose memory is something else's by now */
    start(16, 9); s_ask = s_said;
    ppu_context c; memset(&c, 0, sizeof c);
    const uint32_t views[4] = { 0xA10000, 0xA20000, 0xA30000, 0xA40000 };
    for (int i = 0; i < 4; i++) {
        vm_write32(views[i], i == 1 ? 0x72BDF8 : 0x730188);
        put(views[i] + 0x29C, i == 2 ? 1.0f : 1280.0f / 720.0f); put(views[i] + 0x294, 0.0f);
        c.gpr[2] = 0x78BFC0; c.gpr[3] = views[i]; c.fpr[1] = 0.9; ps3_indirect_call_to(&c, 0x332740);
    }
    vm_write32(views[3], 0x12345678);
    for (const unsigned w : { 2560u, 1720u, 960u, 1280u, 2560u }) {
        s_ask = w;
        wide_view_frame(&c, true);
        CHECK(s_said == w && near_to(shape(), w / 720.0) && !ps3_aspect_asked());
        const double y = tan(0.45) * (w < 1280 ? 1280.0 / w : 1.0);
        for (int i = 0; i < 2; i++) CHECK(near_to(number(views[i] + 0x2A4), y) && near_to(number(views[i] + 0x2A0), y * w / 720.0) && number(views[i] + 0x294) == 0.9f);
        CHECK(number(views[2] + 0x29C) == 1.0f && number(views[3] + 0x29C) == 1280.0f / 720.0f);
        /* the HUD: as far out as on 21:9, never past the picture */
        const uint32_t way = vm_read32(0x71FFE0), part = vm_read32(0x71FFE4);
        const double more = w > 1280 ? w / 1280.0 : 1280.0 / w, out = 1.0 + (more - 1.0) * part / 32767.0;
        CHECK(way == (w > 1280 ? 1u : w < 1280 ? 2u : 0u) && (w == 1280 ? !part : part <= 32767 && near_to(out, more < 1.35 ? more : 1.35, 1e-3)));
    }
    edges_apply("0"); wide_view_frame(&c, true); CHECK(vm_read32(0x71FFE0) == 1 && !vm_read32(0x71FFE4));
    edges_apply("1"); wide_view_frame(&c, true); CHECK(vm_read32(0x71FFE4) > 0);
    c.gpr[3] = 0xABC000; s_place(&c, place_body); s_place(&c, place_body);
    CHECK(vm_read32(0x71FF80) == 0xABC000 && !vm_read32(0x71FF84));

    printf(s_fail ? "%d FAILED\n" : "wide view: all right\n", s_fail);
    return s_fail != 0;
}
