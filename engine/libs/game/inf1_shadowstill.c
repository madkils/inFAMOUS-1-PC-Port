/* inf1_shadowstill.c -- still shadow casters are drawn once, moving ones on top of them (PS3_PC_SHADOW_STILL).
 * Title knowledge for inFAMOUS, BCUS98119 disc 1.00. Design, numbers and the game's own way: docs/SHADOWS.md.
 *
 * What stands still lies in a map that is fixed to the world and stays in video memory (ps3emu/shadow_still.h), in tiles of 64 x 64
 * texels. A frame looks at the tiles under what the cascade shows. For those that lack something the game's own walk (job 205), draw lists
 * (job 220) and pass run once for a view of our own, with a list of the missing things only. The cascade itself gets a list of what
 * moves; its pass starts from the still map.
 *
 * The scene 0x914E80: +0 the first of a chain of cells (next: +0x98). The first one, at +12, holds everything that can move, the others
 * the static things by area. A cell has a list for each kind of pass, 28 bytes each: {array of chunks, how many, .., +0x14 the chunk the walk starts
 * at, +0x18 its size}; the shadow passes' is the third. A chunk has 128 entries of 72 bytes: +0 11 = in use, +4 the thing's
 * commands, +8 their size, +12 the thing, +16 its objects, +20 its instance block, +24 four rows of three numbers, its place. The
 * first entry of every chunk but the first leads to the chunk before it.
 *
 * "Moving" is what has another place than in the frame before: the entry's, or that of a joint its pieces hang on (object+12). Never a type or a list.
 *
 * Hooks (titles/BCUS98119.hooks.txt), in the order a frame reaches them:
 *   0x257790  fits a cascade's box: r3 view, r4 light, r5 the camera's view. Its arguments are kept, to fit the view of our own the same way.
 *   0x2541E8  kicks a shadow view: r3 scene, r4 view, r5 light. The frame's decisions fall here.
 *   0x251490  starts the walk jobs of a view, a job for each cell: r3 the scene above, r4 view. For our views the chain is ours for this one call.
 *   0x254900  a shadow pass: r3 view, r4 flag, r5 texels. Our view's pass comes right before the cascade's.
 *   0x253CF8  the pass, after the clear: r3 view. Where the words for the draw engine go.
 *   0x2520E0  makes a cell's lists anew: r3 cell
 *   0x112188, 0x112178  a thing is hidden, shown: r3 thing. 0x112148: one object: r3+20 -> object
 *   0x112058  pieces of a thing were hidden or shown: r3 thing (pc_city_game_inf1.c says by whom). Without this hook the guard finds it
 *
 * All of it runs on the main thread. When something is not as described here the frame is the game's own (or inf1_shadowcache.c's).
 * The far cascade is drawn 30 times a second at most: that file says when (it hooks the same places and is handed everything from here);
 * in the pictures between nothing at all is done for it, its readers get the map they had.
 *
 *   PS3_PC_SHADOW_STILL=<0|1|2|3>     1: the far cascade, 2: the one before it too (not set: this), 3: cascade 1 as well (a trial); 0: off
 *   PS3_PC_SHADOW_STILL_LATE=<tiles>  other detail levels are drawn anew so many tiles a frame (2). 0: at once, as the game does (to compare pictures)
 *   PS3_PC_SHADOW_STILL_BLOCKS=0      a tile with an older form in it is drawn anew at once, all tiles of a frame in one rectangle (to compare)
 *   PS3_PC_SHADOW_STILL_TEST=<frame>[:<frame>]  all maps are thrown away at the first one, the game's own way from the second on: pictures
 *                                     of one view, after a walk, with maps that grew, with new ones and without
 *   PS3_PC_SHADOW_STILL_LOG=<0|1|2>   a line every ten seconds (1); 2: and what the casters of one frame are, by class and by thing
 *   PS3_PC_SHADOW_STILL_TILES=<n>     the maps' side in tiles: 32, 24, 20 or 18 (by the card's memory)
 *   PS3_PC_SHADOW_STILL_MARKS=0       the list of what can move is compared whole in every picture; else only the lines somebody wrote (mover_lines.h)
 *   PS3_PC_SHADOW_STILL_GUARD=<n>     the guards look around as if there were n pictures a second (30), at most once a picture; 0: in every picture */
#include "../../include/ps3emu/ps3_edition.h"
#include "../../runtime/ppu/ppu_context.h"
#include "../../include/ps3emu/ppu_hooks.h"
#include "../../include/ps3emu/pc_stats.h"
#include "../../include/ps3emu/shadow_still.h"
#include "../../include/ps3emu/mover_lines.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <emmintrin.h>

extern uint8_t* vm_base;
extern unsigned char g_vm_page_bitmap[65536 / 8];                   /* guest pages of 64 KB in use */
void ppu_lean_st32(uint32_t ea, uint32_t v);                        /* a store of the game's */
void ps3_indirect_call_to(ppu_context* ctx, uint32_t addr);
int  inf1_shadowcache_kept(uint32_t view);
double inf1_shadow_seconds(void);
mover_lines g_mover_lines;                              /* (pc_city_host.shadow_lines: the module's way here) */

static inline int gok(uint32_t ea) { return ea >= 0x10000u && ea < 0xC0000000u; }
static inline uint32_t be32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
static inline uint32_t be16(const uint8_t* p) { uint16_t v; memcpy(&v, p, 2); return __builtin_bswap16(v); }
static inline float bef(const uint8_t* p) { const uint32_t v = be32(p); float f; memcpy(&f, &v, 4); return f; }
static inline uint32_t g32(uint32_t ea) { return be32(vm_base + ea); }
static inline float gf(uint32_t ea) { return bef(vm_base + ea); }
static inline void p32(uint32_t ea, uint32_t v) { ppu_lean_st32(ea, v); }
static inline uint32_t bits(float f) { uint32_t v; memcpy(&v, &f, 4); return v; }
static inline void pf(uint32_t ea, float f) { ppu_lean_st32(ea, bits(f)); }
static inline void w32(uint8_t* p, uint32_t v) { v = __builtin_bswap32(v); memcpy(p, &v, 4); }

#define F_ROOM       EA(0x003AA4C0)         /* makes room in the command buffer: r3 buffer, r4 words */
#define F_NEW_VIEW   EA(0x002552A0)         /* r3 light, r4 index: a new view into the light's array at +0x1F0 */
#define F_LIGHT_AXES EA(0x00334D18)         /* r3 view, r4 light+0xB0: the view looks along the light */
#define F_FIT        EA(0x00257790)
#define F_WALK_VIEW  EA(0x00252538)         /* r3 scene, r4 view: its walks, then its draw lists (a view of the main frame's list: later) */
#define F_CELLS      EA(0x002524D0)         /* r3 scene: makes the lists of changed cells anew */
#define F_DELETE     EA(0x0004E658)         /* r3 object without owners */
#define F_END_JOBS   EA(0x002CF468)         /* r3 job manager without owners: its workload ends ... */
#define F_FREE       EA(0x003621E0)         /* ... and its memory is freed */
#define F_BEGIN      EA(0x002CEFA0)         /* r3 job manager: as many SPUs as it wants begin with its list */
#define COMMANDS     EA(0x009689A4)         /* -> the command buffer {begin, end, now, ..} */
#define SETTINGS     EA(0x00789954)         /* {float how far the shadows go, cascades, texels} */
#define DISTANCES    EA(0x0078AD84)         /* 7 floats: a detail level's distance, times the camera's +0x2A8 */
#define HEIGHT_COUNTS EA(0x00786C30)        /* float: heights count for less in a distance */
#define SWITCHES     EA(0x008E4B60)         /* 128 bits that decide between two forms of a thing (commands 6 and 14) */
#define SCENE        EA(0x00914E80)
#define MOVERS       (SCENE + 12u)
enum {
    H_FIT, H_KICK, H_WALK, H_DRAW, H_LISTS, H_CELL, H_HIDE, H_SHOW, H_OBJECT, HOOKS,
    M_JOINS = 0, M_LEAVES, M_MOVES, MARK_HOOKS,         /* who writes a line of the list of what can move */
    THING_LINE = 0x44,              /* of a thing that can move: its line in that list, -1: none */

    CELL_NEXT = 0x98,
    LIST = 56, LIST_LAST = 0x14, LIST_SIZE = 0x18,      /* in a cell: the shadow passes' list */

    /* a light */
    L_KIND = 0x14,                  /* -> its description: +0xC4 0 = the sun's kind, +0x154 2 = no shadow, 3 = a blurred map */
    L_AXES = 0xB0, L_VIEWS = 0x1F0, L_TEXELS = 0x270, L_SHARED = 0x278, L_LISTED = 0x27C, L_OWN_LIST = 0x27D,
    /* a view */
    V_OWNERS = 0x04, V_DELETED = 0x5A,
    V_FIT = 0x130,                  /* world -> map, row vector times matrix; the copy the jobs get (0xB1D28); its inverse */
    V_FIT_COPY = 0x180, V_FIT_BACK = 0x1C0,
    V_FLAGS = 0x284,                /* 2 = a cascade */
    V_DETAIL = 0x2A8, V_CAMERA = 0x2E0, V_EYE = 0x9B0,  /* of a camera: the detail levels' scale, the place they are measured from */
    V_JOBS = 0x700,                 /* {array, count}: 80 bytes a draw list job, +0x18 the draws it made */
    V_PLANES = 0x81C,               /* {array, count}: 32 bytes a plane {normal, distance, behind, in front}, inside when n.p >= d */
    V_MANAGER = 0x8A0,              /* the job manager its jobs go to, 0 until it needs one: +0 how many views have it */
    M_SPUS = 0x0C, M_LIST = 0x18, M_ROOM = 0x48, M_USED = 0x4C,        /* of a job manager: its list (0: not begun), the places in it, those taken in this frame */
    M_RUNS = 0x58, M_COUNTERS = 0x60, M_NEXT = 0x70, M_SIZE = 0x78,             /* nobody has waited for it; 4 of {u16 jobs that are not done, ..}; in the list of all */
    V_LISTED = 0x8B4,               /* it is in the main frame's list */
    V_BOUNDS = 0xA50,               /* the receivers in the map, -1..1: {x0, y0, z0, -}, {x1, y1, z1, -} */
    V_CASCADE = 0xA74,

    ENTRY = 72, IN_CHUNK = 128, CHUNK = ENTRY * IN_CHUNK,

    /* guest memory of our own. Nothing of the game's or the PC side's lies there (install checks) */
    OWN = 0x0E000000, OWN_SIZE = 0x00800000, OWN_LIGHT = OWN, OWN_VIEWS = OWN + 0x400, OWN_CELL = OWN + 0x1000,
    OWN_NOTHING = OWN + 0x1200,     /* a thing without anything to draw */
    OWN_MANAGERS = OWN + 0x2000,    /* 128 bytes for each part of a cascade */
    OWN_LISTS = OWN + 0x10000, BANKS = 3, BANK = (OWN_SIZE - 0x10000) / BANKS & ~0xFFFF,

    CASCADES = 3, USUAL = 2, PARTS = 2, TILE = SHST_TILE, WINDOW = SHST_WINDOW, PART_TILES = WINDOW / TILE, SPAN = PART_TILES + 1,
    ITEMS = 65536, CELLS = 1024, WATCHES = 24576, JOINTS = 1024, PLACES = 256, NODES = 512, EVENTS = 64, HALVES = 12,
    BUCKETS = 2048,

    /* A thing of many casters (one holds 1,561, all over the district) has a checksum for each square of the ground, so that a part that
     * changes costs only the tiles under it. The squares repeat: two that share a checksum are drawn anew together, which costs time only */
    BIG = 64, SQUARES = 32, SQUARE = 800,       /* casters; squares in each direction; their side (8 m) */
    BIG_STEP = 25,                              /* and it is asked again after so much of the camera's way at the earliest (25 cm) */

    HOLD = 90,                      /* frames without a movement until a thing counts as still ... */
    HOLD_NEW = 4,                   /* ... that was never seen moving */
    GUARD_CHUNKS = 8,               /* chunks of the cells compared in every frame (at 30 of them a second), whoever wrote into them */
    GUARD = 40,                     /* things asked again in every frame (the same), whatever the events say */
    GUARD_HZ = 30,
    UNSAID = 64,                    /* so many lines written without a mark, and the marks are not believed any more */
    ASK_WARM = 600, ASK_MOST = 2500,/* things looked at in one frame while the maps are being made; while they are in use */
    WARM_TILES = 6,
    AHEAD_TILES = 4, AHEAD_FAR = 15,/* tiles made ahead every other frame; how far from the camera: a window that touches it, in any direction */
    SUN_RESTS = 60, FAULT_WAIT = 120, MAX_FAULTS = 5,
    JUDGED = 600                    /* frames after which the casters drawn are held against the game's */
};
#define PIECES       EA(0x00112058)
static uint32_t kHook[HOOKS], kMarkHook[MARK_HOOKS];      /* kMarkHook: r3 the scene, r4 the thing */
static void where_they_are(void)
{
    const uint32_t hooks[HOOKS] = { EA(0x00257790), EA(0x002541E8), EA(0x00251490), EA(0x00254900), EA(0x00253CF8), EA(0x002520E0), EA(0x00112188), EA(0x00112178), EA(0x00112148) };
    const uint32_t marks[MARK_HOOKS] = { EA(0x00251DE0), EA(0x00251398), EA(0x002527A8) };
    memcpy(kHook, hooks, sizeof hooks);
    memcpy(kMarkHook, marks, sizeof marks);
}
static const char* const kCascade[] = { "far", "cascade 2", "cascade 1" };
#define DEEP   8.0f                 /* the map holds so many times the heights of the game's box */
#define BUCKET 64.0

enum { FREE, NEW, STILL, HIDDEN, MOVING };              /* a thing. NEW: not looked at yet, drawn with the moving ones */
enum { OUT_MOVED, OUT_HIDDEN, OUT_GONE, OUT_DETAIL, OUT_OTHER, OUTS };
static const char* const kOut[OUTS] = { "moved", "hidden or broken", "gone", "other detail level", "found by the guard" };
enum { ANEW_FIRST, ANEW_SUN, ANEW_HEIGHT, ANEW_ENGINE, ANEW_TEST, ANEWS };
static const char* const kAnew[ANEWS] = { "first use", "sun turned", "height", "draw engine", "test" };
enum { G_WARM, G_MANY, G_SHAPE, G_SUN, G_WAIT, G_BEHIND, G_FAILED, GAMES };         /* frames that were not ours, and why */
static const char* const kGame[GAMES] = { "map being made", "too much new at once", "a shape this file does not know", "sun turning", "waits after a fault",
                                          "many new things", "something failed" };

typedef struct { float a0, b0, a1, b1; } rect;          /* over the sun's plane, in the world's units: a to the map's right, b down */
typedef struct {
    int32_t next, before, bucket;                       /* the queue it waits in; bucket < 0: in none */
    double due;                                         /* asked again when the camera has travelled this far */
    uint32_t cell, slot, thing, objects, hash, places, born, moved_at, draws;
    uint8_t restless, seen_moving, always, by_switch, by_flag, watched;     /* by_flag: only a flag keeps it from being drawn */
    int32_t watch;                                      /* the first of its joints that are watched, -1 */
    uint32_t span;                                      /* bytes of its objects that were looked at */
    uint32_t* squares;                                  /* a big one's checksums */
    const char* why;                                    /* always: what about it is not known here */
} item;
typedef struct { uint32_t ea, array, count, last, size, slots; uint8_t* copy; int32_t* item; uint8_t seen, dirty; } cell;
typedef struct { uint32_t ea; int32_t item, next, before; uint8_t copy[64]; } watch;

enum { T_EMPTY, T_SENT, T_GOOD };
typedef struct { int32_t x, y; uint32_t seq, newest, stale, seen, from; uint8_t state; } tile;  /* seq: the last event it holds; newest: the last one over it;
                                                                                      stale: since this frame a thing in it has another detail level */
typedef struct {
    int used, side, base_x, base_y; float ku, kv, sz, tz0; uint32_t lost, last;     /* ku, kv: texels for each unit of the world */
    tile t[SHST_TILES_MAX * SHST_TILES_MAX];
} map;

typedef struct { uint32_t last, size, n; } list;                                    /* a chain of chunks: the one to start at, its size */
typedef struct { float x[3], y[3], sx, sy, sz, tx, ty, tz; } sun_map;
typedef struct { sun_map s; int u0, v0; float ku, kv; int n; float h[HALVES][3]; float px[4]; } shown;    /* the window's first texel in the world; what the
                                                                                      cascade shows: a x h0 + b x h1 >= h2, and a rectangle in the window */
enum { FOR_BARE, FOR_NEW, FOR_LATER, FORS };             /* tiles in sight that hold nothing; that lack a thing or two; that could wait */
typedef struct {
    uint32_t view, manager; int kicked, unread, kind; list l; int x, y, w, h;                /* tiles; what it is for: FOR_* */
    int n; uint16_t t[PART_TILES * PART_TILES]; uint32_t anew[SHST_TILES_MAX]; float zs, zo;
} part;
typedef struct {
    uint32_t view, light, kind, camera; int index, seen_fit, lights, now, want; uint32_t light_at;     /* now, want: this frame and the next one are ours */
    ppu_context fit;                                                                /* the arguments of its fit */
    uint32_t listed, listed_to;     /* the manager our jobs of this frame went to; its place after them */
    part p[PARTS]; list movers; int lay, movers_on; map* m; shown at;
    uint32_t turn;                  /* its frames that were drawn: what comes every other time goes by them */
    int n_empty; uint16_t empty[PARTS * PART_TILES * PART_TILES]; uint32_t empty_anew[SHST_TILES_MAX];
    int unread; float ratio; int measured; double guess; int guess_game, guess_good;            /* what the game lists against what the registry counts */
    uint64_t sum_ours, sum_game; uint32_t n_judged;
    /* the log */
    uint64_t frames, shown_again, ours, kept, fresh, movers_n, game_n, texels, tiles, game[GAMES], anew[ANEWS]; uint32_t most;
    uint64_t drawn_for[FORS], tiles_for[FORS], area_for[FORS], waiting; uint32_t longest;       /* waiting: tiles in sight with an older form in them */
} cascade;

static struct {
    int level, late, log, off, own, blocks; uint32_t redo_at, game_at;     /* (a test: PS3_PC_SHADOW_STILL_TEST) */ ppu_hook_fn was[HOOKS];
    int borrowed;                   /* our views' jobs are in the lists of cascades (walk_own) */
    uint32_t list_most, list_room;  /* such a list after ours, for the log */
    uint32_t frame, fits, event; int looked; time_t said;      /* fits: the cascades of this frame so far */
    cascade c[CASCADES]; map* maps;
    /* the things */
    item* it; rect* r; uint8_t* state; int32_t free, top; uint32_t n_state[MOVING + 1];
    cell* cells; int n_cells;
    watch* w; int n_watch;
    int32_t bucket[BUCKETS]; int64_t at_bucket; int behind; int32_t guard; int guard_cell; uint32_t guard_chunk;
    struct { uint64_t h; int32_t item, next; } *lost;   /* compare() */
    uint64_t out[OUTS], in;
    ppu_hook_fn mark_was[MARK_HOOKS]; uint32_t unsaid; /* (since the last line in the log) */ uint64_t marked, whole, looks;           /* marks; lines looked at for one, the whole list instead, pictures */
    double guard_hz, guard_at; float guard_chunks, guard_things;                                /* what the guards still have to do */
    /* the camera, as the walk's distance tests see it */
    float eye[3], reach[7], height, detail; uint32_t switches[4]; double travel; int have_eye;
    /* the sun */
    float a[3], b[3]; int have_sun; uint32_t sun_at;
    /* events of any thread */
    uint32_t event_ea[EVENTS], event_n, event_done; int sweep;
    /* the draw engine */
    uint32_t faults, wait; int n_faults;
    uint32_t bank_at, unpassed; list movers; uint32_t movers_at;
} S;
static struct { uint64_t *kept, *fresh, *movers, *game, *ours, *texels, *whole; } N[CASCADES];
static uint64_t* s_out[OUTS];

static void go_on(int h, ppu_context* c, ppu_hook_body body) { if (S.was[h]) S.was[h](c, body); else ppu_hook_call(c, body); }
static void stop(const char* why)
{
    if (S.off) return;
    S.off = 1;
    for (int i = 0; i < CASCADES; i++) S.c[i].want = 0;
    fprintf(stderr, "[shstill] still shadow maps are off: %s\n", why);
}
/* calls a function of the game's and leaves the registers as they were */
static uint32_t call(ppu_context* c, uint32_t f, uint32_t r3, uint32_t r4)
{
    const ppu_context keep = *c;
    c->gpr[3] = r3; c->gpr[4] = r4;
    ps3_indirect_call_to(c, f);
    const uint32_t r = (uint32_t)c->gpr[3];
    *c = keep;
    return r;
}
static float dot3(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static inline int mod(int v, int n) { const int r = v % n; return r < 0 ? r + n : r; }
static inline int down(float v) { return (int)floorf(v); }

/* ---- the tiles ---- */

static tile* tile_of(map* m, int x, int y) { return &m->t[mod(y, m->side) * m->side + mod(x, m->side)]; }
/* the tiles a thing lies over, as far as the map holds them; 0 = none. A texel more on every side: what rasterizing may touch */
static int tiles_under(const map* m, const rect* r, int* x0, int* y0, int* x1, int* y1)
{
    const float k = 1.f / TILE;
    const float a0 = (r->a0 * m->ku - 1.f) * k, a1 = (r->a1 * m->ku + 1.f) * k, b0 = (r->b0 * m->kv - 1.f) * k, b1 = (r->b1 * m->kv + 1.f) * k;
    const float bx = (float)m->base_x, by = (float)m->base_y, s = (float)m->side;
    if (!(a1 >= bx && a0 < bx + s && b1 >= by && b0 < by + s)) return 0;
    *x0 = a0 > bx ? down(a0) : m->base_x; *x1 = a1 < bx + s - 1.f ? down(a1) : m->base_x + m->side - 1;
    *y0 = b0 > by ? down(b0) : m->base_y; *y1 = b1 < by + s - 1.f ? down(b1) : m->base_y + m->side - 1;
    return 1;
}
static void put_in(int i)
{
    int x0, y0, x1, y1;
    S.it[i].born = ++S.event;
    for (int k = 0; k < SHST_MAPS; k++) {
        map* m = &S.maps[k];
        if (m->used && tiles_under(m, &S.r[i], &x0, &y0, &x1, &y1))
            for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) tile_of(m, x, y)->newest = S.event;
    }
}
/* The tiles that hold it are made anew. Another detail level may wait a little: until then the tile holds the old form beside the new one */
static void take_out(int i, int why)
{
    int x0, y0, x1, y1;
    S.out[why]++; pc_stat_add(s_out[why], 1);
    for (int k = 0; k < SHST_MAPS; k++) {
        map* m = &S.maps[k];
        if (m->used && tiles_under(m, &S.r[i], &x0, &y0, &x1, &y1))
            for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) {
                tile* t = tile_of(m, x, y);
                if (t->state == T_EMPTY || (t->seq < S.it[i].born && !t->stale)) continue;     /* (stale: it may hold an older form of it) */
                if (why != OUT_DETAIL || !S.late) { t->state = T_EMPTY; t->stale = 0; }
                else if (!t->stale) t->stale = S.frame;
            }
    }
}
static void empty_map(map* m, int c, int why)
{
    for (int i = 0; i < m->side * m->side; i++) { m->t[i].state = T_EMPTY; m->t[i].stale = 0; }
    S.c[c].anew[why]++;
    pc_stat_add(N[c].whole, 1);
}

/* ---- the queue of things to look at again ---- */

static void set_state(int i, int s) { S.n_state[S.state[i]]--; S.n_state[s]++; S.state[i] = (uint8_t)s; }
static void unqueue(int i)
{
    item* t = &S.it[i];
    if (t->bucket < 0) return;
    if (t->before >= 0) S.it[t->before].next = t->next; else S.bucket[t->bucket] = t->next;
    if (t->next >= 0) S.it[t->next].before = t->before;
    t->bucket = -1;
}
static void queue(int i, double due)
{
    item* t = &S.it[i];
    unqueue(i);
    int64_t k = (int64_t)floor(due / BUCKET);
    if (k < S.at_bucket) k = S.at_bucket;
    if (k > S.at_bucket + BUCKETS - 1) k = S.at_bucket + BUCKETS - 1;       /* (asked too early, put back then) */
    t->due = due; t->bucket = (int32_t)(k % BUCKETS); t->before = -1; t->next = S.bucket[t->bucket];
    if (t->next >= 0) S.it[t->next].before = i;
    S.bucket[t->bucket] = i;
}

/* ---- what a thing draws: the walk of job 205, for one entry ---- */

typedef struct { float m[12], a[3], at, b[3], bt; uint32_t objects, block; int hidden; } where;     /* its place, and that over the sun's plane */
typedef struct { uint32_t hash, places, draws, n_joint, span; rect r; float slack; int hidden, by_switch; const char* broken; uint32_t* squares; uint32_t joint[JOINTS]; } look;
typedef struct { uint32_t ea, size; uint16_t at; uint8_t level, boxed; rect box; } node;

static inline uint32_t mix(uint32_t h, uint32_t v) { h = (h ^ v) * 0x9E3779B1u; return h ^ h >> 15; }

static int nearer(const where* w, float x, float y, float z, uint32_t level, look* l)
{
    const float* m = w->m;
    const float d[3] = { x * m[0] + y * m[3] + z * m[6] + m[9] - S.eye[0], x * m[1] + y * m[4] + z * m[7] + m[10] - S.eye[1],
                         (x * m[2] + y * m[5] + z * m[8] + m[11] - S.eye[2]) * S.height };
    const float far = sqrtf(dot3(d, d)), reach = level < 7u ? S.reach[level] : 1e30f, s = fabsf(far - reach);
    if (!(s >= l->slack)) l->slack = s;
    return far < reach;
}
static rect box_over(const where* w, const uint8_t* p)
{
    const float s = (float)(1u << (p[0] & 31u)), t = (float)(1u << (p[4] & 31u));
    const float c[3] = { s * (int8_t)p[1], s * (int8_t)p[2], s * (int8_t)p[3] }, h[3] = { t * p[5], t * p[6], t * p[7] };
    const float a = dot3(c, w->a) + w->at, b = dot3(c, w->b) + w->bt;
    const float ea = h[0] * fabsf(w->a[0]) + h[1] * fabsf(w->a[1]) + h[2] * fabsf(w->a[2]);
    const float eb = h[0] * fabsf(w->b[0]) + h[1] * fabsf(w->b[1]) + h[2] * fabsf(w->b[2]);
    return (rect){ a - ea, b - eb, a + ea, b + eb };
}
static void place(where* w, const where* in, const uint8_t* e)              /* e: an entry, or a command 11 */
{
    float m[12];
    for (int i = 0; i < 12; i++) m[i] = bef(e + 24 + 4 * i);
    if (!in) memcpy(w->m, m, sizeof m);
    else for (int r = 0; r < 4; r++) for (int k = 0; k < 3; k++)
        w->m[3 * r + k] = m[3 * r] * in->m[k] + m[3 * r + 1] * in->m[3 + k] + m[3 * r + 2] * in->m[6 + k] + (r == 3 ? in->m[9 + k] : 0.f);
    for (int r = 0; r < 3; r++) { w->a[r] = dot3(w->m + 3 * r, S.a); w->b[r] = dot3(w->m + 3 * r, S.b); }
    w->at = dot3(w->m + 9, S.a); w->bt = dot3(w->m + 9, S.b);
    w->objects = be32(e + 16); w->block = be32(e + 20);
    w->hidden = gok(w->block) && vm_base[w->block];
}

/* the squares a caster lies over get its checksum. The sum does not ask for an order */
static void over_squares(uint32_t* sq, const rect* r, uint32_t h)
{
    const float k = 1.f / SQUARE;
    int x0 = 0, x1 = SQUARES - 1, y0 = 0, y1 = SQUARES - 1;
    if (r && r->a1 - r->a0 < (float)SQUARE * (SQUARES - 2)) { x0 = down(r->a0 * k); x1 = down(r->a1 * k); }
    if (r && r->b1 - r->b0 < (float)SQUARE * (SQUARES - 2)) { y0 = down(r->b0 * k); y1 = down(r->b1 * k); }
    for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) sq[(y & (SQUARES - 1)) * SQUARES + (x & (SQUARES - 1))] += h;
}
/* The joints met in this walk, with a checksum of their place. stamp: the walk they were met in */
static struct { uint32_t ea, stamp, place; } s_met[2 * JOINTS];
static uint32_t s_met_stamp;
/* squares: SQUARES x SQUARES checksums to fill in, or NULL; watched: its joints are compared elsewhere, their places do not belong into those */
static void look_at(const uint8_t* entry, look* l, uint32_t* squares, int watched)
{
    where w[PLACES]; node st[NODES];
    s_met_stamp++;
    int n_w = 1, sp = 1, nodes = 0;
    memset(l, 0, offsetof(look, joint));
    l->squares = squares;
    if (squares) memset(squares, 0, SQUARES * SQUARES * sizeof *squares);
    l->slack = 1e9f; l->r = (rect){ 1e9f, 1e9f, -1e9f, -1e9f };
    place(&w[0], NULL, entry);
    for (int i = 0; i < 12; i++) if (!(fabsf(w[0].m[i]) < 1e6f)) { l->broken = "its place is no place"; return; }
    for (int i = 0; i < 12; i++) l->places = mix(l->places, be32(entry + 24 + 4 * i));
    st[0] = (node){ .ea = be32(entry + 4), .size = be32(entry + 8) & 0xFFFFu, .level = 7 };
#define GO(e, s, l2, b, bx) do { const uint32_t e_ = (e), s_ = (s); if (s_) { if (sp == NODES) { l->broken = "too many branches"; return; } \
        st[sp++] = (node){ .ea = e_, .size = s_, .at = n.at, .level = (uint8_t)(l2), .boxed = (uint8_t)(b), .box = (bx) }; } } while (0)
    while (sp) {
        const node n = st[--sp];
        if (++nodes > 16384 || !gok(n.ea) || n.ea + n.size > 0xC0000000u) { l->broken = nodes > 16384 ? "too many commands" : "commands outside of the memory"; return; }
        const where* at = &w[n.at];
        const uint8_t *const from = vm_base + n.ea, *const end = from + n.size, *p = from;
        struct { const uint8_t* end; rect r; } in[16]; int d = 0;           /* the boxes this command is in */
        while (p < end) {
            while (d && p >= in[d - 1].end) d--;
            const int boxed = d ? 1 : n.boxed; const rect box = d ? in[d - 1].r : n.box;
            const uint32_t lvl = p[1], level = n.level;
#define P16 4.f * (int16_t)be16(p + 2), 4.f * (int16_t)be16(p + 4), 4.f * (int16_t)be16(p + 6)
#define PF  bef(p + 8), bef(p + 12), bef(p + 16)
            switch (p[0]) {
            case 0: p = be16(p + 2) ? p + be16(p + 2) : end; break;
            case 1:
                if (d == 16) { l->broken = "too many boxes in each other"; return; }
                in[d].end = p + 12 + be16(p + 2); in[d].r = box_over(at, p + 4); d++;
                p += 12; break;
            case 2: { const rect r = box_over(at, p + 4); GO(be32(p + 12), be16(p + 2), level, 1, r); p += 16; break; }
            case 3: p += level <= lvl || nearer(at, P16, lvl, l) ? 12u : 12u + be16(p + 8); break;
            case 4:
                if (level <= lvl) GO(be32(p + 12), be16(p + 8), level, boxed, box);
                else if (nearer(at, P16, lvl, l)) GO(be32(p + 12), be16(p + 8), lvl, boxed, box);
                p += 16; break;
            case 6:
                l->by_switch = 1;
                if (!(S.switches[p[22] >> 5 & 3u] >> (p[22] & 31u) & 1u)) { GO(be32(p + 16), be16(p + 20), level, boxed, box); p += 24; break; }
                /* fall through */
            case 5:
                if (level <= lvl) GO(be32(p + 12), be16(p + 8), level, boxed, box);
                else if (nearer(at, P16, lvl, l)) GO(be32(p + 12), be16(p + 8), lvl, boxed, box);
                else GO(be32(p + 16), be16(p + 20), level, boxed, box);
                p += 24; break;
            case 7:                                     /* a caster: u16 +2 passes and object, +4 material */
                if (p[2] >> 5 & 2u) {
                    const uint32_t o = at->objects + (be16(p + 2) & 0x1FFFu) * 32u;
                    if (!gok(o)) { l->broken = "an object outside of the memory"; return; }
                    if (o - at->objects + 32u > l->span && at == &w[0]) l->span = o - at->objects + 32u;
                    if (at->hidden || vm_base[o] & 0x40u) { l->hidden++; p += 8; break; }
                    const uint32_t joint = g32(o + 12u);
                    uint32_t h = mix(mix(mix(mix(mix(0u, be32(p + 4)), o), g32(o + 4u)), g32(o + 8u)), vm_base[o] & 0x20u);
                    if (gok(at->block)) h = mix(mix(h, g32(at->block + 0x18u)), g32(at->block + 0x1Cu));     /* its parts that are on */
                    l->hash = mix(l->hash, h);
                    uint32_t k = (joint >> 4) * 0x9E3779B1u >> 21;              /* (2 x JOINTS places, at most half of them taken) */
                    while (s_met[k].stamp == s_met_stamp && s_met[k].ea != joint) k = (k + 1u) & (2u * JOINTS - 1u);
                    if (s_met[k].stamp != s_met_stamp) {
                        if (l->n_joint == JOINTS || !gok(joint)) { l->broken = l->n_joint == JOINTS ? "too many joints" : "a joint outside of the memory"; return; }
                        l->joint[l->n_joint++] = joint;
                        uint32_t place = 0;
                        for (uint32_t q = 0; q < 64u; q += 4u) { const uint32_t v = g32(joint + q); l->places = mix(l->places, v); place = mix(place, v); }
                        s_met[k].stamp = s_met_stamp; s_met[k].ea = joint; s_met[k].place = place;
                    }
                    if (squares) over_squares(squares, boxed ? &box : NULL, watched ? h : mix(h, s_met[k].place));
                    l->draws++;
                    if (!boxed) l->r = (rect){ -1e6f, -1e6f, 1e6f, 1e6f };
                    else {
                        if (box.a0 < l->r.a0) l->r.a0 = box.a0;
                        if (box.b0 < l->r.b0) l->r.b0 = box.b0;
                        if (box.a1 > l->r.a1) l->r.a1 = box.a1;
                        if (box.b1 > l->r.b1) l->r.b1 = box.b1;
                    }
                }
                p += 8; break;
            case 8: case 9: p += 8; break;
            case 10: GO(be32(p + 4), be16(p + 2), level, boxed, box); p += 24; break;       /* (shadow walks do not ask where it faces) */
            case 11: {
                const uint32_t size = be32(p + 8) & 0xFFFFu;
                if (size) {
                    if (n_w == PLACES || sp == NODES) { l->broken = "too many places in it"; return; }
                    place(&w[n_w], at, p);
                    st[sp++] = (node){ .ea = be32(p + 4), .size = size, .at = (uint16_t)n_w++, .level = n.level, .boxed = (uint8_t)boxed, .box = box };
                }
                p += 72; break;
            }
            case 12:
                if (level <= lvl) GO(be32(p + 4), be16(p + 2), level, boxed, box);
                else if (nearer(at, PF, lvl, l)) GO(be32(p + 4), be16(p + 2), lvl, boxed, box);
                p += 20; break;
            case 14:
                l->by_switch = 1;
                if (!(S.switches[p[26] >> 5 & 3u] >> (p[26] & 31u) & 1u)) { GO(be32(p + 20), be16(p + 24), level, boxed, box); p += 28; break; }
                /* fall through */
            case 13:
                if (level <= lvl) GO(be32(p + 4), be16(p + 2), level, boxed, box);
                else if (nearer(at, PF, lvl, l)) GO(be32(p + 4), be16(p + 2), lvl, boxed, box);
                else GO(be32(p + 20), be16(p + 24), level, boxed, box);
                p += 28; break;
            default: l->broken = "a command this file does not know"; return;
            }
        }
    }
#undef GO
#undef P16
#undef PF
}

/* ---- the things ---- */

static const uint8_t* live(int i)                       /* its entry in the game's memory; NULL: not the one it was */
{
    const cell* c = &S.cells[S.it[i].cell];
    const uint32_t k = S.it[i].slot, e = c->size && k / IN_CHUNK < c->count ? g32(c->array + 4u * (k / IN_CHUNK)) : 0u;
    if (!gok(e)) return NULL;
    const uint8_t* p = vm_base + e + ENTRY * (k % IN_CHUNK);
    return p[0] == 11 && !memcmp(p + 4, c->copy + (size_t)ENTRY * k + 4, 20) ? p : NULL;
}
static uint32_t hold(const item* t) { return t->always ? 0xFFFFFFFFu : !t->seen_moving ? HOLD_NEW : (uint32_t)HOLD << (t->restless < 4 ? t->restless : 4); }

static void unwatch(int i)
{
    item* t = &S.it[i];
    while (t->watch >= 0) {
        const int32_t k = t->watch, end = --S.n_watch;
        t->watch = S.w[k].next;
        if (t->watch >= 0) S.w[t->watch].before = -1;
        if (k == end) continue;
        S.w[k] = S.w[end];                              /* the last one fills the gap */
        if (S.w[k].before >= 0) S.w[S.w[k].before].next = k; else S.it[S.w[k].item].watch = k;
        if (S.w[k].next >= 0) S.w[S.w[k].next].before = k;
    }
}
static void watch_joints(int i, const look* l)
{
    unwatch(i);
    item* t = &S.it[i];
    for (uint32_t k = 0; k < l->n_joint; k++) {
        if (S.n_watch == WATCHES) { t->always = 1; t->why = "no room to watch its joints"; return; }
        watch* w = &S.w[S.n_watch];
        w->ea = l->joint[k]; w->item = i; w->before = -1; w->next = t->watch; memcpy(w->copy, vm_base + w->ea, 64);
        if (t->watch >= 0) S.w[t->watch].before = S.n_watch;
        t->watch = S.n_watch++;
    }
}
/* another place than in the last frame */
static void moved(int i)
{
    item* t = &S.it[i];
    if (S.state[i] == STILL) { take_out(i, OUT_MOVED); if (t->seen_moving && t->restless < 8) t->restless++; }
    if (S.state[i] != MOVING) { unqueue(i); set_state(i, MOVING); }
    t->seen_moving = 1; t->watched = 1; t->moved_at = S.frame;
}
/* A big one has changed: only the tiles over the squares whose checksum did are made anew. It stays as old as it was, for the others hold it */
static int squares_apart(const uint32_t* was, const uint32_t* now, float a0, float a1, float b0, float b1)
{
    const float k = 1.f / SQUARE;
    const int x0 = down(a0 * k), x1 = down(a1 * k), y0 = down(b0 * k), y1 = down(b1 * k);
    for (int y = y0; y <= y1 && y < y0 + SQUARES; y++) for (int x = x0; x <= x1 && x < x0 + SQUARES; x++) {
        const int q = (y & (SQUARES - 1)) * SQUARES + (x & (SQUARES - 1));
        if (was[q] != now[q]) return 1;
    }
    return 0;
}
static void change_big(int i, const look* l, int why)
{
    item* t = &S.it[i];
    const rect o = S.r[i], r = { o.a0 < l->r.a0 ? o.a0 : l->r.a0, o.b0 < l->r.b0 ? o.b0 : l->r.b0, o.a1 > l->r.a1 ? o.a1 : l->r.a1, o.b1 > l->r.b1 ? o.b1 : l->r.b1 };
    int x0, y0, x1, y1;
    S.out[why]++; pc_stat_add(s_out[why], 1);
    for (int k = 0; k < SHST_MAPS; k++) {
        map* m = &S.maps[k];
        if (!m->used || !tiles_under(m, &r, &x0, &y0, &x1, &y1)) continue;
        for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) {
            tile* q = tile_of(m, x, y);
            if (q->state == T_EMPTY || !squares_apart(t->squares, l->squares, ((float)(x * TILE) - 1.f) / m->ku, ((float)((x + 1) * TILE) + 1.f) / m->ku,
                                                      ((float)(y * TILE) - 1.f) / m->kv, ((float)((y + 1) * TILE) + 1.f) / m->kv)) continue;
            if (why != OUT_DETAIL || !S.late) { q->state = T_EMPTY; q->stale = 0; }
            else if (!q->stale) q->stale = S.frame;
        }
    }
    memcpy(t->squares, l->squares, SQUARES * SQUARES * sizeof *t->squares);
}
/* looks at it again and puts what is different into the maps */
static void ask(int i, int why)
{
    static uint32_t squares[SQUARES * SQUARES];
    static look l;                                      /* (the main thread's, like all of this) */
    item* t = &S.it[i];
    const uint8_t* e = live(i);
    if (!e) { S.cells[t->cell].dirty = 1; queue(i, S.travel + 1.0); return; }       /* (the comparison of the next frame finds out) */
    look_at(e, &l, t->squares ? squares : NULL, t->watched);
    if (l.broken) {                                     /* something this file does not know: drawn in every frame, as ever */
        if (S.state[i] == STILL) take_out(i, OUT_OTHER);
        unqueue(i); set_state(i, MOVING); t->always = 1; t->draws = l.draws; t->why = l.broken;
        return;
    }
    if (l.draws > BIG && !t->squares && (t->squares = calloc(SQUARES * SQUARES, sizeof *t->squares)) != NULL) look_at(e, &l, squares, t->watched);
    const int was = S.state[i];
    t->span = l.span;
    if (was == STILL && l.hash != t->hash && l.draws && t->squares) {
        change_big(i, &l, why);
        t->hash = l.hash; t->draws = l.draws; t->by_switch = (uint8_t)l.by_switch; S.r[i] = l.r;
        if (t->watched) watch_joints(i, &l);
        if (t->always) { take_out(i, OUT_OTHER); unqueue(i); set_state(i, MOVING); return; }
        S.in++;
    }
    if (was == STILL && !t->watched && l.hash == t->hash && l.places != t->places) { watch_joints(i, &l); t->places = l.places; moved(i); return; }
    if (was != STILL || l.hash != t->hash) {
        if (was == STILL) take_out(i, l.hidden && !l.draws ? OUT_HIDDEN : why);
        t->hash = l.hash; t->draws = l.draws; t->by_switch = (uint8_t)l.by_switch; S.r[i] = l.r;
        t->by_flag = l.hidden && !l.draws; t->places = l.places;
        if (t->squares) memcpy(t->squares, squares, sizeof squares);
        if (t->watched) watch_joints(i, &l);
        if (t->always) { unqueue(i); set_state(i, MOVING); return; }            /* no room to watch it */
        set_state(i, l.draws ? STILL : HIDDEN);
        if (l.draws) { put_in(i); S.in++; }
    }
    t->places = l.places;
    const float least = t->squares ? (float)BIG_STEP : 0.01f;
    queue(i, S.travel + (l.slack - 0.01f > least ? l.slack - 0.01f : least));
}
static void again(int i) { if (S.state[i] == STILL || S.state[i] == HIDDEN) queue(i, S.travel); }

static void leave(int i, int why)
{
    if (S.state[i] == STILL) take_out(i, why);
    unqueue(i); unwatch(i); set_state(i, FREE);
    free(S.it[i].squares); S.it[i].squares = NULL;
    S.it[i].next = S.free; S.free = i;
}
static int enter(uint32_t c, uint32_t slot, const uint8_t* e)
{
    int i = S.free;
    if (i >= 0) S.free = S.it[i].next;
    else if (S.top < ITEMS) i = S.top++;
    else { stop("more things than there is room for"); return -1; }
    item* t = &S.it[i];
    memset(t, 0, sizeof *t);
    t->bucket = -1; t->watch = -1; t->cell = c; t->slot = slot; t->thing = be32(e + 12); t->objects = be32(e + 16); t->moved_at = S.frame;
    t->watched = c == 0;                                /* what can move is compared in every frame, joints and all */
    if (c == 0) set_state(i, MOVING); else { set_state(i, NEW); queue(i, S.travel); }
    return i;
}

/* the same place, but for noise far below a texel (0.2 mm; the turn: 0.2 mm at 100 m) */
static inline int same_place(const uint8_t* a, const uint8_t* b, int n, int row)
{
    __m128i d = _mm_setzero_si128();                    /* (12 or 16 numbers: no call for so little) */
    for (int i = 0; i < n; i += 4) d = _mm_or_si128(d, _mm_xor_si128(_mm_loadu_si128((const __m128i*)(a + 4 * i)), _mm_loadu_si128((const __m128i*)(b + 4 * i))));
    if (_mm_movemask_epi8(_mm_cmpeq_epi8(d, _mm_setzero_si128())) == 0xFFFF) return 1;
    for (int i = 0; i < n; i++) if (!(fabsf(bef(a + 4 * i) - bef(b + 4 * i)) <= (i / row == 3 ? 0.02f : 2e-6f))) return 0;
    return 1;
}
static int in_use(const uint8_t* e, uint32_t slot) { return e[0] == 11 && be32(e + 8) && !(slot >= IN_CHUNK && slot % IN_CHUNK == 0u); }

static uint64_t name_of(const uint8_t* e)               /* of an entry: its thing, its commands and its place */
{
    uint64_t h = 0x9E3779B97F4A7C15ull;
    for (int i = 4; i < ENTRY; i += 4) { h = (h ^ be32(e + i)) * 0xFF51AFD7ED558CCDull; h ^= h >> 32; }
    return h * 0xC4CEB9FE1A85EC53ull;
}
/* -> lines whose thing moved, came or went */
static uint32_t compare(uint32_t ci)
{
    static const uint8_t none[CHUNK];
    uint32_t news = 0;
    cell* c = &S.cells[ci];
    const uint32_t chunks = c->size ? c->count : 0u, had = c->slots / IN_CHUNK;      /* (size 0: the walk leaves the cell out) */
    if (chunks > had) {
        uint8_t* copy = realloc(c->copy, (size_t)chunks * CHUNK);
        if (copy) c->copy = copy;
        int32_t* it = copy ? realloc(c->item, (size_t)chunks * IN_CHUNK * sizeof *it) : NULL;
        if (it) c->item = it;
        if (!copy || !it) { stop("out of memory"); return 0; }
        memset(copy + (size_t)had * CHUNK, 0, (size_t)(chunks - had) * CHUNK);
        for (uint32_t k = c->slots; k < chunks * IN_CHUNK; k++) it[k] = -1;
        c->slots = chunks * IN_CHUNK;
    }
    /* A list made anew has the same things in other slots: first who is not where it was, then who came. */
    int32_t head[256]; int n_lost = 0, changed = 0;
    for (int turn = 0; turn < 2 && (turn == 0 || changed); turn++) {
        if (turn) {
            memset(head, 0xFF, sizeof head);
            for (int k = 0; k < n_lost; k++) { const int h = (int)(S.lost[k].h >> 56); S.lost[k].next = head[h]; head[h] = k; }
        }
        for (uint32_t k = 0; k < c->slots / IN_CHUNK; k++) {
            const uint32_t ea = k < chunks ? g32(c->array + 4u * k) : 0u;
            const uint8_t* now = gok(ea) ? vm_base + ea : none;
            uint8_t* was = c->copy + (size_t)k * CHUNK;
            if (!memcmp(was, now, CHUNK)) continue;
            for (uint32_t s = k * IN_CHUNK, e = s + IN_CHUNK; s < e; s++, was += ENTRY, now += ENTRY) {
                if (!memcmp(was, now, ENTRY)) continue;
                const int i = c->item[s], use = in_use(now, s);
                if (!turn) {
                    if (i >= 0 && use && !memcmp(was + 4, now + 4, 20)) {
                        if (!same_place(was + 24, now + 24, 12, 3)) { memcpy(was, now, ENTRY); moved(i); news++; }
                        continue;
                    }
                    changed = 1; news++;
                    if (i >= 0) { S.lost[n_lost].h = name_of(was); S.lost[n_lost++].item = i; c->item[s] = -1; }
                    continue;
                }
                if (i >= 0) continue;
                memcpy(was, now, ENTRY);
                if (!use) continue;
                const uint64_t h = name_of(now);
                int32_t q = head[h >> 56];
                while (q >= 0 && (S.lost[q].h != h || S.lost[q].item < 0)) q = S.lost[q].next;
                if (q < 0) { c->item[s] = enter(ci, s, now); if (S.off) return news; continue; }
                c->item[s] = S.lost[q].item; S.it[S.lost[q].item].slot = s; S.lost[q].item = -1;
            }
        }
    }
    for (int k = 0; k < n_lost; k++) if (S.lost[k].item >= 0) leave(S.lost[k].item, OUT_GONE);
    c->dirty = 0;
    return news;
}
/* The first cell without holding all of it against its copy: only the lines somebody marked. 0: it has to be compared whole (what is not marked any
 * more then is no loss: that sees every line) */
static int compare_marked(void)
{
    mover_lines* const m = &g_mover_lines;
    const cell* c = &S.cells[0];
    const uint32_t lines = c->count * IN_CHUNK;
    if (mover_lines_take_all(m) || c->dirty || !c->size || c->slots < lines || lines > MOVER_LINES) return 0;
    for (uint32_t w = 0; w < lines / 32u; w++) {
        for (uint32_t bits = mover_lines_take(m, w); bits; bits &= bits - 1u) {
            const uint32_t s = w * 32u + (uint32_t)__builtin_ctz(bits), e = g32(c->array + 4u * (s / IN_CHUNK));
            if (!gok(e)) return 0;
            const uint8_t* now = vm_base + e + ENTRY * (s % IN_CHUNK);
            uint8_t* was = c->copy + (size_t)ENTRY * s;
            const int i = c->item[s];
            S.marked++;
            if (i < 0 || !in_use(now, s) || memcmp(was + 4, now + 4, 20)) return 0;      /* another thing, or none: that is more than a place */
            if (!same_place(was + 24, now + 24, 12, 3)) { memcpy(was, now, ENTRY); moved(i); }
        }
    }
    return 1;
}
/* how much of its round a guard makes in this picture: n for each 1/30 s, evenly, and never more than n */
static int guard_share(float* owed, int n, double pictures)
{
    *owed += (float)(n * pictures);
    if (!(*owed < (float)n)) *owed = (float)n;
    const int now = (int)*owed;
    *owed -= (float)now;
    return now;
}
static void drop_cell(cell* c)
{
    for (uint32_t k = 0; k < c->slots; k++) if (c->item[k] >= 0) leave(c->item[k], OUT_GONE);
    free(c->copy); free(c->item);
    memset(c, 0, sizeof *c);
}
/* the cells of the scene: the comparison only looks into those whose lists were made anew, and into the first one */
static void cells(double pictures)
{
    int hint = 1, left = CELLS;
    S.cells[0].ea = MOVERS;
    for (int i = 0; i < S.n_cells; i++) S.cells[i].seen = 0;
    if (!S.n_cells) S.n_cells = 1;
    S.cells[0].seen = 1;
    for (uint32_t ea = g32(SCENE); ea; ea = g32(ea + CELL_NEXT)) {
        if (!gok(ea) || !--left) { stop("the chain of cells is not what it was taken for"); return; }
        if (ea == MOVERS) continue;
        int i = hint, empty = -1;
        for (int k = 0; k < S.n_cells; k++, i = i + 1 < S.n_cells ? i + 1 : 1) {
            if (i >= S.n_cells) i = 1;
            if (S.cells[i].ea == ea) break;
        }
        if (S.n_cells < 2 || S.cells[i].ea != ea) {
            for (int k = 1; k < S.n_cells && empty < 0; k++) if (!S.cells[k].ea) empty = k;
            if (empty < 0) { if (S.n_cells == CELLS) { stop("more cells than there is room for"); return; } empty = S.n_cells++; }
            i = empty; S.cells[i].ea = ea; S.cells[i].dirty = 1;
        }
        S.cells[i].seen = 1; hint = i + 1;
    }
    for (int i = 0; i < S.n_cells && !S.off; i++) {
        cell* c = &S.cells[i];
        if (!c->ea) continue;
        if (!c->seen) { drop_cell(c); continue; }
        const uint32_t l = c->ea + LIST, h[4] = { g32(l), g32(l + 4u), g32(l + LIST_LAST), g32(l + LIST_SIZE) };
        if (h[0] != c->array || h[1] != c->count || h[2] != c->last || h[3] != c->size) {
            c->array = h[0]; c->count = h[1]; c->last = h[2]; c->size = h[3]; c->dirty = 1;
            if (c->count > 4096u || (c->count && !gok(c->array))) { stop("a cell's list is not what it was taken for"); return; }
        }
        if (i == 0 && g_mover_lines.on) { S.looks++; if (compare_marked()) continue; S.whole++; compare(0); continue; }
        if (c->dirty || i == 0) compare((uint32_t)i);
    }
    /* and a few of the others in turn; of the first one, too, when only its marks are looked at */
    const int first = g_mover_lines.on ? 0 : 1;
    for (int n = guard_share(&S.guard_chunks, GUARD_CHUNKS, pictures), left = S.n_cells; n > 0 && left > 0 && !S.off;) {
        if (S.guard_cell < first || S.guard_cell >= S.n_cells) { S.guard_cell = first; S.guard_chunk = 0; if (S.n_cells <= first) break; }
        cell* c = &S.cells[S.guard_cell];
        const uint32_t k = S.guard_chunk++, e = c->size && k < c->count && k < c->slots / IN_CHUNK ? g32(c->array + 4u * k) : 0u;
        if (!gok(e)) { S.guard_cell++; S.guard_chunk = 0; left--; continue; }
        if (memcmp(c->copy + (size_t)k * CHUNK, vm_base + e, CHUNK)) {
            const uint32_t news = compare((uint32_t)S.guard_cell);
            if (S.guard_cell == 0 && g_mover_lines.on && (S.unsaid += news) >= UNSAID) {
                __atomic_store_n(&g_mover_lines.on, 0u, __ATOMIC_RELAXED);
                fprintf(stderr, "[shstill] %u lines of what can move were written without a mark: the list is compared whole again\n", S.unsaid);
            }
        }
        n--;
    }
}
static void joints(void)
{
    for (int k = 0; k < S.n_watch; k++) {
        if (k + 24 < S.n_watch) _mm_prefetch((const char*)vm_base + S.w[k + 24].ea, _MM_HINT_T0);
        watch* w = &S.w[k];
        if (same_place(w->copy, vm_base + w->ea, 16, 4)) continue;
        memcpy(w->copy, vm_base + w->ea, 64);
        if (S.state[w->item] != NEW) moved(w->item);
    }
}
/* hidden, shown: what the hooks have noted */
static void events(void)
{
    const uint32_t n = __atomic_load_n(&S.event_n, __ATOMIC_ACQUIRE);
    if (n - S.event_done > EVENTS) { S.event_done = n; S.sweep = S.top; return; }           /* more than fit: everything is asked */
    if (S.event_done == n) return;
    uint32_t ea[EVENTS]; int m = 0; uint64_t may = 0;
    for (; S.event_done != n; S.event_done++) {
        const uint32_t v = S.event_ea[S.event_done % EVENTS];
        if (v & 1u) { for (int i = 0; i < S.top; i++) if ((v & ~1u) - S.it[i].objects < (S.it[i].span > 32u * 256u ? S.it[i].span : 32u * 256u)) again(i); }        /* one object (rare) */
        else { ea[m++] = v; may |= 1ull << (v >> 4 & 63u); }
    }
    if (m) for (int i = 0; i < S.top; i++) {
        const uint32_t t = S.it[i].thing;
        if (may >> (t >> 4 & 63u) & 1u) for (int k = 0; k < m; k++) if (ea[k] == t) { again(i); break; }
    }
}
static void camera(uint32_t view)
{
    const uint32_t v = g32(view + V_CAMERA);
    if (!gok(v)) return;
    const float eye[3] = { gf(v + V_EYE), gf(v + V_EYE + 4u), gf(v + V_EYE + 8u) }, detail = gf(v + V_DETAIL);
    const float d[3] = { eye[0] - S.eye[0], eye[1] - S.eye[1], eye[2] - S.eye[2] };
    double by = S.have_eye ? sqrtf(dot3(d, d)) + 12000.f * fabsf(detail - S.detail) : 1e9;                 /* 12000: the last distance but one; behind the last is nothing */
    if (!(by < 1e9)) by = BUCKET * BUCKETS;
    S.travel += by; S.have_eye = 1; S.detail = detail; S.height = gf(HEIGHT_COUNTS);
    memcpy(S.eye, eye, sizeof eye);
    for (int i = 0; i < 7; i++) S.reach[i] = gf(DISTANCES + 4u * (uint32_t)i) * detail;
    uint32_t sw[4];
    for (int i = 0; i < 4; i++) sw[i] = g32(SWITCHES + 12u - 4u * (uint32_t)i);
    if (memcmp(sw, S.switches, sizeof sw)) {
        memcpy(S.switches, sw, sizeof sw);
        for (int i = 0; i < S.top; i++) if (S.it[i].by_switch) again(i);
    }
}
/* the queue as far as the camera has come, at most so many things */
static void due(int most)
{
    const int64_t now = (int64_t)floor(S.travel / BUCKET);
    S.behind = 0;
    if (now - S.at_bucket >= BUCKETS) S.at_bucket = now - (BUCKETS - 1);
    for (;; S.at_bucket++) {
        for (int i = S.bucket[S.at_bucket % BUCKETS], next; i >= 0; i = next) {
            next = S.it[i].next;
            if (S.it[i].due > S.travel) { if (S.at_bucket < now) { const double d = S.it[i].due; S.at_bucket++; queue(i, d); S.at_bucket--; } continue; }
            if (!most--) { S.behind = 1; return; }
            ask(i, OUT_DETAIL);
        }
        if (S.at_bucket >= now) return;
    }
}
/* once a frame, at its first kick: what has changed since the last one */
static void things(ppu_context* c, uint32_t view, int ours)
{
    const double now = inf1_shadow_seconds(), took = now - S.guard_at;
    const double pictures = S.guard_hz > 0.0 && took >= 0.0 && took * S.guard_hz < 1.0 ? took * S.guard_hz : 1.0;        /* of the guards' own */
    S.guard_at = now;
    call(c, F_CELLS, SCENE, 0);
    camera(view);
    cells(pictures);
    if (S.off) return;
    events();
    joints();
    for (int i = 0; i < S.top; i++)
        if (S.state[i] == MOVING && S.frame - S.it[i].moved_at >= hold(&S.it[i])) { set_state(i, NEW); queue(i, S.travel); }
    due(ours ? ASK_MOST : ASK_WARM);
    int n = guard_share(&S.guard_things, GUARD, pictures);
    if (S.sweep > 0) { n = S.sweep < 1000 ? S.sweep : 1000; S.sweep -= n; }
    for (int left = S.top; n > 0 && left > 0; left--) {
        if (++S.guard >= S.top) S.guard = 0;
        if (S.state[S.guard] == STILL || S.state[S.guard] == HIDDEN) { ask(S.guard, OUT_OTHER); n--; }
    }
}

/* ---- what a cascade shows ---- */

static int measure(uint32_t view, shown* o)
{
    float m[16]; sun_map* s = &o->s;
    for (int i = 0; i < 16; i++) { m[i] = gf(view + V_FIT + 4u * (uint32_t)i); if (!isfinite(m[i])) return 0; }
    if (fabsf(m[3]) > 1e-7f || fabsf(m[7]) > 1e-7f || fabsf(m[11]) > 1e-7f || fabsf(m[15] - 1.f) > 1e-5f) return 0;     /* a parallel map */
    for (int k = 0; k < 3; k++) { s->x[k] = m[4 * k]; s->y[k] = m[4 * k + 1]; }
    s->sx = sqrtf(dot3(s->x, s->x)); s->sy = sqrtf(dot3(s->y, s->y)); s->sz = -m[10];
    s->tx = m[12]; s->ty = m[13]; s->tz = m[14];
    if (!(s->sx > 1e-7f && s->sx < 1e-2f && s->sy > 1e-7f && s->sy < 1e-2f && s->sz > 1e-7f && s->sz < 1e-2f)) return 0;
    if (fabsf(m[2]) > 1e-3f * s->sz || fabsf(m[6]) > 1e-3f * s->sz) return 0;                 /* depth is height, whatever the sun's direction */
    /* the window lies on whole texels of the world */
    const float u = -512.f - 512.f * s->tx, v = -512.f + 512.f * s->ty;
    o->u0 = (int)lrintf(u); o->v0 = (int)lrintf(v);
    if (!(fabsf(u) < 1e6f && fabsf(v) < 1e6f) || fabsf(u - (float)o->u0) > 0.02f || fabsf(v - (float)o->v0) > 0.02f) return 0;
    o->ku = 512.f * s->sx; o->kv = 512.f * s->sy;

    float x[3], y[3];
    for (int k = 0; k < 3; k++) { x[k] = s->x[k] / s->sx; y[k] = -s->y[k] / s->sy; }
    if (fabsf(dot3(x, y)) > 1e-4f) return 0;
    const uint32_t a = g32(view + V_PLANES), n = g32(view + V_PLANES + 4u);
    if (!gok(a) || n < 3u || n > HALVES) return 0;
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t e = a + 32u * i;
        const float q[3] = { gf(e), gf(e + 4u), gf(e + 8u) }, h0 = dot3(q, x), h1 = dot3(q, y), l = sqrtf(dot3(q, q));
        float rest = 0.f;
        for (int k = 0; k < 3; k++) rest += fabsf(q[k] - h0 * x[k] - h1 * y[k]);
        if (g32(e + 16u) || !(l > 1e-6f) || !(rest < 2e-3f * l)) return 0;                      /* a side of the outline, seen along the sun */
        o->h[i][0] = h0; o->h[i][1] = h1; o->h[i][2] = gf(e + 12u);
    }
    o->n = (int)n;
    /* four texels more: what the readers' filter takes */
    o->px[0] = 512.f + 512.f * gf(view + V_BOUNDS) - 4.f; o->px[2] = 512.f + 512.f * gf(view + V_BOUNDS + 16u) + 4.f;
    o->px[1] = 512.f - 512.f * gf(view + V_BOUNDS + 20u) - 4.f; o->px[3] = 512.f - 512.f * gf(view + V_BOUNDS + 4u) + 4.f;
    for (int k = 0; k < 4; k++) if (!(fabsf(o->px[k]) < 1e5f)) return 0;
    if (o->px[0] < 0.f) o->px[0] = 0.f;
    if (o->px[1] < 0.f) o->px[1] = 0.f;
    if (o->px[2] > WINDOW) o->px[2] = WINDOW;
    if (o->px[3] > WINDOW) o->px[3] = WINDOW;
    return 1;
}
/* does the cascade show some of this? The game's own test: outside one side is out. r: world units */
static int shows(const shown* o, const rect* r, float more)
{
    const float u0 = r->a0 * o->ku - (float)o->u0, u1 = r->a1 * o->ku - (float)o->u0, v0 = r->b0 * o->kv - (float)o->v0, v1 = r->b1 * o->kv - (float)o->v0;
    if (!(u1 > o->px[0] && u0 < o->px[2] && v1 > o->px[1] && v0 < o->px[3])) return 0;
    for (int i = 0; i < o->n; i++) {
        const float* h = o->h[i];
        const float a = h[0] > 0.f ? r->a1 : r->a0, b = h[1] > 0.f ? r->b1 : r->b0;
        if (a * h[0] + b * h[1] + more * (fabsf(h[0]) + fabsf(h[1])) < h[2]) return 0;
    }
    return 1;
}
/* 1: the things' rectangles are over the sun's plane as it is; 0: it has turned, they are now */
static int same_sun(const shown* o)
{
    float a[3], b[3], d = 0.f;
    for (int k = 0; k < 3; k++) {
        a[k] = o->s.x[k] / o->s.sx; b[k] = -o->s.y[k] / o->s.sy;
        const float p = fabsf(a[k] - S.a[k]), q = fabsf(b[k] - S.b[k]);
        if (p > d) d = p;
        if (q > d) d = q;
    }
    if (S.have_sun && d <= 3e-6f) return 1;             /* (0.2 cm at the city's end) */
    memcpy(S.a, a, sizeof a); memcpy(S.b, b, sizeof b);
    S.have_sun = 1; S.sun_at = S.frame;
    return 0;
}

/* ---- lists of our own ---- */

static int32_t add(list* l, uint8_t** chunk, const uint8_t* e)
{
    if (!l->n || l->n % IN_CHUNK == 0u) {
        const uint32_t at = OWN_LISTS + S.frame % BANKS * BANK + S.bank_at;
        if (S.bank_at + CHUNK > BANK) return 0;
        S.bank_at += CHUNK;
        *chunk = vm_base + at;
        if (l->n) {                                     /* the way to the chunk before */
            uint8_t* p = *chunk;
            memset(p, 0, ENTRY);
            p[0] = 11; w32(p + 4, l->last); w32(p + 8, CHUNK);
            for (int k = 0; k < 3; k++) w32(p + 24 + 16 * k, 0x3F800000u);
            l->n++;
        }
        l->last = at;
    }
    memcpy(*chunk + ENTRY * (l->n % IN_CHUNK), e, ENTRY);
    l->n++;
    return 1;
}
static void close_list(list* l, uint8_t* chunk)
{
    if (!l->n) { l->size = 0; return; }
    l->size = ENTRY * ((l->n - 1u) % IN_CHUNK + 1u);
    if (l->size & 15u) { memset(chunk + l->size, 0, 8); chunk[l->size + 3u] = 8; l->size += 8u; }      /* a jump to the end */
}

/* ---- the view of our own ---- */

static void give_back(ppu_context* c, uint32_t view)
{
    p32(view + V_MANAGER, 0u);                          /* (a copy, walk_own) */
    const uint32_t n = g32(view + V_OWNERS);
    p32(view + V_OWNERS, n - 1u);
    if (n == 1u) call(c, F_DELETE, view, 0);
}
static int own_view(ppu_context* c, cascade* k, part* p)
{
    if (p->view && vm_base[p->view + V_DELETED]) { give_back(c, p->view); p->view = 0; }                /* its area of the game is gone */
    if (p->view) return 1;
    p32(OWN_LIGHT + L_KIND, k->kind); p32(OWN_LIGHT + L_VIEWS, OWN_VIEWS); p32(OWN_LIGHT + L_VIEWS + 4u, 8u);
    p32(OWN_LIGHT + L_SHARED, 0u); vm_base[OWN_LIGHT + L_LISTED] = vm_base[k->light + L_LISTED];
    p32(OWN_VIEWS + 4u * (uint32_t)k->index, 0u);
    call(c, F_NEW_VIEW, OWN_LIGHT, (uint32_t)k->index);
    const uint32_t v = g32(OWN_VIEWS + 4u * (uint32_t)k->index);
    p32(OWN_VIEWS + 4u * (uint32_t)k->index, 0u);       /* its owner is this file */
    if (!gok(v) || g32(v + V_FLAGS) != 2u || g32(v + V_CASCADE) != (uint32_t)k->index) { stop("no view of our own"); return 0; }
    p->view = v;
    return 1;
}
/* A job manager takes one of the 16 workloads of the game's SPURS instance for as long as it is there, and the game does not look whether it
 * got one: it waits for ever. With two suns (the first minute of a new game) it needs 15 itself. So our views have none: their jobs go into the
 * list of their cascade's manager, before the cascade's own.
 *   Not simply with that manager: a list is worked off in order, a barrier in it waits until a counter in the manager is 0, and every job counts
 * there from the moment it is listed. The first view's barrier would wait for the second view's jobs, which stand behind it. So each of our views
 * has a manager of its own that is only a copy: the counters are its own, the list and the workload are the cascade's.
 *   And nothing runs before the whole list is written: the game counts a job with a plain addition, an SPU that finishes one at that moment is
 * lost. So the copy wants 0 SPUs. The cascade's own begin is the begin of both; when it lists nothing in this frame, begin_own does it. */
static uint32_t manager_of(int cascade_, int part_) { return OWN_MANAGERS + 128u * (uint32_t)(cascade_ * PARTS + part_); }
static uint32_t real_manager(const cascade* k)          /* 0: it has none yet, or none that has begun (a view's first frame) */
{
    const uint32_t m = g32(k->view + V_MANAGER);
    return gok(m) && g32(m + M_LIST) ? m : 0u;
}
static void manager_back(ppu_context* c, part* p)
{
    const uint32_t m = p->manager, n = m ? g32(m) : 0u;
    p->manager = 0;
    if (!m) return;
    p32(m, n - 1u);
    if (n == 1u) { call(c, F_END_JOBS, m, 0); call(c, F_FREE, m, 0); }         /* the cascade is gone since */
}
static void managers_back(ppu_context* c)               /* of those whose jobs the end of a frame has waited for */
{
    S.borrowed = 0;
    for (int i = 0; i < CASCADES; i++) for (int q = 0; q < PARTS; q++) if (S.c[i].p[q].manager) {
        if (g32(manager_of(i, q) + M_RUNS)) S.borrowed = 1; else manager_back(c, &S.c[i].p[q]);
    }
}
static int walk_own(ppu_context* c, cascade* k, part* p)
{
    const uint32_t real = real_manager(k), own = manager_of((int)(k - S.c), (int)(p - k->p));
    if (!real) return 0;
    manager_back(c, p);
    p->manager = real; p32(real, g32(real) + 1u);       /* its list must live as long as our jobs */
    S.borrowed = 1;
    memcpy(vm_base + own, vm_base + real, M_SIZE);
    p32(own, 0x10000u);                                 /* never without an owner: nobody frees it */
    p32(own + 4u, 0u); p32(own + M_NEXT, 0u); p32(own + M_NEXT + 4u, 0u);
    for (uint32_t g = 0; g < 4u; g++) { vm_base[own + M_COUNTERS + 4u * g] = 0; vm_base[own + M_COUNTERS + 4u * g + 1u] = 0; }
    p32(own + M_SPUS, 0u);
    p32(p->view + V_MANAGER, own);
    call(c, F_WALK_VIEW, SCENE, p->view);
    p32(real + M_USED, g32(own + M_USED));              /* the cascade's jobs go on behind ours */
    k->listed = real; k->listed_to = g32(own + M_USED);
    if (g32(own + M_USED) > S.list_most) { S.list_most = g32(own + M_USED); S.list_room = g32(own + M_ROOM); }
    return 1;
}
static void begin_own(ppu_context* c, cascade* k)       /* after the cascade's kick */
{
    const uint32_t m = k->listed;
    k->listed = 0;
    if (m && (g32(k->view + V_MANAGER) != m || g32(m + M_USED) == k->listed_to)) call(c, F_BEGIN, m, 0);
}
/* fits it as the game has fitted the cascade: the same functions, the same arguments, so the same matrix */
static int fit_own(ppu_context* c, cascade* k, part* p)
{
    if (!own_view(c, k, p)) return 0;
    const ppu_context keep = *c;
    S.own = 1;
    c->gpr[1] = k->fit.gpr[1]; c->gpr[2] = k->fit.gpr[2]; c->gpr[3] = p->view; c->gpr[4] = k->light + L_AXES;
    ps3_indirect_call_to(c, F_LIGHT_AXES);
    *c = k->fit; c->gpr[3] = p->view;
    ps3_indirect_call_to(c, F_FIT);
    S.own = 0;
    const int ok = (c->gpr[3] & 0xFFu) != 0;
    *c = keep;
    return ok;
}

/* ---- a cascade's frame ---- */

static uint32_t casters(uint32_t view)                  /* of its last kick; its jobs are done when the next one comes */
{
    const uint32_t e = g32(view + V_JOBS), n = g32(view + V_JOBS + 4u);
    uint32_t sum = 0;
    if (gok(e) && n <= 4096u) for (uint32_t i = 0; i < n; i++) sum += g32(e + 80u * i + 0x18u);
    return sum;
}
/* A diagnosis: the casters listed for a view, by class and by the thing they belong to. The walks' output: a directory of 100 records of
 * 256 bytes {view, number of the walk, -, items, where each of the 120 classes ends}, an item is {material, object, the thing's block} */
static void who(const char* name, uint32_t view)
{
    typedef struct { uint32_t block, draws, objects, material; } owner;
    enum { MOST = 1024, SHOWN = 24 };
    static owner o[MOST];
    const uint32_t dir = g32(view + 0x400u);
    uint32_t n = 0, all = 0, by_class[120] = {0}, lost = 0;
    if (!gok(dir)) return;
    uint32_t newest = 0;
    for (uint32_t r = 0; r < 100u; r++) if (g32(dir + 256u * r) == view && g32(dir + 256u * r + 4u) > newest) newest = g32(dir + 256u * r + 4u);
    for (uint32_t r = 0; r < 100u; r++) {
        const uint32_t e = dir + 256u * r, items = g32(e + 12u);
        if (g32(e) != view || g32(e + 4u) != newest) continue;
        const uint32_t count = be16(vm_base + e + 16u + 2u * 119u);
        if (!gok(items) || count > 1792u) continue;
        for (uint32_t i = 0, k = 0; i < count; i++) {
            while (k < 119u && i >= be16(vm_base + e + 16u + 2u * k)) k++;
            by_class[k]++; all++;
            const uint32_t material = g32(items + 12u * i), object = g32(items + 12u * i + 4u), block = g32(items + 12u * i + 8u);
            uint32_t at = 0;
            while (at < n && o[at].block != block) at++;
            if (at == n) { if (n == MOST) { lost++; continue; } o[n++] = (owner){ block, 0, object, material }; }
            o[at].draws++;
            if (object < o[at].objects) o[at].objects = object;
        }
    }
    fprintf(stderr, "[shstill] who, %s: %u listed, %u drawn, %u things (%u entries without a place here); classes:", name, all, casters(view), n, lost);
    for (int left = 16; left--;) {
        uint32_t best = 0;
        for (uint32_t k = 1; k < 120u; k++) if (by_class[k] > by_class[best]) best = k;
        if (!by_class[best]) break;
        fprintf(stderr, " %u x%u", best, by_class[best]);
        by_class[best] = 0;
    }
    fputc('\n', stderr);
    for (int left = SHOWN; left-- && n;) {
        uint32_t best = 0;
        for (uint32_t k = 1; k < n; k++) if (o[k].draws > o[best].draws) best = k;
        const char *state = "not in the scene's list", *odd = NULL;
        uint32_t commands = 0, thing = 0, moves = 0;
        for (int i = 0; i < S.top; i++) {
            const cell* c = &S.cells[S.it[i].cell];
            if (S.state[i] == FREE || be32(c->copy + (size_t)ENTRY * S.it[i].slot + 20) != o[best].block) continue;
            static const char* const kState[] = { "free", "new", "still", "hidden", "moving" };
            state = kState[S.state[i]]; commands = be32(c->copy + (size_t)ENTRY * S.it[i].slot + 4); thing = S.it[i].thing; moves = S.frame - S.it[i].moved_at;
            if (S.it[i].always) odd = S.it[i].why;
            break;
        }
        fprintf(stderr, "[shstill]     block %08X: %u casters, %s (thing %08X, commands %08X, moved %u frames ago)%s%s\n", o[best].block, o[best].draws, state, thing, commands, moves, odd ? ", always drawn: " : "", odd ? odd : "");
        o[best] = o[--n];
    }
}
static void say(void)
{
    const time_t now = time(NULL);
    if (S.log <= 0) return;
    if (!S.said) S.said = now;
    if (now - S.said < 10) return;
    S.said = now;
    if (S.list_most) fprintf(stderr, "[shstill] our jobs in a cascade's job list: up to place %u of %u places\n", S.list_most, S.list_room);
    S.list_most = 0;
    for (int i = 0; i < S.level; i++) {
        cascade* k = &S.c[i];
        if (!k->frames) continue;
        const double f = (double)k->frames;
        char why[400]; int o = 0; why[0] = 0;
        for (int g = 0; g < GAMES; g++) if (k->game[g] && o < 300) o += snprintf(why + o, sizeof why - (size_t)o, ", %s %llu", kGame[g], (unsigned long long)k->game[g]);
        for (int g = 0; g < ANEWS; g++) if (k->anew[g] && o < 300) o += snprintf(why + o, sizeof why - (size_t)o, "; WHOLE MAP ANEW: %s %llu", kAnew[g], (unsigned long long)k->anew[g]);
        if (k->shown_again) fprintf(stderr, "[shstill] %s: %llu more pictures showed the map of the one before again, nothing was done for it\n", kCascade[i],
                                    (unsigned long long)k->shown_again);
        k->shown_again = 0;
        fprintf(stderr, "[shstill] %s: %llu of %llu frames from the still map%s | casters a frame: the game's way %.0f, now %.0f (still ones newly drawn %.1f, at most %u; moving %.0f),"
                " kept %.0f | tiles drawn anew %.2f a frame | the game lists %.2f of what is counted here\n", kCascade[i], (unsigned long long)k->ours,
                (unsigned long long)k->frames, why, (double)k->game_n / f, (double)(k->fresh + k->movers_n) / f, (double)k->fresh / f, k->most, (double)k->movers_n / f,
                (double)k->kept / f, (double)k->tiles / f, (double)k->ratio);
        fprintf(stderr, "[shstill]   newly drawn a frame, by what for (casters / tiles / tiles under the rectangles): nothing there yet %.1f / %.2f / %.1f, a thing or two missing %.1f / %.2f / %.1f,"
                " could have waited %.1f / %.2f / %.1f | tiles in sight with an older detail level %.1f, for %u frames at most\n", (double)k->drawn_for[0] / f, (double)k->tiles_for[0] / f, (double)k->area_for[0] / f, (double)k->drawn_for[1] / f,
                (double)k->tiles_for[1] / f, (double)k->area_for[1] / f, (double)k->drawn_for[2] / f, (double)k->tiles_for[2] / f, (double)k->area_for[2] / f,
                (double)k->waiting / f, k->longest);
        k->waiting = 0; k->longest = 0;
        memset(k->drawn_for, 0, sizeof k->drawn_for); memset(k->tiles_for, 0, sizeof k->tiles_for); memset(k->area_for, 0, sizeof k->area_for);
        k->frames = k->ours = k->kept = k->fresh = k->movers_n = k->game_n = k->texels = k->tiles = 0; k->most = 0;
        memset(k->game, 0, sizeof k->game); memset(k->anew, 0, sizeof k->anew);
    }
    if (S.log > 1) for (int i = 0; i < S.level; i++) if (S.c[i].view) who(kCascade[i], S.c[i].view);
    fprintf(stderr, "[shstill] things: %u still, %u moving, %u hidden or out of reach, %u new, in %d cells; %d joints watched | drawn into the map %llu, taken out:", S.n_state[STILL],
            S.n_state[MOVING], S.n_state[HIDDEN], S.n_state[NEW], S.n_cells, S.n_watch, (unsigned long long)S.in);
    for (int i = 0; i < OUTS; i++) fprintf(stderr, "%s %s %llu", i ? "," : "", kOut[i], (unsigned long long)S.out[i]);
    fprintf(stderr, " | engine: stored %u, laid %u, faults %u\n", g_shst.stored, g_shst.laid, g_shst.faults);
    if (S.looks) fprintf(stderr, "[shstill] the list of what can move: %.1f of its %u lines looked at a picture, for a mark; all of them in %llu of %llu pictures; %u written without a mark\n",
                         (double)S.marked / (double)S.looks, S.cells[0].count * IN_CHUNK, (unsigned long long)S.whole, (unsigned long long)S.looks, S.unsaid);
    S.marked = S.whole = S.looks = 0; S.unsaid = 0;
    memset(S.out, 0, sizeof S.out); S.in = 0;
}

/* The casters of the frame before: drawn, and what the game would have drawn. */
static void count(cascade* k)
{
    const int i = (int)(k - S.c);
    uint32_t fresh = 0, own = 0;
    for (int p = 0; p < PARTS; p++) if (k->p[p].unread) {
        const uint32_t n = casters(k->p[p].view);
        k->p[p].unread = 0; fresh += n; k->drawn_for[k->p[p].kind] += n;
    }
    if (k->unread) own = casters(k->view);
    const double still = k->guess * (double)k->ratio;
    double game = still + (k->unread && !k->guess_game ? own : 0);
    if (k->unread && k->guess_game) {                   /* the game's own kick: this is what it lists */
        if (k->guess_good && k->guess > 200.0) {
            const float q = (float)((double)own / k->guess);
            k->ratio = k->measured++ ? k->ratio + 0.1f * (q - k->ratio) : q;
        }
        game = own;
    }
    k->unread = 0;
    k->fresh += fresh; k->movers_n += own; k->game_n += (uint64_t)game; if (fresh > k->most) k->most = fresh;
    pc_stat_add(N[i].fresh, fresh); pc_stat_add(N[i].movers, own); pc_stat_add(N[i].ours, fresh + own); pc_stat_add(N[i].game, (uint64_t)game);
    if (!k->guess_game && still > fresh) { k->kept += (uint64_t)(still - fresh); pc_stat_add(N[i].kept, (uint64_t)(still - fresh)); }
    k->sum_ours += fresh + own; k->sum_game += (uint64_t)game;
    if (++k->n_judged >= JUDGED) {
        if (k->sum_ours > k->sum_game + k->sum_game / 50u + 1000u) {        /* (making the first map costs about one frame's casters) */
            char why[200];
            snprintf(why, sizeof why, "%.0f casters a frame were drawn (%s), the game would have drawn %.0f", (double)k->sum_ours / JUDGED, kCascade[i],
                     (double)k->sum_game / JUDGED);
            stop(why);
        }
        k->n_judged = 0; k->sum_ours = k->sum_game = 0;
    }
}
/* what the registry holds under the cascade: still things only, or all */
static double under(const shown* o, int all)
{
    double n = 0;
    for (int i = 0; i < S.top; i++) if ((S.state[i] == STILL || (all && S.state[i] == MOVING)) && shows(o, &S.r[i], 0.f)) n += S.it[i].draws;
    return n;
}

/* The piece of the world a map holds, one direction: round the camera, so that turning about finds what is there already, but with
 * all of the window. It moves by more than two tiles or not at all */
static int base_for(int base, int camera, int window, int side, int first)
{
    int b = camera - side / 2;
    if (b > window) b = window;
    if (b < window + SPAN - side) b = window + SPAN - side;
    return first || b - base > 2 || base - b > 2 || window < base || window + SPAN > base + side ? b : base;
}
static int camera_tile(const map* m, int down_the_map) { return down(down_the_map ? dot3(S.eye, S.b) * m->kv / TILE : dot3(S.eye, S.a) * m->ku / TILE); }

static map* map_for(cascade* k, const shown* o)
{
    const int c = (int)(k - S.c), side = (int)g_shst.tiles;
    map *m = NULL, *old = NULL;
    for (int i = 2 * c; i < 2 * c + 2; i++) {
        map* q = &S.maps[i];
        if (q->used && q->side == side && fabsf(q->ku - o->ku) <= 1e-5f * o->ku && fabsf(q->kv - o->kv) <= 1e-5f * o->kv && fabsf(q->sz - o->s.sz) <= 1e-4f * q->sz) m = q;
        else if (!old || !q->used || (old->used && q->last < old->last)) old = q;
    }
    const uint32_t id = (uint32_t)((m ? m : old) - S.maps), lost = g_shst.lost[id];
    if (!m) {
        m = old;
        memset(m, 0, sizeof *m);
        m->used = 1; m->side = side; m->ku = o->ku; m->kv = o->kv; m->sz = o->s.sz; m->tz0 = o->s.tz; m->lost = lost;
        m->base_x = base_for(0, camera_tile(m, 0), down((float)o->u0 / TILE), side, 1); m->base_y = base_for(0, camera_tile(m, 1), down((float)o->v0 / TILE), side, 1);
        for (int y = m->base_y; y < m->base_y + side; y++) for (int x = m->base_x; x < m->base_x + side; x++) { tile* t = tile_of(m, x, y); t->x = x; t->y = y; }
        empty_map(m, c, ANEW_FIRST);
    }
    m->last = S.frame;
    if (m->lost != lost) { m->lost = lost; empty_map(m, c, ANEW_ENGINE); }
    if (!(fabsf(o->s.tz - m->tz0) < DEEP - 2.f)) { m->tz0 = o->s.tz; empty_map(m, c, ANEW_HEIGHT); }
    /* tiles that come in are empty */
    const int bx = base_for(m->base_x, camera_tile(m, 0), down((float)o->u0 / TILE), side, 0), by = base_for(m->base_y, camera_tile(m, 1), down((float)o->v0 / TILE), side, 0);
    if (bx != m->base_x || by != m->base_y) {
        m->base_x = bx; m->base_y = by;
        for (int y = by; y < by + side; y++) for (int x = bx; x < bx + side; x++) {
            tile* t = tile_of(m, x, y);
            if (t->x != x || t->y != y) *t = (tile){ .x = x, .y = y };
        }
    }
    return m;
}

/* A part of the tiles that lack something, at most a window of them: the still things they lack into a list, and a view of our own that
 * draws it. 0: a failure */
static int serve(ppu_context* c, cascade* k, map* m, const shown* o, part* p, const uint16_t* which, int n, int fitted, int kind)
{
    uint32_t have[PART_TILES][PART_TILES];
    uint8_t* chunk = NULL;
    const int side = m->side;
    int x1 = -0x7FFFFFFF, y1 = -0x7FFFFFFF;
    p->x = p->y = 0x7FFFFFFF; p->n = n;
    for (int i = 0; i < n; i++) {
        const tile* t = &m->t[which[i]];
        p->t[i] = which[i];
        if (t->x < p->x) p->x = t->x;
        if (t->y < p->y) p->y = t->y;
        if (t->x > x1) x1 = t->x;
        if (t->y > y1) y1 = t->y;
    }
    p->w = x1 - p->x + 1; p->h = y1 - p->y + 1; p->kind = kind;
    if (p->w > PART_TILES || p->h > PART_TILES) return 0;
    k->tiles_for[kind] += (uint64_t)n; k->area_for[kind] += (uint64_t)(p->w * p->h);
    memset(have, 0xFF, sizeof have); memset(p->anew, 0, sizeof p->anew);
    for (int i = 0; i < n; i++) {
        tile* t = &m->t[which[i]];
        /* A tile with an older form of a thing in it only gets the new one now: anew it costs all that stands on it */
        const int new = t->state != T_GOOD || (t->stale && (kind == FOR_LATER || !S.blocks));
        have[t->y - p->y][t->x - p->x] = new ? 0u : t->seq;
        if (new) { p->anew[which[i] / side] |= 1u << which[i] % side; t->stale = 0; }
        t->state = T_SENT; t->seq = S.event;
    }
    memset(&p->l, 0, sizeof p->l);
    for (int i = 0; i < S.top; i++) {
        int tx0, ty0, tx1, ty1, want = 0;
        if (S.state[i] != STILL || !tiles_under(m, &S.r[i], &tx0, &ty0, &tx1, &ty1)) continue;
        if (tx0 < p->x) tx0 = p->x;
        if (ty0 < p->y) ty0 = p->y;
        if (tx1 > x1) tx1 = x1;
        if (ty1 > y1) ty1 = y1;
        for (int y = ty0; y <= ty1 && !want; y++) for (int x = tx0; x <= tx1 && !want; x++) want = S.it[i].born > have[y - p->y][x - p->x];
        if (!want) continue;
        const uint8_t* e = live(i);
        if (!e) { S.cells[S.it[i].cell].dirty = 1; continue; }                  /* gone since the comparison: the next one takes it out */
        if (!add(&p->l, &chunk, e)) return 0;
    }
    close_list(&p->l, chunk);
    if (!p->l.n) {                                      /* nothing stands there: the tiles are only emptied, with the cascade's own pass */
        for (int i = 0; i < n; i++) k->empty[k->n_empty++] = which[i];
        for (int y = 0; y < side; y++) k->empty_anew[y] |= p->anew[y];
        return 1;
    }
    if (!fitted && !fit_own(c, k, p)) return 0;
    /* its outline: the part's rectangle */
    const uint32_t a = g32(p->view + V_PLANES);
    if (!gok(a) || g32(p->view + V_PLANES + 4u) < 4u) return 0;
    const float edge[4] = { ((float)(p->x * TILE) - 1.f) / m->ku, -((float)((p->x + p->w) * TILE) + 1.f) / m->ku,
                            ((float)(p->y * TILE) - 1.f) / m->kv, -((float)((p->y + p->h) * TILE) + 1.f) / m->kv };
    for (uint32_t i = 0; i < 4u; i++) {
        const float* d = i < 2u ? S.a : S.b; const float s = i & 1u ? -1.f : 1.f;
        for (uint32_t q = 0; q < 3u; q++) pf(a + 32u * i + 4u * q, s * d[q]);
        pf(a + 32u * i + 12u, edge[i]); p32(a + 32u * i + 16u, 0u); p32(a + 32u * i + 20u, i < 3u ? 1u : 0u);
    }
    p32(p->view + V_PLANES + 4u, 4u);
    pf(p->view + V_BOUNDS, -1.f); pf(p->view + V_BOUNDS + 4u, 1.f - (float)(p->h * TILE) / 512.f);
    pf(p->view + V_BOUNDS + 16u, -1.f + (float)(p->w * TILE) / 512.f); pf(p->view + V_BOUNDS + 20u, 1.f);
    /* Its window begins at the part's first tile: whole texels, so the matrix stays exact. In the matrix, not in the viewport: the geometry job
     * throws away what is off the screen. The heights are the viewport's: the draw list job moves some objects back by a part of the box. */
    const float dx = (float)(o->u0 - p->x * TILE) / 512.f, dy = (float)(p->y * TILE - o->v0) / 512.f;
    static const uint32_t at[2] = { V_FIT, V_FIT_COPY };
    for (int q = 0; q < 2; q++) { const uint32_t t = p->view + at[q] + 48u; pf(t, gf(t) + dx); pf(t + 4u, gf(t + 4u) + dy); }
    for (uint32_t q = 0; q < 4u; q++) {
        const uint32_t t = p->view + V_FIT_BACK + 4u * q;
        pf(t + 48u, gf(t + 48u) - dx * gf(t) - dy * gf(t + 16u));
    }
    p->zs = 0.5f / DEEP; p->zo = 0.5f + p->zs * (m->tz0 - o->s.tz);
    vm_base[p->view + V_LISTED] = 0;                    /* its draw list jobs at once, too: later they would be written over the cascade's (walk_own) */
    if (!walk_own(c, k, p)) return 0;
    p->kicked = p->unread = 1;
    return 1;
}

static void grow(int b[4], const tile* t)
{
    if (t->x < b[0]) b[0] = t->x;
    if (t->y < b[1]) b[1] = t->y;
    if (t->x > b[2]) b[2] = t->x;
    if (t->y > b[3]) b[3] = t->y;
}
/* the part whose window has room for this tile; no second one is begun for it. -1: none */
static int part_for(const map* m, const int n_in[PARTS], int box[PARTS][4], int which, int b[4])
{
    for (int p = 0; p < PARTS; p++) {
        if (n_in[p]) memcpy(b, box[p], 4 * sizeof *b);
        else if (p == 0) { b[0] = b[1] = 0x7FFFFFFF; b[2] = b[3] = -0x7FFFFFFF; }
        else break;
        grow(b, &m->t[which]);
        if (b[2] - b[0] < PART_TILES && b[3] - b[1] < PART_TILES) return p;
    }
    return -1;
}
static int fits(const map* m, const int n_in[PARTS], int box[PARTS][4], int which) { int b[4]; return part_for(m, n_in, box, which, b) >= 0; }
static int is_in(uint16_t in[PARTS][PART_TILES * PART_TILES], const int n_in[PARTS], uint16_t which)
{
    for (int p = 0; p < PARTS; p++) for (int i = 0; i < n_in[p]; i++) if (in[p][i] == which) return 1;
    return 0;
}
static void come_along(const map* m, uint16_t in[PARTS][PART_TILES * PART_TILES], int n_in[PARTS], int box[PARTS][4], uint16_t which)
{
    int b[4]; const int p = part_for(m, n_in, box, which, b);
    if (p < 0) return;
    memcpy(box[p], b, sizeof b); in[p][n_in[p]++] = which;
}

/* Tiles that can wait, one block of them without a gap: a part draws all that its rectangle touches of the things it lists, so tiles far apart cost
 * nearly the whole map. seed: the one it begins with. */
static int waits_for(const tile* t, int ahead) { return t->state != T_GOOD || t->newest > t->seq || (!ahead && t->stale); }
static int block(const map* m, uint16_t in[PARTS][PART_TILES * PART_TILES], const int n_in[PARTS], int seed, int most, int ahead, uint16_t* to)
{
    int b[4] = { m->t[seed].x, m->t[seed].y, m->t[seed].x, m->t[seed].y }, n = 1;
    to[0] = (uint16_t)seed;
    for (int d = 0, failed = 0; failed < 4 && n < most; d = (d + 1) & 3) {
        const int along = d & 1, x0 = d == 0 ? b[2] + 1 : d == 2 ? b[0] - 1 : b[0], y0 = d == 1 ? b[3] + 1 : d == 3 ? b[1] - 1 : b[1];
        const int x1 = along ? b[2] : x0, y1 = along ? y0 : b[3], more = (x1 - x0 + 1) * (y1 - y0 + 1);
        int ok = n + more <= most && x0 >= m->base_x && y0 >= m->base_y && x1 < m->base_x + m->side && y1 < m->base_y + m->side;
        for (int y = y0; y <= y1 && ok; y++) for (int x = x0; x <= x1 && ok; x++) {
            const tile* t = &m->t[tile_of((map*)m, x, y) - m->t];
            ok = t->x == x && t->y == y && waits_for(t, ahead) && !is_in(in, n_in, (uint16_t)(t - m->t));
        }
        if (!ok) { failed++; continue; }
        failed = 0;
        for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) to[n++] = (uint16_t)(tile_of((map*)m, x, y) - m->t);
        if (d == 0) b[2]++; else if (d == 1) b[3]++; else if (d == 2) b[0]--; else b[1]--;
    }
    return n;
}
/* the nearest tile the camera may turn or walk to; -1: none */
static int ahead_of(const map* m, uint16_t in[PARTS][PART_TILES * PART_TILES], const int n_in[PARTS])
{
    const int cx = camera_tile(m, 0), cy = camera_tile(m, 1);
    int best = AHEAD_FAR * AHEAD_FAR + 1, at = -1;
    for (int e = 0; e < m->side * m->side; e++) {
        const tile* t = &m->t[e];
        if (!waits_for(t, 1)) continue;
        const int d = (t->x - cx) * (t->x - cx) + (t->y - cy) * (t->y - cy);
        if (d < best && !is_in(in, n_in, (uint16_t)e)) { best = d; at = e; }
    }
    return at;
}

/* Everything the frame needs, and a little ahead of it. 1: the cascade's still casters are in the map (or on their way) when its pass
 * comes; 0: they are not, the frame has to be the game's own */
static int prepare(ppu_context* c, cascade* k, const shown* o, int fitted)
{
    map* m = k->m = map_for(k, o);
    static uint16_t must[SPAN * SPAN], old[SPAN * SPAN];
    int n_must = 0, n_old = 0, needed = 0, bare = 0;
    const int wx = down((float)o->u0 / TILE), wy = down((float)o->v0 / TILE);
    for (int y = wy; y < wy + SPAN; y++) for (int x = wx; x < wx + SPAN; x++) {
        const rect r = { (float)(x * TILE) / m->ku, (float)(y * TILE) / m->kv, (float)((x + 1) * TILE) / m->ku, (float)((y + 1) * TILE) / m->kv };
        tile* t = tile_of(m, x, y);
        const uint16_t at = (uint16_t)(t - m->t);
        const int lacks = t->state != T_GOOD || t->newest > t->seq;
        if (shows(o, &r, 4.f / m->ku)) {
            needed++;
            if (lacks) { must[n_must++] = at; bare += t->state != T_GOOD; }
            else if (t->stale) old[n_old++] = at;
        }
    }
    const int i = (int)(k - S.c);
    int ready = 1;
    k->waiting += (uint64_t)n_old;
    for (int e = 0; e < n_old; e++) {                   /* how long in sight without a break, not how long at all: out of sight nothing hurries */
        tile* t = &m->t[old[e]];
        if (t->seen + 1u != k->turn) t->from = S.frame;
        t->seen = k->turn;
        if (S.frame - t->from > k->longest) k->longest = S.frame - t->from;
    }
    if (!k->now) {                                      /* the map is being made beside the game's own frames, a few tiles in each */
        ready = !S.behind && n_must <= 2 * WARM_TILES;
        if (S.behind) n_must = 0;                       /* what is not looked at yet would only come afterwards */
        else if (!ready) n_must = WARM_TILES;           /* rows from the top: next to one another */
    } else if (S.behind) { k->game[G_BEHIND]++; return 0; }
    else if (bare > 24 && bare * 5 > needed * 3) { k->game[G_MANY]++; return 0; }       /* as many casters as the game's own frame: then rather that */
    /* in at most PARTS windows of 16 x 16 tiles */
    static uint16_t in[PARTS][PART_TILES * PART_TILES];
    int n_in[PARTS] = { 0 }, box[PARTS][4], kind[PARTS] = { FOR_BARE, FOR_BARE };       /* x0, y0, x1, y1 */
    if (S.blocks && bare < n_must) {                    /* empty ones apart from those that lack a thing: a part's empty tiles list all that stands on them */
        int b[2][4] = { { 0x7FFFFFFF, 0x7FFFFFFF, -0x7FFFFFFF, -0x7FFFFFFF }, { 0x7FFFFFFF, 0x7FFFFFFF, -0x7FFFFFFF, -0x7FFFFFFF } }, n[2] = { 0, 0 };
        for (int e = 0; e < n_must; e++) grow(b[m->t[must[e]].state == T_GOOD], &m->t[must[e]]);
        int fit = 1;
        for (int q = 0; q < 2; q++) if (b[q][2] >= b[q][0] && (b[q][2] - b[q][0] >= PART_TILES || b[q][3] - b[q][1] >= PART_TILES)) fit = 0;
        if (fit) {
            const int first = bare ? 0 : 1;             /* (the first part is the one that may be fitted already) */
            for (int e = 0; e < n_must; e++) { const int q = m->t[must[e]].state == T_GOOD; in[q - first][n[q]++] = must[e]; }
            for (int q = first; q < 2; q++) { n_in[q - first] = n[q]; kind[q - first] = q ? FOR_NEW : FOR_BARE; }
            n_must = 0;
        }
    }
    for (int p = 0; p < PARTS && n_must; p++) {
        int x0 = 0x7FFFFFFF, y0 = 0x7FFFFFFF, left = 0;
        for (int e = 0; e < n_must; e++) if (m->t[must[e]].x < x0) x0 = m->t[must[e]].x;
        for (int e = 0; e < n_must; e++) if (m->t[must[e]].x < x0 + PART_TILES && m->t[must[e]].y < y0) y0 = m->t[must[e]].y;
        box[p][0] = box[p][1] = 0x7FFFFFFF; box[p][2] = box[p][3] = -0x7FFFFFFF;
        for (int e = 0; e < n_must; e++) {
            const tile* t = &m->t[must[e]];
            if (t->x < x0 + PART_TILES && t->y < y0 + PART_TILES) { in[p][n_in[p]++] = must[e]; grow(box[p], t); } else must[left++] = must[e];
        }
        n_must = left;
    }
    if (n_must) { k->game[G_MANY]++; return 0; }
    if (k->now && S.blocks) {                           /* what can wait: a block in a part of its own, where one is left */
        int q = 0;
        while (q < PARTS && n_in[q]) q++;
        if (q < PARTS) {
            int seed = k->turn & 1u ? -1 : ahead_of(m, in, n_in), ahead = seed >= 0;
            if (seed < 0) for (int e = 0; e < n_old; e++) if (seed < 0 || m->t[old[e]].stale < m->t[seed].stale) seed = old[e];     /* another detail level: the oldest first */
            if (seed >= 0) { n_in[q] = block(m, in, n_in, seed, ahead ? AHEAD_TILES : 2 * S.late, ahead, in[q]); kind[q] = FOR_LATER; }
        }
    } else if (k->now) {                                /* what can wait only comes along where there is room */
        for (int q = 0; q < S.late && n_old; q++) {     /* another detail level: the oldest first */
            int b = 0;
            for (int e = 1; e < n_old; e++) if (m->t[old[e]].stale < m->t[old[b]].stale) b = e;
            come_along(m, in, n_in, box, old[b]); old[b] = old[--n_old];
        }
        /* and those the camera may turn or walk to, the nearest first; in frames with little to do */
        const int cx = camera_tile(m, 0), cy = camera_tile(m, 1);
        if (!(k->turn & 1u) && n_in[0] + n_in[1] < 8) for (int q = 0; q < AHEAD_TILES; q++) {
            int best = AHEAD_FAR * AHEAD_FAR + 1, at = -1;
            for (int e = 0; e < m->side * m->side; e++) {
                const tile* t = &m->t[e];
                if (t->state == T_GOOD && t->newest <= t->seq && !t->stale) continue;
                const int d = (t->x - cx) * (t->x - cx) + (t->y - cy) * (t->y - cy);
                if (d >= best || is_in(in, n_in, (uint16_t)e) || !fits(m, n_in, box, e)) continue;
                best = d; at = e;
            }
            if (at < 0) break;
            come_along(m, in, n_in, box, (uint16_t)at);
        }
    }
    for (int p = 0; p < PARTS; p++) if (n_in[p]) {
        k->tiles += (uint64_t)n_in[p]; k->texels += (uint64_t)n_in[p] * TILE * TILE;
        pc_stat_add(N[i].texels, (uint64_t)n_in[p] * TILE * TILE);
        if (!serve(c, k, m, o, &k->p[p], in[p], n_in[p], fitted && p == 0, kind[p])) { k->game[G_FAILED]++; return 0; }
    }
    return ready;
}
static int movers(cascade* k)                           /* the list of what is drawn on top: the same for every cascade, their walks pick from it */
{
    uint8_t* chunk = NULL;
    if (S.movers_at == S.frame) { k->movers = S.movers; return 1; }
    memset(&k->movers, 0, sizeof k->movers);
    for (int i = 0; i < S.top; i++) {
        const int s = S.state[i];
        if (s != MOVING && s != NEW && !(s == HIDDEN && S.it[i].by_flag && S.it[i].cell == 0)) continue;       /* (the hidden ones cost nothing: should
                                                                                      a writer without a hook show one, it is there) */
        const uint8_t* e = live(i);
        if (e && !add(&k->movers, &chunk, e)) return 0;
    }
    if (!k->movers.n) {                                 /* a walk that finds nothing, not a kick without a walk: the game knows only the former */
        uint8_t e[ENTRY] = { 11 }, *n = vm_base + OWN_NOTHING;
        memset(n, 0, 16); n[0] = n[8] = 8;
        w32(e + 4, OWN_NOTHING); w32(e + 8, 16u);
        for (int q = 0; q < 3; q++) w32(e + 24 + 16 * q, 0x3F800000u);
        if (!add(&k->movers, &chunk, e)) return 0;
    }
    close_list(&k->movers, chunk);
    S.movers = k->movers; S.movers_at = S.frame;
    return 1;
}
/* What the frame before has left undone, and what the draw engine says. 1: it is best left alone for a while */
static int waits(cascade* k)
{
    for (int p = 0; p < PARTS; p++) {
        part* q = &k->p[p];
        if (!q->kicked) continue;
        q->kicked = 0;                                  /* listed, but its pass never came */
        if (++S.unpassed == 1u) fprintf(stderr, "[shstill] a view of our own was listed and not drawn\n");
        if (S.unpassed > 8u) stop("the passes of our own views do not come");
    }
    if (k->m) for (int i = 0; i < k->m->side * k->m->side; i++) if (k->m->t[i].state == T_SENT) k->m->t[i].state = T_EMPTY;
    k->n_empty = 0; memset(k->empty_anew, 0, sizeof k->empty_anew);
    if (g_shst.refused) { stop("the draw engine has no such maps (its reason is above)"); return 1; }
    if (g_shst.faults != S.faults) {
        S.faults = g_shst.faults; S.wait = S.frame + FAULT_WAIT;
        for (int i = 0; i < SHST_MAPS; i++) if (S.maps[i].used) empty_map(&S.maps[i], i / 2, ANEW_ENGINE);
        if (++S.n_faults >= MAX_FAULTS) stop("the draw engine could not do its part too often");
        return 1;
    }
    return S.wait > S.frame;
}

static void frame(ppu_context* c, cascade* k, ppu_hook_body body)
{
    const int i = (int)(k - S.c), waiting = waits(k);
    const ppu_context at = *c;
    shown* o = &k->at;
    int ours = 0, ok = 0, why = G_WARM;

    count(k);
    k->frames++; k->turn++; k->lay = k->movers_on = 0;
    if (!S.off && !S.looked) { S.looked = 1; things(c, k->view, S.c[0].want || S.c[1].want || S.c[2].want); }      /* (one that is being made must not hold up the other) */
    if (S.redo_at && i == 0 && S.frame >= S.redo_at) {  /* the same view with maps that hold nothing from before .. */
        S.redo_at = 0;
        for (int m = 0; m < SHST_MAPS; m++) if (S.maps[m].used) empty_map(&S.maps[m], m / 2, ANEW_TEST);
        fprintf(stderr, "[shstill] TEST: all maps anew at frame %u\n", S.frame);
    }
    if (S.game_at && i == 0 && S.frame >= S.game_at) { S.game_at = 0; stop("TEST: the game's own way from here on"); }        /* .. and as the game draws it */
    if (S.off) goto out;
    if (waiting) { why = G_WAIT; goto out; }
    if (!g_shst.tiles) goto out;                        /* asked for in the pass (hook_lists) */
    if (!real_manager(k)) goto out;                     /* the view's first frame */
    /* while the map is being made, the view may hold what inf1_shadowcache.c keeps: ours is always fitted anew */
    if (!k->now && !fit_own(c, k, &k->p[0])) { why = G_FAILED; goto out; }
    if (!measure(k->now ? k->view : k->p[0].view, o)) { why = G_SHAPE; goto out; }
    if (!same_sun(o)) {
        why = G_SUN;
        for (int m = 0; m < SHST_MAPS; m++) if (S.maps[m].used) empty_map(&S.maps[m], m / 2, ANEW_SUN);
        for (int n = 0; n < S.top; n++) { S.it[n].hash ^= 1u; again(n); }       /* every rectangle is another one */
        goto out;
    }
    if (S.frame - S.sun_at < SUN_RESTS) { why = G_SUN; goto out; }
    why = -1;
    ok = prepare(c, k, o, !k->now);
    ours = k->now && ok && movers(k);
    if (!ours && k->now && ok) { k->game[G_FAILED]++; ok = 0; }
    if (!k->now) why = G_WARM;
out:
    if (why >= 0) k->game[why]++;
    if (S.off) ok = 0;
    k->want = ok;
    if (k->m && (why == -1 || why == G_WARM) && (k->guess_game == ours || !k->guess_good || (k->turn & 15u) == 0u)) {
        k->guess = under(o, !ours); k->guess_good = !S.behind && S.n_state[NEW] == 0u;
    }
    k->guess_game = !ours;
    if (!ours && k->measured > 60 && k->guess > 1000.0 && k->ratio > 1.6f && k->guess_good) stop("the game lists casters that are not among the things found here");
    *c = at;
    k->unread = 1;
    if (ours) { k->ours++; k->lay = k->movers_on = 1; }
    go_on(H_KICK, c, body);
    if (inf1_shadowcache_kept(k->view)) k->unread = 0;
    begin_own(c, k);
}

/* ---- words into the command buffer ---- */

static uint32_t room(ppu_context* c, uint32_t words)    /* where they go; 0: no room */
{
    const uint32_t b = g32(COMMANDS), bytes = 4u * words;
    if (!gok(b)) return 0;
    if (g32(b + 8u) + bytes > g32(b + 4u)) {
        call(c, F_ROOM, b, words);
        if (g32(b + 8u) + bytes > g32(b + 4u)) return 0;
    }
    const uint32_t at = g32(b + 8u);
    if (!gok(at)) return 0;
    p32(b + 8u, at + bytes);
    return at;
}
static int mark(ppu_context* c, const shst_cmd* q)
{
    const uint32_t at = room(c, 3);
    if (!at) return 0;
    p32(at, 0x00080100u); p32(at + 4u, SHST_TOKEN); p32(at + 8u, shst_send(q));
    return 1;
}
static int viewport(ppu_context* c, float z, float zs)  /* the shadow passes' own (0x419B20) but for the heights */
{
    const uint32_t at = room(c, 9);
    if (!at) return 0;
    const float v[8] = { 512.f, 512.f, z, 0.f, 512.f, -512.f, zs, 0.f };
    p32(at, 0x00200A20u);
    for (uint32_t i = 0; i < 8u; i++) pf(at + 4u + 4u * i, v[i]);
    return 1;
}

/* ---- the hooks ---- */

/* one of our cascades of a sun with a depth map; -1: none */
static int which(uint32_t view, uint32_t light, uint32_t camera)
{
    if (!gok(view) || !gok(light) || !gok(camera)) return -1;
    const uint32_t kind = g32(light + L_KIND), n = g32(SETTINGS + 4u), at = g32(view + V_CASCADE);
    if (!gok(kind) || g32(kind + 0xC4u) != 0u || g32(kind + 0x154u) == 2u || g32(kind + 0x154u) == 3u) return -1;
    if (vm_base[light + L_OWN_LIST] || (int32_t)g32(light + L_TEXELS) > 0 || g32(SETTINGS + 8u) != WINDOW) return -1;
    if (n < 3u || n > 8u || g32(view + V_FLAGS) != 2u || at >= n) return -1;
    const int i = (int)(n - 1u - at);
    return i < S.level ? i : -1;
}
static cascade* of_view(uint32_t view) { for (int i = 0; i < S.level; i++) if (S.c[i].view == view && view) return &S.c[i]; return NULL; }
static part* own_part(uint32_t view, cascade** k)
{
    if (view) for (int i = 0; i < S.level; i++) for (int p = 0; p < PARTS; p++) if (S.c[i].p[p].view == view) { *k = &S.c[i]; return &S.c[i].p[p]; }
    return NULL;
}

static void hook_fit(ppu_context* c, ppu_hook_body body)
{
    if (S.own) { ppu_hook_call(c, body); return; }
    if (S.borrowed && c->thread_id == 1) managers_back(c);
    const uint32_t view = (uint32_t)c->gpr[3], light = (uint32_t)c->gpr[4], camera = (uint32_t)c->gpr[5];
    const int i = c->thread_id != 1 || S.off ? -1 : which(view, light, camera);
    if (i < 0) { go_on(H_FIT, c, body); return; }
    cascade* k = &S.c[i];
    if (!S.fits || S.fits >> i & 1u) { S.fits = 0; S.looked = 0; S.frame++; S.bank_at = 0; say(); }     /* (asked for every cascade in every frame, seen or not) */
    S.fits |= 1u << i;
    if (k->light && k->light != light) {
        k->lights = S.frame - k->light_at < 30u ? k->lights + 1 : 0; k->light_at = S.frame;
        if (k->lights > 20) { stop("more than one sun"); go_on(H_FIT, c, body); return; }
    }
    if (k->light != light) for (int p = 0; p < PARTS; p++) if (k->p[p].view) { give_back(c, k->p[p].view); k->p[p].view = 0; k->p[p].kicked = k->p[p].unread = 0; }
    if (k->light != light || k->view != view) { k->want = 0; k->unread = 0; }
    k->view = view; k->light = light; k->kind = g32(light + L_KIND); k->camera = camera; k->index = (int)g32(view + V_CASCADE);
    k->fit = *c; k->seen_fit = 1; k->lay = 0;
    k->now = k->want;                                   /* decided in the frame before */
    go_on(H_FIT, c, body);
}
static void hook_kick(ppu_context* c, ppu_hook_body body)
{
    cascade* k = c->thread_id != 1 || S.off ? NULL : of_view((uint32_t)c->gpr[4]);
    if (!k || !k->seen_fit) { go_on(H_KICK, c, body); return; }
    k->seen_fit = 0;
    if (k->now && inf1_shadowcache_kept(k->view)) { k->shown_again++; go_on(H_KICK, c, body); return; }      /* its lists stay empty, its pass says so */
    frame(c, k, body);
}
/* the chain of cells is ours while this one call reads it */
static void hook_walk(ppu_context* c, ppu_hook_body body)
{
    const uint32_t view = (uint32_t)c->gpr[4];
    cascade* k = NULL;
    part* p = c->thread_id != 1 ? NULL : own_part(view, &k);
    if (!p) { k = c->thread_id != 1 ? NULL : of_view(view); if (k && !k->movers_on) k = NULL; }
    if (!k || (uint32_t)c->gpr[3] != SCENE) { go_on(H_WALK, c, body); return; }
    const uint32_t first = g32(SCENE);
    if (p) {
        p32(OWN_CELL + CELL_NEXT, 0u); p32(OWN_CELL + LIST + LIST_LAST, p->l.last); p32(OWN_CELL + LIST + LIST_SIZE, p->l.size);
        p32(SCENE, OWN_CELL);
        go_on(H_WALK, c, body);
        p32(SCENE, first);
        return;
    }
    const uint32_t next = g32(MOVERS + CELL_NEXT), last = g32(MOVERS + LIST + LIST_LAST), size = g32(MOVERS + LIST + LIST_SIZE);
    p32(MOVERS + CELL_NEXT, 0u); p32(MOVERS + LIST + LIST_LAST, k->movers.last); p32(MOVERS + LIST + LIST_SIZE, k->movers.size);
    p32(SCENE, MOVERS);
    go_on(H_WALK, c, body);
    p32(SCENE, first); p32(MOVERS + CELL_NEXT, next); p32(MOVERS + LIST + LIST_LAST, last); p32(MOVERS + LIST + LIST_SIZE, size);
    k->movers_on = 0;
}
static void hook_draw(ppu_context* c, ppu_hook_body body)
{
    cascade* k = c->thread_id != 1 ? NULL : of_view((uint32_t)c->gpr[3]);
    if (k) for (int p = 0; p < PARTS; p++) if (k->p[p].kicked) {
        const ppu_context keep = *c;
        k->p[p].kicked = 0; S.unpassed = 0;
        c->gpr[3] = k->p[p].view;
        ppu_hook_call(c, body);
        *c = keep;
    }
    go_on(H_DRAW, c, body);
}
static void sent(map* m, const uint16_t* t, int n) { for (int i = 0; i < n; i++) if (m->t[t[i]].state == T_SENT) m->t[t[i]].state = T_GOOD; }

static void hook_lists(ppu_context* c, ppu_hook_body body)
{
    const uint32_t view = (uint32_t)c->gpr[3];
    cascade* k = NULL;
    part* p = c->thread_id != 1 ? NULL : own_part(view, &k);
    if (p) {                                            /* our own pass: heights from further up and down */
        map* m = k->m;
        const int deep = viewport(c, p->zo, p->zs), side = m->side * TILE;
        ppu_hook_call(c, body);
        shst_cmd q = { .op = SHST_STORE, .map = (uint32_t)(m - S.maps), .tiles = (uint32_t)m->side, .u = mod(p->x * TILE, side), .v = mod(p->y * TILE, side),
                       .x1 = p->w * TILE, .y1 = p->h * TILE, .a = 1.f };
        memcpy(q.anew, p->anew, sizeof q.anew);
        if (deep && mark(c, &q)) sent(m, p->t, p->n);
        viewport(c, 0.5f, 0.5f);
        return;
    }
    k = c->thread_id != 1 ? NULL : of_view(view);
    if (!k || (S.off && !k->lay)) { go_on(H_LISTS, c, body); return; }                 /* (this frame's list may lack the still ones already) */
    if (!g_shst.tiles && !g_shst.refused && S.frame % 30u == 1u) { const shst_cmd q = { .op = SHST_ASK }; mark(c, &q); }
    if (k->n_empty) {
        shst_cmd q = { .op = SHST_STORE, .map = (uint32_t)(k->m - S.maps), .tiles = (uint32_t)k->m->side, .a = 1.f };
        memcpy(q.anew, k->empty_anew, sizeof q.anew);
        if (mark(c, &q)) sent(k->m, k->empty, k->n_empty);
        k->n_empty = 0;
    }
    if (!k->lay) { go_on(H_LISTS, c, body); return; }
    const int side = k->m->side * TILE;
    const shst_cmd q = { .op = SHST_LAY, .map = (uint32_t)(k->m - S.maps), .tiles = (uint32_t)k->m->side, .u = mod(k->at.u0, side), .v = mod(k->at.v0, side),
                         .x1 = WINDOW, .y1 = WINDOW, .a = DEEP, .b = 0.5f - 0.5f * DEEP + 0.5f * (k->at.s.tz - k->m->tz0) };
    if (!mark(c, &q)) k->want = 0;
    k->lay = 0;
    go_on(H_LISTS, c, body);
}
static void hook_cell(ppu_context* c, ppu_hook_body body)
{
    const uint32_t ea = (uint32_t)c->gpr[3];
    for (int i = 1; i < S.n_cells; i++) if (S.cells[i].ea == ea) S.cells[i].dirty = 1;
    go_on(H_CELL, c, body);
}
static void note(uint32_t v)
{
    const uint32_t n = __atomic_load_n(&S.event_n, __ATOMIC_RELAXED);
    __atomic_store_n(&S.event_ea[n % EVENTS], v, __ATOMIC_RELAXED);
    __atomic_store_n(&S.event_n, n + 1u, __ATOMIC_RELEASE);
}
static void hook_hide(ppu_context* c, ppu_hook_body body) { const uint32_t t = (uint32_t)c->gpr[3]; go_on(H_HIDE, c, body); if (c->thread_id == 1) note(t & ~1u); }
static void hook_show(ppu_context* c, ppu_hook_body body) { const uint32_t t = (uint32_t)c->gpr[3]; go_on(H_SHOW, c, body); if (c->thread_id == 1) note(t & ~1u); }
static void hook_object(ppu_context* c, ppu_hook_body body)
{
    const uint32_t t = (uint32_t)c->gpr[3], o = gok(t) ? g32(t + 20u) : 0u;
    go_on(H_OBJECT, c, body);
    if (c->thread_id == 1 && o) note(o | 1u);
}

/* Everything that streams in has a piece hidden and one shown right after it was made, by the hundred: a few are told in a picture, the guard finds the rest. (More
 * than fit into the list would have every thing asked again.) */
enum { PIECES_TOLD = 16 };
static ppu_hook_fn s_pieces_was;
static void hook_pieces(ppu_context* c, ppu_hook_body body)
{
    const uint32_t t = (uint32_t)c->gpr[3], from = (uint32_t)c->lr;
    if (s_pieces_was) s_pieces_was(c, body); else ppu_hook_call(c, body);
    if (c->thread_id != 1 || from - EA(0x001139D8) < EA(0x0011424C) - EA(0x001139D8)) return;              /* (a thing is being made) */
    if (S.event_n - S.event_done < PIECES_TOLD && !(S.event_n != S.event_done && S.event_ea[(S.event_n - 1u) % EVENTS] == (t & ~1u))) note(t & ~1u);
}

/* the game's own three functions that write a line of the list of what can move; the PC code marks by itself (object_updates.cpp) */
static void mark_go(int h, ppu_context* c, ppu_hook_body body) { if (S.mark_was[h]) S.mark_was[h](c, body); else ppu_hook_call(c, body); }
static void mark_joins(ppu_context* c, ppu_hook_body body) { mark_go(M_JOINS, c, body); mover_lines_all(&g_mover_lines); }
static void mark_leaves(ppu_context* c, ppu_hook_body body) { mark_go(M_LEAVES, c, body); mover_lines_all(&g_mover_lines); }
static void mark_moves(ppu_context* c, ppu_hook_body body)
{
    const uint32_t t = (uint32_t)c->gpr[4];
    mark_go(M_MOVES, c, body);
    const uint32_t line = gok(t) ? g32(t + THING_LINE) : ~0u;
    if (line != ~0u) mover_lines_mark(&g_mover_lines, line);
}
static void marks_install(void)
{
    static const ppu_hook_fn fn[MARK_HOOKS] = { mark_joins, mark_leaves, mark_moves };
    const char* const e = getenv("PS3_PC_SHADOW_STILL_MARKS");
    if (e && *e == '0') return;
    for (int i = 0; i < MARK_HOOKS; i++) if (!ppu_hook_exists(kMarkHook[i])) return;            /* (compared whole, as ever) */
    for (int i = 0; i < MARK_HOOKS; i++) { S.mark_was[i] = ppu_hook_get(kMarkHook[i]); ppu_hook_set(kMarkHook[i], fn[i]); }
    mover_lines_all(&g_mover_lines);
    __atomic_store_n(&g_mover_lines.on, 1u, __ATOMIC_RELEASE);
    fprintf(stderr, "[shstill] of what can move only the lines that were written are looked at (PS3_PC_SHADOW_STILL_MARKS)\n");
}

void inf1_shadowstill_install(void)
{
    where_they_are();
    static const ppu_hook_fn fn[HOOKS] = { hook_fit, hook_kick, hook_walk, hook_draw, hook_lists, hook_cell, hook_hide, hook_show, hook_object };
    const char* e = getenv("PS3_PC_SHADOW_STILL");
    S.level = e && *e ? atoi(e) : USUAL;
    if (S.level < 1) return;
    if (S.level > CASCADES) S.level = CASCADES;
    e = getenv("PS3_PC_SHADOW_STILL_LATE"); S.late = e && *e ? atoi(e) : 2;
    if (S.late < 0 || S.late > 64) S.late = 2;
    e = getenv("PS3_PC_SHADOW_STILL_TEST");
    if (e && *e) { char* t; S.redo_at = strtoul(e, &t, 10); if (*t == ':') S.game_at = strtoul(t + 1, NULL, 10); }
    e = getenv("PS3_PC_SHADOW_STILL_BLOCKS"); S.blocks = !(e && *e == '0');
    e = getenv("PS3_PC_SHADOW_STILL_GUARD"); S.guard_hz = e && *e ? atof(e) : (double)GUARD_HZ;
    e = getenv("PS3_PC_SHADOW_STILL_LOG"); S.log = e && *e ? atoi(e) : 1;
    for (int i = 0; i < HOOKS; i++)
        if (!ppu_hook_exists(kHook[i])) { fprintf(stderr, "[shstill] still shadow maps are off: this build has no hook at 0x%08X\n", kHook[i]); return; }
    for (uint32_t p = OWN >> 16; p < (OWN + OWN_SIZE) >> 16; p++)
        if (g_vm_page_bitmap[p >> 3] >> (p & 7u) & 1u) { fprintf(stderr, "[shstill] still shadow maps are off: memory at 0x%08X is in use\n", p << 16); return; }
    S.it = calloc(ITEMS, sizeof *S.it); S.r = calloc(ITEMS, sizeof *S.r); S.state = calloc(ITEMS, 1);
    S.cells = calloc(CELLS, sizeof *S.cells); S.w = calloc(WATCHES, sizeof *S.w); S.maps = calloc(SHST_MAPS, sizeof *S.maps); S.lost = calloc(ITEMS, sizeof *S.lost);
    if (!S.it || !S.r || !S.state || !S.cells || !S.w || !S.maps || !S.lost) { fprintf(stderr, "[shstill] still shadow maps are off: out of memory\n"); return; }
    S.free = -1;
    for (int i = 0; i < BUCKETS; i++) S.bucket[i] = -1;
    static const char* const name[7][CASCADES] = {
#define N3(x) { x " (far)", x " (2)", x " (1)" }
        N3("still casters kept"), N3("still casters drawn"), N3("moving casters drawn"), N3("casters, game's way"), N3("casters drawn"), N3("texels drawn anew"), N3("whole maps anew")
#undef N3
    };
    static const char* const what[7] = { "still shadow casters that came from the still map: not walked, not listed, not drawn", "still casters drawn into the still map",
        "casters drawn on top of it: moving things and characters", "what the game would have drawn for the cascade (after)", "what was drawn for it instead (all of it)",
        "texels of the still map that were drawn", "still maps started again (0 in play)" };
    for (int i = 0; i < CASCADES; i++) {
        uint64_t** const to[7] = { &N[i].kept, &N[i].fresh, &N[i].movers, &N[i].game, &N[i].ours, &N[i].texels, &N[i].whole };
        for (int k = 0; k < 7; k++) *to[k] = pc_stat_slot("Shadows", name[k][i], what[k], PC_STAT_COUNT);
        S.c[i].ratio = 1.f;
    }
    static const char* const gone[OUTS] = { "taken out: moved", "taken out: hidden", "taken out: gone", "taken out: detail level", "taken out: other" };
    for (int i = 0; i < OUTS; i++) s_out[i] = pc_stat_slot("Shadows", gone[i], "still things taken out of the still maps", PC_STAT_COUNT);
    for (int i = 0; i < HOOKS; i++) { S.was[i] = ppu_hook_get(kHook[i]); ppu_hook_set(kHook[i], fn[i]); }
    if (ppu_hook_exists(PIECES)) { s_pieces_was = ppu_hook_get(PIECES); ppu_hook_set(PIECES, hook_pieces); }
    marks_install();
    fprintf(stderr, "[shstill] still shadow casters are drawn once, moving ones on top of them: the far cascade%s\n", S.level > 2 ? " and the two before it" : S.level > 1 ? " and the one before it" : "");
}
