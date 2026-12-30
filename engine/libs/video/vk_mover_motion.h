/* vk_mover_motion.h -- where a pixel of a car, a crate or another thing that moves in one piece was a frame ago: the shader and the
 * numbers, without Vulkan, so that tests/test_title_mover_win.py can run them on the CPU. Drawn by vk_skin_motion.inc into the same
 * image as the characters' vectors and in front of them.
 *
 * The title says which boxes moved, and from where to where (ps3emu/title_camera.h, "THINGS THAT MOVE"). Nothing is drawn twice for it:
 * over the part of the picture a box covers, each pixel's depth is taken back into the box; what lies in it moved with it. A piece of
 * the street that sticks into the box counts as the thing's.
 *
 * Out as in vk_skin_motion.h: xy the pixel a frame ago - the pixel now, z log2(distance then / now), w 1. */
#pragma once
#include <math.h>
#include <string.h>
#include "../../include/ps3emu/title_camera.h"

/* push constants, 128 bytes, all for the row (pixel x, pixel y, 1 - depth, 1): U = the place in the box (-1..1) and 1, by the
 * distance; P = last frame's pixel and distance, by this one's distance; E = half a unit as a part of the box, and how it grows */
#define VK_RMV_PC "layout(push_constant) uniform PC { vec4 U0; vec4 U1; vec4 U2; vec4 U3; vec4 P0; vec4 P1; vec4 P2; vec4 E; } pc;\n"
static const char kRmvVS[] =
    "#version 450\n"
    "void main() { gl_Position = vec4(gl_VertexIndex == 1 ? 3.0 : -1.0, gl_VertexIndex == 2 ? 3.0 : -1.0, 0.0, 1.0); }\n";
static const char kRmvFS[] =
    "#version 450\n" VK_RMV_PC
    "layout(set = 0, binding = 0) uniform sampler2D depthTex;\n"
    "layout(location = 0) out vec4 o;\n"
    "void main() {\n"
    "    vec4 i = vec4(gl_FragCoord.xy, 1.0 - texelFetch(depthTex, ivec2(gl_FragCoord.xy), 0).r, 1.0);\n"
    "    vec3 u = vec3(dot(pc.U0, i), dot(pc.U1, i), dot(pc.U2, i));\n"
    "    float n = dot(pc.U3, i);\n"
    "    vec3 m = vec3(n) + pc.E.xyz * (n + pc.E.w);\n"
    "    vec3 p = vec3(dot(pc.P0, i), dot(pc.P1, i), dot(pc.P2, i));\n"
    "    if (!(n > 0.0 && p.z > 1e-4 && abs(u.x) <= m.x && abs(u.y) <= m.y && abs(u.z) <= m.z)) discard;\n"
    "    o = vec4(clamp(p.xy / p.z - gl_FragCoord.xy, vec2(-8192.0), vec2(8192.0)), clamp(log2(p.z), -16.0, 16.0), 1.0);\n"
    "}\n";

static int vk_rmv_inv4(double m[4][4], double out[4][4])
{
    double a[4][8];
    for (int r = 0; r < 4; r++) for (int c = 0; c < 8; c++) a[r][c] = c < 4 ? m[r][c] : (c - 4 == r);
    for (int c = 0; c < 4; c++) {
        int p = c;
        for (int r = c + 1; r < 4; r++) if (fabs(a[r][c]) > fabs(a[p][c])) p = r;
        if (!(fabs(a[p][c]) > 1e-30)) return 0;
        for (int k = 0; k < 8; k++) { const double t = a[c][k]; a[c][k] = a[p][k]; a[p][k] = t; }
        const double q = 1.0 / a[c][c];
        for (int k = 0; k < 8; k++) a[c][k] *= q;
        for (int r = 0; r < 4; r++) if (r != c) { const double f = a[r][c]; for (int k = 0; k < 8; k++) a[r][k] -= f * a[c][k]; }
    }
    for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) out[r][c] = a[r][c + 4];
    return 1;
}
static void vk_rmv_mul(double a[4][4], double b[4][4], double out[4][4])
{
    for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) {
        double s = 0; for (int k = 0; k < 4; k++) s += a[r][k] * b[k][c];
        out[r][c] = s;
    }
}
/* cur, prev: vk_eng_set_camera's 32 numbers; v: rsx_draw_backend.set_mover's; rect: x0 y0 x1 y1, the pixels to look at.
 * 0 = nothing to draw: out of the picture, the eye is in the box, or the numbers are no use. */
static int vk_rmv_consts(const float cur[32], const float prev[32], const float v[32], double w, double h, float out[32], int rect[4])
{
    double c[4][4], l[4][4], now[4][4], was[4][4], t[4][4], q[4][4];
    const float* const org = v + 24;
    for (int k = 0; k < 4; k++) {
        double a = cur[12 + k], b = prev[12 + k];
        for (int r = 0; r < 3; r++) {
            c[r][k] = cur[4 * r + k]; l[r][k] = prev[4 * r + k];
            a += (double)org[r] * c[r][k]; b += (double)org[r] * l[r][k];
        }
        c[3][k] = a; l[3][k] = b;
    }
    for (int r = 0; r < 4; r++) for (int k = 0; k < 4; k++) {
        now[r][k] = k < 3 ? v[3 * r + k] : r == 3; was[r][k] = k < 3 ? v[12 + 3 * r + k] : r == 3;
    }
    if (!vk_rmv_inv4(now, q)) return 0;
    if (fabs(q[3][0]) < 1.05 && fabs(q[3][1]) < 1.05 && fabs(q[3][2]) < 1.05) return 0;      /* (org is the eye) */
    /* (down the picture is +y in Vulkan's clip space and -y in the epilogue's, as in vk_pmv_consts) */
    const double Sx = cur[16], Sy = -(double)cur[17], Sz = cur[18], Oz = cur[19];
    const double Ox = (double)cur[20] + cur[24], Oy = -((double)cur[21] + cur[25]);
    const double Px = 0.5 * w * ((double)prev[20] + 1.0 + cur[24]), Py = 0.5 * h * (1.0 - (double)prev[21] - cur[25]);
    if (Sx == 0.0 || Sy == 0.0 || Sz == 0.0) return 0;
    double shown[4][4];                                          /* the box to this frame's clip space */
    vk_rmv_mul(now, c, shown);
    double x0 = w, y0 = h, x1 = 0, y1 = 0;
    for (int i = 0; i < 8; i++) {
        double p[4];
        for (int k = 0; k < 4; k++) p[k] = (i & 1 ? 1 : -1) * shown[0][k] + (i & 2 ? 1 : -1) * shown[1][k] + (i & 4 ? 1 : -1) * shown[2][k] + shown[3][k];
        if (!(p[3] > 1.0)) { x0 = y0 = 0; x1 = w; y1 = h; break; }          /* (a corner beside or behind the eye) */
        const double x = 0.5 * w * (p[0] / p[3] * Sx + Ox + 1), y = 0.5 * h * (p[1] / p[3] * Sy + Oy + 1);
        x0 = fmin(x0, x - 2); y0 = fmin(y0, y - 2); x1 = fmax(x1, x + 2); y1 = fmax(y1, y + 2);
    }
    x0 = fmax(x0, 0); y0 = fmax(y0, 0); x1 = fmin(x1, w); y1 = fmin(y1, h);
    if (!(x1 - x0 >= 1 && y1 - y0 >= 1)) return 0;
    rect[0] = (int)x0; rect[1] = (int)y0; rect[2] = (int)ceil(x1); rect[3] = (int)ceil(y1);

    double pix[4][4] = { { 2 / (w * Sx) }, { 0, 2 / (h * Sy) }, { 0, 0, -1 / Sz }, { (-1 - Ox) / Sx, (-1 - Oy) / Sy, (1 - Oz) / Sz, 1 } };
    double box[4][4], old[4][4];
    if (!vk_rmv_inv4(shown, q)) return 0;
    vk_rmv_mul(pix, q, box);
    vk_rmv_mul(was, l, t);
    vk_rmv_mul(box, t, old);
    for (int r = 0; r < 4; r++) {
        for (int k = 0; k < 4; k++) out[4 * k + r] = (float)box[r][k];
        out[16 + r] = (float)(0.5 * w * Sx * old[r][0] + Px * old[r][3]);
        out[20 + r] = (float)(0.5 * h * Sy * old[r][1] + Py * old[r][3]);
        out[24 + r] = (float)old[r][3];
    }
    for (int i = 0; i < 3; i++) out[28 + i] = 0.5f / (v[27 + i] > 0.5f ? v[27 + i] : 0.5f);
    out[31] = 0.0006f;
    for (int i = 0; i < 32; i++) { unsigned u; memcpy(&u, &out[i], 4); if ((u & 0x7F800000u) == 0x7F800000u) return 0; }
    return 1;
}
