/* kept_boxes.h -- the boxes of the scene's own lists, kept on the PC side between pictures (kept_boxes.c; draw_walk.h reads and renews them).
 *
 * THE LISTS
 * What the scene leads to are chunks of 128 lines, 72 bytes each: an instance (a node and its matrix in the world) or a gap. Every part of the
 * city has a chain of them for the picture and one for the shadow maps, and so has everything that can move. To see that a thing is out of view
 * the walk had to read its line and the first bytes of its node: about three lines of memory for each thing, view and picture. Here are
 * the same boxes, ready made and without the gaps, eight side by side: 28 bytes for each, and 14 more that say from how far and in which pass
 * there is anything in it.
 *
 * WHO WRITES THE LISTS
 * The whole game's code has six functions that write a line, reached through these four alone (natives/main/kept_boxes.cpp listens to them):
 *     0x2520E0  a part of the city makes its lists anew       kept_boxes_anew for each chunk
 *     0x251DE0  a thing that can move joins                   kept_boxes_anew for its chunk
 *     0x251398  it leaves                                     kept_boxes_anew
 *     0x2527A8  it has another matrix                         kept_boxes_line; the PC version is in object_updates.cpp
 * A chunk nobody told of has nothing here, and is walked as before. So are lists that other code makes (the still shadow maps').
 * A box itself is the first command of a model's node. Models are read whole before anything stands in a list, and leave the lists before
 * they go.
 *
 * IF SOMEBODY WRITES AND DOES NOT TELL
 * Every eighth walk through a chunk compares eight of its lines with what is kept (kept_right in draw_walk.h): after 128 walks a chunk has been
 * looked through, and if a line differs it is made anew. Until then a thing could be missing at its new place. It is counted and said in the log.
 *
 * THREADS
 * Several walks go through a chunk at once, while the game's threads may write lines. seq is odd while somebody renews a record; who
 * reads looks at it before and after, and walks the old way if it changed. A writer tells AFTER it has written; who renews takes the mark away
 * BEFORE it reads. So a line that changes meanwhile is read again by the next walk. */
#ifndef NATIVES_SPU_KEPT_BOXES_H
#define NATIVES_SPU_KEPT_BOXES_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { KEPT_LINES = 128, KEPT_LINE = 72, KEPT_CHUNK = KEPT_LINES * KEPT_LINE, KEPT_BITS = 10, KEPT_MAX = 1 << KEPT_BITS, KEPT_NEAR = 16, KEPT_NONE = 0xFF, KEPT_NEVER = 7 };

typedef struct __attribute__((aligned(64))) kept_boxes {
    /* the boxes in the world, the used lines only and in their order: the middle, half the size (a little larger), so much larger */
    float    o[3][KEPT_LINES], e[3][KEPT_LINES], more[KEPT_LINES];
    /* What the node does at all. Most of the game's nodes are a box, one distance and the items behind it: further away than the distance of this
     * level (KEPT_NEVER: no such thing) from p there is nothing, and nothing in a pass that no item is for (pass: a bit for each of the three) */
    float    p[3][KEPT_LINES];
    uint8_t  level[KEPT_LINES], pass[KEPT_LINES];
    uint32_t node[KEPT_LINES];          /* where the line leads to: asked for from memory before the line itself is read */
    uint8_t  slot[KEPT_LINES];          /* which line it is */
    uint8_t  where[KEPT_LINES];         /* the other way round; KEPT_NONE = a gap */
    uint8_t  stale[KEPT_LINES];         /* this line was written */
    uint8_t  under[KEPT_LINES];         /* the passes of all items in the node and in everything it leads to; 0xFF = not known */
    uint32_t under_all, before;         /* all of them together, and the chunk before this one (0 = none): a whole walk that lists nothing */
    uint32_t boxed[KEPT_LINES / 32];    /* a bit for each: it has a box. Without one it is always visited */
    uint32_t n;
    uint32_t seq, anew, uses;
    uint32_t stale_any;                 /* a line was written: look for it */
} kept_boxes;

extern uint32_t   g_kept_on;            /* PS3_PC_WALK_KEPT; 0: nothing is told, nothing is found */
extern uint32_t   g_kept_key[KEPT_MAX]; /* the chunk's address, 0 = free */
extern kept_boxes g_kept[KEPT_MAX];

static inline uint32_t kept_place(uint32_t chunk) { return (chunk >> 7) * 0x9E3779B1u >> (32 - KEPT_BITS); }
static inline kept_boxes* kept_find(uint32_t chunk)
{
    for (uint32_t i = kept_place(chunk), k = 0; k < KEPT_NEAR && chunk; k++, i = (i + 1u) & (KEPT_MAX - 1u)) {
        const uint32_t key = __atomic_load_n(&g_kept_key[i], __ATOMIC_ACQUIRE);
        if (key == chunk) return &g_kept[i];
        if (!key) return 0;
    }
    return 0;
}
uint32_t kept_boxes_begin(void);        /* is it on? (when the module starts, by whoever is first) */
void kept_boxes_anew(uint32_t chunk);   /* everything in it may be another; a chunk not known yet is taken in */
/* one line has another matrix: after it was written */
static inline void kept_boxes_line(uint32_t chunk, uint32_t line)
{
    if (!g_kept_on) return;
    kept_boxes* const r = kept_find(chunk);
    if (!r) return;
    __atomic_store_n(&r->stale[line % KEPT_LINES], 1, __ATOMIC_RELEASE);
    __atomic_store_n(&r->stale_any, 1, __ATOMIC_RELEASE);
}

#ifdef __cplusplus
}
#endif
#endif
