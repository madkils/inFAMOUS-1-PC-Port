/* The fixes for short frames (../frame_time_math.h) next to what the game does, at 30, 60, 120, 240 and 1000 frames a second. No game.
 *   clang++ -std=gnu++17 -O1 natives/main/tests/test_frame_time.cpp -o t.exe && t.exe */
#include "../frame_time_math.h"
#include "../../../engine/libs/game/inf2_frameclock.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

using namespace game::frametime;

static int s_fails;
#define CHECK(c, ...) do { const int c_ = (c); printf("  [%s] ", c_ ? "ok" : "FAIL"); printf(__VA_ARGS__); printf("\n"); s_fails += !c_; } while (0)
static const int kRates[] = {30, 60, 120, 240, 1000}, kUsual[] = {30, 60, 120, 144, 300}, kWhole[] = {30, 60, 120, 150, 300}, kCounts[] = {9, 6, 4};

/* the game's clock (0x78AA0): whole ticks, what is left over goes into the next frame */
struct Clock {
    uint32_t now; float rest, seconds;
    void tick(float dt) { seconds = dt; const float t = (dt + rest) * 1440.0f; const int32_t n = (int32_t)(t + 0.5f); rest = (t - (float)n) / 1440.0f; now += (uint32_t)n; }
};

/* pieces: ticks of flight behind a piece when it is hit for the first time, the frame of its first turn counted */
static uint32_t flight(int fps, bool ours, uint32_t start)
{
    Clock c = {start, 0.0f, 0.0f};
    c.tick(1.0f / (float)fps);
    const uint32_t first = c.now;
    uint32_t flown = ticksOf(c.seconds);
    for (;;) {
        const bool drop = c.now == first || (ours && shortFrame(c.seconds) && pieceStillFree(c.now, first, ticksOf(c.seconds), 1.0f));
        if (!drop) return flown;
        c.tick(1.0f / (float)fps);
        flown = c.now - first + ticksOf(1.0f / (float)fps);
    }
}

/* blows: the ring as 0x2A9B78 fills it */
struct Ring {
    uint32_t at[kMoments], newest, count;
    void add(uint32_t now, bool ours, float real)
    {
        if (ours && shortFrame(real) && momentCanGo(count, at[newest], at[(newest + kMoments - 1) % kMoments])) { newest = (newest + kMoments - 1) % kMoments; count--; }
        count = count + 1 <= 16 ? count + 1 : 16;
        newest = newest + 1 <= 15 ? newest + 1 : 0;
        at[newest] = now;
    }
    uint32_t oldest() const { return at[(newest + kMoments - (count - 1)) % kMoments]; }
};

/* ms of the 100 before the strike that are gone when the blow is looked at, the worst of many moments to strike; *gap: the widest hole */
static float lost(int fps, bool ours, uint32_t* gap)
{
    float worst = 0.0f;
    *gap = 0;
    for (int strike = 40; strike < 80; strike++) {
        Clock c = {5000, 0.0f, 0.0f};
        Ring r;
        memset(&r, 0, sizeof r);
        uint32_t from = 0, to = 0xFFFFFFFFu;
        for (int i = 0; c.now < to; i++) {
            c.tick(1.0f / (float)fps);
            if (i == strike * fps / 30) { from = c.now - 144; to = c.now + 72; }
            r.add(c.now, ours, c.seconds);
        }
        if (r.oldest() > from) worst = fmaxf(worst, (float)(r.oldest() - from) / 1.44f);
        for (uint32_t k = 0; k + 1 < r.count; k++) {
            const uint32_t a = r.at[(r.newest + kMoments - k) % kMoments], b = r.at[(r.newest + kMoments - k - 1) % kMoments];
            if (a - b > *gap) *gap = a - b;
        }
    }
    return worst;
}

/* bursts: ticks' worth of births out of one phase, as 0x21F4B8 makes them; *frames: in how many frames */
static float burst(float seconds, float dt, float pace, bool ours, uint32_t start, int* frames)
{
    Clock c = {start, 0.0f, 0.0f};
    c.tick(dt * pace);
    const uint32_t began = c.now + (ours ? burstLater(seconds, dt, c.seconds, pace) : 0);
    float born = 0.0f;
    for (*frames = 0;; c.tick(dt * pace)) {
        born += c.seconds * 1440.0f;
        ++*frames;
        if ((float)(int32_t)(c.now - began) * 0.0006944445f >= seconds) return born;
    }
}

/* what goes 30 times a second whatever the frames: turns, rolls of the dice, looks at a resting pile; and the clouds' small steps */
static void ps3Paced(void)
{
    static const int kScreens[] = {20, 30, 60, 120, 144, 165, 240, 300, 1000};
    printf("choice, turret, wander: in 10 seconds\n");
    for (int fps : kScreens) {
        Ps3Frames f = {};
        HeldRoll held = {};
        const float dt = 1.0f / (float)fps;
        int turns = 0, rolls = 0, strays = 0, most = 0;
        double last = -10.0;
        for (int i = 0; i < 10 * fps; i++) {
            f.frame(i & 1 ? dt * 1.1f : dt * 0.9f);          /* (frames are not all equally long) */
            const int32_t n = f.due(7);
            turns += n;
            most = n > most ? n : most;
            rolls += f.whole || held.due(1, 2, f.now);
            if (f.whole || !rolledJustNow(f.now, last)) { strays++; last = f.now; }
        }
        const int all = fps < 30 ? 10 * fps : 300;           /* a game with fewer frames than the PS3's does less, as there */
        /* (30 a second with frames of 0.9 and 1.1: some count as shorter ones) */
        CHECK(abs(turns - 7 * all) <= 7 * all / 14 && abs(rolls - all) <= all / 14 && strays <= all * 1.12f && strays >= all * 0.8f && most <= 7,
              "%4d a second: %4d turns of %4d, %3d rolls and %3d strays of %3d", fps, turns, 7 * all, rolls, strays, all);
    }
    {
        Ps3Frames f = {};
        bool same = true;
        for (int i = 0; i < 1000; i++) { f.frame(i % 3 ? 1.0f / 30.0f : 1.0f / 15.0f); same = same && f.due(11) == 11 && f.due(1) == 1 && f.whole; }
        CHECK(same, "frames of 1/30 s and longer: all of it in every one, the game's own");
        f.frame(1.0f / 240.0f);
        CHECK(f.due(0) == 0 && f.due(-1) == -1 && !Ps3Frames::shorter(NAN) && !Ps3Frames::shorter(0.0f), "nothing to do, no number, a clock that stands");
    }
    printf("sleep: a box that rocks 3 times a second and is slow for 4 ms at each turning point: turning points out of 1228 in which it is found resting\n");
    for (int fps : kScreens) {
        if (fps < 30) continue;
        Ps3Frames f = {};
        const float dt = 1.0f / (float)fps;
        int game = 0, here = 0, seenGame = -1, seenHere = -1;
        for (int i = 0; i < 200 * fps; i++) {
            f.frame(dt);
            const double t = i * (1.0 / fps) * 6.1374;       /* (turning points a second: no multiple of any rate) */
            const int turn = (int)t;
            const bool slow = t - turn < 0.004 * 6.1374;
            if (slow && turn != seenGame) { game++; seenGame = turn; }
            if (slow && f.due(1) && turn != seenHere) { here++; seenHere = turn; }
        }
        CHECK(fps == 30 ? here == game : abs(here - 147) <= 45, "%4d a second: the game %4d, here %3d", fps, game, here);   /* 147: 4 ms of 1/30 s */
    }
    printf("wander: the radius, as the game bounds it\n");
    CHECK(strayRadius(10.0f, 5.0f, 1.0f, 2.0f, 12.0f) == 12.0f && strayRadius(1.0f, 0.5f, 1.0f, 2.0f, 12.0f) == 2.0f && strayRadius(4.0f, 5.0f, 1.0f, 2.0f, 12.0f) == 9.0f, "most, least, between");
    printf("clouds: an hour near 1, at a speed of 1\n");
    for (int fps : kScreens) {
        float game = 0.9f, here = 0.9f;
        Drift d = {(double)here, here};
        const double step = 1.0 / fps / 86400.0;
        for (int i = 0; i < 600 * fps; i++) { game = fmodf(game + (float)step, 1.0f); here = d.next(here, step); }
        CHECK(fabs(here - 0.9 - 600.0 / 86400.0) < 2e-6, "%4d a second: right %.5f, the game %.5f, here %.5f", fps, 600.0 / 86400.0, (double)game - 0.9, (double)here - 0.9);
    }
    {
        Drift d = {0.5, 0.5f};
        CHECK(d.next(0.25f, 0.125) == 0.375f && d.next(0.375f, 0.75) == 0.125f && d.next(0.0f, 1e9) == 0.0f, "a value of the game's own counts anew, past 1 it begins again, no nonsense");
    }
}

static void played(void)
{
    printf("played: a minute after 20 hours\n");
    static const int kScreens[] = {60, 120, 144, 240, 300, 1000};
    for (int fps : kScreens) {
        const float begun = 72000.0f, dt = 1.0f / (float)fps;
        volatile float game = begun;                         /* (a float's own rounding, not more bits in a register) */
        float here = begun;
        LongSum sum = {begun, begun};
        for (int i = 0; i < 60 * fps; i++) { game = game + dt; here = sum.next(here, dt); }
        CHECK(fabs(here - begun - 60.0) < 0.02, "%4d a second: the game %6.2f s, here %.2f", fps, (double)(game - begun), (double)(here - begun));
    }
    LongSum sum = {100.0, 100.0f};
    CHECK(sum.next(5.0f, 1.0f) == 6.0f && sum.next(6.0f, 0.5f) == 6.5f, "another game loaded: its own time goes on");
}

/* shoot, wait 0.125 s, shoot ...: how long a turn is. A frame of 144 a second does not end where one of 30 does: half a frame off at most */
static void waits(void)
{
    static const int kScreens[] = {30, 60, 120, 144, 240, 300};
    static const float kSeconds[] = {0.125f, 0.1f, 0.05f, 1.0f, 2.35f, 0.0333333f}, kPaces[] = {1.0f, 0.85f};
    printf("waits: the length of a loop that waits, ms\n");
    for (float seconds : kSeconds) for (float pace : kPaces) {
        double ps3 = 0.0;
        for (int fps : kScreens) {
            const float dt = 1.0f / (float)fps;
            double carry = 0.0;
            int32_t clock = 0, due = 0;
            int turns = 0, frames = 0;
            while (turns < 200) {
                const double t = (double)dt * (double)pace * 1440.0 + carry;          /* the game's clock: whole ticks, the rest carried */
                const int32_t whole = (int32_t)(t + 0.5);
                carry = t - whole;
                clock += whole;
                frames++;
                if (clock >= due) { due = clock + ps3Wait((int32_t)(seconds * 1440.0f + 0.5f), dt, pace); turns++; }
            }
            const double ms = 1000.0 * frames / fps / 200.0;
            if (fps == 30) ps3 = ms;
            CHECK(fabs(ms - ps3) < 0.51 * 1000.0 / fps, "wait %.3f s, pace %.2f, %3d a second: %7.1f, at 30 %7.1f", (double)seconds, (double)pace, fps, ms, ps3);
        }
    }
    CHECK(ps3Wait(1, 1.0f / 240, 1.0f) == 1 && ps3Wait(47, 1.0f / 240, 1.0f) == 47 && ps3Wait(180, 1.0f / 30, 1.0f) == 180 && ps3Wait(-5, 1.0f / 240, 1.0f) == -5,
          "a wait shorter than a frame of the PS3, and any wait in such a frame, stays");
}

/* a script's wait on the clock that goes on while the world stands (0x53C30), one after the other as a menu that repeats: ms each */
static double repeats(int fps, float seconds, bool ours)
{
    Clock c = {1000, 0.0f, 0.0f};
    const float real = 1.0f / (float)fps;
    const int32_t ticks = (int32_t)(seconds * 1440.0f + 0.5f);
    uint32_t due = c.now;
    int turns = 0, frames = 0;
    while (turns < 200) {
        c.tick(real);
        frames++;
        if ((int32_t)(c.now - due) >= 0) { due = c.now + (uint32_t)(ours ? ps3Wait(ticks, real, 1.0f) : ticks); turns++; }
    }
    return 1000.0 * frames / fps / 200.0;
}

static void realWaits(void)
{
    static const float kSeconds[] = {0.05f, 0.1f, 0.125f, 0.15f, 0.25f, 0.4f};
    printf("realwaits: ms from one turn to the next\n");
    for (float seconds : kSeconds) {
        const double at30 = repeats(30, seconds, false);
        for (int fps : kUsual) {
            const double game = repeats(fps, seconds, false), here = repeats(fps, seconds, true);
            CHECK(fabs(here - at30) <= 510.0 / fps && (fps != 30 || here == game), "%.3f s, %4d a second: the game %5.1f, here %5.1f", (double)seconds, fps, game, here);
        }
    }
}

/* a script that asks in every frame, held to 30 a second */
static void polls(void)
{
    static const int kScreens[] = {60, 120, 144, 240, 300};
    printf("polls: how often a script asks in 10 s\n");
    for (int fps : kScreens) {
        const float dt = 1.0f / (float)fps;
        Ps3Frames f = {};
        double carry = 0.0;
        int32_t clock = 0, due = 0, asked = 0;
        for (int i = 0; i < 10 * fps; i++) {
            const double t = (double)dt * 1440.0 + carry;
            const int32_t whole = (int32_t)(t + 0.5);
            carry = t - whole;
            clock += whole;
            f.frame(dt);
            if (clock >= due) { asked++; due = clock + untilNextPs3Frame(1, f.now, dt, 1.0f); }
        }
        CHECK(asked >= 297 && asked <= 303, "%3d a second: %d, at 30 300", fps, asked);
    }
    CHECK(untilNextPs3Frame(1, 5.0, 1.0f / 30, 1.0f) == 1 && untilNextPs3Frame(60, 5.0, 1.0f / 240, 1.0f) == 60, "not in frames of the PS3's length, not longer waits");
}

/* port/frame_time.cpp: how far a scene is behind its voices after a minute with a frame of 0.1 s every three seconds. The game's clock takes a
 * frame as `most` at most; `ours`: 1/15 s and what is dropped given back, else 1/30 s and gone */
static double behind(int fps, bool ours, double jitter)
{
    fclk f = {};
    double now = 0.0, last = 0.0, world = 0.0, used = 0.0;
    const double most = ours ? 1.0 / 15.0 : 1.0 / 30.0;
    int n = 0;
    while (now < 60.0) {
        now += n % (3 * fps) == 3 * fps / 2 ? 0.1 : 1.0 / fps + (n & 1 ? jitter : -jitter);
        fclk_used(&f, used, ours);
        const double want = fclk_step(&f, now, ours);
        const double d = want >= 0.0 ? want : now - last;
        used = d < most ? d : most;
        if (n) world += used;
        last = now;
        n++;
    }
    return now - world;
}
static void scenes(void)
{
    printf("scenes: s behind the voices after a minute with a frame of 0.1 s every 3 s\n");
    static const int kScreens[] = {30, 40, 60, 120, 240, 300};
    for (int fps : kScreens) {
        const double was = behind(fps, false, 0.0002), is = behind(fps, true, 0.0002);
        CHECK(is < 0.07 && is > -0.02 && was > 1.0, "%4d a second: the game %.3f, here %.3f", fps, was, is);      /* (what the last one left is still being given back) */
    }
}

/* burns: within 7 % of 30 frames (100 a second x 0.8 at 300 frames is the worst, 93.4 against 100.0): several rolls spread more than one.
 * What he loses a second to something that takes `rate` a second in whole numbers, with the upgrade's factor, each number rounded up */
static double hurt(int fps, float rate, float factor, bool ours, int* times)
{
    Ps3Frames f = {};
    HeldHurt h = {};
    const float dt = 1.0f / (float)fps;
    const int frames = fps * 400;
    double lost = 0.0;
    uint32_t seed = 12345;
    *times = 0;
    for (int i = 0; i < frames; i++) {
        f.frame(dt);
        seed = seed * 1664525u + 1013904223u;
        int32_t n = (int32_t)(rate * dt + (float)(seed >> 8) / 16777216.0f);
        if (ours && !f.whole && !h.due(f, &n)) continue;
        lost += ceil((double)((float)n * factor));
        ++*times;
    }
    return lost / 400.0;
}

static const int kPlayed[] = {30, 60, 120, 144, 300};

static void burns(void)
{
    printf("burns: what is taken from him a second\n");
    static const float kPerSecond[] = {50.0f, 100.0f, 200.0f}, kFactors[] = {0.7f, 0.8f, 0.9f, 1.0f};
    for (float rate : kPerSecond)
        for (float factor : kFactors) {
            int t30, t0, t1;
            const double at30 = hurt(30, rate, factor, false, &t30);
            for (int fps : kPlayed) {
                const double game = hurt(fps, rate, factor, false, &t0), here = hurt(fps, rate, factor, true, &t1);
                CHECK(fps == 30 ? game == here : fabs(here - at30) <= 0.07 * at30 && t1 / 400 >= 29 && t1 / 400 <= 31, "%3.0f a second x %.1f, %3d: the game %6.1f, here %6.1f; at 30 %6.1f",
                      (double)rate, (double)factor, fps, game, here, at30);
            }
        }
}

/* storm, ripples: times a second of something done again in the first frame more than so many ticks after the last time */
static double again(int fps, int32_t ticks, bool ours)
{
    Clock c = {5000, 0.0f, 0.0f};
    uint32_t last = 0;
    int hits = 0;
    const float dt = 1.0f / (float)fps;
    for (int i = 0; i < fps * 200; i++) {
        c.tick(dt);
        if ((int32_t)(last + (uint32_t)ticks) < (int32_t)c.now) { hits++; last = c.now + (ours ? (uint32_t)againLater(ticks, dt, 1.0f) : 0); }
    }
    return hits / 200.0;
}

static void storm(void)
{
    static const int32_t kAgain[] = {288, 144};
    for (int32_t ticks : kAgain) {
        printf(ticks == 288 ? "storm: hits a second\n" : "ripples: how many a second\n");
        const double at30 = again(30, ticks, false);
        for (int fps : kPlayed) {
            const double game = again(fps, ticks, false), here = again(fps, ticks, true);
            CHECK(fps == 30 ? game == here : fabs(here - at30) < 0.025 * at30, "%3d: the game %.3f, here %.3f", fps, game, here);
        }
    }
}

/* steady hurt lights the screen up and shakes the camera again when that was more than 0.075 s ago (0x127CB0): times a second. `ours`: with
 * `burns`, which hands the hurt on once in 1/30 s */
static double lights(int fps, bool ours)
{
    Clock c = {5000, 0.0f, 0.0f};
    Ps3Frames f = {0.0, 0.0, false};
    HeldHurt h = {0, 0};
    uint32_t last = 0;
    int n = 0;
    const float dt = 1.0f / (float)fps;
    for (int i = 0; i < fps * 100; i++) {
        int32_t amount = 1;
        c.tick(dt);
        f.frame(dt);
        if (ours && !f.whole && !h.due(f, &amount)) continue;
        if ((int32_t)(c.now - last) > 108) { n++; last = c.now; }
    }
    return n / 100.0;
}

static void hurtLights(void)
{
    printf("burns: how often a second the screen lights up\n");
    const double at30 = lights(30, false);
    for (int fps : kPlayed) {
        const double game = lights(fps, false), here = lights(fps, true);
        CHECK(fps == 30 ? game == here : fabs(here - at30) < 0.03 * at30, "%3d: the game %.2f, here %.2f", fps, game, here);
    }
}

/* a weight that rests on a thing that can break, as 0x200F70 sums it up: what the sum comes to */
static double restingSum(int fps, float pace, bool ours)
{
    Clock c = {1000, 0.0f, 0.0f};
    const float real = 1.0f / (float)fps;
    float sum = 0.0f, most = 0.0f;
    uint32_t last = c.now;
    for (int i = 0; i < 4 * fps; i++) {
        c.tick(real * pace);
        const float add = c.seconds * (ours ? loadShare(real, c.seconds, pace) : 1.0f);
        sum = sum * expf((float)(c.now - last) * -0.01388889f) + add;
        last = c.now;
        if (i > 3 * fps && sum > most) most = sum;
    }
    return (double)most * 1440.0;
}

static void loads(void)
{
    printf("loads: what a steady weight comes to\n");
    const double at30 = restingSum(30, 1.0f, false), slow = restingSum(30, 0.4f, false);
    for (int fps : kUsual) {
        const double game = restingSum(fps, 1.0f, false), here = restingSum(fps, 1.0f, true), s = restingSum(fps, 0.4f, true);
        CHECK(fabs(here / at30 - 1.0) < 0.012 && fabs(s / slow - 1.0) < 0.025 && (fps != 30 || here == game), "%4d a second: the game %5.1f, here %5.1f; slow motion %5.1f, at 30 %5.1f", fps, game, here, s, slow);
    }
    CHECK(loadShare(1.0f / 15.0f, 1.0f / 15.0f, 1.0f) == 1.0f && loadShare(NAN, NAN, NAN) == 1.0f && loadShare(1.0f / 240.0f, 0.0f, 1.0f) == 1.0f, "long frames, no number, a world that stands: the game's own");
}

/* the stick's mean as 0x7CAE0 keeps it. ms until it has followed half and all of a stick that is pushed at once */
static void follow(int fps, int count, bool ours, double* half, double* all, float* rests)
{
    float ring[16] = {0}, sum = 0.0f, mean = 0.0f;
    uint32_t at = 0;
    Ps3Frames f = {0.0, 0.0, false};
    FrameMean m = {0.0f, 0.0f};
    const float real = 1.0f / (float)fps;
    *half = *all = -1.0;
    for (int i = -fps; i < fps; i++) {
        const float v = i >= 0 ? 1.0f : 0.25f;
        f.frame(real);
        if (!ours || f.whole) { sum += v - ring[at]; ring[at] = v; at = (at + 1) % (uint32_t)count; mean = sum / (float)count; }
        else {
            const float old = ring[at];
            float whole = old;
            const bool over = m.next(v, (float)(f.now - f.before), &whole);
            ring[at] = whole; sum += whole - old;
            if (over) at = (at + 1) % (uint32_t)count;
            mean = m.mean(sum, ring[at], (uint32_t)count);
        }
        if (i == -1) *rests = mean;
        if (i >= 0 && *half < 0.0 && mean >= 0.62499f) *half = (i + 1) * 1000.0 / fps;
        if (i >= 0 && *all < 0.0 && mean >= 0.9999f) *all = (i + 1) * 1000.0 / fps;
    }
}

static void smooth(void)
{
    printf("smooth: ms until the mean has followed half and all of a push of the stick\n");
    for (int count : kCounts) {
        double h30, a30;
        float r;
        follow(30, count, false, &h30, &a30, &r);
        for (int fps : kUsual) {
            double h0, a0, h1, a1;
            follow(fps, count, false, &h0, &a0, &r);
            follow(fps, count, true, &h1, &a1, &r);
            CHECK(fabs(a1 - a30) <= 1001.0 / fps && fabs(h1 - h30) <= 17.0 + 1000.0 / fps && fabsf(r - 0.25f) < 1e-4f && (fps != 30 || (h0 == h1 && a0 == a1)),
                  "%d frames, %4d a second: the game %5.1f, %5.1f; here %5.1f, %5.1f", count, fps, h0, a0, h1, a1);
        }
    }
}

/* the camera shaken as 0x14F500 does it: places a second, how far the camera is from the middle (root of the mean square, 1 = the places' own)
 * and how far it goes in 1/30 s */
static float places(int fps, float pace, bool ours, float* far, float* way)
{
    Clock c = {1000, 0.0f, 0.0f};
    const float real = 1.0f / (float)fps;
    const uint32_t began = c.now;
    uint32_t last = began;
    int n = 0, seen = 0;
    double sum = 0.0, ways = 0.0, before = 0.0, from = 0.0, to = 0.0;
    srand(7);
    for (int i = 0; i < 100 * fps; i++) {
        const uint32_t was = last;
        bool due = false;
        int32_t ago = 0;
        const bool here = ours && Ps3Frames::shorter(real);
        if (here) last = c.now - (uint32_t)shakeSince((int32_t)(c.now - was), was == began, real, pace, &due, &ago);
        float e = (float)(int32_t)(c.now - last) * 0.0006944445f;
        const bool now = e >= 0.02f;
        if (now) { from = to; to = (rand() / (double)RAND_MAX - 0.5) * 3.4641; last = c.now; n++; e = fmodf(e, 0.02f); }
        if (here) { if (now != due) return -1.0f; last = due ? c.now - (uint32_t)ago : was; }
        const double t = e / 0.02, at = from + (to - from) * t * t * (3.0 - 2.0 * t);
        sum += at * at;
        if (i % (fps / 30) == 0) { ways += fabs(at - before); before = at; seen++; }
        c.tick(real * pace);
    }
    *far = (float)sqrt(sum / (100.0 * fps));
    *way = (float)(ways / seen);
    return (float)n / 100.0f;
}

static void shake(void)
{
    printf("shake: places a second, how far from the middle, the way in 1/30 s\n");
    float f30, w30, slowFar, slowWay;
    const float at30 = places(30, 1.0f, false, &f30, &w30), slow = places(30, 0.4f, false, &slowFar, &slowWay);
    for (int fps : kWhole) {
        float f0, w0, f1, w1, x, y;
        const float game = places(fps, 1.0f, false, &f0, &w0), here = places(fps, 1.0f, true, &f1, &w1), s = places(fps, 0.4f, true, &x, &y);
        CHECK(fabsf(here - at30) < 0.1f && fabsf(s / slow - 1.0f) < 0.02f && fabsf(f1 / f30 - 1.0f) < 0.12f && fabsf(w1 / w30 - 1.0f) < 0.06f && (fps != 30 || (game == here && f0 == f1)),
              "%4d a second: the game %4.1f, %.2f, %.2f; here %4.1f, %.2f, %.2f; slow motion %4.1f, at 30 %4.1f", fps, (double)game, (double)f0, (double)w0, (double)here, (double)f1, (double)w1, (double)s, (double)slow);
    }
}

/* the motor when nothing asks for it any more, as 0x24CF58 weakens it: ms until it stands */
static double fading(int fps, bool ours)
{
    Ps3Frames f = {0.0, 0.0, false};
    int strength = 255, frames = 0;
    while (strength > 0) { f.frame(1.0f / (float)fps); frames++; if (!ours || f.due(1)) strength = strength > 19 ? strength - 20 : 0; }
    return frames * 1000.0 / fps;
}

static void rumble(void)
{
    printf("rumble: ms from full strength to nothing\n");
    const double at30 = fading(30, false);
    for (int fps : kUsual) {
        const double game = fading(fps, false), here = fading(fps, true);
        CHECK(fabs(here - at30) <= 1001.0 / fps && (fps != 30 || here == game), "%4d a second: the game %5.1f, here %5.1f", fps, game, here);
    }
}

/* the world map: the way of a frame follows the stick (4 ways a second at most, slower over the last 0.1 s), and the script adds it to the place.
 * The stick is held for a second and let go; a border at `border` stops it as the script does. -> the place; *run how far it runs on */
static float scrolled(int fps, bool ours, float border, float* run)
{
    MapWay m = {};
    Clock c = {0, 0.0f, 0.0f};
    float place = 0.0f, way = 0.0f, released = 0.0f;
    for (int i = 0; i < 2 * fps; i++) {
        const uint32_t was = c.now;
        c.tick(1.0f / (float)fps);
        const float target = i < fps ? 1.0f : 0.0f, seconds = (float)(c.now - was) / 1440.0f;
        float v[3] = {way, 0.0f, 0.0f};
        if (ours) m.before(v);
        for (uint32_t k = was; k != c.now; k++) {
            const float left = target - v[0], far = fabsf(left), speed = (far > 0.4f ? 4.0f : far > 0.04f ? far * 10.0f : 0.4f) / 1440.0f;
            v[0] = far <= speed ? target : v[0] + (left > 0.0f ? speed : -speed);
        }
        if (ours) m.after(v, seconds);
        way = v[0];
        place += way;
        if (place > border) { place = border; way = fminf(way, 0.0f); }
        if (i == fps - 1) released = place;
    }
    *run = place - released;
    return released;
}

static void map(void)
{
    printf("map: ways of 1/30 s scrolled in a second of the stick, and after it is let go\n");
    float r30, r;
    const float at30 = scrolled(30, false, 1e9f, &r30);
    for (int fps : kUsual) {
        float r0, r1;
        const float game = scrolled(fps, false, 1e9f, &r0), here = scrolled(fps, true, 1e9f, &r1);
        CHECK(fabsf(here - at30) < 0.6f && fabsf(r1 - r30) < 0.6f && (fps != 30 || (game == here && r0 == r1)),
              "%4d a second: the game %5.1f and %4.1f, here %5.2f and %4.2f", fps, (double)game, (double)r0, (double)here, (double)r1);
    }
    CHECK(scrolled(300, true, 5.0f, &r) == 5.0f && r == 0.0f, "300 a second: the map's border holds");
    CHECK(MapWay::share(0.0f) == 0.0f && MapWay::share(NAN) == 1.0f && MapWay::share(1.0f / 30.0f) == 1.0f && MapWay::share(0.1f) == 1.0f, "a clock that stands: nothing; no number and long frames: the game's own");
}

/* a script that takes 1 of his health in every frame for a time */
static int hurtBy1(int fps, float seconds, bool ours)
{
    Ps3Frames f = {0.0, 0.0, false};
    Clock c = {0, 0.0f, 0.0f};
    int lost = 0;
    const uint32_t until = (uint32_t)(seconds * 1440.0f + 0.5f);
    for (;;) {
        f.frame(1.0f / (float)fps);
        c.tick(1.0f / (float)fps);
        if (c.now >= until) return lost;
        if (!ours || f.due(1)) lost++;
    }
}

/* 0x306370: one attempt a frame at a new car while there are fewer than 15; one in five finds a place (about what the logs show), and each car
 * leaves after 20 s on the average. How many are there after a second, and how many on the average of a minute? Chance, so the mean of many */
static void arrivals(void)
{
    static const int kScreens[] = {30, 60, 75, 120, 144, 165, 240, 300};
    printf("arrivals: cars after 1 s, and in a minute on the average\n");
    uint32_t dice = 2463534242u;
    const auto roll = [&dice]() { dice ^= dice << 13; dice ^= dice >> 17; dice ^= dice << 5; return (double)dice / 4294967296.0; };
    double at30[2] = {0, 0};
    for (int fps : kScreens) {
        double first[2], mean[2];
        for (int here = 0; here < 2; here++) {
            const int kTimes = 400;
            double early = 0, sum = 0;
            for (int n = 0; n < kTimes; n++) {
                Ps3Frames frames = {};
                int cars = 0;
                for (int f = 0; f < 60 * fps; f++) {
                    frames.frame(1.0f / (float)fps);
                    int leave = 0;
                    for (int k = 0; k < cars; k++) leave += roll() < 1.0 / (20.0 * fps);
                    cars -= leave;
                    if (cars < 15 && (!here || frames.due(1)) && roll() < 0.2) cars++;
                    if (f == fps - 1) early += cars;
                    sum += cars;
                }
            }
            first[here] = early / kTimes;
            mean[here] = sum / kTimes / (60.0 * fps);
        }
        if (fps == 30) { at30[0] = first[0]; at30[1] = mean[0]; }
        CHECK(fabs(first[1] - at30[0]) < 0.6 && fabs(mean[1] - at30[1]) < 0.12, "%3d a second: the game %5.2f and %5.2f, here %5.2f and %5.2f", fps, first[0], mean[0], first[1], mean[1]);
    }
    /* to the frame: any second has 30 attempts, one of 1/30 s and longer always one */
    for (int fps : kScreens) {
        Ps3Frames frames = {};
        int least = 1000, most = 0;
        for (int s = 0; s < 60; s++) {
            int n = 0;
            for (int f = 0; f < fps; f++) { frames.frame(1.0f / (float)fps); n += frames.due(1); }
            least = n < least ? n : least; most = n > most ? n : most;
        }
        CHECK(least >= 29 && most <= 31 && (fps != 30 || (least == 30 && most == 30)), "%3d a second: %d to %d attempts in each second", fps, least, most);
    }
}

static void hurts(void)
{
    printf("hurts: of his 400, in half a second and in two\n");
    const int a30 = hurtBy1(30, 0.5f, false), b30 = hurtBy1(30, 2.0f, false);
    for (int fps : kUsual) {
        const int a = hurtBy1(fps, 0.5f, true), b = hurtBy1(fps, 2.0f, true);
        CHECK(abs(a - a30) <= 1 && abs(b - b30) <= 1 && (fps != 30 || (a == a30 && b == b30)), "%4d a second: the game %3d and %3d, here %2d and %2d", fps, hurtBy1(fps, 0.5f, false), hurtBy1(fps, 2.0f, false), a, b);
    }
}

/* the ray sphere on its spring after a hit: each frame the script takes from its turning what its angle and its speed ask for, and the game turns
 * it. -> seconds until it is through the middle again; *far the widest angle, *left that of the 3rd second */
static float swaying(int fps, bool ours, float* far, float* left)
{
    const float dt = 1.0f / (float)fps, share = ours ? stepShare(dt) : 1.0f;
    float angle = 0.0f, speed = 0.0f, back = 0.0f;
    *far = *left = 0.0f;
    for (int i = 0; i < 6 * fps; i++) {
        if ((float)i * dt < 0.2499f) speed += 0.075f * share;
        speed += -0.1f * share * angle - 0.375f * share * speed * speed * speed;
        angle += speed * dt;
        *far = fmaxf(*far, fabsf(angle));
        if (i >= 2 * fps && i < 3 * fps) *left = fmaxf(*left, fabsf(angle));
        if (back == 0.0f && angle < 0.0f) back = (float)i * dt;
    }
    return back;
}

static void sways(void)
{
    printf("sways: seconds from a hit until the sphere is back in the middle, the widest angle, the angle in the third second\n");
    float f30, l30;
    const float b30 = swaying(30, false, &f30, &l30);
    for (int fps : kUsual) {
        float f0, l0, f1, l1;
        const float b0 = swaying(fps, false, &f0, &l0), b1 = swaying(fps, true, &f1, &l1);
        CHECK(fabsf(b1 - b30) < 0.1f && fabsf(f1 / f30 - 1.0f) < 0.1f && fabsf(l1 / l30 - 1.0f) < 0.15f && (fps != 30 || (b0 == b1 && f0 == f1)),
              "%4d a second: the game %.2f, %.3f, %.3f; here %.2f, %.3f, %.3f", fps, (double)b0, (double)f0, (double)l0, (double)b1, (double)f1, (double)l1);
    }
}

/* a light that is put in, and taken out after a wait for the next frame: ms that it is there */
static double lit(int fps, float pace, bool ours, int shots)
{
    Clock c = {0, 0.0f, 0.0f};
    int frames = 0;
    for (int s = 0; s < shots; s++) {
        const int32_t wait = ours ? oneFrame(1.0f / (float)fps, pace) : 0;
        const uint32_t due = c.now + (wait ? (uint32_t)wait : 1);
        do { c.tick(pace / (float)fps); frames++; } while (c.now < due);
    }
    return frames * 1000.0 / fps / shots;
}

static void flash(void)
{
    printf("flash: ms that the light at a muzzle is there; in slow motion, a third\n");
    for (int fps : kUsual) {
        const double game = lit(fps, 1.0f, false, 50), here = lit(fps, 1.0f, true, 50), slow = lit(fps, 0.33f, true, 50);
        CHECK(fabs(here - 100.0 / 3.0) < 2.5 && fabs(slow - 100.0 / 3.0) < 4.5 && (fps != 30 || game == here), "%4d a second: the game %4.1f, here %4.1f, %4.1f", fps, game, here, slow);
    }
    CHECK(oneFrame(1.0f / 300.0f, 0.0f) == 0 && oneFrame(NAN, 1.0f) == 0, "a world that stands, no number: the game's own");
}

/* aims: a turret's barrel follows a random place in a circle on a spring (one that does not swing, 10 a second here): how far it strays on
 * the average, in parts of the circle, of 40 turrets for 50 seconds each */
static double strays(int fps, bool here)
{
    uint32_t dice = 88172645u;
    const auto roll = [&dice]() { dice ^= dice << 13; dice ^= dice >> 17; dice ^= dice << 5; return (double)dice / 4294967296.0; };
    const double dt = 1.0 / fps, w = 10.0, e = exp(-w * dt);
    double sum = 0;
    int n = 0;
    for (int t = 0; t < 40; t++) {
        Ps3Frames f = {};
        HeldRoll held = {};
        double at = 0, speed = 0, to = 0;
        for (int i = 0; i < 50 * fps; i++) {
            f.frame((float)dt);
            if (!here || f.whole || held.due(1, 0, f.now)) to = sqrt(roll()) * cos(6.2831853 * roll());
            const double way = at - to, a = speed + w * way;
            at = to + (way + a * dt) * e;
            speed = (speed - w * a * dt) * e;
            if (i > fps) { sum += at * at; n++; }
        }
    }
    return sqrt(sum / n);
}

static void aims(void)
{
    static const int kScreens[] = {30, 60, 120, 144, 240, 300};
    printf("aims: how far a turret's barrel strays from its target, in parts of the circle\n");
    const double at30 = strays(30, false);
    for (int fps : kScreens) {
        const double game = strays(fps, false), here = strays(fps, true);
        CHECK(fabs(here / at30 - 1.0) < 0.05 && (fps != 30 || here == game), "%4d a second: the game %.3f, here %.3f; at 30 %.3f", fps, game, here, at30);
    }
}

/* looks, cover: something found by the dice, one try a frame: how long it takes on the average, and how many tries a second. share: of the
 * tries that find it. The answer that a look has stands for a PS3 frame; a search is not begun again within one */
static double found(int fps, bool here, bool search, double share, double* tries)
{
    uint32_t dice = 88172645u;
    const auto roll = [&dice]() { dice ^= dice << 13; dice ^= dice >> 17; dice ^= dice << 5; return (double)dice / 4294967296.0; };
    const int all = 6000;
    double seconds = 0;
    int64_t asked = 0, frames = 0;
    Ps3Frames f = {};
    for (int i = 0; i < 7; i++) f.frame(1.0f / (float)fps);
    HeldAnswer a = {};
    HeldSearch s = {};
    for (int t = 1; t <= all; t++) {                                            /* (somebody else each time) */
        for (int i = 1;; i++) {
            f.frame(1.0f / (float)fps);
            frames++;
            bool is = false;
            if (!here || f.whole) { is = roll() < share; asked++; }
            else if (search) { if (!s.skip((uint32_t)t, false, f.now)) { is = roll() < share; s.failed = !is; asked++; } }
            else if (a.known(1, (uint32_t)t, f.now)) is = a.answer != 0;
            else { is = roll() < share; a.answer = is; asked++; }
            if (is) { seconds += (double)(i - 1) / fps; break; }
        }
    }
    *tries = (double)asked / ((double)frames / fps);
    return seconds / all;
}

static void looks(void)
{
    static const int kScreens[] = {30, 60, 75, 120, 144, 165, 240, 300};
    static const double kShare[] = {0.05, 0.2, 0.5};
    printf("looks, cover: ms until something hard to find is found, and tries a second\n");
    for (double share : kShare) {
        double n30;
        const double at30 = found(30, false, false, share, &n30);
        for (int fps : kScreens) {
            double n0, n1, n2;
            const double game = found(fps, false, false, share, &n0), look = found(fps, true, false, share, &n1), search = found(fps, true, true, share, &n2);
            /* (a try falls on a frame, so it can be half a frame late on the average, 2.5 frames of 1/75 s to a PS3 frame; 2 % for the dice. The
             * last try costs a frame and not a PS3 frame: where few are needed that shows in their number, not in the time) */
            const double late = 0.5 / fps + 0.02 * at30;
            CHECK(fps == 30 ? look == game && search == game : fabs(look - at30) < late && fabs(search - at30) < late && n1 < 62.0 && (share > 0.1 || n1 < 32.5),
                  "one in %2.0f, %3d a second: the game %5.0f, here %5.0f and %5.0f; at 30 %5.0f; tries %3.0f, here %2.0f and %2.0f", 1.0 / share, fps, game * 1000, look * 1000, search * 1000, at30 * 1000, n0, n1, n2);
        }
    }
    HeldSearch s = {};
    bool fine = !s.skip(5, false, 10.0);
    s.failed = true;
    fine = fine && s.skip(5, false, 10.1) && !s.skip(5, true, 10.2) && !s.skip(6, false, 10.3);
    s.failed = false;
    CHECK(fine && !s.skip(6, false, 10.4), "a place that is held, another one, a place just lost: looked for at once");
    HeldAnswer a = {};
    CHECK(!a.known(1, 2, 0.1) && a.known(1, 2, 0.5) && !a.known(1, 3, 0.6) && !a.known(1, 2, 0.7) && !a.known(1, 2, 0.2), "the first question, another one, a clock that went back: asked");
}

/* tilt: the game's filter in whole numbers (0x446C28) and ours: what is left of a hand's movement, `hertz` times a second and 200 wide */
struct GameTilt {
    int32_t w1, w2;
    int32_t next(int32_t in)
    {
        const int32_t w = (int32_t)(((uint32_t)(in - 512) << 18) + (uint32_t)(w2 * -2811) + 0x2000) >> 14;
        const int32_t out = ((w1 * 9597 + w2 * 4798 + w * 4798 + 0x2000) >> 18) + 512;
        w2 = w1; w1 = w;
        return out < 0 ? 0 : out > 1023 ? 1023 : out;
    }
};

static double tiltLeft(int fps, bool here, double hertz)
{
    GameTilt g = {};
    Tilt t;
    t.rest(512.0f);
    double least = 1e9, most = -1e9;
    for (int i = 0; i < 6 * fps; i++) {
        const int32_t in = 512 + (int32_t)lround(200.0 * sin(6.283185307 * hertz * i / fps + 0.3));
        const double out = here && Ps3Frames::shorter(1.0f / (float)fps) ? (double)t.next((float)in, 1.0f / (float)fps) : (double)g.next(in);
        if (i > 2 * fps) { least = out < least ? out : least; most = out > most ? out : most; }
    }
    return (most - least) / 400.0;
}

static void tilt(void)
{
    static const int kScreens[] = {30, 60, 120, 144, 240, 300};
    static const double kHertz[] = {1.0, 3.0, 7.3, 13.0};
    printf("tilt: how much of a hand's movement goes through, 1, 3, 7.3 and 13 times a second\n");
    for (int fps : kScreens) {
        double game[4], here[4];
        bool fine = true;
        for (int i = 0; i < 4; i++) {
            game[i] = tiltLeft(fps, false, kHertz[i]);
            here[i] = tiltLeft(fps, true, kHertz[i]);
            const double r = kHertz[i] / 7.5, right = 1.0 / sqrt(1.0 + r * r * r * r);                  /* the filter for a hand, not for samples */
            fine = fine && (fps == 30 ? here[i] == game[i] : fabs(here[i] - right) < (fps == 60 ? 0.10 : 0.03));
        }
        CHECK(fine, "%4d a second: the game %.2f %.2f %.2f %.2f, here %.2f %.2f %.2f %.2f", fps, game[0], game[1], game[2], game[3], here[0], here[1], here[2], here[3]);
    }
    /* made for 1/30 s it is the game's own */
    GameTilt g = {};
    Tilt t;
    t.rest(512.0f);
    double worst = 0;
    uint32_t dice = 2463534242u;
    for (int i = 0; i < 3000; i++) {
        dice ^= dice << 13; dice ^= dice >> 17; dice ^= dice << 5;
        const int32_t in = 212 + (int32_t)(dice % 600);
        const double d = fabs((double)t.next((float)in, 1.0f / 30.0f) - g.next(in));
        worst = d > worst ? d : worst;
    }
    CHECK(worst < 1.5, "with 1/30 s ours is the game's own: never more than %.2f of 1023 apart", worst);
    /* from the game's filter to ours and back, the pad held still */
    GameTilt still = {};
    for (int i = 0; i < 60; i++) still.next(700);
    t.rest(tiltShown(still.w1));
    float out = 0;
    for (int i = 0; i < 100; i++) out = t.next(700.0f, 1.0f / 240.0f);
    still.w1 = still.w2 = tiltHeld(out);
    const int32_t back = still.next(700);
    CHECK(fabsf(tiltShown(still.w2) - 700.0f) < 1.0f && fabsf(out - 700.0f) < 1.0f && abs(back - 700) <= 1, "frames of both kinds: 700 stays 700 (%.2f, %d)", (double)out, back);
}

/* rests: what is driven, and piles of things. The bound of 0x351360 is a speed, 0.025 cm/s */
struct Mover {
    float place, speed, was;
    int state, stood;
    uint32_t since;
    /* a step that brought it to `at`; -> does it go on? */
    void step(float at, float dt, bool ours, const Ps3Frames& f)
    {
        const float v = (at - was) / dt;
        was = at;
        const bool stands = v * v < 0.000625f;
        stood += stands;
        if (!ours) state = !stands;
        else if (!stands) since = 0;
        else if (stoodForAFrame(&since, f)) state = 0;
    }
};
/* the point of a place on a track of pieces 2304 cm long, one piece to a knot, the 344th at 178766.72 cm (so long and so far on are those of the
 * elevated line): the place becomes a number of a knot first, as in 0x371D20 */
static float onTrack(float place)
{
    const float piece = 2304.0f, first = 178766.72f, k = (float)(int)((place - first) / piece), part = (place - (first + k * piece)) / piece;
    const float knot = 344.0f + k, number = (1.0f - part) * knot + part * (knot + 1.0f);
    return -34279.6f + (k + (number - knot)) * piece;
}
static void rests()
{
    static const int kAll[] = {30, 60, 90, 120, 144, 165, 240, 300};
    printf("rests: a train from rest, 500 cm/s squared to 1788.16 cm/s: after ten seconds\n");
    float way30 = 0;
    for (int fps : kAll) {
        Mover m[2];
        float way[2];
        for (int ours = 0; ours < 2; ours++) {
            const float dt = 1.0f / (float)fps, from = 178863.75f;
            Ps3Frames f = {};
            m[ours] = Mover{from, 0, onTrack(from), 1, 0, 0xDEADBEEFu};       /* (whatever stood in that word before) */
            for (int i = 0; i < 10 * fps && m[ours].state; i++) {
                f.frame(dt);
                const float next = fminf(m[ours].speed + 500.0f * dt, 1788.16f);
                m[ours].place += (m[ours].speed + next) * dt * 0.5f;
                m[ours].speed = next;
                m[ours].step(onTrack(m[ours].place), dt, ours, f);
            }
            way[ours] = m[ours].place - from;
        }
        if (fps == 30) way30 = way[0];
        CHECK(m[1].state == 1 && m[1].speed == 1788.16f && fabsf(way[1] - way30) < 0.01f * way30 && (fps != 30 || memcmp(way, way + 1, 4) == 0) && (fps < 120 || !m[0].state),
              "%3d a second: the game %7.2f cm/s, %8.2f cm; here %7.2f, %8.2f (%d steps not seen)", fps, (double)m[0].speed, (double)way[0], (double)m[1].speed, (double)way[1], m[1].stood);
    }
    printf("rests: a lift that starts softly, 1 m in 10 s; what stands still; a stop on the way\n");
    for (int fps : kAll) {
        const float dt = 1.0f / (float)fps;
        int state[2];
        for (int ours = 0; ours < 2; ours++) {
            Ps3Frames f = {};
            Mover m = {0, 0, 0, 1, 0, 0};
            for (int i = 1; i <= 5 * fps && m.state; i++) {
                f.frame(dt);
                const float t = (float)i * dt / 10.0f;
                m.step(100.0f * t * t * (3.0f - 2.0f * t), dt, ours, f);
            }
            state[ours] = m.state;
        }
        Ps3Frames f = {};
        f.now = 16777216.0 * 256.0 - 3.0;                       /* (where the count of 32 bits begins anew) */
        Mover still = {0, 0, 7.0f, 1, 0, 0};
        int steps = 0;
        while (still.state && steps < 1000) { f.frame(dt); still.step(7.0f, dt, true, f); steps++; }
        const float seconds = (float)steps * dt;
        still = Mover{0, 0, 7.0f, 1, 0, 0};
        int shortest = 1000;
        for (int half = 0; half < 5; half++) {                  /* half a PS3 frame of standing, then a move: never at rest */
            for (int i = 0; i < fps / 60; i++) { f.frame(dt); if (fps > 60) still.step(still.was, dt, true, f); }
            f.frame(dt);
            still.step(still.was + 1.0f, dt, true, f);
            if (!still.state) shortest = half;
        }
        CHECK(state[1] == 1 && seconds > 0.0329f && seconds < 0.0334f + dt && shortest == 1000, "%3d a second: the lift goes on %d (the game: %d); at rest after %.4f s of standing", fps, state[1], state[0], (double)seconds);
    }
    printf("rests: a thing on a gentle slope, just woken: put to rest below 1.58 cm/s\n");
    static AwakeBodies awake;
    for (int fps : kAll) {
        const float dt = 1.0f / (float)fps, down = 981.0f * 0.0872f;             /* 5 degrees */
        float speed[2];
        int rested = 0;
        for (int ours = 0; ours < 2; ours++) {
            memset(&awake, 0, sizeof awake);
            Ps3Frames f = {};
            f.now = 0.97;                                       /* (woken just before the pile is asked for the next time) */
            float v = 0;
            bool rest = false;
            for (int i = 0; i < fps && !rest; i++) {
                f.frame(dt);
                v += down * dt;
                bool may = f.due(1) != 0;
                if (ours && !f.whole && !awake.longEnough(0x4AE20000u, f)) may = false;
                rest = may && v * v <= 2.5f;
            }
            speed[ours] = rest ? 0.0f : v;
            /* and what lies still rests */
            memset(&awake, 0, sizeof awake);
            for (int i = 0; i < fps && ours; i++) { f.frame(dt); const bool may = f.due(1) != 0; if (f.whole || (awake.longEnough(0x4AE20000u, f) && may)) { rested = i + 1; break; } }
        }
        CHECK(speed[1] > 80.0f && rested && (float)rested * dt < 0.0668f + dt && (fps != 30 || speed[0] == speed[1]), "%3d a second: after a second the game %5.1f cm/s, here %5.1f; what lies rests after %.3f s", fps, (double)speed[0], (double)speed[1], (double)((float)rested * dt));
    }
    {
        memset(&awake, 0, sizeof awake);
        Ps3Frames f = {};
        int early = 0, late = 0;
        for (int i = 0; i < 20; i++) {                          /* a thousand at once, at 300: each counted on its own */
            f.frame(1.0f / 300.0f);
            for (uint32_t k = 0; k < 1000; k++) if (awake.longEnough(0x40001000u + k * 0x140u, f)) (i < 8 ? early : late)++;
        }
        CHECK(!early && late >= 10000, "a thousand bodies: %d too early, %d answers after that", early, late);
        awake.rests(0x40001000u);
        f.frame(1.0f / 300.0f);
        CHECK(!awake.longEnough(0x40001000u, f), "one that rested and is woken counts anew");
    }
}

static void levels()
{
    printf("levels: music that comes in by 0.1 a second: how loud the sound driver has it after 5 s\n");
    for (int fps : kWhole) {
        float game = 0.0f, here = 0.0f, was = 0.0f;
        for (int i = 1; i <= 5 * fps; i++) {
            const float v = 0.1f * (float)i / (float)fps, moved = fabsf(v - was);
            if (!(moved < kLeastLevel)) game = v;
            if (!(moved < leastLevel(1.0f / (float)fps))) here = v;
            was = v;
        }
        CHECK(fabsf(here - 0.5f) < 0.001f && (fps > 60) == (game == 0.0f), "%4d a second: the game %.3f, here %.3f", fps, (double)game, (double)here);
    }
    CHECK(leastLevel(1.0f / 30.0f) == kLeastLevel && leastLevel(1.0f / 15.0f) == kLeastLevel && leastLevel(0.0f) == kLeastLevel && leastLevel(NAN) == kLeastLevel &&
          leastLevel(1.0f / 1000.0f) > 0.0f, "30 a second and fewer, a clock that stands, no number: the game's own; never 0");
}

int main(void)
{
    printf("pieces: ticks of flight before the first hit\n");
    for (int fps : kRates) {
        uint32_t least = 1000, most = 0;
        for (uint32_t s = 0; s < 50; s++) { const uint32_t f = flight(fps, true, 1000 + s); least = f < least ? f : least; most = f > most ? f : most; }
        const uint32_t game = flight(fps, false, 1000);
        CHECK(fps <= 60 ? least == game && most == game : least >= 44 && most <= 60, "%4d a second: the game %3u, here %u to %u", fps, game, least, most);
    }
    CHECK(!pieceStillFree(100, 200, 12, 1.0f) && !pieceStillFree(5, (uint32_t)-14400, 48, 1.0f), "a clock that went back, a piece that never turned: the game's own");
    CHECK(!shortFrame(22.0f / 1440.0f) && !pieceStillFree(1022, 1000, 22, 1.0f), "60 a second, a frame that came early: the game's own");
    CHECK(pieceStillFree(1003, 1000, 3, 0.25f) && !pieceStillFree(1009, 1000, 3, 0.25f), "slow motion, a quarter: free for 12 ticks, as two frames at 60");

    printf("blows: ms lost of the 100 before the strike, widest hole between two moments\n");
    for (int fps : kRates) {
        uint32_t g0, g1;
        const float was = lost(fps, false, &g0), is = lost(fps, true, &g1);
        CHECK(is == 0.0f && g1 <= 48 && (fps > 60 || (was == is && g0 == g1)), "%4d a second: the game %5.1f ms, %2u ticks; here %3.1f ms, %2u ticks", fps, (double)was, g0, (double)is, g1);
    }

    printf("look: radians after one second with the stick all the way\n");
    for (int fps : kRates) {
        float game = 0.0f, here = 0.0f;
        const float dt = 1.0f / (float)fps;
        for (int i = 0; i < fps; i++) { game += 1.0f * -0.1f; here += 1.0f * lookShare(dt) * -0.1f; }
        CHECK(fabsf(here + 3.0f) < 0.001f && (fps != 30 || memcmp(&game, &here, 4) == 0), "%4d a second: the game %8.3f, here %.4f", fps, (double)game, (double)here);
    }
    printf("bursts: ticks' worth of births in a phase of an effect\n");
    static const float kSeconds[] = {0.0f, 0.02f, 0.05f, 0.1f, 0.5f};
    static const int kScreens[] = {30, 60, 75, 120, 144, 165, 240, 1000};
    for (float seconds : kSeconds) {
        int f30;
        const float at30 = burst(seconds, 1.0f / 30.0f, 1.0f, false, 1000, &f30);
        for (int fps : kScreens) {
            int f0, f1;
            const float dt = 1.0f / (float)fps, game = burst(seconds, dt, 1.0f, false, 1000, &f0), here = burst(seconds, dt, 1.0f, true, 1000, &f1);
            CHECK(fps <= 30 ? game == here : fabsf(here - at30) <= (fps < 1000 ? 720.0f : 1080.0f) * dt + 1.0f && fabsf(here - at30) <= fabsf(game - at30) + 0.01f,
                  "%4.2f s, %4d a second: the game %6.1f in %3d frames, here %6.1f in %3d; at 30 %5.1f", (double)seconds, fps, (double)game, f0, (double)here, f1, (double)at30);
        }
    }
    {
        int f0, f1;
        const float slow = burst(0.0f, 1.0f / 30.0f, 0.25f, false, 1000, &f0), here = burst(0.0f, 1.0f / 240.0f, 0.25f, true, 1000, &f1);
        CHECK(fabsf(here - slow) < 1.0f && f1 == 8, "slow motion, a quarter: %.1f in %d frames at 240, %.1f in %d at 30", (double)here, f1, (double)slow, f0);
        CHECK(burstLater(-1.0f, 1.0f / 240.0f, 1.0f / 240.0f, 1.0f) == 0 && burstLater(NAN, 1.0f / 240.0f, 1.0f / 240.0f, 1.0f) == 0 && burstLater(0.0f, 1.0f / 240.0f, 0.0f, 0.0f) == 0,
              "a phase without an end, no number, a world that stands: the game's own");
    }
    CHECK(lookShare(1.0f / 15.0f) == 1.0f && lookShare(1.0f / 30.0f) == 1.0f && lookShare(0.0f) == 0.0f && lookShare(NAN) == 1.0f, "long frames and no number: the game's own; a clock that stands: nothing");
    ps3Paced();
    scenes();
    played();
    waits();
    realWaits();
    polls();
    burns();
    storm();
    hurtLights();
    loads();
    smooth();
    shake();
    rumble();
    map();
    hurts();
    arrivals();
    sways();
    flash();
    aims();
    looks();
    tilt();
    rests();
    levels();
    printf(s_fails ? "%d FAILED\n" : "all ok\n", s_fails);
    return s_fails != 0;
}
