/* test_title_camera.c -- a title's camera on its way to the motion vectors (ps3emu/title_camera.h), without a game or a GPU:
 *   1. title_camera_math.h: a world point through set_camera's numbers lands where the game's own two steps put it;
 *   2. the vectors: a known point seen from two places, its depth taken back the way vk_up_motion and vk_motion.inc's shader do
 *      it, against the two pictures' own pixels; a camera that stands still gives none, whatever the jitter;
 *   3. the jitter: its sign and its size in pixels, and that no vector has it in it;
 *   6. things that move: a turning, travelling box from the job's words to vk_mover_motion.h's numbers, every point of it against
 *      where it was, and points beside it, which must stay the camera's; small pieces that fly, from in front of their records;
 *   4. cuts by the numbers; 5. rsx_title_camera.inc itself: one camera a picture, a lost one, pictures without a scene.
 *
 *   python -I test_title_camera_win.py */
#include <math.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint32_t u32; typedef uint8_t u8;
typedef struct { void* user; void (*set_camera)(void*, const float*); void (*set_mover)(void*, const float*); } backend;
typedef struct { u32 zeta_location, zeta_offset; } rsx_dsp_surface;
static struct { const backend* be; u32 frames; int rsx; struct { u32 handle, location, offset; } zdepths[4]; u32 n_zdepths; } g;
static u32 s_zeta = 0x100;
static void rsx_dsp_get_surface(const int* rsx, rsx_dsp_surface* s) { (void)rsx; s->zeta_location = 1; s->zeta_offset = s_zeta; }
static u32 s_gf; static int s_gf_comp;
static const backend* pcd_be(void) { return g.be; }
static unsigned long long s_clock = 1; unsigned long long ilp_now_us(void) { return s_clock; }
#include "../rsx_title_camera.inc"
#include "../vk_mover_motion.h"

static int bad, ran;
#define CHECK(c) do { ran++; if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); bad++; } } while (0)
static void near_(int line, double got, double want, double tol) { ran++; if (!(fabs(got - want) <= tol)) { printf("FAIL line %d: %.9g, not %.9g\n", line, got, want); bad++; } }
#define NEAR(a, b, t) near_(__LINE__, a, b, t)

static u32 s_rng = 7;
static double rnd(double lo, double hi) { s_rng = s_rng * 1664525u + 1013904223u; return lo + (hi - lo) * ((s_rng >> 8) / 16777216.0); }

/* the game's camera: a place, a way to look, and the projection as 0x335388 makes it */
typedef struct { double at[3], ahead[3], right[3], up[3]; } pose;
static pose pose_of(double x, double y, double z, double yaw, double pitch)
{
    pose p = { { x, y, z }, { cos(pitch) * cos(yaw), cos(pitch) * sin(yaw), sin(pitch) }, { sin(yaw), -cos(yaw), 0 }, { -sin(pitch) * cos(yaw), -sin(pitch) * sin(yaw), cos(pitch) } };
    return p;
}
static title_camera camera(const pose* p, double tx, double ty)
{
    title_camera c; memset(&c, 0, sizeof c);
    const double n = 10.0, f = 1e6;
    for (int r = 0; r < 3; r++) {
        c.vp[4 * r + 0] = (float)(p->right[r] / tx); c.vp[4 * r + 1] = (float)(p->up[r] / ty);
        c.vp[4 * r + 2] = (float)(p->ahead[r] * (f + n) / (f - n)); c.vp[4 * r + 3] = (float)p->ahead[r];
        c.eye[r] = (float)p->at[r];
    }
    c.vp[14] = (float)(-2.0 * n * f / (f - n));
    c.znear = (float)n; c.zfar = (float)f; c.tan_x = (float)tx; c.tan_y = (float)ty;
    return c;
}
/* the game's way: relative to the eye first */
static void clip_of(const title_camera* c, const double w[3], double o[4])
{
    for (int k = 0; k < 4; k++) { o[k] = c->vp[12 + k]; for (int r = 0; r < 3; r++) o[k] += (w[r] - (double)c->eye[r]) * c->vp[4 * r + k]; }
}
enum { W = 1280, H = 720 };
static const float XF[8] = { 1, 1, 0.5f, 0, 0.0007f, -0.0004f, 0.5f, 0 };     /* a viewport of the whole picture, with a small offset */
/* where a clip place lands: pixels counted down the picture (the vertex stage turns y over), and the depth */
static void pixel_of(const double c[4], const float* jit, double o[3])
{
    const double x = c[0] / c[3] * XF[0] + XF[4] + (jit ? jit[0] : 0), y = c[1] / c[3] * XF[1] + XF[5] + (jit ? jit[1] : 0);
    o[0] = (x + 1) * 0.5 * W; o[1] = (1 - y) * 0.5 * H; o[2] = c[2] / c[3] * XF[2] + XF[6];
}
static int inv4(const double m[16], double out[16])
{
    double a[4][8];
    for (int r = 0; r < 4; r++) for (int c = 0; c < 8; c++) a[r][c] = c < 4 ? m[r * 4 + c] : (c - 4 == r);
    for (int c = 0; c < 4; c++) {
        int p = c; for (int r = c + 1; r < 4; r++) if (fabs(a[r][c]) > fabs(a[p][c])) p = r;
        if (fabs(a[p][c]) < 1e-30) return -1;
        for (int k = 0; k < 8; k++) { const double t = a[c][k]; a[c][k] = a[p][k]; a[p][k] = t; }
        const double iv = 1.0 / a[c][c]; for (int k = 0; k < 8; k++) a[c][k] *= iv;
        for (int r = 0; r < 4; r++) if (r != c) { const double f = a[r][c]; for (int k = 0; k < 8; k++) a[r][k] -= f * a[c][k]; }
    }
    for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) out[r * 4 + c] = a[r][c + 4];
    return 0;
}
/* vk_up_motion's constants and vk_motion.inc's kMvFS: the vector of the pixel (px, py) with this depth */
static void vector_of(const float cur[32], const float prev[32], double px, double py, float depth, double o[2])
{
    double c[16], p[16], ic[16]; float R[16];
    for (int i = 0; i < 16; i++) { c[i] = cur[i]; p[i] = prev[i]; }
    CHECK(!inv4(c, ic));
    for (int r = 0; r < 4; r++) for (int k = 0; k < 4; k++) { double a = 0; for (int j = 0; j < 4; j++) a += ic[r * 4 + j] * p[j * 4 + k]; R[r * 4 + k] = (float)a; }
    const float S[4] = { cur[16], -cur[17], cur[18], cur[19] }, O[4] = { cur[20], -cur[21], prev[20], -prev[21] }, J[2] = { cur[24], -cur[25] };
    const float ux = (float)(px / W * 2 - 1) - J[0], uy = (float)(py / H * 2 - 1) - J[1];
    const float v[4] = { (ux - O[0]) / S[0], (uy - O[1]) / S[1], (depth - S[3]) / S[2], 1 };
    float q[4]; for (int k = 0; k < 4; k++) { q[k] = 0; for (int r = 0; r < 4; r++) q[k] += v[r] * R[4 * r + k]; }
    CHECK(q[3] > 1e-6f);
    o[0] = (q[0] / q[3] * S[0] + O[2] - ux) * 0.5 * W; o[1] = (q[1] / q[3] * S[1] + O[3] - uy) * 0.5 * H;
}

static float s_sent[32]; static int s_sends;
static void take(void* u, const float* d) { (void)u; memcpy(s_sent, d, sizeof s_sent); s_sends++; }

static void a_picture(const title_camera* c) { rsx_draw_engine_title_camera(title_camera_send(c)); }
static void a_draw(void) { const float j[2] = { 0.25f / W, -0.5f / H }; if (s_tcam.waits) eng_tcam_first_draw(XF, j); }
static void the_end(void) { if (!s_gf_comp) { eng_tcam_composite(); s_gf_comp = 1; s_gf++; } }

/* 6 */
static float s_mv[TMOV_MAX][32]; static int s_mvn;
static void take_mover(void* u, const float* v) { (void)u; if (s_mvn < (int)TMOV_MAX) memcpy(s_mv[s_mvn++], v, sizeof s_mv[0]); }
typedef struct { double m[3][3], at[3]; float lo[3], hi[3]; } thing;           /* m: the three axes */
static void turn(thing* t, double yaw, double pitch)
{
    const double c = cos(yaw), s = sin(yaw), d = cos(pitch), e = sin(pitch);
    const double m[3][3] = { { c * d, s * d, e }, { -s, c, 0 }, { -c * e, -s * e, d } };
    memcpy(t->m, m, sizeof m);
}
static void place(const thing* t, const double p[3], double w[3]) { for (int k = 0; k < 3; k++) w[k] = t->at[k] + p[0] * t->m[0][k] + p[1] * t->m[1][k] + p[2] * t->m[2][k]; }
/* what the job says of it in a picture, big-endian; before, now: the numbers of its matrices in the last picture and in this one */
static void say_as(const thing* t, const title_camera* c, u32 name, u32 before, u32 now)
{
    float v[21]; u32 w[24]; w[0] = name; w[22] = before; w[23] = now;
    for (int a = 0; a < 3; a++) for (int k = 0; k < 3; k++) v[3 * a + k] = (float)t->m[a][k];
    for (int k = 0; k < 3; k++) { v[9 + k] = (float)(t->at[k] - (double)c->eye[k]); v[12 + k] = c->eye[k]; v[15 + k] = t->lo[k]; v[18 + k] = t->hi[k]; }
    memcpy(&w[1], v, sizeof v);
    for (int i = 0; i < 24; i++) w[i] = __builtin_bswap32(w[i]);
    rsx_draw_engine_title_mover(rsx_draw_engine_title_mover_put(w));
}
/* a thing that moves in every picture: twice in one picture is the same matrix */
static void say(const thing* t, const title_camera* c, u32 name) { say_as(t, c, name, 1000u + s_gf - 1u, 1000u + s_gf); }
/* kRmvFS; 0 = dropped */
static int shade(const float pc[32], double px, double py, float depth, float o[3])
{
    const float i[4] = { (float)px, (float)py, 1.0f - depth, 1.0f };
    float r[7];
    for (int k = 0; k < 7; k++) r[k] = pc[4 * k] * i[0] + pc[4 * k + 1] * i[1] + pc[4 * k + 2] * i[2] + pc[4 * k + 3] * i[3];
    const float n = r[3];
    for (int k = 0; k < 3; k++) if (!(fabsf(r[k]) <= n + pc[28 + k] * (n + pc[31]))) return 0;
    if (!(n > 0 && r[6] > 1e-4f)) return 0;
    o[0] = r[4] / r[6] - i[0]; o[1] = r[5] / r[6] - i[1]; o[2] = log2f(r[6]);
    return 1;
}
static void movers(void)
{
    static const backend be = { NULL, NULL, take_mover };
    const double tx = 0.8587, ty = 0.4830550656;
    double worst = 0; int seen = 0, beside = 0, taken = 0, boxes = 0, kept_out = 0;
    g.be = &be; s_gf = 100;
    for (int n = 0; n < 4000; n++) {
        const double x = rnd(-71000, 71000), y = rnd(-71000, 71000), z = rnd(0, 9000), a = rnd(-3.1, 3.1), b = rnd(-1.2, 1.2);
        const pose p0 = pose_of(x, y, z, a, b), p1 = pose_of(x + rnd(-60, 60), y + rnd(-60, 60), z + rnd(-60, 60), a + rnd(-0.08, 0.08), b + rnd(-0.05, 0.05));
        const title_camera c0 = camera(&p0, tx, ty), c1 = camera(&p1, tx, ty);
        const float j0[2] = { (float)rnd(-1, 1) / W, (float)rnd(-1, 1) / H }, j1[2] = { (float)rnd(-1, 1) / W, (float)rnd(-1, 1) / H };
        float d0[32], d1[32], pc[32]; int r[4];
        tcam_packet(&c0, XF, j0, 0, d0); tcam_packet(&c1, XF, j1, 0, d1);
        thing t0, t1;
        const double yaw = rnd(-3, 3), pitch = rnd(-1, 1), far_ = 400.0 * pow(30.0, rnd(0, 1)), sx = rnd(-0.8, 0.8) * tx * far_, sy = rnd(-0.8, 0.8) * ty * far_;
        for (int k = 0; k < 3; k++) {
            t1.at[k] = p1.at[k] + p1.ahead[k] * far_ + p1.right[k] * sx + p1.up[k] * sy; t0.at[k] = t1.at[k] + rnd(-60, 60);
            t1.lo[k] = t0.lo[k] = (float)rnd(-220, -10); t1.hi[k] = t0.hi[k] = (float)rnd(10, 220);
        }
        turn(&t1, yaw, pitch); turn(&t0, yaw + rnd(-0.2, 0.2), pitch + rnd(-0.1, 0.1));
        s_mvn = 0;
        s_gf++; say(&t0, &c0, 0x40001000u + 32u * (u32)n); say(&t0, &c0, 0x40001000u + 32u * (u32)n); eng_tcam_movers();
        CHECK(s_mvn == 0);                                      /* the first picture with it */
        s_gf++; say(&t1, &c1, 0x40001000u + 32u * (u32)n); eng_tcam_movers();
        CHECK(s_mvn == 1);
        if (!vk_rmv_consts(d1, d0, s_mv[0], W, H, pc, r)) { kept_out++; continue; }
        boxes++;
        for (int q = 0; q < 24; q++) {
            double p[3], w1[3], w0[3], k1[4], k0[4], u1[3], u0[3], q1[3]; float o[3];
            const int out = q >= 16;                            /* the last ones lie beside the box: 4 units and more */
            for (int k = 0; k < 3; k++) p[k] = rnd(t1.lo[k], t1.hi[k]);
            if (out) { const int k = q % 3; const double by = rnd(4 + 0.002 * far_, 300); p[k] = q & 1 ? t1.hi[k] + by : t1.lo[k] - by; }
            place(&t1, p, w1); place(&t0, p, w0);
            clip_of(&c1, w1, k1); clip_of(&c0, w0, k0);
            if (k1[3] < 50 || k0[3] < 50) continue;
            pixel_of(k1, j1, q1); pixel_of(k1, NULL, u1); pixel_of(k0, NULL, u0);
            if (q1[0] < 0 || q1[0] >= W || q1[1] < 0 || q1[1] >= H) continue;
            const int hit = shade(pc, q1[0], q1[1], (float)q1[2], o);
            if (out) { beside++; taken += hit; continue; }
            CHECK(hit); CHECK(q1[0] >= r[0] && q1[0] < r[2] && q1[1] >= r[1] && q1[1] < r[3]);
            if (!hit) continue;
            const double want[2] = { u0[0] - u1[0], u0[1] - u1[1] }, len = 1 + fabs(want[0]) + fabs(want[1]);
            NEAR(o[0], want[0], 0.02 * len); NEAR(o[1], want[1], 0.02 * len); NEAR(o[2], log2(k0[3] / k1[3]), 0.002);
            const double e = fmax(fabs(o[0] - want[0]), fabs(o[1] - want[1])) / len; if (e > worst) worst = e;
            seen++;
        }
    }
    CHECK(boxes > 3000 && seen > 20000 && beside > 5000 && taken == 0);
    /* not told in the last picture; put somewhere else; too big; the eye inside; the big one first */
    const pose p = pose_of(500, 600, 70, 0, 0); const title_camera c = camera(&p, tx, ty);
    thing t = { .at = { 1500, 600, 70 }, .lo = { -100, -50, -50 }, .hi = { 100, 50, 50 } }; turn(&t, 0, 0);
    s_gf++; say(&t, &c, 0x50000000u); eng_tcam_movers();
    s_mvn = 0; s_gf += 2; say(&t, &c, 0x50000000u); eng_tcam_movers(); CHECK(s_mvn == 0);
    /* moved 60 times a second in a game of 240 pictures: told in one of four, and known in each of these but the first */
    { thing b = t; const float x0 = (float)b.at[0];
      for (int k = 0; k < 6; k++, s_gf += 4) { b.at[0] = x0 + 10 * k; s_mvn = 0; say_as(&b, &c, 0x50000400u, 7u + (u32)k, 8u + (u32)k); eng_tcam_movers(); CHECK(s_mvn == (k > 0));
          if (k) NEAR((double)s_mv[0][9] - s_mv[0][21], 10.0, 1e-3); }
      s_mvn = 0; b.at[0] += 10; say_as(&b, &c, 0x50000400u, 99u, 100u); eng_tcam_movers(); CHECK(s_mvn == 0);     /* (it was somewhere else in between) */
      s_gf++; say(&t, &c, 0x50000000u); eng_tcam_movers(); s_mvn = 0; }
    s_gf++; t.at[0] += 301; say(&t, &c, 0x50000000u); eng_tcam_movers(); CHECK(s_mvn == 0);
    s_gf++; t.at[0] += 20; t.hi[1] = 4000; say(&t, &c, 0x50000000u); eng_tcam_movers(); CHECK(s_mvn == 0);
    s_gf++; t.hi[1] = 50; say(&t, &c, 0x50000000u); say(&t, &c, 0x50000100u); eng_tcam_movers(); CHECK(s_mvn == 0);       /* (and not from the big one to this) */
    s_gf++; say(&t, &c, 0x50000000u); say(&t, &c, 0x50000100u); eng_tcam_movers(); CHECK(s_mvn == 2);
    /* another object in the memory of the one before: another box, a step away. Another level of detail has nearly the same box */
    { thing o = t; const struct { float lo, hi; int same; } k[] = { { -100, 100, 1 }, { -110, 95, 1 }, { -140, 140, 1 }, { -250, 250, 0 }, { -240, 250, 1 }, { -60, 60, 0 } };
      for (int i = 0; i < 6; i++) { o.lo[0] = k[i].lo; o.hi[0] = k[i].hi; o.at[0] += 5; s_gf++; s_mvn = 0; say(&o, &c, 0x50000100u); eng_tcam_movers(); CHECK(s_mvn == k[i].same); }
      s_gf++; s_mvn = 0; say(&t, &c, 0x50000000u); say(&t, &c, 0x50000100u); eng_tcam_movers(); }
    thing u = t; u.lo[0] = -300; s_mvn = 0;
    say(&u, &c, 0x50000200u); s_gf++; say(&t, &c, 0x50000000u); say(&u, &c, 0x50000200u); say(&t, &c, 0x50000100u); eng_tcam_movers();
    CHECK(s_mvn == 3 && s_mv[0][27] == 200.0f && s_mv[1][27] == 100.0f);
    { float d[32], j[2] = { 0, 0 }, pc[32]; int r[4]; tcam_packet(&c, XF, j, 0, d);
      thing in = t; in.at[0] = 500; s_mvn = 0; say(&in, &c, 0x50000300u); s_gf++; say(&in, &c, 0x50000300u); eng_tcam_movers();
      CHECK(s_mvn == 1 && !vk_rmv_consts(d, d, s_mv[0], W, H, pc, r)); }
    /* more than fit */
    s_mvn = 0; for (int k = 0; k < 2; k++, s_gf++) for (u32 i = 0; i < TMOV_MAX + 40u; i++) say(&t, &c, 0x60000000u + 32u * i);
    eng_tcam_movers(); CHECK(s_mvn <= (int)TMOV_MAX && s_mvn > (int)TMOV_MAX / 2);
    /* ... and the small ones are those that go without, wherever they come: 24 big ones among them, the last ones too */
    { int big = 0; thing b = t; b.lo[0] = -900;
      for (int k = 0; k < 2; k++, s_gf++) { s_mvn = 0; eng_tcam_movers(); s_mvn = 0;
          for (u32 i = 0; i < TMOV_MAX + 24u; i++) say(i % 23u == 1u || i >= TMOV_MAX + 20u ? &b : &t, &c, 0x70000000u + 32u * i); }
      eng_tcam_movers();
      for (u32 i = 0; i < TMOV_MAX + 24u; i++) big += i % 23u == 1u || i >= TMOV_MAX + 20u;
      int first = 0; while (first < s_mvn && s_mv[first][27] == 500.0f) first++;
      CHECK(first == big); }
    /* small pieces, as the title lays them in front of the copies' records: three copies, two of them flew, one was put elsewhere */
    { static u8 mem[sizeof(tmov_pieces) + TMOV_PIECES_MAX * sizeof(tmov_piece) + 4 * TMOV_COPY];
      u8* const rec = mem + sizeof mem - 4 * TMOV_COPY;
      const float now3[4][3] = { { 1, 2, 3 }, { 10, 20, 30 }, { 40, 50, 60 }, { 0, 0, 0 } }, was3[3][3] = { { 4, 2, 3 }, { 10, 20, 24 }, { 440, 50, 60 } };
      tmov_pieces h = { TMOV_PIECES, 3, 4, 5.0f, { { 0, 1, 0 }, { -1, 0, 0 }, { 0, 0, 1 }, { 1500, 600, 70 } }, { c.eye[0], c.eye[1], c.eye[2] }, 0 };
      for (u32 k = 0; k < 4u; k++) for (int q = 0; q < 12; q++) {       /* a quarter turn, twice (k = 1: four times) the size */
          const float s = k == 1u ? 4.0f : 2.0f, v = q % 4 == 3 ? now3[k][q / 4] : q == 1 ? -s : q == 4 || q == 10 ? s : 0; u32 w; memcpy(&w, &v, 4); w = __builtin_bswap32(w); memcpy(rec + k * TMOV_COPY + 4 * q, &w, 4); }
      for (u32 i = 0; i < 3u; i++) { tmov_piece p = { i, { was3[i][0], was3[i][1], was3[i][2] } }; memcpy(rec - sizeof h - (i + 1u) * sizeof p, &p, sizeof p); }
      memcpy(rec - sizeof h, &h, sizeof h);
      s_gf++; eng_tcam_movers(); s_mvn = 0; eng_tcam_pieces(rec); eng_tcam_pieces(rec); eng_tcam_movers();
      CHECK(s_mvn == 2 && s_mv[0][27] == 20.0f && s_mv[0][28] == 20.0f && s_mv[1][27] == 10.0f);
      const float* const big = s_mv[0]; const float* const little = s_mv[1];
      NEAR(big[9], 1500 - 20 - c.eye[0], 1e-3); NEAR(big[10], 600 + 10 - c.eye[1], 1e-3); NEAR(big[11], 70 + 30 - c.eye[2], 1e-3);
      NEAR(big[21] - big[9], 0, 1e-3); NEAR(big[22] - big[10], 0, 1e-3); NEAR(big[23] - big[11], -6, 1e-3); NEAR(little[22] - little[10], 3, 1e-3);
      h.n = TMOV_PIECES_MAX + 1; memcpy(rec - sizeof h, &h, sizeof h); s_gf++; s_mvn = 0; eng_tcam_pieces(rec); eng_tcam_movers(); CHECK(s_mvn == 0);
      h.n = 3; h.copies = 1; memcpy(rec - sizeof h, &h, sizeof h); s_gf++; s_mvn = 0; eng_tcam_pieces(rec); eng_tcam_movers(); CHECK(s_mvn == 1);
      h.magic = 0; memcpy(rec - sizeof h, &h, sizeof h); s_gf++; s_mvn = 0; eng_tcam_pieces(rec); eng_tcam_movers(); CHECK(s_mvn == 0); }
    /* asked for only while there is a jitter, and a little longer */
    { const float on[2] = { 0.001f, 0 }, off[2] = { 0, 0 };
      g_title_movers = 0; tmov_ask(off); CHECK(!g_title_movers); tmov_ask(on); CHECK(g_title_movers == 16);
      for (int i = 0; i < 16; i++) tmov_ask(off);
      CHECK(!g_title_movers); }
    /* how far it can get in a picture: 3 m at 30 a second, 1 m at 120; a long step is remembered for four; a pause says nothing */
    { same_pace p = { 0 };
      const struct { int n; unsigned us; float want; } way[] = { { 6, 33333, 300 }, { 3, 8333, 300 }, { 5, 8333, 100 }, { 1, 16667, 150 }, { 3, 8333, 150 }, { 1, 8333, 100 }, { 1, 5000000, 300 }, { 6, 3333, 100 } };
      unsigned long long t = 777; float r = 0;
      CHECK(same_reach_of(&p, t, 90) == SAME_REACH_MOST);
      for (size_t i = 0; i < sizeof way / sizeof way[0]; i++) { for (int k = 0; k < way[i].n; k++) r = same_reach_of(&p, t += way[i].us, 90); NEAR(r, way[i].want, 0.1); }
      CHECK(same_reach_of(&p, t + 100, 0) == SAME_REACH_MOST); }
    /* .. and a thing that is 2 m on in one picture has a vector at 30 pictures a second, none at 120 */
    { const float at30 = 300, at120 = 100;
      float now[21] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 }, was[21], out[32], size;
      for (int k = 0; k < 3; k++) { now[12 + k] = 5000.0f * (float)k; now[15 + k] = -50; now[18 + k] = 50; }
      memcpy(was, now, sizeof was); now[9] = 200 - 70; now[12] += 70;             /* (the eye moved, too) */
      CHECK(tmov_make(now, was, at30, out, &size) == 1 && tmov_make(now, was, at120, out, &size) == 0);
      now[9] = 20 - 70; CHECK(tmov_make(now, was, at120, out, &size) == 1); }
    s_gf = 0;
    printf("moving things: %d boxes (%d out of sight), %d points at worst %.5f of (1 + their way) pixels off, %d beside them, %d of these taken for theirs\n", boxes, kept_out, seen, worst, beside, taken);
}

int main(void)
{
    movers();
    const double tx = 0.8587, ty = 0.4830550656;
    double worst = 0, still = 0;
    for (int n = 0; n < 20000; n++) {
        /* two pictures one after the other, about where the game's city lies */
        const double x = rnd(-71000, 71000), y = rnd(-71000, 71000), z = rnd(0, 9000), a = rnd(-3.1, 3.1), b = rnd(-1.2, 1.2);
        const pose p0 = pose_of(x, y, z, a, b), p1 = pose_of(x + rnd(-60, 60), y + rnd(-60, 60), z + rnd(-60, 60), a + rnd(-0.08, 0.08), b + rnd(-0.05, 0.05));
        const title_camera c0 = camera(&p0, tx, ty), c1 = camera(&p1, tx, ty);
        const float j0[2] = { (float)rnd(-1, 1) / W, (float)rnd(-1, 1) / H }, j1[2] = { (float)rnd(-1, 1) / W, (float)rnd(-1, 1) / H };
        float d0[32], d1[32], d2[32];
        CHECK(tcam_ok(&c0) && tcam_ok(&c1));
        tcam_packet(&c0, XF, j0, 0, d0); tcam_packet(&c1, XF, j1, 0, d1); tcam_packet(&c1, XF, j0, 0, d2);
        /* a point in this picture, from 1.5 m to 600 m away */
        const double far_ = 150.0 * pow(400.0, rnd(0, 1)), sx = rnd(-0.95, 0.95) * tx * far_, sy = rnd(-0.95, 0.95) * ty * far_;
        double w[3], k0[4], k1[4], q0[3], q1[3], v[2];
        for (int i = 0; i < 3; i++) w[i] = p1.at[i] + p1.ahead[i] * far_ + p1.right[i] * sx + p1.up[i] * sy;
        clip_of(&c0, w, k0); clip_of(&c1, w, k1);
        for (int k = 0; k < 4; k++) { double q = d1[12 + k]; for (int r = 0; r < 3; r++) q += w[r] * d1[4 * r + k]; NEAR(q, k1[k], 0.03); }   /* (cm: what a float of 71,000 leaves) */
        if (k0[3] < 50) continue;
        pixel_of(k0, NULL, q0); pixel_of(k1, j1, q1);           /* then without a jitter, now as it is drawn */
        double u1[3]; pixel_of(k1, NULL, u1);
        vector_of(d1, d0, q1[0], q1[1], (float)q1[2], v);
        const double want[2] = { q0[0] - u1[0], q0[1] - u1[1] }, len = 1 + fabs(want[0]) + fabs(want[1]);
        NEAR(v[0], want[0], 0.02 * len); NEAR(v[1], want[1], 0.02 * len);
        const double e = fmax(fabs(v[0] - want[0]), fabs(v[1] - want[1])) / len; if (e > worst) worst = e;
        /* the camera stood still, only the jitter is another one: nothing moved, or the picture would swim */
        vector_of(d1, d2, q1[0], q1[1], (float)q1[2], v);
        NEAR(v[0], 0, 0.01); NEAR(v[1], 0, 0.01);
        if (fabs(v[0]) > still) still = fabs(v[0]);
        if (fabs(v[1]) > still) still = fabs(v[1]);
    }
    printf("vectors: at worst %.5f of (1 + their length) pixels off, %.5f pixels with the camera still\n", worst, still);

    /* the jitter: + is to the right and, in the epilogue's clip space, up; half a pixel is 1 / size */
    {
        const pose p = pose_of(1000, 2000, 300, 0.3, 0.1); const title_camera c = camera(&p, tx, ty);
        const double w[3] = { p.at[0] + 900 * p.ahead[0], p.at[1] + 900 * p.ahead[1], p.at[2] + 900 * p.ahead[2] };
        const float j[2] = { 1.0f / W, 1.0f / H };
        double k[4], a[3], b[3]; clip_of(&c, w, k); pixel_of(k, NULL, a); pixel_of(k, j, b);
        NEAR(b[0] - a[0], 0.5, 1e-4); NEAR(b[1] - a[1], -0.5, 1e-4); NEAR(b[2] - a[2], 0, 0);
        float d[32]; tcam_packet(&c, XF, j, 1, d);
        CHECK(d[24] == j[0] && d[25] == j[1] && d[20] == XF[4] && d[21] == XF[5] && d[26] == 1.0f && d[18] == XF[2] && d[19] == XF[6]);
        CHECK(d[27] == 10.0f && d[28] == 1e6f && d[29] == (float)tx && d[30] == (float)ty);
        /* up in the world is up in the picture, right is right */
        double u[3], r[3], t[3];
        for (int i = 0; i < 3; i++) { t[i] = w[i] + 50 * p.up[i]; } clip_of(&c, t, k); pixel_of(k, NULL, u); CHECK(u[1] < a[1] - 10);
        for (int i = 0; i < 3; i++) { t[i] = w[i] + 50 * p.right[i]; } clip_of(&c, t, k); pixel_of(k, NULL, r); CHECK(r[0] > a[0] + 10);
    }
    /* cuts */
    {
        const pose p = pose_of(1000, 2000, 300, 0.3, 0.1);
        title_camera a = camera(&p, tx, ty), b;
        const struct { double move, turn; int plain, said; } k[] = { { 0, 0, 0, 0 }, { 60, 0.05, 0, 0 }, { 90, 0.08, 0, 0 }, { 130, 0, 0, 1 }, { 0, 0.12, 0, 1 }, { 0, 0.30, 0, 1 }, { 480, 0, 0, 1 }, { 520, 0, 1, 1 }, { 0, atan(tx) - 0.03, 0, 1 }, { 0, atan(tx) + 0.03, 1, 1 }, { 9000, 2, 1, 1 } };
        for (int i = 0; i < (int)(sizeof k / sizeof k[0]); i++) {
            const pose q = pose_of(1000 + k[i].move, 2000, 300, 0.3 + k[i].turn, 0.1);
            b = camera(&q, tx, ty);
            b.cut = 0; CHECK(tcam_cut(&a, &b) == k[i].plain);
            b.cut = 1; CHECK(tcam_cut(&a, &b) == k[i].said);
        }
        /* a narrow picture (a scope's): 20 degrees, as before; a mouse that turns 180 degrees in 0.2 s is no cut at any rate from 30 on */
        { const title_camera n = camera(&p, 0.15, 0.09); const pose q = pose_of(1000, 2000, 300, 0.3 + 0.30, 0.1), r = pose_of(1000, 2000, 300, 0.3 + 0.38, 0.1);
          b = camera(&q, 0.15, 0.09); CHECK(!tcam_cut(&n, &b)); b = camera(&r, 0.15, 0.09); CHECK(tcam_cut(&n, &b)); }
        { static const int fps[] = { 30, 60, 120, 144, 240, 300 };
          for (int i = 0; i < 6; i++) { const pose q = pose_of(1000, 2000, 300, 0.3 + 3.14159265 / 0.2 / fps[i], 0.1); b = camera(&q, 0.75, 0.42); const title_camera w = camera(&p, 0.75, 0.42); CHECK(!tcam_cut(&w, &b)); } }
        b = a; b.vp[5] = NAN; CHECK(!tcam_ok(&b)); b = a; b.eye[1] = INFINITY; CHECK(!tcam_ok(&b)); b = a; b.zfar = b.znear; CHECK(!tcam_ok(&b));
        b = a; memset(b.vp, 0, sizeof b.vp); CHECK(!tcam_ok(&b));
    }
    /* the way through the draw engine */
    {
        const backend be = { NULL, take };
        g.be = &be;
        pose p = pose_of(1000, 2000, 300, 0.3, 0.1);
        title_camera c = camera(&p, tx, ty);
        CHECK(eng_tcam_depth() == 0);
        the_end(); CHECK(s_sends == 0);                                             /* a menu before any scene */
        g.frames++; a_picture(&c); a_draw(); a_draw(); CHECK(s_sends == 1 && s_sent[26] == 1.0f); the_end(); the_end(); CHECK(s_sends == 1 && s_gf == 2);
        CHECK(s_sent[24] == 0.25f / W && s_sent[25] == -0.5f / H);
        s_zeta = 0x900; g.n_zdepths = 3; g.zdepths[1].handle = 77; g.zdepths[1].location = 1; g.zdepths[1].offset = 0x100; g.zdepths[2].handle = 78; g.zdepths[2].location = 1; g.zdepths[2].offset = 0x900;
        CHECK(eng_tcam_depth() == 77);          /* the first scene draw's, whatever is bound now */
        for (int i = 0; i < 5; i++) {                                               /* play: one a picture, no cut */
            g.frames++; p.at[0] += 20; c = camera(&p, tx, ty); a_picture(&c); a_draw(); a_draw(); the_end();
            CHECK(s_sends == 2 + i && s_sent[26] == 0.0f); CHECK(s_gf == 3u + (u32)i);
        }
        title_camera other = c; other.eye[0] += 40000;                              /* a small picture's view in front, nobody drew with it at this size */
        g.frames++; a_picture(&other); a_picture(&c); a_draw(); CHECK(s_sends == 7 && s_sent[26] == 0.0f);
        a_picture(&other); a_draw(); CHECK(s_sends == 7); the_end();                /* one behind it: the picture has its camera already */
        { const u32 kept = s_tcam.n_kept; other.cut = 1;                            /* the game cut there: of the next camera only the numbers are asked */
          a_picture(&other); a_picture(&c); CHECK(s_tcam.c.cut == 1 && s_tcam.n_kept == kept + 1 && !tcam_cut(&s_tcam.was, &s_tcam.c));
          s_tcam.waits = 0; other.cut = 0; a_picture(&c); CHECK(s_tcam.c.cut == 0); s_tcam.waits = 0; s_gf_comp = 1; }
        g.frames++; the_end();                                                      /* (a run of composites is one) */
        s_gf_comp = 0; the_end(); CHECK(s_sends == 8 && s_sent[26] == 1.0f && s_sent[24] == 0.0f && s_sent[25] == 0.0f);     /* a picture without a scene */
        g.frames++; a_picture(&c); a_draw(); CHECK(s_sends == 9 && s_sent[26] == 1.0f); the_end();       /* and the first one after it */
        g.frames++; a_picture(&c); a_draw(); CHECK(s_sends == 10 && s_sent[26] == 0.0f); the_end();
        g.frames += 5; a_picture(&c); a_draw(); CHECK(s_sends == 11 && s_sent[26] == 1.0f); the_end();   /* a load: presents without a picture */
        g.frames++; p.at[1] += 3000; c = camera(&p, tx, ty); a_picture(&c); a_draw(); CHECK(s_sends == 12 && s_sent[26] == 1.0f); the_end();
        const u32 n = title_camera_send(&c); for (int i = 0; i < 64; i++) title_camera_send(&c);
        g.frames++; rsx_draw_engine_title_camera(n); CHECK(!s_tcam.waits && s_tcam.n_lost == 1);         /* sixty-four behind: not taken */
        g.frames++; a_picture(&c); a_draw(); CHECK(s_sends == 13); the_end();
    }
    printf("%s: %d checks, %d wrong\n", bad ? "FAILED" : "ok", ran, bad);
    return bad != 0;
}
