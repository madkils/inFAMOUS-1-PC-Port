/* pc_material.h -- a material's program and its constants, handed from the game's side to the renderer without a patched copy
 * of the program (PS3_PC_MATERIALS).
 *
 * On the PS3 a fragment program has no constant registers: a constant stands in the code, in the 16 bytes behind the
 * instruction that uses it. A game that changes one copies the program and writes into the copy, and a renderer has to find out
 * from the bytes what changed. Here the producer (a title's own code, which knows the program and the constant by name) says so:
 *
 *   pc_fragment_program   made once for each program: its code as the chip reads it and where its constants stand. Never
 *                         changed, never freed, so a pointer to it may stand in the command stream for as long as it likes.
 *   pc_constant_block     stands in guest memory where the patched copy would, 16-byte aligned; SET_SHADER_PROGRAM (0x08E4)
 *                         names it like a program. Order and lifetime are those of the copy: once a command names it, it is not
 *                         written any more until its memory is used for something else.
 *
 * The renderer keeps its own analysis for each program and takes the rows of a block when their serial number is a new one. A
 * block is known by its mark: read as code its first instruction would be operation 0x3F, which does not exist.
 *
 * Who understands blocks says so: the renderer sets the level PC_MATERIAL_GROUP / PC_MATERIAL_READY to 1 (pc_stats.h) once it is
 * up with the switch on; a producer makes none before.
 *
 * PS3_PC_MATERIALS=0 off, 1 on (default), 2 on and checked: behind each block stands the program patched the old way, and for every
 * draw the constants that go to the shader are compared with those that stand in it (a line "[materials-check]" on stderr).
 */
#ifndef PC_MATERIAL_H
#define PC_MATERIAL_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define PC_MATERIAL_GROUP "Materials"
#define PC_MATERIAL_READY "renderer reads blocks"

enum { PC_PROGRAM_MAGIC = 0x4D475250, PC_BLOCK_MAGIC = 0x423F4350 };        /* 'PRGM'; the bytes 'P' 'C' '?' 'B' */
enum { PC_NO_ROW = 0xFFFF, PC_PROGRAM_JOBS = 0xFF00 };

typedef struct pc_fragment_program {
    uint32_t magic, id;                 /* id: 0, 1, 2 .. in the order they were made; from PC_PROGRAM_JOBS on those the draw list jobs made */
    uint32_t bytes;                     /* of the code, with its constants, up to and with its last instruction */
    uint32_t count;                     /* rows of constants: one for each instruction that has one, in the program's order */
    const uint8_t* code;                /* as in the chip's memory */
    const uint16_t* place;              /* row -> where it stands in the code, in units of 16 bytes */
    const uint32_t (*rows)[4];          /* the constants the code was loaded with */
    uint16_t row_of[256];               /* the way back, for the first 4 KB (a game's list of places has 8 bits); PC_NO_ROW: an instruction */
} pc_fragment_program;

typedef struct pc_constant_block {
    uint32_t magic;
    uint32_t serial;                    /* another number whenever a row below was written; never the same for two contents */
    const pc_fragment_program* program;
    uint32_t check;                     /* pc_block_check */
    uint32_t full;                      /* 0, or (check mode) how many bytes behind the block's start the patched program stands */
    uint32_t told;                      /* the producer's: a command names it already */
    uint32_t count;                     /* = program->count */
    uint32_t rows[1][4];                /* `count` of them: a float's bits, host-order (not made harmless: the renderer does that) */
} pc_constant_block;

enum { PC_BLOCK_HEAD = 32 };            /* bytes before the rows */
#ifdef __cplusplus
static_assert(sizeof(pc_constant_block) == PC_BLOCK_HEAD + 16, "the rows start at 32");
#else
_Static_assert(sizeof(pc_constant_block) == PC_BLOCK_HEAD + 16, "the rows start at 32");
#endif

static inline uint32_t pc_block_check(uint32_t serial, const pc_fragment_program* program)
{
    const uint64_t p = (uint64_t)(uintptr_t)program * 0x9E3779B97F4A7C15ull;
    return (uint32_t)(p >> 32) ^ serial * 0x85EBCA6Bu ^ PC_BLOCK_MAGIC;
}
/* The block that stands here, or 0: something else (a program) does. At least PC_BLOCK_HEAD bytes have to be readable. */
static inline const pc_constant_block* pc_block_at(const void* at)
{
    const pc_constant_block* b = (const pc_constant_block*)at;
    return b->magic == PC_BLOCK_MAGIC && b->check == pc_block_check(b->serial, b->program) ? b : 0;
}

/* A word of the code or of a constant in it: big-endian with its halves swapped, both ways the same */
static inline uint32_t pc_program_word(const uint8_t* p) { return (uint32_t)p[2] << 24 | (uint32_t)p[3] << 16 | (uint32_t)p[0] << 8 | p[1]; }
static inline void pc_program_put(uint8_t* p, uint32_t v) { p[2] = (uint8_t)(v >> 24); p[3] = (uint8_t)(v >> 16); p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }

/* Walks through a program of at most `room` bytes. Returns how many bytes it has; 0: no end found; -1: a branch in it (then
 * what is an instruction and what a constant depends on how it is read). place (or 0): room for `most` rows; *count: the rows. */
static inline int32_t pc_program_walk(const uint8_t* code, uint32_t room, uint16_t* place, uint32_t most, uint32_t* count)
{
    uint32_t n = 0;
    *count = 0;
    for (uint32_t at = 0; at + 16 <= room;) {
        const uint32_t w0 = pc_program_word(code + at), w1 = pc_program_word(code + at + 4), w2 = pc_program_word(code + at + 8), w3 = pc_program_word(code + at + 12);
        if (w2 >> 31) return -1;
        at += 16;
        if ((w1 & 3) == 2 || (w2 & 3) == 2 || (w3 & 3) == 2) {  /* an operand is "the constant": it follows */
            if (at + 16 > room || (place && n >= most)) return 0;
            if (place) place[n] = (uint16_t)(at / 16);
            n++;
            at += 16;
        }
        if (w0 & 1) { *count = n; return (int32_t)at; }
    }
    return 0;
}

#ifdef __cplusplus
}
#endif
#endif
