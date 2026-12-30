/* The loops and the delay lines of the reverb (../sound_reverb.h) on made-up sound, against the same written plainly. No game, none of
 * its tables: the resampler, which needs one, is not here.
 *   F="-std=gnu17 -O2 -DPS3_GAME_MODULE=1 -DSPU_FLOAT_RZ_ONLY=1 -DSPU_LS_FASTPATH=1 -D_CRT_SECURE_NO_WARNINGS -fno-strict-aliasing -fwrapv
 *      -ffp-contract=off -w -Iengine/include -Iengine/runtime/spu -Iengine/libs/spurs -Inatives/spu -I<the port's folder with native_images.h>"
 *   clang $F -march=x86-64-v3 natives/spu/tests/test_sound_reverb.c -o t.exe && t.exe      and once more with -march=x86-64-v2 */
#include "sound_reverb.h"
#include <stdio.h>
#include <stdlib.h>

static int s_fails;
#define CHECK(c, ...) do { const int c_ = (c); printf("  [%s] ", c_ ? "ok" : "FAIL"); printf(__VA_ARGS__); printf("\n"); s_fails += !c_; } while (0)

/* memory of a game that is not there: addresses from BASE on */
enum { BASE = 0x10000000, ROOM = 0x20000, CALLS = 60 };
static uint8_t s_memory[ROOM] ALIGNED;
static const uint8_t* t_read(wws_njob* nj, uint32_t ea, uint32_t size) { (void)nj; return ea >= BASE && ea - BASE <= ROOM && size <= ROOM - (ea - BASE) ? s_memory + (ea - BASE) : NULL; }
static int s_outside;
static void t_put(wws_njob* nj, uint32_t ea, const uint8_t* src, uint32_t size, const uint8_t* dc)
{
    (void)dc;
    if (t_read(nj, ea, size)) memcpy(s_memory + (ea - BASE), src, size);
    else s_outside++;
}

static uint32_t s_seed = 1;
static float noise(void) { s_seed ^= s_seed << 13; s_seed ^= s_seed >> 17; s_seed ^= s_seed << 5; return (float)((int32_t)s_seed >> 8) * (1.0f / 8388608.0f); }
static float fetch(const uint8_t* p, uint32_t i, int be) { float f; if (be) return gf(p + 4 * i); memcpy(&f, p + 4 * i, 4); return f; }
static void store(uint8_t* p, uint32_t i, float f, int be) { if (be) pf(p + 4 * i, f); else memcpy(p + 4 * i, &f, 4); }

static void loops(void)
{
    static uint8_t in[4 * 4 * 512] ALIGNED, out[4 * 512] ALIGNED;
    static float want[512];
    for (int be = 0; be < 2; be++) {
        double worst = 0.0, last = 0.0;
        const float gain[4] = { 0.5f, -0.25f, 1.0f, 0.125f }, step[4] = { 1e-3f, 2e-3f, -3e-3f, 0.0f };
        for (uint32_t i = 0; i < 4 * 512; i++) store(in, i, noise(), be);
        for (uint32_t i = 0; i < 512; i++) {
            const float was = noise();
            double sum = was;
            store(out, i, was, be);
            for (uint32_t k = 0; k < 4; k++) sum += fetch(in, 4 * i + k, be) * ((double)gain[k] + i * (double)step[k]);
            want[i] = (float)sum;
        }
        float after[4];
        _mm_storeu_ps(after, frames_sum(in, out, 512, _mm_loadu_ps(gain), _mm_loadu_ps(step), be));
        for (uint32_t i = 0; i < 512; i++) worst = fmax(worst, fabs(fetch(out, i, be) - want[i]));
        for (uint32_t k = 0; k < 4; k++) last = fmax(last, fabs(after[k] - (gain[k] + 512.0 * step[k])));
        CHECK(worst < 1e-5 && last < 1e-5, "four channels added to one, %s: %.1e off, gains %.1e off", be ? "the game's byte order" : "this machine's", worst, last);

        int same = 1;
        for (int k = 0; k < 3; k++) {
            const float by = k == 0 ? 1.0f : k == 1 ? 1.013f : 0.98f, from = 0.3f;
            const float rest = delay_run(in, out, 256, by, from);
            for (uint32_t i = 0; i < 256; i++) {
                const double at = from + (double)i * by;
                if (fabs(at - floor(at + 0.5)) > 1e-3 && fetch(out, i, be) != fetch(in, (uint32_t)at, be)) same = 0;
            }
            const double end = from + 256.0 * by;
            if (fabs(rest - (end - floor(end))) > 1e-3) same = 0;
        }
        CHECK(same, "a line read at three speeds, %s", be ? "the game's byte order" : "this machine's");
    }

    /* a quarter of the matrix is its own inverse */
    float frame[4][N] ALIGNED, back[4][N] ALIGNED;
    double worst = 0.0, sums = 0.0;
    for (int k = 0; k < 4; k++) for (int i = 0; i < N; i++) frame[k][i] = noise();
    vn v[4] = { N_LOAD(frame[0]), N_LOAD(frame[1]), N_LOAD(frame[2]), N_LOAD(frame[3]) };
    mix_16(v, N_ALL(0.25f));
    for (int k = 0; k < 4; k++) N_STORE(back[k], v[k]);
    /* the first number out is the sum of all 16 */
    for (int k = 0; k < 4; k++) for (int i = 0; i < 4; i++) sums += frame[k][i];
    CHECK(fabs(back[0][0] - 0.25 * sums) < 1e-5, "the 16 lines mixed: the first is the sum of all");
    mix_16(v, N_ALL(0.25f));
    for (int k = 0; k < 4; k++) N_STORE(back[k], v[k]);
    for (int k = 0; k < 4; k++) for (int i = 0; i < N; i++) worst = fmax(worst, fabs(back[k][i] - frame[k][i]));
    CHECK(worst < 1e-5, "mixed twice they are what they were: %.1e off", worst);
}

/* noise goes into a line for 60 calls; what comes out is the same noise `delay` samples later, from the call on in which the line is full */
static void line(uint32_t n, uint32_t delay, uint32_t flags)
{
    static sj_job job;
    static sj_voice voice;
    static reverb r;
    static float in[CALLS * RV_FRAMES], x[CALLS][RV_FRAMES];
    static uint8_t l[L_TAP + 0x40] ALIGNED;
    wws_njob nj;
    memset(&nj, 0, sizeof nj); memset(&job, 0, sizeof job); memset(&voice, 0, sizeof voice); memset(&r, 0, sizeof r); memset(l, 0, sizeof l);
    for (uint32_t i = 0; i < ROOM; i++) s_memory[i] = 0x55;                 /* what is in the line at first must not be heard */
    nj.read = t_read; nj.put = t_put;
    job.nj = &nj; job.own = &r;
    p32(voice.par + 8, BASE); p32(voice.state + 0x1C, ROOM);
    r.n = n; r.per = 1.0f / (float)n;
    uint32_t used = 0;
    int fine = line_open(&voice, l, n, 1.0f / RV_RATE, (float)delay + 8.0f, 1.0f, 1.0f, 1, 1, flags | LF_SAMPLES, 0.0f, &used);
    tap_set(l, 0, (float)delay);
    uint32_t full_at = ~0u, wrong = 0, silent = 0;
    for (uint32_t k = 0; k < CALLS && fine; k++) {
        rv_read from[1][2];
        float out[RV_FRAMES + 8] ALIGNED;
        for (uint32_t i = 0; i < n; i++) in[k * n + i] = 0.9f * noise();
        r.used = r.n_fresh = 0;
        fine = line_whole(&voice, l) && line_read(&job, &r, l, from);
        if (!fine) break;
        if (from[0][0].at && full_at == ~0u) full_at = k;
        tap_sound(&job, &r, l, l + L_TAP, from[0], in + k * n, out);
        memcpy(x[k], in + k * n, 4 * n);
        line_write(&r, l, x[k]);
        rv_close(&job);
        /* the call in which a line gets full fades in */
        if (full_at == ~0u || k <= full_at) continue;
        for (uint32_t i = 0; i < n; i++) {
            const float want = in[k * n + i - delay];
            if (fabsf(out[i] - want) > (flags & LF_FLOATS ? 0.0f : 1.0f / 32768.0f)) wrong++;
            silent += out[i] == 0.0f && want != 0.0f && fabsf(want) > 1e-4f;
        }
    }
    CHECK(fine && !wrong && !silent && !s_outside && full_at != ~0u && full_at + 2 < CALLS, "a line of %s, %u samples a call, %u late: full at call %d, %u wrong", flags & LF_FLOATS ? "floats" : "16 bits", n, delay, (int)full_at, wrong);
}

int main(void)
{
    _mm_setcsr(0xFFC0);                 /* as in a job: toward zero, nothing tiny */
    printf("loops\n");
    loops();
    printf("delay lines\n");
    for (uint32_t n = 64; n <= RV_FRAMES; n *= 2)
        for (uint32_t flags = 0; flags <= LF_FLOATS; flags += LF_FLOATS) { line(n, n, flags); line(n, 311, flags); line(n, 1097, flags); }
    printf("%d failed\n", s_fails);
    return s_fails != 0;
}

/* what the engine has and this program does not call */
int spu_native_register(int image, uint32_t at, int (*fn)(spu_context*)) { (void)image; (void)at; (void)fn; return 0; }
