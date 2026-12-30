/* The arithmetic of frame_time.cpp's fixes, without the game (natives/main/tests/test_frame_time.cpp).
 * Ticks are the world clock's, 1440 a second: 48 in a frame of 1/30 s, 24 at 60 frames a second, 12 at 120, 6 at 240. */
#pragma once
#include <stdint.h>

namespace game {
namespace frametime {

/* A frame at 60 a second takes 22 to 26 ticks as it is measured. Only what is shorter than that needs `pieces` and `blows`; the real length
 * counts, not the world's: in slow motion the PS3 had few ticks a frame, too, and what it did then stays */
static inline bool shortFrame(float real) { return real > 0.0f && real < 1.0f / 66.0f; }

/* ---- pieces: may a broken piece still pass through what it broke off from? ----
 * The game: in the frame of its first turn only. What touches it the next time has been hit after two frames of flight: 96 ticks at 30
 * frames a second, 48 at 60. Here never after fewer than 48, but two measured frames at 60 can be 44: that is the bound. `frame`: this
 * frame's ticks, `pace`: the world's (less than 1 in slow motion, two frames at 60 are fewer ticks then) */
const uint32_t kTwoShortFrames = 44;

static inline uint32_t ticksOf(float seconds) { return seconds > 0.0f && seconds < 1.0f ? (uint32_t)(seconds * 1440.0f + 0.5f) : 0; }

static inline bool pieceStillFree(uint32_t now, uint32_t first, uint32_t frame, float pace)
{
    const uint32_t bound = pace > 0.0f && pace < 1.0f ? (uint32_t)((float)kTwoShortFrames * pace) : kTwoShortFrames;
    const uint32_t passed = now - first;                    /* (first after now, a clock that went back: a huge number, no) */
    return passed < bound && passed + frame < bound;
}

/* ---- blows: is the ring's newest moment so close to the one before that the next one can take its place? ----
 * The ring holds 16 moments, one a frame. A blow looks at 0.1 s before it struck and 0.05 s after: 216 ticks. 15 distances of 16 ticks
 * hold that; frames of 16 ticks and more (90 a second and fewer) are all kept */
const uint32_t kMoments = 16, kLeastDistance = 16;

static inline bool momentCanGo(uint32_t count, uint32_t newest, uint32_t before) { return count >= 2 && newest - before < kLeastDistance; }

/* ---- look: how much of the game's 0.1 radians a frame belongs into this one ----
 * All of it in a frame of 1/30 s or longer. `seconds`: the camera clock's, 0 while it stands still */
static inline float lookShare(float seconds)
{
    if (!(seconds < 0.0333f)) return 1.0f;                  /* (also a NaN: the game's own) */
    return seconds > 0.0f ? seconds * 30.0f : 0.0f;
}

/* ---- levels: how far a sound's volume has to be from the frame before for the sound driver to be told ----
 * The game's 0.001 in a frame of 1/30 s and longer, that much less in a shorter one: a fade is told or not told by how fast it goes, not by how
 * long a frame is. `seconds`: the frame's real length (in slow motion the PS3's frames had fewer of the world's seconds, too). Never 0: a volume
 * that stays must not be told */
const float kLeastLevel = 0.001f;

static inline float leastLevel(float seconds) { return seconds > 0.0f && seconds < 0.0333f ? kLeastLevel * (seconds * 30.0f) : kLeastLevel; }

/* ---- bursts: how many ticks later an effect's phase of births has to have begun ----
 * The game lets births come at a rate for `seconds`: in the frame in which the phase begins, and in each one after it up to the first
 * that finds the time over. Those are ceil(seconds / frame) + 1 frames, so at least one whole frame's births: 1/30 s of them at 30 frames
 * a second, 1/60 at 60, 1/240 at 240, an eighth. Here the number of frames that comes nearest to the time at 30. The bound lies half a
 * frame before the last of them, as frames are not all equally long. 0: the game's own */
static inline uint32_t burstLater(float seconds, float real, float frame, float pace)
{
    if (!(real > 1e-5f && real < 0.0299f) || !(seconds >= 0.0f && seconds < 1000.0f) || !(frame > 0.0f && pace > 0.0f)) return 0;
    const float at30 = pace / 30.0f, whole = seconds / at30 - 0.01f;
    const float lasts = ((float)(whole > 0.0f ? (int32_t)whole + 1 : 0) + 1.0f) * at30;
    const float frames = (float)(int32_t)(lasts / frame + 0.5f), later = ((frames - 1.5f) * frame - seconds) * 1440.0f;
    return later >= 0.5f ? (uint32_t)(later + 0.5f) : 0;
}

/* ---- what the game does once a FRAME, at the pace of the PS3's 30 ----
 * The PS3's frames as a clock: a frame of 1/30 s and longer is one of them whatever its length, a shorter one is its part. Real time, not the
 * world's: in slow motion the PS3 had 30 frames a second, too */
struct Ps3Frames {
    double before, now;                                     /* as this frame begins, and as it ends */
    bool whole;
    static bool shorter(float real) { return real > 1e-5f && real < 0.0299f; }                      /* (false for a NaN) */
    void frame(float real)
    {
        whole = !shorter(real);
        before = now;
        now += whole ? 1.0 : (double)real * 30.0;
    }
    /* of something done `all` times in a PS3 frame: how many of them fall into this one. Over any time the same number at any rate */
    int32_t due(int32_t all) const
    {
        if (whole || all <= 0) return all;
        return (int32_t)((int64_t)(now * all) - (int64_t)(before * all));
    }
};

/* ---- rests: may something that stands still now be put to rest? ----
 * What moves itself (a train's car, a lift, a door, whatever a script or a job drives) is asked after every step whether it stood still in it, and
 * a yes ends its steps until somebody wakes it. The bound is a speed, 0.025 cm/s, and right at any rate; the step is not: from rest at 500 cm/s
 * squared a train goes 0.28 cm in 1/30 s, 0.017 in 1/120 and 0.003 in 1/300. Its place becomes a number of a knot of the track first (0x371D20),
 * where one step of a float is up to 0.03 cm: the point stays where it was, to the bit, and the train is put to rest with its first step. Here it has to have stood still in every step of one PS3 frame. `since`: 0, or when it began to stand
 * (256 to a frame of the PS3), kept by whoever asks after every step */
static inline uint32_t restTime(double frames) { return (uint32_t)(uint64_t)(frames * 256.0); }
static inline bool stoodForAFrame(uint32_t* since, const Ps3Frames& f)
{
    if (f.whole) return true;                               /* the game's own: one step is enough */
    const uint32_t begins = restTime(f.before), ends = restTime(f.now);
    if (!*since || begins - *since >= 512u) *since = begins | 1u;        /* (or left behind by an earlier time: a new one) */
    if (ends - *since < 253u) return false;                 /* (measured frames are not all equally long: 1 % less is enough) */
    *since = 0;
    return true;
}

/* The same for the piles of 0x209C70: their test sees the speeds of one moment. What was woken a moment ago (its support is gone, it begins to slide,
 * to tilt) has the speed of the step it woke in, 33 cm/s of free fall at 30 frames a second, 3 at 300, and what counts as slow is 1.6 cm/s: on a gentle slope
 * it went back to rest before it could begin. Here nothing is put to rest that has not been awake for one PS3 frame. */
struct AwakeBodies {
    enum : uint32_t { kPlaces = 2048, kTries = 16 };
    struct One { uint32_t body, since, last; };
    One one[kPlaces];
    /* asked for each body in every step it is awake in -> true: it has been for a PS3 frame, this one counted */
    bool longEnough(uint32_t body, const Ps3Frames& f)
    {
        const uint32_t begins = restTime(f.before), ends = restTime(f.now);
        One* free = 0;
        for (uint32_t k = 0, at = (body >> 4) * 2654435761u >> 21; k < kTries; k++, at = (at + 1) % kPlaces) {
            One& o = one[at];
            if (o.body == body) {
                if (o.last != begins && o.last != ends) o.since = begins;                  /* (it rested in between) */
                o.last = ends;
                return ends - o.since >= 253u;
            }
            if (!free && (!o.body || (o.last != ends && begins - o.last >= 512u))) free = &o;
        }
        if (!free) return true;                             /* (no place left: the game's own) */
        *free = One{body, begins, ends};
        return ends - begins >= 253u;
    }
    void rests(uint32_t body)
    {
        for (uint32_t k = 0, at = (body >> 4) * 2654435761u >> 21; k < kTries; k++, at = (at + 1) % kPlaces)
            if (one[at].body == body) { one[at].body = 0; return; }
    }
};

/* a roll of the dice made once a frame: the same question gets the same answer for one PS3 frame */
struct HeldRoll {
    uint32_t who, whom;
    double at;
    bool due(uint32_t a, uint32_t b, double now)
    {
        const double since = now - at;
        const bool same = who == a && whom == b;
        if (same && since >= 0.0 && since < 0.999) return false;
        at = same && since >= 0.0 && since < 2.0 ? at + 1.0 : now;                                  /* (30 a second on the average) */
        who = a; whom = b;
        return true;
    }
};
/* the same with the answer itself: a question that costs dice and rays is asked once a PS3 frame, in between its last answer counts */
struct HeldAnswer {
    HeldRoll held;
    uint32_t answer;
    bool known(uint32_t a, uint32_t b, double now) { return !held.due(a, b, now); }                 /* true: `answer` is it */
};
/* a search that is begun anew in every frame while nothing is found: once a PS3 frame. One that has something to look at again (what was
 * found is still held, or was a moment ago) is never put off */
struct HeldSearch {
    HeldRoll held;
    bool failed;
    bool skip(uint32_t who, bool holds, double now)
    {
        const bool again = failed && !holds && held.who == who;
        if (!held.due(who, 0, now) && again) return true;
        return false;
    }
};
/* is the last roll less than a PS3 frame ago? (one that came a little early still counts) */
static inline bool rolledJustNow(double now, double last) { return now >= last && now - last < 0.9; }

/* the radius outside of which a missile rolls: as 0x38B660 bounds it */
static inline float strayRadius(float radius, float growth, float seconds, float least, float most)
{
    const float grown = growth * seconds + radius;
    return least > grown ? least : most >= grown ? grown : most;
}

/* ---- clouds: a place between 0 and 1 that goes on by a tiny bit a frame ----
 * As a float it cannot take the step of a short frame: near 1 a float's own step is 6e-8, a day's 1/86400 a second at 240 frames is 4.8e-8.
 * The rest is kept here; a value that the game put there itself counts anew */
struct Drift {
    double at;
    float shown;
    float next(float was, double step)                      /* was: what the game's memory holds now */
    {
        if (was != shown || !(at > -1.0 && at < 1.0)) at = was;
        const double to = at + step;
        if (!(to > -1e6 && to < 1e6)) { at = shown = 0.0f; return 0.0f; }
        at = to - (double)(int64_t)to;                      /* (fmod 1, the sign kept, as the game's) */
        shown = (float)at;
        return shown;
    }
};

/* ---- played: seconds summed up in a float for hours ----
 * After 9 hours a float's step is 1/256 s, after 18 it is 1/128: a frame of 1/240 s then counts as one of 1/128, one of 1/300 s not at all.
 * What the float cannot take is kept here. A value that the game put there itself (another game loaded) counts anew */
struct LongSum {
    double sum;
    float shown;
    float next(float was, float seconds)
    {
        if (was != shown || !(sum >= 0.0)) sum = was;
        sum += (double)seconds;
        return shown = (float)sum;
    }
};

/* ---- burns: what hurts steadily, in whole numbers, once a frame ----
 * With the upgrade that lessens what he takes, each of these numbers is rounded UP: 3 or 4 a frame become 3 at 30 frames a second, but the
 * ones of a short frame stay ones, and nothing is lessened. Here they are added up over a frame of the PS3 and rounded as one. What is left
 * when it stops is dropped after that frame */
struct HeldHurt {
    int32_t sum;
    int64_t frame;                                          /* the PS3's frame that `sum` belongs to */
    bool due(const Ps3Frames& f, int32_t* amount)           /* false: kept for later; true: *amount counts now, with what was kept */
    {
        const int64_t from = (int64_t)f.before, to = (int64_t)f.now;
        if (frame != from) sum = 0;
        const bool now = f.whole || to > from;
        if (now) { *amount += sum; sum = 0; } else sum += *amount;
        frame = now ? to : from;
        return now;
    }
};

/* ---- waits: something is due `ticks` from now, and is seen to be in the first frame after that ----
 * Frames of the PS3 (48 ticks, times the world's pace) make of 0.125 s 0.1333: a rifle that shoots, waits and shoots again shoots 7.5 times a second
 * there and 8 times in short frames. -> the ticks after which the frame nearest to the PS3's comes, `real` s being the length of a frame here.
 * What is due sooner than the PS3's next frame is left alone: it is asked in every frame there, too */
inline int32_t ps3Wait(int32_t ticks, float real, float pace)
{
    if (!Ps3Frames::shorter(real) || !(pace > 0.05f && pace < 4.0f) || ticks < 1 || ticks > 1440 * 3600) return ticks;
    const double frame = 48.0 * (double)pace;
    if ((double)ticks < frame) return ticks;
    double frames = (double)(int32_t)((double)ticks / frame);
    if ((double)ticks - frames * frame > 0.05) frames += 1.0;       /* (48.0001 ticks are one frame) */
    const double own = (double)real * 1440.0 * (double)pace;
    const int32_t to = (int32_t)(frames * frame - 0.5 * own + 0.5);
    return to > 0 ? to : 1;
}

/* ---- storm: something is done again in the first frame that is MORE than `ticks` after the last time ----
 * -> how much later the last time has to be written down for that to be the frame in which the PS3 would do it */
inline int32_t againLater(int32_t ticks, float real, float pace) { return ps3Wait(ticks + 1, real, pace) - (ticks + 1); }

/* ---- loads: what lies on a thing that can break is added to a sum that falls by e^(-ticks / 72), and at 1 it breaks ----
 * What a resting load adds goes with the frame's length, but it is added in one go: g in every tick comes to 98.6 g in frames of 48 ticks, 84.7 g
 * in 24, 74.4 g in 4.8. -> what to multiply it by for the PS3's sum. seconds: the world's, of this frame.
 * x / (1 - e^-x) as its series: right to 1e-7 up to x = 48 / 72 */
static inline float inOneGo(float x) { const float q = x * x; return 1.0f + 0.5f * x + q * (1.0f / 12.0f - q * (1.0f / 720.0f - q * (1.0f / 30240.0f))); }

static inline float loadShare(float real, float seconds, float pace)
{
    if (!Ps3Frames::shorter(real) || !(pace > 0.05f && pace < 1.5f) || !(seconds > 0.0f)) return 1.0f;
    const float at30 = 48.0f * pace, own = seconds * 1440.0f;
    return own < at30 ? inOneGo(at30 / 72.0f) / inOneGo(own / 72.0f) : 1.0f;
}

/* ---- smooth: the mean of a stick's last 4 to 9 frames ----
 * The game's ring keeps one value a frame: 0.3 s of them at 30 frames a second, 0.03 at 300. Here each place of the ring holds the mean of
 * 1/30 s, and the frame of the PS3 that is not over yet takes the place of the oldest little by little */
struct FrameMean {
    float part, gone;                                       /* the frame not over yet: value x share summed up, and how much of it has gone */
    /* share: this frame's part of 1/30 s, less than 1. true: *whole goes into the ring, in the oldest one's place */
    bool next(float value, float share, float* whole)
    {
        part += value * share;
        gone += share;
        if (gone < 1.0f) return false;
        const float over = gone - 1.0f;
        *whole = part - value * over;
        part = value * over;
        gone = over;
        return true;
    }
    float mean(float sum, float oldest, uint32_t count) const { return (sum - oldest * gone + part) / (float)count; }
};

/* ---- shake: the camera shaken from one random place to the next ----
 * A new place in the first frame 0.02 s (28.8 ticks) or more after the last one, on the way in between: 30 a second at 30 and 60 frames, 40 at
 * 120, 48 at 144 and 300. -> the ticks since the last place that the game is to see, for as many as on the PS3; *due: now a new one, and
 * *last is how long ago to count from. first: nothing has moved yet. The PS3 shows a place when two thirds of the way there are done (0.0333 s are
 * 0.02 and 0.0133): the first one starts that much earlier, and each 1/30 s the camera is where it is there */
static inline int32_t shakeSince(int32_t since, bool first, float real, float pace, bool* due, int32_t* last)
{
    const float frame = 48.0f * pace;
    int32_t frames = 1;
    while ((float)frames * frame < 28.8f && frames < 16) frames++;
    const float every = (float)frames * frame;
    if (first && since >= 0) since += (int32_t)(every * (2.0f / 3.0f) + 0.5f);
    *due = (float)since + 0.5f * real * 1440.0f * pace >= every;
    *last = 0;
    if (since <= 0) { *due = false; return 0; }
    if (!*due) { const int32_t seen = (int32_t)((float)since * 28.8f / every + 0.5f); return seen < 28 ? seen : 28; }
    const int32_t step = (int32_t)(every + 0.5f);
    *last = since < 2 * step ? since - step : 0;            /* (less than 0: a little early) */
    return *last > 0 ? 29 + (int32_t)((float)*last * 28.8f / every) : 29;
}

/* ---- flash: the ticks until the frame that comes when the PS3's next one would; 0 = the next one, as the game has it ---- */
inline int32_t oneFrame(float real, float pace)
{
    if (!Ps3Frames::shorter(real) || !(pace > 0.05f && pace < 4.0f)) return 0;
    const int32_t to = (int32_t)((48.0f - 0.5f * real * 1440.0f) * pace + 0.5f);
    return to > 0 ? to : 0;
}

/* ---- sways: how much of a step meant for one frame of the PS3 belongs into this one (real seconds) ---- */
static inline float stepShare(float real) { return Ps3Frames::shorter(real) ? real * 30.0f : 1.0f; }

/* ---- map: the way the world map moves in a frame ----
 * The map's script lets that way follow the stick by the time passed, and adds it to the place once a FRAME: it is a way for 1/30 s. Here the
 * script gets the part that belongs into this frame, and `whole` keeps the way itself. What the script changed in between (0 at the map's
 * border) counts as it is */
struct MapWay {
    float whole[3], shown[3];
    static float share(float seconds) { return !(seconds < 0.0299f) ? 1.0f : seconds > 0.0f ? seconds * 30.0f : 0.0f; }     /* (no number: the game's own) */
    void before(float* way) const { for (int i = 0; i < 3; i++) if (way[i] == shown[i]) way[i] = whole[i]; }
    void after(float* way, float seconds)
    {
        const float part = share(seconds);
        for (int i = 0; i < 3; i++) { whole[i] = way[i]; way[i] = shown[i] = part == 1.0f ? way[i] : way[i] * part; }
    }
};

/* ---- tilt: the pad's sensors go through a low-pass filter of the second order, one step a frame ----
 * A Butterworth filter that lets through what is slower than a quarter of the frames there are: 7.5 times a second at 30 frames, 75 at 300, and
 * the hand's trembling with it. Here the same filter for 7.5 at any rate, made for the length of the frame (the bilinear transform: with 1/30 s
 * it is the game's own to its last digit but one). x, y: what went in and what came out, the last two of each */
const float kTiltHertz = 7.5f;

struct Tilt {
    float x[2], y[2];
    void rest(float at) { x[0] = x[1] = y[0] = y[1] = at; }
    float next(float in, float real)
    {
        const float a = 3.14159265f * kTiltHertz * real, q = a * a;
        const float k = a * (15.0f - q) / (15.0f - 6.0f * q), kk = k * k;       /* tan a, right to 0.03 % up to 1/30 s */
        const float n = 1.0f / (1.0f + 1.41421356f * k + kk);
        const float out = n * (kk * (in + 2.0f * x[0] + x[1]) - 2.0f * (kk - 1.0f) * y[0] - (1.0f - 1.41421356f * k + kk) * y[1]);
        x[1] = x[0]; x[0] = in;
        y[1] = y[0]; y[0] = out;
        return out;
    }
};
/* the game's own filter holds 16 x w, and what comes out for a w that rests is 1.17157 w; 512 is level */
static inline float tiltShown(int32_t w) { return 512.0f + (float)w * (1.17157288f / 16.0f); }
static inline int32_t tiltHeld(float shown) { return (int32_t)((shown - 512.0f) * (16.0f / 1.17157288f)); }

/* a wait shorter than the PS3's next frame, for a test: the ticks to where that frame would begin. now: Ps3Frames::now */
inline int32_t untilNextPs3Frame(int32_t ticks, double now, float real, float pace)
{
    if (!Ps3Frames::shorter(real) || !(pace > 0.05f && pace < 4.0f) || ticks < 0 || (double)ticks >= 48.0 * (double)pace) return ticks;
    const double own = (double)real * 30.0;                                 /* both in frames of the PS3 */
    double left = (double)(int64_t)now + 1.0 - now;
    if (left < 0.5 * own) left += 1.0;                                      /* (this frame counts as that one) */
    const int32_t to = (int32_t)((left - 0.5 * own) * 48.0 * (double)pace + 0.5);
    return to > ticks ? to : ticks;
}

}   /* namespace frametime */
}   /* namespace game */
