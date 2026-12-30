/* A material's programs, made ready once, and its constants beside them instead of in a patched copy (material_records.cpp). */
#pragma once
#include "game_functions.h"
#include "ps3emu/pc_material.h"
#include "ps3emu/ps3_pcr.h"

namespace game {

/* memory for copies of fragment programs: +0 begin, +4 which half is this frame's, +8 .. the half: begin, +0xC used up to, +0x10 end */
static const Addr kPrograms = 0x00918120 + 0x2020;
static const uint32_t kProgramBytes = 0x690000;

/* 0025B920 where a program (or a block) is, as the chip wants it for 0x08E4 */
PC_INLINE uint32_t programPlace(Addr copy)
{
    const Addr maps = 0x00968A00, videoBegin = load32(maps);
    if (copy >= videoBegin) return (copy - videoBegin) | 1;
    const uint32_t page = load16(load32(maps + 0x34) + ((copy >> 19) & 0x1FFE));
    return page > 0xFF ? 0xFFFFFFFF : page << 20 | (copy & 0xFFFFF) | 2;
}

/* What 0025E418 tells the chip for a material (c: only the main thread gets records) */
void material_begun(Addr material);                              /* counts */
uint32_t begun_program(const ppu_context* c, Addr fragment);     /* for 0x08E4: this frame's block of the program, or the program */
const pcr_vprog* vertex_record(const ppu_context* c, Addr vertex);      /* 0 = its words have to be written */
void vertex_words(uint32_t bytes);                               /* counts them */

/* Constants for a material's program: `count` rows from number `first` on, as bits. true = done, a block has them. false = the
 * way of the PS3: then no block is left at the material, and nothing else was changed. count 0: only that. */
enum { kMostPatched = 32 };
bool patch_block(const ppu_context* c, Addr material, uint32_t first, int32_t count, const uint32_t (*values)[4]);
void program_copied(uint32_t bytes);                             /* counts: a whole program was copied for a constant */

}   /* namespace game */
