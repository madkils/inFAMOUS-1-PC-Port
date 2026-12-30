/* same_reach.h -- is it still the same thing as in the last picture? How far one can get from one picture to the next.
 *
 * Motion vectors belong to things, and there is no sure name for them: a mover's is its object's place in the memory, which the next object may
 * get, and a person's pieces have none, so the nearest with the same mesh is taken. What is farther away than this was put there or is
 * somebody else, and keeps the camera's vectors for one picture. 3 m is 90 m/s at 30 pictures a second, but at 120 it would be 360 m/s,
 * and somebody who appears 2 m beside another of his kind got a smear from there. So the reach goes with the time a picture takes.
 *
 * The longest of the last four intervals counts: the game's own step and this thread's do not end at the same moment, and after a long step a
 * short interval may follow. Never less than 1 m: poses may be made 30 times a second only (pose_rate.h), whatever the pictures do.
 *   PS3_PC_SAME_SPEED=<m/s>   default 90; 0 = 3 m, however long the picture took */
#ifndef PC_SAME_REACH_H
#define PC_SAME_REACH_H
#include <stdint.h>
#include <stdlib.h>
#define SAME_REACH_MOST  300.0f        /* units: centimetres */
#define SAME_REACH_LEAST 100.0f
typedef struct { uint64_t at; uint32_t n; float us[4]; } same_pace;

static inline float same_reach_of(same_pace* p, uint64_t now_us, float speed)
{
    const uint64_t d = now_us - p->at;
    p->us[p->n++ & 3u] = p->at && d < 1000000u ? (float)d : 1000000.0f;
    p->at = now_us;
    if (!(speed > 0.0f)) return SAME_REACH_MOST;
    float most = 0.0f;
    for (uint32_t i = 0; i < 4u; i++) if (p->us[i] > most) most = p->us[i];
    const float r = p->n < 4u ? SAME_REACH_MOST : speed * most * 1e-4f;
    return r < SAME_REACH_LEAST ? SAME_REACH_LEAST : r > SAME_REACH_MOST ? SAME_REACH_MOST : r;
}
/* once a picture */
static inline float same_reach(same_pace* p, uint64_t now_us)
{
    static float speed = -1.0f;
    if (__builtin_expect(speed < 0.0f, 0)) { const char* e = getenv("PS3_PC_SAME_SPEED"); const float v = e && *e ? strtof(e, NULL) : 90.0f; speed = v > 0.0f ? v : 0.0f; }
    return same_reach_of(p, now_us, speed);
}
#endif
