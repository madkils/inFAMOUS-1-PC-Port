/* draw_walk.h -- the walk through the scene's tree: which parts of the world are drawn (jobmod_50f371dc382d.c has the two ways in).
 *
 * THE TREE
 * The world is a tree of small command lists ("nodes") in main memory. A walk starts with one list, follows everything it leads
 * to and writes down what has to be drawn. Per node it knows where the node stands (a "place": a 3x4 matrix, a transform number and
 * one more word for the draw items) and a detail level (0..7, 7 = nothing decided yet). The commands of a node:
 *
 *     op  bytes
 *      0    -   jump forward
 *      1   12   a box: not in view -> skip the next n bytes
 *      2   16   a box: in view -> visit another node
 *      3   12   further away than the level's distance -> skip the next n bytes
 *      4   16   near enough -> visit another node, at that level
 *      5   24   near enough -> visit one node, else the other
 *      6   24   the same, but only if one of 128 switches is on (off: always the far one)
 *      7    8   a draw item (goes into the output)
 *    8, 9    8   nothing
 *     10   24   visit another node unless its plane faces away from the camera (a parameter turns the test on)
 *     11   72   an instance: visit another node with a new matrix
 *     12   20   as 4  (position as floats, not as 16-bit numbers)
 *     13   28   as 5
 *     14   28   as 6
 *
 * "Visit" pushes the node on a stack; the last one pushed is walked first. The order of the draw items follows from that, so it
 * is kept to the letter: one node is popped ahead (the PS3 fetched it while it worked on the one before).
 *
 * View test: a box is out if it lies outside one of the first four planes; the planes after them form a small tree (more view
 * planes, then the shapes that hide things or cut the view), walked with a stack of its own.
 *
 * WHAT THE WORK GROWS WITH
 * Nearly all nodes are instances: lists of 128 of them, each leading to a node that begins with a box around everything in it.
 * Four in five of those boxes are out of view. So a run of instances is taken eight at a time (four without AVX2): matrices,
 * boxes and planes side by side. One that is out leaves only a count on the stack (it keeps its turn, because of the node popped
 * ahead); one that is in view starts behind its box. A place is made once per instance in view, and the nodes under it point to it.
 *
 * What is left of a run is tested against the planes behind the first four together (planes_for_many). A box that lies in view as a whole,
 * with no plane through it, answers for everything in it: the boxes inside are not asked any more (node.clear; walk.at_once turns both off).
 * That can only list more than the PS3, never less, and only where a box does not touch the one it is in.
 *
 * Nothing is kept from one frame to the next: nobody tells when a tree changes, and to find out is to read it, which is most of
 * what the walk costs.
 *
 * LIMITS
 * None: matrices, distances, detail levels, the items and their order are the same to the bit. The test of many at a time makes
 * each box larger by 2^-19 of its distance from the origin and its size, more than the rounding of either way, so what it throws out
 * the PS3 throws out as well. What it keeps so near to a plane that the rounding could decide is asked once more, one at a time and with
 * the PS3's own numbers (the node starts at its box instead of behind it). Such boxes are not rare: a wall that hides things and a
 * box that ends at that wall stay so for as long as one looks at them.
 *
 * NUMBERS
 * The caller has set the PS3's rounding (toward zero, no denormals). The PS3 has no infinity either; the results only differ once
 * a number leaves the ordinary range. So the inputs are checked against bounds that keep every intermediate result far inside
 * it ("tame"), once per matrix / job, and the plain code runs. Anything else goes through the same formulas with the exact
 * helpers (X = 1 below).
 */
#ifndef NATIVES_SPU_DRAW_WALK_H
#define NATIVES_SPU_DRAW_WALK_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <immintrin.h>
#include <stdint.h>
#include <math.h>

#include "spu_context.h"
#include "spu_helpers.h"
#include "spu_jobrec.h"
#include "ps3emu/pc_city_inf1.h"
#include "kept_boxes.h"

#define FORCE_INLINE static inline __attribute__((always_inline))
#define COLD         static __attribute__((noinline, cold))
#define LIKELY(x)    __builtin_expect(!!(x), 1)
#define UNLIKELY(x)  __builtin_expect(!!(x), 0)

enum {
    /* the parameters */
    P_CAMERA = 0x00, P_SWITCHES = 0x10, P_PLANES = 0x20, P_LIST_SIZE = 0x24, P_FLAGS = 0x28, P_HEADER = 0x2C,
    P_HEAD_COUNTER = 0x34, P_HEAD_LIMIT = 0x38, P_ITEM_COUNTER = 0x3C, P_ITEM_LIMIT = 0x40, P_STRIDE = 0x44,
    P_HEADER_BYTE = 0x46, P_DISTANCE = 0x48, P_Z_SCALE = 0x64, P_FIRST_PLANE = 0x70,
    INPUT_MAX = 0x4000,         /* parameters, planes and first list together; also the largest node */
    PLANE_SIZE = 32, PLANES_MAX = (INPUT_MAX - P_FIRST_PLANE) / PLANE_SIZE,
    LEVELS = 7,
    FACING_TEST = 32,           /* P_FLAGS */

    /* the output: a header of 256 bytes { 8 bytes of P_HEADER, P_HEADER_BYTE, +12 where the items are, +16 the end index of each of
     * the 120 keys } and the items, 12 bytes each. A reader takes a header's items as one piece of at most 1792 */
    HEADER_SIZE = 256, HEADER_BYTE = 8, HEADER_ITEMS = 12, HEADER_ENDS = 16, KEYS = 120, ITEMS_MAX = 1792, ITEM_SIZE = 12,

    NODES_MAX = 4096,           /* waiting at one time (the PS3 had room for 384) */
    PLACES_MAX = NODES_MAX + 8,
    PLANE_STACK = 64,
    PLANE_STEPS = 4096,         /* and so many looks at planes for one box (there are 10 to 60) */
    VISITS_MAX = 1 << 16,       /* nodes in one walk; the largest have 2,500. More: a node that leads back to itself */
    BOX_SIZE = 12,              /* op 1 */
    INSTANCE = 11, INSTANCE_SIZE = 72,
};

/* Where a node stands, and what its draw items get. */
enum { IDENTITY, TAME, WILD };  /* the matrix: none; every number below 2^20; anything */
typedef struct place {
    __m128   m[4];              /* the images of x, y, z and the position (lane 3 unused); not set for IDENTITY */
    uint32_t transform;         /* goes into the draw items ... */
    uint32_t extra;             /* ... and so does this one: as it is in memory, big-endian */
    uint32_t kind;
    uint32_t pad;
} place;

/* A node on the stack: where its commands are. */
typedef struct node {
    uint32_t ea, size;
    uint32_t dead;              /* so many nodes that are out of view wait right under it: they only take their turn */
    uint32_t mark;              /* the places in use when it was pushed */
    uint16_t at;                /* its place */
    uint8_t  level;
    uint8_t  from;              /* where its commands begin: behind a box that has been tested */
    uint8_t  live;              /* 0 = the node itself is gone, the ones under it are left */
    uint8_t  clear;             /* it lies in a box that is in view as a whole: no box in it is asked */
    uint8_t  pad[2];
} node;

typedef struct plane {          /* a view plane, host byte order */
    float    n[3], w;
    uint32_t behind, front;     /* the next plane for a box on that side, as a distance in planes; 0 = none */
    float    edge;              /* so much nearer comes a box that is larger by 1 each way, and more: EDGE * (|x| + |y| + |z|) */
    uint32_t pad;
} plane;
/* A box made larger by m is 2 m (|x| + |y| + |z|) nearer to a plane than one made smaller by m; the rest is for the sum's own rounding. */
#define EDGE 2.5f
#define SLACK 0x1p-19f          /* of a box's distance from the origin and its size: more than any rounding of it */

typedef struct item { uint32_t key, w[3]; } item;       /* w: big-endian, as they go out */

/* A node being worked on or popped ahead (two of them, taking turns) */
typedef struct slot {
    node           n;
    const uint8_t* p;
    uint32_t       lsa, tag;    /* the older way: its buffer in local store */
    int            wait;        /* it is still on its way there */
} slot;

/* What a walk needs of memory, kept by each thread. */
typedef struct walk_room {
    place    places[PLACES_MAX];
    node     stack[NODES_MAX];
    item     items[ITEMS_MAX];
    plane    planes[PLANES_MAX];
    uint8_t  header[HEADER_SIZE] __attribute__((aligned(16)));
    uint8_t  sorted[(ITEMS_MAX * ITEM_SIZE + 127) & ~127] __attribute__((aligned(16)));
    uint8_t  marks[INPUT_MAX];  /* (a check or a replay) which bytes of a write nobody reads */
} walk_room;

typedef struct walk walk;
struct walk {
    walk_room* room;
    void*      user;            /* the caller's */
    const uint8_t* mem;         /* main memory, or NULL: every node is asked for with fetch */
    uint64_t page;              /* 64 KB of it that are known to be there */
    void (*fetch)(walk*, slot*, uint32_t ea, uint32_t size);     /* a node that cannot be read in place: sets p and wait. p = NULL: there is none */
    void (*arrive)(walk*, slot*);                               /* waits for it */
    void (*write)(walk*);                                       /* the items so far go out: sort_items, then count = 0 */

    /* view test */
    uint32_t     n_planes, tree;
    int          planes_tame;
    int          at_once;                               /* the planes for many boxes at once, and nothing asked inside a box that is all in view */
    int          gaps;                                  /* many at once also where a list has gaps */
    int          kept;                                  /* the boxes of the scene's own lists are those kept from before (needs mem and at_once) */
    uint32_t     first;                                 /* where the first list is, for that; 0 = not known */
    __m128       nx, ny, nz, nw;                        /* the first four planes */
    __m128       nedge;                                 /* ... and plane.edge of each */

    /* distance test */
    __m128   camera, z_scale;
    int      distance_tame;
    float    reach[LEVELS];                             /* distance squared, at most FLT_MAX */
    uint32_t reach_bits[LEVELS];                        /* the SPU's own result */

    /* visiting */
    uint32_t switches[4];
    uint32_t sp, top;                                   /* nodes waiting, places in use */

    /* output */
    uint32_t draw_mask, facing_test, stride;
    uint32_t count;
    uint32_t head_counter, head_limit, item_counter, item_limit;
    uint32_t per_key[256];

    /* the static city (PS3_PC_CITY), NULL without it */
    const pc_city_host* city;
    uint32_t city_pass, city_out;                       /* city_out: the generation whose items are left out, 0 = none */
    uint32_t city_n[PC_CITY1_CODES];                    /* what the registry said to the items */
    uint32_t city_from;                                 /* the items from here on have not been asked about yet */
    int      city_many;                                 /* they are asked about many at once (set by the caller, needs look_many) */
    int      city_listed;                               /* (compared with the original job) the city's items are counted and listed all the same */
};

/* A test counts where the work goes (tests/test_draw_walk_cost.c): nodes, instances in groups, boxes against the planes behind the first
 * four, planes looked at for them (a group's count once), boxes asked one at a time. */
#ifndef WALK_COUNT
#define WALK_COUNT(what, n) ((void)0)
#endif

/* ---- small things ---- */
FORCE_INLINE uint32_t be32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
FORCE_INLINE uint32_t be16(const uint8_t* p) { uint16_t v; memcpy(&v, p, 2); return __builtin_bswap16(v); }

#define SWAP32 _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12)
#define SPLAT(v, i) _mm_shuffle_ps((v), (v), (i) * 0x55)

COLD void odd(const char* what, uint32_t v)     /* data the original could not have handled either */
{
    static int said;
    if (__atomic_fetch_add(&said, 1, __ATOMIC_RELAXED) < 8)
        fprintf(stderr, "[scene walk] %s (0x%X)\n", what, v);
}

/* ---- SPU arithmetic. X = 0: plain SSE, for tame operands. X = 1: exact for everything. ---- */
FORCE_INLINE u128   q_(__m128 v) { return spu__xs(_mm_castps_si128(v)); }
FORCE_INLINE __m128 v_(u128 v)   { return _mm_castsi128_ps(spu__xl(v)); }

FORCE_INLINE __m128 add(__m128 a, __m128 b, const int X) { return X ? v_(spu_fa_lean(q_(a), q_(b))) : _mm_add_ps(a, b); }
FORCE_INLINE __m128 sub(__m128 a, __m128 b, const int X) { return X ? v_(spu_fs_lean(q_(a), q_(b))) : _mm_sub_ps(a, b); }
FORCE_INLINE __m128 mul(__m128 a, __m128 b, const int X) { return X ? v_(spu_fm_lean(q_(a), q_(b))) : _mm_mul_ps(a, b); }
/* a * b + c, rounded once */
FORCE_INLINE __m128 mad(__m128 a, __m128 b, __m128 c, const int X)
{
    return X ? v_(spu_fma_lean(q_(a), q_(b), q_(c))) : spu__xfma_rz(a, b, c);
}
/* c - a * b, exact */
FORCE_INLINE __m128 nms(__m128 a, __m128 b, __m128 c) { return v_(spu_fnms_lean(q_(a), q_(b), q_(c))); }
/* a > b per lane, exact */
FORCE_INLINE __m128 gt(__m128 a, __m128 b) { return v_(spu_fcgt_lean(q_(a), q_(b))); }

/* (x + y) + z, in every lane */
FORCE_INLINE __m128 sum3(__m128 v, const int X) { const __m128 s = add(add(v, SPLAT(v, 1), X), SPLAT(v, 2), X); return SPLAT(s, 0); }

FORCE_INLINE __m128 magnitude(__m128 v) { return _mm_and_ps(v, _mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF))); }

/* x, y, z all below 2^20 (false for the SPU's numbers past the host's range: they read as infinity / NaN here) */
FORCE_INLINE int tame(__m128 v)
{
    return (_mm_movemask_ps(_mm_cmplt_ps(magnitude(v), _mm_set1_ps(0x1p20f))) & 7) == 7;
}
FORCE_INLINE int tame4(__m128 a, __m128 b, __m128 c, __m128 d)
{
    const __m128 lim = _mm_set1_ps(0x1p20f);
    const __m128 ab = _mm_and_ps(_mm_cmplt_ps(magnitude(a), lim), _mm_cmplt_ps(magnitude(b), lim));
    const __m128 cd = _mm_and_ps(_mm_cmplt_ps(magnitude(c), lim), _mm_cmplt_ps(magnitude(d), lim));
    return (_mm_movemask_ps(_mm_and_ps(ab, cd)) & 7) == 7;
}

/* a vector / a point through a matrix */
FORCE_INLINE __m128 turn(const __m128 m[4], __m128 v, const int X)
{
    return mad(m[2], SPLAT(v, 2), mad(m[1], SPLAT(v, 1), mul(m[0], SPLAT(v, 0), X), X), X);
}
FORCE_INLINE __m128 stand(const place* at, __m128 v, const int X)
{
    if (at->kind == IDENTITY) return v;                 /* 1 * x + 0 * y + 0 * z + 0: exactly x */
    return add(turn(at->m, v, X), at->m[3], X);
}

/* ---- view test ---- */
typedef struct box { __m128 hi, lo; } box;

/* The 8 bytes of a box: shift, centre as 3 signed bytes, shift, half size as 3 bytes; and its box in the world. */
FORCE_INLINE box world_box(const place* at, const uint8_t* p, const int X)
{
    const __m128i raw = _mm_loadl_epi64((const __m128i*)p);
    const __m128 centre = _mm_cvtepi32_ps(_mm_sll_epi32(_mm_cvtepi8_epi32(_mm_srli_epi64(raw, 8)), _mm_cvtsi32_si128(p[0] & 63)));
    const __m128 half   = _mm_cvtepi32_ps(_mm_sll_epi32(_mm_cvtepu8_epi32(_mm_srli_epi64(raw, 40)), _mm_cvtsi32_si128(p[4] & 63)));
    const __m128 hi = add(centre, half, X), lo = sub(centre, half, X);
    __m128 c = mul(add(lo, hi, X), _mm_set1_ps(0.5f), X), e = sub(hi, c, X);
    if (at->kind != IDENTITY) {
        c = stand(at, c, X);
        e = mad(magnitude(at->m[2]), SPLAT(e, 2),
                mad(magnitude(at->m[0]), SPLAT(e, 0), mul(magnitude(at->m[1]), SPLAT(e, 1), X), X), X);
    }
    return (box){ add(c, e, X), sub(c, e, X) };
}

/* Tame matrix, tame planes. 1 = outside one of the first four planes. */
FORCE_INLINE int outside_tame(const walk* w, const box b)
{
    const __m128 x = _mm_max_ps(_mm_mul_ps(w->nx, SPLAT(b.hi, 0)), _mm_mul_ps(w->nx, SPLAT(b.lo, 0)));
    const __m128 y = _mm_max_ps(_mm_mul_ps(w->ny, SPLAT(b.hi, 1)), _mm_mul_ps(w->ny, SPLAT(b.lo, 1)));
    const __m128 z = _mm_max_ps(_mm_mul_ps(w->nz, SPLAT(b.hi, 2)), _mm_mul_ps(w->nz, SPLAT(b.lo, 2)));
    return _mm_movemask_ps(_mm_cmpgt_ps(w->nw, _mm_add_ps(_mm_add_ps(x, y), z))) != 0;
}
/* The same box, tame: does it lie inside all of the first four planes, by more than any rounding? hair = SLACK of its numbers */
FORCE_INLINE int inside_tame(const walk* w, const box b, const float hair)
{
    const __m128 x = _mm_min_ps(_mm_mul_ps(w->nx, SPLAT(b.hi, 0)), _mm_mul_ps(w->nx, SPLAT(b.lo, 0)));
    const __m128 y = _mm_min_ps(_mm_mul_ps(w->ny, SPLAT(b.hi, 1)), _mm_mul_ps(w->ny, SPLAT(b.lo, 1)));
    const __m128 z = _mm_min_ps(_mm_mul_ps(w->nz, SPLAT(b.hi, 2)), _mm_mul_ps(w->nz, SPLAT(b.lo, 2)));
    const __m128 d = _mm_sub_ps(_mm_add_ps(_mm_add_ps(x, y), z), w->nw);
    return _mm_movemask_ps(_mm_cmpgt_ps(d, _mm_mul_ps(w->nedge, _mm_set1_ps(hair)))) == 15;
}
/* The planes behind them. 1 = in view, 0 = not, -1 = ask the exact form: the tree leaves its table, or (for a box that is larger by
 * `more` than it is) it is in view, but a box smaller by `more` might take another way through the planes. A larger box never gets
 * a 0 where a smaller one gets a 1.
 * split: set to 1 when a plane goes through the box, or nearly (hair, as in inside_tame). NULL = nobody asks. */
FORCE_INLINE int in_tree_tame(const walk* w, const box b, const float more, const float hair, int* split)
{
    int in = 1;
    const plane* const planes = w->room->planes;
    uint32_t later[PLANE_STACK], depth = 0, i = w->tree;
    for (uint32_t steps = 0; LIKELY(steps < PLANE_STEPS); steps++) {
        if (UNLIKELY(i >= w->n_planes)) return -1;
        WALK_COUNT(3, 1);
        const plane* pl = &planes[i];
        const __m128 n = _mm_load_ps(pl->n);
        const __m128 p = _mm_mul_ps(n, b.hi), q = _mm_mul_ps(n, b.lo);
        const __m128 least = _mm_min_ps(p, q), most = _mm_max_ps(p, q);
        const __m128 xy = _mm_unpacklo_ps(least, most); /* least x, most x, least y, most y */
        const __m128 s = _mm_add_ps(_mm_add_ps(xy, _mm_movehl_ps(xy, xy)), _mm_unpackhi_ps(least, most));
        const __m128 d = _mm_sub_ps(s, SPLAT(n, 3));    /* lane 0: the nearest corner's distance, lane 1: the farthest's */
        if (!(_mm_movemask_ps(_mm_cmpgt_ps(d, _mm_setzero_ps())) & 1)) {
            if (_mm_movemask_ps(_mm_cmplt_ps(d, _mm_setzero_ps())) & 2) {      /* all of it behind */
                if (pl->behind) { i += pl->behind; continue; }
                if (!depth) return 0;
                i = later[--depth];
                continue;
            }
            if (split) *split = 1;
            if (more > 0.0f) {                          /* on both sides, but one of them by a hair? */
                const __m128 hair = _mm_set1_ps(more * pl->edge);
                if ((_mm_movemask_ps(_mm_cmplt_ps(_mm_xor_ps(d, _mm_setr_ps(-0.0f, 0.0f, 0.0f, 0.0f)), hair)) & 3) != 0) in = -1;
            }
            if (pl->behind) {                           /* the part behind comes later */
                if (UNLIKELY(depth == PLANE_STACK)) return in;
                later[depth++] = i + pl->behind;
            }
        } else if (split) *split |= _mm_comile_ss(d, _mm_set_ss(hair * pl->edge));
        if (!pl->front) return in;
        i += pl->front;
    }
    return -1;
}

/* Both with the PS3's own numbers. */
COLD int in_view_exact(const walk* w, const place* at, const uint8_t* p)
{
    const plane* const planes = w->room->planes;
    const box b = world_box(at, p, 1);
    uint32_t i = 0;
    for (int k = 0; k < 4 && i < w->n_planes; k++) {
        const __m128 n = _mm_load_ps(planes[i].n);
        const __m128 u = mul(n, b.hi, 1), v = mul(n, b.lo, 1);
        const __m128 most = _mm_blendv_ps(u, v, gt(v, u));
        if (_mm_movemask_ps(gt(SPLAT(n, 3), sum3(most, 1))) & 1) return 0;
        i += planes[i].front;
    }
    uint32_t later[PLANE_STACK], depth = 0;
    for (int guard = 0; guard < PLANE_STEPS && i < w->n_planes; guard++) {
        const __m128 n = _mm_load_ps(planes[i].n);
        const uint32_t behind = planes[i].behind, front = planes[i].front;
        const __m128 u = mul(n, b.hi, 1), v = mul(n, b.lo, 1), m = gt(v, u);
        const __m128 nearest  = sub(sum3(_mm_blendv_ps(v, u, m), 1), SPLAT(n, 3), 1);
        const __m128 farthest = sub(sum3(_mm_blendv_ps(u, v, m), 1), SPLAT(n, 3), 1);
        if (!(_mm_movemask_ps(gt(nearest, _mm_setzero_ps())) & 1)) {
            if (_mm_movemask_ps(gt(_mm_setzero_ps(), farthest)) & 1) {
                if (behind) { i += behind; continue; }
                if (!depth) return 0;
                i = later[--depth];
                continue;
            }
            if (behind) {
                if (depth == PLANE_STACK) break;
                later[depth++] = i + behind;
            }
        }
        if (!front) return 1;
        i += front;
    }
    odd("the view planes have no end", i);
    return 1;
}

/* 0 = not in view, 1 = in view, 2 = in view, and so is every box inside this one (w->at_once only) */
FORCE_INLINE int in_view(const walk* w, const place* at, const uint8_t* p)
{
    WALK_COUNT(4, 1);
    if (LIKELY(at->kind != WILD && w->planes_tame)) {
        const box b = world_box(at, p, 0);
        if (outside_tame(w, b)) return 0;
        if (!w->at_once) {
            const int r = in_tree_tame(w, b, 0.0f, 0.0f, NULL);
            if (LIKELY(r >= 0)) return r;
        } else {
            __m128 far_ = _mm_max_ps(magnitude(b.hi), magnitude(b.lo));
            if (at->kind != IDENTITY) far_ = _mm_add_ps(far_, magnitude(at->m[3]));
            const float hair = _mm_cvtss_f32(sum3(far_, 0)) * SLACK;
            int split = 0;
            const int r = in_tree_tame(w, b, 0.0f, hair, &split);
            if (LIKELY(r >= 0)) return r && !split && inside_tame(w, b, hair) ? 2 : r;
        }
    }
    return in_view_exact(w, at, p);
}

/* ---- distance test: is the point nearer than the level's distance? (heights count for less) ---- */
FORCE_INLINE __m128 distance_squared(const walk* w, const place* at, __m128 v, const int X)
{
    const __m128 d = mul(sub(stand(at, v, X), w->camera, X), w->z_scale, X);
    return sum3(mul(d, d, X), X);
}
COLD int near_exact(const walk* w, const place* at, __m128 v, uint32_t level)
{
    return _mm_movemask_ps(gt(_mm_castsi128_ps(_mm_cvtsi32_si128((int)w->reach_bits[level])), distance_squared(w, at, v, 1))) & 1;
}
/* level < the node's <= 7, so it is one of the 7 distances */
FORCE_INLINE int near_enough(const walk* w, const place* at, __m128 v, uint32_t level, int v_tame)
{
    if (LIKELY(at->kind != WILD && w->distance_tame && v_tame))
        return _mm_comigt_ss(_mm_load_ss(&w->reach[level]), distance_squared(w, at, v, 0));
    return near_exact(w, at, v, level);
}

/* a position as three signed 16-bit numbers, in units of 4 */
FORCE_INLINE __m128 position16(const uint8_t* p)
{
    const __m128i v = _mm_shuffle_epi8(_mm_loadl_epi64((const __m128i*)(p - 2)),
                                       _mm_setr_epi8(-1, -1, 3, 2, -1, -1, 5, 4, -1, -1, 7, 6, -1, -1, -1, -1));
    return _mm_mul_ps(_mm_cvtepi32_ps(v), _mm_set1_ps(4.0f / 65536.0f));
}
/* three floats that end at p + 12 (reads the word before them, which is part of the command too) */
FORCE_INLINE __m128 position32(const uint8_t* p)
{
    return _mm_castsi128_ps(_mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(p - 4)),
                                             _mm_setr_epi8(7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12, -1, -1, -1, -1)));
}

/* ---- facing test (op 10): the plane {normal, distance} at p + 8 is moved into the world with the inverse matrix, scaled to
 * length 1, and the camera must not be behind it. Rare: exact arithmetic only. ---- */
COLD int faces_away(const walk* w, const place* at, const uint8_t* p)
{
    static const __m128 identity[4] = { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 }, { 0, 0, 0, 1 } };
    const __m128* m = at->kind == IDENTITY ? identity : at->m;
    const __m128 one = _mm_set1_ps(1.0f), zero = _mm_setzero_ps();
    const __m128 xyz = _mm_castsi128_ps(_mm_setr_epi32(-1, -1, -1, 0));
#define YZX(v) _mm_shuffle_ps((v), (v), _MM_SHUFFLE(0, 0, 2, 1))
    /* the inverse: cross products over the determinant */
    const __m128 c01 = YZX(nms(m[1], YZX(m[0]), mul(m[0], YZX(m[1]), 1)));
    const __m128 c20 = YZX(nms(m[0], YZX(m[2]), mul(m[2], YZX(m[0]), 1)));
    const __m128 c12 = YZX(nms(m[2], YZX(m[1]), mul(m[1], YZX(m[2]), 1)));
#undef YZX
    const __m128 det = sum3(mul(c01, m[2], 1), 1);
    const __m128 guess = v_(spu_fi(q_(det), spu_frest(q_(det))));
    const __m128 inv = _mm_and_ps(mad(nms(guess, det, one), guess, guess, 1), xyz);
    __m128 x = c12, y = c20, z = c01, t = zero;
    _MM_TRANSPOSE4_PS(x, y, z, t);                      /* x = the three x's, 0; y ...; z ... */
    x = mul(x, inv, 1);
    y = mul(y, inv, 1);
    z = mul(z, inv, 1);
    t = zero;
    _MM_TRANSPOSE4_PS(x, y, z, t);                      /* the rows of the inverse (its translation is not needed) */

    /* the plane in the world */
    const __m128 n = _mm_castsi128_ps(_mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(p + 8)), SWAP32));
    const __m128 normal = _mm_and_ps(mad(z, SPLAT(n, 2), mad(y, SPLAT(n, 1), mul(x, SPLAT(n, 0), 1), 1), 1), xyz);
    const __m128 shift = sum3(mul(_mm_blend_ps(m[3], one, 8), normal, 1), 1);
    __m128 pl = _mm_blend_ps(normal, add(SPLAT(n, 3), shift, 1), 8);

    /* to length 1, unless it has none */
    const __m128 len2 = sum3(mul(pl, pl, 1), 1);
    const __m128 est = v_(spu_fi(q_(len2), spu_frsqest(q_(len2))));
    const __m128 scale = mad(nms(len2, mul(est, est, 1), one), mul(est, _mm_set1_ps(0.5f), 1), est, 1);
    if (!(_mm_movemask_ps(gt(_mm_castsi128_ps(_mm_set1_epi32(0x38D1B717)), magnitude(len2))) & 1)) pl = mul(pl, scale, 1);

    const __m128 side = sub(sum3(mul(pl, _mm_blend_ps(w->camera, one, 8), 1), 1), SPLAT(pl, 3), 1);
    return _mm_movemask_ps(gt(zero, side)) & 1;
}

/* ---- output ---- */

/* The items by their key byte (stable): `sorted` and the end index of every key, as they go out. Returns how many. */
static uint32_t sort_items(walk* w, uint8_t ends[2 * KEYS], uint8_t* sorted)
{
    const uint32_t n = w->count;
    const item* const items = w->room->items;
    uint32_t next[256], at = 0;
    for (uint32_t k = 0; k < 256; k++) {
        next[k] = at;
        at += w->per_key[k];
        if (k < KEYS) { ends[2 * k] = (uint8_t)(at >> 8); ends[2 * k + 1] = (uint8_t)at; }
    }
    memset(w->per_key, 0, sizeof w->per_key);
    for (uint32_t i = 0; i < n; i++) memcpy(sorted + ITEM_SIZE * next[items[i].key]++, items[i].w, ITEM_SIZE);
    w->count = 0;
    return n;
}

/* What does the registry say to this item? 1 = the city draws it in this very frame (pc_city_inf1.h, level 3): not listed, so no
 * draw list job, no command and no draw is made for it. All a walk makes is its lists, so nothing else misses it. */
static __attribute__((noinline)) int ask_city(walk* w, const place* at, const uint8_t* p)
{
    const uint32_t object = at->transform + (be16(p + 2) & 0x1FFFu) * w->stride;
    const uint32_t says = w->city->look(pc_city1_item(object, p[1], w->city_pass), w->city_pass, w->city_out);
    w->city_n[says < PC_CITY1_CODES ? says : PC_CITY1_UNKNOWN]++;
    return says == PC_CITY1_OWNED && !w->city_listed;
}

/* The same for all items since the last time: those that the city draws are taken out of the list again. The table is asked for all of
 * them at once, so that its lines come from memory side by side and not one after the other. */
enum { CITY_AT_ONCE = 64 };
static __attribute__((noinline)) void ask_city_many(walk* w)
{
    item* const items = w->room->items;
    uint32_t to = w->city_from;
    for (uint32_t i = w->city_from; i < w->count; ) {
        uint32_t ask[CITY_AT_ONCE], n = 0;
        uint8_t says[CITY_AT_ONCE];
        for (; n < CITY_AT_ONCE && i + n < w->count; n++) ask[n] = pc_city1_item(__builtin_bswap32(items[i + n].w[1]), items[i + n].key, w->city_pass);
        w->city->look_many(ask, n, w->city_pass, w->city_out, says);
        for (uint32_t k = 0; k < n; k++, i++) {
            w->city_n[says[k] < PC_CITY1_CODES ? says[k] : PC_CITY1_UNKNOWN]++;
            if (says[k] == PC_CITY1_OWNED && !w->city_listed) w->per_key[items[i].key]--;
            else items[to++] = items[i];
        }
    }
    w->count = w->city_from = to;
}

FORCE_INLINE void draw(walk* w, const place* at, const uint8_t* p)
{
    if (UNLIKELY(w->city != NULL)) {
        if (!w->city_many) { if (ask_city(w, at, p)) return; }
        else if (w->count - w->city_from >= CITY_AT_ONCE || w->count == ITEMS_MAX) ask_city_many(w);
    }
    if (UNLIKELY(w->count == ITEMS_MAX)) { w->write(w); w->city_from = w->count; }
    item* it = &w->room->items[w->count++];
    it->key = p[1];
    memcpy(&it->w[0], p + 4, 4);
    it->w[1] = __builtin_bswap32(at->transform + (be16(p + 2) & 0x1FFFu) * w->stride);
    it->w[2] = at->extra;
    w->per_key[p[1]]++;
}

/* ---- visiting other nodes ---- */
FORCE_INLINE node* push(walk* w, uint32_t ea, uint32_t size, uint32_t level)
{
    uint32_t sp = w->sp;
    if (!(sp && !w->room->stack[sp - 1].live)) {
        if (UNLIKELY(sp == NODES_MAX)) { odd("too many nodes are waiting", ea); return NULL; }
        w->sp = ++sp;
        w->room->stack[sp - 1].dead = 0;
    }
    if (w->mem) {
        _mm_prefetch((const char*)w->mem + ea, _MM_HINT_T0);
        if (size > 64) _mm_prefetch((const char*)w->mem + ea + 64, _MM_HINT_T0);
    }
    node* n = &w->room->stack[sp - 1];
    n->live = 1;
    n->ea = ea;
    n->size = size;
    n->level = (uint8_t)level;
    n->from = 0;
    n->clear = 0;
    return n;
}
FORCE_INLINE void visit(walk* w, const place* at, uint32_t ea, uint32_t size, uint32_t level, int clear)
{
    if (!size) return;
    node* n = push(w, ea, size, level);
    if (UNLIKELY(!n)) return;
    n->at = (uint16_t)(at - w->room->places);
    n->mark = w->top;
    n->clear = (uint8_t)clear;
}
/* n nodes that are out of view as a whole: they only take their turn. */
FORCE_INLINE void visit_nothing(walk* w, uint32_t n)
{
    if (!n) return;
    if (w->sp && !w->room->stack[w->sp - 1].live) { w->room->stack[w->sp - 1].dead += n; return; }
    if (UNLIKELY(w->sp == NODES_MAX)) return;
    w->room->stack[w->sp].live = 0;
    w->room->stack[w->sp++].dead = n;
}
/* A new place. One that is no longer needed was given up in pop(). */
FORCE_INLINE place* new_place(walk* w)
{
    if (UNLIKELY(w->top == PLACES_MAX)) { odd("too many places", w->top); return NULL; }
    return &w->room->places[w->top];
}

FORCE_INLINE void combine(place* n, const place* at, __m128 x, __m128 y, __m128 z, __m128 t, const int X)
{
    n->m[0] = turn(at->m, x, X);
    n->m[1] = turn(at->m, y, X);
    n->m[2] = turn(at->m, z, X);
    n->m[3] = add(turn(at->m, t, X), at->m[3], X);
}
COLD void combine_exact(place* n, const place* at, __m128 x, __m128 y, __m128 z, __m128 t) { combine(n, at, x, y, z, t, 1); }

static const uint8_t UNIT[48] = { [0] = 0x3F, 0x80, [16] = 0x3F, 0x80, [32] = 0x3F, 0x80 };      /* 1 0 0  0 1 0  0 0 1  0 0 0 */
static node* visit_instance(walk* w, const place* at, const uint8_t* p, uint32_t level, int clear)     /* op 11 */
{
    const uint32_t size = be32(p + 8);
    if (!size) return NULL;
    place* const pl = new_place(w);
    node* const n = pl ? push(w, be32(p + 4), size & 0xFFFFu, level) : NULL;
    if (UNLIKELY(!n)) return NULL;
    n->at = (uint16_t)w->top;
    n->mark = ++w->top;
    pl->transform = be32(p + 16);
    memcpy(&pl->extra, p + 20, 4);
    const __m128 x = position32(p + 24), y = position32(p + 36), z = position32(p + 48), t = position32(p + 60);
    const int in_tame = tame4(x, y, z, t);
    if (at->kind == IDENTITY) {
        pl->m[0] = x; pl->m[1] = y; pl->m[2] = z; pl->m[3] = t;
        pl->kind = in_tame ? TAME : WILD;
        /* the way from a chunk to the one before it: a matrix that changes nothing */
        if ((size & 0xFFFFu) == KEPT_CHUNK && !memcmp(p + 24, UNIT, sizeof UNIT)) pl->kind = IDENTITY;
        n->clear = (uint8_t)(clear && in_tame);
        return n;
    }
    if (LIKELY(in_tame && at->kind == TAME)) combine(pl, at, x, y, z, t, 0);
    else combine_exact(pl, at, x, y, z, t);
    pl->kind = tame4(pl->m[0], pl->m[1], pl->m[2], pl->m[3]) ? TAME : WILD;
    n->clear = (uint8_t)(clear && pl->kind == TAME);
    return n;
}

/* A node where it is in main memory; NULL = it has to be asked for. (What the PS3's DMA engine would take, in ordinary memory.) */
FORCE_INLINE const uint8_t* in_place(walk* w, uint32_t ea, uint32_t size)
{
    const uint32_t whole = (size + 15u) & 0x1FFF0u;
    if (UNLIKELY(!w->mem || (ea & 15u) || whole > INPUT_MAX)) return NULL;
    if (LIKELY(((ea ^ w->page) | ((ea + whole) ^ w->page)) < 0x10000u)) return w->mem + ea;     /* where the last one was */
    if (ea >= 0xC0000000u || (size && !spu_native_ea_ok(ea, whole))) return NULL;
    if (size) w->page = ea & 0xFFFF0000u;
    return w->mem + ea;
}

/* ---- many instances at once ----
 * vec: 4 numbers side by side, 8 on a processor with AVX2. Vectors of x, y, z come in as two halves (instances i and i + 4). */
#if defined(__AVX2__)
enum { LANES = 8 };
typedef __m256 vec;
typedef __m256i veci;
#define V(op) _mm256_##op
#define V_AND(a, b)   _mm256_and_si256(a, b)
#define V_CAST(a)     _mm256_castsi256_ps(a)
#define V_BITS(a)     _mm256_castps_si256(a)
#define V_LESS(a, b)  _mm256_cmp_ps(a, b, _CMP_LT_OQ)
FORCE_INLINE veci v_halves(const uint8_t* p, const uint8_t* q) { return _mm256_inserti128_si256(_mm256_castsi128_si256(_mm_loadu_si128((const __m128i*)p)), _mm_loadu_si128((const __m128i*)q), 1); }
FORCE_INLINE veci v_swap(veci v) { return _mm256_shuffle_epi8(v, _mm256_broadcastsi128_si256(SWAP32)); }
#else
enum { LANES = 4 };
typedef __m128 vec;
typedef __m128i veci;
#define V(op) _mm_##op
#define V_AND(a, b)   _mm_and_si128(a, b)
#define V_CAST(a)     _mm_castsi128_ps(a)
#define V_BITS(a)     _mm_castps_si128(a)
#define V_LESS(a, b)  _mm_cmplt_ps(a, b)
FORCE_INLINE veci v_halves(const uint8_t* p, const uint8_t* q) { (void)q; return _mm_loadu_si128((const __m128i*)p); }
FORCE_INLINE veci v_swap(veci v) { return _mm_shuffle_epi8(v, SWAP32); }
#endif
typedef struct soa { vec x, y, z; } soa;

FORCE_INLINE vec v_abs(vec v) { return V(and_ps)(v, V_CAST(V(set1_epi32)(0x7FFFFFFF))); }
/* a * b + c, rounded as it comes: for what LIMITS has room for */
FORCE_INLINE vec v_mad(vec a, vec b, vec c)
{
#if defined(__FMA__)
    return V(fmadd_ps)(a, b, c);
#else
    return V(add_ps)(V(mul_ps)(a, b), c);
#endif
}
FORCE_INLINE vec v_dot(soa a, soa b) { return v_mad(a.z, b.z, v_mad(a.y, b.y, V(mul_ps)(a.x, b.x))); }
FORCE_INLINE soa v_all(__m128 v)        /* one vector for every lane */
{
    float f[4];
    _mm_storeu_ps(f, v);
    return (soa){ V(set1_ps)(f[0]), V(set1_ps)(f[1]), V(set1_ps)(f[2]) };
}
/* row k (3 floats, big-endian) of the matrices of LANES instances */
FORCE_INLINE soa v_rows(const uint8_t* const* p, uint32_t k)
{
    const uint32_t at = 24 - 4 + 12 * k;                /* (the word in front of the row comes along: part of the command too) */
#define ROWS(i) v_halves(p[i] + at, p[((i) + 4) % LANES] + at)
    const veci a = ROWS(0), b = ROWS(1), c = ROWS(2), d = ROWS(3);
#undef ROWS
    const veci ab = V(unpacklo_epi32)(a, b), cd = V(unpacklo_epi32)(c, d), AB = V(unpackhi_epi32)(a, b), CD = V(unpackhi_epi32)(c, d);
    return (soa){ V_CAST(v_swap(V(unpackhi_epi64)(ab, cd))), V_CAST(v_swap(V(unpacklo_epi64)(AB, CD))), V_CAST(v_swap(V(unpackhi_epi64)(AB, CD))) };
}

/* What stays the same for all instances of a list. */
typedef struct lanes_of {
    soa at[4], n[4], size[4];                           /* the parent's matrix; the first four planes, their magnitudes ... */
    vec w[4], edge[4], from;                            /* ... and distances, and plane.edge; how far off the parent is */
} lanes_of;
static void lanes_set(const walk* w, const place* at, lanes_of* s)
{
    __m128 n[4] = { w->nx, w->ny, w->nz, w->nw };
    float d[4];
    _mm_storeu_ps(d, w->nw);
    _MM_TRANSPOSE4_PS(n[0], n[1], n[2], n[3]);
    for (int k = 0; k < 4; k++) {
        s->n[k] = v_all(n[k]);
        s->size[k] = v_all(magnitude(n[k]));
        s->w[k] = V(set1_ps)(d[k]);
        s->edge[k] = V(mul_ps)(V(add_ps)(V(add_ps)(s->size[k].x, s->size[k].y), s->size[k].z), V(set1_ps)(EDGE));
        if (at->kind != IDENTITY) s->at[k] = v_all(at->m[k]);
    }
    s->from = at->kind != IDENTITY ? V(add_ps)(V(add_ps)(v_abs(s->at[3].x), v_abs(s->at[3].y)), v_abs(s->at[3].z)) : V(setzero_ps)();
}

/* The boxes of LANES instances in the world, where there is one: the middle, half the size a little too large: by so much each way */
typedef struct boxes_in_world {
    soa o, e;
    vec more;
    uint32_t boxed;                                     /* a bit for each: it begins with a box about the whole node */
} boxes_in_world;
/* .. against the first four planes */
typedef struct look {
    uint32_t left, box, near_;                          /* a bit for each: not outside the first four planes; it has a box; outside one of the
                                                         * four by so little that the rounding could decide */
    uint32_t inside;                                    /* inside all four, by more than that */
    uint32_t first, n;                                  /* the first instance, how many (the last group of a list may have fewer) */
} look;
static const uint8_t NO_INSTANCE[INSTANCE_SIZE] = { INSTANCE };      /* fills a group: no node, nothing is visited */

FORCE_INLINE void boxes_of(walk* w, const place* at, const lanes_of* s, const uint8_t* const* p, boxes_in_world* f)
{
    static const uint8_t none[8] = { 0 };
    const uint8_t* b[LANES];
    uint32_t boxes = 0;
    for (uint32_t i = 0; i < LANES; i++) {
        const uint8_t* const q = p[i];
        const uint32_t size = be32(q + 8);
        const uint8_t* const c = LIKELY(size >= BOX_SIZE && size <= INPUT_MAX) ? in_place(w, be32(q + 4), size) : NULL;
        const int box = c && (c[0] == 1) & (BOX_SIZE + be16(c + 2) >= size) & ((c[4] & 63) < 20) & ((c[8] & 63) < 20);
        boxes |= (uint32_t)box << i;
        b[i] = box ? c + 4 : none;
    }

    /* the matrices, in the world */
    soa m[4];
    veci most = V(set1_epi32)(0);
    for (uint32_t k = 0; k < 4; k++) {
        m[k] = v_rows(p, k);
        const veci x = V_BITS(v_abs(m[k].x)), y = V_BITS(v_abs(m[k].y)), z = V_BITS(v_abs(m[k].z));
        most = V(max_epi32)(most, V(max_epi32)(V(max_epi32)(x, y), z));
    }
    /* a number past 2^20, or none for this processor (compared as whole numbers those are large ones): the box says nothing */
    boxes &= ~(uint32_t)V(movemask_ps)(V_CAST(V(cmpgt_epi32)(most, V(set1_epi32)(0x497FFFFF))));
    if (at->kind != IDENTITY)
        for (uint32_t k = 0; k < 4; k++) {
            const soa v = m[k];
#define ROW(f) v_mad(s->at[2].f, v.z, v_mad(s->at[1].f, v.y, k == 3 ? v_mad(s->at[0].f, v.x, s->at[3].f) : V(mul_ps)(s->at[0].f, v.x)))
            m[k] = (soa){ ROW(x), ROW(y), ROW(z) };
#undef ROW
        }

    /* the boxes (world_box has their form) */
    __m128i raw[LANES / 2];
    for (uint32_t i = 0; i < LANES / 2; i++)
        raw[i] = _mm_unpacklo_epi32(_mm_loadl_epi64((const __m128i*)b[2 * i]), _mm_loadl_epi64((const __m128i*)b[2 * i + 1]));
#if defined(__AVX2__)
    const veci b01 = _mm256_inserti128_si256(_mm256_castsi128_si256(raw[0]), raw[2], 1), b23 = _mm256_inserti128_si256(_mm256_castsi128_si256(raw[1]), raw[3], 1);
#else
    const veci b01 = raw[0], b23 = raw[1];
#endif
    const veci centre = V(unpacklo_epi64)(b01, b23), half = V(unpackhi_epi64)(b01, b23), byte = V(set1_epi32)(255);
#define SCALE(v) V_CAST(V(slli_epi32)(V(add_epi32)(V_AND((v), V(set1_epi32)(63)), V(set1_epi32)(127)), 23))
    const vec cs = SCALE(centre), hs = SCALE(half);
#undef SCALE
    const soa c = { V(mul_ps)(cs, V(cvtepi32_ps)(V(srai_epi32)(V(slli_epi32)(centre, 16), 24))),
                    V(mul_ps)(cs, V(cvtepi32_ps)(V(srai_epi32)(V(slli_epi32)(centre, 8), 24))),
                    V(mul_ps)(cs, V(cvtepi32_ps)(V(srai_epi32)(centre, 24))) };
    const soa h = { V(mul_ps)(hs, V(cvtepi32_ps)(V_AND(V(srli_epi32)(half, 8), byte))),
                    V(mul_ps)(hs, V(cvtepi32_ps)(V_AND(V(srli_epi32)(half, 16), byte))),
                    V(mul_ps)(hs, V(cvtepi32_ps)(V(srli_epi32)(half, 24))) };

    /* in the world: the middle, and half the size along each axis, a little larger (LIMITS above) */
#define MID(f)  V(add_ps)(v_mad(m[2].f, c.z, v_mad(m[1].f, c.y, V(mul_ps)(m[0].f, c.x))), m[3].f)
#define SIZE(f) v_mad(v_abs(m[2].f), h.z, v_mad(v_abs(m[1].f), h.y, V(mul_ps)(v_abs(m[0].f), h.x)))
    const soa o = { MID(x), MID(y), MID(z) };
    soa e = { SIZE(x), SIZE(y), SIZE(z) };
#undef MID
#undef SIZE
    const vec far_ = V(add_ps)(V(add_ps)(V(add_ps)(v_abs(o.x), v_abs(o.y)), V(add_ps)(v_abs(o.z), e.x)), V(add_ps)(e.y, e.z));
    const vec from = V(add_ps)(V(add_ps)(v_abs(m[3].x), v_abs(m[3].y)), v_abs(m[3].z));
    const vec more = V(mul_ps)(V(add_ps)(V(add_ps)(far_, from), s->from), V(set1_ps)(SLACK));
    e.x = V(add_ps)(e.x, more); e.y = V(add_ps)(e.y, more); e.z = V(add_ps)(e.z, more);

    f->boxed = boxes;
    f->more = more;
    f->o = o;
    f->e = e;
}
FORCE_INLINE void first_four(const lanes_of* s, const boxes_in_world* b, look* f)
{
    vec out = V(setzero_ps)(), near_ = V(setzero_ps)(), cut = V(setzero_ps)();
    for (uint32_t k = 0; k < 4; k++) {
        const vec mid = v_dot(s->n[k], b->o), size = v_dot(s->size[k], b->e), hair = V(mul_ps)(b->more, s->edge[k]);
        const vec d = V(sub_ps)(V(add_ps)(mid, size), s->w[k]);
        out = V(or_ps)(out, V_LESS(d, V(setzero_ps)()));
        near_ = V(or_ps)(near_, V_LESS(d, hair));
        cut = V(or_ps)(cut, V_LESS(V(sub_ps)(V(sub_ps)(mid, size), s->w[k]), hair));
    }
    f->inside = ~(uint32_t)V(movemask_ps)(cut);
    f->near_ = (uint32_t)V(movemask_ps)(near_);
    f->box = b->boxed;
    f->left = ~((uint32_t)V(movemask_ps)(out) & b->boxed) & (f->n < LANES ? (1u << f->n) - 1u : (1u << LANES) - 1u);
}

/* ---- many boxes and the planes behind the first four ----
 * All planes only lead forward. So they are taken in their order, each once, with a bit for every box that gets there: no box takes its own
 * way through them, and the processor has nothing to guess. That a box gets to a plane by two ways costs nothing either. */
enum { AT_ONCE_MAX = 128, PLANE_WORDS = PLANES_MAX / 64 + 1 };
typedef struct boxes {                                  /* the ones that are left of up to AT_ONCE_MAX, an array for each number */
    float o[3][AT_ONCE_MAX + 8], e[3][AT_ONCE_MAX + 8], more[AT_ONCE_MAX + 8];
    uint32_t n;
    uint8_t in[AT_ONCE_MAX / LANES], sure[AT_ONCE_MAX / LANES], split[AT_ONCE_MAX / LANES];      /* a bit for each box: it is in view (or by so
                                     * little out of it that the rounding could decide); it is, whatever the rounding; a plane goes through it */
} boxes;

FORCE_INLINE void plane_next(uint64_t* todo, uint8_t* reach, uint8_t* firm, uint32_t i, uint32_t boxes_, uint32_t firm_)
{
    const uint64_t bit = 1ull << (i & 63u);
    const uint32_t old = todo[i >> 6] & bit ? ~0u : 0u;
    reach[i] = (uint8_t)((reach[i] & old) | boxes_);
    firm[i] = (uint8_t)((firm[i] & old) | firm_);
    todo[i >> 6] |= bit;
}
static __attribute__((noinline)) void planes_for_many(const walk* w, boxes* b)
{
    const plane* const planes = w->room->planes;
    const uint32_t n_planes = w->n_planes;
    uint8_t reach[PLANES_MAX], firm[PLANES_MAX];       /* the boxes that get to a plane; those that do whatever the rounding. Set where todo is */
    for (uint32_t g = 0; g * LANES < b->n; g++) {
        const uint32_t first = g * LANES, left = b->n - first, all = left < LANES ? (1u << left) - 1u : (1u << LANES) - 1u;
        uint32_t in = 0, sure = 0, split = 0;
        if (UNLIKELY(w->tree >= n_planes)) { b->in[g] = (uint8_t)all; b->sure[g] = 0; b->split[g] = (uint8_t)all; continue; }
        const soa o = { V(loadu_ps)(b->o[0] + first), V(loadu_ps)(b->o[1] + first), V(loadu_ps)(b->o[2] + first) };
        const soa e = { V(loadu_ps)(b->e[0] + first), V(loadu_ps)(b->e[1] + first), V(loadu_ps)(b->e[2] + first) };
        const vec more = V(loadu_ps)(b->more + first), zero = V(setzero_ps)();
        uint64_t todo[PLANE_WORDS] = { 0 };
        plane_next(todo, reach, firm, w->tree, all, all);
        for (uint32_t word = w->tree >> 6; word < PLANE_WORDS;) {
            if (!todo[word]) { word++; continue; }
            const uint32_t i = word * 64 + (uint32_t)__builtin_ctzll(todo[word]);
            todo[word] &= todo[word] - 1;
            const uint32_t r = reach[i] & ~sure, f = firm[i] & r;
            if (!r) continue;
            WALK_COUNT(3, 1);
            const plane* const pl = &planes[i];
            const soa n = { V(set1_ps)(pl->n[0]), V(set1_ps)(pl->n[1]), V(set1_ps)(pl->n[2]) }, a = { v_abs(n.x), v_abs(n.y), v_abs(n.z) };
            const vec mid = V(sub_ps)(v_dot(n, o), V(set1_ps)(pl->w)), size = v_dot(a, e), hair = V(mul_ps)(more, V(set1_ps)(pl->edge));
            const vec nearest = V(sub_ps)(mid, size), farthest = V(add_ps)(mid, size);
#define BITS(v) ((uint32_t)V(movemask_ps)(v))
            const uint32_t front = r & ~BITS(V_LESS(farthest, zero)), behind = r & ~BITS(V_LESS(zero, nearest));
            const uint32_t front_f = f & ~BITS(V_LESS(farthest, hair)), behind_f = f & BITS(V_LESS(nearest, V(sub_ps)(zero, hair)));
            split |= front & ~BITS(V_LESS(hair, nearest));
#undef BITS
            if (front) {
                if (!pl->front) { in |= front; sure |= front_f; }
                else if (UNLIKELY(i + pl->front >= n_planes)) in |= front;      /* (out of the table: the box is asked again) */
                else plane_next(todo, reach, firm, i + pl->front, front, front_f);
            }
            if (behind && pl->behind) {
                if (UNLIKELY(i + pl->behind >= n_planes)) in |= behind;
                else plane_next(todo, reach, firm, i + pl->behind, behind, behind_f);
            }
        }
        b->in[g] = (uint8_t)in; b->sure[g] = (uint8_t)sure; b->split[g] = (uint8_t)split;
    }
}

/* The nodes that the first commands of a node in view lead to are asked for from memory. They are walked only after the whole list, but then
 * right after the command that names them: without this each one is waited for. c = its commands (there), size of them. */
FORCE_INLINE void ask_ahead(const walk* w, const uint8_t* c, uint32_t size)
{
    static const uint8_t bytes[16] = { 0, 12, 16, 12, 16, 24, 24, 8, 8, 8, 24, 72, 20, 28, 28, 0 };
    static const uint8_t to[16][2] = { [2] = { 12, 12 }, [4] = { 12, 12 }, [5] = { 12, 16 }, [6] = { 12, 16 }, [10] = { 4, 4 }, [11] = { 4, 4 }, [12] = { 4, 4 },
                                       [13] = { 4, 20 }, [14] = { 4, 20 } };
    const uint32_t end = size < 64 ? size : 64;         /* the line that has been read already, and the next one */
    for (uint32_t o = BOX_SIZE; o + 8 <= end;) {
        const uint32_t op = c[o] & 15u;
        if (!bytes[op] || o + bytes[op] > size) return;
        if (to[op][0]) {
            _mm_prefetch((const char*)w->mem + be32(c + o + to[op][0]), _MM_HINT_T0);
            _mm_prefetch((const char*)w->mem + be32(c + o + to[op][1]), _MM_HINT_T0);
        }
        o += bytes[op];
    }
}

/* ---- up to 128 instances: first all of them against the first four planes, then what is left against the others, then the visits: an answer
 * nobody can foresee costs the processor a wrong guess only once ---- */
enum { AHEAD = 32 };                                    /* so many nodes are on their way from memory while one group is looked at */
typedef struct rest {
    look     left[AT_ONCE_MAX / LANES];                 /* the groups of which something is left ... */
    uint32_t dead[AT_ONCE_MAX / LANES + 1];             /* ... dead[k]: out of view as whole groups right before left[k] */
    uint32_t n;
    boxes    many;                                      /* those of them with a box */
} rest;
FORCE_INLINE void rest_none(rest* r) { r->n = r->many.n = r->dead[0] = 0; }
FORCE_INLINE void rest_add(rest* r, const look* f, const boxes_in_world* b)
{
    if (!f->left) { r->dead[r->n] += f->n; return; }
    r->left[r->n] = *f;
    r->dead[++r->n] = 0;
    boxes* const m = &r->many;
    for (uint32_t in = f->left & f->box; in; in &= in - 1) {
        const uint32_t k = (uint32_t)__builtin_ctz(in), to = m->n++;
        m->o[0][to] = ((const float*)&b->o.x)[k]; m->o[1][to] = ((const float*)&b->o.y)[k]; m->o[2][to] = ((const float*)&b->o.z)[k];
        m->e[0][to] = ((const float*)&b->e.x)[k]; m->e[1][to] = ((const float*)&b->e.y)[k]; m->e[2][to] = ((const float*)&b->e.z)[k];
        m->more[to] = ((const float*)&b->more)[k];
    }
}
/* line: where each instance is; or chunk and slot: the number of its line in there, node: where each one leads to (only to ask for it early) */
static __attribute__((noinline)) void visit_rest(walk* w, const place* at, rest* r, const uint8_t* const* line, const uint8_t* chunk, const uint8_t* slot, const uint32_t* node_ea, uint32_t level)
{
    struct { uint32_t skip; uint8_t i, from, clear, box; } go[AT_ONCE_MAX + 1];
    uint32_t n = 0, skip = 0, next_box = 0;
    boxes* const m = &r->many;
    WALK_COUNT(2, m->n);
    if (m->n && w->at_once) planes_for_many(w, m);
    for (uint32_t g = 0; g < r->n; g++) {
        const look* const f = &r->left[g];
        uint32_t next = 0;
        skip += r->dead[g];
        for (uint32_t in = f->left; in; in &= in - 1) {
            const uint32_t i = (uint32_t)__builtin_ctz(in), box = f->box >> i & 1u;
            uint32_t from = 0, clear = 0;
            skip += i - next;
            next = i + 1;
            if (box) {                                  /* the planes behind the first four */
                const uint32_t k = next_box++, q = k / LANES, bit = k % LANES;
                int is;
                if (w->at_once) {
                    is = !(m->in[q] >> bit & 1u) ? 0 : m->sure[q] >> bit & 1u ? 1 : -1;
                    clear = is > 0 && !(m->split[q] >> bit & 1u) && (f->inside >> i & 1u);
                } else {
                    const __m128 o = _mm_setr_ps(m->o[0][k], m->o[1][k], m->o[2][k], 0.0f), e = _mm_setr_ps(m->e[0][k], m->e[1][k], m->e[2][k], 0.0f);
                    is = in_tree_tame(w, (struct box){ _mm_add_ps(o, e), _mm_sub_ps(o, e) }, m->more[k], 0.0f, NULL);
                }
                if (!is) { skip++; continue; }
                from = is > 0 && !(f->near_ >> i & 1u) ? BOX_SIZE : 0;      /* 0: its own box command decides, with the PS3's numbers */
            }
            go[n].skip = skip; go[n].i = (uint8_t)(f->first + i); go[n].from = (uint8_t)from; go[n].clear = (uint8_t)clear; go[n++].box = (uint8_t)box;
            skip = 0;
        }
        skip += f->n - next;
    }
    skip += r->dead[r->n];

    enum { SOON = 6 };
#define LINE(k) (line ? line[go[k].i] : chunk + INSTANCE_SIZE * slot[go[k].i])
#define SOON_ONE(k) do { const uint8_t* const q_ = LINE(k); _mm_prefetch((const char*)q_, _MM_HINT_T0); _mm_prefetch((const char*)q_ + INSTANCE_SIZE - 1, _MM_HINT_T0); \
                         _mm_prefetch((const char*)w->mem + node_ea[go[k].i], _MM_HINT_T0); } while (0)
    if (node_ea) for (uint32_t k = 0; k < n && k < SOON; k++) SOON_ONE(k);
    for (uint32_t k = 0; k < n; k++) {
        if (node_ea && k + SOON < n) SOON_ONE(k + SOON);
        const uint8_t* const q = LINE(k);
        if (w->at_once && go[k].box && (!node_ea || node_ea[go[k].i] == be32(q + 4))) ask_ahead(w, w->mem + be32(q + 4), be32(q + 8));
        visit_nothing(w, go[k].skip);
        node* const nd = visit_instance(w, at, q, level, go[k].clear);
        if (LIKELY(nd != NULL)) nd->from = go[k].from;
    }
#undef SOON_ONE
#undef LINE
    visit_nothing(w, skip);
}

/* The same as visit_instance on each of n (at most 128) instances. There is room for LANES more pointers behind them. */
static __attribute__((noinline)) void visit_many(walk* w, const place* at, const uint8_t** p, uint32_t n, uint32_t level)
{
    const uint32_t ahead = w->at_once ? AHEAD : LANES;
    rest r;
    lanes_of s;
    lanes_set(w, at, &s);
    rest_none(&r);
    for (uint32_t k = 0; k < LANES; k++) p[n + k] = NO_INSTANCE;
    for (uint32_t k = LANES; k < ahead && k < n; k++) _mm_prefetch((const char*)w->mem + be32(p[k] + 4), _MM_HINT_T0);
    for (uint32_t i = 0; i < n; i += LANES) {
        for (uint32_t k = i + ahead; k < i + ahead + LANES && k < n; k++) _mm_prefetch((const char*)w->mem + be32(p[k] + 4), _MM_HINT_T0);     /* the nodes of a later group */
        boxes_in_world b;
        look f;
        f.first = i;
        f.n = n - i < LANES ? n - i : LANES;
        boxes_of(w, at, &s, p + i, &b);
        first_four(&s, &b, &f);
        rest_add(&r, &f, &b);
    }
    WALK_COUNT(1, n);
    visit_rest(w, at, &r, p, NULL, NULL, NULL, level);
}

/* ---- the scene's own lists: their boxes are kept (kept_boxes.h) ---- */
static uint32_t s_kept_said, s_kept_walks, s_kept_old, s_kept_renewed, s_kept_lines, s_kept_looks, s_kept_found, s_kept_empty;
#define KEPT_COUNT(what, n) __atomic_fetch_add(&(what), (n), __ATOMIC_RELAXED)
FORCE_INLINE int is_gap(const uint8_t* line) { return (be32(line) & 0xFF00FFFFu) == INSTANCE_SIZE; }    /* a jump over this line; its second byte is what was there */

/* What the node of a line does at all: from how far (level, and the point p in the world) and in which passes. box: it begins with one */
typedef struct what { float p[3]; uint8_t level, pass; } what;
static what what_of(walk* w, const uint8_t* line, int box)
{
    enum { LONGEST = 1024 };                            /* (the look whether it still holds reads it again) */
    static const uint8_t bytes[16] = { 0, 12, 16, 12, 16, 24, 24, 8, 8, 8, 24, 72, 20, 28, 28, 0 };
    what k = { { 0.0f, 0.0f, 0.0f }, KEPT_NEVER, 0xFF };
    const uint32_t size = be32(line + 8);
    const uint8_t* const c = size >= 8 && size <= LONGEST ? in_place(w, be32(line + 4), size) : NULL;
    if (!c) return k;
    uint32_t o = box ? BOX_SIZE : 0, pass = 0;
    if (o + 12 <= size) {                               /* one distance for all of it? */
        const uint8_t* const p = c + o;
        const int all = p[0] == 3 ? o + 12u + be16(p + 8) >= size : p[0] == 4 ? o + 16u == size : p[0] == 12 && o + 20u == size;
        if (all && p[1] < LEVELS) {
            const __m128 v = p[0] == 12 ? position32(p + 8) : position16(p + 2);
            place at;
            at.m[0] = position32(line + 24); at.m[1] = position32(line + 36); at.m[2] = position32(line + 48); at.m[3] = position32(line + 60);
            at.kind = TAME;
            if (tame(v) && tame4(at.m[0], at.m[1], at.m[2], at.m[3])) {
                float f[4];
                _mm_storeu_ps(f, stand(&at, v, 0));     /* as near_enough has it, to the bit */
                memcpy(k.p, f, sizeof k.p);
                k.level = p[1];
            }
        }
    }
    while (o + 8 <= size) {                             /* nothing but items? */
        const uint32_t op = c[o];
        if (op == 7) pass |= c[o + 2] >> 5;
        else if (op != 3 && op != 8 && op != 9) return k;
        o += bytes[op];
    }
    if (o == size) k.pass = (uint8_t)pass;
    return k;
}
/* The passes of all items in this node and in the nodes it leads to, whatever the distances and switches say; 0xFF = not known (too much to
 * look through, or a command that does not belong there). */
static uint32_t passes_under(walk* w, uint32_t ea, uint32_t size, uint32_t depth, uint32_t* steps)
{
    static const uint8_t bytes[16] = { 0, 12, 16, 12, 16, 24, 24, 8, 8, 8, 24, 72, 20, 28, 28, 0 };
    static const uint8_t to[16][4] = { [2] = { 12, 2 }, [4] = { 12, 8 }, [5] = { 12, 8, 16, 20 }, [6] = { 12, 8, 16, 20 }, [10] = { 4, 2 }, [11] = { 4, 10 },
                                       [12] = { 4, 2 }, [13] = { 4, 2, 20, 24 }, [14] = { 4, 2, 20, 24 } };      /* the nodes: address, size */
    if (!size) return 0;
    const uint8_t* const c = depth ? in_place(w, ea, size) : NULL;
    if (!c) return 0xFF;
    uint32_t pass = 0;
    for (uint32_t o = 0; o < size;) {
        const uint32_t op = c[o];
        if (o + 8 > size || op > 14 || !*steps) return 0xFF;
        const uint32_t n = op ? bytes[op] : be16(c + o + 2);
        if (!n || (op && o + n > size)) return 0xFF;
        --*steps;
        if (op == 7) pass |= c[o + 2] >> 5;
        for (int i = 0; i < 4 && to[op][i]; i += 2) pass |= passes_under(w, be32(c + o + to[op][i]), be16(c + o + to[op][i + 1]), depth - 1, steps);
        if (pass > 7) return 0xFF;
        o += n;
    }
    return pass;
}
static uint32_t under_line(walk* w, const uint8_t* line, uint32_t pass)     /* pass: what_of's answer */
{
    enum { DEEP = 12, STEPS = 4096 };
    uint32_t steps = STEPS;
    return be32(line + 8) == KEPT_CHUNK ? 0 : pass != 0xFF ? pass : passes_under(w, be32(line + 4), be32(line + 8) & 0xFFFFu, DEEP, &steps);
}
/* the boxes of n lines into their places */
static void kept_fill(walk* w, const place* at, kept_boxes* k, const uint8_t** line, const uint8_t* to, uint32_t n, int all)
{
    lanes_of s;
    lanes_set(w, at, &s);
    for (uint32_t i = 0; i < LANES; i++) line[n + i] = NO_INSTANCE;
    for (uint32_t i = 0; i < n; i++) _mm_prefetch((const char*)w->mem + be32(line[i] + 4), _MM_HINT_T0);
    for (uint32_t i = 0; i < n; i += LANES) {
        boxes_in_world b;
        boxes_of(w, at, &s, line + i, &b);
        for (uint32_t j = 0; j < LANES && i + j < n; j++) {
            const uint32_t q = to[i + j], bit = 1u << (q & 31u);
            k->o[0][q] = ((const float*)&b.o.x)[j]; k->o[1][q] = ((const float*)&b.o.y)[j]; k->o[2][q] = ((const float*)&b.o.z)[j];
            k->e[0][q] = ((const float*)&b.e.x)[j]; k->e[1][q] = ((const float*)&b.e.y)[j]; k->e[2][q] = ((const float*)&b.e.z)[j];
            k->more[q] = ((const float*)&b.more)[j];
            const what is = what_of(w, line[i + j], (int)(b.boxed >> j & 1u));
            k->p[0][q] = is.p[0]; k->p[1][q] = is.p[1]; k->p[2][q] = is.p[2]; k->level[q] = is.level; k->pass[q] = is.pass;
            if (all) k->under_all |= k->under[q] = (uint8_t)under_line(w, line[i + j], is.pass);      /* (a line that got another matrix leads to the same) */
            k->node[q] = be32(line[i + j] + 4);
            k->boxed[q >> 5] = (k->boxed[q >> 5] & ~bit) | (b.boxed >> j & 1u ? bit : 0u);
        }
    }
}
/* What was written since the last time is read again. 0 = somebody else is at it. */
static __attribute__((noinline)) int kept_renew(walk* w, const place* at, kept_boxes* k, const uint8_t* chunk)
{
    const uint8_t* line[KEPT_LINES + LANES];
    uint8_t to[KEPT_LINES];
    uint32_t seq = __atomic_load_n(&k->seq, __ATOMIC_ACQUIRE), n = 0;
    if ((seq & 1u) || !__atomic_compare_exchange_n(&k->seq, &seq, seq + 1u, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return 0;
    __atomic_exchange_n(&k->stale_any, 0u, __ATOMIC_ACQ_REL);
    int all = __atomic_exchange_n(&k->anew, 0u, __ATOMIC_ACQ_REL) != 0;
    for (uint32_t i = 0; i < KEPT_LINES && !all; i++) {
        if (!k->stale[i] || !__atomic_exchange_n(&k->stale[i], 0, __ATOMIC_ACQ_REL)) continue;
        const uint8_t* const p = chunk + KEPT_LINE * i;
        if ((p[0] == INSTANCE) != (k->where[i] != KEPT_NONE)) { all = 1; break; }
        if (p[0] == INSTANCE) { line[n] = p; to[n++] = k->where[i]; }
    }
    if (all) {
        int known = 1;
        memset(k->stale, 0, sizeof k->stale);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);        /* (the marks are gone before the lines are read) */
        n = 0;
        for (uint32_t i = 0; i < KEPT_LINES; i++) {
            const uint8_t* const p = chunk + KEPT_LINE * i;
            k->where[i] = KEPT_NONE;
            if (p[0] == INSTANCE) { line[n] = p; to[n] = k->where[i] = (uint8_t)n; k->slot[n++] = (uint8_t)i; }
            else known &= is_gap(p);
        }
        k->n = known ? n : ~0u;                         /* a command that does not belong there: walked as before */
        k->under_all = known ? 0 : 0xFFu;
        k->before = 0;
        for (uint32_t i = 0; i < n; i++) {
            if (be32(line[i] + 8) != KEPT_CHUNK) continue;
            if (k->before) k->under_all = 0xFFu;        /* (there is one) */
            k->before = be32(line[i] + 4);
        }
        KEPT_COUNT(s_kept_renewed, 1);
    } else KEPT_COUNT(s_kept_lines, n);
    if (n) kept_fill(w, at, k, line, to, n, all);
    __atomic_store_n(&k->seq, seq + 2u, __ATOMIC_RELEASE);
    return 1;
}
/* Eight lines as they are now against what is kept of them. 0 = they differ. */
static __attribute__((noinline)) int kept_right(walk* w, const place* at, const kept_boxes* k, const uint8_t* chunk, uint32_t first)
{
    lanes_of s;
    lanes_set(w, at, &s);
    for (uint32_t i = first; i < first + 8u; i += LANES) {
        const uint8_t* line[LANES];
        uint32_t used = 0;
        for (uint32_t j = 0; j < LANES; j++) {
            const uint8_t* const p = chunk + KEPT_LINE * (i + j);
            const uint32_t is = p[0] == INSTANCE;
            if (is != (k->where[i + j] != KEPT_NONE)) return 0;
            line[j] = is ? p : NO_INSTANCE;
            used |= is << j;
        }
        boxes_in_world b;
        boxes_of(w, at, &s, line, &b);
        for (; used; used &= used - 1) {
            const uint32_t j = (uint32_t)__builtin_ctz(used), q = k->where[i + j];
            if (q >= KEPT_LINES || k->node[q] != be32(line[j] + 4) || (k->boxed[q >> 5] >> (q & 31u) & 1u) != (b.boxed >> j & 1u)) return 0;
            const what now = what_of(w, line[j], (int)(b.boxed >> j & 1u));
            if (now.level != k->level[q] || now.pass != k->pass[q] || under_line(w, line[j], now.pass) != k->under[q]) return 0;
            if (now.level != KEPT_NEVER && (now.p[0] != k->p[0][q] || now.p[1] != k->p[1][q] || now.p[2] != k->p[2][q])) return 0;
            if (!(b.boxed >> j & 1u)) continue;
            const float is[7] = { ((const float*)&b.o.x)[j], ((const float*)&b.o.y)[j], ((const float*)&b.o.z)[j], ((const float*)&b.e.x)[j], ((const float*)&b.e.y)[j],
                                  ((const float*)&b.e.z)[j], ((const float*)&b.more)[j] };
            const float was[7] = { k->o[0][q], k->o[1][q], k->o[2][q], k->e[0][q], k->e[1][q], k->e[2][q], k->more[q] };
            if (memcmp(is, was, sizeof is)) return 0;
        }
    }
    return 1;
}
COLD void kept_not_told(uint32_t ea, uint32_t first)
{
    KEPT_COUNT(s_kept_found, 1);
    if (KEPT_COUNT(s_kept_said, 1) < 8)
        fprintf(stderr, "[scene walk] kept boxes: the list at 0x%08X changed and nobody told (lines %u to %u); read anew\n", ea, first, first + 7u);
}
/* LANES lines from i on: a bit for each that has nothing to show in this view: too far away, or nothing for this pass. The same numbers as in
 * near_enough, in the same order: the same answer. */
FORCE_INLINE uint32_t kept_nothing(const walk* w, const kept_boxes* k, uint32_t i, const float reach[8], int near_only)
{
    const vec x = V(sub_ps)(V(load_ps)(k->p[0] + i), V(set1_ps)(((const float*)&w->camera)[0])), y = V(sub_ps)(V(load_ps)(k->p[1] + i), V(set1_ps)(((const float*)&w->camera)[1])),
              z = V(mul_ps)(V(sub_ps)(V(load_ps)(k->p[2] + i), V(set1_ps)(((const float*)&w->camera)[2])), V(set1_ps)(((const float*)&w->z_scale)[2]));
    const vec d = V(add_ps)(V(add_ps)(V(mul_ps)(x, x), V(mul_ps)(y, y)), V(mul_ps)(z, z));
#if defined(__AVX2__)
    const vec far_ = _mm256_permutevar8x32_ps(_mm256_loadu_ps(reach), _mm256_cvtepu8_epi32(_mm_loadl_epi64((const __m128i*)(k->level + i))));
    const __m128i pass = _mm_and_si128(_mm_loadl_epi64((const __m128i*)(k->pass + i)), _mm_set1_epi8((char)w->draw_mask));
#else
    const vec far_ = _mm_setr_ps(reach[k->level[i] & 7], reach[k->level[i + 1] & 7], reach[k->level[i + 2] & 7], reach[k->level[i + 3] & 7]);
    int32_t four;
    memcpy(&four, k->pass + i, 4);
    const __m128i pass = _mm_and_si128(_mm_cvtsi32_si128(four), _mm_set1_epi8((char)w->draw_mask));
#endif
    const uint32_t near_ = (uint32_t)V(movemask_ps)(V_LESS(d, far_)), none = (uint32_t)_mm_movemask_epi8(_mm_cmpeq_epi8(pass, _mm_setzero_si128()));
    return (near_only ? ~near_ : 0u) | none;
}
/* Made anew if somebody wrote, and now and then: is it still so? Returns seq, 1 = walk it as before. */
static __attribute__((noinline)) uint32_t kept_ready(walk* w, const place* at, kept_boxes* k, uint32_t ea, const uint8_t* chunk)
{
    enum { LOOK_EVERY = 8 };                            /* the whole list once in 128 uses (every 4th: 7 % more time, every 16th: 5 % less) */
    if (UNLIKELY(__atomic_load_n(&k->anew, __ATOMIC_ACQUIRE) | __atomic_load_n(&k->stale_any, __ATOMIC_ACQUIRE)) && !kept_renew(w, at, k, chunk)) return 1;
    uint32_t seq = __atomic_load_n(&k->seq, __ATOMIC_ACQUIRE);
    if (UNLIKELY(seq & 1u) || UNLIKELY(k->n > KEPT_LINES)) return 1;
    const uint32_t uses = __atomic_fetch_add(&k->uses, 1u, __ATOMIC_RELAXED);
    if (uses % LOOK_EVERY == 0) {                       /* is it still so? */
        const uint32_t first = uses / LOOK_EVERY * 8u % KEPT_LINES;
        KEPT_COUNT(s_kept_looks, 1);
        if (UNLIKELY(!kept_right(w, at, k, chunk, first))) {
            __atomic_thread_fence(__ATOMIC_ACQUIRE);
            if (__atomic_load_n(&k->seq, __ATOMIC_ACQUIRE) != seq) return 1;        /* renewed meanwhile */
            /* (a line that is being written this moment is told of a little later) */
            uint32_t told = 0;
            for (int wait = 0; wait < 300 && !told; wait++) {
                told = __atomic_load_n(&k->anew, __ATOMIC_ACQUIRE) | __atomic_load_n(&k->stale_any, __ATOMIC_ACQUIRE);
                if (!told) _mm_pause();
            }
            if (!told) kept_not_told(ea, first);
            __atomic_store_n(&k->anew, 1u, __ATOMIC_RELEASE);
            if (!kept_renew(w, at, k, chunk)) return 1;
            seq = __atomic_load_n(&k->seq, __ATOMIC_ACQUIRE);
            if ((seq & 1u) || k->n > KEPT_LINES) return 1;
        }
    }
    return seq;
}
/* Is there nothing in the whole tree for this pass? Then the walk need not begin: one in four lists nothing, some of them after 5,000 commands.
 * Only for all of it: a part left out would change the order of the rest (a node is taken from the stack ahead of its turn). */
static int kept_empty(walk* w, const place* at)
{
    enum { CHUNKS = 64 };
    for (int look = 0; look < 2; look++) {              /* first the answer alone, then whether it still holds */
        uint32_t ea = w->first;
        for (int i = 0; ea; i++) {
            kept_boxes* const k = i < CHUNKS ? kept_find(ea) : NULL;
            const uint8_t* const chunk = k ? in_place(w, ea, KEPT_CHUNK) : NULL;
            if (!chunk) return 0;
            const uint32_t seq = look || __atomic_load_n(&k->anew, __ATOMIC_ACQUIRE) ? kept_ready(w, at, k, ea, chunk) : __atomic_load_n(&k->seq, __ATOMIC_ACQUIRE);
            const uint32_t under = k->under_all, before = k->before;
            __atomic_thread_fence(__ATOMIC_ACQUIRE);
            if ((seq & 1u) || __atomic_load_n(&k->seq, __ATOMIC_RELAXED) != seq || (under & (w->draw_mask | 0x80u))) return 0;
            ea = before;
        }
    }
    KEPT_COUNT(s_kept_empty, 1);
    return 1;
}
/* All of a chunk. 0 = nothing done: it is walked as before. */
static __attribute__((noinline)) int visit_kept(walk* w, const place* at, kept_boxes* k, uint32_t ea, const uint8_t* chunk, uint32_t level)
{
    const uint32_t seq = kept_ready(w, at, k, ea, chunk);
    if (UNLIKELY(seq & 1u)) return 0;
    uint8_t slot[KEPT_LINES];
    rest r;
    lanes_of s;
    lanes_set(w, at, &s);
    rest_none(&r);
    memcpy(slot, k->slot, sizeof slot);
    const uint32_t n = k->n < KEPT_LINES ? k->n : KEPT_LINES;
    const int distances = level == LEVELS && w->distance_tame;      /* (nothing decided yet: every level's distance is asked) */
    float reach[8] = { [KEPT_NEVER] = INFINITY };
    memcpy(reach, w->reach, sizeof w->reach);
    for (uint32_t i = 0; i < n; i += LANES) {
        const boxes_in_world b = { { V(load_ps)(k->o[0] + i), V(load_ps)(k->o[1] + i), V(load_ps)(k->o[2] + i) },
                                   { V(load_ps)(k->e[0] + i), V(load_ps)(k->e[1] + i), V(load_ps)(k->e[2] + i) }, V(load_ps)(k->more + i),
                                   k->boxed[i >> 5] >> (i & 31u) & ((1u << LANES) - 1u) };
        look f;
        f.first = i;
        f.n = n - i < LANES ? n - i : LANES;
        first_four(&s, &b, &f);
        if (f.left) f.left &= ~kept_nothing(w, k, i, reach, distances);
        rest_add(&r, &f, &b);
    }
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (UNLIKELY(__atomic_load_n(&k->seq, __ATOMIC_RELAXED) != seq)) return 0;       /* somebody renewed it meanwhile */
    WALK_COUNT(1, n);
    KEPT_COUNT(s_kept_walks, 1);
    visit_rest(w, at, &r, NULL, chunk, slot, k->node, level);
    return 1;
}
FORCE_INLINE int kept_node(walk* w, const place* at, uint32_t ea, uint32_t size, const uint8_t* p, uint32_t level, int clear)
{
    if (LIKELY(size != KEPT_CHUNK) || !w->kept || !w->mem || !w->at_once || !w->planes_tame || at->kind != IDENTITY || clear) return 0;
    kept_boxes* const k = kept_find(ea);
    if (k && visit_kept(w, at, k, ea, p, level)) return 1;
    KEPT_COUNT(s_kept_old, 1);
    return 0;
}

/* Instances from p on, also with gaps between them: in the lists of what can move two of three lines may be gaps. Returns where to go on. */
FORCE_INLINE const uint8_t* visit_instances(walk* w, const place* at, const uint8_t* p, const uint8_t* end, uint32_t level, int clear)
{
    enum { FEW = 3 };                                   /* so many are worth a group */
    if (w->mem && w->planes_tame && at->kind != WILD && !clear) {
        const uint8_t* line[AT_ONCE_MAX + LANES];
        const uint8_t* q = p;
        uint32_t n = 0;
        for (; n < AT_ONCE_MAX && (size_t)(end - q) >= INSTANCE_SIZE; q += INSTANCE_SIZE) {
            if (q[0] == INSTANCE) {
                if (n < LANES) _mm_prefetch((const char*)w->mem + be32(q + 4), _MM_HINT_T0);
                line[n++] = q;
            } else if (!w->gaps || !is_gap(q)) break;
        }
        if (!w->gaps) { n &= ~(LANES - 1u); q = p + INSTANCE_SIZE * n; }
        if (n >= FEW) { visit_many(w, at, line, n, level); return q; }
    }
    visit_instance(w, at, p, level, clear);
    return p + INSTANCE_SIZE;
}

FORCE_INLINE int switched_on(const walk* w, uint32_t k) { return (int)(w->switches[(k >> 5) & 3u] >> (k & 31u)) & 1; }

/* ---- one node's commands ---- */
static __attribute__((noinline)) void run_node(walk* w, const place* at, uint32_t level, const uint8_t* p, const uint8_t* end, int clear)
{
    WALK_COUNT(0, 1);
    const uint8_t* clear_to = clear ? end : p;          /* up to here everything lies in a box that is in view as a whole */
    while (p < end) {
        const uint32_t lvl = p[1];
        switch (p[0]) {
        case 0: {
            const uint32_t skip = be16(p + 2);
            if (UNLIKELY(!skip)) { odd("a jump to itself", 0); return; }
            p += skip;
            break;
        }
        case 1:
            if (p >= clear_to) {
                const int in = in_view(w, at, p + 4);
                if (!in) p += be16(p + 2);
                else if (in == 2) clear_to = p + 12 + be16(p + 2);
            }
            p += 12;
            break;
        case 2:
            if (be16(p + 2)) {
                const int in = p < clear_to ? 2 : in_view(w, at, p + 4);
                if (in) visit(w, at, be32(p + 12), be16(p + 2), level, in == 2);
            }
            p += 16;
            break;
        case 3:
            p += level <= lvl || near_enough(w, at, position16(p + 2), lvl, 1) ? 12u : 12u + be16(p + 8);
            break;
        case 4:
            if (level <= lvl) visit(w, at, be32(p + 12), be16(p + 8), level, p < clear_to);
            else if (near_enough(w, at, position16(p + 2), lvl, 1)) visit(w, at, be32(p + 12), be16(p + 8), lvl, p < clear_to);
            p += 16;
            break;
        case 6:
            if (!switched_on(w, p[22])) { visit(w, at, be32(p + 16), be16(p + 20), level, p < clear_to); p += 24; break; }
            /* fall through */
        case 5:
            if (level <= lvl) visit(w, at, be32(p + 12), be16(p + 8), level, p < clear_to);
            else if (near_enough(w, at, position16(p + 2), lvl, 1)) visit(w, at, be32(p + 12), be16(p + 8), lvl, p < clear_to);
            else visit(w, at, be32(p + 16), be16(p + 20), level, p < clear_to);
            p += 24;
            break;
        case 7:
            if ((uint32_t)(p[2] >> 5) & w->draw_mask) draw(w, at, p);
            p += 8;
            break;
        case 8:
        case 9:
            p += 8;
            break;
        case 10:
            if (!(w->facing_test && faces_away(w, at, p))) visit(w, at, be32(p + 4), be16(p + 2), level, p < clear_to);
            p += 24;
            break;
        case 11:
            p = visit_instances(w, at, p, end, level, p < clear_to);
            break;
        case 12: {
            const __m128 v = position32(p + 8);
            if (level <= lvl) visit(w, at, be32(p + 4), be16(p + 2), level, p < clear_to);
            else if (near_enough(w, at, v, lvl, tame(v))) visit(w, at, be32(p + 4), be16(p + 2), lvl, p < clear_to);
            p += 20;
            break;
        }
        case 14:
            if (!switched_on(w, p[26])) { visit(w, at, be32(p + 20), be16(p + 24), level, p < clear_to); p += 28; break; }
            /* fall through */
        case 13: {
            const __m128 v = position32(p + 8);
            if (level <= lvl) visit(w, at, be32(p + 4), be16(p + 2), level, p < clear_to);
            else if (near_enough(w, at, v, lvl, tame(v))) visit(w, at, be32(p + 4), be16(p + 2), lvl, p < clear_to);
            else visit(w, at, be32(p + 20), be16(p + 24), level, p < clear_to);
            p += 28;
            break;
        }
        default:
            odd("an unknown command", be32(p));
            return;
        }
    }
}

/* ---- the walk ---- */

/* The top of the stack into a slot. running = the place of the node whose commands run next, before this one's: it stays */
FORCE_INLINE void pop(walk* w, slot* s, uint32_t running)
{
    node* const top = &w->room->stack[w->sp - 1];
    s->n = *top;
    if (!top->live) {
        if (!--top->dead) w->sp--;
        return;
    }
    if (top->dead) top->live = 0; else w->sp--;         /* those under it come next */
    w->top = top->mark > running + 1u ? top->mark : running + 1u;
    s->wait = 0;
    s->p = in_place(w, top->ea, top->size);
    if (LIKELY(s->p != NULL)) {
        for (uint32_t o = 128; o < top->size && o < 1024; o += 64) _mm_prefetch((const char*)s->p + o, _MM_HINT_T0);
        return;
    }
    w->fetch(w, s, top->ea, (top->size + 15u) & 0x1FFF0u);
}

/* The planes as they are in memory. */
static void read_planes(walk* w, const uint8_t* from)
{
    plane* const to = w->room->planes;
    const __m128 lim = _mm_setr_ps(0x1p20f, 0x1p20f, 0x1p20f, 0x1p60f);
    int ok = 1;
    for (uint32_t i = 0; i < w->n_planes; i++) {
        const uint8_t* const p = from + PLANE_SIZE * i;
        const __m128 n = _mm_castsi128_ps(_mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)p), SWAP32));
        _mm_store_ps(to[i].n, n);
        to[i].behind = be32(p + 16);
        to[i].front  = be32(p + 20);
        const __m128 size = magnitude(n);
        to[i].edge = EDGE * (_mm_cvtss_f32(size) + _mm_cvtss_f32(SPLAT(size, 1)) + _mm_cvtss_f32(SPLAT(size, 2)));
        /* forward steps only: the walk through the planes always ends */
        ok &= _mm_movemask_ps(_mm_cmplt_ps(magnitude(n), lim)) == 15 && to[i].behind < PLANES_MAX && to[i].front < PLANES_MAX;
        if (UNLIKELY(to[i].behind > PLANES_MAX)) to[i].behind = PLANES_MAX;     /* (out of the table, not back to a plane before) */
        if (UNLIKELY(to[i].front > PLANES_MAX)) to[i].front = PLANES_MAX;
    }
    __m128 r[4] = { _mm_setzero_ps(), _mm_setzero_ps(), _mm_setzero_ps(), _mm_setzero_ps() };
    uint32_t i = 0;
    for (int k = 0; k < 4 && ok; k++) {
        if (i >= w->n_planes) { ok = 0; break; }
        r[k] = _mm_load_ps(to[i].n);
        i += to[i].front;
    }
    _MM_TRANSPOSE4_PS(r[0], r[1], r[2], r[3]);
    w->nx = r[0]; w->ny = r[1]; w->nz = r[2]; w->nw = r[3];
    w->nedge = _mm_mul_ps(_mm_add_ps(_mm_add_ps(magnitude(r[0]), magnitude(r[1])), magnitude(r[2])), _mm_set1_ps(EDGE));
    w->tree = i;
    w->planes_tame = ok;
}

/* This thread's room; NULL = no memory. */
static walk_room* walk_room_get(void)
{
    static SPU_THREAD_LOCAL walk_room* t_room;
    if (UNLIKELY(!t_room)) t_room = (walk_room*)_mm_malloc(sizeof *t_room, 64);
    return t_room;
}

/* The numbers a walk goes by, from the parameters and the planes. room, user, mem and the functions are the caller's. 0 = not a walk's
 * parameters. */
enum { CITY_NONE, CITY_LEFT_OUT, CITY_LISTED };          /* walk_begin's with_city */
static int walk_begin(walk* w, const uint8_t* par, const uint8_t* planes, int with_city)
{
    w->n_planes = be32(par + P_PLANES);
    if (w->n_planes > PLANES_MAX) return 0;
    read_planes(w, planes);

    const uint32_t z = be32(par + P_Z_SCALE);
    w->camera = _mm_castsi128_ps(_mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(par + P_CAMERA)), SWAP32));
    w->z_scale = _mm_castsi128_ps(_mm_setr_epi32(0x3F800000, 0x3F800000, (int)z, 0x3F800000));
    w->distance_tame = tame(w->camera) && (z & 0x7FFFFFFFu) < 0x44800000u;      /* z scale below 1024 */
    for (int i = 0; i < LEVELS; i++) {
        const u128 d = spu_make_preferred_u32(be32(par + P_DISTANCE + 4 * i));
        const uint32_t sq = spu_fm_lean(d, d)._u32[0];
        const uint32_t lim = sq < 0x7F7FFFFFu ? sq : 0x7F7FFFFFu;               /* beyond anything tame either way */
        w->reach_bits[i] = sq;
        memcpy(&w->reach[i], &lim, 4);
    }
    for (int i = 0; i < 4; i++) w->switches[i] = be32(par + P_SWITCHES + 12 - 4 * i);

    const uint32_t flags = be32(par + P_FLAGS);
    w->draw_mask = flags & 7u;
    w->facing_test = flags & FACING_TEST;
    w->stride = be16(par + P_STRIDE);
    w->sp = w->top = 0;
    w->page = ~0ull;
    w->count = 0;
    w->head_counter = be32(par + P_HEAD_COUNTER);
    w->head_limit   = be32(par + P_HEAD_LIMIT);
    w->item_counter = be32(par + P_ITEM_COUNTER);
    w->item_limit   = be32(par + P_ITEM_LIMIT);
    memset(w->per_key, 0, sizeof w->per_key);
    w->city = with_city ? pc_city_host_table() : NULL;
    if (LIKELY(!w->city || !w->city->level || !w->draw_mask)) w->city = NULL;
    else {
        w->city_pass = !(w->draw_mask & 1u);
        w->city_out = w->city->leaves_out(be32(par + P_HEADER), be32(par + P_HEADER + 4));
        memset(w->city_n, 0, sizeof w->city_n);
        w->city_listed = with_city == CITY_LISTED;
        w->city_from = 0;
        if (w->city->size < offsetof(pc_city_host, look_many) + sizeof w->city->look_many) w->city_many = 0;      /* (an engine from before it) */
    }
    return 1;
}

/* The walk from its first list on. s = two slots; every item goes out through write. */
static void walk_all(walk* w, slot s[2], const uint8_t* list, uint32_t list_size)
{
    place* const start = &w->room->places[0];
    start->transform = start->extra = 0;
    start->kind = IDENTITY;
    w->top = 1;
    if (w->first && list_size == KEPT_CHUNK && w->planes_tame && kept_empty(w, start)) {
        if (UNLIKELY(w->city != NULL)) w->city->walked(w->city_pass, w->city_n);
        return;
    }
    if (!w->first || !kept_node(w, start, w->first, list_size, list, LEVELS, 0)) run_node(w, start, LEVELS, list, list + list_size, 0);

    uint32_t visits = 0;
    for (int now = 1, ready = 0;; now ^= 1) {
        slot *const a = &s[now], *const b = &s[now ^ 1];
        if (UNLIKELY(++visits > VISITS_MAX)) { odd("a walk without an end", list_size); break; }
        if (!ready) {
            if (!w->sp) break;
            pop(w, a, 0);
        }
        ready = w->sp != 0;
        if (ready) pop(w, b, a->n.live ? a->n.at : 0u);     /* before this one adds its own */
        if (!a->n.live) {                                   /* nothing in it, nor in those that follow it */
            if (ready && !b->n.live && w->sp && !w->room->stack[w->sp - 1].live) w->sp--;
            continue;
        }
        if (a->wait) w->arrive(w, a);
        if (UNLIKELY(a->p == NULL)) continue;
        const place* const at = &w->room->places[a->n.at];
        if (kept_node(w, at, a->n.ea, a->n.size, a->p, a->n.level, a->n.clear)) continue;
        /* (a kept box could be one of before: is there still one to step over?) */
        const uint32_t from = a->n.from && a->p[0] == 1 && BOX_SIZE + be16(a->p + 2) >= a->n.size ? a->n.from : 0u;
        run_node(w, at, a->n.level, a->p + from, a->p + a->n.size, a->n.clear);
    }
    if (UNLIKELY(w->city != NULL) && w->city_many) ask_city_many(w);
    if (w->count) w->write(w);
    if (UNLIKELY(w->city != NULL)) w->city->walked(w->city_pass, w->city_n);
}

#endif
