/*
 * pc_drs -- see pc_drs.h.
 *
 * The rules:
 *  - Only GPU time decides. A frame is "over" when its GPU time passes 92 % of the target period.
 *  - Where the frame interval means something (no v-sync blocking) and the GPU sat idle for more than
 *    30 % of it, the CPU is the limit (and an idle card clocks down, which inflates its times): no step down.
 *  - Down fast: 4 of the last 6 frames over, or 3 in a row over 130 % of the target. At most two rungs at
 *    once, to the first rung predicted to fit (part of a frame's cost does not scale with pixels).
 *  - Up slowly: a whole quiet stretch (2 s at first) in which the slowest frame, scaled with the pixel count,
 *    still fits under 90 % of the target; one rung at a time.
 *  - No pumping: a step up that has to be taken back within 5 s doubles the next stretch (up to 32 s); 30 s
 *    without any change brings it back to 2 s.
 */
#include "pc_drs.h"
#include <stdio.h>
#include <string.h>

#include <math.h>
#include <string.h>

#define PC_DRS_OVER      0.92      /* of the target: a frame counts as over */
#define PC_DRS_PANIC     1.30
#define PC_DRS_FIT_DOWN  0.95
#define PC_DRS_FIT_UP    0.90
#define PC_DRS_FIXED     0.30      /* the share of a GPU frame that does not scale (shadow maps, guest textures) */
#define PC_DRS_UP_WAIT   2000.0
#define PC_DRS_UP_MAX    32000.0
#define PC_DRS_UP_N      30        /* at least this many samples in the stretch */

static void restart_windows(pc_drs* d)
{
    d->n_win = d->i_win = 0;
    d->up_since = -1.0; d->up_peak = 0.0; d->up_count = 0;
    d->panic = 0; d->over = 0;
}

void pc_drs_init(pc_drs* d, int max_q, int floor_q, int rungs)
{
    memset(d, 0, sizeof *d);
    if (max_q < 6) max_q = 6;
    if (floor_q > max_q) floor_q = max_q;
    if (floor_q < 6) floor_q = 6;
    if (rungs < 1) rungs = 1;
    if (rungs > PC_DRS_MAX_RUNGS) rungs = PC_DRS_MAX_RUNGS;
    d->q[0] = max_q; d->n = 1;
    for (int k = 1; k < rungs; k++) {
        const int q = (int)floor(max_q + (double)(floor_q - max_q) * k / (rungs - 1) + 0.5);
        if (q < d->q[d->n - 1] && q >= floor_q) d->q[d->n++] = q;
    }
    d->up_wait = PC_DRS_UP_WAIT;
    d->up_since = -1.0;
}

static double area(const pc_drs* d, int k) { return (double)d->q[k] * (double)d->q[k]; }

static void change(pc_drs* d, int to, double now)
{
    const int dir = to < d->at ? 1 : -1;
    if (dir < 0) {
        if (d->last_dir > 0 && now - d->changed_at < 5000.0) {
            d->up_wait *= 2.0;
            if (d->up_wait > PC_DRS_UP_MAX) d->up_wait = PC_DRS_UP_MAX;
        }
        d->downs++;
    } else d->ups++;
    d->at = to; d->last_dir = dir; d->changed_at = now;
    restart_windows(d);
}

/* the middle of the window (the window is tiny: a copy and an insertion sort) */
static double median(const pc_drs* d)
{
    double s[PC_DRS_DOWN_N];
    const int n = d->n_win;
    for (int i = 0; i < n; i++) {
        double v = d->win[i];
        int j = i;
        while (j > 0 && s[j - 1] > v) { s[j] = s[j - 1]; j--; }
        s[j] = v;
    }
    return n ? s[n / 2] : 0.0;
}

int pc_drs_sample(pc_drs* d, double gpu_ms, int rung, double target_ms, double interval_ms, int honest_interval,
                  double now)
{
    if (d->n < 2 || rung != d->at) return d->at;          /* a frame drawn at another size says nothing */
    if (!(gpu_ms > 0.0) || !(gpu_ms < 1000.0) || !(target_ms > 1.0) || !(target_ms < 200.0) || !isfinite(now))
        return d->at;
    /* a lone spike (a hitch: uploads, a shader, the OS) is not the scene's load */
    if (d->n_win >= 3) {
        const double m = median(d);
        if (gpu_ms > 3.0 * m && gpu_ms > 1.5 * target_ms && ++d->over < 2) return d->at;
    }
    d->over = 0;
    d->win[d->i_win] = gpu_ms;
    d->i_win = (d->i_win + 1) % PC_DRS_DOWN_N;
    if (d->n_win < PC_DRS_DOWN_N) d->n_win++;

    /* idle for over 30 % of the frame: not the GPU's limit */
    const int idle = honest_interval && interval_ms > 0.0 && interval_ms < 1000.0 && gpu_ms < 0.7 * interval_ms;

    d->panic = !idle && gpu_ms > PC_DRS_PANIC * target_ms ? d->panic + 1 : 0;
    int over = 0;
    for (int i = 0; i < d->n_win; i++) over += d->win[i] > PC_DRS_OVER * target_ms;
    if (d->at + 1 < d->n && !idle && (d->panic >= 3 || (d->n_win == PC_DRS_DOWN_N && over >= 4))) {
        const double m = median(d);
        int to = d->at + 1;
        while (to + 1 < d->n && to < d->at + 2 &&
               m * (PC_DRS_FIXED + (1.0 - PC_DRS_FIXED) * area(d, to) / area(d, d->at)) > PC_DRS_FIT_DOWN * target_ms)
            to++;
        change(d, to, now);
        return d->at;
    }

    if (d->changed_at > 0.0 && now - d->changed_at > 30000.0) d->up_wait = PC_DRS_UP_WAIT;
    if (d->at > 0) {
        /* would this frame still fit one rung up, all of it scaling with the pixels? */
        const double up = gpu_ms * area(d, d->at - 1) / area(d, d->at);
        if (up > PC_DRS_FIT_UP * target_ms) { d->up_since = -1.0; d->up_peak = 0.0; d->up_count = 0; }
        else {
            if (d->up_since < 0.0) d->up_since = now;
            d->up_count++;
            if (up > d->up_peak) d->up_peak = up;
            if (now - d->up_since >= d->up_wait && d->up_count >= PC_DRS_UP_N) change(d, d->at - 1, now);
        }
    }
    return d->at;
}

/* What a picture costs, measured in this game on an RTX 2070 SUPER (docs/RESOLUTION.md): 3.2 ms at 720p, 4.3 at 1080p, 6.1 at 1440p, so
 * about 2.2 ms and 1.07 for each million pixels. By that a card needs, of the 16.7 ms there are at 60 pictures a second:
 *   GTX 1050 Ti, GTX 960 (0.3 of its speed)  11 at 720p, 14 at 1080p before a dear scene      720p
 *   GTX 1650 (0.4), RX 580 (0.55)            11 and 8 at 1080p                                 1080p
 *   RTX 3060 (0.9)                           7 at 1440p, 11 at 5120x1440                       1440p
 * Memory is the only thing every driver tells about how fast a card is, so the limits sit where the slowest card with that much still
 * holds it, and the dynamic size catches what is dearer. */
void pc_auto_choose(const pc_auto_pc* pc, pc_auto_pick* out)
{
    const unsigned mb = pc->vram_mb;
    const double shape = pc->w > 0 && pc->h > 0 ? (double)pc->w / pc->h : 16.0 / 9.0;
    const int wide = shape > 1.9;                          /* more pixels at the same height; the dynamic size runs there, too */
    int card, cpu, most;
    if (pc->integrated || (mb && mb <= 3584u)) card = 0;   /* integrated, up to 3 GB */
    else if (mb && mb <= 4608u) card = pc->half_floats == 1 ? 1 : 0;       /* 4 GB */
    else if (mb <= 6656u) card = 1;                        /* 6 GB, and one that does not say */
    else if (mb >= 14848u && pc->h >= 1400) card = 3;      /* 16 GB and a screen that shows it */
    else card = 2;
    /* the processor: a small core counts half. An integrated card takes its power from the processor's share */
    const int halves = 2 * pc->fast + pc->slow;
    if (pc->integrated || !pc->avx2 || (pc->threads > 0 && pc->threads <= 4) || (halves > 0 && halves < 8)) cpu = 0;
    else if (halves > 0 && halves <= 12) cpu = 1;
    else cpu = pc->fast >= 8 ? 3 : 2;

    most = card == 0 ? 12 : card == 1 ? 18 : card == 2 ? 24 : 36;
    if (wide && card == 1 && shape > 3.0) most = 12;       /* 3840x1080 is as many pixels as 1440p */
    if (wide && card == 2 && mb < 9728u) most = 18;
    if (wide && card == 3) most = 24;
    static const int size[] = { 12, 18, 24, 36 };          /* the menu's: 720p, 1080p, 1440p, 4K */
    out->q = most;
    for (int i = 0; i < 4 && pc->h > 0; i++)
        if (size[i] * 60 >= pc->h * 9 / 10) { if (size[i] < most) out->q = size[i]; break; }
    out->card = card; out->cpu = cpu;
    const double mpix = (out->q * 60.0) * (out->q * 60.0) * (wide ? shape : 16.0 / 9.0) / 1e6;
    out->msaa = card == 3 && mpix < 4.2;
    out->drs = !out->msaa;
}

int pc_drs_screen(unsigned gw, unsigned gh, unsigned guest_w, unsigned guest_h)
{
    return gw && gh && (unsigned long long)gw * guest_h == (unsigned long long)gh * guest_w;
}

int pc_drs_builtin(unsigned gw, unsigned gh, int rgba8_colour)
{
    /* the full-size colour targets, the blur pyramid's screen-shaped levels, the 512x288 particle buffer */
    static const unsigned short kList[][2] = { { 1280, 720 }, { 640, 360 }, { 320, 180 }, { 160, 90 }, { 80, 45 },
                                               { 512, 288 } };
    if (!rgba8_colour) return 0;
    for (unsigned i = 0; i < sizeof kList / sizeof kList[0]; i++)
        if (gw == kList[i][0] && gh == kList[i][1]) return 1;
    return 0;
}

int pc_drs_separate(unsigned vram_mb, int screen, int known)
{
    return !screen || known || vram_mb >= PC_DRS_SEPARATE_MB;
}

int pc_drs_want(int cur, int at, int still, unsigned pending)
{
    return pending ? cur : still ? 0 : at;
}

unsigned pc_drs_budget_mb(unsigned vram_mb)
{
    if (!vram_mb) return 512u;
    return vram_mb / 6u > 1536u ? 1536u : vram_mb / 6u;
}

int pc_drs_over(unsigned total_mb, unsigned budget_mb, int steps)
{
    return total_mb > budget_mb && steps > 2;
}

#define PC_DRS_MARKS_HEAD "drsmarks 1\n"

int pc_drs_marks_parse(const char* text, pc_drs_shape* out, int max)
{
    const size_t head = sizeof PC_DRS_MARKS_HEAD - 1u;
    if (!text || strncmp(text, PC_DRS_MARKS_HEAD, head)) return 0;
    int n = 0;
    for (const char* p = text + head; *p && n < max;) {
        pc_drs_shape v;
        int used = 0;
        if (sscanf(p, "%u %u %u %u%n", &v.gw, &v.gh, &v.fmt, &v.usage, &used) != 4 || !used) return 0;
        if (!v.gw || !v.gh || v.gw > 4096u || v.gh > 4096u) return 0;
        p += used;
        while (*p == '\r' || *p == '\n') p++;
        out[n++] = v;
    }
    return n;
}

int pc_drs_marks_print(char* out, int cap, const pc_drs_shape* list, int n)
{
    int at = snprintf(out, (size_t)(cap > 0 ? cap : 0), "%s", PC_DRS_MARKS_HEAD);
    for (int i = 0; i < n && at > 0 && at < cap; i++)
        at += snprintf(out + at, (size_t)(cap - at), "%u %u %u %u\n", list[i].gw, list[i].gh, list[i].fmt, list[i].usage);
    return at > 0 && at < cap ? at : 0;
}
