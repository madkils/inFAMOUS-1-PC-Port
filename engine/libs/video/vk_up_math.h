/* vk_up_math.h -- the arithmetic of the temporal methods (vk_upscale.inc): where in its pixel a picture is drawn, and from the
 * cameras of this and the last picture the numbers for the passes that make motion vectors. No state, no Vulkan: the backend uses
 * it, and tools/upscale_lab, which measures the upscalers without the game.
 *
 * A camera is rsx_draw_backend.set_camera's 32 numbers: 0..15 world to clip space (rows, a row vector times it), 16..18 the
 * viewport's scales, 19 its z offset, 20 21 its x and y offset, 24 25 this picture's jitter in clip space, 26 a cut, 27 28 near and
 * far, 29 30 the tangents of the half angles. */
#ifndef VK_UP_MATH_H
#define VK_UP_MATH_H
#include <math.h>
#include <stdint.h>
#include <string.h>

static float vk_up_halton(uint32_t i, uint32_t b)
{
    float f = 1.0f, r = 0.0f;
    while (i) { f /= (float)b; r += f * (float)(i % b); i /= b; }
    return r;
}
/* how many places before they repeat: ffxFsr2GetJitterPhaseCount, 8 to 64 */
static uint32_t vk_up_phases(uint32_t window_w, uint32_t internal_w)
{
    const double k = window_w && internal_w ? (double)window_w / (double)internal_w : 1.0;
    const uint32_t n = (uint32_t)(8.0 * k * k);
    return n < 8u ? 8u : n > 64u ? 64u : n;
}
/* the place in the pixel, -0.5 .. 0.5 */
static void vk_up_place(uint32_t frame, uint32_t phases, float out[2])
{
    const uint32_t i = frame % phases + 1u;
    out[0] = vk_up_halton(i, 2u) - 0.5f; out[1] = vk_up_halton(i, 3u) - 0.5f;
}
/* [smaat] the four sample places of 4x MSAA (a rotated grid: each in its own quarter row and column), in an order that puts
 * consecutive frames far apart */
static void vk_aat_place(uint32_t frame, float out[2])
{
    static const float at4[4][2] = { { -0.125f, -0.375f }, { 0.125f, 0.375f }, { 0.375f, -0.125f }, { -0.375f, 0.125f } };
    out[0] = at4[frame & 3u][0]; out[1] = at4[frame & 3u][1];
}

static int vk_up_inv4(const double m[16], double out[16])
{
    double a[4][8];
    for (int r = 0; r < 4; r++) for (int c = 0; c < 8; c++) a[r][c] = c < 4 ? m[r * 4 + c] : (c - 4 == r);
    for (int c = 0; c < 4; c++) {
        int pr = c;
        for (int r = c + 1; r < 4; r++) if (fabs(a[r][c]) > fabs(a[pr][c])) pr = r;
        if (fabs(a[pr][c]) < 1e-30) return -1;
        if (pr != c) for (int k = 0; k < 8; k++) { const double t = a[c][k]; a[c][k] = a[pr][k]; a[pr][k] = t; }
        const double iv = 1.0 / a[c][c];
        for (int k = 0; k < 8; k++) a[c][k] *= iv;
        for (int r = 0; r < 4; r++) if (r != c) { const double f = a[r][c]; for (int k = 0; k < 8; k++) a[r][k] -= f * a[c][k]; }
    }
    for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) out[r * 4 + c] = a[r][c + 4];
    return 0;
}
/* this picture's clip space to the last one's: inverse(now) x last */
static int vk_up_back(const float cur[32], const float prev[32], double R[16])
{
    double c[16], ic[16];
    for (int i = 0; i < 16; i++) c[i] = cur[i];
    if (vk_up_inv4(c, ic)) return -1;
    for (int r = 0; r < 4; r++) for (int k = 0; k < 4; k++) {
        double a = 0.0; for (int j = 0; j < 4; j++) a += ic[r * 4 + j] * (double)prev[j * 4 + k];
        R[r * 4 + k] = a;
    }
    return 0;
}
/* vk_postfx_motion's numbers (vk_motion.inc). yfix: the epilogue's clip space is +y up (D3D's) and the vertex stage turns it over
 * (setInvertY), the pass counts down the picture: its y scale, offsets and jitter are the other way round. Without this every
 * vector was the mirrored picture's: right for turns and for moving ahead, wrong for looking up and down, climbing, falling. */
static int vk_up_motion_consts(const float cur[32], const float prev[32], int yfix, float pc[28])
{
    double R[16];
    if (vk_up_back(cur, prev, R)) return -1;
    for (int i = 0; i < 16; i++) pc[i] = (float)R[i];
    pc[16] = cur[16]; pc[17] = cur[17]; pc[18] = cur[18]; pc[19] = cur[19];
    pc[20] = cur[20]; pc[21] = cur[21]; pc[22] = prev[20]; pc[23] = prev[21];
    pc[24] = cur[24]; pc[25] = cur[25]; pc[26] = pc[27] = 0.0f;
    if (yfix) { pc[17] = -pc[17]; pc[21] = -pc[21]; pc[23] = -pc[23]; pc[25] = -pc[25]; }
    return 0;
}
/* [smaat] vk_smaat_in's: a, one matrix from a pixel of w x h and its depth to where it was; zc, the depth's distance; the jitter in
 * pixels. (y: down the picture is -(y S + O + jitter), as above.) */
static int vk_aat_consts(const float c[32], const float pv[32], double w, double h, float a[3][4], float zc[2], float jitter[2])
{
    double R[16], G[4][4] = { { 0 } }, Q[4][4];
    if (vk_up_back(c, pv, R)) return -1;
    /* (px, py, depth, 1) -> the game's GL clip space: host NDC = GL NDC x S + O + jitter */
    const double Sx = c[16], Sy = -c[17], Sz = c[18], Oz = c[19], Jx = c[24], Jy = -c[25];
    G[0][0] = 2.0 / (w * Sx); G[0][3] = (-1.0 - Jx - c[20]) / Sx;
    G[1][1] = 2.0 / (h * Sy); G[1][3] = (-1.0 - Jy + c[21]) / Sy;
    G[2][2] = 1.0 / Sz;       G[2][3] = -Oz / Sz;
    G[3][3] = 1.0;
    for (int k = 0; k < 4; k++) for (int j = 0; j < 4; j++) {         /* last frame's clip space, one row a component */
        double s = 0.0; for (int r = 0; r < 4; r++) s += R[r * 4 + k] * G[r][j];
        Q[k][j] = s;
    }
    for (int j = 0; j < 4; j++) {
        a[0][j] = (float)(0.5 * w * (Q[0][j] * Sx + Q[3][j] * (pv[20] + 1.0)));
        a[1][j] = (float)(0.5 * h * (Q[1][j] * Sy + Q[3][j] * (1.0 - pv[21])));
        a[2][j] = (float)Q[3][j];
    }
    const double n = c[27], f = c[28];
    zc[0] = (float)(2.0 * f * n * Sz / (f - n)); zc[1] = (float)((f + n) * Sz / (f - n) + Oz);
    jitter[0] = (float)(Jx * w * 0.5); jitter[1] = (float)(Jy * h * 0.5);
    return 0;
}
#endif
