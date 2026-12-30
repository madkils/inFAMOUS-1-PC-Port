/* vk_skin_match.h: which palette of the last frame belongs to a piece. No game, no GPU.
 *   clang -O1 -o test_skin_match.exe test_skin_match.c && test_skin_match */
#include <math.h>
#include <stdio.h>
#include "../vk_skin_match.h"
static int bad, checks;
static void is(const char* what, uint32_t got, uint32_t want) { checks++; if (got != want && bad++ < 12) printf("[FAIL] %s: %u, not %u\n", what, got, want); }
static float pal[36];
static const float* at(float x, float y, float z) { memset(pal, 0, sizeof pal); pal[0] = pal[5] = pal[10] = 1; pal[3] = x; pal[7] = y; pal[11] = z; return pal; }
int main(void)
{
    static skm_tab t;
    const uint64_t ring = 1000000;
    skm_clear(&t);
    /* a crowd of 60 in the same three meshes, 100 units apart, each walking its own way for 50 frames */
    uint32_t was[60]; float x[60], z[60], vx[60], vz[60];
    for (int i = 0; i < 60; i++) { x[i] = 71000.0f + 100.0f * (i % 10); z[i] = -20000.0f + 100.0f * (i / 10); vx[i] = (float)(i * 7 % 13 - 6); vz[i] = (float)(i * 5 % 11 - 5); was[i] = ~0u; }
    uint32_t row = 100;
    for (int f = 0; f < 50; f++) {
        skm_next(&t);
        for (int pass = 0; pass < 2; pass++)
            for (int i = 0; i < 60; i++) {                     /* drawn twice a frame: both times the last frame's palette */
                const uint32_t got = skm_find(&t, 500u + i % 3, at(x[i], 10, z[i]), 9, row, row * 16u, ring);
                is(f ? "the one of a frame ago" : "the first frame", got, was[i]);
                if (pass) was[i] = row - 60u;                  /* (the first pass's stays) */
                row++;
            }
        /* the crowd stays apart: only small steps to and fro */
        for (int i = 0; i < 60; i++) { x[i] += (f & 8 ? -1.0f : 1.0f) * vx[i]; z[i] += (f & 8 ? -1.0f : 1.0f) * vz[i]; }
    }
    skm_clear(&t);
    is("nobody", skm_find(&t, 7, at(0, 0, 0), 9, 10, 0, ring), ~0u);
    skm_next(&t);
    is("too far", skm_find(&t, 7, at(301, 0, 0), 9, 11, 0, ring), ~0u);
    is("near enough", skm_find(&t, 7, at(299, 0, 0), 9, 12, 0, ring), 10);
    t.reach = 100.0f;                  /* many pictures a second: same_reach.h */
    is("too far for so short a time", skm_find(&t, 7, at(-101, 0, 0), 9, 18, 0, ring), ~0u);
    is("near enough for it", skm_find(&t, 7, at(-99, 0, 0), 9, 19, 0, ring), 10);
    t.reach = 0.0f;
    is("another mesh", skm_find(&t, 8, at(0, 0, 0), 9, 13, 0, ring), ~0u);
    is("another number of bones", skm_find(&t, 7, at(1, 0, 0), 12, 14, 0, ring), ~0u);
    is("not a number", skm_find(&t, 7, at(NAN, 0, 0), 9, 15, 0, ring), ~0u);
    is("written over since", skm_find(&t, 7, at(2, 0, 0), 9, 16, ring + 1u, ring), ~0u);
    skm_next(&t); skm_next(&t);
    is("two frames ago", skm_find(&t, 7, at(299, 0, 0), 9, 17, 0, ring), ~0u);
    /* more than fit: nothing is written past the end, the first ones are found */
    skm_next(&t);
    for (uint32_t i = 0; i < SKM_MAX + 500u; i++) skm_find(&t, i, at((float)i, 0, 0), 9, 1000u + i, 0, ring);
    is("full", t.f[t.now].n, SKM_MAX);
    skm_next(&t);
    for (uint32_t i = 0; i < SKM_MAX + 500u; i++) is("after a full frame", skm_find(&t, i, at((float)i, 0, 0), 9, 1u, 0, ring), i < SKM_MAX ? 1000u + i : ~0u);
    float o[3];
    skm_origin(at(71277.4f, -3.0f, NAN), o);
    checks++;
    if (!(o[0] == 71168.0f && o[1] == 0.0f && o[2] == 0.0f)) { bad++; printf("[FAIL] origin %g %g %g\n", o[0], o[1], o[2]); }
    /* the rows of a draw: a person's palette (row 40) serves the draw and the vectors; a thing without bones is drawn with a palette that moves
     * nothing (row 50) and has its place (row 53) for the vectors alone, in rows behind the draw's */
    uint32_t r[SKM_ROW_MAX], m = 9;
    const float still[12] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0 };
    is("it moves nothing", (uint32_t)skm_still(still, 3), 1);
    is("two bones do", (uint32_t)skm_still(still, 6), 0);
    is("it moves", (uint32_t)skm_still(at(1, 0, 0), 3), 0);
    is("no frame before: the draw's row alone", skm_rows(r, 50, 7, 53, ~0u, at(1, 2, 3), o, &m), 4);
    is("its palette", r[0], 50); is("its vertices", r[1], 7); is("a palette of its own", r[3], 0); is("one row", m, 0);
    is("a person: four rows", skm_rows(r, 40, 7, 40, 31, at(600, 2, 3), o, &m), 16);
    is("one row for both", m, 0); is("now", r[0], 40); is("a frame ago", r[8], 31); is("the same twice", r[9], 31);
    is("a thing: a row more", skm_rows(r, 50, 7, 53, 44, at(600, 2, -700), o, &m), 20);
    is("the vectors' own row", m, 1); is("the draw's palette", r[0], 50); is("the draw's fourth word", r[3], 0);
    is("its place now", r[4], 53); is("its vertices there", r[5], 7); is("a palette of its own there", r[7], 0); is("its place then", r[12], 44);
    float q[3];
    memcpy(q, &r[8], 12); is("what it is relative to", !memcmp(q, o, 12) && o[0] == 512.0f && o[1] == 0.0f && o[2] == -512.0f, 1);
    memcpy(q, &r[16], 12); is("the same then", !memcmp(q, o, 12), 1);
    memcpy(q, &r[11], 4); is("not blended", q[0] == 1.0f, 1);
    memcpy(q, &r[14], 4); is("not blended then", q[0] == 1.0f, 1);
    printf("%d checks, %d wrong\n", checks, bad);
    return bad != 0;
}
