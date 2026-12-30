/* The water's waves 30 times a second with textures in between (../../main/water_between.h, water_steps.cpp): the real water job on two sets of the same
 * waves. One moves on in every picture, as the game does it; the other as water_steps.cpp does. Each picture's texture is compared, at 24 to 300 pictures
 * a second, even and uneven, with hitches, with a pause, and with water that is out of sight for a while. fake_job.h says how to build it. */
#define NATIVE_IMAGE_jobmod_0308a0f1346d_e4e10 1
#define FAKE_JOB_SPU_CALLS 1
#define FAKE_JOB_CHANNELS 1
#include "fake_job.h"
#include "../jobmod_0308a0f1346d.c"
#include "../../main/water_between.h"

enum { STATE_BYTES = 0x4010, PICTURES = 400 };
static uint32_t s_game, s_ours, s_texture[4];           /* the game's; ours in place, and the two of our own */

static int job(uint32_t state, uint32_t texture, double seconds)
{
    fake_job f;
    const uint32_t top = g_top;
    P32(state + S_TEXTURE, texture);
    PF(state + S_TIME_STEP, (float)seconds);
    fake_begin(&f, 1, state, 0);
    f.nj.buf[0].used = f.nj.buf[0].load = 1;
    f.nj.buf[0].ea = state;
    f.nj.buf[0].size = STATE_BYTES;
    const int done = fake_job_run(&f, &g_job);
    g_top = top;
    return done;
}

typedef struct { water_clock clock; double unseen; int newest, ready, in_place, jobs, mixed; } ours_t;
static void move(ours_t* o, int here)
{
    const double seconds = water_ask(&o->clock, !here);
    here = here || !(o->clock.ahead > 0.0);
    if (!here) {
        if (o->in_place) memcpy(at_ea(s_texture[2 + o->newest]), at_ea(s_texture[1]), LEVELS);
        o->newest ^= 1;
    }
    CHECK(seconds >= 0.0 && seconds <= WATER_LONGEST, "a step of %g s", seconds);
    CHECK(job(s_ours, s_texture[here ? 1 : 2 + o->newest], seconds), "it runs");
    o->in_place = here;
    o->ready = 1;
    o->jobs++;
}

/* the texels' distance: the largest, and the sum */
static double apart(uint32_t a, uint32_t b, double* sum)
{
    double worst = 0;
    for (uint32_t i = 0; i < LEVELS; i += 2) {
        const double d = fabs((double)G16(a + i) - (double)G16(b + i));
        *sum += d;
        if (d > worst) worst = d;
    }
    return worst;
}

static void waves_of(int steep)
{
    memset(at_ea(s_game), 0, STATE_BYTES);
    for (uint32_t row = 0; row < 64; row++)
        for (uint32_t c = 0; c < WAVES; c++) {
            const double n = row < 32 ? (double)row : (double)row - 64, k = sqrt(n * n + (double)c * c);
            PF(s_game + S_PHASE + (row * WAVES + c) * 4, (float)((rand() % 6283 - 3141) / 1000.0));
            if (k > 0) PF(s_game + S_AMPLITUDE + (row * WAVES + c) * 4, (float)((steep ? 0.05 : 6.0 / (k * k)) * (rand() % 1000) / 1000.0));
        }
    memcpy(at_ea(s_ours), at_ea(s_game), STATE_BYTES);
}

enum { EVEN, UNEVEN, HITCHES, PAUSED, AWAY, SLOWER };
static void play(double rate, int kind, int steep)
{
    static uint8_t before[LEVELS];
    ours_t o;
    memset(&o, 0, sizeof o);
    waves_of(steep);
    double worst = 0, sum = 0, jump = 0, time = 0, oldest = 0;
    int compared = 0;
    for (int n = 0; n < PICTURES; n++) {
        double dt = 1.0 / rate;
        if (kind == UNEVEN) dt *= 0.6 + (rand() % 800) / 1000.0;
        if (kind == HITCHES && n % 50 == 40) dt = 0.12;
        if (kind == PAUSED && n > 100 && n < 130) dt = 0.0;
        if (kind == SLOWER && n > 150 && n < 250) dt = 1.0 / 33.0;
        const int away = kind == AWAY && n > 100 && n < 300 && n < 100 + 7 * rate;      /* (after more than WATER_LONGEST they are other waves) */
        time += dt;
        CHECK(job(s_game, s_texture[0], dt), "it runs");

        /* the step (0xA98C8) */
        o.unseen += dt;
        water_goes_on(&o.clock, dt);
        if (!o.ready) o.clock.ahead = -dt;
        if (water_is_due(&o.clock) && !(o.ready && o.unseen > 0.25)) move(&o, !o.ready);
        /* and what draws it (0xAA108) */
        if (away) continue;
        o.unseen = 0;
        if (water_is_due(&o.clock)) move(&o, 1);
        if (!o.in_place) {
            water_mix(at_ea(s_texture[1]), at_ea(s_texture[2 + (o.newest ^ 1)]), at_ea(s_texture[2 + o.newest]), water_place(&o.clock), LEVELS);
            o.mixed++;
        }
        CHECK(o.clock.ahead >= -1e-6 && o.clock.ahead <= WATER_STEP + 1e-9, "the newest texture is %g s ahead", o.clock.ahead);
        if (o.clock.ahead > oldest) oldest = o.clock.ahead;
        const double off = apart(s_texture[0], s_texture[1], &sum);
        if (off > worst) worst = off;
        compared++;
        /* how far the waves go in 1/30 s: what one would see jump without textures in between */
        if (n % 40 == 0) {
            double none = 0;
            memcpy(before, at_ea(s_texture[0]), LEVELS);
            static uint8_t kept[STATE_BYTES];
            memcpy(kept, at_ea(s_game), STATE_BYTES);
            job(s_game, s_texture[0], WATER_STEP);
            for (uint32_t i = 0; i < LEVELS; i += 2) {
                uint16_t was; memcpy(&was, before + i, 2);
                const double d = fabs((double)G16(s_texture[0] + i) - (double)__builtin_bswap16(was));
                if (d > jump) jump = d;
                none += d;
            }
            memcpy(at_ea(s_game), kept, STATE_BYTES);
        }
    }
    const double mean = sum / compared / (LEVELS / 2);
    printf("%5.0f a second, %-8s %s: %5.1f jobs a second, off by %6.1f on average, %6.0f at most (1/30 s of movement: %.0f)\n", rate,
           (const char*[]){ "even", "uneven", "hitches", "paused", "away", "slower" }[kind], steep ? "steep" : "calm ", o.jobs / time, mean, worst, jump);
    CHECK(worst < 0.12 * jump + 8, "%g pictures a second: a texel is off by %g, 1/30 s moves them by %g", rate, worst, jump);
    /* (SLOWER has 33 pictures a second for a while, each with its own job) */
    CHECK(rate < 70 || kind == HITCHES || o.jobs / time < (kind == SLOWER ? 33.5 : 32.5), "%g jobs a second at %g", o.jobs / time, rate);
    CHECK(rate > 45 || (rate == 45 && kind == UNEVEN) || o.mixed == 0, "nothing in between at %g", rate);
    CHECK(kind != AWAY || o.jobs / time < 25, "water out of sight: %g jobs a second", o.jobs / time);
}

int main(void)
{
    s_game = take_ea(STATE_BYTES); s_ours = take_ea(STATE_BYTES);
    for (int i = 0; i < 4; i++) s_texture[i] = take_ea(LEVELS + 12);

    /* flat stays flat (one off by the rounding is allowed), the ends are exact */
    uint8_t *a = at_ea(s_texture[0]), *b = at_ea(s_texture[1]), *to = at_ea(s_texture[2]);
    for (uint32_t i = 0; i < LEVELS; i += 2) { a[i] = 0x80; a[i + 1] = 0; b[i] = (uint8_t)rand(); b[i + 1] = (uint8_t)rand(); }
    for (uint32_t place = 0; place <= 65536; place += 4096) {
        water_mix(to, a, a, place, LEVELS);
        for (uint32_t i = 0; i < LEVELS; i += 2) if (G16(s_texture[2] + i) != 32768) { CHECK(0, "flat at %u: %u", place, G16(s_texture[2] + i)); break; }
        water_mix(to, a, b, place, LEVELS);
        for (uint32_t i = 0; i < LEVELS; i += 2) {
            const double want = 32768 + ((double)G16(s_texture[1] + i) - 32768) * place / 65536.0;
            if (fabs(G16(s_texture[2] + i) - want) > 2) { CHECK(0, "at %u: %u, not %g", place, G16(s_texture[2] + i), want); break; }
        }
    }

    static const double rates[] = { 24, 30, 45, 60, 72, 90, 120, 144, 240, 300 };
    for (uint32_t i = 0; i < sizeof rates / sizeof rates[0]; i++) for (int kind = EVEN; kind <= SLOWER; kind++) play(rates[i], kind, i & 1);
    play(60, EVEN, 0); play(144, EVEN, 0); play(300, EVEN, 0);

    /* out of sight for an hour: a step that the job takes (it declines 64 s), and this picture's texture */
    water_clock w = { 0 };
    for (int i = 0; i < 3600 * 60; i++) water_goes_on(&w, 1 / 60.0);
    CHECK(water_is_due(&w) && water_ask(&w, 0) == WATER_LONGEST && w.ahead == 0.0 && water_place(&w) == 65536, "an hour out of sight");

    /* what it costs */
    uint64_t t = 0;
    for (int i = 0; i < 2000; i++) { const uint64_t from = __rdtsc(); water_mix(to, a, b, 2 + (uint32_t)i * 32, LEVELS); t += __rdtsc() - from; }
    printf("a texture in between: %.0f ticks\n", (double)t / 2000);
    return fake_end("water between");
}
