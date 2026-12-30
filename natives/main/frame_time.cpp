/* What the game does once a frame, or leaves out in short frames, that was meant for frames of 1/30 to 1/60 s.
 *
 * The game moves nearly everything by the measured length of a frame, and exactly: what flies goes by the mean of the old and the
 * new speed (0x351928), what follows something else goes by the solution of a damped spring (0x388738, 0x388AC0, 0x1559B8). These
 * few things are the exceptions:
 *
 *   ring     0x150FF0: the strongest value of the last 0.1 s, out of a ring of 30 samples, one a frame. It walks back until a
 *            sample is old enough: above 300 frames a second none is, and the game's loop never ends. Here it ends after 30.
 *   stick    0x1523C0: a stick let go that swings past its centre keeps its old direction. The memory for that fades by 0.2 a
 *            frame: 83 ms at 60 frames a second, 42 at 120. Here as at 60 (ps3emu/ps3_stick_hold.h)
 *   fades    0x28E6F8, 0x28F218: the volume of a sound group moves only in frames longer than 1/120 s. In shorter ones it stands
 *            still and jumps at the end of the fade
 *   levels   0x2887E0: the sound driver is told a sound's volume only if it is 0.001 or more away from the one of the frame before. That one is
 *            written down in every frame, told or not: a slow fade, whose steps are smaller in short frames, never gets there. The music of the
 *            first scene comes in at 30 and 60 frames a second and stayed silent at 120. Here the 0.001 are for a frame of 1/30 s
 *   doppler  0x289FB8: the pitch of a sound that moves, left out in frames of 1/120 s and less
 *   pieces   0x66F00: a broken piece passes through what it broke off from, and through its siblings, in the frame of its first
 *            turn only: it can be hit after two frames of flight, 96 ticks at 30 frames a second, 48 at 60, but 12 at 240, when it
 *            still sticks in the others and is thrown apart. Here never after fewer than 48
 *   blows    0x2AA138: a blow's hits are looked for in a ring of 16 moments, one a frame, from 0.1 s before it strikes to 0.05 s after.
 *            At 120 frames a second the ring holds 125 ms of these 150, at 240 only 62: the way of the fist before the strike
 *            is gone. Here a moment takes the place of the one before while that is less than 16 ticks away
 *   look     0x7E4E0: the camera of scripted views that the right stick turns: 0.1 radians a frame, 3 a second at 30 frames, 6 at 60, 24
 *            at 240. Here 3 a second. (The PS3 had 6 where it reached 60: the one case here that differs there)
 *
 *   bursts   0x21C110: the next phase of an effect begins. One that gives off particles, sparks or arcs at a rate for a set time does so
 *            for at least one whole frame: in the shortest ones 1/30 s of births at 30 frames a second, half of that at 60, an eighth
 *            at 240, or none at all. Here as at 30
 *
 * And what goes 30 times a second here at any rate, because the game does it once a frame (all of the PS3's play ran at about 30):
 *
 *   choice   0x2BA8B0: a third of the people in the street choose a spot to react to in every frame, with a roll of the dice for a spot used not
 *            long ago: 10 choices a second for each of them at 30 frames, 80 at 240
 *   wander   0x17B260: a missile outside its radius rolls a new direction to stray to in every frame: at 240 it trembles instead of straying
 *   turret   0x319A48: a turret takes a target it would refuse one time in twenty that it looks: 1.5 times a second at 30, 12 at 240
 *   sleep    0x209C70: a pile of things is put to rest in the first frame in which all of it is slow. What rocks is slow for a moment at each
 *            turning point: at 30 mostly missed, at 240 always seen, and it stays leaning. Here it is asked for 30 times a second
 *   waits    0x52EA0, 0x319E48: a script that waits 0.125 s goes on in the first frame after that: 0.1333 s at 30 frames, 0.125 at 240. Scripts and
 *            turrets shoot in such steps: 7.5 shots a second there, 8 here. Here a wait ends when it would on the PS3. Shorter ones than a
 *            frame of the PS3 (`wait 0`: ask again in the next frame) stay as they are: what is true for one frame must not be missed
 *   realwaits  0x53C30: the same for a script that waits on the clock that goes on while the world stands: 0.125 s last 0.133 s at 30 and 60
 *            frames a second, 0.126 at 300; 0.15 s last 0.167 at 30, 0.15 from 60 on. Here as at 30. What a script does in every frame stays
 *   burns    0x127CB0: water and other things that hurt him steadily do so in whole numbers, once a frame. With the upgrade that lessens what
 *            he takes, each is rounded up: at 100 a second and a factor of 0.7 he loses 90 a second at 30 frames, 100 from 60 on. Here
 *            what comes within 1/30 s is rounded as one: about 86 (the random parts spread more than one roll does; a factor of 0.8 at 100 a
 *            second gives 93 at 300 frames, 100 at 30: the worst case found, natives/main/tests/test_frame_time.cpp)
 *   storm    0x13C090: the storm of lightning hurts each of its targets again, and looks for new ones, in the first frame more than 0.2 s after the
 *            last time: 0.233 s at 30 frames, 0.217 at 60, 0.203 at 300, 15 % more damage. Here as at 30
 *   ripples  0x33F2A0: where water gives him a shock, a ripple starts at his feet in the first frame more than 0.1 s after the last one: 7.5 a
 *            second at 30 frames, 8.6 at 60, 9.7 at 300. Here 7.5
 *   loads    0x200F70: what lies on a thing that can break counts for it in every frame, and the sum fades. The same weight comes to 14 % less at 60
 *            frames a second than at 30, 25 % less at 300: what only just breaks there would hold here. Only what rests on it; a knock is as it was
 *   smooth   0x7CAE0: a view that a scene or a place gives, and that the stick may turn, takes the mean of the stick's last 9 frames (6 and 4 for two
 *            of its axes): it follows the stick within 0.3 s at 30 frames a second, 0.15 at 60, 0.03 at 300. Here 0.3 s
 *   shake    0x14F500: one of the four ways to shake the camera (scripts ask for it, and 0xD5500, something of a power) goes to a new random place
 *            in the first frame 0.02 s after the last one: 30 times a second at 30 and 60 frames, 40 at 120, 48 at 300. Here 30 times, the way
 *            from one to the next as long as the time between them. The other three go by time
 *   rumble   0x24CF58: when nothing asks for it any more, the pad's motor gets 20 of 255 weaker in every frame: gone after 0.43 s at 30 frames a
 *            second, 0.22 at 60, 0.04 at 300. Here 0.43 s
 *   map      0x391688: the world map's script lets the way it scrolls follow the stick by the time passed, but adds that way to the place once a
 *            frame, and so on its glide to a mission: twice as fast at 60 frames a second as at 30, 4.8 times at 144, 10 times at 300. Here as at 30
 *   hurts    0x39DAF8: where he leaves the way in the game's first mission, a script takes 1 of his health in every frame for half a second, or for
 *            up to 2 s until he is back: 15 or 60 of his 400 at 30 frames a second, 72 or 288 at 144, 150 or all of them at 300. Here as at 30
 *   arrivals 0x306370: while there are fewer cars than there may be, one attempt a frame to put a new one somewhere on the roads around, most of
 *            them in vain: half a second after a game is loaded 1 car drives at 30 frames a second, 2 at 60, 5 at 144, 8 at 300, and one that
 *            left is replaced that much sooner. Here 30 attempts a second
 *   sways    0x52EA0: a mission's ray sphere hangs on springs that its script works out, one step a frame: after a hit it is back in the middle
 *            after 1.9 s at 30 frames a second, 1.4 at 60, 1.0 at 144, 0.9 at 300, and soon hangs still. Here the script's four numbers for a
 *            step are made smaller with the frame, in the script itself, each time it waits for the next frame
 *   flash    0x52EA0: the light at the muzzle of a gun whose shots a script lights up is there for one frame: 33 ms at 30 frames a second, 17 at 60,
 *            7 at 144, 3 at 300, and that much weaker to the eye. Here 33 ms
 *   clouds   0x278850: a day's 1/86400 a second goes onto places from 0 to 1 held as floats: below 1/200 s a frame that is less than a float's
 *            step, and the clouds stand still or go twice as fast. Only in frames shorter than 1/66 s; the rest is carried on
 *
 *   played   0x10DBE8: the time played that a saved game holds, summed up in a float: after 18 hours a frame of 1/240 s counts for nearly two,
 *            one of 1/300 s for none. What the float cannot take is carried on, only in frames shorter than 1/66 s
 *
 *   aims     0x317AE8: a turret aims at a random place around its target, a new one in every frame, and its barrel follows on a spring. The more places
 *            a second, the more they cancel out: at 300 frames a second it strays a third as far as at 30, and hits more often. Here as at 30
 *   looks    0x47DF8: whoever has nobody to go for asks in every frame whether he sees each one near him: a roll of the dice picks one of up to 16
 *            places of the body, three rays go there. Someone half hidden, one place in five in sight, is seen after 0.13 s on the average at 30
 *            frames a second, after 0.01 s at 300, for ten times as many rays. Here 30 looks a second at each of them
 *   cover    0x2EB8E8: whoever finds no place to take cover at looks for one again in every frame, from other directions by the dice: the more frames
 *            the sooner he has one, and the more it costs. Here 30 searches a second
 *   rests    0x351360, 0x209C70: what moves itself (trains, lifts, doors, whatever is driven) is asked after every step whether it stood still in it, and
 *            a yes puts it to rest for good. From rest a train goes 0.28 cm in its first 1/30 s, 0.017 in 1/120, 0.003 in 1/300: less than the number
 *            of the track's knot can hold (0x371D20). One train did not drive from 90 frames a second up, none from 120. Here it has to stand still for 1/30 s; and a pile of things is
 *            not put to rest while one of them has been awake for less than that
 *   tilt     0x446C28: the pad's tilt goes through a filter that goes by frames: what is faster than 7.5 a second is held back at 30 frames, only what
 *            is faster than 75 at 300, so the hand's trembling steers as well. Here 7.5 a second
 *
 * Four more words are for SPU jobs: `particles`, `arcs`, `cars` and `chains`, in natives/spu/short_frames.h.
 *
 *   PS3_PC_FRAME_TIME=<names, ',' between>   which of them; 1 = all, 0 = none. Not set: all. In frames of 1/30 s each but `chains` gives the
 *                                            game's own answer to the bit, at 60 frames a second all but `look`, `choice`, `wander`,
 *                                            `turret`, `sleep`, `waits`, `realwaits`, `burns`, `storm`, `ripples`, `loads`, `smooth`, `shake`, `rumble`, `map`, `hurts`, `arrivals`, `sways`, `flash`, `aims`, `looks`, `cover`, `tilt`, `rests` (and those of the jobs in slow motion: they know only the world's time)
 *
 * Two minutes of the same scripted play each at 30, 60, 120 and 240 frames a second (saves 29, 49, 67; tools/frame_rate_compare.py):
 * turning 214.9 degrees/s, jumps 150 cm high with 0.447 s to the top at every rate. How far the camera runs
 * on after the stick is let go differs, 23, 25.1, 26.0 and 26.5 degrees: a step takes the speed it ends with, half a frame less while it slows
 * down and half a frame more while it speeds up. The whole look turns the same angle at every rate: nothing to put right.
 *
 *   PS3_TEST_SCRIPT_POLLS=1                  a test, never to be left on: scripts that ask in every frame do so 30 times a second. If any number of
 *                                            tools/frame_rate_compare.py moves with it at 240, a script adds something each time it asks. (What
 *                                            is true for one frame only, such as a press, they then miss at times)
 *   PS3_FRAME_LOG=<file>                     a line per frame: time, where the hero and the camera are, the sticks, the seconds since the
 *                                            program started, the hero's health and energy, how many things of the physics are awake, how
 *                                            many people have chosen a spot, how many particles were let go of,
 *                                            the cars that drive and how fast, all cars in use and how fast (at the end of the line: also how many
 *                                            creep, are held by something, are on a crossing), which kind of camera has the picture,
 *                                            how many times a script has waited for less than 1/30 s, how many shots all guns have fired.
 *                                            Into the log beside it: which effects let go of most ([emitters]), the elevated trains ([trains]),
 *                                            whose health went down ([hurt]), how many steps the ray sphere's springs took ([sways]).
 *                                            For tools/frame_rate_compare.py (all rates in one go:
 *                                            tools/frame_rates.ps1); changes nothing
 *
 * Everything here runs on the main thread. */
#include <stdio.h>
#include <stdlib.h>

#include "frame_time.h"
#include "frame_time_math.h"
#include "game_memory.h"
#include "ps3emu/ps3_stick_hold.h"

extern "C" unsigned long long ps3_ms_now(void);

namespace game {
namespace {

const Addr kClock = 0x007BC650;         /* +0 the frame's seconds, +4 the world's ticks (1440 a second), +8 the world's seconds, +0x10 its pace */

void runBody(ppu_context* c, ppu_hook_body body)
{
    body(c);
    finishJumps(c);
}

/* ---- 0x150FF0 (r3 a pad, f1 seconds) -> f1: the largest of the samples of the last f1 seconds, 0 or more ----
 * +0x240 the newest sample's number, +0x244 30 of {ticks, value} */
const uint32_t kSamples = 30;
int s_ringEnds;

void ringLargest(ppu_context* c, ppu_hook_body body)
{
    const Addr pad = argInt(c, 3);
    const uint32_t newest = load32(pad + 0x240);
    const float seconds = (float)c->fpr[1];
    if (UNLIKELY(newest >= kSamples || !(seconds >= 0.0f && seconds < 100.0f))) { runBody(c, body); return; }
    const int32_t window = (int32_t)(float)((double)seconds * 1440.0 + 0.5);       /* (the product and the sum are exact: rounded once, as fmadds) */
    int32_t oldest = (int32_t)(load32(pad + 0x244 + 8 * newest) - (uint32_t)window);
    if (oldest < 0) oldest = 0;
    float largest = 0.0f;
    for (uint32_t n = 0, i = newest; n < kSamples; n++, i = i ? i - 1 : kSamples - 1) {
        const Addr sample = pad + 0x244 + 8 * i;
        if ((int32_t)load32(sample) < oldest) { c->fpr[1] = largest; return; }
        const float v = loadFloat(sample + 4), more = largest - v;
        largest = more >= 0.0f ? largest : v;                                      /* fsel: a NaN takes the sample */
    }
    c->fpr[1] = largest;
    if (s_ringEnds < 3) {
        s_ringEnds++;
        fprintf(stderr, "[frametime] pad %08X: all 30 samples are of the last %g s, the game's loop would not end here\n", pad, (double)seconds);
    }
}

/* ---- 0x1523C0 (r6 -> x, r7 -> y, r8 -> length, r9 -> the length it remembers): one stick of one pad ---- */
const uint32_t kRetLeft = 0x0015390C, kRetRight = 0x00153968;
bool s_stick;
Addr s_pad;                             /* the first pad (the lowest address): +4, +8 its left stick, +0x10, +0x14 its right one */

void stickFilter(ppu_context* c, ppu_hook_body body)
{
    const Addr px = argInt(c, 6), py = argInt(c, 7), pl = argInt(c, 8), ph = argInt(c, 9);
    const uint32_t from = (uint32_t)c->lr;
    if (from == kRetLeft && (!s_pad || px - 4 < s_pad)) s_pad = px - 4;
    const float dt = loadFloat(kClock);
    if (!s_stick || !ps3_stick_hold_wanted(dt) || (from != kRetLeft && from != kRetRight)) { runBody(c, body); return; }
    const float x0 = loadFloat(px), y0 = loadFloat(py), held = loadFloat(ph);
    storeFloat(ph, 0.0f);                                    /* nothing remembered: the game gives this frame's stick as it is */
    runBody(c, body);
    float x, y, left;
    if (!ps3_stick_hold(x0, y0, held, loadFloat(pl), dt, &x, &y, &left)) return;
    storeFloat(px, x);
    storeFloat(py, y);
    storeFloat(ph, left);
}

/* ---- the sounds' least frame length ----
 * Each of these functions has the constant 1/120 s in its table and does nothing in a frame that is no longer. It is 0 while they
 * run, in frames that would have been long enough at 30 a second (in deep slow motion they were not on the PS3 either). */
const uint32_t k120th = 0x3C088889;     /* 1/120 as a float */

void withoutLeast(ppu_context* c, ppu_hook_body body, Addr least)
{
    const float dt = loadFloat(kClock + 8), pace = loadFloat(kClock + 0x10);
    if (!(dt > 0.0f && dt <= fromBits(k120th) && pace > 0.25f) || !mainThread(c) || load32(least) != k120th) { runBody(c, body); return; }
    store32(least, 0);
    runBody(c, body);
    store32(least, k120th);
}
void soundFade(ppu_context* c, ppu_hook_body body) { withoutLeast(c, body, 0x00769C50); }
void soundPitch(ppu_context* c, ppu_hook_body body) { withoutLeast(c, body, 0x00769B00); }

/* ---- 0x2887E0 (r3 a sound, f1 the volume it has now, r5 what it goes through): tells the sound driver, once a frame ----
 * +0x94 the volume of the frame before. The least difference is in the file's table, with other readers: it is another one only while this runs */
const Addr kLeastLevelAt = 0x00769A74;

void soundLevel(ppu_context* c, ppu_hook_body body)
{
    const float least = frametime::leastLevel(loadFloat(kClock));
    if (!(least < frametime::kLeastLevel) || !mainThread(c) || loadFloat(kLeastLevelAt) != frametime::kLeastLevel) { runBody(c, body); return; }
    storeFloat(kLeastLevelAt, least);
    runBody(c, body);
    storeFloat(kLeastLevelAt, frametime::kLeastLevel);
}

/* ---- 0x66F00 (r3 a broken piece, r4 the contact, r5 what it touches) ----
 * +0x320 what it broke off from, +0x328 the tick of its first turn, -14400 = none yet. The contact is dropped while "now" is that tick. */
const uint32_t kNoTick = (uint32_t)-14400;

void pieceTouches(ppu_context* c, ppu_hook_body body)
{
    const Addr first = argInt(c, 3) + 0x328;
    const uint32_t now = load32(kClock + 4), was = load32(first);
    if (was == kNoTick || was == now || !frametime::shortFrame(loadFloat(kClock)) ||
        !frametime::pieceStillFree(now, was, frametime::ticksOf(loadFloat(kClock + 8)), loadFloat(kClock + 0x10))) { runBody(c, body); return; }
    store32(first, now);
    runBody(c, body);
    store32(first, was);
}

/* ---- 0x2AA138 (r3 who strikes blows): writes this frame's moment and, when a blow is over, looks for what it hit ----
 * The ring at +0x40: moments of 608 bytes at +0x410, each with its tick at +0x40; +0x2A10 the newest one's number, +0x2A14 how many. The
 * game goes on by one before it writes: one step back, and it writes over the newest (and empties its list, as for any moment
 * that is used again) */
void blowMoment(ppu_context* c, ppu_hook_body body)
{
    const Addr ring = argInt(c, 3) + 0x40;
    const uint32_t newest = load32(ring + 0x2A10), count = load32(ring + 0x2A14);
    if (frametime::shortFrame(loadFloat(kClock)) && newest < frametime::kMoments && count <= frametime::kMoments) {
        const uint32_t before = (newest + frametime::kMoments - 1) % frametime::kMoments;
        if (frametime::momentCanGo(count, load32(ring + 0x450 + 608 * newest), load32(ring + 0x450 + 608 * before))) {
            store32(ring + 0x2A10, before);
            store32(ring + 0x2A14, count - 1);
        }
    }
    runBody(c, body);
}

/* ---- 0x7E4E0 (r3 the camera): +0x448 the stick, -1..1, times -0.1 goes into the angle +0x4B0; it is not read for anything else ---- */
bool s_looked;

void lookTurns(ppu_context* c, ppu_hook_body body)
{
    const Addr stick = argInt(c, 3) + 0x448;
    if (UNLIKELY(!s_looked) && load32(stick) << 1) {        /* once: where in the game that is was not known when this was written */
        s_looked = true;
        fprintf(stderr, "[frametime] a scripted view is turned with the stick for the first time (camera %08X)\n", argInt(c, 3));
    }
    const float share = frametime::lookShare(loadFloat(kClock + 0x18));
    if (share == 1.0f) { runBody(c, body); return; }
    const uint32_t was = load32(stick);
    storeFloat(stick, fromBits(was) * share);
    runBody(c, body);
    store32(stick, was);
}

/* ---- 0x21C110 (r3 what gives off births): goes on to the next phase ----
 * +0x14 its settings: at +0xA0 the phases, 16 bytes each {kind, .., .., seconds}, at +0xA4 how many; +0x3C the tick at which this phase
 * began, +0x40 its number. Kinds 1 and 5 are births at a rate, by time and by the way gone; less than 0 seconds = without an end.
 * 0x21F4B8 asks for "now" less +0x3C and nobody else reads it: a phase that begins later ends later, and its births start at once all the same */
int s_bursts;

void burstBegins(ppu_context* c, ppu_hook_body body)
{
    const Addr it = argInt(c, 3);
    runBody(c, body);
    const Addr settings = load32(it + 0x14);
    const uint32_t phase = load32(it + 0x40);
    if (phase >= load32(settings + 0xA4) || load32(settings + 0xA4) > 1000) return;     /* it was the last one */
    const Addr at = load32(settings + 0xA0) + 16 * phase;
    const uint32_t kind = load32(at);
    if (kind != 1 && kind != 5) return;
    const float seconds = loadFloat(at + 0xC);
    const uint32_t later = frametime::burstLater(seconds, loadFloat(kClock), loadFloat(kClock + 8), loadFloat(kClock + 0x10));
    if (!later) return;
    store32(it + 0x3C, load32(it + 0x3C) + later);
    if (UNLIKELY(s_bursts < 8) && seconds < 0.1f) {
        s_bursts++;
        fprintf(stderr, "[frametime] an effect gives off %g a %s for %g s: %u ticks longer in frames of %.2f ms\n", (double)loadFloat(it + 0x48),
                kind == 1 ? "second" : "unit of its way", (double)seconds, later, (double)loadFloat(kClock) * 1000.0);
    }
}

/* ---- the PS3's frames, for what goes 30 times a second ----
 * The clock's own stamp (+0x88, the time base of its last tick) says that a new frame has begun */
frametime::Ps3Frames s_frames;
uint64_t s_stamp;

const frametime::Ps3Frames& ps3Frames()
{
    const uint64_t stamp = (uint64_t)load32(kClock + 0x88) << 32 | load32(kClock + 0x8C);
    if (stamp != s_stamp) { s_stamp = stamp; s_frames.frame(loadFloat(kClock)); }
    return s_frames;
}
bool s_choice;

/* ---- 0x17B260 (r3 the missile): +0x430 {least, most} and +0x440 growth a second of the radius +0x4D8, +0x4F0 where it strays to ----
 * Between two rolls less than a PS3 frame apart the radius is out of reach for the call, and grown afterwards as the game does it. */
struct Rolled { Addr missile; double at; };
Rolled s_rolled[64];

void wander(ppu_context* c, ppu_hook_body body)
{
    const Addr missile = argInt(c, 3);
    const float radius = loadFloat(missile + 0x4D8), growth = loadFloat(missile + 0x440);
    if (!mainThread(c) || !__builtin_isfinite(radius) || !__builtin_isfinite(growth) || ps3Frames().whole) { runBody(c, body); return; }
    Rolled& r = s_rolled[(missile >> 4) * 2654435761u >> 26];
    const double now = s_frames.now;
    if (r.missile == missile && frametime::rolledJustNow(now, r.at)) {
        storeFloat(missile + 0x4D8, 3.0e38f);
        runBody(c, body);
        storeFloat(missile + 0x4D8, frametime::strayRadius(radius, growth, loadFloat(kClock + 8), loadFloat(missile + 0x430), loadFloat(missile + 0x434)));
        return;
    }
    uint32_t before[3];
    for (uint32_t i = 0; i < 3; i++) before[i] = load32(missile + 0x4F0 + 4 * i);
    runBody(c, body);
    for (uint32_t i = 0; i < 3; i++)
        if (load32(missile + 0x4F0 + 4 * i) != before[i]) { r.missile = missile; r.at = now; break; }
}

/* ---- 0x319A48 (r3 the turret's skill, r7 a target): how good a target? ----
 * One random number, 0 to 1: at most 0.05 lets through what it would refuse. The generator: +0x40C the next one's index, +0x410 a table of
 * 256. The same question within a PS3 frame finds the number of the first time in the table; the generator is left as if nobody had asked. */
const Addr kRandomState = 0x00967BB0;
const uint32_t kNext = 0x40C, kTable = 0x410, kTableSize = 256;
struct TurretRoll { frametime::HeldRoll held; bool drew; uint32_t number; };
TurretRoll s_turret[64];

void turret(ppu_context* c, ppu_hook_body body)
{
    const uint32_t skill = argInt(c, 3), target = argInt(c, 7);
    if (!mainThread(c) || ps3Frames().whole) { runBody(c, body); return; }
    TurretRoll& r = s_turret[((skill >> 4) * 31u + (target >> 4)) * 2654435761u >> 26];
    const uint32_t next = load32(kRandomState + kNext);
    const uint32_t slot = next < kTableSize ? next : 0;      /* (at the end the table is made anew: then the first one) */
    if (r.held.due(skill, target, s_frames.now) || !r.drew) {
        runBody(c, body);
        r.drew = load32(kRandomState + kNext) == slot + 1;
        if (r.drew) r.number = load32(kRandomState + kTable + 4 * slot);
        return;
    }
    const Addr at = kRandomState + kTable + 4 * slot;
    const uint32_t was = load32(at);
    store32(at, r.number);
    store32(kRandomState + kNext, slot);
    runBody(c, body);
    if (load32(kRandomState + kNext) <= slot + 1) {          /* (more than one number drawn: they are gone, as in the game) */
        store32(at, was);
        store32(kRandomState + kNext, next);
    }
}

/* ---- 0x317AE8 (r3 the turret's skill): once a frame, where it aims ----
 * It draws two random numbers, for a place in a circle around its target; the circle grows with the target's speed. Within a PS3 frame it
 * finds the same two again, in the table's first two places; the generator is left as if nobody had asked. */
struct AimRoll { frametime::HeldRoll held; bool drew; uint32_t number[2]; };
AimRoll s_aims[64];

void turretAims(ppu_context* c, ppu_hook_body body)
{
    const uint32_t skill = argInt(c, 3);
    if (!mainThread(c) || ps3Frames().whole) { runBody(c, body); return; }
    AimRoll& r = s_aims[(skill >> 4) * 2654435761u >> 26];
    const uint32_t next = load32(kRandomState + kNext);
    const Addr table = kRandomState + kTable;
    if (r.held.due(skill, 0, s_frames.now) || !r.drew) {
        runBody(c, body);
        const uint32_t slot = next < kTableSize ? next : 0;
        r.drew = slot + 2 <= kTableSize && load32(kRandomState + kNext) == slot + 2;    /* (over the table's end: the next frame rolls again) */
        if (r.drew) for (uint32_t i = 0; i < 2; i++) r.number[i] = load32(table + 4 * (slot + i));
        return;
    }
    uint32_t was[2];
    for (uint32_t i = 0; i < 2; i++) { was[i] = load32(table + 4 * i); store32(table + 4 * i, r.number[i]); }
    store32(kRandomState + kNext, 0);
    runBody(c, body);
    for (uint32_t i = 0; i < 2; i++) store32(table + 4 * i, was[i]);
    store32(kRandomState + kNext, next);
}

/* ---- 0x47DF8 (r4 what somebody sees with, r5 another one) -> r3: 1 = seen, 0 = hidden ----
 * Asked in every frame for each one near who is not his target yet (0x49720), and every 1 to 2 s for the one who is (0x49E68). It
 * changes nothing but the generator. */
frametime::HeldAnswer s_seen[256];

void looks(ppu_context* c, ppu_hook_body body)
{
    const uint32_t who = argInt(c, 4), whom = argInt(c, 5);
    if (!mainThread(c) || ps3Frames().whole) { runBody(c, body); return; }
    frametime::HeldAnswer& a = s_seen[((who >> 4) * 31u + (whom >> 4)) * 2654435761u >> 24];
    if (a.known(who, whom, s_frames.now)) { c->gpr[3] = a.answer; return; }
    runBody(c, body);
    a.answer = argInt(c, 3) & 0xFF;
}

/* ---- 0x2EB8E8 (r3 what chooses a place; +4 whose skill it is: +0x514 the place he has, -1 = none) ----
 * 0x2E0A08 calls it in every frame while there is no place, else when its time (+0x540) has come */
frametime::HeldSearch s_search[64];

void coverSearch(ppu_context* c, ppu_hook_body body)
{
    const Addr chooser = argInt(c, 3), place = load32(chooser + 4) + 0x514;
    if (!mainThread(c) || ps3Frames().whole) { runBody(c, body); return; }
    frametime::HeldSearch& s = s_search[(chooser >> 4) * 2654435761u >> 26];
    if (s.skip(chooser, load32(place) != 0xFFFFFFFFu, s_frames.now)) return;
    runBody(c, body);
    s.failed = load32(place) == 0xFFFFFFFFu;
}

/* ---- 0x446C28 (r3 a filter, r4 one of the pad's four sensors, 0..1023) -> r3 the same, smoother ----
 * +4, +8 its last two values. In short frames ours, which begins where the game's is and leaves the game's at rest there, so that frames of
 * both kinds may take turns */
struct TiltAxis { Addr at; int32_t left; frametime::Tilt filter; };
TiltAxis s_tilt[64];

void sensorFilter(ppu_context* c, ppu_hook_body body)
{
    const Addr it = argInt(c, 3);
    const float real = loadFloat(kClock);
    if (!frametime::Ps3Frames::shorter(real)) { runBody(c, body); return; }
    TiltAxis& a = s_tilt[it >> 5 & 63];                      /* (a pad's four are 32 bytes apart) */
    const int32_t held = (int32_t)load32(it + 4);
    if (a.at != it || a.left != held) { a.at = it; a.filter.rest(frametime::tiltShown(held)); }
    const float out = a.filter.next((float)(int32_t)argInt(c, 4), real);
    a.left = frametime::tiltHeld(out);
    store32(it + 4, (uint32_t)a.left);
    store32(it + 8, (uint32_t)a.left);
    returnInt(c, out > 0.0f ? out < 1023.0f ? (int32_t)(out + 0.5f) : 1023 : 0);
}

/* ---- 0x209C70 (r4 what to do with a pile: 1 = also ask whether it rests): the square of the speed up to which it does, 2.5 ----
 * The constant is read by the pile's function (0x209100) alone. Below 0 nothing is slow enough. */
const Addr kRestingSpeed = 0x00767A00;
const uint32_t k2_5 = 0x40200000;

bool s_sleep, s_rests;
frametime::AwakeBodies s_awake;

/* (r5 how many bodies, r6 -> each of them, +0xB3 it rests) */
void pileRests(ppu_context* c, ppu_hook_body body)
{
    if (!(argInt(c, 4) & 1) || !mainThread(c) || ps3Frames().whole || load32(kRestingSpeed) != k2_5) { runBody(c, body); return; }
    const Addr bodies = argInt(c, 6);
    const uint32_t n = s_rests && argInt(c, 5) <= 512 ? argInt(c, 5) : 0;
    bool may = !s_sleep || ps3Frames().due(1);
    for (uint32_t k = 0; k < n; k++) {                       /* (each of them has to be asked for) */
        const Addr one = load32(bodies + 4 * k);
        if (!load8(one + 0xB3) && !s_awake.longEnough(one, ps3Frames())) may = false;
    }
    if (may) {
        runBody(c, body);
        for (uint32_t k = 0; k < n; k++) if (load8(load32(bodies + 4 * k) + 0xB3)) s_awake.rests(load32(bodies + 4 * k));
        return;
    }
    storeFloat(kRestingSpeed, -1.0f);
    runBody(c, body);
    store32(kRestingSpeed, k2_5);
}

/* ---- 0x306370 (r3 the traffic): +0x60 how many cars there may be ----
 * Fewer than that: one attempt at a new one in this frame. Nothing else in there reads the number, so with none allowed there is none.
 * (port/streets.cpp writes the player's number before this and finds it again afterwards) */
void carsArrive(ppu_context* c, ppu_hook_body body)
{
    const Addr most = argInt(c, 3) + 0x60;
    if (!mainThread(c) || ps3Frames().due(1)) { runBody(c, body); return; }
    const uint32_t n = load32(most);
    store32(most, 0);
    runBody(c, body);
    store32(most, n);
}

/* ---- 0x278850 (r3 the sky): +0x190 four places, +0x1A0 and +0x1B0 two of their speeds each ----
 * All times the wind of the hour, between +0x104 of the two hours the object at 0x922C50 stands between (+0x30, +0x34, +0x38 how far). */
const Addr kHours = 0x00922C50;
frametime::Drift s_cloud[4];
Addr s_sky;

void clouds(ppu_context* c, ppu_hook_body body)
{
    const Addr sky = argInt(c, 3), from = load32(kHours + 0x30), to = load32(kHours + 0x34);
    const float dt = loadFloat(kClock + 8);
    if (!mainThread(c) || !from || !to || !frametime::shortFrame(loadFloat(kClock)) || !(dt >= 0.0f)) { s_sky = 0; runBody(c, body); return; }
    float was[4];
    for (uint32_t i = 0; i < 4; i++) was[i] = loadFloat(sky + 0x190 + 4 * i);
    runBody(c, body);
    const float a = loadFloat(from + 0x104), wind = (loadFloat(to + 0x104) - a) * loadFloat(kHours + 0x38) + a;
    if (s_sky != sky) { s_sky = sky; for (uint32_t i = 0; i < 4; i++) { s_cloud[i].at = was[i]; s_cloud[i].shown = was[i]; } }
    for (uint32_t i = 0; i < 4; i++) {
        const double step = (double)loadFloat(sky + (i < 2 ? 0x1A0 : 0x1A8) + 4 * i) * wind * dt / 86400.0;
        if (step > -1.0 && step < 1.0 && was[i] > -1.0f && was[i] <= 1.0f) storeFloat(sky + 0x190 + 4 * i, s_cloud[i].next(was[i], step));   /* (else the game's own) */
    }
}

/* ---- 0x10DBE8 (r3 the saved games): +0xB4 the number of the one that is played, +0xFC the seconds played of each ----
 * It counts while the object at 0x915DB0 is there and the byte +0x110 is set (or for another reason: then the float has moved). The time may
 * be written to a saved game within the call, so it is put right afterwards: never more than a float's step away */
const Addr kPlays = 0x00915DB0;
frametime::LongSum s_played;
Addr s_playedAt;

void timePlayed(ppu_context* c, ppu_hook_body body)
{
    const Addr self = argInt(c, 3), at = self + 4 * load32(self + 0xB4) + 0xFC;
    const float dt = loadFloat(kClock + 8);
    if (!mainThread(c) || load32(self + 0xB4) > 64 || !(dt > 0.0f) || !frametime::shortFrame(loadFloat(kClock))) { s_playedAt = 0; runBody(c, body); return; }
    const float was = loadFloat(at), sum = was + dt;
    const bool counts = load32(kPlays) && load8(self + 0x110);
    runBody(c, body);
    const float is = loadFloat(at);
    if (is != sum || !(was >= 0.0f) || (is == was && !counts)) return;       /* (it did not count, or a game was loaded) */
    if (s_playedAt != at) { s_playedAt = at; s_played.sum = was; s_played.shown = was; }
    storeFloat(at, s_played.next(was, dt));
}

/* ---- the log: after the last thing the main loop does in a frame (0x21A020) ---- */
FILE* s_log;                            /* never flushed here: the engine gives the module's files 4 MB of buffer (ps3_module_libc.c), its exit writes it out.
                                         * Flushed every 64 frames, a busy disk held this thread up to 700 ms: late frames that only the log had made */
double s_seconds;                       /* the world's, summed up */
uint32_t s_turns;                       /* how many people have chosen a spot (0x2BA8B0) */
const Addr kAwake = 0x009152D8;         /* the first of the bodies that are not at rest; +0xA0 the next one (0x1FFFA8 takes them in and out) */
unsigned long long s_started;           /* ms: when this module was loaded */

uint32_t s_particles;                   /* how many the emitters have let go of (0x2223C8: r4) */

/* which of them: r3 an emitter, +0x14 its settings (+0xC4 their number), +0x34 its node, +0x178 of that what the node hangs on (its first word: the class) */
struct Emitter { uint32_t settings, on, times, particles, most; } s_emitters[96];

void countEmitter(Addr it, uint32_t n)
{
    const Addr node = load32(it + 0x34), on = node ? load32(node + 0x178) : 0;
    const uint32_t settings = load32(it + 0x14), what = on ? load32(on) : 0;
    for (Emitter& e : s_emitters) {
        if (e.times && (e.settings != settings || e.on != what)) continue;
        e.settings = settings; e.on = what; e.times++; e.particles += n;
        if (n > e.most) e.most = n;
        return;
    }
}

/* every 10 s of the world's time the ten that let go of the most: two rates next to each other show which one differs */
void tellEmitters(double seconds)
{
    fprintf(stderr, "[emitters] to %.0f s (settings / their number / on what: particles, times, most at once)", seconds);
    for (int shown = 0; shown < 10; shown++) {
        Emitter* best = nullptr;
        for (Emitter& e : s_emitters) if (e.times && (!best || e.particles > best->particles)) best = &e;
        if (!best) break;
        fprintf(stderr, "%s %08X/%X/%08X: %u, %u, %u", shown ? ";" : "", best->settings, load32(best->settings + 0xC4), best->on, best->particles, best->times, best->most);
        best->times = 0;
    }
    fprintf(stderr, "\n");
    memset(s_emitters, 0, sizeof s_emitters);
}

void particlesBorn(ppu_context* c, ppu_hook_body body)
{
    const uint32_t n = argInt(c, 4);
    if (n < 1u << 20) __atomic_fetch_add(&s_particles, n, __ATOMIC_RELAXED);
    if (n && n < 1u << 20 && mainThread(c)) countEmitter(argInt(c, 3), n);
    runBody(c, body);
}

uint32_t s_polls;                       /* a script's wait (0x52EA0: f1 seconds, 0 = until the next frame) for less than a frame of the PS3 */

bool s_waits, s_heldPolls;

int32_t asLongAsOnThePS3(int32_t ticks) { return frametime::ps3Wait(ticks, loadFloat(kClock), loadFloat(kClock + 0x10)); }

/* f1 seconds becomes what the wait takes on the PS3. pace: that of the clock it goes by */
void waitAsOnThePS3(ppu_context* c, bool fixed, float pace)
{
    const double seconds = c->fpr[1];
    if (!(seconds >= 0.0 && seconds < 3600.0) || !mainThread(c)) return;
    const int32_t ticks = (int32_t)(seconds * 1440.0 + 0.5);
    int32_t as = ticks;
    if (s_heldPolls && seconds < 0.033) as = frametime::untilNextPs3Frame(ticks, ps3Frames().now, loadFloat(kClock), pace);
    else if (fixed && seconds >= 0.02) as = frametime::ps3Wait(ticks, loadFloat(kClock), pace);
    if (as != ticks) c->fpr[1] = (double)((float)as / 1440.0f);
}

/* once each: that the script was found, for a test to see */
void sayFound(uint32_t which, const char* what)
{
    static uint32_t s_said;
    if (LIKELY(s_said >> which & 1)) return;
    s_said |= 1u << which;
    fprintf(stderr, "[frametime] scripts: %s\n", what);
}

/* where the script at work goes on after the function of the game it has just called, or 0 */
const Addr kRunningScripts = 0x007BBB90;                    /* {list, how many}: the last one is at work; +0x10 where it goes on */

Addr scriptGoesOn()
{
    const uint32_t running = load32(kRunningScripts + 4);
    return running ? load32(load32(load32(kRunningScripts) + 4 * running - 4) + 0x10) : 0;
}

/* The ray sphere's script: the loop that ends with this wait asks for a step of the springs in every frame. Where it goes on after the wait it
 * is known by, and from there how far to each number that is meant for one frame (a constant: 01040400, then the number) */
bool s_sways;
const struct { uint32_t from, number; } kSteps[4] = {{0x59C, 0x3DCCCCCD}, {0x5EC, 0x3EC00000}, {0xAF8, 0x3DCCCCCD}, {0x22C, 0x3D99999A}};    /* turning back, slowing down, bobbing back, a hit */
Addr s_swayAt;
uint32_t s_swayNow[4];                                      /* what stands there since the last frame */
float s_swaySteps;                                          /* for the log: steps of the PS3's length since the last line (30 a second are right) */

void swayStep(Addr at)
{
    for (uint32_t i = 0; i < 4; i++) {
        const uint32_t is = load32(at + kSteps[i].from);
        if (load32(at + kSteps[i].from - 4) != 0x01040400 || (is != kSteps[i].number && !(at == s_swayAt && is == s_swayNow[i]))) return;
    }
    const float share = frametime::stepShare(loadFloat(kClock));
    sayFound(0, "the ray sphere sways");
    s_swayAt = at;
    s_swaySteps += share;
    for (uint32_t i = 0; i < 4; i++) {
        s_swayNow[i] = share == 1.0f ? kSteps[i].number : bitsOf(fromBits(kSteps[i].number) * share);
        store32(at + kSteps[i].from, s_swayNow[i]);
    }
}

/* A script that ends like this: a method of a thing without arguments (34040000, 0), the wait for the next frame, a method of the same thing without
 * arguments, the end (40000000). It puts a light in for a frame and takes it out again */
bool s_flash;

bool oneFrameLong(Addr at)
{
    static const struct { int32_t from; uint32_t word; } kLooks[] = {{-0xC, 0x38040000}, {0x14, 0x34040000}, {0x18, 0}, {0x20, 0x3A040000}, {0x24, 0x40000000}, {4, 0x3B040000}, {8, 0x1C040004},
                                                                     {0xC, 0}, {0x10, 0x22000403}, {-0x30, 0x34040000}, {-0x2C, 0}, {-0x34, 0x22000403}, {-0x38, 0}, {-0x3C, 0x1C040004}};
    for (const auto& k : kLooks) {
        const uint32_t is = load32(at + (uint32_t)k.from);
        if (is != k.word && (k.word != 0x34040000 || is != 0x35040000)) return false;        /* (35: the method of a class derived from it) */
    }
    return true;
}

/* a script waits for the next frame: is it one of those for which that means 1/30 s? */
void nextFrame(ppu_context* c)
{
    const Addr at = scriptGoesOn();
    if (!at || load32(at) != 0x3A040000) return;
    const uint32_t then = load32(at + 4);
    if (then == 0x4200FF84) { if (s_sways) swayStep(at); return; }
    if (then != 0x3B040000 || !s_flash || !oneFrameLong(at)) return;
    sayFound(1, "a light for one frame");
    const int32_t ticks = frametime::oneFrame(loadFloat(kClock), loadFloat(kClock + 0x10));
    if (ticks) c->fpr[1] = (double)((float)ticks / 1440.0f);
}

void scriptWaits(ppu_context* c, ppu_hook_body body)
{
    if (c->fpr[1] == 0.0 && mainThread(c)) nextFrame(c);
    if (c->fpr[1] >= 0.0 && c->fpr[1] < 0.033) __atomic_fetch_add(&s_polls, 1, __ATOMIC_RELAXED);
    waitAsOnThePS3(c, s_waits, loadFloat(kClock + 0x10));
    runBody(c, body);
}

/* 0x53C30: the same on the clock that goes on while the world stands (+0x24 its ticks, +0x30 its pace) */
bool s_realWaits;

void scriptWaitsReal(ppu_context* c, ppu_hook_body body)
{
    waitAsOnThePS3(c, s_realWaits, loadFloat(kClock + 0x30));
    runBody(c, body);
}

/* 0x319E48 (r3 a turret's skill): +0x3B4 the clock at which it may shoot again, set to now + its interval when it shoots */
void turretShoots(ppu_context* c, ppu_hook_body body)
{
    const Addr next = argInt(c, 3) + 0x3B4;
    const uint32_t was = load32(next);
    runBody(c, body);
    const uint32_t is = load32(next), now = load32(kClock + 4);
    if (is != was && mainThread(c)) store32(next, now + (uint32_t)asLongAsOnThePS3((int32_t)(is - now)));
}

/* ---- 0x127CB0 (r3 the hero, r4 what hurts him: +0x84 the kind, +0x88 how much, +0x8C 1 = it kills) -> r3 1: he took it ----
 * Kind 0x200 is what hurts steadily: water (0x139750) and what gives shocks (0x33F2A0), rate x seconds + a random part of 1, cut to a whole number */
const uint32_t kSteady = 0x200;
frametime::HeldHurt s_hurt;
uint32_t s_hurtAt;                      /* the tick at which something was kept last: older than 1/15 s, it is dropped */

void heroHurt(ppu_context* c, ppu_hook_body body)
{
    const Addr hurt = argInt(c, 4);
    int32_t amount = (int32_t)load32(hurt + 0x88);
    if (load32(hurt + 0x84) != kSteady || load8(hurt + 0x8C) || amount < 0 || amount > 10000 || !mainThread(c) || ps3Frames().whole) { runBody(c, body); return; }
    const uint32_t now = load32(kClock + 4);
    if (now - s_hurtAt > 96) s_hurt.sum = 0;
    s_hurtAt = now;
    if (!s_hurt.due(s_frames, &amount)) { c->gpr[3] = 1; return; }
    store32(hurt + 0x88, (uint32_t)amount);
    runBody(c, body);
}

/* ---- 0x13C090 (r3 the storm): +0x80C the tick at which it last looked for targets, +0x810 the targets {address, how many}, 20 bytes each, +0xC
 * the tick at which this one was last hurt. Both are only compared: more than 288 ticks ago? ---- */
const int32_t kStormAgain = 288;

void stormGoesOn(ppu_context* c, ppu_hook_body body)
{
    const Addr storm = argInt(c, 3);
    const uint32_t looked = load32(storm + 0x80C);
    runBody(c, body);
    const int32_t later = frametime::againLater(kStormAgain, loadFloat(kClock), loadFloat(kClock + 0x10));
    if (!later || !mainThread(c)) return;
    const uint32_t now = load32(kClock + 4), count = load32(storm + 0x814);
    const Addr targets = load32(storm + 0x810);
    if (looked != now && load32(storm + 0x80C) == now) store32(storm + 0x80C, now + (uint32_t)later);
    for (uint32_t i = 0; i < count && count < 1024; i++)
        if (load32(targets + 20 * i + 0xC) == now) store32(targets + 20 * i + 0xC, now + (uint32_t)later);
}

/* ---- 0x33F2A0 (r3 water that gives shocks): +0xBC the tick at which the last ripple started, only compared: more than 144 ticks ago? ---- */
const int32_t kRippleAgain = 144;

void shocksInWater(ppu_context* c, ppu_hook_body body)
{
    const Addr last = argInt(c, 3) + 0xBC;
    const uint32_t was = load32(last);
    runBody(c, body);
    const uint32_t now = load32(kClock + 4), is = load32(last);
    if (is != was && is == now && mainThread(c)) store32(last, now + (uint32_t)frametime::againLater(kRippleAgain, loadFloat(kClock), loadFloat(kClock + 0x10)));
}

/* ---- 0xCE808 (r4 1: the contacts of what rests, 2: of what knocks) -> 0x200F70 (f1 how much, r3 the thing: +8 the sum, +0xC its tick) ---- */
bool s_resting;

void loadsCount(ppu_context* c, ppu_hook_body body)
{
    const bool was = s_resting;
    s_resting = argInt(c, 4) == 1 && mainThread(c);
    runBody(c, body);
    s_resting = was;
}

void loadAdds(ppu_context* c, ppu_hook_body body)
{
    if (s_resting) c->fpr[1] = (double)((float)c->fpr[1] * frametime::loadShare(loadFloat(kClock), loadFloat(kClock + 8), loadFloat(kClock + 0x10)));
    runBody(c, body);
}

/* ---- 0x7CAE0 (r3 one axis of a stick, f1 where it is) ----
 * +0 {least, most} of what comes out, +0x40 the ring, +0x44 how many, +0x50 the next one's number, +0x54 their sum, +0x58 what comes out, +0x5C
 * how fast that may change a second, less than 0: at once. The ring holds the stick after its curve, 0 to 1 */
struct Smoothed { Addr axis; double at; frametime::FrameMean frame; } s_smoothed[16];

void stickMean(ppu_context* c, ppu_hook_body body)
{
    const Addr it = argInt(c, 3), ring = load32(it + 0x40);
    const uint32_t count = load32(it + 0x44), at = load32(it + 0x50);
    if (!mainThread(c) || !ring || !count || count > 64 || at >= count || ps3Frames().whole) { runBody(c, body); return; }
    Smoothed* s = &s_smoothed[0];
    for (Smoothed& e : s_smoothed) {
        if (e.axis == it) { s = &e; break; }
        if (e.at < s->at) s = &e;                           /* (else the one that was not asked for longest) */
    }
    if (s->axis != it || s_frames.now < s->at || s_frames.before - s->at > 0.5) s->frame.part = s->frame.gone = 0.0f;
    s->axis = it;
    s->at = s_frames.now;
    const float sum = loadFloat(it + 0x54), oldest = loadFloat(ring + 4 * at), was = loadFloat(it + 0x58);
    runBody(c, body);
    const float value = loadFloat(ring + 4 * at);
    float whole = oldest;
    const bool over = s->frame.next(value, (float)(s_frames.now - s_frames.before), &whole);
    const float now = sum + (whole - oldest);
    const uint32_t next = !over ? at : at + 1 < count ? at + 1 : 0;
    storeFloat(ring + 4 * at, whole);
    storeFloat(it + 0x54, now);
    store32(it + 0x50, next);
    const float least = loadFloat(it), rate = loadFloat(it + 0x5C), dt = loadFloat(kClock + 0x18);
    float out = least + (loadFloat(it + 4) - least) * s->frame.mean(now, loadFloat(ring + 4 * next), count);
    if (rate >= 0.0f) {
        const float most = dt > 0.0001f ? rate * dt : 0.0f, way = out - was;
        out = was + (way > most ? most : way < -most ? -most : way);
    }
    storeFloat(it + 0x58, out);
}

/* ---- 0x14F500 (r3 something that shakes the camera): +0x10 how, 2 = from one random place to the next, +0x18 the tick at which it
 * began, +0x80 the tick of the last place ---- */
void cameraShakes(ppu_context* c, ppu_hook_body body)
{
    const Addr it = argInt(c, 3);
    const float real = loadFloat(kClock), pace = loadFloat(kClock + 0x10);
    if (load32(it + 0x10) != 2 || !mainThread(c) || !frametime::Ps3Frames::shorter(real) || !(pace > 0.05f && pace < 4.0f)) { runBody(c, body); return; }
    const uint32_t now = load32(kClock + 4), was = load32(it + 0x80);
    bool due;
    int32_t ago;
    const int32_t seen = frametime::shakeSince((int32_t)(now - was), was == load32(it + 0x18), real, pace, &due, &ago);
    store32(it + 0x80, now - (uint32_t)seen);
    runBody(c, body);
    store32(it + 0x80, due ? now - (uint32_t)ago : was);
}

/* ---- 0x24CF58 (r3 the pad's motors): +4 what they do: 1 = they are asked for, 3 = they fade ---- */
void rumbleFades(ppu_context* c, ppu_hook_body body)
{
    if (load32(argInt(c, 3) + 4) == 3 && mainThread(c) && loadFloat(kClock + 8) != 0.0f && !ps3Frames().due(1)) return;    /* (a world that stands: off) */
    runBody(c, body);
}

/* ---- 0x391688 (r4 what a script hands to VecSmooth: +0x10 the value, +0x20 where it is to go, +0x30 the seconds, +0x40 how) -> +0 the new value ----
 * Of all the game's scripts only the world map's asks for it, on the clock that goes on (kClock +0x24): for the way it moves in a frame */
frametime::MapWay s_map;
uint32_t s_mapAt;

void mapScrolls(ppu_context* c, ppu_hook_body body)
{
    const Addr at = argInt(c, 4);
    if (!mainThread(c)) { runBody(c, body); return; }
    sayFound(2, "the map scrolls");
    const uint32_t now = load32(kClock + 0x24);
    if (now - s_mapAt > 360) s_map = {};                    /* (the map was closed in between) */
    s_mapAt = now;
    const float seconds = loadFloat(at + 0x30);
    float way[3];
    for (uint32_t i = 0; i < 3; i++) way[i] = loadFloat(at + 0x10 + 4 * i);
    s_map.before(way);
    for (uint32_t i = 0; i < 3; i++) storeFloat(at + 0x10 + 4 * i, way[i]);
    runBody(c, body);
    for (uint32_t i = 0; i < 3; i++) way[i] = loadFloat(at + 4 * i);
    s_map.after(way, seconds);
    for (uint32_t i = 0; i < 3; i++) storeFloat(at + 4 * i, way[i]);
}

/* ---- 0x39DAF8 (r4 what a script hands to `damage`: +0 the kind, +4 how much, +8 1 = it kills) ----
 * 1 of kind 8 is asked for in every frame, by three loops of one mission; every other script hurts once, or by more */
void scriptHurts(ppu_context* c, ppu_hook_body body)
{
    const Addr at = argInt(c, 4);
    if (load32(at) == 8 && load32(at + 4) == 1 && !load8(at + 8) && mainThread(c)) {
        sayFound(3, "he is hurt by 1 in every frame");
        if (!ps3Frames().due(1)) return;
    }
    runBody(c, body);
}

uint32_t s_shots;                       /* a gun fires (0x1210E8: scripts, turrets and gunners all end there) */

void shotFired(ppu_context* c, ppu_hook_body body)
{
    __atomic_fetch_add(&s_shots, 1, __ATOMIC_RELAXED);
    runBody(c, body);
}

/* the cars on their lanes: traffic (0x306370) +0x130 their records, 816 bytes each, +0x134 how many; +0x180 -1 = not in use, 4 = on its way over a
 * crossing, +0x264 the speed, +0x2E0 something in the way holds it. Those slower than 1 stand (at a light, in a queue).
 * How fast "those that drive" are hangs on the rate where the traffic does not: in a queue that closes up a car stands and jumps in turns at 30 and
 * creeps at 300, gets as far, and counts half the time or always. The speed of all in use, standing ones too, is what must be the same */
const Addr kTraffic = 0x00917144;

struct Cars { uint32_t drive, use, creep, held, cross; float mean, all; };

Cars carsNow()
{
    const Addr traffic = load32(kTraffic), records = traffic ? load32(traffic + 0x130) : 0;
    const uint32_t all = traffic ? load32(traffic + 0x134) : 0;
    Cars n = {};
    float sum = 0.0f;
    if (records && all < 1024)
        for (uint32_t i = 0; i < all; i++) {
            const Addr car = records + 816 * i;
            const uint32_t state = load32(car + 0x180);
            const float v = loadFloat(car + 0x264);
            if (state == 0xFFFFFFFFu) continue;
            n.use++;
            n.held += load8(car + 0x2E0) != 0;
            n.cross += state == 4;
            if (v > 1.0f && v < 1e6f) { n.drive++; n.creep += v < 60.0f; sum += v; }
        }
    n.mean = n.drive ? sum / (float)n.drive : 0.0f;
    n.all = n.use ? sum / (float)n.use : 0.0f;
    return n;
}

/* the elevated trains, once a second of the world's time and whenever a car starts or stops: lines [trains]. They are in the list of what is updated
 * once a frame (+0xBACC, +0xBAD0 how many; each entry is 656 behind the car's start). A car's sparks and dust start once, in the frame in which it gets
 * faster than 100 (0x243220): a list that is filled later, or an effect that may not start yet, stays without */
const Addr kUpdated = 0x00768918, kTrainCar = 0x0072B648;

void tellTrains(double seconds)
{
    static double s_next;
    static uint32_t s_was;
    const Addr world = load32(kUpdated), list = world ? load32(world + 0xBACC) : 0;
    const uint32_t all = world ? load32(world + 0xBAD0) : 0;
    if (!list || all > 8192) return;
    uint32_t cars = 0, state = 0;
    for (uint32_t i = 0; i < all; i++) {
        const Addr car = load32(list + 4 * i) - 656;
        if (car < 0x10000 || car >= 0xE0000000u || load32(car) != kTrainCar) continue;
        state = state * 31 + load8(car + 848) * 2 + (loadFloat(car + 740) != 0.0f) + load32(car + 684) * 4;
        cars++;
    }
    state = state * 31 + cars;
    if (seconds < s_next && state == s_was) return;
    s_next = seconds + (seconds < 20.0 ? 1.0 : 10.0);
    s_was = state;
    fprintf(stderr, "[trains] %.3f s: %u cars (train: speed / wanted / place / level / at rest / on, sparks, dust; the first spark: may not start, emitter, phase)", seconds, cars);
    for (uint32_t i = 0; i < all; i++) {
        const Addr car = load32(list + 4 * i) - 656;
        if (car < 0x10000 || car >= 0xE0000000u || load32(car) != kTrainCar) continue;
        const Addr body = load32(car + 328), sparks = load32(car + 684) ? load32(load32(car + 680)) : 0;
        fprintf(stderr, "; %X: %.2f / %.1f / %.3f / %d / %d / %u, %u, %u", load32(car + 716), (double)loadFloat(car + 740), (double)loadFloat(car + 736), (double)loadFloat(car + 728),
                (int32_t)load32(car + 168), body ? load8(body + 179) : -1, load8(car + 848), load32(car + 684), load32(car + 700));
        if (sparks) fprintf(stderr, "; %u, %X, %u", load8(sparks + 0x5A), load32(sparks + 0x170), load32(sparks + 0x1A4));
    }
    fprintf(stderr, "\n");
}

/* ---- 0x2AED80 (r3 somebody, f1 the health from now on): +0x750 the most, +0x754 what is left ----
 * For the log: a line [hurt] each time it goes down, whoever it is. How often a held attack strikes and what it takes, tools/rates_tour.ps1 */
void healthSet(ppu_context* c, ppu_hook_body body)
{
    static uint32_t s_lines;
    const Addr who = argInt(c, 3);
    const float was = loadFloat(who + 0x754), most = loadFloat(who + 0x750);
    runBody(c, body);
    const float is = loadFloat(who + 0x754);
    if (is < was && s_lines < 20000) {
        s_lines++;
        fprintf(stderr, "[hurt] %.4f s: %X %.2f -> %.2f of %.2f\n", s_seconds, who, (double)was, (double)is, (double)most);
    }
}

void frameEnds(ppu_context* c, ppu_hook_body body)
{
    runBody(c, body);
    if (!mainThread(c)) return;
    const float dt = loadFloat(kClock + 8);
    const int tens = (int)(s_seconds / 10.0);
    s_seconds += (double)dt;
    if ((int)s_seconds != (int)(s_seconds - (double)dt) && s_swaySteps > 0.0f) {
        fprintf(stderr, "[sways] %d s: %.2f steps in the last second\n", (int)s_seconds, (double)s_swaySteps);
        s_swaySteps = 0.0f;
    }
    if ((int)(s_seconds / 10.0) != tens) tellEmitters(s_seconds);
    tellTrains(s_seconds);
    const ppu_context entry = *c;
    float at[4] = {0, 0, 0, 0}, eye[4] = {0, 0, 0, 0}, stick[4] = {0, 0, 0, 0};
    callFunction(c, func_00126C30, 0x0021A07C);              /* -> the hero, or 0 */
    const Addr hero = argInt(c, 3);
    if (hero) {
        callFunction(c, func_00355188, 0x0021A07C);          /* r3 a node -> v2 where it is */
        _mm_storeu_ps(at, argVec(c, 2));
    }
    *c = entry;
    float own[4] = {0, 0, 0, 0};                             /* health, its most (0x2AED80); energy, its most (0x127AE0) */
    if (hero) { own[0] = loadFloat(hero + 0x754); own[1] = loadFloat(hero + 0x750); own[2] = loadFloat(hero + 0xEB4); own[3] = loadFloat(hero + 0xEB0); }
    uint32_t awake = 0;
    for (Addr it = load32(kAwake); it && awake < 4096; it = load32(it + 0xA0)) awake++;
    const Cars cars = carsNow();
    Addr camera = 0;
    if (const Addr view = load32(0x00914DBC)) {
        _mm_storeu_ps(eye, loadVec(view + 0xA0));
        camera = load32(view + 0x308);                       /* its methods say what kind it is (port/frame_time.cpp in_scene) */
    }
    if (s_pad) { stick[0] = loadFloat(s_pad + 4); stick[1] = loadFloat(s_pad + 8); stick[2] = loadFloat(s_pad + 0x10); stick[3] = loadFloat(s_pad + 0x14); }
    fprintf(s_log, "%.6f\t%.6f\t%.6f\t%.4f\t%d\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f\t%.4f\t%.4f\t%.4f\t%.4f\t%.3f\t%.4f\t%.4f\t%.4f\t%.4f\t%u\t%u\t%u\t%u\t%.2f\t%u\t%u\t%u\t%u\t%.2f\t%u\t%u\t%u\n", s_seconds, (double)loadFloat(kClock), (double)dt,
            (double)loadFloat(kClock + 0x10), hero != 0, (double)at[0], (double)at[1], (double)at[2], (double)eye[0], (double)eye[1], (double)eye[2],
            (double)stick[0], (double)stick[1], (double)stick[2], (double)stick[3], (double)(ps3_ms_now() - s_started) / 1000.0,
            (double)own[0], (double)own[1], (double)own[2], (double)own[3], awake, s_turns, __atomic_load_n(&s_particles, __ATOMIC_RELAXED),
            cars.drive, (double)cars.mean, camera ? load32(camera) : 0, __atomic_load_n(&s_polls, __ATOMIC_RELAXED), __atomic_load_n(&s_shots, __ATOMIC_RELAXED),
            cars.use, (double)cars.all, cars.creep, cars.held, cars.cross);
}

/* ---- the switches ---- */
bool named(const char* list, const char* name)
{
    const size_t n = strlen(name);
    for (const char* p = list; *p;) {
        const char* end = p;
        while (*end && *end != ',') end++;
        if ((size_t)(end - p) == n && !memcmp(p, name, n)) return true;
        p = *end ? end + 1 : end;
    }
    return false;
}

__attribute__((constructor)) void install()
{
    const char* e = getenv("PS3_PC_FRAME_TIME");
    if (!e || !*e) e = "1";
    const bool all = e[0] == '1' && !e[1];
    const bool ring = all || named(e, "ring"), fades = all || named(e, "fades"), levels = all || named(e, "levels"), doppler = all || named(e, "doppler"), pieces = all || named(e, "pieces");
    const bool blows = all || named(e, "blows"), look = all || named(e, "look"), bursts = all || named(e, "bursts");
    const bool stray = all || named(e, "wander"), roll = all || named(e, "turret"), sky = all || named(e, "clouds"),
               played = all || named(e, "played"), burns = all || named(e, "burns"), storm = all || named(e, "storm"),
               ripples = all || named(e, "ripples"),
               loads = all || named(e, "loads"), smooth = all || named(e, "smooth"), shake = all || named(e, "shake"),
               rumble = all || named(e, "rumble"), map = all || named(e, "map"), hurts = all || named(e, "hurts"),
               arrivals = all || named(e, "arrivals"), aims = all || named(e, "aims"), tilt = all || named(e, "tilt"),
               seen = all || named(e, "looks"), cover = all || named(e, "cover");
    s_sleep = all || named(e, "sleep");
    s_rests = g_restsWhole = all || named(e, "rests");
    s_sways = all || named(e, "sways");
    s_flash = all || named(e, "flash");
    s_waits = all || named(e, "waits");
    s_realWaits = all || named(e, "realwaits");
    s_stick = all || named(e, "stick");
    s_choice = all || named(e, "choice");
    const char* log = getenv("PS3_FRAME_LOG");
    if (log && *log) {
        s_log = fopen(log, "w");
        s_started = ps3_ms_now();
        if (s_log) {
            const char* cap = getenv("PS3RECOMP_FPS_CAP");
            const char* step = getenv("PS3_TEST_STEP");      /* (port/frame_time.cpp: every frame counts as exactly as long) */
            const char* seed = getenv("PS3_TEST_SEED");
            fprintf(s_log, "# cap\t%s\n", cap ? cap : "");
            if (step && *step) fprintf(s_log, "# step\t%s\n# seed\t%s\n", step, seed && *seed ? seed : "0");
            const char* held = getenv("PS3_TEST_SCRIPT_POLLS");
            if (held && *held && *held != '0') fprintf(s_log, "# polls\theld\n");
            fprintf(s_log, "# seconds\treal dt\tdt\tpace\thero\tx\ty\tz\teye x\teye y\teye z\tleft x\tleft y\tright x\tright y\tsince start\t"
                           "health\tmost health\tenergy\tmost energy\tawake\tchoices\tparticles\tcars\tcars drive\tcamera\tpolls\tshots\tcars in use\tcars all\tcars creep\tcars held\tcars cross\n");
        } else fprintf(stderr, "[frametime] PS3_FRAME_LOG: %s cannot be written\n", log);
    }
    if (ring) ppu_hook_set(0x00150FF0, ringLargest);
    if (s_stick || s_log) ppu_hook_set(0x001523C0, stickFilter);
    if (fades) { ppu_hook_set(0x0028E6F8, soundFade); ppu_hook_set(0x0028F218, soundFade); }
    if (levels) ppu_hook_set(0x002887E0, soundLevel);
    if (doppler) ppu_hook_set(0x00289FB8, soundPitch);
    if (pieces) ppu_hook_set(0x00066F00, pieceTouches);
    if (blows) ppu_hook_set(0x002AA138, blowMoment);
    if (look) ppu_hook_set(0x0007E4E0, lookTurns);
    if (bursts) ppu_hook_set(0x0021C110, burstBegins);
    if (stray) ppu_hook_set(0x0017B260, wander);
    if (roll) ppu_hook_set(0x00319A48, turret);
    if (s_sleep || s_rests) ppu_hook_set(0x00209C70, pileRests);
    if (sky) ppu_hook_set(0x00278850, clouds);
    if (played) ppu_hook_set(0x0010DBE8, timePlayed);
    if (s_waits) ppu_hook_set(0x00319E48, turretShoots);
    if (burns) ppu_hook_set(0x00127CB0, heroHurt);
    if (storm) ppu_hook_set(0x0013C090, stormGoesOn);
    if (ripples) ppu_hook_set(0x0033F2A0, shocksInWater);
    if (loads) { ppu_hook_set(0x000CE808, loadsCount); ppu_hook_set(0x00200F70, loadAdds); }
    if (smooth) ppu_hook_set(0x0007CAE0, stickMean);
    if (shake) ppu_hook_set(0x0014F500, cameraShakes);
    if (rumble) ppu_hook_set(0x0024CF58, rumbleFades);
    if (map) ppu_hook_set(0x00391688, mapScrolls);
    if (hurts) ppu_hook_set(0x0039DAF8, scriptHurts);
    if (arrivals) ppu_hook_set(0x00306370, carsArrive);
    if (aims) ppu_hook_set(0x00317AE8, turretAims);
    if (tilt) ppu_hook_set(0x00446C28, sensorFilter);
    if (seen) ppu_hook_set(0x00047DF8, looks);
    if (cover) ppu_hook_set(0x002EB8E8, coverSearch);
    const char* polls = getenv("PS3_TEST_SCRIPT_POLLS");
    s_heldPolls = polls && *polls && *polls != '0';
    if (s_heldPolls) fprintf(stderr, "[frametime] PS3_TEST_SCRIPT_POLLS: scripts ask 30 times a second (a test)\n");
    if (s_waits || s_sways || s_flash || s_log || s_heldPolls) ppu_hook_set(0x00052EA0, scriptWaits);
    if (s_realWaits || s_heldPolls) ppu_hook_set(0x00053C30, scriptWaitsReal);
    if (s_log) {
        ppu_hook_set(0x0021A020, frameEnds);
        ppu_hook_set(0x002223C8, particlesBorn);
        ppu_hook_set(0x001210E8, shotFired);
        ppu_hook_set(0x002AED80, healthSet);
    }
    fprintf(stderr, "[frametime] ring %d, stick %d, fades %d, levels %d, doppler %d, pieces %d, blows %d, look %d, bursts %d, choice %d, wander %d, turret %d, sleep %d, clouds %d, played %d, waits %d, realwaits %d, burns %d, storm %d, ripples %d, loads %d, smooth %d, shake %d, rumble %d, map %d, hurts %d, arrivals %d, sways %d, flash %d, aims %d, looks %d, cover %d, tilt %d, rests %d, particles %d, arcs %d, cars %d, chains %d, log %d\n", ring, s_stick, fades,
            levels, doppler, pieces, blows, look, bursts, s_choice, stray, roll, s_sleep, sky, played, s_waits, s_realWaits, burns, storm, ripples, loads, smooth, shake, rumble, map, hurts, arrivals, s_sways, s_flash, aims, seen, cover, tilt, s_rests, all || named(e, "particles"), all || named(e, "arcs"), all || named(e, "cars"), all || named(e, "chains"), s_log != 0);
}

}   /* namespace */

bool g_restsWhole;
bool frame_time_may_rest(uint32_t since)
{
    uint32_t began = load32(since);
    const uint32_t was = began;
    const bool may = frametime::stoodForAFrame(&began, ps3Frames());
    if (began != was) store32(since, began);
    return may;
}

int32_t frame_time_turns(int32_t all)
{
    const int32_t turns = s_choice ? ps3Frames().due(all) : all;
    if (turns > 0) s_turns += (uint32_t)turns;
    return turns;
}

}   /* namespace game */
