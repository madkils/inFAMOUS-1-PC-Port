/* anim_job.h -- what the parts of the animation job on the game's memory (anim_job.c) share: the job, its addresses, its poses.
 *
 * Addresses. The commands name places by 32-bit numbers: one of four bases and an offset. Here three ranges of numbers stand for
 * the three kinds of memory a job has:
 *   BATCH_AT     a batch: commands, lists and animation data, gathered from many places of the game's memory. Nothing is copied: a
 *                table says where each piece of the range lies. Big-endian, never written.
 *   WORK_AT      the job's work memory: poses, matrices, loose floats, addresses. In the PC's byte order.
 *   RESULTS_AT   what goes back to the game, big-endian. It is written there when the whole job is done.
 *
 * A pose = 48 bytes a joint (scale, rotation, position), one unused joint, and 16 bytes with a bit for each joint the pose has. */
#ifndef NATIVES_SPU_ANIM_JOB_H
#define NATIVES_SPU_ANIM_JOB_H

#include "njob.h"
#include "anim_math.h"
#include "anim_module.h"

enum {
    WORK_AT = 0x00100000,
    WORK_ROOM = 0x10000,            /* 64 KB, what the original asks the job manager for when it begins: the descriptor says nothing of it */
    WORK_FRONT = 64,                /* in front of the first joint of a pose at the start of the work memory: the character itself */
    RESULTS_AT = 0x00200000, RESULTS_ROOM = 0x40000,
    BATCH_AT = 0x10000000, BATCH_SPAN = 0x100000,
    MAX_BATCHES = 64, MAX_PIECES = 4096, MAX_RESULTS = 1024, MAX_PATCHES = 256, MAX_COPIES = 16, MAX_ENTRIES = 2048,
    SPARE_ROOM = 0x20000, MAX_LATE = 8,
    MAX_PLANS = 48, PLAN_GROUPS = 128, PLAN_ENTRIES = 2048, KEPT_PLANS = 16,
    JOINT = 48
};

typedef struct { uint32_t at, size, ea; const uint8_t* p; } piece;          /* at = its offset in the batch */
typedef struct { uint32_t first, count, size; } batch;
typedef struct { uint32_t at, size, ea, filled; } result;                   /* goes to ea; filled: it holds the game's bytes, or its own */
/* which joints a pose has: four words, joint 0 = the uppermost bit of the first */
typedef struct { uint64_t m[2]; } joints;

struct clip;
/* An animation's pose that is not worked out yet: what is in work memory there is old. wanted = the joints the pose's mask has;
 * unit = its rotations are to have length 1 exactly, as behind a blend (an animation's own are off by up to 1e-4). */
typedef struct { uint32_t pose; struct clip* c; const uint8_t *a, *b; __m128 rest; joints wanted; int unit; } late_clip;

/* Commands to leave out, and chains of which some joints are enough: these in a list of their own, in groups of four as the game's are.
 * Kept by the lists they were found in; `command` = the how manieth one of the look. */
typedef struct { uint32_t ip, groups; const uint8_t* list; } plan;          /* list = NULL: left out */
typedef struct {
    uint64_t key[2];
    uint32_t count;
    struct { uint8_t command, groups; int16_t first; } plan[MAX_PLANS];     /* first = its first entry, -1: left out */
    uint32_t entry[PLAN_ENTRIES];
} kept_plan;

typedef struct job {
    anim_mem  mem;                  /* first: a module's look into the job's memory */
    wws_njob* nj;
    struct job* next_thread;        /* the job memory of another thread, and since when this one is at work (anim_clip.h) */
    uint64_t  in_since;
    const uint8_t* raw;             /* the command's arguments, big-endian halfwords */
    uint32_t  h[8];                 /* the same as numbers */
    uint32_t  base[4];
    uint8_t*  work;                 /* address WORK_AT */
    uint32_t  work_size;
    const char* why;                /* what the job was given back for */
    uint32_t  what;

    uint32_t  batches, now;         /* read, at work */
    uint32_t  pieces_used, piece_hint;
    uint32_t  results_used, results;
    uint32_t  spare_used;
    uint32_t  patches, copies, lates;
    int       in_module;
    const uint8_t* code;            /* the commands at work: the piece they lie in */
    uint32_t  code_at, code_room, op;
    uint32_t  head[4];              /* {commands, next batch's head, prologue, size of its list} of the batch that comes next */
    uint32_t  steps, depth;
    late_clip late[MAX_LATE];
    /* what a look ahead found (anim_ahead.h), the next one last */
    int       ahead;                /* 0: not looked yet, 1: looked, or not to be done */
    int       shorter;              /* something is left out */
    uint32_t  back_ip, back_base0, back_base3;                              /* where the main list goes on after the one it has called */
    uint32_t  plans;
    plan      plan[MAX_PLANS];
    struct { uint32_t at, value; } patch[MAX_PATCHES];                      /* words the job puts into the next batch's list */
    struct { uint32_t at, size, module; } copy[MAX_COPIES];                 /* modules that were to be copied into work memory */
    batch     batch_of[MAX_BATCHES];
    piece     pieces[MAX_PIECES];
    result    result_of[MAX_RESULTS];
    __m128    entry[MAX_ENTRIES][2];                                        /* a clip's moving entries, in both frames */
    __m128i   work_room[(WORK_FRONT + WORK_ROOM + 64) / 16];
    __m128i   results_room[(RESULTS_ROOM + 64) / 16];
    __m128i   spare[SPARE_ROOM / 16];                                       /* data that lies in several pieces, put together */
    uint32_t  kept_next;
    kept_plan kept[KEPT_PLANS];     /* from job to job */
} job;

ANIM_COLD int gives_up(job* j, const char* why, uint32_t what)
{
    j->why = why;
    j->what = what;
    return 0;
}

ANIM_INLINE int in_work(const job* j, uint32_t at, uint32_t size)
{
    const uint32_t into = at - j->mem.work_at;
    return into < j->mem.work_size && size <= j->mem.work_size - into;
}
/* a place in work memory. The caller has asked in_work */
ANIM_INLINE uint8_t* work_ptr(const job* j, uint32_t at) { return j->mem.work + (at - j->mem.work_at); }
ANIM_INLINE uint32_t work_u32(const job* j, uint32_t at) { uint32_t v; memcpy(&v, work_ptr(j, at), 4); return v; }
ANIM_INLINE __m128 pad_shuffle(__m128i v, __m128i order) { return _mm_castsi128_ps(_mm_shuffle_epi8(v, order)); }

static void touch(job* j, uint32_t at, uint32_t size);      /* [at, at + size) of work memory is going to be read or written (anim_pose.h) */
/* bytes that may lie in any of the three; `order` turns their words into the PC's (or the other way round) */
typedef struct { const uint8_t* p; __m128i order; } bytes_in;
typedef struct { uint8_t* p; __m128i order; } bytes_out;
#define WORDS_AS_THEY_ARE _mm_setr_epi8(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15)
ANIM_INLINE int bytes_at(job* j, uint32_t at, uint32_t size, bytes_in* b)
{
    if (in_work(j, at, size)) { touch(j, at, size); b->p = work_ptr(j, at); b->order = WORDS_AS_THEY_ARE; return 1; }
    uint32_t room;
    b->p = j->mem.find(&j->mem, at, size, 0, &room);
    b->order = V4_SWAP;
    return b->p != 0;
}
ANIM_INLINE int bytes_to(job* j, uint32_t at, uint32_t size, bytes_out* b)
{
    if (in_work(j, at, size)) { touch(j, at, size); b->p = work_ptr(j, at); b->order = WORDS_AS_THEY_ARE; return 1; }
    uint32_t room;
    b->p = j->mem.find(&j->mem, at, size, 1, &room);
    b->order = V4_SWAP;
    return b->p != 0;
}
ANIM_INLINE __m128 quad_in(const bytes_in* b, uint32_t at) { return pad_shuffle(v4_raw(b->p + at), b->order); }
ANIM_INLINE void quad_out(const bytes_out* b, uint32_t at, __m128 v)
{
    _mm_storeu_si128((__m128i*)(void*)(b->p + at), _mm_shuffle_epi8(_mm_castps_si128(v), b->order));
}
ANIM_INLINE uint32_t word_in(const bytes_in* b, uint32_t at)                /* at: a multiple of 4 */
{
    uint32_t v;
    memcpy(&v, b->p + at, 4);
    return _mm_extract_epi8(b->order, 0) ? __builtin_bswap32(v) : v;
}
/* where in the game's memory a byte of a batch lies. mem.find has just looked it up */
ANIM_INLINE uint32_t ea_of_last(const job* j, uint32_t at)
{
    const piece* const in = &j->pieces[j->piece_hint];
    return in->ea + ((at - BATCH_AT) % BATCH_SPAN - in->at);
}
/* a list of a batch: big-endian. NULL = not there */
ANIM_INLINE const uint8_t* list_at(job* j, uint32_t at, uint32_t size)
{
    uint32_t room;
    return j->mem.find(&j->mem, at, size, 0, &room);
}

/* argument i as an address. Bits 0 and 1 of one have to be 0: aligned() of all of them together */
ANIM_INLINE uint32_t address(const job* j, uint32_t i) { return j->base[(j->h[i] >> 2) & 3] + (j->h[i] & 0xFFF0u); }
ANIM_INLINE uint32_t word_arg(const job* j, uint32_t i) { return j->h[i] << 16 | j->h[i + 1]; }
ANIM_INLINE int aligned(uint32_t args) { return (args & 3u) == 0; }
#define ODD_ARGUMENT(j) gives_up((j), "an argument of another kind", 0)
#define NOT_THERE(j, at) gives_up((j), "data that is not there", (at))

/* ---- masks ---------------------------------------------------------------------------------------------------------- */
ANIM_INLINE joints joints_load(const uint8_t* p)
{
    uint64_t a, b;
    memcpy(&a, p, 8);
    memcpy(&b, p + 8, 8);
    return (joints){ { a << 32 | a >> 32, b << 32 | b >> 32 } };
}
ANIM_INLINE void joints_store(uint8_t* p, joints v)
{
    for (int i = 0; i < 2; i++) { const uint64_t a = v.m[i] << 32 | v.m[i] >> 32; memcpy(p + 8 * i, &a, 8); }
}
ANIM_INLINE joints joints_first(uint32_t n)
{
    return (joints){ { n >= 64 ? ~0ull : ~(~0ull >> n), n >= 128 ? ~0ull : n > 64 ? ~(~0ull >> (n - 64)) : 0 } };
}
#define JOINTS2(name, expr) \
    ANIM_INLINE joints name(joints a, joints b) { joints r; for (int i = 0; i < 2; i++) { const uint64_t x = a.m[i], y = b.m[i]; r.m[i] = (expr); } return r; }
JOINTS2(joints_and, x & y)
JOINTS2(joints_or, x | y)
JOINTS2(joints_without, x & ~y)
ANIM_INLINE int joints_none(joints a) { return (a.m[0] | a.m[1]) == 0; }
ANIM_INLINE int joints_within(joints a, joints b) { return joints_none(joints_without(a, b)); }
ANIM_INLINE joints joints_bit(uint32_t i) { joints r = { { 0, 0 } }; r.m[(i >> 6) & 1] = 0x8000000000000000ull >> (i & 63); return r; }
ANIM_INLINE int joints_has(joints a, uint32_t i) { return (int)(a.m[(i >> 6) & 1] >> (63 - (i & 63))) & 1; }
/* the numbers of the joints, in order; how many */
ANIM_INLINE uint32_t joints_list(joints a, uint8_t out[128])
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < 2; i++)
        for (uint64_t m = a.m[i]; m; ) {
            const uint32_t bit = (uint32_t)__builtin_clzll(m);
            m &= ~(0x8000000000000000ull >> bit);
            out[n++] = (uint8_t)(64 * i + bit);
        }
    return n;
}
ANIM_INLINE uint32_t mask_of_pose(uint32_t count) { return JOINT * (count + 1); }
ANIM_INLINE uint32_t mask_of_floats(uint32_t count) { return (4 * count + 60) & ~15u; }

#endif
