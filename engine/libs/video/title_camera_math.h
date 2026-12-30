/* title_camera_math.h -- from a title's camera (ps3emu/title_camera.h) to rsx_draw_backend.set_camera's 32 numbers, and what
 * counts as a cut. Plain arithmetic, no state: tests/test_title_camera.c. */
#ifndef TITLE_CAMERA_MATH_H
#define TITLE_CAMERA_MATH_H
#include <math.h>
#include <string.h>
#include "../../include/ps3emu/title_camera.h"

/* numbers a view can have: what is not finite, or has no width, is not used */
static int tcam_ok(const title_camera* c)
{
    for (int i = 0; i < 16; i++) if (!(c->vp[i] > -1e12f && c->vp[i] < 1e12f)) return 0;
    for (int i = 0; i < 3; i++) if (!(c->eye[i] > -1e9f && c->eye[i] < 1e9f)) return 0;
    const float l = c->vp[3] * c->vp[3] + c->vp[7] * c->vp[7] + c->vp[11] * c->vp[11];
    return l > 1e-12f && c->znear > 0.0f && c->zfar > c->znear && c->zfar < 1e12f && c->tan_x > 0.0f && c->tan_x < 1e3f && c->tan_y > 0.0f && c->tan_y < 1e3f;
}
/* xf: the viewport epilogue of a scene draw without jitter {x, y, z scale, -, x, y, z offset}; jit: what is added to its offset */
static void tcam_packet(const title_camera* c, const float* xf, const float* jit, int cut, float d[32])
{
    memset(d, 0, 32 * sizeof *d);
    memcpy(d, c->vp, 16 * sizeof *d);
    /* world places instead of places relative to the eye: the last row takes the eye out */
    for (int k = 0; k < 4; k++) {
        double a = c->vp[12 + k];
        for (int r = 0; r < 3; r++) a -= (double)c->eye[r] * (double)c->vp[4 * r + k];
        d[12 + k] = (float)a;
    }
    d[16] = xf[0]; d[17] = xf[1]; d[18] = xf[2]; d[19] = xf[6];
    d[20] = xf[4]; d[21] = xf[5];
    d[24] = jit[0]; d[25] = jit[1];
    d[26] = cut ? 1.0f : 0.0f;
    d[27] = c->znear; d[28] = c->zfar; d[29] = c->tan_x; d[30] = c->tan_y;
}
/* A cut: moved more than 500 units from one picture to the next, or turned so far that less than half of the picture is still there.
 * Where the title calls it one, 5 degrees or 100 units do: a new shot may look a similar way. Less than that is no cut whatever the
 * title says: the vectors are right for any move, and a title that says it too often would never get a history.
 * How far a turn may go is a matter of the picture's width and not of the time: what has left the picture has no history anyway, the rest has
 * one, with the right vectors. 20 degrees (as eng_camera_send has it) were too few: a mouse turns that far in one picture of 1/30 s, each
 * quick look around threw the history away in every one of its pictures. The place in pictures as well: 500 units are 150 m/s at 30 of
 * them a second, 75 at 15; the fastest fall of the hero is about 45. */
static int tcam_cut(const title_camera* was, const title_camera* now)
{
    double a = 0.0, b = 0.0, ab = 0.0, m = 0.0;
    for (int r = 0; r < 3; r++) {       /* clip.w grows along the view: its column is the way the camera looks */
        const double p = was->vp[4 * r + 3], q = now->vp[4 * r + 3], e = (double)now->eye[r] - (double)was->eye[r];
        a += p * p; b += q * q; ab += p * q; m += e * e;
    }
    if (!(a > 0.0 && b > 0.0)) return 1;
    const double dot = ab / sqrt(a * b), wide = was->tan_x > now->tan_x ? was->tan_x : now->tan_x, half = 1.0 / sqrt(1.0 + wide * wide);
    return now->cut ? dot < 0.9962 || m > 100.0 * 100.0 : dot < (half < 0.94 ? half : 0.94) || m > 500.0 * 500.0;
}
#endif
