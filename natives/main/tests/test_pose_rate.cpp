/* People in no view (pose_rate.cpp). First the joints that go along with their node, next to the game's own two functions for that. Then a crowd at 24 to
 * 300 pictures a second, even and uneven ones: how old a pose gets before the next is made, how many are made, whether they are spread over the pictures,
 * who must have one in every picture, and what the steps behind the clips are told about the time. Then how fast a joint goes, as the game's own function
 * tells it to whoever is hit, in every picture with and without a pose. Then a camera that turns and is cut among people with lights and weapons, next to the
 * poses as they are when every one is made. At last people far away: what is shown between two poses, how evenly it goes, what
 * the game is told about it, who is never touched, and the way back to a pose in every picture. */
// pc: pose_rate.cpp scene_nodes.cpp
// translated: 00285418 00284BC8 0027EE30 00284680 00286658 00028160 00355B10 00470238
#include "translated_harness.h"
#include "pose_rate.h"
#include <math.h>

using namespace harness;
using namespace game;

static const Addr kClockAt = 0x007BC650, kHeroAt = 0x007CD4B0 + 0x1A58;

/* ---- the joints go along ---- */
static uint64_t s_ticks[2], s_joints;
static bool carryPc(ppu_context* c)
{
    const uint64_t t = __rdtsc();
    const bool done = pose_carry((Addr)c->gpr[3]);
    s_ticks[0] += __rdtsc() - t;
    s_joints += r32((Addr)c->gpr[3] + 0xFC) - 1;
    return done;
}
static void carryGame(ppu_context* c)
{
    const uint64_t node = c->gpr[3];
    const uint64_t t = __rdtsc();
    c->gpr[4] = 1;                                               /* (in its place) */
    func_00285418(c);
    c->gpr[3] = node;
    func_00284BC8(c);
    s_ticks[1] += __rdtsc() - t;
}
static float s_far, s_worst;
static bool nearly(Addr, uint32_t game, uint32_t pc)
{
    float g, p;
    memcpy(&g, &game, 4); memcpy(&p, &pc, 4);
    const float d = fabsf(g - p);
    if (!(d <= 1e-4f + (s_far + 9000.0f) * 2e-6f)) return false;             /* (the game goes through the middle of the world: coarser, far out) */
    if (d > s_worst) s_worst = d;
    return true;
}
static void turned(Addr at, float x, float y, float z)
{
    float q[4], n = 0;
    for (float& f : q) { f = rndf(-1, 1); n += f * f; }
    n = 1.0f / sqrtf(n + 1e-9f);
    for (float& f : q) f *= n;
    const float a = q[0], b = q[1], d = q[2], w = q[3];
    w3(at, 1 - 2 * (b * b + d * d), 2 * (a * b + w * d), 2 * (a * d - w * b));
    w3(at + 16, 2 * (a * b - w * d), 1 - 2 * (a * a + d * d), 2 * (b * d + w * a));
    w3(at + 32, 2 * (a * d + w * b), 2 * (b * d - w * a), 1 - 2 * (a * a + b * b));
    w3(at + 48, x, y, z, 1);
}
static void sameMatrix(Addr to, Addr from) { memcpy(vm_base + to, vm_base + from, 64); }

/* a character with `count` joints around it */
static Addr person(uint32_t count, float x, float y, float z)
{
    const Addr node = room(0x700), thing = room(0x110), rig = room(16), rigData = room(32), joints = room(64 * (count + 1));
    w32(node + 0x14, thing);
    w32(thing + 0x100, rig);
    w32(rig, rigData);
    w16(rigData + 12, (uint16_t)count);
    turned(node + 0xB0, x, y, z);
    w32(node + 0xF0, 1 + rnd(1000));
    w32(node + 0xF8, joints);
    w32(node + 0xFC, count + 1);
    const uint32_t newer = rnd(2);
    w32(node + 0x188, newer);
    sameMatrix(joints, node + 0xB0);
    for (uint32_t k = 0; k < 2; k++) {
        const Addr pose = node + 0x190 + 96 * k;
        sameMatrix(pose, node + 0xB0);
        w32(pose + 0x40, r32(node + 0xF0));
        w32(pose + 0x44, 1);
        w32(pose + 0x48, room(64 * count));
        w32(pose + 0x4C, count);
        for (uint32_t i = 0; i < count; i++) turned(r32(pose + 0x48) + 64 * i, x + rndf(-150, 150), y + rndf(-150, 150), z + rndf(-150, 150));
    }
    for (uint32_t i = 0; i < count; i++) turned(joints + 64 + 64 * i, x + rndf(-150, 150), y + rndf(-150, 150), z + rndf(-150, 150));
    w32(node + 0x250, r32(node + 0xF0));
    return node;
}
static void joints()
{
    for (int round = 0; round < 4000; round++) {
        clearArena();
        s_far = rnd(2) ? 100.0f : 200000.0f;
        const Addr node = person(1 + rnd(90), rndf(-s_far, s_far), rndf(-s_far, s_far), rndf(-2000, 9000));
        w32(kClockAt + 4, 1);                                    /* (the pose keeps its time, the game writes this one) */
        for (int step = 0; step < 3; step++) {
            if (rnd(4)) {
                const float x = rf(node + 0xE0) + rndf(-40, 40), y = rf(node + 0xE4) + rndf(-40, 40), z = rf(node + 0xE8) + rndf(-9, 9);
                if (rnd(3)) turned(node + 0xB0, x, y, z); else w3(node + 0xE0, x, y, z, 1);
                w32(node + 0xF0, r32(node + 0xF0) + 1);
            }
            ppu_context c;
            cleanContext(&c);
            c.gpr[3] = node;
            if (!compare("pose_carry", carryPc, carryGame, c, false, false, nearly)) return;
        }
    }
    printf("joints off by %.4f at most; %.1f ticks a joint (both sets) instead of %.1f\n", (double)s_worst, (double)s_ticks[0] / (double)s_joints, (double)s_ticks[1] / (double)s_joints);
}

/* ---- a crowd ---- */
static int s_wrong;
static void check(bool good, const char* what, double rate, double value) { if (!good && s_wrong++ < 12) fprintf(stderr, "WRONG at %.0f a second: %s (%g)\n", rate, what, value); }

struct One { Addr node, animation, layer, chain, two, gun; int32_t posed; double told, real; int poses, kind; bool saw; };
enum { kUnseen, kSeen, kAsked, kNear, kBlends, kHangs, kCar, kSlow, kArmed, kSeenGun, kLamp, kGunEffect, kKinds };
static Addr table(uint32_t person, uint32_t follow, uint32_t draw = 0x00280440)
{
    const Addr methods = room(0x200), a = room(8), b = room(8), d = room(8);
    w32(a, person); w32(b, follow); w32(d, draw);
    w32(methods + 0x70, a); w32(methods + 0xEC, b); w32(methods + 0x94, d);
    return methods;
}
static void crowd(double rate, bool uneven)
{
    enum { kMany = 96 };
    static One all[kMany];
    clearArena();
    ppu_context c;
    cleanContext(&c);
    const Addr people = table(0x002ACC78, 0x00284BC8), cars = table(0x00123456, 0x00284BC8), carried = room(32), hero = person(1, 0, 0, 0);
    w32(kHeroAt, hero);
    for (int i = 0; i < kMany; i++) {
        One& o = all[i];
        o = One{};
        o.kind = i < 64 ? kUnseen : 1 + i % (kKinds - 1);
        const bool close = o.kind == kNear;
        for (;;) {                                               /* (two on one place of the table take turns: nobody is left out then) */
            o.node = person(4, close ? 300.0f : 5000.0f + 10.0f * (float)i, 0, 0);
            pose_seen(0, VIEW_NEAR);
            bool taken = false;
            for (int k = 0; k < i; k++) taken |= (all[k].node >> 4) * 2654435761u >> 23 == (o.node >> 4) * 2654435761u >> 23;
            if (!taken) break;
        }
        o.animation = room(0x700);
        o.layer = room(0x40);
        w32(o.node, o.kind == kCar ? cars : people);
        w32(o.animation + 0x610, carried);
        w32(o.animation + 0x614, o.node);
        w32(o.animation + 0x618, o.layer);
        w32(o.animation + 0x628, 2);
        if (o.kind == kHangs) { w32(o.node + 0x1C, hero); w8(o.node + 0x64, 1); }
        o.chain = room(0x200);
        w32(o.chain + 0x110, o.node);
        sameMatrix(o.chain + 0x120, o.node + 0xB0);
        o.two = room(0x200);
        w8(o.two + 0xC2, 1);
        o.gun = room(0x200);                                     /* something in its hand */
        w32(o.gun, cars);
        w32(o.gun + 0x1C, o.node);
        if (o.kind == kLamp) { const Addr lamp = room(0x200); w32(lamp, table(0, 0, 0x002DE758)); w32(o.gun + 0x110, lamp); }      /* (of a class nobody knows) */
    }
    double now = 1440.0 * (100 + rnd(100000));
    int32_t ticks = (int32_t)now;
    const double from = now;
    int most = 0, pictures = 0, counted = 0, crowded = 0, sinceLong = 9;
    double sum = 0, longest = 0;
    while (now - from < 1440.0 * 12) {
        const double dt = (!uneven ? 1.0f : rnd(50) ? rndf(0.75f, 1.25f) : 3.0f) * 1440.0 / rate;
        now += dt;
        const int32_t last = ticks;
        ticks = (int32_t)now;
        const float seconds = (float)(dt / 1440.0);
        if (dt > longest) longest = dt;
        sinceLong = uneven && dt > 2 * 1440.0 / rate ? 0 : sinceLong + 1;
        w32(kClockAt + 4, (uint32_t)ticks);
        wf(kClockAt + 8, seconds);
        pictures++;
        const bool settledDown = now - from > 1440.0 * 1.0;      /* (all start as seen) */
        int here = 0;
        for (One& o : all) {
            if (settledDown && o.kind == kUnseen) check(last - o.posed <= 50 || dt > 48, "what runs before the poses reads one that is too old", rate, last - o.posed);
            if (o.kind == kBlends) w32(o.layer + 0x1C, (uint32_t)ticks + 100);
            wf(o.node + 0xE0, rf(o.node + 0xE0) + (o.kind == kSlow ? 0.0f : 400.0f * seconds));
            if (o.kind == kNear) wf(o.node + 0xE0, 300.0f);
            w32(o.node + 0xF0, r32(o.node + 0xF0) + 1);
            const uint32_t newer = r32(o.node + 0x188);
            o.real += seconds;
            if (pose_leave(&c, o.animation, o.node)) {
                check(o.kind == kUnseen || o.kind == kSlow || o.kind == kArmed, "left out, but must not be", rate, o.kind);
                check(r32(o.node + 0x188) == newer && (int32_t)r32(o.node + 0x190 + 96 * newer + 0x44) == o.posed, "another pose, or another time", rate, newer);
                check(fabsf(rf(o.node + 0x190 + 96 * newer + 48) - rf(o.node + 0xE0)) < 0.1f, "the pose did not go along", rate, 0);
                continue;
            }
            /* the job is written: its steps run */
            const uint32_t was = r32(o.two + 0x150), kept = pose_step_before(o.two, 0x0002ECE0);
            w32(o.two + 0x150, rnd(2));                          /* (the number of the picture) */
            pose_step_after(o.two, 0x0002ECE0, kept);
            check(r32(o.two + 0x150) == 1 - was, "two states not changed over", rate, was);
            const uint32_t before = pose_step_before(o.chain, 0x0003D130);
            const float moved = rf(o.node + 0xE0) - rf(o.chain + 0x120 + 48);
            check(moved * moved <= seconds * seconds * 3240000.0f, "a chain jumps along", rate, moved);
            wf(o.chain + 0xF4, seconds);
            sameMatrix(o.chain + 0x120, o.node + 0xB0);
            pose_step_after(o.chain, 0x0003D130, before);
            o.told += rf(o.chain + 0xF4);
            check(fabs(o.told - o.real) < 0.001 + o.real * 1e-5, "a chain has lost time", rate, o.told - o.real);
            w8(o.animation + 0x694, 1);
            sameMatrix(o.node + 0x190 + 96 * (1 - newer), o.node + 0xB0);
            w32(o.node + 0x190 + 96 * (1 - newer) + 0x44, (uint32_t)ticks);
            sameMatrix(r32(o.node + 0xF8), o.node + 0xB0);
            w32(o.node + 0x188, 1 - newer);
            w32(o.node + 0x250, r32(o.node + 0xF0));
            pose_made(o.animation, o.node);
            w8(o.animation + 0x694, 0);
            if (settledDown) o.poses++;
            o.posed = ticks;
            here += o.kind == kUnseen;
        }
        if (settledDown) { counted++; sum += here; if (here > most) most = here; crowded += here > 48 && sinceLong > 2; }      /* (after a long picture all are due: that is right) */
        pose_view();
        for (One& o : all) {
            if (o.kind == kSeen) pose_seen(o.node, VIEW_PICTURE);
            if (o.kind == kAsked) pose_asked(o.node, 3, rnd(2) ? POSE_CHILD : POSE_EFFECT);
            if (o.kind == kUnseen) pose_asked(o.node, -1, POSE_CHILD);      /* (the node itself: that is nobody's joint) */
            if (o.kind >= kArmed) pose_asked(o.node, 2, POSE_CHILD, o.gun);
            if (o.kind == kSeenGun) pose_seen(o.gun, VIEW_PICTURE);
            if (o.kind == kGunEffect) pose_asked(o.gun, 0, POSE_EFFECT);
        }
    }
    double unseen = 0;
    for (const One& o : all) {
        if (o.kind == kUnseen) unseen += o.poses / 64.0;
        else if (o.kind != kSlow && o.kind != kArmed) check(o.poses == counted, "must have a pose in every picture", rate, o.kind);
    }
    if (rate <= 30 && !uneven) check(unseen == counted, "at 30 and below every picture has its pose", rate, unseen);
    if (rate >= 60) check(unseen < 0.72 * counted, "too few are left out", rate, unseen / counted);
    const double average = sum / counted;
    if (rate >= 60 && !uneven) check(most <= 64 * 0.75, "all in one picture", rate, most);
    if (rate >= 120) check(crowded <= counted * 3 / 100, "often nearly all in one picture", rate, crowded);
    printf("%4.0f a second%s: in no view %5.1f poses a second (%3.0f %% left out); of 64 people %4.1f a picture, at most %d, more than 48 in %d of %d; longest picture %.1f ms\n", rate, uneven ? ", uneven" : "        ",
           unseen / 11.0, 100.0 - 100.0 * unseen / counted, average, most, crowded, counted, longest / 1.44);
}

/* no view asked: nobody is known to be out of sight, and nobody is left out */
static void noViews()
{
    clearArena();
    ppu_context c;
    cleanContext(&c);
    const Addr hero = person(1, 0, 0, 0), node = person(4, 9000, 0, 0), animation = room(0x700);
    w32(kHeroAt, hero);
    w32(node, table(0x002ACC78, 0x00284BC8));
    w32(animation + 0x610, room(32));
    w32(animation + 0x628, 2);
    for (int i = 0; i < 2000; i++) {
        w32(kClockAt + 4, 5000000 + 10 * i);
        wf(kClockAt + 8, 10 / 1440.0f);
        check(!pose_leave(&c, animation, node), "left out though no view has asked", 144, i);
        w8(animation + 0x694, 1);
        w32(node + 0x190 + 96 * r32(node + 0x188) + 0x44, r32(kClockAt + 4));
        pose_made(animation, node);
    }
}

/* ---- how fast a joint goes ---- */
/* A joint goes round its node at an even speed. What 00286658 says about it, at the place where it is: in every picture the way between the last two poses
 * over their time, so a chord of the circle, never more than the speed itself and hardly less. Pushed: 00202068 has moved the character and written the time. */
static void speeds(double rate, bool pushed)
{
    clearArena();
    ppu_context c;
    cleanContext(&c);
    const Addr people = table(0x002ACC78, 0x00284BC8), carried = room(32), skeleton = room(0x100), hero = person(1, 0, 0, 0), node = person(1, 9000, 500, 100), animation = room(0x700);
    const Addr layer = room(0x40), out = room(64);
    w32(kHeroAt, hero);
    w32(node, people);
    w32(node + 0x160, animation);
    w32(animation + 0x610, carried);
    w32(carried, skeleton);
    w32(skeleton + 0x44, 0x50);
    w3(skeleton + 0x50, 1, 0, 0); w3(skeleton + 0x60, 0, 1, 0); w3(skeleton + 0x70, 0, 0, 1);
    w32(animation + 0x614, node);
    w32(animation + 0x618, layer);
    w32(animation + 0x628, 2);
    const double turnsBy = 8.0, reach = 60.0, speed = turnsBy * reach;                  /* 4.8 m/s */
    double now = 1440.0 * 100, least = 1e9, most = 0;
    int left = 0;
    for (int picture = 0; picture < (int)(rate * 4); picture++) {
        const double dt = 1440.0 / rate;
        now += dt;
        const int32_t ticks = (int32_t)now;
        w32(kClockAt + 4, (uint32_t)ticks);
        wf(kClockAt + 8, (float)(dt / 1440.0));
        turned(node + 0xB0, rf(node + 0xE0) + (float)(300 / rate), 500, 100);           /* (and turns wildly: the joint's way is told in the node's space) */
        w32(node + 0xF0, r32(node + 0xF0) + 1);
        const bool none = pose_leave(&c, animation, node);
        if (!none) {
            const uint32_t next = 1 - r32(node + 0x188);
            const Addr pose = node + 0x190 + 96 * next, joint = r32(pose + 0x48);
            const float x = (float)(reach * cos(turnsBy * ticks / 1440.0)), y = (float)(reach * sin(turnsBy * ticks / 1440.0));
            sameMatrix(pose, node + 0xB0);
            w32(pose + 0x40, r32(node + 0xF0));
            w32(pose + 0x44, (uint32_t)ticks);
            for (int k = 0; k < 3; k++) for (int i = 0; i < 4; i++) wf(joint + 16 * k + 4 * i, rf(node + 0xB0 + 16 * k + 4 * i));
            for (int i = 0; i < 3; i++) wf(joint + 48 + 4 * i, rf(node + 0xE0 + 4 * i) + x * rf(node + 0xB0 + 4 * i) + y * rf(node + 0xC0 + 4 * i));
            wf(joint + 60, 1);
            sameMatrix(r32(node + 0xF8), node + 0xB0);
            sameMatrix(r32(node + 0xF8) + 64, joint);
            w32(node + 0x188, next);
            w32(node + 0x250, r32(node + 0xF0));
            w8(animation + 0x694, 1);
            pose_made(animation, node);
            w8(animation + 0x694, 0);
        }
        left += none;
        if (pushed && none && rnd(3) == 0) w32(node + 0x190 + 96 * r32(node + 0x188) + 0x44, (uint32_t)ticks);
        if (picture > 2) {
            c.gpr[3] = out; c.gpr[4] = node; c.gpr[5] = 0;
            if (pushed) object_get_motion(&c);                   /* (knows of the push; the game's own does not) */
            else func_00286658(&c);
            const Addr joint = r32(node + 0x190 + 96 * r32(node + 0x188) + 0x48);
            double v2 = 0;
            for (int i = 0; i < 3; i++) {
                double v = rf(out + 48 + 4 * i);
                for (int k = 0; k < 3; k++) v += (double)rf(out + 16 * k + 4 * i) * rf(joint + 48 + 4 * k);
                v2 += v * v;
            }
            const double told = sqrt(v2) / speed;
            if (told < least) least = told;
            if (told > most) most = told;
        }
        pose_view();
    }
    check(most < 1.03, "a joint is said to go too fast", rate, most);
    check(least > 0.95, "a joint is said to go too slowly", rate, least);
    printf("%4.0f a second%s: %3.0f %% left out; a joint's speed is told as %.3f to %.3f of what it is\n", rate, pushed ? ", pushed" : "        ", 100.0 * left / (rate * 4), least, most);
}

/* ---- far away ---- */
enum { kFarJointsHere = 5 };
/* where a joint is in the space of its node: round it at an even speed */
static void onCircle(double ticks, int joint, double* x, double* y) { const double a = 8.0 * ticks / 1440.0 + joint; *x = (20 + 10 * joint) * cos(a); *y = (20 + 10 * joint) * sin(a); }
static double shownAt(Addr matrix, Addr base, double* x, double* y)
{
    double d[3];
    for (int i = 0; i < 3; i++) d[i] = (double)rf(matrix + 48 + 4 * i) - rf(base + 48 + 4 * i);
    *x = d[0] * rf(base) + d[1] * rf(base + 4) + d[2] * rf(base + 8);
    *y = d[0] * rf(base + 16) + d[1] * rf(base + 20) + d[2] * rf(base + 24);
    return d[0] * rf(base + 32) + d[1] * rf(base + 36) + d[2] * rf(base + 40);
}
static void farJob(Addr node, int32_t ticks)
{
    const uint32_t next = 1 - r32(node + 0x188);
    const Addr pose = node + 0x190 + 96 * next, sets[2] = {r32(pose + 0x48), r32(node + 0xF8) + 64};
    sameMatrix(pose, node + 0xB0);
    sameMatrix(r32(node + 0xF8), node + 0xB0);
    w32(pose + 0x40, r32(node + 0xF0));
    w32(pose + 0x44, (uint32_t)ticks);
    w32(node + 0x250, r32(node + 0xF0));
    w32(node + 0x188, next);
    for (Addr set : sets) for (int j = 0; j < kFarJointsHere; j++) {
        double x, y;
        onCircle(ticks, j, &x, &y);
        for (int i = 0; i < 12; i++) wf(set + 64 * j + 4 * i, rf(node + 0xB0 + 4 * i));
        for (int i = 0; i < 3; i++) wf(set + 64 * j + 48 + 4 * i, (float)(rf(node + 0xE0 + 4 * i) + x * rf(node + 0xB0 + 4 * i) + y * rf(node + 0xC0 + 4 * i)));
        wf(set + 64 * j + 60, 1);
    }
}
/* ---- cameras, and what hangs on people ----
 * A crowd in a plane, a camera that goes and turns, is cut to somewhere else (told in time, or only when the poses are made already), a shadow's view with a
 * wider space; on everybody the things the game hangs on them, which ask for their joints in every picture; and now and then somebody whom an effect asks for.
 * The truth is where a joint is when every pose is made (onCircle). Who is in a picture, or whose light shines into it, has that one, always. Whoever is not:
 * a joint read by anybody is never older than 1/30 s, and at the right place with its node. */
struct Cone {
    double x, y, turn, wide;                                     /* half the angle it sees */
    bool sees(double px, double py, double radius) const         /* as 00337878 does it: behind no plane by more than the radius */
    {
        const double dx = px - x, dy = py - y, ahead = dx * cos(turn) + dy * sin(turn), side = dy * cos(turn) - dx * sin(turn);
        return ahead >= -radius && ahead * sin(wide) - side * cos(wide) >= -radius && ahead * sin(wide) + side * cos(wide) >= -radius;
    }
};
enum { kCamPeople = 48, kThings = 9 };
enum { kFoot, kStun, kSign, kNear3, kPlace, kSound, kTarget, kGun, kStrange };
struct Walker {
    Addr node, animation, thing[kThings], flash;                 /* flash: the light on the gun */
    double x, y, vx, vy, lit[2];                                 /* the stun light's and the flash's last change */
    int32_t askedAt, keptAt; bool strange, armed;            /* keptAt: when a rule last asked for its pose in every picture */
};
static Addr thingOf(uint32_t kind, Addr on)
{
    const Addr t = room(0x200), form = room(0x160);
    w32(form, kind);
    w32(t + 0x14, form);
    w32(t + 0x1C, on);
    w3(t + 0xB0, 1, 0, 0); w3(t + 0xC0, 0, 1, 0); w3(t + 0xD0, 0, 0, 1);
    return t;
}
static void lightUp(Addr light, bool on) { w3(light + 0x1D0, on ? 0.2f : 0.0f, on ? 0.4f : 0.0f, 0); }
static void light(Addr light, uint32_t kind, float reach)
{
    const Addr form = r32(light + 0x14);
    w32(form + 0xC4, kind);
    if (kind == 3) w3(form + 0x140, reach, 0, 0); else wf(form + 0x94, reach);
}
static void cameras(double rate, bool uneven)
{
    static Walker all[kCamPeople];
    clearArena();
    ppu_context c;
    cleanContext(&c);
    const Addr people = table(0x002ACC78, 0x00284BC8), things = table(0x00354780, 0x00284BC8), strange = table(0x00354780, 0, 0x002DE758), carried = room(32), hero = person(1, 0, 0, 0);
    const Addr view = room(0xA00), shadow = room(0xA00);
    w32(kHeroAt, hero);
    for (Walker& o : all) {
        o = Walker{};
        o.x = rndf(-9000, 9000); o.y = rndf(-9000, 9000);
        const double way = rndf(0, 6.28f), fast = rnd(3) ? rndf(0, 800) : 0;
        o.vx = fast * cos(way); o.vy = fast * sin(way);
        for (;;) {
            o.node = person(kFarJointsHere, (float)o.x, (float)o.y, 0);
            bool taken = false;
            for (const Walker* k = all; k < &o; k++) taken |= (k->node >> 4) * 2654435761u >> 23 == (o.node >> 4) * 2654435761u >> 23;
            if (!taken) break;
        }
        o.animation = room(0x700);
        w32(o.node, people);
        w32(o.animation + 0x610, carried);
        w32(o.animation + 0x614, o.node);
        w32(o.animation + 0x618, room(0x40));
        w32(o.animation + 0x628, 2);
        o.strange = !rnd(16);
        o.armed = !rnd(4);
        const uint32_t kinds[kThings] = {69, 69, 78, 105, 3, 130, 112, 37, 116};
        for (int k = 0; k < kThings; k++) { o.thing[k] = thingOf(kinds[k], o.node); w32(o.thing[k], k == kStrange ? strange : things); }
        light(o.thing[kFoot], 1, 40.0f); lightUp(o.thing[kFoot], true);
        light(o.thing[kStun], 3, 500.0f);
        o.flash = thingOf(69, o.thing[kGun]);
        const Addr bullets = thingOf(105, o.thing[kGun]);
        light(o.flash, 2, 800.0f); lightUp(o.flash, true);
        w8(o.flash + 0x58, 1);
        w32(o.thing[kGun] + 0x110, bullets);
        w32(bullets + 0x20, o.flash);
        o.askedAt = o.keptAt = -100000;
        o.lit[0] = o.lit[1] = -100000;
    }
    double now = 1440.0 * (100 + rnd(100000)), oldest = 0, off = 0;
    const double from = now;
    Cone eye = {0, -400, 1.0, 0.6};
    int counted = 0, outside = 0, left = 0, nobodys = 0, nobodysLeft = 0, seen = 0, lights = 0, cuts[2] = {}, late = 0;
    while (now - from < 1440.0 * 40) {
        const double dt = (!uneven ? 1.0 : rnd(50) ? (double)rndf(0.75f, 1.25f) : 3.0) * 1440.0 / rate, since = (now - from) / 1440.0;
        now += dt;
        const int32_t ticks = (int32_t)now;
        const float seconds = (float)(dt / 1440.0);
        w32(kClockAt + 4, (uint32_t)ticks);
        wf(kClockAt + 8, seconds);
        /* the camera: up to 600 degrees a second, 10 degrees a picture */
        const double most = 10.4 * seconds < 0.18 ? 10.4 * seconds : 0.18;
        double turn = most * sin(since * 1.7) * (fmod(since, 5.0) < 2.5 ? 1.0 : 0.1);
        Cone next = {eye.x + 1000 * seconds * cos(since), eye.y + 1000 * seconds * sin(since), eye.turn + turn, eye.wide};
        const bool cut = !rnd((uint32_t)(rate * 4)), told = cut && rnd(2);
        if (cut) { next.x = rndf(-6000, 6000); next.y = rndf(-6000, 6000); next.turn = rndf(0, 6.28f); cuts[told]++; }
        if (told) w32(view + 0x930, 1);
        turned(hero + 0xB0, (float)(next.x + 400 * cos(next.turn)), (float)(next.y + 400 * sin(next.turn)), 0);
        const bool steady = since > 1.0;
        for (Walker& o : all) {
            o.x += o.vx * seconds; o.y += o.vy * seconds;
            if (fabs(o.x) > 9500) o.vx = -o.vx;
            if (fabs(o.y) > 9500) o.vy = -o.vy;
            turned(o.node + 0xB0, (float)o.x, (float)o.y, 0);
            w32(o.node + 0xF0, r32(o.node + 0xF0) + 1);
            const bool none = pose_leave(&c, o.animation, o.node);
            if (!none) {
                farJob(o.node, ticks);
                w8(o.animation + 0x694, 1);
                pose_made(o.animation, o.node);
                w8(o.animation + 0x694, 0);
                pose_ready(o.node);
            }
            if (steady) left += none;
            /* whom no rule keeps: not seen, near or asked for in 1/4 s (and a picture), no cut just told. Of their poses only the age may ask for one. */
            if (hypot(o.x - rf(hero + 0xE0), o.y - rf(hero + 0xE4)) < 1500.0 || o.strange || told) { if (o.strange) o.keptAt = ticks; }
            else if (steady && ticks - o.keptAt > 360 + 1.5 * dt) { nobodys++; nobodysLeft += none; }
            check(!(none && o.strange), "left out, though something may show anywhere", rate, 0);
            check(!(none && ticks - o.askedAt <= 300), "left out, though an effect asked", rate, ticks - o.askedAt);
            /* its lights: the one of being stunned, and that of the gun's shots */
            if (!rnd((uint32_t)rate)) { const bool on = rnd(2) != 0; if (on) o.lit[0] = now; lightUp(o.thing[kStun], on); }
            if (o.armed && !rnd((uint32_t)rate)) { const bool on = rnd(2) != 0; if (on) o.lit[1] = now; w8(o.flash + 0x58, !on); }
            for (int k = 0; k < kThings; k++) if ((k != kStrange || o.strange) && (k != kGun || o.armed)) pose_asked(o.node, k % kFarJointsHere, POSE_CHILD, o.thing[k]);
            /* whoever reads a joint: how old is what stands there? */
            const Addr base = r32(o.node + 0xF8), pose = o.node + 0x190 + 96 * r32(o.node + 0x188);
            for (int j = 0; j < kFarJointsHere; j++) {
                double x, y, x2, y2, tx, ty;
                const double z = shownAt(base + 64 + 64 * j, base, &x, &y), speed = 8.0 * (20 + 10 * j);
                shownAt(r32(pose + 0x48) + 64 * j, pose, &x2, &y2);
                onCircle(ticks, j, &tx, &ty);
                const double wrong = hypot(x - tx, y - ty);
                check(fabs(z) < 0.1 && hypot(x - x2, y - y2) < 0.1, "the two sets differ", rate, z);
                check(!memcmp(vm_base + base, vm_base + o.node + 0xB0, 64), "the joints are not at the node's place", rate, 0);
                check(wrong <= speed * 50 / 1440.0 + 0.1, "a joint older than 1/30 s", rate, wrong / speed * 1000);
                if (steady && wrong / speed > oldest) oldest = wrong / speed;
            }
        }
        /* what is drawn */
        eye = next;
        const Cone sun = {eye.x - 1500 * cos(eye.turn), eye.y - 1500 * sin(eye.turn), eye.turn, 0.9};
        for (int which = 0; which < 2; which++) {
            const bool picture = which == 1;
            if (!picture && fmod(since, 4.0) < 2.0) continue;    /* (no sun: its view is so wide that it has whoever could shine into the picture) */
            const Cone& space = picture ? eye : sun;
            pose_view(picture ? view : shadow, picture);
            for (Walker& o : all) {
                const double d = hypot(o.x - eye.x, o.y - eye.y);
                const bool has = space.sees(o.x, o.y, 100);
                double x, y, tx, ty, lx, ly;
                shownAt(r32(o.node + 0xF8) + 64 + 64 * 4, r32(o.node + 0xF8), &x, &y);
                onCircle(ticks, 4, &tx, &ty);
                const double wrong = hypot(x - tx, y - ty);
                if (picture && steady) { counted++; outside += !has; seen += has; }
                if (picture && has && steady) {
                    if (cut && !told) { late += wrong > 0.1; if (wrong > off) off = wrong; }
                    else check(wrong < 0.1, "somebody in the picture has an old pose", rate, wrong);
                }
                /* its lights, one after the other */
                const struct { int joint; double reach, lit; bool on; } shines[3] = {{kFoot, 40, -1e9, true}, {kStun, 500, o.lit[0], r32(o.thing[kStun] + 0x1D0) != 0},
                                                                                     {kGun % kFarJointsHere, 800, o.lit[1], o.armed && !r8(o.flash + 0x58)}};
                for (const auto& s : shines) {
                    if (!picture || !steady || !s.on || s.lit == now || (cut && !told)) continue;       /* (just lit: nobody knew) */
                    shownAt(r32(o.node + 0xF8) + 64 + 64 * s.joint, r32(o.node + 0xF8), &lx, &ly);
                    const Addr at = r32(o.node + 0xF8) + 64 + 64 * s.joint + 48;
                    if (!space.sees(rf(at), rf(at + 4), s.reach)) continue;
                    lights++;
                    onCircle(ticks, s.joint, &tx, &ty);
                    check(hypot(lx - tx, ly - ty) < 0.1, "a light that shines into the picture is at an old place", rate, s.joint);
                }
                if (has || (picture && space.sees(o.x, o.y, 100 + (pose_margin(o.node, (float)d))))) o.keptAt = ticks;
                if (has) pose_seen(o.node, picture ? VIEW_PICTURE : VIEW_SHADOW, (float)(d * d));
                else if (picture) {
                    const float margin = pose_margin(o.node, (float)d);
                    if (margin > 0 && space.sees(o.x, o.y, 100 + margin)) pose_seen(o.node, VIEW_NEAR, (float)(d * d));
                }
                if (picture && !rnd((uint32_t)(rate * 8))) { pose_asked(o.node, 1, POSE_EFFECT); o.askedAt = o.keptAt = ticks; }
            }
        }
        w32(view + 0x930, 0);                                    /* (it is drawn) */
    }
    if (rate <= 30 && !uneven) check(!left, "at 30 and below every picture has its pose", rate, left);
    /* a pose may be 50 ticks old: so many pictures go by for one that is made */
    const double each = floor(50.0 / (1440.0 / rate) + 1e-9), most = each > 1 ? 1 - 1 / each : 0;
    if (!uneven && rate >= 60) check(nobodysLeft > 0.9 * most * nobodys, "too few are left out of those whom no rule keeps", rate, (double)nobodysLeft / nobodys);
    check(pose_margin(hero, 100) < 0, "somebody who is none of these people", rate, 0);
    printf("%4.0f a second%s: %2.0f %% of the people outside of the picture; poses left out: %2.0f %% of all, %2.0f %% of theirs, %2.0f of %2.0f %% where no rule keeps them; %d times in the picture and %d lights in it, none with an old pose; "
           "a joint %.1f ms old at most; cuts %d told, %d not: %d with a pose of before, %.1f cm at most\n", rate, uneven ? ", uneven" : "        ", 100.0 * outside / counted, 100.0 * left / counted,
           100.0 * left / outside, nobodys ? 100.0 * nobodysLeft / nobodys : 0.0, 100.0 * most, seen, lights, oldest * 1000, cuts[1], cuts[0], late, off);
}

struct FarOne { Addr node, animation, layer; int kind, poses; double x[kFarJointsHere], y[kFarJointsHere]; bool shown; };
enum { kFar30, kFar15, kFarNear, kFarHero, kFarEffect, kFarBlends, kFarComes, kFarHides, kFarKinds };
static void farAway(double rate, bool uneven)
{
    enum { kMany = 64 };
    static FarOne all[kMany];
    clearArena();
    ppu_context c;
    cleanContext(&c);
    const Addr people = table(0x002ACC78, 0x00284BC8), carried = room(32), skeleton = room(0x200), hero = person(1, 0, 0, 0), out = room(64);
    w32(kHeroAt, hero);
    w32(carried, skeleton);
    w32(skeleton + 0x44, 0x50);
    for (int j = 0; j < kFarJointsHere; j++) { w3(skeleton + 0x50 + 48 * j, 1, 0, 0); w3(skeleton + 0x60 + 48 * j, 0, 1, 0); w3(skeleton + 0x70 + 48 * j, 0, 0, 1); }
    for (int i = 0; i < kMany; i++) {
        FarOne& o = all[i];
        o = FarOne{};
        o.kind = i < 24 ? kFar30 : i < 48 ? kFar15 : i % kFarKinds;
        for (;;) {
            o.node = person(kFarJointsHere, o.kind == kFarHero ? 2000.0f : 6000.0f + 10.0f * (float)i, 100, 0);
            bool taken = false;
            for (int k = 0; k < i; k++) taken |= (all[k].node >> 4) * 2654435761u >> 23 == (o.node >> 4) * 2654435761u >> 23;
            if (!taken) break;
        }
        o.animation = room(0x700);
        o.layer = room(0x40);
        w32(o.node, people);
        w32(o.node + 0x160, o.animation);
        w32(o.animation + 0x610, carried);
        w32(o.animation + 0x614, o.node);
        w32(o.animation + 0x618, o.layer);
        w32(o.animation + 0x628, 2);
    }
    double now = 1440.0 * (100 + rnd(100000)), longAt = 0, least = 1e9, most = 0, jump = 0, off = 0, jumpBack = 0;
    int counted = 0, mostAtOnce = 0, lefts = 0;
    const double from = now;
    while (now - from < 1440.0 * 8) {
        const bool tooLong = uneven && !rnd(50);
        const double dt = (!uneven ? 1.0 : tooLong ? 3.0 : (double)rndf(0.75f, 1.25f)) * 1440.0 / rate, since = (now - from) / 1440.0;
        if (tooLong) longAt = now + dt;
        now += dt;
        const int32_t ticks = (int32_t)now, before = (int32_t)(now - dt);
        w32(kClockAt + 4, (uint32_t)ticks);
        wf(kClockAt + 8, (float)(dt / 1440.0));
        const bool steady = since > 1.0, even = steady && now - longAt > 300;      /* (a long picture shows by itself) */
        counted += steady;
        int here = 0;
        for (FarOne& o : all) {
            const float place = rf(o.node + 0xE0) + (o.kind == kFarHero ? 0.0f : (float)(300 * dt / 1440.0));
            turned(o.node + 0xB0, place, 100, 0);
            w32(o.node + 0xF0, r32(o.node + 0xF0) + 1);
            if (o.kind == kFarBlends) w32(o.layer + 0x1C, (uint32_t)ticks + 100);
            const bool left = pose_leave(&c, o.animation, o.node);
            if (!left) {
                farJob(o.node, ticks);
                w8(o.animation + 0x694, 1);
                pose_made(o.animation, o.node);
                w8(o.animation + 0x694, 0);
                pose_ready(o.node);
                if (steady) o.poses++;
                here += o.kind <= kFar15;
            } else {
                lefts++;
                check(o.kind <= kFar15 || o.kind == kFarComes || o.kind == kFarHides, "far: left out, but must not be", rate, o.kind);
                if (rate <= 30 && since > 2.0) check(false, "far: left out at a low rate", rate, o.kind);
            }
            const Addr pose = o.node + 0x190 + 96 * r32(o.node + 0x188), sets[2] = {r32(pose + 0x48), r32(o.node + 0xF8) + 64};
            check(r32(pose + 0x40) == r32(o.node + 0xF0) && !memcmp(vm_base + pose, vm_base + o.node + 0xB0, 64), "far: the pose is not at the node's place", rate, o.kind);
            const bool hidden = o.kind == kFarHides && fmod(since, 2.0) > 1.0;
            const double lag = o.kind == kFar15 ? 2.0 / 15 : 2.0 / 30;
            for (int j = 0; j < kFarJointsHere; j++) {
                double x, y, x2, y2, tx, ty;
                const double z = shownAt(sets[0] + 64 * j, pose, &x, &y);
                shownAt(sets[1] + 64 * j, r32(o.node + 0xF8), &x2, &y2);
                onCircle(ticks, j, &tx, &ty);
                const double wrong = hypot(x - tx, y - ty), speed = 8.0 * (20 + 10 * j);
                if (!hidden) check(hypot(x - x2, y - y2) < 0.1 && fabs(z) < 0.1, "far: the two sets differ", rate, hypot(x - x2, y - y2));
                check(wrong < speed * (lag + dt / 1440.0 * 1.1) + 0.1, "far: too old", rate, wrong / speed);
                if (steady && wrong > off && o.kind <= kFar15) off = wrong;
                if (o.kind == kFarNear || o.kind == kFarHero || o.kind == kFarEffect || o.kind == kFarBlends) check(wrong < 0.1, "far: touched, but must not be", rate, o.kind);
                if (o.kind == kFarComes && fmod(since, 2.0) > 1.15) check(wrong < 0.1, "far: not back at its own pose", rate, wrong);
                if (o.shown && steady && !hidden) {
                    const double step = hypot(x - o.x[j], y - o.y[j]) / (speed * (ticks - before) / 1440.0);
                    if (o.kind <= kFar15 && even && step > jump) jump = step;
                    if (o.kind == kFarComes) {
                        const double extra = hypot(x - o.x[j], y - o.y[j]) - speed * (ticks - before) / 1440.0;
                        if (extra > jumpBack) jumpBack = extra;
                    }
                }
                o.x[j] = x; o.y[j] = y;
            }
            o.shown = true;
            if (steady && o.kind <= kFar15) {
                const int joint = (int)rnd(kFarJointsHere);
                c.gpr[3] = out; c.gpr[4] = o.node; c.gpr[5] = (uint32_t)joint;
                func_00286658(&c);
                double v2 = 0;
                for (int i = 0; i < 3; i++) {
                    double v = rf(out + 48 + 4 * i);
                    for (int k = 0; k < 3; k++) v += (double)rf(out + 16 * k + 4 * i) * rf(sets[0] + 64 * joint + 48 + 4 * k);
                    v2 += v * v;
                }
                const double told = sqrt(v2) / (8.0 * (20 + 10 * joint));
                if (even && told < least) least = told;
                if (even && told > most) most = told;
            }
        }
        if (steady && here > mostAtOnce) mostAtOnce = here;
        pose_view();
        for (FarOne& o : all) {
            const float distance = o.kind == kFar15 ? 15000.0f : o.kind == kFarNear ? 3000.0f : o.kind == kFarComes && fmod(since, 2.0) > 1.0 ? 1000.0f : 6000.0f;
            if (o.kind == kFarHides && fmod(since, 2.0) > 1.0) continue;
            pose_seen(o.node, VIEW_PICTURE, distance * distance);
            if (rnd(2)) pose_seen(o.node, VIEW_PICTURE, 1.0e9f);          /* (another view, from farther away) */
            if (o.kind == kFarEffect) pose_asked(o.node, 1, POSE_EFFECT);
        }
    }
    double at30 = 0, at15 = 0;
    for (const FarOne& o : all) { if (o.kind == kFar30) at30 += o.poses; if (o.kind == kFar15) at15 += o.poses; }
    int many[2] = {};
    for (const FarOne& o : all) if (o.kind <= kFar15) many[o.kind]++;
    at30 /= many[0] * 7.0; at15 /= many[1] * 7.0;
    if (rate >= 60 && !uneven) {
        check(at30 < 31 && at15 < 16, "far: too many poses", rate, at30 + at15);
        check(least > 0.9 && most < 1.1, "far: a joint's speed is told wrong", rate, least < 0.9 ? least : most);
        check(jump < 1.1, "far: not even", rate, jump);
    }
    if (rate >= 120 && !uneven) check(mostAtOnce <= (many[0] + many[1]) * 3 / 4, "far: all in one picture", rate, mostAtOnce);
    printf("%4.0f a second%s: far %4.1f and %4.1f poses a second, at most %2d of %d in one picture; a step %.2f of an even one at most, joints' speed told as %.2f to %.2f, %4.1f cm behind (of a joint at 4.8 m/s); "
           "on the way back %.1f cm more in one picture\n", rate, uneven ? ", uneven" : "        ", at30, at15, mostAtOnce, many[0] + many[1], jump, least, most, off, jumpBack);
}

/* what a pose between two costs, for 60 joints of both kinds: the middle one of all (this runs beside other work) */
static int byTicks(const void* a, const void* b) { const uint32_t x = *(const uint32_t*)a, y = *(const uint32_t*)b; return x < y ? -1 : x > y; }
static void farCost()
{
    clearArena();
    ppu_context c;
    cleanContext(&c);
    const Addr people = table(0x002ACC78, 0x00284BC8), carried = room(32), hero = person(1, 0, 0, 0), node = person(60, 9000, 0, 0), animation = room(0x700);
    w32(kHeroAt, hero);
    w32(node, people);
    w32(animation + 0x610, carried);
    w32(animation + 0x614, node);
    w32(animation + 0x618, room(0x40));
    w32(animation + 0x628, 2);
    static uint32_t between[20000], taken[20000];
    int betweens = 0, takens = 0;
    for (int i = 0; i < 20000; i++) {
        const uint32_t ticks = 5000000 + 10 * (uint32_t)i;
        w32(kClockAt + 4, ticks);
        wf(kClockAt + 8, 10 / 1440.0f);
        turned(node + 0xB0, 9000, (float)(i % 1000), 0);
        w32(node + 0xF0, r32(node + 0xF0) + 1);
        const uint64_t a = __rdtsc();
        const bool left = pose_leave(&c, animation, node);
        const uint64_t b = __rdtsc();
        if (left) between[betweens++] = (uint32_t)(b - a);
        else {
            const uint32_t next = 1 - r32(node + 0x188);
            const Addr pose = node + 0x190 + 96 * next;
            sameMatrix(pose, node + 0xB0);
            sameMatrix(r32(node + 0xF8), node + 0xB0);
            w32(pose + 0x44, ticks);
            w32(node + 0x188, next);
            w8(animation + 0x694, 1);
            pose_made(animation, node);
            w8(animation + 0x694, 0);
            const uint64_t d = __rdtsc();
            pose_ready(node);
            taken[takens++] = (uint32_t)(__rdtsc() - d);
        }
        pose_view();
        pose_seen(node, VIEW_PICTURE, 6.0e3f * 6.0e3f);
    }
    qsort(between, (size_t)betweens, 4, byTicks);
    qsort(taken, (size_t)takens, 4, byTicks);
    printf("60 joints of both kinds: a picture between two poses %u ticks, taking over a new pose %u (%d and %d times)\n", between[betweens / 2], taken[takens / 2], betweens, takens);
}

/* PS3_PC_FAR_POSES=2: everybody has a pose in every picture, nothing of the game's is written, and the report comes */
static void onlyLooks()
{
    clearArena();
    ppu_context c;
    cleanContext(&c);
    g_poseRate = 2;
    const Addr people = table(0x002ACC78, 0x00284BC8), carried = room(32), hero = person(1, 0, 0, 0), animation = room(0x700);
    const Addr node = person(kFarJointsHere, 9000, 0, 0);
    w32(kHeroAt, hero);
    w32(node, people);
    w32(animation + 0x610, carried);
    w32(animation + 0x614, node);
    w32(animation + 0x618, room(0x40));
    w32(animation + 0x628, 2);
    static uint8_t kept[0x20000];
    const uint32_t bytes = s_next - kArena < sizeof kept ? s_next - kArena : (uint32_t)sizeof kept;
    for (int i = 0; i < 144 * 45; i++) {
        const int32_t ticks = 5000000 + 10 * i;
        w32(kClockAt + 4, (uint32_t)ticks);
        wf(kClockAt + 8, 10 / 1440.0f);
        turned(node + 0xB0, 9000 + (float)i, 0, 0);
        w32(node + 0xF0, r32(node + 0xF0) + 1);
        check(!pose_leave(&c, animation, node), "far: left out, though it only looks", 144, i);
        farJob(node, ticks);
        w8(animation + 0x694, 1);
        pose_made(animation, node);
        w8(animation + 0x694, 0);
        memcpy(kept, vm_base + kArena, bytes);
        pose_ready(node);
        check(!memcmp(kept, vm_base + kArena, bytes), "far: something written, though it only looks", 144, i);
        pose_view();
        pose_seen(node, VIEW_PICTURE, 6.0e3f * 6.0e3f);
    }
    g_poseRate = 1;
}

int main(int argc, char** argv)
{
    start(argc > 1 ? argv[1] : 0);
    s_memory[0].bytes = 0x20000;
    joints();
    g_poseRate = 1;
    g_poseWhom = POSE_UNSEEN;
    for (double rate : {24.0, 30.0, 45.0, 60.0, 90.0, 120.0, 144.0, 240.0, 300.0}) for (int uneven = 0; uneven < 2; uneven++) crowd(rate, uneven);
    noViews();
    for (double rate : {24.0, 30.0, 45.0, 60.0, 90.0, 120.0, 144.0, 240.0, 300.0}) for (int uneven = 0; uneven < 2; uneven++) cameras(rate, uneven);
    for (double rate : {30.0, 60.0, 120.0, 144.0, 300.0}) for (int pushed = 0; pushed < 2; pushed++) speeds(rate, pushed);
    pose_far_room();
    g_poseWhom = POSE_UNSEEN | POSE_FAR;
    for (double rate : {24.0, 30.0, 45.0, 60.0, 90.0, 120.0, 144.0, 300.0}) for (int uneven = 0; uneven < 2; uneven++) farAway(rate, uneven);
    farCost();
    onlyLooks();
    printf("%d wrong\n", s_wrong);
    return finish("pose_carry") || s_wrong;
}
