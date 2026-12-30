/* People in no view get their pose as often as on the PS3, 30 times a second, and not in every picture. PS3_PC_UNSEEN_POSES=1, off unless set;
 * 2: every pose is made, and what would have been left out is compared.
 *
 * The game works out the pose of everybody in every picture: seen or not, near or far. Who stands still with no clip that moves has none made: then the
 * joints of the last one go along with the node (00285418, 00284BC8). The same is done here for one who moves, for less than 1/30 s.
 *
 * HOW FAR THIS IS SAFE. Much of the game reads joints (about 110 functions), and not all of it can be told from here. So the bound is the age: no pose gets
 * older than 1/30 s. What runs before the poses of a picture (clocks, scripts, what people decide) reads those of the last one, on the PS3 1/30 s old, too:
 * nothing is worse there. What runs after them (surfaces to hit, effects) has this picture's on the PS3, and here one up to 1/30 s old; for effects every
 * picture has one from the first question on. The place and the turn of the character itself are always this picture's. Clocks, events of clips, walking,
 * bodies: untouched, they are not in the job.
 *
 * HOW FAST A JOINT GOES. The game keeps two poses with the time of each, and takes their difference over the time between them (00286658): that is how hard an arm
 * hits, how a body slides off, how fast a thing flies that is let go. So a pose that goes along keeps the time it was MADE at, and the one before it stays as it
 * is: the difference is always that of two real poses over the time that lay between them, 1/30 s as on the PS3, and in the pictures without a pose the joint
 * goes on as fast as before. (Each pose is seen from the matrix it was made with: that the older one stays behind changes nothing.) The two matrices of a surface
 * to hit (now, and a picture ago) are never divided by a time: 002037E8, 00204138, 0035C618 and 002B3418 find with them what lies between the two. There a whole
 * way of 1/30 s lies in one picture, as in every picture of the PS3, and none in those between.
 *
 * RANDOM NUMBERS. Nothing that is left out takes one (all functions under 000282C8 and 003F6C28 were gone through): the row stays as it is.
 *
 * Every picture has a pose of its own
 *   - at 30 pictures a second and below;
 *   - for 1/4 s after somebody, or something they carry, was in a view: a picture's, a mirror's (both with a margin of a metre, a fifth of the distance and as
 *     far as their lights shine) or a shadow's; or an effect asked for a joint of theirs or of what they carry, or a child node that may show without being in
 *     a view itself; or something pushed them out of its way (00202068);
 *   - in a picture for which a camera has said that it is somewhere else (003321B8);
 *   - for the hero, for people within 15 m of him, for who hangs on something or lies as a pile of bodies;
 *   - while clips are blended into each other: 00026970 takes those that are over away, and the game asks what plays;
 *   - for all other classes (cars, doors, the HUD).
 * While nothing moves on somebody the game makes none itself, as before.
 *
 * WHAT HANGS ON PEOPLE. Everybody carries about 60 things from the start, and some 20 times a picture one of them wants the matrix of its joint: places by name
 * for the feet, the knees, the gut (class 3), a node for the sign above them (78), what somebody comes near to (105), what is aimed at (112), sounds and what
 * others notice (130, 131), and lights (69): two dark ones under the feet and one that is out until somebody is stunned. If that counted as being asked for,
 * everybody would have a pose in every picture (and had, in a run of 2 million poses). None of it shows anything by itself but a light that is lit, and what
 * the game works out from such a place is as good with one of 1/30 s ago as the rest above. So they go along with the pose there is. A light is seen where it
 * shines: people count as in the picture as far outside of it as their lights reach.
 *
 * COMING INTO A PICTURE. The margin is there for the picture after: a turn of the camera by 11 degrees from one picture to the next, that is 690 degrees a
 * second at 60, and a metre of going, 60 m/s. Who comes in has had their own pose in every picture since the one before. What is left is a cut that is told
 * after the poses were made: then one picture has a pose of at most 1/30 s ago, at the right place. The log counts these. The same goes for the first picture of
 * a light that is lit on somebody outside of it.
 *
 * What has to know that pictures were left out (pose_step_*): hair and straps (0003D130) get the time of all of them, as they would with 30 pictures a
 * second. And steps with two states, one read and one written (0002ECE0): the game changes them over by the number of the picture, so that after an even number
 * of pictures the older one was read. Here they are changed over whenever they were used.
 *
 * PEOPLE FAR AWAY. PS3_PC_FAR_POSES=1, off unless set; 2: every pose is made, and compared with what would have been shown.
 * From 45 m on somebody has 30 poses a second, from 120 m on 15 (as seen without zoom: through a zoom they are nearer; the nearest view counts). In the pictures
 * between, what lies between the last two poses is shown, in the space of the node: so everybody goes as evenly as with a pose in every picture, the place is
 * always this picture's, and only the limbs are behind, by the time from one pose to the next. A pose between two is about 1,000 ticks (60 joints, host test); one
 * that is made is some 60,000 on the workers and 3,900 on the main thread. It is written as the game writes one it has made, the other one of the two for drawing
 * and this time with it, and into the joints for the game: whoever draws, hits, holds on or asks for a speed finds one and the same pose.
 * Not on the graphics card, whose shader could blend two sets of joints: that would save half of these ticks, and hits and things carried need the matrices here.
 * Never: the hero, whoever is within 25 m of him, whoever an effect asks for a joint, whoever hangs on something or lies as a pile, while clips are
 * blended; and nobody at all with fewer than 45 pictures a second, so at 30 nothing is different. Back to a pose in every picture goes within 1/20 s, evenly. */
#include <stdio.h>
#include <stdlib.h>

#include "game_functions.h"
#include "pose_rate.h"
#include "scene_nodes.h"

namespace game {

int g_poseRate;
uint32_t g_poseWhom;

namespace {

static const Addr kClock = 0x007BC650;                           /* +4 now, in 1/1440 s; +8 the picture, in seconds */
static const Addr kHero = 0x007CD4B0 + 0x1A58;
enum : uint32_t { kViewCut = 0x930 };                            /* of a view: not 0 from 003321B8 on until it is drawn */
enum : uint32_t {
    kPersonAbove = 0x002ACC78,                                   /* method 0x70 of all classes of people */
    kJointsFollow = 0x00284BC8,                                  /* method 0xEC, the usual one */
    kChain = 0x0003D130, kTwoStates = 0x0002ECE0,
};
constexpr float kNearHero = 1500.0f, kFarFromHero = 2500.0f;
constexpr float kChainJump = 3240000.0f;                         /* (0003CE30: faster than 1800 a second is a jump) */

enum { kRecords = 512 };
PoseRecord s_records[kRecords];
float s_seconds;                                                 /* for the job that is being written: the time since the last one, 0: just one picture */
int32_t s_now;
float s_picture, s_shorter, s_usual;                             /* how long this one is, in seconds; the shorter one of this and the last; the average of the last half second */
bool s_often;                                                    /* are there enough pictures a second for people far away to have fewer poses? */
uint32_t s_views, s_viewsBefore;                                 /* how often a view asked: without that nobody could be seen */
struct { Addr view; int32_t asked; } s_eyes[4];                  /* the views of pictures, and when each last asked */
Addr s_asks;                                                     /* the view that asks now */
bool s_cut;                                                      /* one of them has been put somewhere else since then: who will be seen is not known */
PoseWhy s_why;
uint32_t s_due;                                                  /* in this picture: those whose turn it was */
float s_waiting, s_before;                                       /* those who need not have one each time, each as 1 / the ticks they may do without; in this picture, in the last */

/* for the lines in the log, and the comparison */
struct {
    uint64_t why[POSE_WHYS], asked[POSE_READERS], carried, late, compared, readers[POSE_READERS];
    int32_t lateAge;
    float worst, worstRead[POSE_READERS];
    double sum;
    int32_t told;
    uint64_t far[3], farPosed, eased, dropped, missed, noRoom, farCompared;
    float farWorst, farWorstPart;
    double farSum, farSumPart;
    /* how many people there are whom nobody sees, and who asks for their joints all the same (by class: form +0) */
    uint64_t pictures, cuts, people, outside, outsideNear, outsideAsked, shadowOnly, distant, distantAsked;
    uint32_t askedBy[256];
} s_count;
enum { kCompared = 128, kJoints = 128 };
struct Compared { Addr node; int32_t count; Vec place[kJoints]; };
Compared* s_compared;                                            /* the places of the joints in the space of the node, at the last pose that would have been made */

PC_INLINE uint32_t slotOf(Addr node) { return (node >> 4) * 2654435761u >> 23; }
PC_INLINE PoseRecord* find(Addr node)
{
    PoseRecord& r = s_records[slotOf(node)];
    return r.node == node ? &r : 0;
}
/* the one of these people a node is, or hangs on */
PC_INLINE PoseRecord* carrier(Addr node)
{
    for (int n = 0; node && n < 8; node = load32(node + 0x1C), n++)
        if (PoseRecord* const r = find(node)) return r;
    return 0;
}
/* A light (class 69) that hangs on somebody: how far it shines, 0 if it is out, below 0 if that cannot be told. +0x1D0 its colour now; its form: +0xC4 the
 * kind (1 round, 2 a cone, 3 a box), +0x94 how far the first two reach, +0x140 how large the third is; all as large as the node's matrix makes them. */
PC_INLINE float lightReach(Addr light, Addr form)
{
    if (!(_mm_movemask_ps(_mm_cmpneq_ps(loadVec(light + 0x1D0), zero())) & 7)) return 0.0f;
    const uint32_t kind = load32(form + 0xC4);
    if (kind - 1 > 2) return -1.0f;
    const Vec x = loadVec(light + 0xB0), y = loadVec(light + 0xC0), z = loadVec(light + 0xD0), box = loadVec(form + 0x140);
    const float xx = dot3f(x, x), yy = dot3f(y, y), zz = dot3f(z, z), xy = xx > yy ? xx : yy;
    const float reach = (kind == 3 ? lengthOf(dot3f(box, box)) : loadFloat(form + 0x94)) * lengthOf(xy > zz ? xy : zz);
    return reach > 0.0f && reach <= 3000.0f ? reach : -1.0f;
}

/* Something on a joint wants its matrix. 0: that shows nothing, or only its own model, and the views tell when they have that (model_draw), so the pose there is
 * will do; more than 0: a light, or it has one, and how far that shines; below 0: it may show where no view asks, so its carrier needs a pose in every picture. */
float showsHowFar(Addr node, int depth = 0)
{
    enum : uint32_t { kDraw = 0x94, kModelDraw = 0x00280440, kObjectDraw = 0x0031F6B8, kNext = 0x20, kHidden = 0x58, kFirstChild = 0x110, kListEnd = 0x118 };
    enum { kFirstPlaced = 3, kLastPlaced = 133 };
    const Addr form = load32(node + 0x14);
    const uint32_t kind = form ? load32(form) : 0;               /* the number of its class */
    switch (kind) {
    case 3: case 78: case 105: case 112: case 130: case 131: return 0.0f;
    case 69: return lightReach(node, form);
    }
    if (kind && (kind < kFirstPlaced || kind > kLastPlaced)) return 0.0f;                /* (a clip, a rule: it stands nowhere) */
    const uint32_t code = method(node, kDraw).code;
    if (code != kModelDraw && code != kObjectDraw) return -1.0f;
    float farthest = 0.0f;                                       /* a gun: the light of its shots, and where the bullets come from */
    int n = 0;
    for (Addr child = load32(node + kFirstChild), end = load32(node + kListEnd); child && child != end; child = load32(child + kNext)) {
        if (++n > 16) return -1.0f;
        if (load8(child + kHidden)) continue;
        const float reach = depth < 2 ? showsHowFar(child, depth + 1) : -1.0f;
        if (reach < 0.0f) return reach;
        if (reach > farthest) farthest = reach;
    }
    return farthest;
}

/* What plays: another number when a layer comes, goes or changes its state. false: some weight still moved when the last pose was made, or since */
bool settled(Addr animation, int32_t posed, uint32_t* layers)
{
    enum : uint32_t { kFirst = 0x618, kState = 4, kNext = 8, kFlags = 0x10, kEnd = 0x1C };
    uint32_t mixed = 0;
    bool still = true;
    int n = 0;
    for (Addr layer = load32(animation + kFirst); layer && n < 32; layer = load32(layer + kNext), n++) {
        mixed = (mixed ^ layer) * 16777619u ^ load32(layer + kState) ^ (load32(layer + kFlags) & 0xFF000000u);
        still &= (int32_t)((uint32_t)posed - load32(layer + kEnd)) >= 0;
    }
    *layers = mixed;
    return still && n < 32;
}

/* 0027EE30 how many joints the pose has */
PC_INLINE int32_t jointsOfPose(Addr node)
{
    const Addr rig = load32(load32(node + 0x14) + 0x100);
    return rig ? load16(load32(rig) + 12) : 0;
}

PC_INLINE Addr newerPose(Addr node) { return node + 0x190 + 96 * (load32(node + 0x188) & 1); }

/* ---- far away: between two poses ---- */

/* Both poses in the space of their node: first the joints for drawing, then those for the game. As rows, with the place at the end of each: so a matrix in
 * front of them is nine products and no shuffling; two joints side by side where the processor can. */
#ifdef __AVX2__
typedef __m256 Row;
enum { kAtOnce = 2 };
PC_INLINE Row rowOf(float f) { return _mm256_set1_ps(f); }
PC_INLINE Row rowEnd(float f) { return _mm256_setr_ps(0, 0, 0, f, 0, 0, 0, f); }
PC_INLINE Row rowAdd(Row a, Row b) { return _mm256_add_ps(a, b); }
PC_INLINE Row rowSub(Row a, Row b) { return _mm256_sub_ps(a, b); }
PC_INLINE Row rowMul(Row a, Row b) { return _mm256_mul_ps(a, b); }
PC_INLINE Row rowMulAdd(Row a, Row b, Row c) { return _mm256_fmadd_ps(a, b, c); }
PC_INLINE Row rowLow(Row a, Row b) { return _mm256_unpacklo_ps(a, b); }
PC_INLINE Row rowHigh(Row a, Row b) { return _mm256_unpackhi_ps(a, b); }
PC_INLINE Row rowFirst(Row a, Row b) { return _mm256_shuffle_ps(a, b, 0x44); }
PC_INLINE Row rowSecond(Row a, Row b) { return _mm256_shuffle_ps(a, b, 0xEE); }
PC_INLINE Row rowSwap(Row a)                                     /* the game's order of bytes */
{
    return _mm256_castsi256_ps(_mm256_shuffle_epi8(_mm256_castps_si256(a), _mm256_broadcastsi128_si256(_mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12))));
}
PC_INLINE Row rowLoad(Addr a, bool both)                         /* (behind the last one there may be no memory) */
{
    const Row one = _mm256_castps128_ps256(_mm_loadu_ps((const float*)(vm_base + a)));
    return _mm256_insertf128_ps(one, LIKELY(both) ? _mm_loadu_ps((const float*)(vm_base + a + 64)) : _mm256_castps256_ps128(one), 1);
}
PC_INLINE void rowStore(Addr a, Row r, bool both)
{
    _mm_storeu_ps((float*)(vm_base + a), _mm256_castps256_ps128(r));
    if (LIKELY(both)) _mm_storeu_ps((float*)(vm_base + a + 64), _mm256_extractf128_ps(r, 1));
}
#else
typedef __m128 Row;
enum { kAtOnce = 1 };
PC_INLINE Row rowOf(float f) { return _mm_set1_ps(f); }
PC_INLINE Row rowEnd(float f) { return _mm_setr_ps(0, 0, 0, f); }
PC_INLINE Row rowAdd(Row a, Row b) { return _mm_add_ps(a, b); }
PC_INLINE Row rowSub(Row a, Row b) { return _mm_sub_ps(a, b); }
PC_INLINE Row rowMul(Row a, Row b) { return _mm_mul_ps(a, b); }
PC_INLINE Row rowMulAdd(Row a, Row b, Row c) { return _mm_add_ps(_mm_mul_ps(a, b), c); }
PC_INLINE Row rowLow(Row a, Row b) { return _mm_unpacklo_ps(a, b); }
PC_INLINE Row rowHigh(Row a, Row b) { return _mm_unpackhi_ps(a, b); }
PC_INLINE Row rowFirst(Row a, Row b) { return _mm_movelh_ps(a, b); }
PC_INLINE Row rowSecond(Row a, Row b) { return _mm_movehl_ps(b, a); }
PC_INLINE Row rowSwap(Row a) { return _mm_castsi128_ps(_mm_shuffle_epi8(_mm_castps_si128(a), _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12))); }
PC_INLINE Row rowLoad(Addr a, bool) { return _mm_loadu_ps((const float*)(vm_base + a)); }
PC_INLINE void rowStore(Addr a, Row r, bool) { _mm_storeu_ps((float*)(vm_base + a), r); }
#endif
struct Rows { Row x, y, z; };
enum { kFarPeople = 128, kFarJoints = 192 };
enum FarNext : uint8_t { FAR_NOTHING, FAR_POSE, FAR_EASE, FAR_LOOK };                   /* what pose_ready has to do with the pose that is being made */
struct Far {
    Addr node;                                                   /* whose; 0: free */
    int32_t used, begun, way, ease;                              /* ticks: when it was last its turn; when the way from one to the other began, how long it takes; what is left of the way back */
    PoseRecord turn;                                             /* (posed, layers, left, spread) */
    uint16_t drawn, joints;
    uint8_t level;
    FarNext next;
    float distance2;
};
Far s_far[kFarPeople];
Rows* s_farPoses;                                                /* kFarPeople x 2 x kFarRows */
enum { kFarRows = kFarJoints / kAtOnce + 1 };

PC_INLINE Rows* farPose(const Far& f, int which) { return s_farPoses + ((size_t)(&f - s_far) * 2 + (size_t)which) * kFarRows; }
PC_INLINE int32_t rowsFor(int32_t joints) { return (joints + kAtOnce - 1) / kAtOnce; }
PC_INLINE Far* farOf(const PoseRecord& r)
{
    Far* const f = r.blended ? &s_far[r.blended - 1] : 0;
    return f && f->node == r.node ? f : 0;
}
void farDrop(PoseRecord& r)
{
    if (Far* const f = farOf(r)) f->node = 0;
    r.blended = 0;
}

/* a matrix as it goes in front of rows: turn[row][axis]; the place by itself */
struct Turn { Row turn[3][3], place[3]; };
PC_INLINE Turn turnOf(const Mat4& m, Vec place)
{
    alignas(16) float a[4][4];
    _mm_store_ps(a[0], m.x); _mm_store_ps(a[1], m.y); _mm_store_ps(a[2], m.z); _mm_store_ps(a[3], place);
    Turn t;
    for (int row = 0; row < 3; row++) {
        for (int axis = 0; axis < 3; axis++) t.turn[row][axis] = rowOf(a[axis][row]);
        t.place[row] = rowEnd(a[3][row]);
    }
    return t;
}
PC_INLINE Row turnedRow(const Turn& t, int row, const Rows& m) { return rowMulAdd(t.turn[row][2], m.z, rowMulAdd(t.turn[row][1], m.y, rowMul(t.turn[row][0], m.x))); }
/* the game's matrices at `at` (64 bytes: three axes and the place) -> in the space of the node they were made with */
PC_INLINE Rows intoNode(const Turn& t, Addr at, bool both)
{
    const Row a = rowLoad(at, both), b = rowLoad(at + 16, both), c = rowLoad(at + 32, both), d = rowLoad(at + 48, both);
    const Row ab = rowLow(a, b), cd = rowLow(c, d);
    const Rows m = {rowSub(rowSwap(rowFirst(ab, cd)), t.place[0]), rowSub(rowSwap(rowSecond(ab, cd)), t.place[1]),
                    rowSub(rowSwap(rowFirst(rowHigh(a, b), rowHigh(c, d))), t.place[2])};
    return Rows{turnedRow(t, 0, m), turnedRow(t, 1, m), turnedRow(t, 2, m)};
}
PC_INLINE void outOfNode(const Turn& t, const Rows& m, Addr at, bool both)
{
    const Row a = rowSwap(rowAdd(turnedRow(t, 0, m), t.place[0])), b = rowSwap(rowAdd(turnedRow(t, 1, m), t.place[1]));
    const Row c = rowSwap(rowAdd(turnedRow(t, 2, m), t.place[2])), d = rowSwap(rowEnd(1.0f));
    const Row ab = rowLow(a, b), cd = rowLow(c, d), ab2 = rowHigh(a, b), cd2 = rowHigh(c, d);
    rowStore(at, rowFirst(ab, cd), both);
    rowStore(at + 16, rowSecond(ab, cd), both);
    rowStore(at + 32, rowFirst(ab2, cd2), both);
    rowStore(at + 48, rowSecond(ab2, cd2), both);
}
/* The axes of a turn halfway are a little short: 0.4 % for a joint that turns by 10 degrees from one pose to the next. */
PC_INLINE Rows between(const Rows& a, const Rows& b, Row part)
{
    return Rows{rowMulAdd(rowSub(b.x, a.x), part, a.x), rowMulAdd(rowSub(b.y, a.y), part, a.y), rowMulAdd(rowSub(b.z, a.z), part, a.z)};
}
PC_INLINE bool backInto(Addr matrix, Turn* t)
{
    const Mat4 m = loadMat4(matrix), i = inverse(w0(m.x), w0(m.y), w0(m.z), zero());
    *t = turnOf(i, m.pos);
    return finite(i.x) && finite(i.y) && finite(i.z) && finite(m.pos);
}
PC_INLINE bool outOf(Addr matrix, Turn* t)
{
    const Mat4 m = loadMat4(matrix);
    *t = turnOf(m, m.pos);
    return finite(m.x) && finite(m.y) && finite(m.z) && finite(m.pos);
}
PC_INLINE float farPart(const Far& f)
{
    const float part = (float)(int32_t)((uint32_t)s_now - (uint32_t)f.begun) / (float)f.way;
    return part < 0.0f ? 0.0f : part < 1.0f ? part : 1.0f;
}

/* what is shown now becomes the one it goes on from */
void farSettle(Far& f)
{
    Rows *from = farPose(f, 0), *to = farPose(f, 1);
    const Row part = rowOf(farPart(f));
    for (int32_t k = 0, many = rowsFor(f.drawn) + rowsFor(f.joints); k < many; k++) from[k] = between(from[k], to[k], part);
}

/* The pose that has just been made becomes the one to go to, from what is shown now; kept: that is shown (FAR_POSE), or a part of the way to the new one
 * (FAR_EASE). Written into the pose itself, with the matrices it was made with. */
bool farTake(Far& f, float shown, bool first, bool write)
{
    const Addr pose = newerPose(f.node), sets[2] = {load32(pose + 0x48), load32(f.node + 0xF8) + 64}, bases[2] = {pose, load32(f.node + 0xF8)};
    const int32_t counts[2] = {f.drawn, f.joints};
    Rows *from = farPose(f, 0), *to = farPose(f, 1);
    const Row part = rowOf(shown);
    for (int set = 0; set < 2; set++) {
        Turn back, turn;
        if (!counts[set]) continue;
        if (!backInto(bases[set], &back) || !outOf(bases[set], &turn)) return false;
        Addr at = sets[set];
        for (int32_t k = 0; k < counts[set]; k += kAtOnce, at += 64 * kAtOnce, from++, to++) {
            const bool both = k + 1 < counts[set];
            const Rows made = intoNode(back, at, both);
            if (first) { *from = *to = made; continue; }
            *from = between(*from, f.next == FAR_EASE ? made : *to, part);
            *to = made;
            if (LIKELY(write)) outOfNode(turn, *from, at, both);
        }
    }
    return true;
}
/* A picture without a pose of its own: what lies between the two, at the node's place now. Into the other one of the two for drawing, with this time, as
 * the game does it with one it has made: so whoever reads how fast a joint goes finds the last two pictures. */
bool farShow(Far& f)
{
    const Addr node = f.node, is = node + 0xB0, joints = load32(node + 0xF8);
    const uint32_t next = 1 - (load32(node + 0x188) & 1), stamp = load32(node + 0xF0);
    const Addr pose = node + 0x190 + 96 * next;
    Turn turn;
    if (!outOf(is, &turn)) return false;
    const Rows *from = farPose(f, 0), *to = farPose(f, 1);
    const Row part = rowOf(farPart(f));
    Addr at = load32(pose + 0x48);
    for (int32_t k = 0; k < f.drawn; k += kAtOnce, at += 64 * kAtOnce) outOfNode(turn, between(*from++, *to++, part), at, k + 1 < f.drawn);
    at = joints + 64;
    for (int32_t k = 0; k < f.joints; k += kAtOnce, at += 64 * kAtOnce) outOfNode(turn, between(*from++, *to++, part), at, k + 1 < f.joints);
    copyMatrix(pose, is);
    store32(pose + 0x40, stamp);
    store32(pose + 0x44, load32(kClock + 4));
    store32(node + 0x188, next);
    if (f.joints) copyMatrix(joints, is);
    store32(node + 0x250, stamp);
    return true;
}
/* somebody is far away from now on: both poses are the one there is */
Far* farBegin(PoseRecord& r)
{
    const int32_t drawn = jointsOfPose(r.node), more = (int32_t)load32(r.node + 0xFC) - 1, joints = more > 0 ? more : 0;
    if (!s_farPoses || drawn <= 0 || drawn + joints > kFarJoints) { s_count.noRoom++; return 0; }
    for (Far& f : s_far) {
        if (f.node && (uint32_t)(s_now - f.used) < 720u) continue;       /* (whose it was has gone) */
        f = Far{};
        f.node = r.node;
        f.drawn = (uint16_t)drawn;
        f.joints = (uint16_t)joints;
        f.begun = s_now;
        f.way = 1;
        f.turn = PoseRecord{};
        f.turn.node = r.node;
        f.turn.posed = r.posed;
        f.turn.layers = r.layers;
        f.turn.valid = 1;
        if (!farTake(f, 0.0f, true, false)) { f.node = 0; return 0; }
        r.blended = (uint8_t)(&f - s_far + 1);
        return &f;
    }
    s_count.noRoom++;
    return 0;
}
/* PS3_PC_FAR_POSES=2: how far the pose that has been made is from what would have been shown */
void farCompare(const Far& f, float shown)
{
    const Addr joints = load32(f.node + 0xF8);
    const Rows *from = farPose(f, 0) + rowsFor(f.drawn), *to = farPose(f, 1) + rowsFor(f.drawn);
    Turn back;
    if (!f.joints || !backInto(joints, &back)) return;
    float worst = 0.0f;
    for (int32_t k = 0; k < f.joints; k += kAtOnce, from++, to++) {
        const Rows made = intoNode(back, joints + 64 + 64 * (uint32_t)k, k + 1 < f.joints), would = between(*from, *to, rowOf(shown));
        const Row x = rowSub(made.x, would.x), y = rowSub(made.y, would.y), z = rowSub(made.z, would.z);
        float d2[4 * kAtOnce];
        const Row sum = rowMulAdd(z, z, rowMulAdd(y, y, rowMul(x, x)));
        memcpy(d2, &sum, sizeof d2);
        for (int32_t i = 0; i < kAtOnce && k + i < f.joints; i++) {
            const float far = lengthOf(d2[4 * i + 3]);
            if (far > worst && far < 1.0e4f) worst = far;        /* (joints nobody has written lie anywhere) */
        }
    }
    const float distance = lengthOf(f.distance2), part = distance > 0.0f ? worst / distance * 1700.0f : 0.0f;    /* (1080 lines, 35 degrees) */
    s_count.farCompared++;
    s_count.farSum += (double)worst;
    s_count.farSumPart += (double)part;
    if (worst > s_count.farWorst) s_count.farWorst = worst;
    if (part > s_count.farWorstPart) s_count.farWorstPart = part;
}

/* where a joint is in the space of its node */
PC_INLINE Vec placeInNode(const Axes& back, Vec backPos, Addr matrix) { return w0(transform(back, backPos, loadVec(matrix + 48))); }
PC_INLINE float apart(Vec a, Vec b) { const Vec d = sub(a, b); return lengthOf(dot3f(d, d)); }

/* PS3_PC_UNSEEN_POSES=2: the arrays still hold the last picture's pose */
void compare(PoseRecord& r)
{
    if (!s_compared || !r.valid) return;
    Compared& k = s_compared[slotOf(r.node) % kCompared];
    const Addr joints = load32(r.node + 0xF8);
    int32_t count = (int32_t)load32(r.node + 0xFC) - 1;
    if (count > kJoints) count = kJoints;
    if (!joints || count <= 0) return;
    const Mat4 m = loadMat4(joints), back = inverse(m.x, m.y, m.z, m.pos);
    if (!numbers(back)) return;
    const Axes axes = ready(back);
    if (!r.left) {
        k.node = r.node;
        k.count = count;
        for (int32_t i = 0; i < count; i++) k.place[i] = placeInNode(axes, back.pos, joints + 64 + 64 * (uint32_t)i);
        return;
    }
    if (k.node != r.node || k.count != count) return;
    float worst = 0.0f;
    for (int32_t i = 0; i < count; i++) {
        const float d = apart(k.place[i], placeInNode(axes, back.pos, joints + 64 + 64 * (uint32_t)i));
        if (d > worst && d < 1.0e4f) worst = d;                  /* (joints nobody has written lie anywhere) */
    }
    s_count.compared++;
    s_count.sum += (double)worst;
    if (worst > s_count.worst) s_count.worst = worst;
}

void tellFar()
{
    const auto& s = s_count;
    const uint64_t all = s.why[POSE_FAR_LEFT] + s.why[POSE_FAR_DUE];
    fprintf(stderr, "[far poses] people far away %llu (30 a second %llu, 15 a second %llu), left out %llu%s, made %llu; on the way back %llu; given up %llu, job not seen %llu, no room %llu\n",
            (unsigned long long)all, (unsigned long long)s.far[1], (unsigned long long)s.far[2], (unsigned long long)s.why[POSE_FAR_LEFT], g_poseRate == 2 ? " (only looked at)" : "",
            (unsigned long long)s.why[POSE_FAR_DUE], (unsigned long long)s.eased, (unsigned long long)s.dropped, (unsigned long long)s.missed, (unsigned long long)s.noRoom);
    if (g_poseRate == 2 && s.farCompared)
        fprintf(stderr, "[far poses] the worst joint of a pose would have been off by %.2f cm in the middle of %llu, %.2f at most; on a screen of 1080 lines %.2f, %.2f at most (about)\n",
                s.farSum / (double)s.farCompared, (unsigned long long)s.farCompared, (double)s.farWorst, s.farSumPart / (double)s.farCompared, (double)s.farWorstPart);
}

void tell()
{
    if (g_poseWhom & POSE_FAR) tellFar();
    if (!(g_poseWhom & POSE_UNSEEN)) return;
    const auto& s = s_count;
    const uint64_t made = s.why[POSE_FIRST] + s.why[POSE_SEEN] + s.why[POSE_DUE] + s.why[POSE_NEAR] + s.why[POSE_BUSY] + s.why[POSE_TOUCHED];
    fprintf(stderr, "[unseen poses] people %llu, left out %llu%s; made: seen or asked for %llu, due %llu, near the hero %llu, busy %llu, pushed %llu, new or nothing moves %llu; not people %llu; "
            "asked for joints: child nodes %llu (%llu of them only move along), effects %llu; came into view with an old pose %llu, at most %.1f ms\n",
            (unsigned long long)(made + s.why[POSE_LEFT] + s.why[POSE_FAR_LEFT] + s.why[POSE_FAR_DUE]), (unsigned long long)s.why[POSE_LEFT], g_poseRate == 2 ? " (only looked at)" : "",
            (unsigned long long)s.why[POSE_SEEN], (unsigned long long)s.why[POSE_DUE], (unsigned long long)s.why[POSE_NEAR], (unsigned long long)s.why[POSE_BUSY],
            (unsigned long long)s.why[POSE_TOUCHED], (unsigned long long)s.why[POSE_FIRST], (unsigned long long)s.why[POSE_ELSEWISE], (unsigned long long)s.asked[POSE_CHILD],
            (unsigned long long)s.carried, (unsigned long long)s.asked[POSE_EFFECT],
            (unsigned long long)s.late, (double)s.lateAge / 1.44);
    if (s.pictures) {
        const double n = 1.0 / (double)s.pictures;
        fprintf(stderr, "[unseen poses] a picture: people %.1f; in no view for 1/4 s %.1f, of them within 15 m of the hero %.1f, asked for %.1f; only in a shadow's view %.1f; in a view from 45 m on %.1f, of them asked for %.1f; camera cuts known in time %llu\n",
                (double)s.people * n, (double)s.outside * n, (double)s.outsideNear * n, (double)s.outsideAsked * n, (double)s.shadowOnly * n, (double)s.distant * n, (double)s.distantAsked * n,
                (unsigned long long)s.cuts);
        char line[256];
        int used = 0;
        uint32_t below = ~0u, last = 256;
        for (int k = 0; k < 8; k++) {                            /* the classes that ask most, from the first on */
            uint32_t best = 0, which = 256;
            for (uint32_t i = 0; i < 256; i++) {
                const uint32_t many = s.askedBy[i];
                if (many > best && (many < below || (many == below && i > last))) { best = many; which = i; }
            }
            if (which == 256) break;
            below = best;
            last = which;
            used += snprintf(line + used, sizeof line - (size_t)used, "%s%u: %.1f", k ? ", " : "", which, (double)best * n);
        }
        if (used) fprintf(stderr, "[unseen poses] asked a picture for people in no view, by class (0 an effect): %s\n", line);
    }
    if (g_poseRate == 2)
        fprintf(stderr, "[unseen poses] a joint would have been off (cm): %.2f in the middle of %llu poses' worst, %.2f at most; read meanwhile: child nodes %llu (%.2f), effects %llu (%.2f), "
                "surfaces to hit %llu (%.2f)\n", s.compared ? s.sum / (double)s.compared : 0.0, (unsigned long long)s.compared, (double)s.worst,
                (unsigned long long)s.readers[POSE_CHILD], (double)s.worstRead[POSE_CHILD], (unsigned long long)s.readers[POSE_EFFECT], (double)s.worstRead[POSE_EFFECT],
                (unsigned long long)s.readers[POSE_SURFACE], (double)s.worstRead[POSE_SURFACE]);
}

/* a new picture? */
PC_INLINE void lookAtClock()
{
    const int32_t now = (int32_t)load32(kClock + 4);
    if (now == s_now) return;
    s_cut = false;
    for (const auto& p : s_eyes) s_cut |= p.view && p.asked == s_now && load32(p.view + kViewCut);
    s_count.cuts += s_cut;
    s_asks = 0;
    s_now = now;
    s_count.pictures++;
    s_viewsBefore = s_views;
    s_views = 0;
    const float picture = loadFloat(kClock + 8);
    s_shorter = picture < s_picture ? picture : s_picture;       /* (a long one by itself makes everybody due; that says nothing about the next) */
    s_picture = picture;
    if (picture > 0.0f) s_usual += (picture - s_usual) * (picture < 0.25f ? 4.0f * picture : 1.0f);
    s_often = s_usual * 1440.0f <= (float)(s_often ? kFarPicture + 4 : kFarPicture) + 0.5f;
    s_before = s_waiting;
    s_waiting = 0.0f;
    s_due = 0;
    if ((uint32_t)(now - s_count.told) < 20u * 1440u) return;
    if (s_count.told) tell();
    s_count.told = now ? now : 1;
}

PC_INLINE bool nearHero(Addr node, float reach)
{
    const Addr hero = load32(kHero);
    if (!hero || hero == node) return true;
    const Vec d = sub(loadVec(node + 0xE0), loadVec(hero + 0xE0));
    const float d2 = dot3f(d, d);
    return !(d2 > reach * reach);
}

PC_INLINE bool byItself(Addr node) { return !(load32(node + 0x1C) && load8(node + 0x64)) && !load32(node + 0x148); }     /* hangs on nothing, is no pile */
/* Does the same go on as when the last pose was made? */
bool goesOn(const PoseRecord& r, Addr animation, Addr node)
{
    const Addr carried = load32(animation + 0x610);
    uint32_t layers;
    return load32(animation + 0x628) == 2 && carried && !load8(carried + 0x1C) &&        /* something moves; it does not go by the other clock */
        !load32(animation + 0x698) && !load8(animation + 0x670) &&                       /* no layer has begun */
        byItself(node) && settled(animation, r.posed, &layers) && layers == r.layers;
}

PoseWhy decide(PoseRecord& r, Addr animation, Addr node, int32_t frame)
{
    if (!r.valid) return POSE_FIRST;
    if (!s_viewsBefore || s_cut || !(g_poseWhom & POSE_UNSEEN)) return POSE_SEEN;        /* no view has asked in the last picture: nothing is known */
    const PoseWhy why = poseWhy(r, s_now, frame);
    if (why != POSE_LEFT) return why;
    if (!goesOn(r, animation, node)) return POSE_BUSY;
    if (nearHero(node, kNearHero)) return POSE_NEAR;
    return POSE_LEFT;
}

PC_INLINE bool lately(int32_t when) { return (uint32_t)s_now - (uint32_t)when <= (uint32_t)kPoseLinger; }

/* for the log: who is seen, and who is asked for */
void countPeople(const PoseRecord& r, Addr node)
{
    auto& s = s_count;
    const bool asked = lately(r.asked);
    s.people++;
    if (!lately(r.seen)) {
        s.outside++;
        s.outsideAsked += asked;
        s.outsideNear += nearHero(node, kNearHero);
        return;
    }
    s.shadowOnly += !lately(r.pictured);
    if (farLevel(r.distance2, 0)) { s.distant++; s.distantAsked += asked; }
}

/* Somebody a view has: far enough away to do with fewer poses? POSE_SEEN: no. */
PoseWhy decideFar(PoseRecord& r, Addr animation, Addr node, int32_t frame)
{
    Far* f = farOf(r);
    if (frame <= 0 || !s_often || !s_viewsBefore || !lately(r.seen) || lately(r.asked) || (f && f->ease)) return POSE_SEEN;
    const int level = farLevel(r.distance2, f ? f->level : 0);
    if (!level || nearHero(node, kFarFromHero) || !goesOn(f ? f->turn : r, animation, node)) return POSE_SEEN;
    if (!f) {
        if (r.left || !(f = farBegin(r))) return POSE_SEEN;
    }
    f->level = (uint8_t)level;
    f->distance2 = r.distance2;
    s_count.far[level]++;
    return poseTurn(f->turn, s_now, frame, kFarAge[level]) ? POSE_FAR_DUE : POSE_FAR_LEFT;
}
/* The blended one, once it is decided what this picture has. true: it has no pose of its own. */
bool farTurn(PoseRecord& r, PoseWhy* why, Addr node, int32_t frame, float seconds)
{
    Far* const f = farOf(r);
    if (!f) return false;
    if (f->next != FAR_NOTHING) {                                /* the last job's end was not seen here: the game shows that pose already */
        s_count.missed++;
        farDrop(r);
        if (*why == POSE_FAR_LEFT || *why == POSE_FAR_DUE) *why = POSE_SEEN;
        return false;
    }
    f->used = s_now;
    if (*why == POSE_FAR_LEFT) {
        if (g_poseRate == 1 && !farShow(*f)) { farDrop(r); *why = POSE_BUSY; return false; }
        poseLeft(f->turn, seconds);
        if (g_poseRate == 1) return true;
        f->next = FAR_LOOK;
    } else if (*why == POSE_FAR_DUE) f->next = FAR_POSE;
    else if (g_poseRate == 1 && *why != POSE_FIRST && lately(r.seen) && byItself(node)) {        /* every picture again: within some of them, not at once */
        if (*why == POSE_LEFT) *why = POSE_DUE;
        if (!f->ease) { farSettle(*f); f->ease = kFarEase; }
        f->next = FAR_EASE;
        f->way = f->ease;
        f->ease = f->ease > frame && frame > 0 ? f->ease - frame : 0;
        s_count.eased++;
    } else {
        s_count.dropped++;
        farDrop(r);
        if (*why == POSE_LEFT && g_poseRate == 1) *why = POSE_DUE;        /* (the pose there is is no whole one) */
    }
    return false;
}

/* is this address in PS3_PC_MAIN1_OFF? */
bool staysTranslated(uint32_t address)
{
    const char* p = getenv("PS3_PC_MAIN1_OFF");
    while (p && *p) {
        char* end;
        if ((uint32_t)strtoul(p, &end, 16) == address) return true;
        p = *end ? end + 1 : end;
    }
    return false;
}

__attribute__((constructor)) void install()
{
    const auto asked = [](const char* name) { const char* const e = getenv(name); return e && (*e == '1' || *e == '2') ? *e - '0' : 0; };
    const char *all = getenv("PS3_PC_MAIN1"), *check = getenv("PS3_PC_MAIN1_CHECK");
    const int unseen = asked("PS3_PC_UNSEEN_POSES"), far = asked("PS3_PC_FAR_POSES");
    if (!unseen && !far) return;
    if ((all && all[0] == '0' && !all[1]) || (check && *check && *check != '0') || staysTranslated(0x003F6C28) || (far && staysTranslated(0x000285A0))) {
        fprintf(stderr, "[unseen poses] [far poses] off: they need the main thread's PC code (003F6C28 above all), and not its check\n");
        return;
    }
    const int rate = unseen == 2 || far == 2 ? 2 : 1;            /* (one of them only looks: then both) */
    if (rate == 2 && unseen) s_compared = (Compared*)_mm_malloc(sizeof(Compared) * kCompared, 16);
    if (s_compared) memset((void*)s_compared, 0, sizeof(Compared) * kCompared);
    g_poseWhom = (unseen ? POSE_UNSEEN : 0) | (far && pose_far_room() ? POSE_FAR : 0);
    if (!g_poseWhom) return;
    g_poseRate = rate;
    if (unseen) fprintf(stderr, "[unseen poses] %s\n", rate == 2 ? "looked at: every pose is made" : "on: people in no view have 30 poses a second");
    if (g_poseWhom & POSE_FAR) fprintf(stderr, "[far poses] %s\n", rate == 2 ? "looked at: every pose is made" : "on: people far away have 30 or 15 poses a second, and what lies between them");
}

}   /* namespace */

bool pose_far_room()
{
    if (!s_farPoses) s_farPoses = (Rows*)_mm_malloc(sizeof(Rows) * kFarPeople * 2 * kFarRows, 64);
    return s_farPoses != 0;
}

bool pose_move(int32_t count, Addr from, Addr to, Addr was, Addr is)
{
    if (!memcmp(vm_base + was, vm_base + is, 64)) {              /* it stands */
        if (from != to && count > 0) memcpy(vm_base + to, vm_base + from, (size_t)count * 64);
        return true;
    }
    const Mat4 a = loadMat4(was), b = loadMat4(is);
    const Mat4 back = inverse(w0(a.x), w0(a.y), w0(a.z), zero());
    const Mat4 turn = compose(Mat4{w0(b.x), w0(b.y), w0(b.z), zero()}, back);
    if (!finite(turn.x) || !finite(turn.y) || !finite(turn.z) || !finite(a.pos) || !finite(b.pos)) return false;
    const auto turned = [&turn](Vec v) {
        return _mm_add_ps(_mm_add_ps(_mm_mul_ps(turn.x, lane<0>(v)), _mm_mul_ps(turn.y, lane<1>(v))), _mm_mul_ps(turn.z, lane<2>(v)));
    };
    for (int32_t k = 0; k < count; k++, from += 64, to += 64) {
        const Mat4 m = loadMat4(from);
        storeVec(to, turned(m.x));
        storeVec(to + 16, turned(m.y));
        storeVec(to + 32, turned(m.z));
        storeVec(to + 48, w1(_mm_add_ps(turned(_mm_sub_ps(m.pos, a.pos)), b.pos)));      /* (from the node's place: far out a float is coarse) */
    }
    return true;
}

/* A character's joints. +0xB0 its matrix, +0xF0 the stamp of that; +0xF8 the joints for the game: the matrix they were made with, then theirs, +0xFC how many
 * with that, +0x250 the stamp they were made at. +0x188 which of two poses for drawing is the newer one; at +0x190 these, 96 bytes: the matrix, +0x40 the
 * stamp, +0x44 when, +0x48 the joints. In its place: nobody draws one whom no view has had for 1/4 s, so no job still reads it. */
bool pose_carry(Addr node)
{
    const uint32_t stamp = load32(node + 0xF0);
    const Addr is = node + 0xB0, pose = newerPose(node), joints = load32(node + 0xF8);
    if (!pose_move(jointsOfPose(node), load32(pose + 0x48), load32(pose + 0x48), pose, is)) return false;
    copyMatrix(pose, is);
    store32(pose + 0x40, stamp);
    if (load32(node + 0x250) != stamp && (int32_t)load32(node + 0xFC) > 1) {
        if (!pose_move((int32_t)load32(node + 0xFC) - 1, joints + 64, joints + 64, joints, is)) return false;
        copyMatrix(joints, is);
    }
    store32(node + 0x250, stamp);
    return true;
}

bool pose_leave(ppu_context* c, Addr animation, Addr node)
{
    s_seconds = 0.0f;
    s_why = POSE_ELSEWISE;
    if (!mainThread(c)) return false;
    lookAtClock();
    if (method(node, 0x70).code != kPersonAbove || method(node, 0xEC).code != kJointsFollow) { s_count.why[POSE_ELSEWISE]++; return false; }
    PoseRecord& r = s_records[slotOf(node)];
    /* +0x44 of the newer pose: when it was made, or when 00285418 moved it along. Neither the one nor the last time here: somebody new at this address, or the
     * game has set the joints itself. The last time here, though it had no pose of its own then: something has pushed the character out of its way after that.
     * It touches something, so from now on every picture has a pose; and the time is put right. */
    const Addr pose = newerPose(node);
    const int32_t made = (int32_t)load32(pose + 0x44);
    const bool known = r.node == node && (made == r.last || (r.valid && made == r.posed)), pushed = known && r.left && made == r.last && g_poseRate == 1 && !farOf(r);
    if (pushed) store32(pose + 0x44, (uint32_t)r.posed);
    if (!known) {
        farDrop(r);
        const int32_t wanted = r.node == node ? r.wanted : s_now;
        r = PoseRecord{};
        r.node = node;
        r.wanted = wanted;
        r.seen = r.asked = r.pictured = s_now;                   /* (and near, until a view says otherwise) */
    }
    r.last = s_now;
    if ((int32_t)((uint32_t)s_now - (uint32_t)r.wanted) < 0) r.wanted = s_now;            /* (the clock was set back: a game was loaded) */
    const float seconds = loadFloat(kClock + 8);
    const int32_t frame = (int32_t)(seconds * 1440.0f + 0.5f);
    if (UNLIKELY(g_poseRate == 2)) compare(r);
    countPeople(r, node);
    if (pushed) r.wanted = r.asked = s_now;
    PoseWhy why = pushed ? POSE_TOUCHED : decide(r, animation, node, frame);
    bool blended = false;
    if (g_poseWhom & POSE_FAR) {
        if (why == POSE_SEEN) why = decideFar(r, animation, node, frame);
        blended = farTurn(r, &why, node, frame, seconds);
    }
    if (why == POSE_LEFT && g_poseRate == 1 && !pose_carry(node)) why = POSE_BUSY;
    s_count.why[why]++;
    s_why = why;
    if (why == POSE_LEFT || why == POSE_DUE) s_waiting += 1.0f / (float)kPoseAge;
    else if (why == POSE_FAR_LEFT || why == POSE_FAR_DUE) s_waiting += 1.0f / (float)kFarAge[farOf(r)->level];
    s_due += why == POSE_DUE || why == POSE_FAR_DUE;
    if (blended) { poseLeft(r, seconds); return true; }
    if (why == POSE_LEFT) { poseLeft(r, seconds); return g_poseRate == 1; }
    if (g_poseRate == 1 && r.valid && r.left) s_seconds = r.seconds + seconds;
    return false;
}

void pose_made(Addr animation, Addr node)
{
    s_seconds = 0.0f;
    if (s_why == POSE_ELSEWISE || s_why == POSE_LEFT) return;
    PoseRecord* const r = find(node);
    if (!r) return;
    if (!load8(animation + 0x694)) { r->valid = 0; farDrop(*r); return; }                /* no job: nothing plays */
    uint32_t layers;
    settled(animation, s_now, &layers);
    const float share = s_shorter * 1440.0f * (s_waiting > s_before ? s_waiting : s_before);
    const bool spread = (float)s_due <= 2.0f + 1.5f * share;
    poseMade(*r, s_now, layers, s_why == POSE_DUE && spread);
    if (s_why == POSE_FAR_DUE)
        if (Far* const f = farOf(*r)) poseMade(f->turn, s_now, layers, spread);
}

void pose_ready(Addr node)
{
    PoseRecord* const r = find(node);
    Far* const f = r ? farOf(*r) : 0;
    if (LIKELY(!f) || f->next == FAR_NOTHING) return;
    const FarNext next = f->next;
    bool good = f->drawn == jointsOfPose(node) && f->joints == ((int32_t)load32(node + 0xFC) > 0 ? load32(node + 0xFC) - 1 : 0);
    if (good && next == FAR_LOOK) farCompare(*f, farPart(*f));
    else if (good && next == FAR_EASE) {                         /* (of what is left of the way, this picture's part) */
        const float part = (float)(f->way - f->ease) / (float)f->way;
        good = farTake(*f, part, false, true) && f->ease > 0;
    } else if (good) {
        good = farTake(*f, farPart(*f), false, g_poseRate == 1);
        f->begun = s_now;
        f->way = kFarAge[f->level];
    }
    f->next = FAR_NOTHING;
    if (!good) farDrop(*r);
}

uint32_t pose_step_before(Addr object, uint32_t code)
{
    if (code == kTwoStates) return load32(object + 0x150);
    if (code == kChain && s_seconds > 0.0f) {
        /* +0x110 whose, +0x120 its matrix at the last time: farther away than anybody gets in one picture's time, the chain jumps along. The method only knows this
         * picture's time; so for one who has not jumped the question is answered here. */
        const Addr is = load32(object + 0x110) + 0xB0;
        const Vec d = sub(loadVec(is + 48), loadVec(object + 0x120 + 48));
        if (dot3f(d, d) < s_seconds * s_seconds * kChainJump) copyMatrix(object + 0x120, is);
    }
    return 0;
}
void pose_step_after(Addr object, uint32_t code, uint32_t kept)
{
    if (code == kChain) {
        if (s_seconds > 0.0f) storeFloat(object + 0xF4, s_seconds);
    } else if (code == kTwoStates) {
        /* (0002E628: with both weights at 1 it is left out, and nothing is written) */
        const bool ran = load8(object + 0xC2) || loadFloat(object + 0xC4) < 1.0f || load8(object + 0xCA) || loadFloat(object + 0xCC) < 1.0f;
        const uint32_t next = ran ? 1 - (kept & 1) : kept;
        if (load32(object + 0x150) != next) store32(object + 0x150, next);
    }
}

void pose_view(Addr view, bool picture)
{
    s_views++;
    if (view == s_asks) return;                                  /* (each asks for everybody before the next one does) */
    s_asks = view;
    if (!view || !picture) return;
    auto* oldest = &s_eyes[0];
    for (auto& p : s_eyes) {
        if (p.view == view) { p.asked = s_now; return; }
        if ((uint32_t)s_now - (uint32_t)p.asked > (uint32_t)s_now - (uint32_t)oldest->asked) oldest = &p;
    }
    oldest->view = view;
    oldest->asked = s_now;
}
float pose_margin(Addr node, float distance)
{
    const PoseRecord* const r = carrier(node);
    return r ? 100.0f + 0.2f * distance + (lately(r->lit) ? r->reach : 0.0f) : -1.0f;
}
void pose_seen(Addr node, PoseView how, float distance2)
{
    PoseRecord* const r = carrier(node);
    if (!r) return;
    if (!(distance2 < 1.0e12f)) distance2 = 0.0f;
    if (r->seen != s_now || !(distance2 >= r->distance2)) r->distance2 = distance2;      /* (the nearest of this picture's views) */
    r->wanted = r->seen = s_now;
    if (how != VIEW_SHADOW) r->pictured = s_now;
    if (how != VIEW_PICTURE || !r->left || farOf(*r)) return;
    s_count.late++;
    const int32_t age = s_now - r->posed;
    if (age > s_count.lateAge) s_count.lateAge = age;
}

/* (00285418 has moved a pose along that was not made in this picture, and written its own time) */
uint32_t pose_time(Addr node, uint32_t written)
{
    const PoseRecord* const r = find(node);
    return g_poseRate == 1 && r && r->valid && r->left && !farOf(*r) && (int32_t)written == r->last ? (uint32_t)r->posed : written;
}

void pose_asked(Addr node, int32_t joint, PoseReader who, Addr child)
{
    PoseRecord* r = joint >= 0 ? find(node) : 0;                 /* (joint -1 is the node itself: always this picture's) */
    if (!r) {                                                    /* an effect at something they carry */
        if (who == POSE_EFFECT && (r = carrier(node)) && r->node != node) { r->wanted = r->asked = s_now; s_count.asked[who]++; }
        return;
    }
    if (who != POSE_SURFACE) {
        s_count.asked[who]++;
        const float reach = who == POSE_CHILD && child ? showsHowFar(child) : -1.0f;
        if (reach >= 0.0f) {
            s_count.carried++;
            if (reach > 0.0f) {
                if (!lately(r->lit)) r->reach = 0.0f;
                if (reach >= r->reach) { r->reach = reach; r->lit = s_now; }      /* (the farthest of the last 1/4 s) */
            }
        } else {
            r->wanted = r->asked = s_now;
            if (!lately(r->seen)) {
                const Addr form = child ? load32(child + 0x14) : 0;
                const uint32_t kind = form ? load32(form) : 0;
                s_count.askedBy[kind < 256 ? kind : 255]++;
            }
        }
    }
    if (LIKELY(!s_compared) || !r->left) return;
    const Compared& k = s_compared[slotOf(node) % kCompared];
    if (k.node != node || joint >= k.count) return;
    const Addr joints = load32(node + 0xF8);
    const Mat4 m = loadMat4(joints), back = inverse(m.x, m.y, m.z, m.pos);
    const float d = apart(k.place[joint], placeInNode(ready(back), back.pos, joints + 64 + 64 * (uint32_t)joint));
    s_count.readers[who]++;
    if (d > s_count.worstRead[who] && d < 1.0e4f) s_count.worstRead[who] = d;
}

}   /* namespace game */
