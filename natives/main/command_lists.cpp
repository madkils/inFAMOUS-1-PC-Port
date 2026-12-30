/* The command lists the main thread writes for the SPUs' animation job.
 *
 * Before each command the game asks whether everything it needs still fits into the running job (003F2EA0: commands, data and
 * transfers in the job's memory and in its lists), and notes each block of memory the job has to fetch (003F0A90). Nearly
 * always it fits; what happens when it does not (longer lists, or the job is sent and a new one begun) stays with the game. */
#include "game_functions.h"

namespace game {
namespace {

/* a job under construction, the fields used here */
struct Job {
    Addr at;
    uint32_t field(uint32_t offset) const { return load32(at + offset); }
    /* 003F0900 would it be too full with so much more? (halfwords of commands, bytes of data, transfers in; then the same for
     * what comes out: halfwords, bytes, transfers) */
    bool tooFull(uint32_t commands, uint32_t data, uint32_t in, uint32_t outCommands, uint32_t outData, uint32_t out) const
    {
        const uint32_t limit = field(0);
        const uint32_t commandBytes = (commands * 2 + field(0x24) - field(0x30) + 17) & ~15u;
        if (commandBytes + (data + field(0x1C) + 784) > limit) return true;
        uint32_t inBytes = in * 8 + field(0x20) + 8;
        if (field(0x2C) < inBytes || field(0x34) < commandBytes) return true;
        inBytes += 16;
        const uint32_t outBegin = field(0x60);
        if (!outBegin) return outCommands || limit < inBytes;    /* it has no second list */
        const uint32_t outUsed = field(0x54) - outBegin;
        const uint32_t closing = outCommands ? 1 : outUsed > load32(field(0x58) + field(0x84) + 8) ? 1 : 0;
        const uint32_t outBytes = ((closing + outCommands) * 2 + (outUsed + 15)) & ~15u;
        if (outBytes + (inBytes + (outData + field(0x4C))) > limit) return true;
        if (!(outData | outCommands | out)) return false;
        if (out && !field(0x58)) return true;
        const uint32_t outTransfers = field(0x50);
        if (out * 8 + (outTransfers - field(0x84) + field(0x88) + 8) > limit) return true;
        const uint32_t room = field(0x64);
        return outBytes > room || room < out * 8 + (outTransfers + 8);
    }
};

/* a transfer: {bytes, address} */
PC_INLINE void storeTransfer(Addr at, uint32_t bytes, Addr from)
{
    if (LIKELY(plainPages(at, 8))) {
        const uint64_t v = __builtin_bswap64((uint64_t)bytes << 32 | from);
        memcpy(vm_base + at, &v, 8);
        storedPages(at, 8);
        return;
    }
    store32(at, bytes);
    store32(at + 4, from);
}

}   /* namespace */

/* 003F2EA0 make sure the job has room (job, halfwords of commands, bytes of data, transfers, the same three for what comes out)
 * -> 1. When it has not, it is closed and a new one begun; declines when a list has to grow. */
bool list_reserve(ppu_context* c)
{
    const Job job = {argInt(c, 3)};
    if (UNLIKELY(job.tooFull(argInt(c, 4), argInt(c, 5), argInt(c, 6), argInt(c, 7), argInt(c, 8), argInt(c, 9)))) {      /* a new job */
        if (!job_room(c, job.at, argInt(c, 4), argInt(c, 5), argInt(c, 6), argInt(c, 7), argInt(c, 8), argInt(c, 9))) return false;
        returnInt(c, 1);
        return true;
    }
    store32(job.at + 0x78, (job.field(0x78) & 0x7FFFFFFF) + 1);
    returnInt(c, 1);
    return true;
}

/* 003F0A90 one more block for the job to fetch, in pieces of 16 KB (job, list, address, bytes) -> where the job will have it
 * (16 bits). A list: +4 the bytes it fetches, +8 how long it is, +0x10 its entries, +0x14 the room for them */
bool list_add_transfer(ppu_context* c)
{
    enum : uint32_t { kPiece = 0x4000 };
    const Addr job = argInt(c, 3), list = argInt(c, 4);
    Addr from = argInt(c, 5);
    const uint32_t bytes = argInt(c, 6), before = load32(list + 4), used = load32(list + 8);
    const uint32_t longer = used + ((bytes + (kPiece - 1)) >> 14 << 3);
    if (UNLIKELY(load32(list + 0x14) < longer)) return false;    /* (the game would write to address 0) */
    if (const Addr sums = load32(job + 0x98)) {                  /* what the job fetches, in bytes and in whole cache lines */
        const uint32_t lines = load32(sums + 8) + 128 + (((from + bytes - 1) & ~127u) - (from & ~127u));
        const uint32_t sum = load32(sums) + bytes;
        store32(sums + 8, lines);
        store32(sums, sum);
    }
    Addr at = load32(list + 0x10) + used;
    store32(list + 8, longer);
    uint32_t left = bytes;
    if (UNLIKELY(left > kPiece)) {                               /* the first piece ends at a cache line if that costs no piece more */
        const uint32_t into = from & 127;
        uint32_t piece = into + (bytes & (kPiece - 1)) > kPiece ? (uint32_t)kPiece : kPiece - into;
        do {
            storeTransfer(at, piece, from);
            at += 8;
            from += piece;
            left -= piece;
            piece = kPiece;
        } while (left > kPiece);
    }
    storeTransfer(at, left, from);
    store32(list + 4, load32(list + 4) + ((bytes + 15) & ~15u));
    c->gpr[3] = before & 0xFFFF;
    return true;
}

}   /* namespace game */
