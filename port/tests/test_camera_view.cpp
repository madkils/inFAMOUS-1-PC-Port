/*
 * port/camera_view.cpp against a small guest memory: which views get a mark, what is in it, that no register changes, what happens
 * when the command buffer is full, and which pictures ask for a cut. Whether the addresses are right needs the game.
 *
 *   clang++ -std=c++20 -Iport/tests -Iengine/include port/tests/test_camera_view.cpp -o t.exe && t.exe
 */
#include "../camera_view.cpp"

uint8_t* g_mem;
int g_writes;

namespace {
int s_fail, s_begun, s_cuts, s_rooms, s_sent;
bool s_room = true;
title_camera s_got;
ppu_hook_fn s_hook[2];
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); s_fail++; } } while (0)
const uint32_t kBuffer = 0x008E40D4, kWords = 0x00B00000, kView = 0x00A20000, kShadow = 0x00A30000, kOther = 0x00A40000;
void put(uint32_t a, float f) { uint32_t v; memcpy(&v, &f, 4); vm_write32(a, v); }
void view(uint32_t at, uint32_t kind, uint8_t listed)
{
    vm_write32(at + 0x284, kind); g_mem[at + 0x2C2] = listed;
    for (uint32_t i = 0; i < 16; i++) put(at + 0x470 + 4 * i, (float)(i + 1));
    for (uint32_t i = 0; i < 3; i++) put(at + 0x4B0 + 4 * i, 1000.0f * (float)(i + 1));
    put(at + 0x288, 10.0f); put(at + 0x28C, 1e6f); put(at + 0x2A0, 0.86f); put(at + 0x2A4, 0.48f);
}
void begin_body(ppu_context*) { s_begun++; }
void cut_body(ppu_context*) { s_cuts++; }
/* one view's commands begin; returns the words written */
uint32_t draw(uint32_t at)
{
    ppu_context c, was; memset(&c, 0x5A, sizeof c);
    c.gpr[3] = at + 0x380; was = c;
    const uint32_t from = vm_read32(kBuffer + 8);
    s_hook[0](&c, begin_body);
    CHECK(!memcmp(&c, &was, sizeof c));
    return (vm_read32(kBuffer + 8) - from) / 4;
}
void cut(uint32_t at, uint32_t kind) { ppu_context c; memset(&c, 0, sizeof c); c.gpr[3] = at; c.gpr[4] = kind; s_hook[1](&c, cut_body); }
}   /* namespace */

extern "C" {
int ppu_hook_exists(uint32_t) { return 1; }
int ppu_hook_set(uint32_t a, ppu_hook_fn f) { CHECK(a == 0xB1470 || a == 0x3321B8); s_hook[a != 0xB1470] = f; return 1; }
ppu_hook_fn ppu_hook_get(uint32_t) { return nullptr; }
void ppu_hook_call(ppu_context* c, ppu_hook_body b) { b(c); }
uint32_t title_camera_send(const title_camera* c) { s_got = *c; return 700u + (uint32_t)++s_sent; }
void ps3_indirect_call_to(ppu_context* c, uint32_t f)
{
    CHECK(f == 0x3AA4C0 && c->gpr[3] == kBuffer && c->gpr[4] == 3);
    s_rooms++; for (auto& r : c->gpr) r = 0;
    if (s_room) vm_write32(kBuffer + 8, kWords);
}
}

int main()
{
    g_mem = (uint8_t*)calloc(1, 0x1000000);
    vm_write32(0x9689A4, kBuffer);
    vm_write32(kBuffer, kWords); vm_write32(kBuffer + 4, kWords + 0x100); vm_write32(kBuffer + 8, kWords);
    view(kView, 0x21, 1); view(kShadow, 0x02, 0); view(kOther, 0x21, 0);
#ifdef _WIN32
    _putenv("PS3_UP_CAMERA="); _putenv("PS3_ASPECT_HUD_AFTER="); _putenv("PS3_PC_CAMERA=");
#else
    unsetenv("PS3_UP_CAMERA"); unsetenv("PS3_ASPECT_HUD_AFTER"); unsetenv("PS3_PC_CAMERA");
#endif
    camera_view_announce(); camera_view_init(); CHECK(!s_hook[0]);          /* without the end of the scene: nothing */
    ps3_setting_setenv("PS3_ASPECT_HUD_AFTER", "1"); ps3_setting_setenv("PS3_PC_CAMERA", "0");
    camera_view_announce(); camera_view_init(); CHECK(!s_hook[0]);          /* off */
    ps3_setting_setenv("PS3_PC_CAMERA", "1");
    camera_view_announce(); camera_view_init(); CHECK(s_hook[0] && s_hook[1] && !strcmp(getenv("PS3_UP_CAMERA"), "title"));

    /* the marks in the stencil: water by itself, moving textures only when asked for */
    const auto marks = [](const char* moving, const char* water, const char* react, const char* bits) {
        static const char* const names[] = {"PS3RECOMP_UP_FSR2_REACT", "PS3RECOMP_SMAAT_SLIDES", "PS3RECOMP_STENCIL_MARKS"};
        for (const char* n : names) ps3_setting_setenv(n, "");
        ps3_setting_setenv("PS3_PC_MOVING_TEX", moving); ps3_setting_setenv("PS3_PC_WATER_MASK", water);
        camera_view_announce();
        const char *r = getenv("PS3RECOMP_UP_FSR2_REACT"), *s = getenv("PS3RECOMP_SMAAT_SLIDES"), *b = getenv("PS3RECOMP_STENCIL_MARKS");
        return !strcmp(r ? r : "", react) && !strcmp(s ? s : "", *bits ? react : "") && !strcmp(b ? b : "", bits);
    };
    CHECK(!strcmp(getenv("PS3RECOMP_UP_FSR2_REACT"), "0x0,0.00,0x20,0.50") && !strcmp(getenv("PS3RECOMP_STENCIL_MARKS"), "0x20,0x0"));
    CHECK(marks("", "", "0x0,0.00,0x20,0.50", "0x20,0x0"));
    CHECK(marks("0", "0", "0", ""));
    CHECK(marks("0.6", "0", "0x40,0.60,0x0,0.00", "0x40,0x60"));
    CHECK(marks("0.3", "1", "0x40,0.30,0x20,0.90", "0x60,0x60"));
    ps3_setting_setenv("PS3_PC_FILM_MASK", "0.6");                          /* televisions: the same bit, the larger share */
    CHECK(marks("", "", "0x40,0.60,0x20,0.50", "0x60,0x60"));
    CHECK(marks("0.8", "0", "0x40,0.80,0x0,0.00", "0x40,0x60"));
    ps3_setting_setenv("PS3_PC_FILM_MASK", "");

    CHECK(draw(kShadow) == 0 && draw(kOther) == 0 && s_sent == 0 && s_begun == 2);
    CHECK(draw(kView) == 3 && s_sent == 1 && s_begun == 3);
    CHECK(vm_read32(kWords) == 0x00080100 && vm_read32(kWords + 4) == 0x5443414D && vm_read32(kWords + 8) == 701);
    CHECK(s_got.vp[0] == 1 && s_got.vp[15] == 16 && s_got.eye[2] == 3000 && s_got.znear == 10 && s_got.zfar == 1e6f && s_got.tan_x == 0.86f && s_got.tan_y == 0.48f);
    CHECK(s_got.cut == 1); draw(kView); CHECK(s_got.cut == 0);              /* the first one; then it goes on */
    cut(kView, 2); cut(kView, 0); draw(kView); CHECK(s_got.cut == 0);
    cut(kView, 1); for (int i = 0; i < 5; i++) { draw(kView); CHECK(s_got.cut == (i < 3)); }
    cut(kOther, 1); draw(kView); CHECK(s_got.cut == 0 && s_cuts == 4);       /* another view's cut */
    vm_write32(kBuffer + 8, kWords + 0xF8); CHECK(s_rooms == 0); draw(kView);
    CHECK(s_rooms == 1 && vm_read32(kBuffer + 8) == kWords + 12);            /* full: the game makes room */
    s_room = false; vm_write32(kBuffer + 8, kWords + 0xF8); const int sent = s_sent;
    CHECK(draw(kView) == 0 && s_sent == sent);                              /* none: no mark, nothing overwritten */
    printf("%s\n", s_fail ? "FAILED" : "ok");
    return s_fail != 0;
}
