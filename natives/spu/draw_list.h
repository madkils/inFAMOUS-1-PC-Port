/* draw_list.h -- a material bucket's list of visible objects -> GPU commands: what is worked out and written, for both ways in.
 *
 * What the job does. The game sorts its visible objects into buckets, one per material layout. A job gets one bucket
 * (list and command-memory addresses, view matrices, the vertex layout and the registers of the bucket's vertex program) and:
 *
 *   1. reads the bucket's directory (256 bytes an entry, up to 100 on the PS3), keeps the entries of its own pass and bucket and
 *      takes from each the item range of its level of detail (or its share of it, when several jobs split a range).
 *      Entries with byte 8 set go to the end of the order.
 *   2. walks the items, 12 bytes each: the addresses of {material, object, instance}.
 *   3. for a new material: its texture units and vertex program constants (only those that differ from the material
 *      before), and its animations: scrolling, waving, rotating, frame by frame texture coordinates, swapped textures,
 *      lights and colours of the instance.
 *   4. for every object: its matrix (object 3x4 x local 4x4, relative to the camera), and when it is not the one
 *      before, the matrices and lights the vertex program wants, in the object's own space; then the vertex streams
 *      and one indexed draw of 256-index batches. Objects that something later wants to know about (byte 0 of the
 *      object, bits 3 and 4) also get a 112-byte record in main memory.
 *   5. writes the commands in blocks of 4 KB. A block's place in main memory comes from an atomic counter. A block that
 *      does not follow the one before it is linked with a JUMP, the last one ends with RETURN.
 *   6. leaves the first block's address, the size of the last one and five counts (draws, fragment programs and their
 *      bytes, triangles, barriers) in a 32-byte header, which goes back to the main processor.
 *
 * Step 4 comes in three kinds, for the whole job (bytes 0x304 and 0x305 of the IN buffer):
 *   - plain (0x304 set): the matrix, the lights if wanted, the draw;
 *   - full (neither): all of the above;
 *   - lamps (0x305 set; the SPU code's 0xC2F8): every object is the volume of one lamp, drawn over the finished
 *     depth and normals (docs/LIGHTS.md). Per lamp: its colour, less with the distance and none beyond it; the matrix; then
 *     what the class asks for (a register or a fragment program constant at 0x4C4 to 0x530; -1: not wanted): the place and
 *     reach with the depths it can touch (depth bounds test), the axes of a cone, the way from the picture into the cone's
 *     shadow map, the way into a box and back, the cone of a visible beam turned to the viewer with its colour behind fog;
 *     the culling and depth test for a viewer outside or inside of the volume; the stencil's use. If one of the values is
 *     a fragment program constant, a copy of the whole program goes to a place of its own (an atomic counter again) and
 *     the GPU is pointed to it. No object records.
 *     Only this kind calls 0x4D88 and 0x59B0 (constants into the program: four, one), 0x5210 and 0x5AD8 (one and three
 *     registers), 0x10BD8 (a turn about an axis), 0x10D60 (a scale), 0x11050, 0x11288 and 0x110D0 (half floats),
 *     0x11340 (the inverse of a 4x4), 0xBDB0 (a cone's projection), 0x114B0, 0x117E0 and 0x11948 (fog). Shared with the
 *     other kinds are 0x4A20 (three constants into the program: material constants of type 11), 0x5258 (product of two
 *     4x4), 0x5DE8 (streams and draw), 0x10A18 (next block), 0x10D90 and 0x10FC8 (world box, boxes touch: the barriers
 *     too), 0x11AA8 (PUT) and 0x12088 (atomic add).
 *
 * TWO WAYS IN, each a file that includes this one:
 *   draw_lists.c             LIST_PC = 1: a job on the game's memory (njob.h). Ordinary PC arithmetic, rounded to nearest.
 *                            Compiled twice: draw_lists_direct.c sets LIST_OPS = 1, and what comes out is not PS3 commands but a list
 *                            of the draw engine's own (ps3emu/ps3_pcr.h), "The writer of lists" below.
 *   jobmod_e8de8458194f.c    LIST_PC = 0: inside the translated job, with its local store; the SPU's arithmetic to the last bit.
 * Each has the functions declared below under "What the two ways do differently".
 *
 * Floats on the SPU's way: the helpers' fused, truncating operations, in the order of the SPU code. A straight run of
 * them is computed with the checks for the SPU's extended range put off to its end, and again with a check per
 * operation in the rare case that one was needed (as the translated code does it).
 */
#ifndef NATIVES_SPU_DRAW_LIST_H
#define NATIVES_SPU_DRAW_LIST_H

#include <stddef.h>
#include <stdlib.h>
#include "native.h"
#include "ps3emu/pc_city_inf1.h"
#include "ps3emu/pc_stats.h"
#include "ps3emu/ps3_pcr.h"
#include "ps3emu/title_camera.h"
#include "spu_coherency.h"

extern uint8_t* vm_base;

#define likely(x)   __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)
#define INLINE      static inline __attribute__((always_inline))
#define COLD        static __attribute__((noinline, cold))

#ifndef LIST_OPS
#define LIST_OPS 0
#endif

enum { BLOCK = 0x1000, HEADER = 32, PS3_ENTRIES = 100, MAX_ENTRIES = 1024 };   /* a command block; the result; the directory */

/* The inputs (offsets in the buffer they were gathered in): the view up to 0x300, the class up to 0x580, which part of the work
 * is the job's, the fog's sheet, the fragment program. */
enum {
    IN_DIR          = 0x00,      /* directory: first entry; address of the word that holds its end */
    IN_DIR_END      = 0x04,
    IN_COUNTER      = 0x08,      /* command memory: the atomic counter, address -> GPU offset, limit */
    IN_IO_DELTA     = 0x0C,
    IN_LIMIT        = 0x10,
    IN_REC_COUNTER  = 0x14,      /* object records: the atomic counter and limit */
    IN_REC_LIMIT    = 0x18,
    IN_FP_COUNTER   = 0x1C,      /* patched fragment programs: the atomic counter, address -> GPU offset, limit */
    IN_FP_DELTA     = 0x20,
    IN_FP_LIMIT     = 0x24,
    IN_PASS         = 0x28,      /* {camera, frame's number}: which lists of the directory are its */
    IN_PROJ         = 0x30,      /* the projection, four columns */
    IN_VIEWPROJ     = 0x70,      /* four columns */
    IN_CAMERA       = 0xB0,
    IN_LIGHTS       = 0xC0,      /* three directions, then a point */
    IN_POINT        = 0xF0,
    IN_EYE          = 0x100,
    IN_NEAR         = 0x110,     /* the view's near and far plane; how far around the eye the near plane reaches */
    IN_FAR          = 0x114,
    IN_EYE_SIZE     = 0x118,
    IN_TIME         = 0x11C,
    IN_BLEND        = 0x120,
    IN_COLOUR       = 0x124,
    IN_FADE         = 0x128,
    IN_FOG          = 0x130,     /* the fog for the lamps' beams: planes, a matrix, curves; which of the two kinds is on */
    IN_FOG_SHEET_ON = 0x1AC,
    IN_FOG_PLANE_ON = 0x1AD,
    IN_SHEET        = 0x1D0,     /* {columns, rows, word} of the texture sheet */
    IN_SWAP_TEX     = 0x1DC,     /* textures the game swaps in, 44 bytes each */
    IN_LAMP_NEAR    = 0x28C,     /* lamps fade out between these two distances */
    IN_LAMP_FAR     = 0x290,
    IN_LOD          = 0x300,     /* the class's number (bucket): which items of a list are its */
    IN_KIND_A       = 0x304,     /* the pass: set: plain; else IN_KIND_C set: lamps; else full */
    IN_KIND_C       = 0x305,
    IN_LAMP_FRONT   = 0x306,     /* lamps: always drawn by their front, no depth bounds */
    IN_BARRIERS     = 0x307,
    IN_SPLIT        = 0x308,     /* 0: each job takes its run of a range; else all of it, and draws the objects of its part */
    IN_TEX          = 0x30C,     /* {unit, index} pairs; their count at 0x35C */
    IN_TEX_N        = 0x35C,
    IN_CONST        = 0x360,     /* {type, register, offset} triples; their count at 0x444 */
    IN_CONST_N      = 0x444,
    IN_REG_A        = 0x448,     /* registers / units the material animations write */
    IN_UNIT_B       = 0x44C,
    IN_REG_FRAME    = 0x450,
    IN_REG_LIGHT    = 0x454,
    IN_REG_D        = 0x458,
    IN_MAT_TEX_N    = 0x45C,     /* a material: this many textures, then this many words of constants, then animations */
    IN_MAT_WORDS    = 0x460,
    IN_MAT_SIZE     = 0x464,
    IN_ANIM_N       = 0x468,
    IN_ANIM         = 0x46C,
    IN_DECL         = 0x480,     /* vertex layout: byte count, 6 attributes, 6 streams, 6 offsets */
    IN_FLAGS        = 0x494,
    IN_REG_WORLD    = 0x498,
    IN_REG_VIEWPROJ = 0x49C,
    IN_REG_INVERSE  = 0x4A0,
    IN_REG_LEVEL    = 0x4A8,
    IN_REG_EYE      = 0x4AC,
    IN_REG_LIGHTS   = 0x4B0,
    IN_REG_COLOURS  = 0x4B4,
    IN_REG_GLOSS    = 0x4B8,
    IN_REG_SHEET    = 0x4BC,
    IN_REG_SHEET2   = 0x4C0,
    IN_REG_FRAME2   = 0x4CC,
    /* what a lamp writes: a register of the vertex program, or (_FP) the number of a fragment program constant */
    IN_LAMP_COLOUR    = 0x4C4, IN_LAMP_COLOUR_FP    = 0x4C8,
    IN_LAMP_PLACE     = 0x4D0, IN_LAMP_PLACE_FP     = 0x4D4,
    IN_LAMP_REACH     = 0x4D8, IN_LAMP_REACH_FP     = 0x4DC,
    IN_LAMP_EXTRA     = 0x4E0, IN_LAMP_EXTRA_FP     = 0x4E4,
    IN_LAMP_BOX       = 0x4E8, IN_LAMP_BOX_FP       = 0x4EC,
    IN_LAMP_CONE      = 0x4F0, IN_LAMP_CONE_FP      = 0x4F4,
    IN_LAMP_DIR       = 0x4F8, IN_LAMP_DIR_FP       = 0x4FC,
    IN_LAMP_UP        = 0x500, IN_LAMP_UP_FP        = 0x504,
    IN_LAMP_TO_BOX    = 0x508, IN_LAMP_TO_BOX_FP    = 0x50C,
    IN_LAMP_FROM_BOX  = 0x510, IN_LAMP_FROM_BOX_FP  = 0x514,
    IN_LAMP_SHADOW    = 0x518, IN_LAMP_SHADOW_FP    = 0x51C,
    IN_BEAM_FROM_CONE = 0x520, IN_BEAM_TO_CONE = 0x524, IN_BEAM_POINT = 0x528, IN_BEAM_ANGLE = 0x52C, IN_BEAM_TURN = 0x530,
    IN_LIGHT_SCALE  = 0x538,
    IN_REC_BYTES    = 0x53C,
    IN_JOBS         = 0x580,     /* jobs that share a range, this job's part */
    IN_PART         = 0x584,
    IN_FOG_SHEET    = 0x590,     /* 64 x 36 texels of 4 bytes */
    IN_FP_USES      = 0x2990,    /* the fragment program: its size, the places of its constants, itself */
    IN_FP_TABLE     = 0x2A90,
    IN_END          = 0x3A90,
};

typedef struct lamps_t lamps_t;

typedef struct { __m128i r0, r1, r2, scale; __m128i c0, c1, c2, t; } inverse_t;

/* An address of something a job reads: where it is in main memory, or on the SPU's way its place in local store. */
#if LIST_PC
typedef const uint8_t* at_t;
#else
typedef uint32_t at_t;
#endif

#if LIST_OPS
/* What a list needs besides its words, one per thread */
enum { ROWS = 512, REGISTERS = 2048, MOVED_MAX = 256, DRAWS_FIRST = 256 };
typedef struct {
    uint8_t* words;                             /* the list */
    uint32_t bytes;                             /* room in it */
    uint32_t (*draws)[3];                       /* its draws once more: index offset, format, count */
    uint32_t draws_n, draws_room;
    uint32_t place;                             /* a number for the object's matrix, never 0; 0: not known */
    uint32_t moved_n, moved[MOVED_MAX][PCR_MOVED_WORDS];        /* what moved: goes to the list's end */
    /* what the list leaves behind: where in it each register's and each constant row's last value stands */
    uint64_t row_set[ROWS / 64], reg_set[REGISTERS / 64];
    uint32_t row_at[ROWS], reg_at[REGISTERS];
    uint32_t left[PCR_FIN_MAX];
} ops_t;
#endif

typedef struct {
#if LIST_PC
    wws_njob* nj;
    int live;                                   /* the game (not a replay, not a comparison with the older way) */
    int runs;                                   /* objects with hidden parts are drawn without them */
    /* the inputs, where the game has them */
    const uint8_t *view, *cls, *share;          /* 768, 640 and 16 bytes */
    const uint8_t *sheet, *uses, *table;        /* the fog's sheet; the fragment program's constants, and itself (NULL: there is none) */
    const uint8_t* material_end;
    uint8_t* own_table;                         /* the program with this job's constants in it, once there is one */
    uint8_t* own_block;                         /* a block that cannot be written in its place */
    uint8_t *marks, *table_marks;               /* (a check or a replay) what the words of the block and the program are, for put (wws_njob.h) */
#if LIST_OPS
    ops_t* ops;
    int give_up;                                /* something this list cannot say: all of the job is done the other way */
    /* a lamp's program as its constants alone (draw_lists.c, "A lamp's program"); NULL: a patched copy */
    int patches;                                /* the job writes into its program */
    const struct pc_fragment_program* program;
    uint32_t (*rows)[4];                        /* this job's constants, a float's bits, one row for each place in the program */
    uint32_t block_room;                        /* (PS3_PC_MATERIALS=2) the patched program stands this far behind each block; else 0 */
#endif
    uint8_t rec[112] __attribute__((aligned(16)));
    uint8_t rec_mark;                           /* (a check or a replay) how far its matrix may be off */
#else
    spu_context* c;
    uint8_t* ls;
    int exact;                                  /* recorder on: every command as the SPU issues it */
    int in_place;                               /* commands go straight to main memory */
    int test;                                   /* PS3_DRAW_LIST_LIVE: the way of the game, in a replay */
    uint32_t waited;                            /* (test) the tag mask of the last wait */
    uint32_t code_lo, code_hi;                  /* the code that earlier jobs left in this job's buffers lies in here */
    uint32_t sp;                                /* the stack pointer of steps 1 to 6 */
    uint32_t in, scratch;
    uint32_t record_tag, block_tag, which;
    uint32_t block[2];
#endif
    /* the current item */
    const uint8_t *object, *instance;           /* 32 bytes each */
    const uint8_t *geom, *placed, *local;       /* 112 bytes; the object's 3x4 rows; its local 4x4 */
    /* the command writer. mem + cur = where the next word goes: mem is the block in main memory, or the local store (or main
     * memory shifted such that the block appears at its local store address) */
    uint8_t* mem;
    uint32_t first, cur, end;                   /* first block's address; next word, last word */
    uint32_t counter, io_delta, limit, used;
    uint32_t block_ea;
    /* what the GPU has */
    uint32_t streams[3], stencil, swapped;
    __m128i matrix[4];                          /* as the SPU compares it: tiny numbers are zero */
    __m128i box[2];                             /* the last box drawn, for the barriers */
    /* for the header */
    uint32_t draws, triangles, barriers, programs, program_bytes;
    /* the vertex layout: attributes with their commands, streams (offsets in the geometry) and offsets */
    uint32_t attr_n, attr_bytes, attr_cmd[6], attr_stream[6], attr_offset[6];
    /* the object's matrix and what follows from it. Neighbours often share a rotation, or the whole matrix. */
    __m128i from_placed[3], from_local[4];      /* what world[] was made from, as it was in memory */
    uint32_t from_origin[3];
    int have_world, axes_new;                   /* axes_new: world[0..2] changed since the GPU got its matrix */
    int vp_axes_ok, vp_place_ok, inverse_ok, lights_ok;     /* these belong to the matrix the GPU has */
    __m128i world[4], vp[4], light[3];
    inverse_t inverse;
    /* the static city (PS3_PC_CITY from 2 on, in the game only), NULL without it */
    const pc_city_host* city;
    uint32_t city_pass, city_class;
    int city_depth;             /* the city draws in this picture: the same depth in both */
    uint32_t movers;            /* 1 + the picture's number (its low byte) while the things that moved are told, 0 = they are not */
    uint32_t slides;            /* TITLE_STENCIL_SLIDES while they are and the class moves its texture, else 0 */
    uint32_t waves;             /* the same bit for a material that mirrors the water's waves; 1 = to be looked for, 0 = not asked */
    /* lamps: what is the same for all of the job; memory taken for programs to come; the ones the GPU side has not heard of */
    lamps_t* lamps;
    uint32_t program_ea, programs_got, news, news_end;
} job_t;

INLINE uint32_t be32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
INLINE uint32_t be16(const uint8_t* p) { uint16_t v; memcpy(&v, p, 2); return __builtin_bswap16(v); }
INLINE __m128i quad(const uint8_t* p) { return _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)p), NATIVE_BSWAP); }

#if LIST_PC
INLINE const uint8_t* host(const job_t* j, at_t a) { (void)j; return a; }
INLINE uint32_t rd32(const job_t* j, at_t a) { (void)j; return be32(a); }
INLINE uint32_t rd16(const job_t* j, at_t a) { (void)j; return be16(a); }
INLINE uint32_t rd8(const job_t* j, at_t a) { (void)j; return *a; }
INLINE __m128i rdq(const job_t* j, at_t a) { (void)j; return quad(a); }
#define keep_ls(j, a, v) ((void)(v))
/* (off is a constant nearly everywhere: one of the pointers is left) */
INLINE at_t in_at(const job_t* j, uint32_t off)
{
    return off < IN_LOD ? j->view + off : off < IN_JOBS ? j->cls + (off - IN_LOD) : off < IN_FOG_SHEET ? j->share + (off - IN_JOBS)
         : off < IN_FP_USES ? j->sheet + (off - IN_FOG_SHEET) : j->uses + (off - IN_FP_USES);
}
INLINE uint32_t cl32(const job_t* j, uint32_t off) { return be32(j->cls + (off - IN_LOD)); }     /* off in the class */
INLINE uint32_t block_at(const job_t* j) { (void)j; return 0; }
#else
INLINE const uint8_t* host(const job_t* j, at_t a) { return j->ls + (a & 0x3FFFFu); }
INLINE uint32_t rd32(const job_t* j, uint32_t a) { uint32_t v; memcpy(&v, j->ls + (a & 0x3FFFCu), 4); return __builtin_bswap32(v); }
INLINE uint32_t rd16(const job_t* j, uint32_t a) { uint16_t v; memcpy(&v, j->ls + (a & 0x3FFFEu), 2); return __builtin_bswap16(v); }
INLINE uint32_t rd8(const job_t* j, uint32_t a) { return j->ls[a & 0x3FFFFu]; }
INLINE void wr32(job_t* j, uint32_t a, uint32_t v) { v = __builtin_bswap32(v); memcpy(j->ls + (a & 0x3FFFCu), &v, 4); }
INLINE __m128i rdq(const job_t* j, uint32_t a) { return _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(j->ls + (a & 0x3FFF0u))), NATIVE_BSWAP); }
INLINE void wrq(job_t* j, uint32_t a, __m128i v) { _mm_storeu_si128((__m128i*)(j->ls + (a & 0x3FFF0u)), _mm_shuffle_epi8(v, NATIVE_BSWAP)); }
#define keep_ls(j, a, v) wrq((j), (a), (v))                     /* the SPU code's own copy; a recording compares it */
INLINE at_t in_at(const job_t* j, uint32_t off) { return j->in + off; }
INLINE uint32_t cl32(const job_t* j, uint32_t off) { return rd32(j, j->in + off); }
INLINE uint32_t block_at(const job_t* j) { return j->block[j->which]; }
#endif
INLINE uint32_t in32(const job_t* j, uint32_t off) { return rd32(j, in_at(j, off)); }
INLINE int32_t  in_reg(const job_t* j, uint32_t off) { return (int32_t)rd32(j, in_at(j, off)); }
INLINE uint32_t in8(const job_t* j, uint32_t off) { return rd8(j, in_at(j, off)); }
INLINE __m128i  inq(const job_t* j, uint32_t off) { return rdq(j, in_at(j, off)); }

/* ------------------------------------------------------------------------------------------------------------------ */
/* What the two ways do differently                                                                                   */
/* ------------------------------------------------------------------------------------------------------------------ */
static uint32_t atomic_add(job_t* j, uint32_t ea, uint32_t v);     /* *ea += v; the value before */
static void written(job_t* j, uint32_t ea, uint32_t size);          /* bytes are in their place in main memory: the rest of what a PUT does */
static void block_out(job_t* j);                                    /* the block is complete */
static void block_open(job_t* j, uint32_t ea, int full);            /* the next one is at ea; full: other jobs write there too */
static void halt(job_t* j);                                         /* the SPU code stops here: a division by zero */
static uint8_t* record_room(job_t* j);                              /* 112 bytes for a record, and the record out to ea */
static void send_record(job_t* j, uint32_t ea);
static uint8_t* program_table(job_t* j);                            /* the fragment program to write constants into, */
static int program_out(job_t* j, uint32_t ea, uint32_t bytes);      /* a copy of it to ea (1: written in place, `written` is still to be told), */
static void program_sent(job_t* j);                                 /* and the end of that */
/* n words from a on into the commands at p, from word i on */
static void put_words(job_t* j, uint8_t* p, uint32_t i, at_t a, uint32_t n);
static void leftover(job_t* j, uint8_t* p, uint32_t i, uint32_t n);     /* words of a register nobody reads */
#if LIST_PC
static int draw_visible(job_t* j);                                  /* an object with hidden parts: 1 = its visible ones are drawn */
/* A check or a replay compares with what the SPU sent, some of it never written by the SPU code: which words those are. The constants
 * in a program are floats with their halves swapped, for which there is no mark: the half with the exponent may be off by one, the other
 * one is not compared. Below 1/16 one in that half is less than the difference of two large numbers may be off by: not compared at all. */
INLINE void unknown_words(job_t* j, const uint8_t* p, uint32_t i, uint32_t n) { if (unlikely(j->marks != NULL)) memset(j->marks + (p - j->mem) + i * 4, 1, n * 4); }
INLINE void program_known(job_t* j, uint32_t at, uint32_t known)
{
    if (likely(!j->table_marks)) return;
    memset(j->table_marks + at, 1, 16);
    for (uint32_t i = at; i < at + known * 4; i += 4)
        if ((be16(j->own_table + i + 2) & 0x7FFF) >= 0x3D80) memset(j->table_marks + i + 2, WWS_DC_HALF, 2);
}
INLINE uint32_t in_material(const job_t* j, at_t v) { return !j->marks || v + 16 <= j->material_end ? 4 : v < j->material_end ? (uint32_t)(j->material_end - v) / 4 : 0; }
INLINE uint32_t uses_n(const job_t* j, uint32_t at, uint32_t n) { (void)j; return at + 2 + 2 * n <= 256 ? n : 0; }
INLINE int swap_known(uint32_t which) { return which < 4; }         /* the view has four */
INLINE int use_known(uint32_t which) { return which < (256 - 0x18) / 4; }           /* the program's list of constants, */
INLINE int uses_known(uint32_t at) { return at <= 254; }                            /* and where the places of one begin: both in its 256 bytes */
INLINE int size_class_known(uint32_t tex) { return tex <= 16; }                     /* (a material has eleven textures at most) */
#else
#define unknown_words(j, p, i, n) ((void)0)
#define program_known(j, at, known) ((void)(known))
#define in_material(j, v) 4u
#define uses_n(j, at, n) (n)
#define swap_known(which) 1
#define use_known(which) 1
#define uses_known(at) 1
#define size_class_known(tex) 1
#endif
#if LIST_OPS
static int patch_rows(job_t* j, at_t list, uint32_t n, __m128i v);  /* n places of a constant: 1 = v is in the job's rows; 0 = a patched copy after all */
#define program_extra(j) ((j)->block_room)
#else
#define program_extra(j) 0u
#endif
#if LIST_PC
INLINE int has_program(const job_t* j) { return j->table != NULL; }     /* (only lamps have use for one) */
#define in_place(j) 1                                               /* the commands go straight to main memory */
#else
#define has_program(j) 1
#define in_place(j) ((j)->in_place)
#endif

typedef struct { int32_t q, r; } quot_t;
INLINE quot_t divide(job_t* j, int32_t a, int32_t b)      /* toward zero; the remainder has a's sign */
{
    if (unlikely(!b)) { halt(j); return (quot_t){ 0, a }; }
    const uint32_t ua = a < 0 ? 0u - (uint32_t)a : (uint32_t)a, ub = b < 0 ? 0u - (uint32_t)b : (uint32_t)b;
    const uint32_t q = ua / ub, r = ua % ub;
    return (quot_t){ (int32_t)((a ^ b) < 0 ? 0u - q : q), (int32_t)(a < 0 ? 0u - r : r) };
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The command writer                                                                                                 */
/* ------------------------------------------------------------------------------------------------------------------ */
INLINE void put_be(uint8_t* p, uint32_t i, uint32_t v) { v = __builtin_bswap32(v); memcpy(p + i * 4, &v, 4); }
INLINE void put_vec_be(uint8_t* p, uint32_t i, __m128i v) { _mm_storeu_si128((__m128i*)(p + i * 16), _mm_shuffle_epi8(v, NATIVE_BSWAP)); }

#if LIST_OPS
/* The writer of lists. The draw engine used to get this job's work back out of PS3 commands: one thread read them, a second one
 * turned them into state, looked every draw's textures, programs and buffers up by that state, and recorded it. A list says the
 * same in the engine's own words, in the PC's byte order: registers, constant rows, a draw with its index list. The engine takes
 * it whole, finds what a draw needs by the object it made for the first one like it, and puts draws of one material and one mesh
 * together (engine/libs/video/pc_draws_lists.inc). In the command memory stands the list's number alone.
 *   put, put_vec      a word, a row, as the PC has them
 *   reserve           room for n words
 *   constants         "these n rows from reg on": where they go
 *   registers         the same for registers: runs of neighbours, value by value */
INLINE void put(uint8_t* p, uint32_t i, uint32_t v) { memcpy(p + i * 4, &v, 4); }
INLINE void put_vec(uint8_t* p, uint32_t i, __m128i v) { _mm_storeu_si128((__m128i*)(p + i * 16), v); }

/* Twice the room. Without memory for it the list starts over, and is thrown away at the end. */
static __attribute__((noinline)) void more_room(job_t* j)
{
    ops_t* const o = j->ops;
    uint8_t* const p = (uint8_t*)realloc(o->words, (size_t)o->bytes * 2);
    if (!p) { j->give_up = 1; j->cur = 0; return; }
    o->words = j->mem = p;
    o->bytes *= 2;
    j->end = o->bytes;
}
INLINE uint8_t* reserve(job_t* j, uint32_t words)
{
    if (unlikely(j->cur + words * 4 > j->end)) more_room(j);
    return j->mem + j->cur;
}
INLINE uint8_t* constants(job_t* j, uint32_t reg, uint32_t n)
{
    ops_t* const o = j->ops;
    uint8_t* const p = reserve(j, 3 + 4 * n);
    put(p, 0, (uint32_t)PCR_OP_CONST << 24 | (2 + 4 * n));
    put(p, 1, reg);
    put(p, 2, n);
    if (unlikely(reg > ROWS - n)) j->give_up = 1;           /* (no class names a row that is not there) */
    else for (uint32_t i = 0; i < n; i++) {
        o->row_at[reg + i] = j->cur + 12 + 16 * i;
        o->row_set[(reg + i) / 64] |= 1ull << ((reg + i) & 63);
    }
    j->cur += 12 + 16 * n;
    return p + 12;
}

typedef struct { uint8_t* p; uint32_t reg; } registers_t;
INLINE registers_t registers(job_t* j, uint32_t runs, uint32_t n)
{
    uint8_t* const p = reserve(j, 2 + 2 * n);
    (void)runs;
    put(p, 0, (uint32_t)PCR_OP_REGS << 24 | (1 + 2 * n));
    put(p, 1, n);
    j->cur += 8 + 8 * n;
    return (registers_t){ p + 8, 0 };
}
INLINE void run(registers_t* r, uint32_t reg, uint32_t n) { (void)n; r->reg = reg; }
INLINE void value(job_t* j, registers_t* r, uint32_t v)
{
    const uint32_t which = r->reg / 4 % REGISTERS;
    put(r->p, 0, r->reg);
    put(r->p, 1, v);
    j->ops->reg_at[which] = (uint32_t)(r->p + 4 - j->mem);
    j->ops->reg_set[which / 64] |= 1ull << (which & 63);
    r->p += 8;
    r->reg += 4;
}
INLINE void values(job_t* j, registers_t* r, at_t a, uint32_t n) { for (uint32_t i = 0; i < n; i++) value(j, r, rd32(j, a + i * 4)); }

/* A draw: n indices of the object's list from `first` on. */
static void draw_op(job_t* j, uint32_t first, uint32_t n)
{
    ops_t* const o = j->ops;
    const uint32_t ib = be32(j->geom + 0x50), at = (ib & 0x7FFFFFFF) + first * 2, format = (ib >> 31) | 16;
    if (unlikely(o->draws_n == o->draws_room)) {
        void* const p = realloc(o->draws, (size_t)o->draws_room * 2 * sizeof *o->draws);
        if (!p) { j->give_up = 1; return; }
        o->draws = p;
        o->draws_room *= 2;
    }
    uint32_t* const d = o->draws[o->draws_n++];
    d[0] = at; d[1] = format; d[2] = n;
    uint8_t* const p = reserve(j, 5);
    put(p, 0, (uint32_t)PCR_OP_DRAW << 24 | 4);
    put(p, 1, at); put(p, 2, format); put(p, 3, n); put(p, 4, o->place);
    j->cur += 20;
}

#else
INLINE void put(uint8_t* p, uint32_t i, uint32_t v) { put_be(p, i, v); }
INLINE void put_vec(uint8_t* p, uint32_t i, __m128i v) { put_vec_be(p, i, v); }

/* The next 4 KB of command memory; the full block goes out, linked to it. */
static __attribute__((noinline)) void next_block(job_t* j)
{
    uint32_t ea = atomic_add(j, j->counter, BLOCK);
    const int full = ea + BLOCK > j->limit;                 /* no memory left: all jobs write to the last block then */
    j->used += BLOCK;
    if (full) ea = j->limit - BLOCK;
    if (!j->first) j->first = ea;
    else {
        if (j->block_ea + BLOCK == ea) {                    /* it follows: zeros (NOPs) to the end */
            if (j->cur <= j->end) memset(j->mem + j->cur, 0, j->end + 4 - j->cur);
        } else {
            put(j->mem + j->cur, 0, (ea + j->io_delta) | 0x20000000u);
            unknown_words(j, j->mem + j->cur, 1, (j->end - j->cur) / 4);
        }
        block_out(j);
    }
    j->block_ea = ea;
    block_open(j, ea, full);
}

INLINE uint8_t* reserve(job_t* j, uint32_t words)
{
    if (unlikely(j->cur + words * 4 > j->end)) next_block(j);
    return j->mem + j->cur;
}

/* "Load n vertex program constants from register reg on": the header; the 4 n words go where it points. */
INLINE uint8_t* constants(job_t* j, uint32_t reg, uint32_t n)
{
    uint8_t* const p = reserve(j, 2 + 4 * n);
    put(p, 0, ((4 * n + 1) << 18) | 0x1EFC);
    put(p, 1, reg);
    j->cur += 8 + 16 * n;
    return p + 8;
}

/* `n` registers in `runs` runs of neighbours: run() starts one, value() and values() go on in it. */
typedef struct { uint8_t* p; } registers_t;
INLINE registers_t registers(job_t* j, uint32_t runs, uint32_t n)
{
    uint8_t* const p = reserve(j, runs + n);
    j->cur += (runs + n) * 4;
    return (registers_t){ p };
}
INLINE void run(registers_t* r, uint32_t reg, uint32_t n) { put(r->p, 0, n << 18 | reg); r->p += 4; }
INLINE void value(job_t* j, registers_t* r, uint32_t v) { (void)j; put(r->p, 0, v); r->p += 4; }
INLINE void values(job_t* j, registers_t* r, at_t a, uint32_t n) { put_words(j, r->p, 0, a, n); r->p += n * 4; }
#endif

/* ------------------------------------------------------------------------------------------------------------------ */
/* Floats                                                                                                             */
/* ------------------------------------------------------------------------------------------------------------------ */
/* Straight runs. On the SPU's way S = 0 with the checks collected in *acc, S = 1 with a check per operation; as PC code both mean
 * nothing. */
#define FM(a, b)       v_fm(S, acc, (a), (b))
#define FA(a, b)       v_fa(S, acc, (a), (b))
#define FS(a, b)       v_fs(S, acc, (a), (b))
#define FMA(a, b, c)   v_fma(S, acc, (a), (b), (c))     /* a * b + c */
#define FNMS(a, b, c)  v_fnms(S, acc, (a), (b), (c))    /* c - a * b */
#define PS(v)          _mm_castsi128_ps(v)
#define PI(v)          _mm_castps_si128(v)
#define UNPACK(...) __VA_ARGS__

#if LIST_PC
/* The PC's own operations, rounded to nearest, a product and a sum each by itself: the same ones the static city's registry and
 * vertex program use (ent_make in pc_city_src_inf1.c; CITY_HLSL_POS in pc_city_hlsl.h, ct_row). So of the same object drawn here and by
 * the city the depth is the same bit for bit, in every picture. Where the SPU has its largest number, the PC would have an
 * infinity: 1 / 0 is a large number here too. */
INLINE __m128i v_fm(int S, spu_spec_acc* acc, __m128i a, __m128i b) { (void)S; (void)acc; return PI(_mm_mul_ps(PS(a), PS(b))); }
INLINE __m128i v_fa(int S, spu_spec_acc* acc, __m128i a, __m128i b) { (void)S; (void)acc; return PI(_mm_add_ps(PS(a), PS(b))); }
INLINE __m128i v_fs(int S, spu_spec_acc* acc, __m128i a, __m128i b) { (void)S; (void)acc; return PI(_mm_sub_ps(PS(a), PS(b))); }
INLINE __m128i v_fma(int S, spu_spec_acc* acc, __m128i a, __m128i b, __m128i c) { return v_fa(S, acc, v_fm(S, acc, a, b), c); }
INLINE __m128i v_fnms(int S, spu_spec_acc* acc, __m128i a, __m128i b, __m128i c) { return v_fs(S, acc, c, v_fm(S, acc, a, b)); }
#define RUN(name, params, args) static void name params { name##_run(0, NULL, UNPACK args); }
INLINE __m128i greater(__m128i a, __m128i b) { return PI(_mm_cmpgt_ps(PS(a), PS(b))); }
INLINE __m128i recip_estimate(__m128i v)
{
    const __m128 x = PS(v), none = _mm_cmpeq_ps(x, _mm_setzero_ps());
    return PI(_mm_blendv_ps(_mm_div_ps(_mm_set1_ps(1.0f), x), _mm_set1_ps(1e30f), none));
}
INLINE __m128i rsqrt_estimate(__m128i v)
{
    const __m128 x = _mm_andnot_ps(_mm_set1_ps(-0.0f), PS(v)), none = _mm_cmpeq_ps(x, _mm_setzero_ps());
    return PI(_mm_blendv_ps(_mm_div_ps(_mm_set1_ps(1.0f), _mm_sqrt_ps(x)), _mm_set1_ps(1e15f), none));
}
#define X1(f, a) spu__xs(f(spu__xl(a)))
INLINE u128 x_fm(u128 a, u128 b)  { return spu__xs(v_fm(0, NULL, spu__xl(a), spu__xl(b))); }
INLINE u128 x_fa(u128 a, u128 b)  { return spu__xs(v_fa(0, NULL, spu__xl(a), spu__xl(b))); }
INLINE u128 x_fs(u128 a, u128 b)  { return spu__xs(v_fs(0, NULL, spu__xl(a), spu__xl(b))); }
INLINE u128 x_fma(u128 a, u128 b, u128 c)  { return x_fa(x_fm(a, b), c); }
INLINE u128 x_fms(u128 a, u128 b, u128 c)  { return x_fs(x_fm(a, b), c); }
INLINE u128 x_fnms(u128 a, u128 b, u128 c) { return x_fs(c, x_fm(a, b)); }
INLINE u128 x_fcgt(u128 a, u128 b)  { return spu__xs(greater(spu__xl(a), spu__xl(b))); }
INLINE u128 x_fcmgt(u128 a, u128 b)
{
    const __m128i abs = _mm_set1_epi32(0x7FFFFFFF);
    return spu__xs(greater(_mm_and_si128(spu__xl(a), abs), _mm_and_si128(spu__xl(b), abs)));
}
INLINE u128 x_csflt(u128 a) { return spu__xs(PI(_mm_cvtepi32_ps(spu__xl(a)))); }
INLINE u128 x_cuflt(u128 a) { return x_csflt(a); }                  /* (bytes and small counts) */
INLINE u128 x_cflts(u128 a)
{
    const __m128 v = PS(spu__xl(a)), big = _mm_cmpge_ps(v, _mm_set1_ps(2147483648.0f));
    return spu__xs(_mm_xor_si128(_mm_cvttps_epi32(v), PI(big)));    /* too large: the largest */
}
INLINE u128 x_cfltu(u128 a) { return x_cflts(a); }                  /* (0 to 255) */
INLINE u128 x_recip(u128 a) { return X1(recip_estimate, a); }
INLINE u128 x_div(u128 a, u128 b)
{
    const __m128 x = PS(spu__xl(a)), y = PS(spu__xl(b)), none = _mm_cmpeq_ps(y, _mm_setzero_ps());
    return spu__xs(PI(_mm_blendv_ps(_mm_div_ps(x, y), _mm_mul_ps(x, _mm_set1_ps(1e30f)), none)));
}
#else
INLINE __m128i v_fm(int S, spu_spec_acc* acc, __m128i a, __m128i b) { return spu__xl(S ? spu_fm_lean(spu__xs(a), spu__xs(b)) : spu_fm_spec(spu__xs(a), spu__xs(b), acc)); }
INLINE __m128i v_fa(int S, spu_spec_acc* acc, __m128i a, __m128i b) { return spu__xl(S ? spu_fa_lean(spu__xs(a), spu__xs(b)) : spu_fa_spec(spu__xs(a), spu__xs(b), acc)); }
INLINE __m128i v_fs(int S, spu_spec_acc* acc, __m128i a, __m128i b) { return spu__xl(S ? spu_fs_lean(spu__xs(a), spu__xs(b)) : spu_fs_spec(spu__xs(a), spu__xs(b), acc)); }
INLINE __m128i v_fma(int S, spu_spec_acc* acc, __m128i a, __m128i b, __m128i c) { return spu__xl(S ? spu_fma_lean(spu__xs(a), spu__xs(b), spu__xs(c)) : spu_fma_spec(spu__xs(a), spu__xs(b), spu__xs(c), acc)); }
INLINE __m128i v_fnms(int S, spu_spec_acc* acc, __m128i a, __m128i b, __m128i c) { return spu__xl(S ? spu_fnms_lean(spu__xs(a), spu__xs(b), spu__xs(c)) : spu_fnms_spec(spu__xs(a), spu__xs(b), spu__xs(c), acc)); }

/* name(args): the fast run, or the careful one if any operation of it left the ordinary range. */
#define RUN(name, params, args)                                                                          \
    COLD void name##_careful params { spu_spec_acc spec = SPU_SPEC_INIT(); name##_run(1, &spec, UNPACK args); }  \
    static void name params                                                                              \
    {                                                                                                    \
        spu_spec_acc spec = SPU_SPEC_INIT();                                                             \
        name##_run(0, &spec, UNPACK args);                                                               \
        if (unlikely(!SPU_SPEC_OK(spec))) name##_careful args;                                           \
    }
#define x_fm(a, b)       spu_fm_lean((a), (b))
#define x_fa(a, b)       spu_fa_lean((a), (b))
#define x_fs(a, b)       spu_fs_lean((a), (b))
#define x_fma(a, b, c)   spu_fma_lean((a), (b), (c))
#define x_fms(a, b, c)   spu_fms_lean((a), (b), (c))
#define x_fnms(a, b, c)  spu_fnms_lean((a), (b), (c))
#define x_fcgt(a, b)     spu_fcgt_lean((a), (b))
#define x_fcmgt(a, b)    spu_fcmgt_lean((a), (b))
#define x_csflt(a)       spu_csflt((a), 155)
#define x_cuflt(a)       spu_cuflt((a), 155)
#define x_cflts(a)       spu_cflts((a), 173)
#define x_cfltu(a)       spu_cfltu((a), 173)
#define x_recip(a)       spu_fi((a), spu_frest(a))
INLINE __m128i greater(__m128i a, __m128i b) { return spu__xl(spu_fcgt_lean(spu__xs(a), spu__xs(b))); }
INLINE __m128i recip_estimate(__m128i v) { return spu__xl(spu_fi(spu__xs(v), spu_frest(spu__xs(v)))); }
INLINE __m128i rsqrt_estimate(__m128i v) { return spu__xl(spu_fi(spu__xs(v), spu_frsqest(spu__xs(v)))); }
#endif

#define SPLAT(v, i)  _mm_shuffle_epi32((v), (i) * 0x55)
#define YZX(v)       _mm_shuffle_epi32((v), 0x09)       /* y z x x */
#define F_ONE        0x3F800000
#define F_HALF       0x3F000000
#define F_SIGN       ((int)0x80000000u)
INLINE __m128i xyz_mask(void) { return _mm_setr_epi32(-1, -1, -1, 0); }
INLINE __m128i w_one(void)    { return _mm_setr_epi32(0, 0, 0, F_ONE); }
INLINE __m128i point(__m128i v) { return _mm_or_si128(_mm_and_si128(v, xyz_mask()), w_one()); }     /* w = 1 */
/* The object's matrix relative to the camera: local 4x4 (columns L) x the object's 3x4 rows, about the geometry's own
 * origin. In two parts: the axes, and the place. */
INLINE __m128i sum3(int S, spu_spec_acc* acc, __m128i l0, __m128i a, __m128i l1, __m128i b, __m128i l2, __m128i c)
{
    return FMA(l2, c, FMA(l1, b, FM(l0, a)));
}
INLINE void axes_run(int S, spu_spec_acc* acc, job_t* j)
{
    const __m128i l0 = quad(j->local), l1 = quad(j->local + 16), l2 = quad(j->local + 32);
    const __m128i a = quad(j->placed), b = quad(j->placed + 16), c = quad(j->placed + 32);
    const __m128i x = sum3(S, acc, l0, SPLAT(a, 0), l1, SPLAT(b, 0), l2, SPLAT(c, 0));
    const __m128i y = sum3(S, acc, l0, SPLAT(a, 1), l1, SPLAT(b, 1), l2, SPLAT(c, 1));
    const __m128i z = sum3(S, acc, l0, SPLAT(a, 2), l1, SPLAT(b, 2), l2, SPLAT(c, 2));
    j->world[0] = x; j->world[1] = y; j->world[2] = z;
}
RUN(axes, (job_t* j), (j))

INLINE __m128i splat32(const uint8_t* p) { return _mm_set1_epi32((int)be32(p)); }
INLINE void place_run(int S, spu_spec_acc* acc, job_t* j)
{
    const __m128i t = sum3(S, acc, quad(j->local), splat32(j->placed + 12), quad(j->local + 16), splat32(j->placed + 28),
                           quad(j->local + 32), splat32(j->placed + 44));
    const __m128i o = sum3(S, acc, j->world[0], splat32(j->geom + 0x28), j->world[1], splat32(j->geom + 0x2C),
                           j->world[2], splat32(j->geom + 0x30));
    j->world[3] = point(FS(FA(FA(t, quad(j->local + 48)), o), inq(j, IN_CAMERA)));
}
RUN(place, (job_t* j), (j))

#if LIST_PC
#define CITY_FIRST(as_the_city) 
#else
/* THE SAME DEPTH AS THE CITY'S. The SPU rounds toward zero and fuses its multiply-adds; the static city's vertex program rounds to
 * nearest and does not. The last digits differ in every matrix, and of two surfaces close behind each other, one drawn here and
 * one by the city, the wrong one shows through in places far away. So in a picture the city draws in, the four products are made as
 * the city makes them: the registry's (ent_make in pc_city_src_inf1.c), then the vertex program's (CITY_HLSL_POS in
 * pc_city_hlsl.h, ct_row), operation by operation. For the same place the two matrices are the same bit for bit.
 * The empty asm statements keep loads and stores, and with them the arithmetic between, inside the other rounding. A number
 * past the host's range (the SPU has no infinity): 0, and the SPU's way is taken. */
#define NEAREST_BEGIN const unsigned csr = _mm_getcsr(); _mm_setcsr(csr & ~0x6000u); __asm__ volatile("" ::: "memory")
#define NEAREST_END   __asm__ volatile("" ::: "memory"); _mm_setcsr(csr)
INLINE __m128 near3(__m128 a, __m128i x, __m128 b, __m128i y, __m128 c, __m128i z)
{
    return _mm_add_ps(_mm_add_ps(_mm_mul_ps(a, PS(x)), _mm_mul_ps(b, PS(y))), _mm_mul_ps(c, PS(z)));
}
INLINE int in_range(__m128 v)
{
    const __m128i e = _mm_and_si128(_mm_castps_si128(v), _mm_set1_epi32(0x7F800000));
    return !_mm_movemask_epi8(_mm_cmpeq_epi32(e, _mm_set1_epi32(0x7F800000)));
}
static __attribute__((noinline)) int city_axes(job_t* j)
{
    NEAREST_BEGIN;
    const __m128 l0 = PS(quad(j->local)), l1 = PS(quad(j->local + 16)), l2 = PS(quad(j->local + 32));
    const __m128i a = quad(j->placed), b = quad(j->placed + 16), c = quad(j->placed + 32);
    const __m128 x = near3(l0, SPLAT(a, 0), l1, SPLAT(b, 0), l2, SPLAT(c, 0));
    const __m128 y = near3(l0, SPLAT(a, 1), l1, SPLAT(b, 1), l2, SPLAT(c, 1));
    const __m128 z = near3(l0, SPLAT(a, 2), l1, SPLAT(b, 2), l2, SPLAT(c, 2));
    j->world[0] = _mm_castps_si128(x); j->world[1] = _mm_castps_si128(y); j->world[2] = _mm_castps_si128(z);
    NEAREST_END;
    return in_range(x) && in_range(y) && in_range(z);
}
static __attribute__((noinline)) int city_place(job_t* j)
{
    NEAREST_BEGIN;
    const __m128 t = near3(PS(quad(j->local)), splat32(j->placed + 12), PS(quad(j->local + 16)), splat32(j->placed + 28),
                           PS(quad(j->local + 32)), splat32(j->placed + 44));
    const __m128 o = near3(PS(j->world[0]), splat32(j->geom + 0x28), PS(j->world[1]), splat32(j->geom + 0x2C), PS(j->world[2]), splat32(j->geom + 0x30));
    const __m128 p = _mm_sub_ps(_mm_add_ps(_mm_add_ps(t, PS(quad(j->local + 48))), o), PS(inq(j, IN_CAMERA)));
    j->world[3] = point(_mm_castps_si128(p));
    NEAREST_END;
    return in_range(PS(j->world[3]));
}
/* columns first to last - 1 of view-projection x world */
static __attribute__((noinline)) int city_viewproj(job_t* j, int first, int last)
{
    int ok = 1;
    NEAREST_BEGIN;
    const __m128 c0 = PS(inq(j, IN_VIEWPROJ)), c1 = PS(inq(j, IN_VIEWPROJ + 16)), c2 = PS(inq(j, IN_VIEWPROJ + 32));
    for (int i = first; i < last; i++) {
        const __m128i m = j->world[i];
        __m128 r = near3(c0, SPLAT(m, 0), c1, SPLAT(m, 1), c2, SPLAT(m, 2));
        if (i == 3) r = _mm_add_ps(r, PS(inq(j, IN_VIEWPROJ + 48)));
        j->vp[i] = _mm_castps_si128(r);
        ok &= in_range(r);
    }
    NEAREST_END;
    return ok;
}
#define CITY_FIRST(as_the_city) if (likely(!j->city_depth) || !(as_the_city))
#endif

/* world[] for the current object. 1: it is, bit for bit, the one of the object before (one draw in four). Else its axes may
 * still be (one in six): only what was read decides, so what is kept is what would be computed. */
static int world(job_t* j)
{
    __m128i turned = _mm_setzero_si128(), moved = turned;
    const __m128i xyz = xyz_mask();
    for (int i = 0; i < 3; i++) {
        const __m128i row = _mm_loadu_si128((const __m128i*)(j->placed + 16 * i)), d = _mm_xor_si128(row, j->from_placed[i]);
        const __m128i l = _mm_loadu_si128((const __m128i*)(j->local + 16 * i));
        turned = _mm_or_si128(turned, _mm_or_si128(_mm_and_si128(d, xyz), _mm_xor_si128(l, j->from_local[i])));
        moved = _mm_or_si128(moved, d);
        j->from_local[i] = l;
        j->from_placed[i] = row;
    }
    const __m128i l = _mm_loadu_si128((const __m128i*)(j->local + 48));
    moved = _mm_or_si128(moved, _mm_xor_si128(l, j->from_local[3]));
    j->from_local[3] = l;
    const int same_origin = !memcmp(j->from_origin, j->geom + 0x28, 12);
    memcpy(j->from_origin, j->geom + 0x28, 12);
    if (!j->have_world || !_mm_testz_si128(turned, turned)) {
        j->have_world = j->axes_new = 1;
        CITY_FIRST(city_axes(j)) axes(j);
    } else if (same_origin && _mm_testz_si128(moved, moved)) return 1;
    CITY_FIRST(city_place(j)) place(j);
    return 0;
}

/* view-projection x world, in the same two parts. The world's w column is 0 0 0 1: no product for it. */
INLINE void viewproj_axes_run(int S, spu_spec_acc* acc, job_t* j, const __m128i* world)
{
    const __m128i c0 = inq(j, IN_VIEWPROJ), c1 = inq(j, IN_VIEWPROJ + 16), c2 = inq(j, IN_VIEWPROJ + 32);
    for (int i = 0; i < 3; i++) {
        const __m128i m = world[i];
        j->vp[i] = sum3(S, acc, c0, SPLAT(m, 0), c1, SPLAT(m, 1), c2, SPLAT(m, 2));
    }
}
RUN(viewproj_axes, (job_t* j, const __m128i* world), (j, world))
INLINE void viewproj_place_run(int S, spu_spec_acc* acc, job_t* j, const __m128i* world)
{
    const __m128i m = world[3];
    j->vp[3] = FA(inq(j, IN_VIEWPROJ + 48),
                  sum3(S, acc, inq(j, IN_VIEWPROJ), SPLAT(m, 0), inq(j, IN_VIEWPROJ + 16), SPLAT(m, 1),
                       inq(j, IN_VIEWPROJ + 32), SPLAT(m, 2)));
}
RUN(viewproj_place, (job_t* j, const __m128i* world), (j, world))

INLINE const __m128i* viewproj(job_t* j)
{
    if (!j->vp_axes_ok) { CITY_FIRST(city_viewproj(j, 0, 3)) viewproj_axes(j, j->world); j->vp_axes_ok = 1; }
    if (!j->vp_place_ok) { CITY_FIRST(city_viewproj(j, 3, 4)) viewproj_place(j, j->world); j->vp_place_ok = 1; }
    return j->vp;
}

/* z += 0.0015 w: the matrix of an object drawn a little behind its place */
INLINE void push_back_run(int S, spu_spec_acc* acc, const __m128i* m, __m128i* out)
{
    const __m128i k = _mm_setr_epi32(0, 0, 0x3AC49BA5, 0);
    for (int i = 0; i < 4; i++) out[i] = FMA(k, SPLAT(m[i], 3), m[i]);
}
RUN(push_back, (const __m128i* m, __m128i* out), (m, out))

/* The inverse of the world matrix: three columns (w = 0), and the translation (w = 1), which only the eye needs. */
INLINE void invert_run(int S, spu_spec_acc* acc, const __m128i* m, inverse_t* out)
{
    const __m128i a = m[0], b = m[1], c = m[2], zero = _mm_setzero_si128(), one = _mm_set1_epi32(F_ONE);
    const __m128i bc = FNMS(c, YZX(b), FM(b, YZX(c)));                      /* the cross products, z x y */
    const __m128i ab = FNMS(b, YZX(a), FM(a, YZX(b)));
    const __m128i ca = FNMS(a, YZX(c), FM(c, YZX(a)));
    const __m128i lo = _mm_unpacklo_epi32(bc, ab), lo2 = _mm_unpacklo_epi32(ca, zero);
    const __m128i hi = _mm_unpackhi_epi32(bc, ab), hi2 = _mm_unpackhi_epi32(ca, zero);
    out->r0 = _mm_unpackhi_epi32(lo, lo2); out->r1 = _mm_unpacklo_epi32(hi, hi2); out->r2 = _mm_unpacklo_epi32(lo, lo2);
    const __m128i p = _mm_and_si128(FM(YZX(ab), c), xyz_mask());
    const __m128i det = SPLAT(FA(FA(p, SPLAT(p, 1)), SPLAT(p, 2)), 0);
    const __m128i e = recip_estimate(det);
    out->scale = _mm_and_si128(FMA(FNMS(e, det, one), e, e), xyz_mask());
    out->c0 = FM(out->r0, out->scale);
    out->c1 = FM(out->r1, out->scale);
    out->c2 = FM(out->r2, out->scale);
}
RUN(invert, (const __m128i* m, inverse_t* out), (m, out))

INLINE void invert_place_run(int S, spu_spec_acc* acc, __m128i place, inverse_t* v)
{
    const __m128i d = _mm_xor_si128(place, _mm_set1_epi32(F_SIGN));
    v->t = FMA(FMA(v->r2, SPLAT(d, 2), FMA(v->r1, SPLAT(d, 1), FM(v->r0, SPLAT(d, 0)))), v->scale, w_one());
}
RUN(invert_place, (__m128i place, inverse_t* v), (place, v))

INLINE inverse_t* inverse(job_t* j)
{
    if (!j->inverse_ok) { invert(j->world, &j->inverse); j->inverse_ok = 1; }
    return &j->inverse;
}

#if LIST_PC && !LIST_OPS
/* A CHECK'S LIMITS. The city reaches 73,500 units and more from the world's origin. A place there with the camera beside it taken off is a
 * small number, and its last good digit is 0.008. So how far the two results may be apart goes by the largest term, not by what is left
 * (WWS_DC_SUM): with one limit for the whole city the check called 8,961 of 1,156,811 jobs wrong for that digit.
 *   summed         n rows at p were made from the object's place by factors whose sizes add up to `by`
 *   record_marks   the same for the matrix in an object's record
 *   sizes          of three columns that a place is multiplied by: the largest sum over a row */
static float sizes(__m128i a, __m128i b, __m128i c)
{
    const __m128 no_sign = _mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF));
    float v[4], most = 0;
    _mm_storeu_ps(v, _mm_add_ps(_mm_add_ps(_mm_and_ps(PS(a), no_sign), _mm_and_ps(PS(b), no_sign)), _mm_and_ps(PS(c), no_sign)));
    for (int i = 0; i < 4; i++) if (v[i] > most) most = v[i];
    return most;
}
static uint8_t sum_mark(const job_t* j, float by)
{
    const __m128i none = _mm_setzero_si128();
    float most = sizes(quad(j->local + 48), none, none), term[5];
    term[0] = sizes(inq(j, IN_CAMERA), none, none);
    for (int i = 0; i < 3; i++) term[1 + i] = sizes(PI(_mm_mul_ps(PS(quad(j->local + 16 * i)), PS(_mm_set1_epi32((int)be32(j->placed + 16 * i + 12))))), none, none);
    term[4] = sizes(_mm_and_si128(quad(j->geom + 0x28), xyz_mask()), none, none) * sizes(j->world[0], j->world[1], j->world[2]);
    for (int i = 0; i < 5; i++) if (term[i] > most) most = term[i];
    most *= by;
    uint32_t e = 0;
    while (e < 63 && most >= (float)(1ull << e)) e++;
    return (uint8_t)(WWS_DC_SUM + e);
}
static float view_sizes(const job_t* j) { return likely(!j->marks) ? 0 : sizes(inq(j, IN_VIEWPROJ), inq(j, IN_VIEWPROJ + 16), inq(j, IN_VIEWPROJ + 32)); }
#define summed(j, p, n, by) do { if (unlikely((j)->marks != NULL)) memset((j)->marks + ((p) - (j)->mem), sum_mark((j), (by)), (n) * 16u); } while (0)
#define record_marks(j, by) ((j)->rec_mark = likely(!(j)->marks) ? 0 : sum_mark((j), (by)))
#else
#define summed(j, p, n, by) ((void)(p))
#define record_marks(j, by) ((void)0)
#endif

/* The three light directions in the object's space, unit length; the first two scaled. A vector shorter than 1e-15
 * becomes 0. */
INLINE void lights_run(int S, spu_spec_acc* acc, job_t* j, const inverse_t* v, __m128i* out)
{
    __m128i l[3], p[3];
    for (int i = 0; i < 3; i++) {
        const __m128i d = inq(j, IN_LIGHTS + 16u * (uint32_t)i);
        l[i] = FMA(v->c2, SPLAT(d, 2), FMA(v->c1, SPLAT(d, 1), FM(v->c0, SPLAT(d, 0))));
        p[i] = FM(l[i], l[i]);
    }
    const __m128i zero = _mm_setzero_si128(), one = _mm_set1_epi32(F_ONE);
    const __m128i t0 = _mm_unpacklo_epi32(p[0], p[1]), t1 = _mm_unpacklo_epi32(p[2], zero);
    const __m128i t2 = _mm_unpackhi_epi32(p[0], p[1]), t3 = _mm_unpackhi_epi32(p[2], zero);
    const __m128i xx = _mm_unpacklo_epi64(t0, t1), yy = _mm_unpackhi_epi64(t0, t1), zz = _mm_unpacklo_epi64(t2, t3);
    const __m128i n = FA(FA(xx, yy), zz);                                   /* lane i = |l[i]|^2 */
    const __m128i ok = greater(n, _mm_set1_epi32(0x0DA2425F));
    /* (a lane that is not "ok", the unused fourth one above all, takes 1: its result is masked) */
    const __m128i s = _mm_blendv_epi8(one, n, ok);
    const __m128i e = rsqrt_estimate(s);
    const __m128i f = FMA(FNMS(s, FM(e, e), one), FM(e, _mm_set1_epi32(F_HALF)), e);
    const __m128i scale = _mm_set1_epi32((int)in32(j, IN_LIGHT_SCALE));
    out[0] = _mm_and_si128(FM(scale, _mm_and_si128(FM(l[0], SPLAT(f, 0)), SPLAT(ok, 0))), xyz_mask());
    out[1] = _mm_and_si128(FM(scale, _mm_and_si128(FM(l[1], SPLAT(f, 1)), SPLAT(ok, 1))), xyz_mask());
    out[2] = _mm_and_si128(_mm_and_si128(FM(l[2], SPLAT(f, 2)), SPLAT(ok, 2)), xyz_mask());
}
RUN(lights, (job_t* j, const inverse_t* v, __m128i* out), (j, v, out))

/* A point (the eye) in the object's space. */
INLINE void eye_run(int S, spu_spec_acc* acc, __m128i e, const inverse_t* v, __m128i* out)
{
    *out = FA(FMA(v->c2, SPLAT(e, 2), FMA(v->c1, SPLAT(e, 1), FM(v->c0, SPLAT(e, 0)))), v->t);
}
RUN(eye, (__m128i e, const inverse_t* v, __m128i* out), (e, v, out))

/* The geometry's box in the world: out[0] = min, out[1] = max. */
INLINE void box_run(int S, spu_spec_acc* acc, const uint8_t* geom, const __m128i* m, __m128i* out)
{
#define G(o) (int)be32(geom + (o))
    const __m128i lo = _mm_setr_epi32(G(0x10), G(0x14), G(0x18), G(0x18)), hi = _mm_setr_epi32(G(0x1C), G(0x20), G(0x24), G(0x24));
#undef G
    const __m128i abs = _mm_set1_epi32(0x7FFFFFFF);
    const __m128i mid = FM(FA(point(lo), point(hi)), _mm_set1_epi32(F_HALF)), ext = FS(hi, mid);
    const __m128i c = FA(FMA(m[2], SPLAT(mid, 2), FMA(m[1], SPLAT(mid, 1), FM(m[0], SPLAT(mid, 0)))), m[3]);
    const __m128i r = FMA(SPLAT(ext, 2), _mm_and_si128(m[2], abs),
                          FMA(SPLAT(ext, 0), _mm_and_si128(m[0], abs), FM(SPLAT(ext, 1), _mm_and_si128(m[1], abs))));
    out[0] = FS(c, r);
    out[1] = FA(c, r);
}
RUN(box, (const uint8_t* geom, const __m128i* m, __m128i* out), (geom, m, out))
INLINE int boxes_touch(const __m128i* a, const __m128i* b)
{
    return (_mm_movemask_ps(_mm_castsi128_ps(_mm_and_si128(greater(a[1], b[0]), greater(b[1], a[0])))) & 7) == 7;
}

/* Single numbers (all four lanes the same), a check per operation. */
typedef u128 num;
INLINE num n_bits(uint32_t v) { return spu__xs(_mm_set1_epi32((int)v)); }
INLINE uint32_t bits(num a) { return a._u32[0]; }
INLINE num n_int(int32_t v)  { return x_csflt(n_bits((uint32_t)v)); }
INLINE num n_uint(uint32_t v) { return x_cuflt(n_bits(v)); }
INLINE int32_t to_int(num a) { return (int32_t)bits(x_cflts(a)); }
INLINE num n_trunc(num a)    { return n_int(to_int(a)); }
INLINE num n_neg(num a)      { return n_bits(bits(a) ^ 0x80000000u); }
INLINE num n_mul(num a, num b) { return x_fm(a, b); }
INLINE num n_add(num a, num b) { return x_fa(a, b); }
INLINE num n_sub(num a, num b) { return x_fs(a, b); }
INLINE num n_mad(num a, num b, num c) { return x_fma(a, b, c); }     /* a * b + c */
INLINE num n_nms(num a, num b, num c) { return x_fnms(a, b, c); }    /* c - a * b */
INLINE int n_gt(num a, num b) { return bits(x_fcgt(a, b)) != 0; }
INLINE int is_zero(uint32_t f) { return !(f & 0x7F800000u); }
INLINE int same_float(uint32_t a, uint32_t b) { return a == b || (is_zero(a) && is_zero(b)); }
#if LIST_PC
INLINE num n_div(num a, num b) { return x_div(a, b); }
#else
static num n_div(num a, num b)
{
    const num r = x_recip(b), q = n_mul(a, r);
    return n_mad(n_nms(q, b, a), r, q);
}
#endif
#define ONE     n_bits(F_ONE)
#define HALF    n_bits(F_HALF)
#define PER_255 n_bits(0x3B808080)
#define PER_256 n_bits(0x3B800000)

/* ------------------------------------------------------------------------------------------------------------------ */
/* Materials                                                                                                          */
/* ------------------------------------------------------------------------------------------------------------------ */
/* The material's texture units: offset, format, address, control, filter, size, border; then its second size word. */
static void set_textures(job_t* j, at_t material)
{
    const uint32_t n = in32(j, IN_TEX_N);
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t unit = cl32(j, IN_TEX + i * 8);
        const at_t tex = material + cl32(j, IN_TEX + i * 8 + 4) * 44;
        registers_t r = registers(j, 2, 8);
        run(&r, unit * 32 + 0x1A00, 7);
        values(j, &r, tex + 4, 7);
        run(&r, unit * 4 + 0x1840, 1);
        values(j, &r, tex + 0x24, 1);
    }
}

/* The water's normal map, which job 200 writes anew in every picture (jobmod_0308a0f1346d.c): 64 x 64 texels of two 16-bit numbers,
 * swizzled. No other texture of a material is known to be like that; its address says nothing here. tex: the record's first word. */
INLINE int is_waves(const job_t* j, at_t tex) { return (rd32(j, tex + 4) >> 8 & 0x9F) == 0x95 && rd32(j, tex + 0x18) == 0x00400040; }
/* Does this material use it? */
static __attribute__((unused)) uint32_t has_waves(const job_t* j, at_t material)
{
    const uint32_t n = in32(j, IN_TEX_N);
    for (uint32_t i = 0; i < n; i++) if (is_waves(j, material + cl32(j, IN_TEX + i * 8 + 4) * 44 + 4)) return 1 | TITLE_STENCIL_SLIDES;
    return 1;
}

/* One unit in full (animations that change the texture). */
static void set_texture_full(job_t* j, uint32_t unit, at_t tex)
{
    registers_t r = registers(j, 4, 11);
    run(&r, unit * 32 + 0x1A00, 8);
    values(j, &r, tex, 8);
    run(&r, unit * 4 + 0x1840, 1);
    values(j, &r, tex + 0x20, 1);
    run(&r, unit * 4 + 0xB00, 1);
    values(j, &r, tex + 0x24, 1);
    run(&r, unit * 4 + 0x1D00, 1);
    values(j, &r, tex + 0x28, 1);
}

/* The first n floats at a and b, compared as the SPU compares them. */
INLINE int same_floats(const job_t* j, at_t a, at_t b, int n)
{
    if (!memcmp(host(j, a), host(j, b), 4u * (uint32_t)n)) return 1;
    for (int i = 0; i < n; i++) if (!same_float(rd32(j, a + 4u * (uint32_t)i), rd32(j, b + 4u * (uint32_t)i))) return 0;
    return 1;
}

/* A fragment program constant: into every place of the table that use list `which` names (halves of a word swapped,
 * as the GPU wants them in fragment programs). Its words from `known` on are whatever lay behind the number. */
static void patch_fragment(job_t* j, uint32_t which, __m128i v, uint32_t known)
{
    if (!has_program(j) || unlikely(!use_known(which))) return;
    const uint32_t uses = in32(j, IN_FP_USES + 0x18 + which * 4) & ~1u;
    if (unlikely(!uses_known(uses))) return;
    const at_t list = in_at(j, IN_FP_USES) + uses;
    const uint32_t n = uses_n(j, uses, rd16(j, list));
#if LIST_OPS
    if (likely(patch_rows(j, list, n, v))) return;
#endif
    uint8_t* const table = program_table(j);
    v = _mm_shuffle_epi8(v, _mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14));
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t at = rd8(j, list + 3 + i * 2) * 16u;
        _mm_storeu_si128((__m128i*)(table + at), v);
        program_known(j, at, known);
    }
}

INLINE __m128i four(const job_t* j, at_t a) { return _mm_setr_epi32((int)rd32(j, a), (int)rd32(j, a + 4), (int)rd32(j, a + 8), (int)rd32(j, a + 12)); }

/* The material's constants; before = the material the GPU has (0: none), whose equal ones are left out. Is the fragment
 * program another one now? */
static int set_constants(job_t* j, at_t material, at_t before)
{
    const uint32_t n = in32(j, IN_CONST_N), base = in32(j, IN_MAT_TEX_N) * 44 + 4;
    int patched = 0;
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t e = IN_CONST + i * 12, type = cl32(j, e), reg = cl32(j, e + 4), off = base + cl32(j, e + 8) * 4;
        const at_t v = material + off, w = before ? before + off : before;
        switch (type) {
        case 0: case 1: case 2: case 3:                         /* a vector, of which 1 to 4 numbers count */
            if (before && same_floats(j, v, w, (int)type + 1)) break;
            put_words(j, constants(j, reg, 1), 0, v, 4);
            break;
        case 4: {                                               /* two rows of a 2x2 texture matrix */
            if (before && same_floats(j, v, w, 4)) break;
            const __m128i m = four(j, v), z1 = _mm_setr_epi32(0, F_ONE, 0, F_ONE);
            const __m128i r0 = _mm_unpacklo_epi64(m, z1), r1 = _mm_unpackhi_epi64(m, z1);
            keep_ls(j, 0x12500, r0); keep_ls(j, 0x12510, r1);
            uint8_t* const p = constants(j, reg, 2);
            put_vec(p, 0, r0); put_vec(p, 1, r1);
            break;
        }
        case 5: {                                               /* a 3x3 matrix */
            const __m128i r0 = point(four(j, v)), r1 = point(four(j, v + 12)), r2 = point(four(j, v + 24));
            keep_ls(j, 0x124D0, r0); keep_ls(j, 0x124E0, r1); keep_ls(j, 0x124F0, r2);
            uint8_t* const p = constants(j, reg, 3);
            put_vec(p, 0, r0); put_vec(p, 1, r1); put_vec(p, 2, r2);
            break;
        }
        case 6: case 7: case 8: case 9:                         /* the same for the fragment program */
            if (before && same_floats(j, v, w, (int)type - 5)) break;
            patch_fragment(j, reg, four(j, v), in_material(j, v));
            patched = 1;
            break;
        case 11: {
            const __m128i r0 = point(four(j, v)), r1 = point(four(j, v + 12)), r2 = point(four(j, v + 24));
            keep_ls(j, 0x124A0, r0); keep_ls(j, 0x124B0, r1); keep_ls(j, 0x124C0, r2);
            patch_fragment(j, reg, r0, 4); patch_fragment(j, reg + 1, r1, 4); patch_fragment(j, reg + 2, r2, 4);
            patched = 1;
            break;
        }
        default: break;
        }
    }
    return patched;
}

/* How far a scroll has come at time t that moves by `step` at `speed`, then rests for `rest`, and so on. */
static num stepped(num t, num rest, num step, num speed)
{
    const num period = n_add(n_div(step, speed), rest);
    const int32_t k = to_int(n_div(t, period));
    const num at_rest = n_mul(step, n_int(k));
    const num moving = x_fms(speed, t, n_mul(n_int((int32_t)((uint32_t)k + 1u)), n_mul(speed, rest)));
    return n_gt(moving, at_rest) ? moving : at_rest;
}

/* The same in u and v by turns: v waits while u moves. */
static void stepped_uv(num t, num rest, num step_u, num speed_u, num step_v, num speed_v, num* u, num* v)
{
    const num turn_u = n_add(n_div(step_u, speed_u), rest), turn_v = n_add(n_div(step_v, speed_v), rest);
    const num round = n_add(turn_u, turn_v);
    const int32_t k = to_int(n_div(t, round));
    const num k0 = n_int(k), k1 = n_int((int32_t)((uint32_t)k + 1u));
    const num began = n_mul(round, k0);
    const int u_moves = n_gt(n_add(turn_u, began), t);                      /* t is before u's turn ends */
    if (u_moves || !n_gt(n_mul(round, k1), t)) *u = stepped(n_nms(turn_v, k0, t), rest, step_u, speed_u);
    else                                       *u = n_mul(step_u, k1);
    if (n_gt(began, t) || !u_moves)            *v = stepped(n_nms(turn_u, k1, t), rest, step_v, speed_v);
    else                                       *v = n_mul(step_v, k0);
}

/* A scrolling texture: speeds, "objects start apart" flag, rest, steps -> u, v without their whole parts. */
static void scroll(job_t* j, uint32_t speed_u, uint32_t speed_v, uint32_t flags, uint32_t rest, uint32_t step_u, uint32_t step_v, num* out_u, num* out_v)
{
    const uint32_t seed = j->object[1];
    const num time = n_bits(in32(j, IN_TIME)), zero = n_bits(0), r = n_bits(rest), su = n_bits(step_u), sv = n_bits(step_v);
    const int neg_u = n_gt(zero, n_bits(speed_u)), neg_v = n_gt(zero, n_bits(speed_v));
    const num au = n_bits(neg_u ? speed_u ^ 0x80000000u : speed_u), av = n_bits(neg_v ? speed_v ^ 0x80000000u : speed_v);
    const int still_u = is_zero(bits(au)), still_v = is_zero(bits(av));
    const num seed_u = (flags & 1) ? n_mul(n_int((int32_t)seed), PER_256) : zero;
    const num seed_v = (flags & 1) ? n_mul(n_int((int32_t)(seed * 16 + (seed >> 4))), PER_256) : zero;
    const num off_u = still_u ? zero : n_div(n_mul(seed_u, n_add(r, n_div(ONE, au))), su);
    const num off_v = still_v ? zero : n_div(n_mul(seed_v, n_add(r, n_div(ONE, av))), sv);
    const num tu = n_add(off_u, time), tv = n_add(off_v, time);
    num u = zero, v = zero;
    if (is_zero(rest)) { u = n_mul(au, tu); v = n_mul(av, tv); }
    else if (still_u) v = stepped(tv, r, sv, av);
    else if (still_v) u = stepped(tu, r, su, au);
    else stepped_uv(n_add(off_v, tu), r, su, au, sv, av, &u, &v);
    if (neg_u) u = n_neg(u);
    if (neg_v) v = n_neg(v);
    *out_u = n_sub(u, n_trunc(u));
    *out_v = n_sub(v, n_trunc(v));
}

/* sin and cos of x: the quadrant, then the usual two polynomials. */
static void sin_cos(num x, num* s, num* c)
{
    const num q = n_mul(x, n_bits(0x3F22F983));                             /* 2 / pi */
    const int32_t n = to_int(n_add(q, n_bits((bits(q) & 0x80000000u) | F_HALF)));
    const num nf = n_int(n);
    const num r = n_nms(nf, n_bits(0x33A22168), n_nms(nf, n_bits(0x3FC90FD9), x)), r2 = n_mul(r, r);
    const num ps = n_mad(n_mad(n_mad(r2, n_bits(0xB94C8C6D), n_bits(0x3C088342)), r2, n_bits(0xBE2AAAA1)), n_mul(r2, r), r);
    const num pc = n_mad(n_mad(n_mad(r2, n_bits(0xBAB24992), n_bits(0x3D2AA035)), r2, n_bits(0xBEFFFFDF)), r2, ONE);
    const uint32_t k = (uint32_t)n & 3, k1 = k + 1;
    *s = (k & 1) ? pc : ps;
    if (k & 2) *s = n_neg(*s);
    *c = (k1 & 1) ? pc : ps;
    if (k1 & 2) *c = n_neg(*c);
}

INLINE void put_num(uint8_t* p, uint32_t i, num v) { put(p, i, bits(v)); }

/* The cell of a sheet of cols x rows that belongs to the object's frame: its corner. */
static void sheet_cell(job_t* j, uint32_t cols, uint32_t rows, num* u, num* v)
{
    const int32_t frame = divide(j, (int32_t)j->object[1], (int32_t)(cols * rows)).r;
    const quot_t cell = divide(j, frame, (int32_t)cols);
    *u = n_div(n_int(cell.r), n_int((int32_t)cols));
    *v = n_div(n_int(cell.q), n_int((int32_t)rows));
}

/* The material's animations. Their parameters follow the constants, one after the other. */
static void set_animations(job_t* j, at_t material)
{
    const int32_t n = in_reg(j, IN_ANIM_N);
    const uint32_t size = be32(j->object + 4) & 15;                         /* the texture's size class: 1, 2, 4, 8 */
    at_t at = material + in32(j, IN_MAT_TEX_N) * 44 + in32(j, IN_MAT_WORDS) * 4 + 4;
#define P(i) rd32(j, a + 4 * (i))
    for (int32_t i = 0; i < n; i++) {
        const at_t a = at;
        switch (cl32(j, IN_ANIM + 4u * (uint32_t)i)) {
        case 0: {                                               /* scroll */
            at += 0x18;
            if (in_reg(j, IN_REG_A) == -1) break;
            num u, v;
            scroll(j, P(0), P(1), P(2), P(3), P(4), P(5), &u, &v);
            uint8_t* const p = constants(j, in32(j, IN_REG_A), 1);
            put_num(p, 0, u); put_num(p, 1, v); put(p, 2, 0); put(p, 3, 0);
            break;
        }
        case 1: {                                               /* scroll in whole steps of a grid */
            at += 0x20;
            if (in_reg(j, IN_REG_A) == -1) break;
            const num cu = n_div(ONE, n_bits(P(6))), cv = n_div(ONE, n_bits(P(7)));
            num u, v;
            scroll(j, bits(n_mul(cu, n_bits(P(0)))), bits(n_mul(cv, n_bits(P(1)))), P(2), P(3), P(4), P(5), &u, &v);
            v = n_mul(cv, n_trunc(n_div(n_mad(cv, HALF, v), cv)));
            u = n_mul(cu, n_trunc(n_div(n_mad(cu, HALF, u), cu)));
            uint8_t* const p = constants(j, in32(j, IN_REG_A), 1);
            put_num(p, 0, u); put_num(p, 1, v); put(p, 2, 0); put(p, 3, 0);
            break;
        }
        case 2: {                                               /* scroll without rests */
            at += 0xC;
            if (in_reg(j, IN_REG_A) == -1) break;
            num u, v;
            scroll(j, P(0), P(1), P(2), 0, F_ONE, F_ONE, &u, &v);
            uint8_t* const p = constants(j, in32(j, IN_REG_A), 1);
            put_num(p, 0, u); put_num(p, 1, v); put(p, 2, 0); put(p, 3, 0);
            break;
        }
        case 3: {                                               /* swing, pulse, shift: {amplitude, frequency} each */
            at += 0x18;
            if (in_reg(j, IN_REG_A) == -1) break;
            const num t = n_mul(n_bits(in32(j, IN_TIME)), n_bits(0x40C90FDA));
            num s, c, unused;
            sin_cos(n_mul(t, n_bits(P(5))), &s, &unused);
            const num shift = n_mul(n_bits(P(4)), s);
            sin_cos(n_mul(t, n_bits(P(3))), &s, &unused);
            const num zoom = n_mad(n_bits(P(2)), s, ONE);
            sin_cos(n_mul(t, n_bits(P(1))), &s, &unused);
            sin_cos(n_mul(n_bits(P(0)), s), &s, &c);
            const num zc = n_mul(zoom, c), zs = n_mul(zoom, s), zns = n_mul(zoom, n_neg(s));
            uint8_t* const p = constants(j, in32(j, IN_REG_A), 2);
            put_num(p, 0, zc); put_num(p, 1, zns); put_num(p, 2, shift); put(p, 3, 0);
            put_num(p, 4, zs); put_num(p, 5, zc);  put_num(p, 6, shift); put(p, 7, 0);
            break;
        }
        case 4: {                                               /* a texture of the game's */
            at += 4;
            if (in_reg(j, IN_UNIT_B) < 0) break;
            const uint32_t which = P(0);
            if (unlikely(j->waves) && swap_known(which) && is_waves(j, in_at(j, IN_SWAP_TEX + which * 44))) j->waves |= TITLE_STENCIL_SLIDES;
            if (j->swapped == which) break;
            j->swapped = which;
            if (swap_known(which)) set_texture_full(j, in32(j, IN_UNIT_B), in_at(j, IN_SWAP_TEX + which * 44));
            break;
        }
        case 5: {                                               /* the object's cell of a sheet */
            at += 8;
            if (in_reg(j, IN_REG_FRAME) < 0) break;
            num u, v;
            sheet_cell(j, P(0), P(1), &u, &v);
            uint8_t* const p = constants(j, in32(j, IN_REG_FRAME), 1);
            put_num(p, 0, u); put_num(p, 1, v); put_num(p, 2, v); put_num(p, 3, v);
            break;
        }
        case 6: {                                               /* the instance's three lights, weighted, 0..1 */
            at += 0xC;
            if (in_reg(j, IN_REG_LIGHT) < 0) break;
            u128 sum = n_bits(0);
            for (uint32_t k = 0; k < 3; k++) {
                int32_t rgb; memcpy(&rgb, j->instance + 0xC + 4 * k, 4);
                const u128 c = x_cuflt(spu__xs(_mm_and_si128(_mm_cvtepu8_epi32(_mm_cvtsi32_si128(rgb)), xyz_mask())));
                const u128 s = x_fms(x_fm(c, PER_255), n_bits(0x40800000), n_bits(0x40000000));
                const u128 m = spu__xs(_mm_and_si128(spu__xl(s), xyz_mask())), f = n_bits(P(k));
                sum = k ? x_fma(f, m, sum) : x_fm(f, m);
            }
            __m128i v = spu__xl(sum);
            v = _mm_blendv_epi8(v, _mm_set1_epi32(F_ONE), greater(v, _mm_set1_epi32(F_ONE)));
            v = _mm_and_si128(v, greater(v, _mm_setzero_si128()));
            put_vec(constants(j, in32(j, IN_REG_LIGHT), 1), 0, v);
            break;
        }
        case 7: {                                               /* a sheet played by the object's own clock */
            at += 0x10;
            if (in_reg(j, IN_REG_A) < 0) break;
            const num p0 = n_bits(P(0)), p1 = n_bits(P(1)), cols = n_bits(P(2)), rows = n_bits(P(3));
            const num own = n_mul(n_uint(j->object[1]), PER_255);
            const num speed = n_mad(own, n_sub(p1, p0), p0);
            const int32_t cell = to_int(n_mad(own, n_mul(cols, rows), n_mul(speed, n_bits(in32(j, IN_BLEND)))));
            const int32_t nc = to_int(cols), nr = to_int(rows);
            const int32_t frame = divide(j, cell, (int32_t)((uint32_t)nc * (uint32_t)nr)).r;
            const num u = n_div(n_int(divide(j, frame, nc).r), cols), v = n_div(n_int(divide(j, frame, nr).q), rows);
            uint8_t* const p = constants(j, in32(j, IN_REG_A), 1);
            put_num(p, 0, u); put_num(p, 1, v); put(p, 2, 0); put(p, 3, 0);
            break;
        }
        case 8: {                                               /* a colour: white, the game's fade, the game's colour */
            at += 4;
            if (in_reg(j, IN_REG_D) < 0) break;
            const uint32_t kind = P(0);
            uint32_t rgba = 0xFFFFFFFFu;
            if (kind == 1) {
                const uint32_t f = bits(x_cfltu(n_mad(n_bits(in32(j, IN_FADE)), n_bits(0x437F0000), HALF))) & 255;
                rgba = f << 24 | f << 16 | f << 8 | (rgba & 255);
            } else if (kind == 2) rgba = in32(j, IN_COLOUR);
            const __m128i b = _mm_setr_epi32((int)(rgba >> 24), (int)(rgba >> 16 & 255), (int)(rgba >> 8 & 255), (int)(rgba & 255));
            put_vec(constants(j, in32(j, IN_REG_D), 1), 0, spu__xl(x_fm(x_cuflt(spu__xs(b)), PER_255)));
            break;
        }
        case 9: {                                               /* a sheet's cell, and the cell's size with a border */
            at += 0x20;
            if (in_reg(j, IN_REG_FRAME) < 0) break;
            num u, v;
            sheet_cell(j, P(0), P(1), &u, &v);
            uint8_t* p = constants(j, in32(j, IN_REG_FRAME), 1);
            put_num(p, 0, u); put_num(p, 1, v); put_num(p, 2, v); put_num(p, 3, v);
            if (in_reg(j, IN_REG_D) < 0) break;
            const num w = n_div(ONE, n_int((int32_t)P(2)));
            const uint32_t k = size == 1 ? 4 : size == 2 ? 5 : size == 4 ? 6 : size == 8 ? 7 : 0;
            const num h = n_div(k ? n_mul(n_int((int32_t)P(k)), w) : n_bits(0), n_int((int32_t)P(1)));
            const int same = P(2) == P(3);
            p = constants(j, in32(j, IN_REG_D), 1);
            put_num(p, 0, w); put_num(p, 1, h); put_num(p, 2, same ? w : ONE); put_num(p, 3, same ? h : n_bits(0));
            break;
        }
        case 10: {                                              /* two maps of the size class, three units */
            at += 4;
            if (in_reg(j, IN_REG_A) < 0 || unlikely(!size_class_known(P(0)))) break;
            const at_t tex = material + 4 + (P(0) + (size == 8 ? 6 : size == 4 ? 3 : 0)) * 44;
            set_texture_full(j, in32(j, IN_REG_A), tex);
            set_texture_full(j, in32(j, IN_UNIT_B), tex + 44);
            set_texture_full(j, in32(j, IN_REG_D), tex + 88);
            break;
        }
        default: break;
        }
    }
#undef P
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Objects                                                                                                            */
/* ------------------------------------------------------------------------------------------------------------------ */
/* The vertex layout's commands, once for the job. The SPU code always writes six; the words past the count stay behind the
 * next commands, where only a recording sees them. */
static void vertex_layout(job_t* j)
{
    const uint8_t* const decl = host(j, in_at(j, IN_DECL));
    j->attr_bytes = decl[0] * 8u;
    j->attr_n = in_place(j) ? decl[0] : 6;
    for (uint32_t i = 0; i < 6; i++) {
        j->attr_cmd[i] = (decl[1 + i] * 4u + 0x1680) | 0x40000;
        j->attr_stream[i] = 0x38 + decl[7 + i] * 8u;
        j->attr_offset[i] = decl[13 + i];
    }
}

/* The vertex streams, if they are not the ones the GPU has. */
static void put_streams(job_t* j)
{
    const uint8_t* const g = j->geom;
    const uint32_t s0 = be32(g + 0x38), s1 = be32(g + 0x40), s2 = be32(g + 0x48);
    if (j->streams[0] == s0 && j->streams[1] == s1 && j->streams[2] == s2) return;
#if LIST_OPS
    registers_t r = registers(j, j->attr_n, j->attr_n);
    for (uint32_t i = 0; i < j->attr_n; i++) {
        run(&r, j->attr_cmd[i] & 0x1FFC, 1);
        value(j, &r, j->attr_offset[i] + be32(g + j->attr_stream[i]));
    }
#else
    uint8_t* const p = reserve(j, 12);
    for (uint32_t i = 0; i < j->attr_n; i++) {
        put(p, i * 2, j->attr_cmd[i]);
        put(p, i * 2 + 1, j->attr_offset[i] + be32(g + j->attr_stream[i]));
    }
    j->cur += j->attr_bytes;
#endif
    j->streams[0] = s0; j->streams[1] = s1; j->streams[2] = s2;
}

#if LIST_OPS
static void draw_triangles(job_t* j)
{
    const uint32_t indices = be16(j->geom + 4) * 3;
    put_streams(j);
    if (indices) draw_op(j, 0, indices);
}
#else
/* The indexed draw in batches of up to 256 indices; the caller fills in the batches at what comes back. */
INLINE uint8_t* begin_draw(job_t* j, uint32_t batches)
{
    const uint32_t ib = be32(j->geom + 0x50);
    uint8_t* const p = reserve(j, batches + 8);
    put(p, 0, 0x8181C);                         /* the index array and its type */
    put(p, 1, ib & 0x7FFFFFFF);
    put(p, 2, (ib >> 31) | 16);
    put(p, 3, 0x41808);                         /* begin: triangles */
    put(p, 4, 5);
    put(p, 5, (batches << 18) | 0x40001824);
    put(p, 6 + batches, 0x41808);               /* end */
    put(p, 7 + batches, 0);
    j->cur += batches * 4 + 32;
    return p + 24;
}

/* Streams and all of the object's triangles. Returns the main memory address of the draw's commands. */
static uint32_t draw_triangles(job_t* j)
{
    put_streams(j);
    const uint32_t indices = be16(j->geom + 4) * 3, batches = (indices + 255) >> 8;
    if (indices) {
        uint8_t* const p = begin_draw(j, batches);
        const uint32_t full = indices >> 8, rest = indices & 255;
        for (uint32_t i = 0; i < full; i++) put(p, i, 0xFF000000u + i * 256);
        if (rest) put(p, full, ((rest << 24) - 0x1000000u) | (full * 256));
    }
    return j->block_ea + (j->cur - batches * 4 - 32) - block_at(j);
}

/* The object's record in main memory, for whoever asked (byte 0 of the object): its matrix on the screen, its streams,
 * indices and the address of its draw. The hidden parts job reads them (jobmod_8be4e1baa334.c). */
static void write_record(job_t* j, uint32_t draw_ea)
{
    const uint32_t kind = j->object[0];
    const uint32_t g0 = be32(j->geom + 0x60), g1 = be32(j->geom + 0x64);
    const uint32_t m0 = g0 & be32(j->instance + 0x18), m1 = g1 & be32(j->instance + 0x1C);
    const uint32_t partly = (kind & 16) && !(m0 == g0 && m1 == g1);         /* some of its parts are hidden */
    const uint32_t why = (partly ? 2 : 0) | (kind >> 3 & 1);
    if (!why) return;
    uint8_t* const rec = record_room(j);
    const __m128i* const vp = viewproj(j);
    for (uint32_t i = 0; i < 4; i++) put_vec(rec, i, vp[i]);
    record_marks(j, view_sizes(j));
    put(rec, 16, m0);
    put(rec, 17, m1);
    put(rec, 18, in32(j, IN_PASS));
    put(rec, 19, in32(j, IN_PASS + 4));
    put(rec, 20, be32(j->geom + 0x4C));
    put(rec, 21, be32(j->geom + j->attr_stream[0] - 4) + j->attr_offset[0]);
    put(rec, 22, be32(j->geom + 0x58));
    put(rec, 23, draw_ea);
    const uint32_t scale = in32(j, IN_LIGHT_SCALE);
    const uint32_t lit = !(scale >> 31) && !is_zero(scale);
    put(rec, 24, (be16(j->geom + 4) * 3) << 16 | (be32(j->geom + 0x54) & 0xFFFF));
    put(rec, 25, in32(j, IN_REC_BYTES) >> 16 << 16 | lit << 8 | why);
    /* (its last two words are not written: what lies there is what the room held) */
    const uint32_t ea = atomic_add(j, in32(j, IN_REC_COUNTER), 112);
    if (ea + 112 > in32(j, IN_REC_LIMIT) || !ea) return;
    send_record(j, ea);
}
#endif

/* The current object's matrix. Is it (x y z of its rows) the one the GPU has? If not, it is from now on. What was read decides first
 * (world); only when it is not the same, the result's bits do, and those are not the PS3's in the last digit: it may send a matrix that
 * is left out here, or leave out one that is sent. Either is right to that digit, and the draw is there in any case (draw_check.h). */
static int new_matrix(job_t* j)
{
    if (world(j)) return 0;
    __m128i m[4], eq = _mm_set1_epi32(-1);
    for (int i = 0; i < 4; i++) {
        m[i] = spu__xflush(j->world[i]);
        eq = _mm_and_si128(eq, _mm_cmpeq_epi32(m[i], j->matrix[i]));
    }
    if ((_mm_movemask_ps(_mm_castsi128_ps(eq)) & 7) == 7) return 0;
    memcpy(j->matrix, m, sizeof m);
    j->vp_place_ok = 0;
    if (j->axes_new) j->vp_axes_ok = j->inverse_ok = j->lights_ok = j->axes_new = 0;
#if LIST_OPS
    uint64_t h = 0;
    for (int i = 0; i < 4; i++) {
        h = (h ^ (uint64_t)_mm_cvtsi128_si64(m[i])) * 0x9E3779B97F4A7C15ull;
        h = (h ^ h >> 32 ^ (uint32_t)_mm_extract_epi32(m[i], 2)) * 0xFF51AFD7ED558CCDull;
        h ^= h >> 29;
    }
    j->ops->place = (uint32_t)(h >> 32) | 1;
#endif
    return 1;
}

static void put_lights(job_t* j)
{
    if (!j->lights_ok) { lights(j, inverse(j), j->light); j->lights_ok = 1; }
    uint8_t* const p = constants(j, in32(j, IN_REG_LIGHTS), 3);
    put_vec(p, 0, j->light[0]); put_vec(p, 1, j->light[1]); put_vec(p, 2, j->light[2]);
}

static void finish_object(job_t* j)
{
#if LIST_PC
    if (unlikely(j->object[0] & 16) && draw_visible(j)) return;
#endif
#if LIST_OPS
    draw_triangles(j);                          /* (no records: nothing is done to a list afterwards) */
    j->draws++;
    j->triangles += be16(j->geom + 4);
#else
    const uint32_t ea = draw_triangles(j);
    j->draws++;
    j->triangles += be16(j->geom + 4);
    if (j->object[0] & 24) write_record(j, ea);
#endif
}

/* WHAT MOVED since the last picture is told to the draw engine while something there wants motion vectors (title_camera.h, "THINGS
 * THAT MOVE"): a command behind the object's draw, which draws nothing. What an object's matrix is made of is remembered as one
 * number, eight objects a cache line; all draw list jobs share it. Two that write the same line at once can lose an entry: that
 * object has the camera's vectors for a picture. An entry: the object's name 24 bits, the picture 8, the matrix 32. */
enum { MOVED_LINES = 2048 };
extern uint64_t draw_moved[MOVED_LINES][8];                 /* (jobmod_e8de8458194f.c) */
extern uint64_t draw_picture[4];                            /* by camera: the game's number of its last picture, and ours */

/* Are things whose texture moves to be marked at all? */
static int slides_wanted(void)
{
    static volatile int s_on;                               /* 0 not asked yet, 1 off, 2 on */
    int on = __atomic_load_n(&s_on, __ATOMIC_RELAXED);
    if (unlikely(!on)) {
        const char* e = getenv("PS3_PC_MOVING_TEX");
        while (e && (*e == '0' || *e == '.')) e++;
        on = e && *e >= '1' && *e <= '9' ? 2 : 1;           /* a number above 0 */
        __atomic_store_n(&s_on, on, __ATOMIC_RELAXED);
    }
    return on == 2;
}
/* Does this class move a texture by the clock: the animations 0 to 3 and 7 (set_animations). A class is all of a job, so it is asked once. */
static uint32_t slides(const job_t* j)
{
    if (in_reg(j, IN_REG_A) < 0) return 0;
    const int32_t n = in_reg(j, IN_ANIM_N);
    for (int32_t i = 0; i < n && i < (IN_DECL - IN_ANIM) / 4; i++) {
        const uint32_t kind = in32(j, IN_ANIM + 4u * (uint32_t)i);
        if (kind <= 3 || kind == 7) return TITLE_STENCIL_SLIDES;
    }
    return 0;
}

/* The big picture's camera only (+0x2C2: the view is in the game's list of pictures) */
static void ask_movers(job_t* j)
{
    const pc_city_host* const h = pc_city_host_table();
    const uint32_t camera = in32(j, IN_PASS), number = in32(j, IN_PASS + 4);
    j->movers = j->slides = j->waves = 0;
    if (likely(!h || h->size < offsetof(pc_city_host, movers) + sizeof h->movers || !h->movers || !*h->movers)) return;
    if (!spu_native_ea_ok(camera & ~15u, 0x2D0) || !(be32(vm_base + camera + 0x284) & 1) || vm_base[camera + 0x2C2] != 1) return;
    uint64_t* const at = &draw_picture[camera >> 7 & 3];
    uint64_t was = __atomic_load_n(at, __ATOMIC_RELAXED);
    if ((uint32_t)was != number) {                          /* the first job of a picture */
        const uint64_t now = ((was >> 32) + 1) << 32 | number;
        if (__atomic_compare_exchange_n(at, &was, now, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) was = now;
    }
    j->movers = 1 + (uint32_t)(was >> 32 & 255);
    if (slides_wanted()) { j->slides = slides(j); j->waves = 1; }
}
/* was, now: the numbers of the last picture's matrix and of this one's */
static int has_moved(const job_t* j, uint32_t name, uint32_t* was, uint32_t* is)
{
    uint64_t h = 0x9E3779B97F4A7C15ull, w[14];
    memcpy(w, j->placed, 48);
    memcpy(w + 6, j->local, 64);
    for (int i = 0; i < 14; i++) { h = (h ^ w[i]) * 0xBF58476D1CE4E5B9ull; h ^= h >> 29; }
    const uint32_t picture = j->movers - 1, mixed = (name >> 2) * 0x9E3779B1u;
    uint64_t* const line = draw_moved[mixed >> 21];
    const uint64_t tag = (name >> 2 ^ in32(j, IN_PASS) >> 4) & 0xFFFFFFu, now = tag << 40 | (uint64_t)picture << 32 | (uint32_t)h;
    uint32_t at = 0, age = 0;
    for (uint32_t i = 0; i < 8; i++) {
        const uint64_t e = __atomic_load_n(&line[i], __ATOMIC_RELAXED);
        if (e == now) return 0;                             /* another of its materials was here already */
        const uint32_t old = picture - (uint32_t)(e >> 32) & 255;
        if (e >> 40 == tag && e) {
            __atomic_store_n(&line[i], now, __ATOMIC_RELAXED);
            *was = (uint32_t)e; *is = (uint32_t)h;
            return old == 1 && (uint32_t)e != (uint32_t)h;
        }
        if (!e || old > age) { at = i; age = e ? old : 256; }
    }
    __atomic_store_n(&line[at], now, __ATOMIC_RELAXED);
    return 0;
}
static __attribute__((noinline)) void tell_moved(job_t* j, uint32_t name)
{
    uint32_t was, is;
    if (!has_moved(j, name, &was, &is)) return;
#if LIST_OPS
    if (j->ops->moved_n == MOVED_MAX) return;               /* (it has the camera's vectors) */
    uint8_t* const p = (uint8_t*)j->ops->moved[j->ops->moved_n++] - 8;      /* as behind the command's two words */
#else
    uint8_t* const p = reserve(j, 1 + TMOV_WORDS);
    put(p, 0, TMOV_WORDS << 18 | 0x100); put(p, 1, TMOV_TOKEN);
#endif
    put(p, 2, name);
    for (uint32_t i = 0; i < 4; i++) {
        uint32_t v[4];
        _mm_storeu_si128((__m128i*)v, j->world[i]);
        for (uint32_t k = 0; k < 3; k++) put(p, 3 + 3 * i + k, v[k]);
    }
    for (uint32_t k = 0; k < 3; k++) put(p, 15 + k, in32(j, IN_CAMERA + 4 * k));
    for (uint32_t k = 0; k < 6; k++) put(p, 18 + k, be32(j->geom + 0x10 + 4 * k));
    put(p, 24, was); put(p, 25, is);
#if !LIST_OPS
    j->cur += 4 * (1 + TMOV_WORDS);
#endif
}

/* An object of a pass that needs its matrix, and at most the lights (0xB2C8). */
static void draw_plain(job_t* j)
{
    if (new_matrix(j)) {
        const __m128i* m = viewproj(j);
        __m128i back[4];
        if (in32(j, IN_FLAGS) & j->object[0] & 32) { push_back(m, back); m = back; }
        uint8_t* const p = constants(j, in32(j, IN_REG_VIEWPROJ), 4);
        for (uint32_t i = 0; i < 4; i++) put_vec(p, i, m[i]);
        summed(j, p, 4, view_sizes(j));
        if (in_reg(j, IN_REG_LIGHTS) >= 0) put_lights(j);
    }
    finish_object(j);
}

#if !LIST_OPS                                   /* (such a pass stays with the commands) */
/* Passes that read what they draw: when an object's box touches the last one's, the GPU has to finish first. */
static void barrier(job_t* j)
{
    __m128i b[2];
    box(j->geom, j->world, b);
    if (boxes_touch(b, j->box)) {
        uint8_t* p = reserve(j, 2);
        put(p, 0, 0x40110); put(p, 1, 0);
        j->cur += 8;
        p = reserve(j, 2);
        put(p, 0, 0x41FD8); put(p, 1, 1);
        j->cur += 8;
        j->barriers++;
    }
    j->box[0] = b[0];
    j->box[1] = b[1];
}
#endif

/* One number for the vertex program. The SPU code sends the three words its stack holds after it along. */
static void put_single(job_t* j, uint32_t reg, num v)
{
    uint8_t* const p = constants(j, reg, 1);
    put_num(p, 0, v);
    leftover(j, p, 1, 3);
}

/* The stencil test, front and back: how it compares, with what, which bits */
static void stencil_test(job_t* j, uint32_t test, uint32_t ref, uint32_t mask)
{
    registers_t r = registers(j, 2, 6);
    run(&r, 0x330, 3);
    value(j, &r, test); value(j, &r, ref); value(j, &r, mask);
    run(&r, 0x350, 3);
    value(j, &r, test); value(j, &r, ref); value(j, &r, mask);
}

/* An object of a pass with everything (0x9838). */
static void draw_full(job_t* j)
{
    const uint8_t* const object = j->object;
    if (new_matrix(j)) {
        if (in_reg(j, IN_REG_WORLD) >= 0) {
            uint8_t* const p = constants(j, in32(j, IN_REG_WORLD), 4);
            for (uint32_t i = 0; i < 4; i++) put_vec(p, i, j->world[i]);
            summed(j, p, 4, 1.0f);
        }
        if (in_reg(j, IN_REG_VIEWPROJ) >= 0) {
            const __m128i* const m = viewproj(j);
            uint8_t* const p = constants(j, in32(j, IN_REG_VIEWPROJ), 4);
            for (uint32_t i = 0; i < 4; i++) put_vec(p, i, m[i]);
            summed(j, p, 4, view_sizes(j));
        }
        if (in_reg(j, IN_REG_INVERSE) >= 0) {               /* the rotation's part, as rows */
            const inverse_t* const v = inverse(j);
            const __m128i a = _mm_unpacklo_epi32(v->c0, v->c2), b = _mm_unpacklo_epi32(v->c1, _mm_setzero_si128());
            const __m128i c = _mm_unpackhi_epi32(v->c0, v->c2), d = _mm_unpackhi_epi32(v->c1, _mm_setzero_si128());
            uint8_t* const p = constants(j, in32(j, IN_REG_INVERSE), 3);
            put_vec(p, 0, _mm_unpacklo_epi32(a, b));
            put_vec(p, 1, _mm_unpackhi_epi32(a, b));
            put_vec(p, 2, _mm_unpacklo_epi32(c, d));
        }
        if (in_reg(j, IN_REG_EYE) >= 0) {
            inverse_t* const v = inverse(j);
            __m128i e;
            invert_place(j->world[3], v);
            eye(inq(j, IN_EYE), v, &e);
            uint8_t* const p = constants(j, in32(j, IN_REG_EYE), 1);
            put_vec(p, 0, e);
            summed(j, p, 1, sizes(v->c0, v->c1, v->c2));
        }
        if (in_reg(j, IN_REG_LIGHTS) >= 0) put_lights(j);
    }
#if !LIST_OPS
    if (in8(j, IN_BARRIERS)) barrier(j);
#endif
    if (in_reg(j, IN_REG_LEVEL) >= 0)
        put_single(j, in32(j, IN_REG_LEVEL), n_mul(n_int((int32_t)(object[3] & 31)), n_bits(0x3D042108)));
    if (in_reg(j, IN_REG_COLOURS) >= 0) {                   /* three packed colours, -2..2 */
        uint8_t* const p = constants(j, in32(j, IN_REG_COLOURS), 3);
        for (uint32_t i = 0; i < 3; i++) {
            int32_t rgb; memcpy(&rgb, object + 0x14 + 4 * i, 4);
            const u128 c = x_cuflt(spu__xs(_mm_and_si128(_mm_cvtepu8_epi32(_mm_cvtsi32_si128(rgb)), xyz_mask())));
            const u128 s = x_fms(x_fm(c, PER_255), n_bits(0x40800000), n_bits(0x40000000));
            put_vec(p, i, _mm_and_si128(spu__xl(s), xyz_mask()));
        }
    }
    if (in_reg(j, IN_REG_GLOSS) >= 0)
        put_single(j, in32(j, IN_REG_GLOSS), n_mul(n_int((int32_t)object[2]), n_bits(0x3C800000)));
    if (in_reg(j, IN_REG_FRAME2) >= 0)
        put_vec(constants(j, in32(j, IN_REG_FRAME2), 1), 0, spu__xl(n_mul(n_int((int32_t)object[1]), PER_256)));
    if (in_reg(j, IN_REG_SHEET) >= 0) {                     /* the instance's cell of the sheet: corner and size */
        const uint32_t cols = in32(j, IN_SHEET), rows = in32(j, IN_SHEET + 4), cells = cols * rows;
        if (unlikely(!cells || !cols)) halt(j);
        const uint32_t cell = cells ? be32(j->instance + 8) % cells : 0;
        const num du = n_div(ONE, n_int((int32_t)cols)), dv = n_div(ONE, n_int((int32_t)rows));
        uint8_t* const p = constants(j, in32(j, IN_REG_SHEET), 1);
        put_num(p, 0, n_mul(du, n_uint(cols ? cell % cols : 0)));
        put_num(p, 1, n_mul(dv, n_uint(cols ? cell / cols : 0)));
        put_num(p, 2, du);
        put_num(p, 3, dv);
        if (in_reg(j, IN_REG_SHEET2) >= 0) {
            uint8_t* const q = constants(j, in32(j, IN_REG_SHEET2), 1);
            put(q, 0, in32(j, IN_SHEET + 8));
            put(q, 1, be32(j->instance + 4));
            put(q, 2, 0); put(q, 3, 0);
        }
    }
    if (in32(j, IN_FLAGS) & 7) {                            /* the object's stencil value, front and back */
        const uint32_t ref = (object[0] & 7) | ((j->slides | j->waves) & TITLE_STENCIL_SLIDES);
        if (j->stencil != ref) {
            stencil_test(j, 519, ref, 255);
            j->stencil = ref;
        }
    }
    finish_object(j);
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Lamps                                                                                                              */
/* ------------------------------------------------------------------------------------------------------------------ */
/* The third kind of pass (0xC2F8). A lamp is an object whose volume is drawn over the finished depth and normals
 * (docs/LIGHTS.md). Its instance says what it is:
 *   byte 0 hidden, byte 1 the stencil's use, 2 half[3] colour, 8 half: scale of the radii, 0xC inner and 0x10 outer radius (a
 *   box: 0xC half[3], its size), 0x14 a number for the program, 0x18 the cone's cosine, 0x1C its shadow map's near plane.
 * Its values go to the vertex program, or into a copy of the whole fragment program, one copy a lamp: the class says which.
 *
 * What costs here is not the arithmetic: every lamp is somewhere else in main memory (list, object, instance, geometry, two
 * matrices), and so is the place of its program. So in the game the lamps are taken LAMPS_AHEAD at a time: all of them are
 * asked for first, then looked at (which are seen at all, and their distances), then written. The memory for their programs
 * is taken in one go, and what follows from the camera alone is worked out once a job. */
enum { LAMPS_AHEAD = 16 };

typedef struct lamp_t {
    __m128i world[4];
    __m128i colour;                             /* with the distance taken off; 0: nothing of the lamp is left */
    uint8_t object[32];
    uint8_t instance[48];                       /* its slot in local store, and what lies behind it: some vectors reach over the end */
    const uint8_t* geom;
    int mine, visible;
    uint8_t geom_copy[112];                     /* when it cannot stay in main memory */
} lamp_t;

struct lamps_t {
    int ready, front, bounds, always;           /* always: every lamp has a fragment program of its own */
    __m128i far, fade;                          /* where lamps end, 1 / the stretch they fade out on */
    __m128i zx, zy, zz, zw;                     /* a place's z before the camera; */
    __m128i pz, pw, qz, qw, nearest, farthest;  /* the projection's z and w: q + p * z */
    __m128i eye[2];                             /* the box around the eye that the near plane fits in */
    __m128i unproject[4];                       /* view-projection, inverted: rows */
};

#define TURN1(v) _mm_shuffle_epi32((v), 0x39)   /* y z w x */
#define TURN2(v) _mm_shuffle_epi32((v), 0x4E)   /* z w x y */
#define TURN3(v) _mm_shuffle_epi32((v), 0x93)   /* w x y z */
#define SIGNS(a, b, c, d) _mm_setr_epi32((a) ? F_SIGN : 0, (b) ? F_SIGN : 0, (c) ? F_SIGN : 0, (d) ? F_SIGN : 0)
#define F_ONE_UP 0x3F800001                     /* the next number after 1 */

/* 1 / v: the estimate and one step */
INLINE __m128i recip(int S, spu_spec_acc* acc, __m128i v)
{
    const __m128i e = recip_estimate(v);
    return FMA(FNMS(e, v, _mm_set1_epi32(F_ONE)), e, e);
}

/* The inverse of any 4x4 (0x11340): a = rows, out = rows. */
INLINE void invert4_run(int S, spu_spec_acc* acc, const __m128i* a, __m128i* out)
{
    const __m128i a0 = TURN1(a[0]), a1 = TURN1(a[1]), a2 = TURN1(a[2]), a3 = TURN1(a[3]);
    const __m128i b0 = TURN2(a[0]), b1 = TURN2(a[1]), b2 = TURN2(a[2]), b3 = TURN2(a[3]);
    const __m128i c0 = TURN3(a[0]), c1 = TURN3(a[1]), c2 = TURN3(a[2]), c3 = TURN3(a[3]);
    const __m128i v1 = FM(a2, a[3]), v2 = FM(a2, b3), v3 = FM(a2, c3);
    const __m128i v4 = FM(a0, a[1]), v5 = FM(a0, b1), v6 = FM(a0, c1);
    const __m128i v7 = FS(TURN1(v2), TURN2(v1)), v8 = FS(TURN2(v3), v3), v9 = FS(v2, TURN1(v1));
    const __m128i v10 = FS(TURN1(v5), TURN2(v4)), v12 = FS(TURN2(v6), v6), v14 = FS(v5, TURN1(v4));
    const __m128i m0 = FMA(c1, v9, FMA(b1, v8, FM(v7, a1)));
    const __m128i m1 = FMA(v9, c0, FMA(b0, v8, FM(a0, v7)));
    const __m128i m2 = FMA(v14, c3, FMA(b3, v12, FM(a3, v10)));
    const __m128i m3 = FMA(v14, c2, FMA(b2, v12, FM(a2, v10)));
    const __m128i p = FM(m0, a[0]), s = FA(p, TURN2(p));
    const __m128i r = recip(S, acc, SPLAT(FS(s, SPLAT(s, 1)), 0));
    const __m128i odd = SIGNS(0, 1, 0, 1), even = SIGNS(1, 0, 1, 0);
    const __m128i x = FM(r, _mm_xor_si128(m0, odd)), y = FM(r, _mm_xor_si128(m1, even));
    const __m128i z = FM(r, _mm_xor_si128(m2, odd)), w = FM(r, _mm_xor_si128(m3, even));
    const __m128i t0 = _mm_unpacklo_epi32(x, y), t1 = _mm_unpacklo_epi32(z, w), t2 = _mm_unpackhi_epi32(x, y), t3 = _mm_unpackhi_epi32(z, w);
    out[0] = _mm_unpacklo_epi64(t0, t1); out[1] = _mm_unpackhi_epi64(t0, t1);
    out[2] = _mm_unpacklo_epi64(t2, t3); out[3] = _mm_unpackhi_epi64(t2, t3);
}
RUN(invert4, (const __m128i* a, __m128i* out), (a, out))

/* What only depends on the camera. */
INLINE void fade_range_run(int S, spu_spec_acc* acc, const job_t* j, lamps_t* a)
{
    a->far = _mm_set1_epi32((int)in32(j, IN_LAMP_FAR));
    a->fade = recip(S, acc, FS(a->far, _mm_set1_epi32((int)in32(j, IN_LAMP_NEAR))));
}
RUN(fade_range, (const job_t* j, lamps_t* a), (j, a))

INLINE void view_run(int S, spu_spec_acc* acc, const job_t* j, lamps_t* a, const __m128i* unproject)
{
    /* view-projection x the inverse projection, of which only the z column is wanted */
    __m128i z[4];
    for (uint32_t i = 0; i < 4; i++) {
        const __m128i m = inq(j, IN_VIEWPROJ + 16 * i);
        z[i] = FMA(unproject[3], SPLAT(m, 3), FMA(unproject[2], SPLAT(m, 2), FMA(unproject[1], SPLAT(m, 1), FM(unproject[0], SPLAT(m, 0)))));
    }
    a->zx = SPLAT(z[0], 2); a->zy = SPLAT(z[1], 2); a->zz = SPLAT(z[2], 2); a->zw = SPLAT(z[3], 2);
    const __m128i eye = inq(j, IN_EYE), size = _mm_set1_epi32((int)in32(j, IN_EYE_SIZE));
    a->eye[0] = FS(eye, size);
    a->eye[1] = FA(eye, size);
}
RUN(view, (const job_t* j, lamps_t* a, const __m128i* unproject), (j, a, unproject))

static void rows(const job_t* j, uint32_t off, __m128i* m) { for (uint32_t i = 0; i < 4; i++) m[i] = inq(j, off + 16 * i); }

INLINE int lamp_has(const job_t* j, uint32_t reg) { return in_reg(j, reg) >= 0; }          /* a register, and the constant behind it */
INLINE int lamp_uses(const job_t* j, uint32_t reg) { return lamp_has(j, reg) || lamp_has(j, reg + 4); }
/* Does every lamp of the job write into its fragment program? */
static int lamps_patch(const job_t* j)
{
    static const uint16_t either[] = { IN_LAMP_PLACE, IN_LAMP_CONE, IN_LAMP_BOX };
    if (!lamp_has(j, IN_BEAM_FROM_CONE) && lamp_has(j, IN_LAMP_COLOUR_FP)) return 1;
    for (uint32_t i = 0; i < 3; i++) if (!lamp_has(j, either[i]) && lamp_has(j, either[i] + 4u)) return 1;
    return lamp_has(j, IN_LAMP_SHADOW_FP);
}

INLINE int is_lamps(const job_t* j) { return !in8(j, IN_KIND_A) && in8(j, IN_KIND_C); }

static void lamps_begin(job_t* j, lamps_t* a)
{
    a->ready = 0;
    a->front = in8(j, IN_LAMP_FRONT) != 0;
    a->bounds = !a->front && lamp_uses(j, IN_LAMP_PLACE);
    a->always = lamps_patch(j);
    fade_range(j, a);
    j->lamps = a;
}

/* The rest of it, for the first lamp that is drawn. */
static __attribute__((noinline)) void lamps_view(job_t* j, lamps_t* a)
{
    __m128i m[4], inv[4];
    a->ready = 1;
    if (!a->front) {
        rows(j, IN_PROJ, m);
        a->pz = SPLAT(m[2], 2); a->pw = SPLAT(m[2], 3); a->qz = SPLAT(m[3], 2); a->qw = SPLAT(m[3], 3);
        a->nearest = _mm_set1_epi32((int)in32(j, IN_NEAR));
        a->farthest = _mm_set1_epi32((int)in32(j, IN_FAR));
        if (a->bounds) invert4(m, inv); else for (int i = 0; i < 4; i++) inv[i] = _mm_setzero_si128();
        view(j, a, inv);
    }
    if (lamp_uses(j, IN_LAMP_SHADOW)) { rows(j, IN_VIEWPROJ, m); invert4(m, a->unproject); }
}

/* Half floats, as the SPU code widens them: no special case for the largest exponent; a tiny one stays a tiny number, which
 * counts as zero. */
INLINE __m128i widen(__m128i h)
{
    const __m128i m = _mm_slli_epi32(_mm_and_si128(h, _mm_set1_epi32(0x7FFF)), 13), e = _mm_and_si128(m, _mm_set1_epi32(0x0F800000));
    const __m128i up = _mm_and_si128(_mm_cmpgt_epi32(e, _mm_setzero_si128()), _mm_set1_epi32(0x38000000));
    return _mm_or_si128(_mm_add_epi32(m, up), _mm_slli_epi32(_mm_and_si128(h, _mm_set1_epi32(0x8000)), 16));
}
INLINE __m128i half3(const uint8_t* p)
{
    return widen(_mm_shuffle_epi8(_mm_loadl_epi64((const __m128i*)p), _mm_setr_epi8(1, 0, -1, -1, 3, 2, -1, -1, 5, 4, -1, -1, -1, -1, -1, -1)));
}

/* The colours of four lamps at their distances: they fade out between two distances. The SPU code does it lamp by lamp; the
 * lanes know nothing of each other, so the bits are the same. */
INLINE void fade_run(int S, spu_spec_acc* acc, const lamps_t* a, lamp_t* l)
{
    const __m128i one = _mm_set1_epi32(F_ONE);
    const __m128i t0 = _mm_unpacklo_epi32(l[0].world[3], l[1].world[3]), t1 = _mm_unpacklo_epi32(l[2].world[3], l[3].world[3]);
    const __m128i t2 = _mm_unpackhi_epi32(l[0].world[3], l[1].world[3]), t3 = _mm_unpackhi_epi32(l[2].world[3], l[3].world[3]);
    const __m128i x = _mm_unpacklo_epi64(t0, t1), y = _mm_unpackhi_epi64(t0, t1), z = _mm_unpacklo_epi64(t2, t3);
    const __m128i n = FA(FA(FM(x, x), FM(y, y)), FM(z, z)), e = rsqrt_estimate(n);
    const __m128i f = FMA(FNMS(n, FM(e, e), one), FM(e, _mm_set1_epi32(F_HALF)), e);
    const __m128i away = _mm_and_si128(FM(f, n), greater(n, _mm_set1_epi32(0x00800000)));
    __m128i k = FM(a->fade, FS(a->far, away));
    k = _mm_blendv_epi8(k, one, greater(k, one));
    k = _mm_and_si128(k, greater(k, _mm_setzero_si128()));
    l[0].colour = FM(half3(l[0].instance + 2), SPLAT(k, 0));
    l[1].colour = FM(half3(l[1].instance + 2), SPLAT(k, 1));
    l[2].colour = FM(half3(l[2].instance + 2), SPLAT(k, 2));
    l[3].colour = FM(half3(l[3].instance + 2), SPLAT(k, 3));
}
RUN(fade, (const lamps_t* a, lamp_t* l), (a, l))
INLINE int lamp_shines(const lamp_t* l) { return (_mm_movemask_ps(_mm_castsi128_ps(_mm_cmpeq_epi32(l->colour, _mm_setzero_si128()))) & 7) != 7; }

static void keep_geometry(job_t* j, struct lamp_t* l);       /* l->geom may be a place that the next lamp's goes to */

/* A lamp's matrix from j->geom, j->placed, j->local. */
static void place_lamp(job_t* j, lamp_t* l)
{
    world(j);
    for (int i = 0; i < 4; i++) l->world[i] = j->world[i];
    l->geom = j->geom;
    keep_geometry(j, l);
}

/* The way a cone lamp shines, and its second axis: at unit length. */
INLINE void lamp_axes_run(int S, spu_spec_acc* acc, const lamp_t* l, __m128i* dir, __m128i* up)
{
    const __m128i a = l->world[2], b = l->world[1], p = FM(a, a), q = FM(b, b);
    const __m128i lo = _mm_unpacklo_epi32(p, q), hi = _mm_unpackhi_epi32(p, q);
    const __m128i n = FA(FA(lo, _mm_unpackhi_epi64(lo, lo)), hi), e = rsqrt_estimate(n);
    const __m128i f = FMA(FNMS(n, FM(e, e), _mm_set1_epi32(F_ONE)), FM(e, _mm_set1_epi32(F_HALF)), e);
    *dir = FM(_mm_xor_si128(a, _mm_set1_epi32(F_SIGN)), SPLAT(f, 0));
    *up = FM(b, SPLAT(f, 1));
}
RUN(lamp_axes, (const lamp_t* l, __m128i* dir, __m128i* up), (l, dir, up))

/* {1 / (outer - inner radius), outer radius x 3}, and the depths between which the lamp can reach anything. */
INLINE void lamp_reach_run(int S, spu_spec_acc* acc, const lamps_t* a, const lamp_t* l, __m128i* reach, __m128i* depth)
{
    const __m128i one = _mm_set1_epi32(F_ONE), half = _mm_set1_epi32(F_HALF);
    __m128i r = _mm_shuffle_epi32(quad(l->instance + 0xC), 0x54);               /* inner, outer, outer, outer */
    if (!a->front) r = FM(r, widen(_mm_set1_epi32((int)be16(l->instance + 8))));
    const __m128i outer = SPLAT(r, 1), wide = FS(outer, SPLAT(r, 0));
    const __m128i d = _mm_blendv_epi8(wide, one, greater(one, wide));
    const __m128i e = recip_estimate(d), q = FM(one, e);
    *reach = _mm_blend_epi16(r, FMA(FNMS(q, d, one), e, q), 3);
    if (!a->bounds) return;
    const __m128i t = l->world[3];
    const __m128i zc = FA(FMA(a->zz, SPLAT(t, 2), FMA(a->zy, SPLAT(t, 1), FM(a->zx, SPLAT(t, 0)))), a->zw);
    __m128i z = _mm_unpacklo_epi32(FS(zc, outer), FA(zc, outer));               /* the near end, the far end */
    const __m128i before = greater(a->nearest, z);
    z = _mm_blendv_epi8(z, a->farthest, greater(z, a->farthest));
    z = _mm_blendv_epi8(z, a->nearest, before);
    const __m128i pz = FA(a->qz, FM(a->pz, z)), pw = FA(a->qw, FM(a->pw, z));
    const __m128i s = FMA(recip(S, acc, pw), FM(pz, half), half);
    const __m128i lo = _mm_andnot_si128(greater(_mm_setzero_si128(), s), s), hi = _mm_blendv_epi8(one, s, greater(one, s));
    *depth = _mm_blend_epi16(lo, hi, 0xCC);
}
RUN(lamp_reach, (const lamps_t* a, const lamp_t* l, __m128i* reach, __m128i* depth), (a, l, reach, depth))

/* The tangent of the angle whose cosine is c. */
INLINE __m128i tangent(int S, spu_spec_acc* acc, __m128i c)
{
    const __m128i one = _mm_set1_epi32(F_ONE), d = FNMS(c, c, one);
    const __m128i e = rsqrt_estimate(d), s = FM(e, d);
    return FM(recip(S, acc, c), FMA(FNMS(e, s, _mm_set1_epi32(F_ONE_UP)), FM(s, _mm_set1_epi32(F_HALF)), s));
}

/* The way from the picture to the shadow map of a cone lamp (0xDF38, 0xBDB0): the inverse view-projection, the inverse of the
 * lamp's matrix, the lamp's own projection, and that from -1..1 to 0..1. The SPU code multiplies all of it out; the zeros and
 * ones in the factors are left out here, which changes no bit (a zero is always +0, and a product with 1 is exact). */
INLINE void lamp_shadow_run(int S, spu_spec_acc* acc, const lamps_t* a, const lamp_t* l, __m128i* out)
{
    const __m128i one = _mm_set1_epi32(F_ONE), c = splat32(l->instance + 0x18), outer = splat32(l->instance + 0x10);
    const __m128i tan = tangent(S, acc, c);
    const __m128i least = FM(outer, _mm_set1_epi32(0x3CA3D70A)), asked = FM(splat32(l->instance + 0x1C), c);
    const __m128i near = _mm_blendv_epi8(least, asked, greater(asked, least));
    const __m128i cot = recip(S, acc, tan);
    const __m128i len = FS(outer, near), sum = FA(outer, near), prod = FM(near, FM(outer, _mm_set1_epi32((int)0xC0000000)));
    const __m128i e = recip_estimate(len), q0 = FM(sum, e), q1 = FM(prod, e);
    const __m128i pz = FMA(FNMS(q0, len, sum), e, q0), pw = FMA(FNMS(q1, len, prod), e, q1);
    const __m128i xyz = xyz_mask();
    const __m128i m[4] = { _mm_and_si128(l->world[0], xyz), _mm_and_si128(l->world[1], xyz), _mm_and_si128(l->world[2], xyz), l->world[3] };
    __m128i in[4], h[4], r[4];
    invert4_run(S, acc, m, in);
    const __m128i scale = _mm_blend_epi16(_mm_unpacklo_epi64(cot, pz), one, 0xC0), shift = _mm_and_si128(pw, _mm_setr_epi32(0, 0, -1, 0));
    const __m128i twice = _mm_setr_epi32(F_ONE, F_ONE, F_ONE, 0x40000000);
    for (int i = 0; i < 4; i++) {
        const __m128i v = _mm_xor_si128(_mm_shuffle_epi32(in[i], 0xA4), SIGNS(0, 0, 1, 1));         /* x, y, -z, -z */
        const __m128i p = FMA(shift, SPLAT(in[i], 3), FM(scale, v));
        h[i] = FMA(twice, SPLAT(p, 3), _mm_and_si128(_mm_xor_si128(p, SIGNS(0, 1, 0, 0)), xyz));
    }
    for (int i = 0; i < 4; i++) {
        const __m128i p = a->unproject[i];
        r[i] = FMA(h[3], SPLAT(p, 3), FMA(h[2], SPLAT(p, 2), FMA(h[1], SPLAT(p, 1), FM(h[0], SPLAT(p, 0)))));
    }
    out[0] = r[0];
    out[1] = r[1];
    out[2] = FM(r[2], _mm_set1_epi32(0x40000000));
    out[3] = FS(r[3], r[2]);
}
RUN(lamp_shadow, (const lamps_t* a, const lamp_t* l, __m128i* out), (a, l, out))

/* Four columns (the fourth one a place) -> three rows. */
INLINE void three_rows(__m128i a, __m128i b, __m128i c, __m128i t, __m128i* out)
{
    const __m128i t0 = _mm_unpacklo_epi32(a, b), t1 = _mm_unpacklo_epi32(c, t);
    out[0] = _mm_unpacklo_epi64(t0, t1);
    out[1] = _mm_unpackhi_epi64(t0, t1);
    out[2] = _mm_unpacklo_epi64(_mm_unpackhi_epi32(a, b), _mm_unpackhi_epi32(c, t));
}

/* A box lamp (0xCEA8): from the world into its box, 0..1 in each direction, and back; three rows each. */
INLINE void lamp_box_run(int S, spu_spec_acc* acc, const lamp_t* l, __m128i* to, __m128i* from)
{
    const __m128i xyz = xyz_mask(), least = _mm_setr_epi32(0x3A83126E, 0x3A83126E, 0x3A83126E, F_HALF);
    const __m128i size = half3(l->instance + 0xC);
    const __m128i s = FM(recip(S, acc, _mm_blendv_epi8(least, size, greater(size, least))), _mm_set1_epi32(F_HALF));
    inverse_t v;
    __m128i m[4];
    invert_run(S, acc, l->world, &v);
    invert_place_run(S, acc, l->world[3], &v);
    m[0] = _mm_and_si128(FM(s, v.c0), xyz);
    m[1] = _mm_and_si128(FM(s, v.c1), xyz);
    m[2] = _mm_and_si128(FM(s, v.c2), xyz);
    m[3] = FA(_mm_and_si128(FM(s, v.t), xyz), _mm_setr_epi32(F_HALF, F_HALF, F_HALF, F_ONE));
    three_rows(m[0], m[1], m[2], m[3], to);
    invert_run(S, acc, m, &v);
    invert_place_run(S, acc, m[3], &v);
    three_rows(v.c0, v.c1, v.c2, v.t, from);
}
RUN(lamp_box, (const lamp_t* l, __m128i* to, __m128i* from), (l, to, from))

/* One register. */
INLINE void set_register(job_t* j, uint32_t reg, uint32_t v)
{
    registers_t r = registers(j, 1, 1);
    run(&r, reg, 1);
    value(j, &r, v);
}
INLINE void constant(job_t* j, uint32_t reg, __m128i v) { put_vec(constants(j, in32(j, reg), 1), 0, v); }
INLINE void constants3(job_t* j, uint32_t reg, const __m128i* v)
{
    uint8_t* const p = constants(j, in32(j, reg), 3);
    put_vec(p, 0, v[0]); put_vec(p, 1, v[1]); put_vec(p, 2, v[2]);
}
INLINE uint8_t* constants4(job_t* j, uint32_t reg, const __m128i* v)
{
    uint8_t* const p = constants(j, in32(j, reg), 4);
    put_vec(p, 0, v[0]); put_vec(p, 1, v[1]); put_vec(p, 2, v[2]); put_vec(p, 3, v[3]);
    return p;
}
INLINE void patch(job_t* j, uint32_t which, __m128i v) { patch_fragment(j, in32(j, which), v, 4); }
/* The same with words of the instance that reach over its end: the ones from `known` on. */
INLINE void constant_n(job_t* j, uint32_t reg, __m128i v, uint32_t known)
{
    uint8_t* const p = constants(j, in32(j, reg), 1);
    put_vec(p, 0, v);
    unknown_words(j, p, known, 4 - known);
}
INLINE void patch_n(job_t* j, uint32_t which, __m128i v, uint32_t known) { patch_fragment(j, in32(j, which), v, known); }
static void patches(job_t* j, uint32_t which, const __m128i* v, uint32_t n) { for (uint32_t i = 0; i < n; i++) patch_fragment(j, in32(j, which) + i, v[i], 4); }

/* The angle of (x, y), as the SPU code works it out (0xD2A8). */
static num angle_of(num x, num y)
{
    const num up = n_bits(F_ONE_UP), zero = n_bits(0);
    const num e = x_recip(x), q = n_mul(y, e), r = n_mad(n_nms(x, e, up), q, q);
    const int big = bits(x_fcmgt(r, ONE)) != 0;
    num a = r, b = r;
    if (big) {                                                              /* more than 45 degrees: the other way round */
        const num e2 = x_recip(r);
        a = n_neg(n_mad(n_nms(r, e2, up), e2, e2));
        b = n_bits((bits(r) & 0x80000000u) | 0x3FC90FDA);
    }
    const num a2 = n_mul(a, a), a4 = n_mul(a2, a2), a3 = n_mul(a2, a), a9 = n_mul(n_mul(a4, a4), a);
    b = n_add(a, big ? b : zero);
    const num lo = n_mad(n_mad(n_mad(a2, n_bits(0xBE117FC7), n_bits(0x3E4CBBE5)), a2, n_bits(0xBEAAAA6C)), a3, b);
    const num hi = n_mad(n_mad(n_mad(n_mad(a2, n_bits(0x3B3BD74A), n_bits(0xBC846E02)), a2, n_bits(0x3D2FC1FE)), a2, n_bits(0xBD9A3174)), a2, n_bits(0x3DDA3D83));
    const num v = n_mad(hi, a9, lo);
    return n_gt(zero, x) ? n_add(n_bits(n_gt(zero, y) ? 0xC0490FDA : 0x40490FDA), v) : v;
}

/* How much of a beam the fog takes: a curve over the depth in it, 0..1. */
static num fog_curve(const job_t* j, at_t curve, num v)
{
    const num one = ONE, zero = n_bits(0);
    num r = n_mul(one, n_bits(rd32(j, curve)));
    r = n_add(n_add(r, n_mul(v, n_bits(rd32(j, curve + 4)))), n_mul(n_mul(v, v), n_bits(rd32(j, curve + 8))));
    if (n_gt(r, one)) r = one;
    return n_gt(r, zero) ? r : zero;
}
static num unit_range(num v)
{
    if (n_gt(v, ONE)) v = ONE;
    return n_gt(v, n_bits(0)) ? v : n_bits(0);
}
static num along(const job_t* j, at_t plane, __m128i t)
{
    const __m128i p = spu__xl(x_fm(spu__xs(t), spu__xs(rdq(j, plane))));
    return n_add(n_add(spu__xs(SPLAT(p, 0)), spu__xs(SPLAT(p, 1))), spu__xs(SPLAT(p, 2)));
}
/* The fog between two planes (0x11948) */
static num fog_plane(const job_t* j, __m128i t)
{
    const at_t f = in_at(j, IN_FOG);
    const num d = unit_range(n_mad(along(j, f, t), n_bits(rd32(j, f + 0x84)), n_bits(rd32(j, f + 0x80))));
    return fog_curve(j, f + 0x8C, n_mul(d, n_bits(rd32(j, f + 0x88))));
}
/* The fog with a sheet of densities over the view, four layers deep (0x117E0, 0x114B0) */
static num fog_sheet(const job_t* j, __m128i t)
{
    enum { S = 1 };
    spu_spec_acc* const acc = NULL;
    const at_t f = in_at(j, IN_FOG);
    const __m128i one = _mm_set1_epi32(F_ONE), half = _mm_set1_epi32(F_HALF);
    const __m128i at = FMA(rdq(j, f + 0x30), SPLAT(t, 2), FMA(rdq(j, f + 0x20), SPLAT(t, 1), FM(rdq(j, f + 0x10), SPLAT(t, 0))));
    const __m128i q = FM(recip(S, acc, SPLAT(at, 3)), at);
    num u = spu__xs(FMA(SPLAT(q, 0), half, half)), v = spu__xs(FMA(SPLAT(q, 1), _mm_set1_epi32((int)0xBF000000), half));
    if (n_gt(u, n_bits(0x3F7E0000))) u = n_bits(0x3F7E0000);
    if (!n_gt(u, n_bits(0x3C000000))) u = n_bits(0x3C000000);
    if (n_gt(v, n_bits(0x3F7C71C7))) v = n_bits(0x3F7C71C7);
    if (!n_gt(v, n_bits(0x3C638E38))) v = n_bits(0x3C638E38);
    const int32_t col = to_int(n_mul(u, n_bits(0x42800000))), row = to_int(n_mul(v, n_bits(0x42100000)));
    const uint32_t texel = in32(j, IN_FOG_SHEET + (uint32_t)(row * 64 + col) * 4);
    const __m128i b = _mm_setr_epi32((int)(texel >> 24), (int)(texel >> 16 & 255), (int)(texel >> 8 & 255), (int)(texel & 255));
    const __m128i layer = FM(spu__xl(x_cuflt(spu__xs(b))), spu__xl(PER_255));
    __m128i d = FM(FS(spu__xl(along(j, f, t)), rdq(j, f + 0x50)), rdq(j, f + 0x60));
    d = _mm_blendv_epi8(d, one, greater(d, one));
    d = FM(layer, _mm_and_si128(d, greater(d, _mm_setzero_si128())));
    const num sum = n_add(n_add(n_add(spu__xs(SPLAT(d, 0)), spu__xs(SPLAT(d, 1))), spu__xs(SPLAT(d, 2))), spu__xs(SPLAT(d, 3)));
    return fog_curve(j, f + 0x70, unit_range(sum));
}

/* A point in the lamp's own space */
INLINE void in_lamp_run(int S, spu_spec_acc* acc, const lamp_t* l, __m128i p, __m128i* out)
{
    inverse_t v;
    invert_run(S, acc, l->world, &v);
    invert_place_run(S, acc, l->world[3], &v);
    eye_run(S, acc, p, &v, out);
}
RUN(in_lamp, (const lamp_t* l, __m128i p, __m128i* out), (l, p, out))

/* The beam's cone at unit size (its angle's tangent and its length taken off), turned by -angle about its axis; the way
 * back; the viewer in it; a turn by the angle. s, c: the angle's sine and cosine. Those of -angle are -s and c to the bit:
 * every step of sin_cos() is the same for -x, and a zero is +0 here either way. */
INLINE void beam_run(int S, spu_spec_acc* acc, const lamp_t* l, __m128i at, int s, int c, __m128i* to, __m128i* from, __m128i* point_in, __m128i* turn)
{
    const __m128i one = _mm_set1_epi32(F_ONE), outer = splat32(l->instance + 0x10), cc = _mm_set1_epi32(c);
    const __m128i a = spu__xflush(_mm_setr_epi32(c, s, 0, 0)), b = spu__xflush(_mm_setr_epi32(s ^ F_SIGN, c, 0, 0));
    turn[0] = a;
    turn[1] = b;
    turn[2] = _mm_and_si128(FA(FS(one, cc), cc), _mm_setr_epi32(0, 0, -1, 0));
    const __m128i e = recip_estimate(outer), q = FM(one, e), length = FMA(FNMS(q, outer, one), e, q);
    const __m128i width = FM(recip(S, acc, tangent(S, acc, splat32(l->instance + 0x18))), length);
    to[0] = FM(spu__xflush(_mm_setr_epi32(c, s ^ F_SIGN, 0, 0)), width);
    to[1] = FM(spu__xflush(_mm_setr_epi32(s, c, 0, 0)), width);
    to[2] = FM(turn[2], length);
    inverse_t v;
    invert_run(S, acc, to, &v);
    three_rows(v.c0, v.c1, v.c2, _mm_setzero_si128(), from);
    *point_in = FA(FMA(to[2], SPLAT(at, 2), FMA(to[1], SPLAT(at, 1), FM(to[0], SPLAT(at, 0)))), w_one());
}
RUN(beam, (const lamp_t* l, __m128i at, int s, int c, __m128i* to, __m128i* from, __m128i* point_in, __m128i* turn),
    (l, at, s, c, to, from, point_in, turn))

/* The visible beam of a lamp (0xD2A8): a cone about its axis, turned to the viewer; and its colour, seen through the fog. */
static void put_beam(job_t* j, const lamp_t* l)
{
    enum { S = 1 };
    spu_spec_acc* const acc = NULL;
    __m128i at, to[3], from[3], point_in, turn[3], colour = l->colour;
    num s, c;
    in_lamp(l, inq(j, IN_POINT), &at);
    const num angle = angle_of(spu__xs(SPLAT(at, 0)), spu__xs(SPLAT(at, 1)));
    sin_cos(angle, &s, &c);
    beam(l, at, (int)bits(s), (int)bits(c), to, from, &point_in, turn);
    constants3(j, IN_BEAM_FROM_CONE, to);
    constants3(j, IN_BEAM_TO_CONE, from);
    constant(j, IN_BEAM_POINT, point_in);
    constant(j, IN_BEAM_ANGLE, _mm_and_si128(spu__xl(angle), _mm_setr_epi32(-1, 0, 0, 0)));
    constants3(j, IN_BEAM_TURN, turn);

    const __m128i one = _mm_set1_epi32(F_ONE);
    if (in8(j, IN_FOG_SHEET_ON)) colour = FM(colour, FS(one, spu__xl(fog_sheet(j, l->world[3]))));
    if (in8(j, IN_FOG_PLANE_ON)) colour = FM(colour, FS(one, spu__xl(fog_plane(j, l->world[3]))));
    constant(j, IN_LAMP_COLOUR, colour);
}

/* The GPU side hears of the programs written since the last time: neighbours in one go. */
static void programs_written(job_t* j)
{
    if (j->news_end != j->news) written(j, j->news, j->news_end - j->news);
    j->news = j->news_end = 0;
}

/* The patched fragment program goes to a place of its own in main memory, and the GPU is told where. */
static void send_program(job_t* j)
{
    const uint32_t bytes = in32(j, IN_FP_USES), size = (bytes + 127) & ~127u, room = size + program_extra(j);
    uint32_t ea;
    if (likely(j->programs_got)) {
        ea = j->program_ea;
        j->program_ea += room;
        j->programs_got--;
    } else ea = atomic_add(j, in32(j, IN_FP_COUNTER), room);
    if (unlikely(ea + room > in32(j, IN_FP_LIMIT))) ea = 0;                 /* no memory left: the SPU code writes to 0, which is not there */
    j->programs++;
    j->program_bytes += size;
    if (likely(program_out(j, ea, bytes))) {
        if (j->news_end != ea) { programs_written(j); j->news = ea; }
        j->news_end = ea + room;
    }
    set_register(j, 0x8E4, (ea + in32(j, IN_FP_DELTA)) | 2);
    program_sent(j);
}

/* A lamp that is seen. patched: its material wrote into the fragment program. */
static void draw_lamp(job_t* j, const lamp_t* l, int patched)
{
    lamps_t* const a = j->lamps;
    const __m128i* const w = l->world;
    const uint8_t* const instance = l->instance;
    if (unlikely(!a->ready)) lamps_view(j, a);

    __m128i same = _mm_set1_epi32(-1), m[4];
    for (int i = 0; i < 4; i++) { m[i] = spu__xflush(w[i]); same = _mm_and_si128(same, _mm_cmpeq_epi32(m[i], j->matrix[i])); }
    if ((_mm_movemask_ps(_mm_castsi128_ps(same)) & 7) != 7) {
        for (int i = 0; i < 4; i++) j->matrix[i] = m[i];
        if (lamp_has(j, IN_REG_WORLD)) { uint8_t* const p = constants4(j, IN_REG_WORLD, w); summed(j, p, 4, 1.0f); }
        if (lamp_has(j, IN_REG_VIEWPROJ)) {
            viewproj_axes(j, w);
            viewproj_place(j, w);
            uint8_t* const p = constants4(j, IN_REG_VIEWPROJ, j->vp);
            summed(j, p, 4, view_sizes(j));
        }
    }

    const int beam = lamp_has(j, IN_BEAM_FROM_CONE);
    if (!beam) {
        if (lamp_has(j, IN_LAMP_COLOUR)) constant(j, IN_LAMP_COLOUR, l->colour);
        if (lamp_has(j, IN_LAMP_COLOUR_FP)) patch(j, IN_LAMP_COLOUR_FP, l->colour);
    }
    if (lamp_has(j, IN_REG_FRAME2)) constant(j, IN_REG_FRAME2, spu__xl(n_mul(n_int((int32_t)l->object[1]), PER_256)));

    if (lamp_uses(j, IN_LAMP_PLACE)) {
        __m128i reach, depth = w[0];
        lamp_reach(a, l, &reach, &depth);
        if (lamp_has(j, IN_LAMP_PLACE)) {
            uint8_t* const p = constants(j, in32(j, IN_LAMP_PLACE), 1);
            put_vec(p, 0, w[3]);
            summed(j, p, 1, 1.0f);
            constant(j, IN_LAMP_REACH, reach);
            if (lamp_has(j, IN_LAMP_EXTRA)) constant_n(j, IN_LAMP_EXTRA, quad(instance + 0x1C), 1);
        } else {
            patch(j, IN_LAMP_PLACE_FP, w[3]);
            patch(j, IN_LAMP_REACH_FP, reach);
            if (lamp_has(j, IN_LAMP_EXTRA_FP)) patch_n(j, IN_LAMP_EXTRA_FP, quad(instance + 0x1C), 1);
        }
        if (a->bounds) {
            set_register(j, 0x380, 1);
            registers_t r = registers(j, 1, 2);
            run(&r, 0x384, 2);
            value(j, &r, (uint32_t)_mm_cvtsi128_si32(depth)); value(j, &r, (uint32_t)_mm_extract_epi32(depth, 1));
        }
    }
    if (lamp_uses(j, IN_LAMP_CONE)) {
        __m128i dir, up;
        lamp_axes(l, &dir, &up);
        if (lamp_has(j, IN_LAMP_CONE)) {
            constant_n(j, IN_LAMP_CONE, quad(instance + 0x14), 3);
            constant(j, IN_LAMP_DIR, dir);
            if (lamp_has(j, IN_LAMP_UP)) constant(j, IN_LAMP_UP, up);
        } else {
            patch_n(j, IN_LAMP_CONE_FP, quad(instance + 0x14), 3);
            patch(j, IN_LAMP_DIR_FP, dir);
            if (lamp_has(j, IN_LAMP_UP_FP)) patch(j, IN_LAMP_UP_FP, up);
        }
    }
    if (lamp_uses(j, IN_LAMP_SHADOW)) {
        __m128i s[4];
        lamp_shadow(a, l, s);
        if (lamp_has(j, IN_LAMP_SHADOW)) constants4(j, IN_LAMP_SHADOW, s);
        if (lamp_has(j, IN_LAMP_SHADOW_FP)) patches(j, IN_LAMP_SHADOW_FP, s, 4);
    }
    if (lamp_uses(j, IN_LAMP_BOX)) {
        __m128i to[3], from[3];
        lamp_box(l, to, from);
        if (lamp_has(j, IN_LAMP_BOX)) {
            constant_n(j, IN_LAMP_BOX, quad(instance + 0x14), 3);
            constants3(j, IN_LAMP_TO_BOX, to);
            constants3(j, IN_LAMP_FROM_BOX, from);
        } else {
            patch_n(j, IN_LAMP_BOX_FP, quad(instance + 0x14), 3);
            patches(j, IN_LAMP_TO_BOX_FP, to, 3);
            patches(j, IN_LAMP_FROM_BOX_FP, from, 3);
        }
    }
    if (beam) put_beam(j, l);

    /* From outside the volume its front is drawn, where it lies before the picture's surfaces; from inside its back, where it
     * lies behind them. (By the culling: it takes away the front outside. So the volumes must be wound the other way round.) */
    int front = a->front;
    if (!front) {
        __m128i b[2];
        box(l->geom, w, b);
        front = !boxes_touch(b, a->eye);
    }
    if (front) set_register(j, 0x1830, 0x404); else set_register(j, 0xA6C, 0x204);
    const uint32_t stencil = instance[1];                   /* 1: draw where the stencil's lowest bit is clear, 2: where it is set */
    if (stencil) {
        set_register(j, 0x328, 1);
        set_register(j, 0x348, 1);
        registers_t r = registers(j, 2, 2);
        run(&r, 0x32C, 1); value(j, &r, 0);
        run(&r, 0x34C, 1); value(j, &r, 0);
        if (stencil <= 2) stencil_test(j, stencil == 1 ? 0x205 : 0x202, 1, 1);
    }
    if (patched || a->always) send_program(j);

    j->geom = l->geom;
    draw_triangles(j);
    j->draws++;
    j->triangles += be16(l->geom + 4);

    if (stencil) { set_register(j, 0x328, 0); set_register(j, 0x348, 0); }
    if (front) set_register(j, 0x1830, 0x405); else set_register(j, 0xA6C, 0x203);
    if (lamp_uses(j, IN_LAMP_PLACE)) set_register(j, 0x380, 0);
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The list                                                                                                           */
/* ------------------------------------------------------------------------------------------------------------------ */
typedef struct { uint32_t from, to; } range_t;

/* The static city takes a material's pipeline and textures from the first draw of it: a word for the draw engine right in front
 * of that draw names the material (NO_OPERATION with 'CITL' and the number; cellGcmSys.c). */
COLD void name_material(job_t* j, uint32_t object_ea)
{
    const uint32_t m = j->city->wants(pc_city1_item(object_ea, in32(j, IN_LOD), j->city_pass), j->city_pass, j->city_class);
    if (!m) return;
    uint8_t* const p = reserve(j, 3);
#if LIST_OPS
    put(p, 0, (uint32_t)PCR_OP_CITY << 24 | 2); put(p, 1, m - 1); put(p, 2, j->city_pass);
#else
    put(p, 0, 0x00080100); put(p, 1, 0x4349544C); put(p, 2, m | j->city_pass << 31);
#endif
    j->cur += 12;
}
/* The kind of the job's camera (+0x284: bit 0 the picture, 1 and 2 shadow maps) is what 00252538 chooses the classes by. */
static void ask_city(job_t* j)
{
    const pc_city_host* const h = pc_city_host_table();
    const uint32_t camera = in32(j, IN_PASS);
    j->city = NULL;
    if (likely(!h || h->level < 2) || !spu_native_ea_ok(camera & ~15u, 0x290)) return;
    const uint32_t kind = be32(vm_base + camera + 0x284);
    if (!(kind & 7)) return;
    j->city_pass = !(kind & 1);
    j->city_class = pc_city1_class(kind & 1 ? 0 : 2, in32(j, IN_LOD));
    j->city = h;
    j->city_depth = !j->city_pass;
}

/* Is it a job of which every step is known here? Not: what the SPU code would stop at, layouts that no job has, and lamps
 * with a fragment program of no size or one that does not fit. *patches: may a program be written into? */
static int known_class(const job_t* j, int* patches)
{
    *patches = 0;
    if (is_lamps(j)) {
        const uint32_t n = in32(j, IN_CONST_N);
        if (n > (IN_CONST_N - IN_CONST) / 12) return 0;
        *patches = lamps_patch(j);
        for (uint32_t i = 0; i < n; i++) {
            const uint32_t type = cl32(j, IN_CONST + i * 12);
            *patches |= (type >= 6 && type <= 9) || type == 11;
        }
    }
    if (!in8(j, IN_SPLIT) && !in32(j, IN_JOBS)) return 0;
    const uint8_t* const decl = host(j, in_at(j, IN_DECL));
    if (decl[0] > 6 || decl[7] > 6) return 0;
    for (uint32_t i = 0; i < decl[0]; i++) if (decl[7 + i] > 6) return 0;
    return 1;
}

/* How many entries of the directory count: dir_end may lie behind its room, for a walk that found it full has counted all the same.
 * end_words: the word dir_end was read from, the directory's begin, its limit (natives/main/memory_blocks.cpp, scene_lists_make);
 * NULL while jobs are recorded or replayed, where nothing but dir_end is there. */
INLINE uint32_t directory_length(uint32_t dir, uint32_t dir_end, const uint8_t* end_words)
{
    const uint32_t in_dir = (uint32_t)((int32_t)(dir_end - dir) >> 8);
    uint32_t room = PS3_ENTRIES;
    if (end_words && be32(end_words + 4) == dir && be32(end_words + 8) > dir) room = (be32(end_words + 8) - dir) >> 8;
    if (room > MAX_ENTRIES) room = MAX_ENTRIES;
    return in_dir > room ? room : in_dir;
}

/* The items of one directory entry that are this job's. 0 = none. */
INLINE int entry_range(job_t* j, const uint8_t* entry, range_t* out)
{
    const int32_t lod = in_reg(j, IN_LOD);
    int32_t from = lod > 0 ? (int32_t)be16(entry + ((0xE + 2 * lod) & 0xFE)) : 0;
    int32_t to = (int32_t)be16(entry + ((0x10 + 2 * lod) & 0xFE));
    if (!in8(j, IN_SPLIT)) {                                /* the jobs share the list: each takes a run of it */
        const int32_t jobs = in_reg(j, IN_JOBS), part = in_reg(j, IN_PART);
        const int32_t share = divide(j, (int32_t)((uint32_t)to - (uint32_t)from + (uint32_t)jobs - 1u), jobs).q;
        const int32_t start = (int32_t)((uint32_t)from + (uint32_t)share * (uint32_t)part);
        from = to > start ? start : to;
        const int32_t stop = (int32_t)((uint32_t)from + (uint32_t)share);
        to = to > stop ? stop : to;
    }
    if (from == to) return 0;
    const uint32_t items = be32(entry + 0xC);
    *out = (range_t){ items + (uint32_t)from * 12, items + (uint32_t)to * 12 };
    return 1;
}

/* What a list starts with. */
static void list_begin(job_t* j)
{
    j->first = j->cur = j->end = j->used = j->block_ea = 0;
    j->counter = in32(j, IN_COUNTER);
    j->io_delta = in32(j, IN_IO_DELTA);
    j->limit = in32(j, IN_LIMIT);
    j->streams[0] = j->streams[1] = j->streams[2] = 0;
    j->stencil = j->swapped = 0xFFFFFFFFu;
    j->draws = j->triangles = j->barriers = j->programs = j->program_bytes = 0;
    j->programs_got = j->news = j->news_end = 0;
    j->lamps = NULL;
    j->have_world = j->axes_new = j->vp_axes_ok = j->vp_place_ok = j->inverse_ok = j->lights_ok = 0;
    for (int i = 0; i < 4; i++) j->matrix[i] = j->from_local[i] = _mm_setzero_si128();
    for (int i = 0; i < 3; i++) { j->from_placed[i] = _mm_setzero_si128(); j->from_origin[i] = 0; }
    j->box[0] = j->box[1] = _mm_setzero_si128();
    vertex_layout(j);
}
/* The result: first block, bytes in the last one, and the counts. */
INLINE void list_header(const job_t* j, __m128i* h)
{
    h[0] = _mm_setr_epi32((int)j->first, (int)(j->cur + j->used - j->end - 4), (int)j->draws, (int)j->programs);
    h[1] = _mm_setr_epi32((int)j->program_bytes, (int)j->triangles, (int)j->barriers, 0);
}

/* PS3_DRAW_LIST_STATS=1: how many of the jobs have nothing to draw, and what they cost (the pc_stats table, PS3_STATS_LOG) */
static int s_count = -1;
static uint64_t *s_jobs, *s_jobs_empty, *s_ticks, *s_ticks_empty, *s_draws, *s_jobs_old, *s_ticks_old, *s_draws_old;
static uint64_t *s_jobs_lamps, *s_ticks_lamps, *s_draws_lamps, *s_bytes_lamps;
COLD void count_start(void)
{
    const char* const e = getenv("PS3_DRAW_LIST_STATS");
    s_jobs = pc_stat_slot("Draw lists", "draw list jobs", "jobs that turn a bucket of objects into GPU commands", PC_STAT_COUNT);
    s_jobs_empty = pc_stat_slot("Draw lists", "draw list jobs without a draw", "those that had nothing to draw", PC_STAT_COUNT);
    s_ticks = pc_stat_slot("Draw lists", "ticks in them", "processor ticks in the jobs' own code", PC_STAT_COUNT);
    s_ticks_empty = pc_stat_slot("Draw lists", "ticks without a draw", "ticks in those that had nothing to draw", PC_STAT_COUNT);
    s_draws = pc_stat_slot("Draw lists", "draws in them", "draws the jobs wrote", PC_STAT_COUNT);
    s_jobs_old = pc_stat_slot("Draw lists", "of them by the translated code", "jobs with something the PC code does not know", PC_STAT_COUNT);
    s_ticks_old = pc_stat_slot("Draw lists", "ticks in the translated code", "ticks of those", PC_STAT_COUNT);
    s_draws_old = pc_stat_slot("Draw lists", "draws by the translated code", "draws of those", PC_STAT_COUNT);
    s_jobs_lamps = pc_stat_slot("Draw lists", "of them lamps", "jobs of the pass that draws the lamps, by either code", PC_STAT_COUNT);
    s_ticks_lamps = pc_stat_slot("Draw lists", "ticks in the lamps' jobs", "ticks of those", PC_STAT_COUNT);
    s_draws_lamps = pc_stat_slot("Draw lists", "lamps drawn", "draws of those", PC_STAT_COUNT);
    s_bytes_lamps = pc_stat_slot("Draw lists", "bytes of patched programs", "memory taken for the fragment programs of the lamps", PC_STAT_COUNT);
    __atomic_store_n(&s_count, e && *e && *e != '0', __ATOMIC_RELEASE);
}
static void count(const job_t* j, uint32_t draws, uint32_t program_bytes, int old, uint64_t from)
{
    const uint64_t t = __rdtsc() - from;
    pc_stat_add(s_jobs, 1); pc_stat_add(s_ticks, t); pc_stat_add(s_draws, draws);
    if (!draws) { pc_stat_add(s_jobs_empty, 1); pc_stat_add(s_ticks_empty, t); }
    if (old) { pc_stat_add(s_jobs_old, 1); pc_stat_add(s_ticks_old, t); pc_stat_add(s_draws_old, draws); }
    if (is_lamps(j)) {
        pc_stat_add(s_jobs_lamps, 1); pc_stat_add(s_ticks_lamps, t); pc_stat_add(s_draws_lamps, draws);
        pc_stat_add(s_bytes_lamps, program_bytes);
    }
}

#endif
