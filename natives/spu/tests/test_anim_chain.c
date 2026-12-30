/* test_anim_chain.c -- do hanging chains (natives/spu/anim_chain.c) hang and swing the same at every frame rate? Without the game: a made-up
 * chain on a joint that stands, runs, stops and turns, at 30 to 600 frames a second.
 *
 *   clang -std=gnu17 -O2 -march=haswell -D_CRT_SECURE_NO_WARNINGS natives/spu/tests/test_anim_chain.c -o test_anim_chain.exe
 * and once more with -march=x86-64-v2. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* what native.h would bring along */
#define NATIVES_SPU_NATIVE_H
#include <immintrin.h>
#include <stdint.h>
typedef struct { int none; } spu_context;
static int g_spu_jobrec_mode;
#undef NATIVES_SPU_NATIVE_H
#include "../anim_module.h"
#include "../anim_mod_math.h"
#define NATIVES_SPU_NATIVE_H
static int am_in_ls(spu_context* c, anim_module_fn f, uint32_t s) { (void)c; (void)f; (void)s; return 0; }
#define SPU_NATIVE(module, entry, fn)
#include "../anim_chain.c"
#include "../anim_module_table.c"

static int g_checks, g_failed;
#define CHECK(c, ...) do { g_checks++; if (!(c)) { g_failed++; printf("FAILED: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

enum { HEAD = 0x100, SHAPES = 0x200, BEFORE = 0x1000, AFTER = 0x1400, POINTS = 0x1800, POSES = 0x2000, MATRICES = 0x3000, SIZE = 0x4000, MOST = 8 };
static uint8_t g_mem[SIZE];
static void P32(uint32_t at, uint32_t v) { v = __builtin_bswap32(v); memcpy(g_mem + at, &v, 4); }
static void PF(uint32_t at, double d) { const float f = (float)d; uint32_t v; memcpy(&v, &f, 4); P32(at, v); }
static float GF(uint32_t at) { return am_f32(g_mem + at, 0); }
static void P4(uint32_t at, double x, double y, double z, double w) { PF(at, x); PF(at + 4, y); PF(at + 8, z); PF(at + 12, w); }

typedef struct { int bones; double length, spring, damping, drag, fall, low, high, turn, out_of_place; } kind;

/* joint 0 = what it hangs on, 1 .. n = the chain's, each bone along x */
static void make(const kind* k)
{
    memset(g_mem, 0, sizeof g_mem);
    PF(HEAD, 1); PF(HEAD + 0x14, 1); PF(HEAD + 0x28, 1);
    P4(HEAD + 0x40, 0, 0.2 * k->fall, -k->fall, 0);        /* with some wind: without any, a chain that is held flat falls to one side or the other */
    P4(HEAD + 0x50, k->length, 0, 0, 0);
    P32(HEAD + 0x60, 2); PF(HEAD + 0x64, k->spring); PF(HEAD + 0x68, k->damping); PF(HEAD + 0x6C, k->drag);
    PF(HEAD + 0x70, 6.2831853); P32(HEAD + 0x78, (uint32_t)k->bones);
    P32(POINTS, POSES); P32(POINTS + 0x10, MATRICES);
    for (int i = -1; i <= k->bones; i++) {
        const uint32_t pose = POSES + 48 * (uint32_t)(i < 0 ? 0 : i), m = MATRICES + 64 * (uint32_t)(i + 1);
        const double x = i < 1 ? 0 : k->length * (i - 1);
        P4(pose, 1, 1, 1, 0); P4(pose + 16, 0, 0, 0, 1); P4(pose + 32, i > 1 ? k->length + (i == 2 ? k->out_of_place : 0) : 0, 0, 0, 1);
        P4(m, 1, 0, 0, x); P4(m + 16, 0, 1, 0, 0); P4(m + 32, 0, 0, 1, 0); P4(m + 48, 1, 1, 1, 0);
    }
    for (int i = 0; i < k->bones; i++) {
        const uint32_t b = SHAPES + BONE * (uint32_t)i;
        PF(b, 1); PF(b + 0x14, 1); PF(b + 0x28, 1);
        P4(b + 0x40, k->length, 0, 0, 0);
        P4(b + 0x50, 0, k->low, -k->turn, 0); P4(b + 0x60, 0, k->high, k->turn, 0);
        P32(b + 0x70, (uint32_t)i + 1); P32(b + 0x74, (uint32_t)i); P32(b + 0x78, 0xFFFFFFFFu);
    }
}
/* where the character is, and its turn */
static void place(double t, double at[2], double* turn)
{
    const double u = t < 1 ? 0 : t < 3 ? t - 1 : 2, v = 600, e = t < 3 ? 0 : t < 3.2 ? t - 3 : 0.2;
    at[0] = (u < 0.2 ? v * u * u / 0.4 : v * (u - 0.1)) + v * (e - e * e / 0.4);
    at[1] = 0;
    *turn = t < 4.5 ? 0 : t < 4.8 ? 1.5707963 * (t - 4.5) / 0.3 : 1.5707963;
}
enum { SECONDS = 7, LOOKS = SECONDS * 30 };
/* the last bone's end 30 times a second, against the character */
static int swing_at(const kind* k, int rate, double (*out)[3])
{
    static const uint16_t names[8] = { HEAD | 0, SHAPES & 0xFFF0, 0, BEFORE, AFTER, POINTS, 0, 0 };
    uint8_t args[16];
    for (int i = 0; i < 8; i++) { args[2 * i] = (uint8_t)(names[i] >> 8); args[2 * i + 1] = (uint8_t)names[i]; }
    make(k);
    for (int i = 0; i < k->bones; i++) P4(BEFORE + 16 + 32 * (uint32_t)i, k->length * (i + 1), 0, 0, 1);
    anim_mem m = { g_mem, 0, SIZE, 0xFFFFFu, 0, 0 };
    const anim_call c = { &m, { 0 }, args };
    PF(HEAD + 0x74, 1.0 / rate);
    for (int f = 1; f <= SECONDS * rate; f++) {
        double at[2], a;
        place((double)f / rate, at, &a);
        P4(HEAD, cos(a), sin(a), 0, 0); P4(HEAD + 0x10, -sin(a), cos(a), 0, 0); P4(HEAD + 0x30, at[0], at[1], 0, 1);
        if (!anim_chain(&c)) return 0;
        const uint32_t end = AFTER + 16 + 32 * (uint32_t)(k->bones - 1);
        if (f % (rate / 30) == 0) { double* const o = out[f / (rate / 30) - 1]; o[0] = GF(end) - at[0]; o[1] = GF(end + 4) - at[1]; o[2] = GF(end + 8); }
        memcpy(g_mem + BEFORE, g_mem + AFTER, 16 + 32 * (size_t)k->bones);
    }
    return 1;
}

int main(void)
{
    static const kind kinds[] = {
        { 1, 15, 25, 5, 5, 1200, -6.3, 6.3, 6.3, 0 }, { 1, 20, 5, 2, 2, 0, -0.3, 0.3, 0.3, 0 }, { 6, 6, 11, 11, 11, 1200, -6.3, 6.3, 6.3, 0 },
        { 8, 8, 20, 10, 7, 1200, -0.7, 0.1, 6.3, 0 }, { 7, 7, 2, 15, 10, 1500, -6.3, 6.3, 6.3, 0 }, { 5, 20, 7, 7, 7, 3000, -6.3, 6.3, 6.3, 5 },
    };
    static const int rates[] = { 30, 60, 90, 120, 150, 240, 300, 600 };
    static double usual[LOOKS][3], now[LOOKS][3];
    for (double x = 0.05; x < 1.0; x += 0.05)
        for (double k = 0.1; k < 1.0; k += 0.1) CHECK(fabs(part_of_a_step(k, x) - pow(k, x)) < 1e-5, "%g to the power of %g is not %g", k, x, part_of_a_step(k, x));
    for (int even = 0; even < 2; even++)
        for (size_t i = 0; i < sizeof kinds / sizeof *kinds; i++) {
            const kind* const k = &kinds[i];
            s_even = even;
            printf("%s, %d bones of %g, spring %g damping %g + %g%s\n    off at the end, as a mean and at most:", even ? "here" : "the game's way", k->bones, k->length, k->spring,
                   k->damping, k->drag, k->out_of_place != 0 ? ", the second joint out of place" : "");
            for (size_t r = 0; r < sizeof rates / sizeof *rates; r++) {
                double sum = 0, most = 0, rest = 0;
                CHECK(swing_at(k, rates[r], r ? now : usual), "given back");
                if (!r) continue;
                for (int l = 0; l < LOOKS; l++) {
                    const double* const a = usual[l], *const b = now[l];
                    const double d = sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
                    sum += d / LOOKS;
                    if (d > most) most = d;
                    rest = d;
                }
                printf("  %d: %.2f %.1f", rates[r], sum, most);
                if (even) {
                    const double whole = k->bones * k->length;
                    CHECK(sum < (rates[r] == 60 ? 0.01 : 0.07) * whole, "at %d it is %g of %g away as a mean", rates[r], sum, whole);
                    CHECK(rest < 0.04 * whole, "at %d it comes to rest %g of %g away", rates[r], rest, whole);
                }
            }
            printf("\n");
        }
    /* recorded jobs get the game's own steps */
    g_spu_jobrec_mode = 1;
    CHECK(swing_at(&kinds[2], 300, now), "given back");
    s_even = 0;
    g_spu_jobrec_mode = 0;
    CHECK(swing_at(&kinds[2], 300, usual) && !memcmp(usual, now, sizeof now), "a recorded job is not worked out in the game's way");
    printf("hanging chains: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
