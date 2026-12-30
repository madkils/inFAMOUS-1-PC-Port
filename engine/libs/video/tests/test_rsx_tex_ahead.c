/* PS3_TEX_AHEAD through the whole draw engine: textures handed over as the loader brings them in, then drawn. The backend here keeps the
 * hash of every texture's pixels, and each draw writes down which pixels it reads: with the switch and without it that must be the same.
 * With it no texture may be made at a draw unless the game rewrote it. test_rsx_tex_ahead_win.py runs both and compares.
 *     test_rsx_tex_ahead <log file>
 * The last line says what was made at the draws of each part. */
#define main test_rsx_draw_engine_main
#include "test_rsx_draw_engine.c"
#undef main
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
volatile u32 g_gcm_xlate_gen = 1;

static u64 s_pix[STUB_MAX_OBJECTS];                      /* by handle: the hash of all its levels */
static u32 k_create(void* u, rsx_be_format f, u32 w, u32 h, u32 mips, u32 faces, u32 remap, u32 fmt)
{
    const u32 t = stub_texture_create(u, f, w, h, mips, faces, remap, fmt);
    s_pix[t] = 1469598103934665603ull;
    return t;
}
static void k_upload(void* u, u32 t, u32 face, u32 mip, u32 w, u32 h, const void* src, u32 row, u32 rows)
{
    const u8* p = (const u8*)src;
    u64 x = s_pix[t] ^ (face << 8 | mip);
    for (u32 i = 0; i < row * rows; i++) x = (x ^ p[i]) * 1099511628211ull;
    s_pix[t] = x;
    stub_texture_upload(u, t, face, mip, w, h, src, row, rows);
}

static u32 s_rng = 12345;
static u32 rnd(void) { s_rng ^= s_rng << 13; s_rng ^= s_rng >> 17; s_rng ^= s_rng << 5; return s_rng; }
static void fill(u32 off, u32 side) { u32* p = (u32*)(vm_base + GUEST_LOCAL_EA + off); for (u32 i = 0; i < side * side; i++) p[i] = rnd(); }
static void copy(u32 to, u32 from, u32 side) { memcpy(vm_base + GUEST_LOCAL_EA + to, vm_base + GUEST_LOCAL_EA + from, side * side * 4u); }

/* the 11 words of the texture bind_texture_unit_size binds */
static u32 hand_over(u32 off, u32 side, int loading)
{
    const u32 d[11] = { off, 1u | 2u << 4 | (0x85u | 0x20u) << 8 | 1u << 16, 0, 0x80000000u, 0xAAE4u, 0, side << 16 | side, 0, 1u << 20 | side * 4u, 0, 0 };
    return rsx_draw_engine_tex_ahead(d, loading);
}
static int wait_for(u32 number, int uploaded)            /* a second at most; uploaded: a frame ends every turn */
{
    for (u32 i = 0; i < 500; i++) {
        if (rsx_draw_engine_tex_ahead_ready(number, uploaded)) return 1;
        Sleep(2);
        if (uploaded) rsx_draw_engine_present();
    }
    return 0;
}
static FILE* s_log;
static void draw_one(const char* part, u32 off, u32 side)
{
    bind_texture_unit_size(RSX_LOCATION_LOCAL, off, side, side);
    draw_triangle();
    fprintf(s_log, "%s %X %016llX\n", part, off, (unsigned long long)s_pix[stub.bound_tex[0]]);
}
static void frames(u32 n) { while (n--) rsx_draw_engine_present(); }

int main(int argc, char** argv)
{
    if (argc < 2 || !(s_log = fopen(argv[1], "wb"))) return 2;
    vm_base = (u8*)VirtualAlloc((void*)(uintptr_t)0x300000000ull, GUEST_BYTES, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!vm_base) return 2;
    ppu_vm_size = GUEST_BYTES;
    for (u32 i = 0; i < 12; i++) put_f32_be(VTX_OFFSET + i * 4, 1.0f);
    engine_up();
    rsx_draw_backend be = g_stub_backend;
    be.texture_create = k_create; be.texture_upload = k_upload;
    rsx_draw_engine_set_backend(&be);
    const int on = rsx_draw_engine_tex_ahead_start();
    int made[5], at, bad = 0;
    enum { LOAD = 0x100000, PLAY = 0x200000, REUSE = 0x500000, MOVED = 0x600000 };

    /* 1. a loading screen: all of it is there for the first picture, however much it is */
    u32 last = 0;
    for (u32 i = 0; i < 32; i++) { fill(LOAD + i * 0x4000u, 64); last = hand_over(LOAD + i * 0x4000u, 64, 1); }
    bad |= on && !last;
    bad |= !wait_for(last, 0) << 1;
    frames(1);
    bad |= !rsx_draw_engine_tex_ahead_ready(last, 1) << 2;
    at = stub.n_texture_create;
    for (u32 i = 0; i < 32; i++) draw_one("load", LOAD + i * 0x4000u, 64);
    made[0] = stub.n_texture_create - at;

    /* 2. in play: 3 MB come in; the first frame takes 2 MB of it, and all is in before the package may go on */
    for (u32 i = 0; i < 48; i++) { fill(PLAY + i * 0x10000u, 128); last = hand_over(PLAY + i * 0x10000u, 128, 0); }
    bad |= !wait_for(last, 0) << 3;
    at = stub.n_texture_create;
    frames(1);
    bad |= (on && (stub.n_texture_create - at >= 48 || rsx_draw_engine_tex_ahead_ready(last, 1))) << 6;
    bad |= !wait_for(last, 1) << 7;
    at = stub.n_texture_create;
    for (u32 i = 0; i < 48; i++) draw_one("play", PLAY + i * 0x10000u, 128);
    made[1] = stub.n_texture_create - at;

    /* 3. the memory gets other contents after the conversion: the pixels drawn are the new ones */
    for (u32 i = 0; i < 8; i++) { fill(REUSE + i * 0x4000u, 64); last = hand_over(REUSE + i * 0x4000u, 64, 1); }
    bad |= !wait_for(last, 0) << 4;
    for (u32 i = 0; i < 8; i++) fill(REUSE + i * 0x4000u, 64);
    frames(1);
    at = stub.n_texture_create;
    for (u32 i = 0; i < 8; i++) draw_one("reuse", REUSE + i * 0x4000u, 64);
    made[2] = stub.n_texture_create - at;

    /* 4. the same textures at another place, their old place used for something else: nothing is uploaded, ahead or at the draw */
    frames(700);
    at = stub.n_texture_create;
    for (u32 i = 0; i < 32; i++) {
        copy(MOVED + i * 0x4000u, LOAD + i * 0x4000u, 64); fill(LOAD + i * 0x4000u, 64);
        last = hand_over(MOVED + i * 0x4000u, 64, 1);
    }
    bad |= !wait_for(last, 0) << 5;
    frames(1);
    for (u32 i = 0; i < 32; i++) draw_one("moved", MOVED + i * 0x4000u, 64);
    made[3] = stub.n_texture_create - at;

    /* 5. the old places drawn again: they gave their pictures away and must show what is there now */
    frames(1);
    at = stub.n_texture_create;
    for (u32 i = 0; i < 32; i++) draw_one("old place", LOAD + i * 0x4000u, 64);
    for (u32 i = 0; i < 32; i++) draw_one("moved again", MOVED + i * 0x4000u, 64);
    made[4] = stub.n_texture_create - at;

    fclose(s_log);
    printf("on %d checks failed %X, made at the draws: load %d play %d reuse %d moved %d old %d\n", on, (unsigned)bad, made[0], made[1], made[2], made[3], made[4]);
    engine_down();
    return bad != 0;
}
