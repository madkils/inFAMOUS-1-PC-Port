/* pc_city_inf1.h -- what the first game's parts of the static city share (docs/CITY.md): the source side
 * (engine/libs/video/pc_city_src_inf1.c), the hooks (engine/libs/game/pc_city_game_inf1.c) and the native jobs that list and
 * draw the scene (natives/spu: 205 walks it, 220 writes its draws).
 *
 * PS3_PC_CITY   0 or not set   nothing of this runs
 *               1   static things are registered when the game links them into the scene; the walk counts which of the items it
 *                   lists the city could draw, and why it could not draw the others. The picture is the game's
 *               2   the city is drawn in the picture on top of the game's own draws of the same objects: the same picture, more work
 *               3   objects the city draws are left out of the walk, and with it out of everything behind it
 *               3-agl   letters behind the number turn single parts of it off: a = textures that move or are swapped, g = the place behind
 *                   the picture's group 3, l = lights in the object's own space. Each part's things go back to the old path
 * PS3_PC_CITY_SHOW=1   a test: the city writes no green and no blue. What it draws is red (it is drawn behind the game's own draws);
 *                   with 3 what is missing is a hole
 *
 * AN ITEM is what the walk lists: an object (32 bytes) drawn with one class (bucket) and one material in one pass. Its name in
 * the registry is the object's address with the bucket's low five bits mixed in and the pass on top: no two objects begin in the
 * same 32 bytes, and an object that has the same five bits twice in one pass is refused when it is registered. */
#ifndef PC_CITY_INF1_H
#define PC_CITY_INF1_H
#include <stdint.h>
#include "ps3_edition.h"
#ifdef __cplusplus
extern "C" {
#endif

/* where this game keeps what the source side needs */
#define PC_CITY1_CLASSES EA(0x00906490)    /* + 0x3C + 4 * (122 slot + bucket): the class of a bucket; slot 0 the picture, 2 the shadow maps */
#define CITY1_LATE_GROUP 11u             /* the picture's group and class the city draws at its second mark */
#define CITY1_LATE_CLASS 57u
#define CITY1_GLOW_GROUP 3u              /* the picture's own classes with a third colour target: the city has a mark behind them ("glow" in the names) */
#define PC_CITY1_RADII   EA(0x0078AD84)    /* the seven base radii of the distance switches */

static inline uint32_t pc_city1_item(uint32_t object, uint32_t bucket, uint32_t pass)       /* pass: 0 the picture, 1 a shadow map */
{
    return object ^ (bucket & 31u) ^ pass << 31;
}
/* a class's name for "the draw that is being written is the one this material is learned from": never 0 */
static inline uint32_t pc_city1_class(uint32_t slot, uint32_t bucket) { return 0x43000000u | slot << 8 | bucket; }

/* what the registry says to an item: anything from PC_CITY1_WHY on is why it stays with the old path (pc_city_src_inf1.c) */
enum { PC_CITY1_UNKNOWN = 0,            /* nothing registered: a thing that moves, or one that is still being read */
       PC_CITY1_LEARNING,               /* registered; its material waits for its first draw, or its pipeline is being made */
       PC_CITY1_READY,                  /* the city can draw it */
       PC_CITY1_OWNED,                  /* the city draws it in the frame asked about: leave it out */
       PC_CITY1_WHY, PC_CITY1_CODES = PC_CITY1_WHY + 28 };

typedef struct pc_city_host {
    uint32_t size;                      /* sizeof(pc_city_host) */
    volatile uint32_t level;            /* PS3_PC_CITY */
    /* what about this item? generation: of the frame's view, 0 = none was taken for it */
    uint32_t (*look)(uint32_t item, uint32_t pass, uint32_t generation);
    /* the end of a walk: how many of its items got each answer */
    void (*walked)(uint32_t pass, const uint32_t n[PC_CITY1_CODES]);
    /* 1 + the material that is learned from this item's draw, 0 = none: the draw list job names it right in front of the draw */
    uint32_t (*wants)(uint32_t item, uint32_t pass, uint32_t class_name);
    /* the generation of the registry that a walk leaves out, 0 = nothing: by its camera and the number of the walk, the two words the
     * game gives its walk jobs. The city's place in that camera's picture draws the same one */
    uint32_t (*leaves_out)(uint32_t camera, uint32_t walk);
    /* a thing that can move got another matrix than it had (the main thread's PC code; the game's own code has a hook) */
    void (*moved)(uint32_t thing);
    /* not the city's: != 0 while the draw list job says which things moved (title_camera.h). A module looks at `size` first */
    const volatile uint32_t* movers;
    /* `look` for n items at once, for one look at the table each; says[i]: as look. (a module looks at `size` first) */
    void (*look_many)(const uint32_t* items, uint32_t n, uint32_t pass, uint32_t generation, uint8_t* says);
    /* not the city's: who writes a line of the shadow maps' list of what can move marks it here (mover_lines.h). (a module looks at `size` first) */
    struct mover_lines* shadow_lines;
} pc_city_host;

const pc_city_host* pc_city_host_table(void);

/* engine only */
void     pc_city1_mark_run(uint32_t id);        /* the draw engine's thread, in stream order: the city's place in a pass */
void     pc_city1_object_changed(uint32_t object);     /* any thread: the game hid one object of a thing */
uint32_t pc_city1_why(uint32_t item);           /* why an item was refused, 0 = it was not */
uint32_t pc_city1_bucket(uint32_t item);        /* a refused item's class */
const char* pc_city1_why_text(uint32_t why);    /* NULL = no such reason */
/* what the city has an item by, apart from the plain way: bit k = pc_city1_by_text(k). Known with PS3_STATS_LOG only */
#define PC_CITY1_WAYS 5
uint32_t pc_city1_by(uint32_t item);
const char* pc_city1_by_text(uint32_t way);
void     pc_city1_glow_place(void);             /* there is a mark behind group 3 (told once, before anything is registered) */

#ifdef __cplusplus
}
#endif
#endif
