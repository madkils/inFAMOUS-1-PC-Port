/* rsx_outside.h: a program taken as "moves a box to a box" gives the same place as its instructions one by one, for random programs, constants
 * and vertices; and a box that is said to lie outside has no vertex inside. No engine, no GPU:
 *   clang-cl /O2 -msse4.2 tests/test_rsx_outside.c && test_rsx_outside */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "../rsx_outside.h"

static uint32_t s_rng = 1;
static uint32_t rnd(uint32_t n) { s_rng = s_rng * 1664525u + 1013904223u; return (s_rng >> 8) % n; }
static float num(float most) { return ((float)rnd(20001) / 10000.0f - 1.0f) * most; }
static void put(uint8_t* p, uint32_t w) { p[0] = (uint8_t)w; p[1] = (uint8_t)(w >> 8); p[2] = (uint8_t)(w >> 16); p[3] = (uint8_t)(w >> 24); }

typedef struct { uint32_t vec, sca, vm, sm, vto, sto, out, owner, input, row, src[3], abs, sat, cond, indexed; } ins;
static uint32_t source(uint32_t type, uint32_t reg, uint32_t swz, uint32_t neg) { return type | reg << 2 | swz << 8 | neg << 16; }
#define SAME 0x1Bu                              /* x y z w */
static void code(uint8_t* p, const ins* i, int end)
{
    const uint32_t m = (i->vm & 1) << 16 | (i->vm >> 1 & 1) << 15 | (i->vm >> 2 & 1) << 14 | (i->vm >> 3 & 1) << 13;
    const uint32_t s = (i->sm & 1) << 20 | (i->sm >> 1 & 1) << 19 | (i->sm >> 2 & 1) << 18 | (i->sm >> 3 & 1) << 17;
    put(p, i->cond << 13 | (i->cond ? 2u : 7u) << 10 | i->vto << 15 | i->abs << 21 | i->sat << 26 | i->owner << 30);
    put(p + 4, i->src[0] >> 9 | i->input << 8 | i->row << 12 | i->vec << 22 | i->sca << 27);
    put(p + 8, i->src[2] >> 11 | i->src[1] << 6 | (i->src[0] & 0x1FF) << 23);
    put(p + 12, (uint32_t)end | i->indexed << 1 | i->out << 2 | i->sto << 7 | m | s | (i->src[2] & 0x7FF) << 21);
}
static uint32_t any_source(uint32_t odd)
{
    const uint32_t t = rnd(8);
    return source(t < 3 ? 1 : t < 5 ? 2 : 3, t < 3 ? rnd(4) : 0, rnd(3) ? SAME : rnd(256), !rnd(5)) + 0 * odd;
}
/* the usual ways to the position: four products with a row, or a sum of columns; anything around it */
static uint32_t program(uint8_t* p, uint32_t kind)
{
    uint32_t n = 0;
    ins z = { .vto = 63, .sto = 63, .out = 31, .owner = 1 };
    if (kind == 0) {
        for (uint32_t k = 0; k < 4; k++) {
            ins i = z; i.vec = k < 2 ? OUT_DP4 : OUT_DPH; i.vm = 1u << k; i.out = 0; i.row = 4 + k;
            i.src[0] = source(2, 0, SAME, 0); i.src[1] = source(3, 0, SAME, 0); i.src[2] = source(1, 0, SAME, 0);
            code(p + 16 * n++, &i, k == 3);
        }
    } else if (kind == 1) {
        for (uint32_t k = 0; k < 4; k++) {      /* r1 = c[k] * v0.k (+ r1), then o0 = r1 + c7 */
            ins i = z; i.vec = k == 3 ? OUT_ADD : k ? OUT_MAD : OUT_MUL; i.vm = 15; i.row = 4 + k;
            if (k == 3) { i.out = 0; i.src[0] = source(1, 1, SAME, 0); i.src[1] = source(1, 0, SAME, 0); i.src[2] = source(3, 0, SAME, 0); }
            else { i.vto = 1; i.src[0] = source(3, 0, SAME, 0); i.src[1] = source(2, 0, k * 0x55u, 0); i.src[2] = source(1, 1, SAME, 0); }
            code(p + 16 * n++, &i, k == 3);
        }
    } else {
        const uint32_t len = 1 + rnd(9);
        for (uint32_t k = 0; k < len; k++) {
            ins i = z;
            const uint32_t odd = !rnd(24);
            i.vec = rnd(12) ? 1 + rnd(7) : rnd(26); i.vm = rnd(3) ? 15 : rnd(16); i.input = !rnd(12); i.row = rnd(12);
            i.sca = rnd(4) ? 0 : rnd(6) ? 1 : rnd(17); i.sm = i.sca ? 1 + rnd(15) : 0;
            for (uint32_t c = 0; c < 3; c++) i.src[c] = any_source(odd);
            i.vto = rnd(4) ? rnd(4) : 63; i.sto = i.sca && rnd(2) ? rnd(4) : 63; i.out = k + 1 == len || !rnd(4) ? 0 : rnd(3) ? 31 : 1 + rnd(20); i.owner = !!rnd(5);
            if (odd) { i.abs = rnd(8); i.sat = !rnd(3); i.cond = !rnd(3); i.indexed = !rnd(3); }
            code(p + 16 * n++, &i, k + 1 == len);
        }
    }
    return n;
}

int main(int argc, char** argv)
{
    static uint8_t text[16 * 16];
    static uint32_t rows[512][4];
    static out_prog P;
    uint32_t bad = 0, taken = 0, moves = 0, outside = 0, inside = 0, odd = 0;
    const uint32_t rounds = 400000;
    s_rng = argc > 1 ? (uint32_t)atoi(argv[1]) : 1;
    for (uint32_t r = 0; r < rounds && bad < 10; r++) {
        const uint32_t kind = rnd(4) < 1 ? rnd(2) : 2, n = program(text, kind);
        const int ok = out_prog_make(text, n, &P);
        if (kind < 2 && !ok) { printf("a usual program was not taken (%u)\n", kind); bad++; }
        for (uint32_t k = 0; k < 48; k++) { const float f = k / 4 == 7 && k % 4 == 3 ? 3.0f + num(1.0f) : num(rnd(3) ? 1.0f : 40.0f); memcpy(&rows[k / 4][k % 4], &f, 4); }
        if (kind == 0) for (uint32_t k = 0; k < 3; k++) { const float f = num(0.2f); memcpy(&rows[7][k], &f, 4); }
        const float mid[3] = { num(20), num(20), num(20) }, half = 0.1f + (float)rnd(40) / 10.0f;
        float at[8][4], pos[8][4], b[6] = { 1e30f, -1e30f, 1e30f, -1e30f, 1e30f, -1e30f };
        int none = 0;
        for (uint32_t v = 0; v < 8; v++) {
            for (int c = 0; c < 3; c++) { at[v][c] = mid[c] + num(half); if (at[v][c] < b[2 * c]) b[2 * c] = at[v][c]; if (at[v][c] > b[2 * c + 1]) b[2 * c + 1] = at[v][c]; }
            at[v][3] = 1.0f;
            out_vertex(text, n, (const uint32_t (*)[4])rows, at[v], pos[v]);
            for (int c = 0; c < 4; c++) none |= pos[v][c] != pos[v][c];
        }
        if (!ok) { odd++; continue; }
        taken++;
        __m128 clip[4];
        out_prog_run(&P, (const uint32_t (*)[4])rows, clip);
        if (none) { printf("round %u: taken, though not to be told\n", r); bad++; continue; }
        for (uint32_t v = 0; v < 8; v++) for (int c = 0; c < 4; c++) {
            float f[4], size = 0, sum = 0;
            _mm_storeu_ps(f, clip[c]);
            for (int k = 0; k < 4; k++) { sum += f[k] * at[v][k]; size += fabsf(f[k] * at[v][k]); }
            if (fabsf(sum - pos[v][c]) > 1e-3f * (size + fabsf(pos[v][c]) + 1.0f) && size < 1e6f) { printf("round %u (%u): number %d is %g, not %g\n", r, kind, c, sum, pos[v][c]); bad++; v = 8; break; }
        }
        for (int c = 0; c < 4; c++) { float f[4]; _mm_storeu_ps(f, clip[c]); moves += f[0] != 0 || f[1] != 0 || f[2] != 0; }
        const float scale[2] = { 128, rnd(2) ? -128.0f : 128.0f }, move[2] = { 128.0f - (float)rnd(60), 128 }, w = 40.0f + (float)rnd(216), h = 256;
        if (out_box_outside(clip, b, scale, move, w, h, 2.0f)) {
            float lo[2] = { 1e30f, 1e30f }, hi[2] = { -1e30f, -1e30f };
            for (uint32_t v = 0; v < 8; v++) {
                if (!(pos[v][3] > -1e-3f)) { printf("round %u: outside, but behind the eye\n", r); bad++; }
                for (int a = 0; a < 2; a++) { const float x = pos[v][a] / pos[v][3] * scale[a] + move[a]; if (x < lo[a]) lo[a] = x; if (x > hi[a]) hi[a] = x; }
            }
            if (!(hi[0] < 0 || hi[1] < 0 || lo[0] > w || lo[1] > h)) { printf("round %u: not outside: x %g to %g of %g, y %g to %g of %g\n", r, lo[0], hi[0], w, lo[1], hi[1], h); bad++; }
            outside++;
        } else inside++;
    }
    printf("%u programs taken, %u not; %u numbers that move; %u boxes outside, %u not or not known\n", taken, odd, moves, outside, inside);
    if (taken < rounds / 8 || odd < rounds / 20 || outside < rounds / 100 || inside < rounds / 100) { printf("too few of a kind to say anything\n"); bad++; }
    printf(bad ? "FAIL\n" : "PASS\n");
    return bad != 0;
}
