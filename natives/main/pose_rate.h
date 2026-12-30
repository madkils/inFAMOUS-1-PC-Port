/* How often the pose of somebody in no view, or far away, is worked out (pose_rate.cpp has the whole of it): the decision by itself, without the game, and
 * what the other files here tell it. Main thread only, but for pose_asked. */
#pragma once
#include "game_memory.h"

namespace game {

/* ---- the decision ---- */
enum : int32_t {
    kPoseAge = 50,                                               /* ticks (1440 a second): a picture of the PS3, 48, and what whole ticks round off */
    kPoseLinger = 360,                                           /* this long after somebody was seen or asked for, every picture has its pose */
};
struct PoseRecord {
    Addr node;                                                   /* whose; 0: free */
    int32_t posed, wanted, last;                                 /* ticks: when the pose was made, when it was last seen or asked for, when it was last its turn */
    float seconds;                                               /* of the pictures without a pose since then */
    uint32_t layers;                                             /* what played on it when the pose was made */
    uint16_t left;                                               /* how many pictures in a row had no pose of their own */
    uint8_t spread, valid;                                       /* this row need not be a shorter one; there is a pose at all */
    uint8_t blended;                                             /* far away: which of the blended ones it is, + 1 */
    int32_t seen, asked;                                         /* when a view last had it; when an effect or a lamp last asked, or something pushed */
    float distance2;                                             /* and how far away it was then: squared, as seen without zoom */
    int32_t pictured;                                            /* when a picture's view last had it: `seen` counts the shadows' views, too */
    int32_t lit;                                                 /* when a light that hangs on it was last lit, and how far that shines */
    float reach;
};
enum PoseWhy { POSE_LEFT, POSE_FIRST, POSE_SEEN, POSE_DUE, POSE_NEAR, POSE_BUSY, POSE_TOUCHED, POSE_FAR_LEFT, POSE_FAR_DUE, POSE_ELSEWISE, POSE_WHYS };

/* May this picture (at `now`, `frame` ticks long) do without? The pose there is must not be older than one of the PS3 when the next picture begins: what
 * runs before the poses of that one still reads it. So at 30 pictures a second and below every picture has its own, as there.
 * People who go out of sight together would get theirs in the same pictures from then on: so the first row ends after any number of pictures. The same
 * again when too many have come together, as uneven pictures make them do. */
inline bool poseTurn(const PoseRecord& r, int32_t now, int32_t frame, int32_t limit)      /* is it due? */
{
    const int32_t age = (int32_t)((uint32_t)now - (uint32_t)r.posed);
    if (age < 0 || frame < 0 || age + frame > limit) return true;
    return !r.spread && r.left >= ((r.node >> 4) * 2654435761u >> 16) % (uint32_t)(limit / (frame ? frame : 1));
}
inline PoseWhy poseWhy(const PoseRecord& r, int32_t now, int32_t frame)
{
    if (!r.valid) return POSE_FIRST;
    const int32_t since = (int32_t)((uint32_t)now - (uint32_t)r.wanted);
    if (since < 0 || since <= kPoseLinger) return POSE_SEEN;
    return poseTurn(r, now, frame, kPoseAge) ? POSE_DUE : POSE_LEFT;
}
inline void poseLeft(PoseRecord& r, float seconds)
{
    r.seconds += seconds;
    if (r.left < 0xFFFF) r.left++;
}
inline void poseMade(PoseRecord& r, int32_t now, uint32_t layers, bool spread)
{
    r.posed = now;
    r.seconds = 0.0f;
    r.layers = layers;
    r.left = 0;
    r.valid = 1;
    r.spread = spread;
}

/* ---- far away ---- */
/* Heights on the screen: somebody 1.8 m tall has about 1/16 of the picture's height at 45 m, 1/42 at 120 m (estimate: a field of view of 35 degrees).
 * 0: a pose in every picture, 1: 30 a second, 2: 15. Who is far stays so until a tenth nearer. */
enum : int32_t {
    kFarPicture = 32,                                            /* with longer pictures than this (45 a second) everybody has a pose of their own in each */
    kFarEase = 72,                                               /* back to a pose in every picture within 1/20 s */
};
/* How old a pose may get. The way from one to the next takes as long: a little is left of it when the next one comes, and is made up on the way to that, so the
 * step from picture to picture stays even however the pictures fall. */
constexpr int32_t kFarAge[3] = {0, kPoseAge, 98};
inline int farLevel(float distance2, int level)
{
    constexpr float kFar[2] = {4500.0f, 12000.0f}, kStays = 0.9f;
    const float a = level >= 1 ? kFar[0] * kStays : kFar[0], b = level >= 2 ? kFar[1] * kStays : kFar[1];
    return distance2 > b * b ? 2 : distance2 > a * a ? 1 : 0;    /* (not a number: 0) */
}

/* ---- the game's side ---- */
extern int g_poseRate;                                           /* 0 off, 1 on, 2 only looks: every pose is made, and compared */
enum : uint32_t { POSE_UNSEEN = 1, POSE_FAR = 2 };
extern uint32_t g_poseWhom;                                      /* PS3_PC_UNSEEN_POSES, PS3_PC_FAR_POSES */
bool pose_far_room();                                            /* the memory for the blended ones; false: none */

/* object_updates.cpp, around the start of an animation's job (animation, whose it is) */
bool pose_leave(ppu_context* c, Addr animation, Addr node);      /* true: this picture has none, the last one went along with the node */
void pose_made(Addr animation, Addr node);
void pose_ready(Addr node);                                      /* the job is done, nobody has read it yet */
/* animation_commands.cpp, around the method of what changes a pose behind its clips (the object, the method's address) */
uint32_t pose_step_before(Addr object, uint32_t code);
void pose_step_after(Addr object, uint32_t code, uint32_t kept);
/* characters.cpp: a view asks what is in it, a picture's or a shadow's; this one is, or is near enough to a picture's */
enum PoseView { VIEW_NEAR, VIEW_PICTURE, VIEW_SHADOW };
void pose_view(Addr view = 0, bool picture = true);
/* one of these people, or something that hangs on one: how far outside of a picture it still counts as in it. Below 0: it is neither. */
float pose_margin(Addr node, float distance);
void pose_seen(Addr node, PoseView how, float distance2 = 0.0f); /* the same; how far away, squared, as seen without zoom */
/* somebody reads a joint; POSE_CHILD: the node `child` hangs on it */
enum PoseReader { POSE_CHILD, POSE_EFFECT, POSE_SURFACE, POSE_READERS };
void pose_asked(Addr node, int32_t joint, PoseReader who, Addr child = 0);
/* scene_nodes.cpp works out how fast a joint goes: when the newer pose was made, if it says `written` */
uint32_t pose_time(Addr node, uint32_t written);

/* The matrices of `count` joints (64 bytes each) go along with what they hang on, from its matrix `was` to `is`; from and to may be the same.
 * false: nothing done, `was` has no inverse. pose_carry: both sets a character has, as 00285418 (1) and 00284BC8 do it, but the pose keeps its time. */
bool pose_move(int32_t count, Addr from, Addr to, Addr was, Addr is);
bool pose_carry(Addr node);

}   /* namespace game */
