/* Memory areas: blocks that are given out front to back and emptied as a whole, once a frame or at the end of a scope.
 *
 * An area: +0 methods, +0xC its blocks {begin, end, the free part: 12 bytes each}, +0x10 how many, +0x1C the block at
 * work, +0x20 the least size of a new block, +0x24 the open scopes {block at work, its free part: 8 bytes each}, +0x28 how many */
#pragma once
#include "game_memory.h"

namespace game {

enum : uint32_t { kBlocks = 12, kBlockCount = 16, kBlockIndex = 0x1C, kScopes = 0x24, kScopeCount = 0x28, kScopeRoom = 0x30 };

/* the first block from the one at work on with that much room -> its address, 0: none (then a new one is made: the game's code).
 * onlyThis: the block at work or none (the check puts back only that one) */
PC_INLINE Addr takeFromArea(Addr area, uint32_t bytes, uint32_t alignment, bool onlyThis = false)
{
    const int32_t first = (int32_t)load32(area + kBlockIndex);
    int32_t count = (int32_t)load32(area + kBlockCount);
    if (onlyThis && count > first + 1) count = first + 1;
    const Addr blocks = load32(area + kBlocks);
    for (int32_t i = first; i < count; i++) {
        const Addr block = blocks + (uint32_t)i * 12;
        const Addr at = (load32(block + 8) + alignment - 1) & (0u - alignment), end = at + bytes;
        if (UNLIKELY(load32(block + 4) < end)) continue;
        if (UNLIKELY(i != first)) store32(area + kBlockIndex, (uint32_t)i);
        store32(block + 8, end);
        return at;
    }
    return 0;
}

/* Memory of any kind: `kind` has the methods, +0xC takes bytes and an alignment. In r3 as well. */
PC_INLINE Addr askForMemory(ppu_context* c, Addr kind, uint32_t bytes, uint32_t alignment, bool here = true)
{
    Addr at = 0;
    if (LIKELY(bytes)) {
        const Method take = method(kind, 0xC);
        if (LIKELY(take.code == 0x00362680 && here)) at = takeFromArea(kind, bytes, alignment);
        if (UNLIKELY(!at)) {                                     /* a new block, or another kind */
            StackFrame f(c, 16);
            c->gpr[3] = kind; c->gpr[4] = bytes; c->gpr[5] = alignment;
            call(c, take, 0x00361A7C);
            at = argInt(c, 3);
        }
    }
    returnAddr(c, at);
    return at;
}

/* memory of our own from the system, in pages of 1 MB (memory_blocks.cpp); 0: there is none. `chip`: the graphics chip can read it, too */
Addr systemMemory(ppu_context* c, uint32_t bytes, bool chip);

}   /* namespace game */
