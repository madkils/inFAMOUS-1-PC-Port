/* shadow_still.h -- still sun-shadow maps in video memory: what a title's own code tells the draw engine.
 *
 * A game draws its sun cascades from nothing in every frame, each into a window of 1024 x 1024 texels that is snapped to a grid
 * fixed to the world. A still map is a bigger piece of that grid, kept from frame to frame. It holds what stands still, and is
 * addressed with wrap-around, so that following the camera moves nothing.
 *
 *   SHST_ASK    is there room for maps, and how big are they? (the answer: g_shst)
 *   SHST_STORE  the depth buffer that is bound holds things that belong into the map: they go in; the nearer depth stays.
 *               Tiles named in anew[] are emptied first
 *   SHST_LAY    the map goes into the depth buffer that is bound; the nearer depth stays, so draws before or after it
 *               do not matter
 *
 * The title writes a command with shst_send and puts its number into the command stream: a NO_OPERATION with the two words
 * SHST_TOKEN and the number (to the graphics chip it is nothing). The draw engine carries it out at that place in the stream.
 * What the depths mean is the title's business: depth written = a x depth read + b, and a depth of 1 (nothing there) stays 1.
 * Draw engine: rsx_shadow_still.inc, Vulkan: vk_shadow_still.inc. */
#ifndef PS3EMU_SHADOW_STILL_H
#define PS3EMU_SHADOW_STILL_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

enum { SHST_MAPS = 6, SHST_WINDOW = 1024, SHST_TILE = 64, SHST_TILES_MAX = 32, SHST_TOKEN = 0x53485354 };    /* 'SHST' */
enum { SHST_ASK, SHST_STORE, SHST_LAY };

typedef struct shst_cmd {
    uint32_t number;                    /* shst_send sets it */
    uint32_t op, map;
    uint32_t tiles;                     /* the map's side in tiles, as g_shst says (SHST_ASK: not used) */
    int32_t  u, v;                      /* the map's texel under the window's first one, 0 .. SHST_TILE * tiles - 1 */
    int32_t  x0, y0, x1, y1;            /* SHST_STORE: the part of the window that goes in. SHST_LAY: the part it is laid into, which
                                         * the draw engine makes smaller still (eng_shst_cut) */
    float    a, b;
    uint32_t anew[SHST_TILES_MAX];      /* SHST_STORE: a word a row of tiles, a bit a tile */
} shst_cmd;

/* the draw engine's answers; it runs a frame or two behind */
typedef struct shst_answers {
    volatile uint32_t tiles;            /* the maps' side in tiles; 0 = not asked yet */
    volatile uint32_t refused;          /* 1 = no such maps with this card, driver or shadow map size: do not ask again */
    volatile uint32_t faults;           /* commands that could not be carried out */
    volatile uint32_t lost[SHST_MAPS];  /* moves when a map had to be made anew: all of it is empty */
    volatile uint32_t stored, laid;
} shst_answers;

extern shst_answers g_shst;
uint32_t shst_send(const shst_cmd* c);  /* one thread; the command's number */

#ifdef __cplusplus
}
#endif
#endif
