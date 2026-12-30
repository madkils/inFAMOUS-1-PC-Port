/* What the main thread writes for the SPUs' animation job, character by character, and the memory it takes.
 *
 * A character's pose is a tree: its leaves are animation clips, its other nodes blend two poses. The game builds it anew each
 * frame from the layers of animation that play on the character (second half of this file), walks it (first half) and
 * writes a few commands per node into the list of the job (Edge animation) that will work it out: "decode this clip at this
 * time", "blend these two". About 1700 clips a frame in the city, in trees of a dozen, always to the left:
 *      blend(blend(blend(clip, clip), clip), clip)
 * The game asks for room and notes the transfers one by one, through functions that read and write the job's fields in memory
 * each time. Here the fields are read once for a tree and stored once. When the job is full it is closed and a new one begun
 * (roomFor); for anything rare the state goes back to memory and the game's own function runs for that node. */
#include <stdio.h>
#include <stdlib.h>

#include "game_functions.h"
#include "pose_rate.h"

#define MEMBER inline __attribute__((always_inline))

namespace game {
namespace {

PC_INLINE uint64_t four(uint32_t a, uint32_t b, uint32_t d, uint32_t e)       /* halfwords, as they stand in memory */
{
    return (uint64_t)(uint16_t)a << 48 | (uint64_t)(uint16_t)b << 32 | (uint32_t)(uint16_t)d << 16 | (uint16_t)e;
}

/* kBytes (even, up to 24) from the front of three times four halfwords */
template <uint32_t kBytes> PC_INLINE void storeHalfwords(Addr at, uint64_t a, uint64_t b, uint64_t d)
{
    const uint64_t words[3] = {a, b, d};
    if (UNLIKELY(!plainPages(at, kBytes))) {
        for (uint32_t i = 0; i < kBytes; i += 2) store16(at + i, (uint16_t)(words[i >> 3] >> (48 - (i & 6) * 8)));
        return;
    }
    uint8_t* to = vm_base + at;
    for (uint32_t i = 0; i < kBytes; i += 8) {
        const uint64_t v = __builtin_bswap64(words[i >> 3]);
        const uint32_t left = kBytes - i;
        if (left >= 8) { memcpy(to + i, &v, 8); continue; }
        if (left & 4) { const uint32_t w = (uint32_t)v; memcpy(to + i, &w, 4); }
        if (left & 2) { const uint16_t h = (uint16_t)(v >> ((left & 4) * 8)); memcpy(to + i + (left & 4), &h, 2); }
    }
    storedPages(at, kBytes);
}

PC_INLINE void store64(Addr at, uint64_t v) { storeHalfwords<8>(at, v, 0, 0); }

/* 16 bytes: which joints a pose has, a bit each */
PC_INLINE void storeMask(Addr at, __m128i v)                     /* v: the bytes as in memory */
{
    if (LIKELY(plainPages(at, 16))) {
        _mm_storeu_si128((__m128i*)(vm_base + at), v);
        storedPages(at, 16);
        return;
    }
    uint32_t w[4];
    memcpy(w, &v, 16);
    for (uint32_t i = 0; i < 4; i++) store32(at + i * 4, __builtin_bswap32(w[i]));
}
PC_INLINE __m128i loadMask(Addr at) { return _mm_loadu_si128((const __m128i*)(vm_base + at)); }

/* Two lists of a job: its commands, and the blocks it has to fetch ("transfers": {bytes, address}, at most 16 KB each) */
struct List {
    uint32_t number, bytes, used, write;                         /* of the job; bytes it fetches; of the transfers, in bytes; the next command */
    uint32_t entries, room, commands, commandRoom;               /* the transfers, the room for them; the first command, the room */
    MEMBER void load(Addr at)
    {
        _mm_storeu_si128((__m128i*)&number, swapWords(_mm_loadu_si128((const __m128i*)(vm_base + at))));
        _mm_storeu_si128((__m128i*)&entries, swapWords(_mm_loadu_si128((const __m128i*)(vm_base + at + 16))));
    }
    MEMBER void store(Addr at) const
    {
        const uint64_t a = __builtin_bswap64((uint64_t)bytes << 32 | used);
        const uint32_t b = __builtin_bswap32(write);
        memcpy(vm_base + at + 4, &a, 8);
        memcpy(vm_base + at + 12, &b, 4);
    }
    MEMBER void storeAll(Addr at) const
    {
        _mm_storeu_si128((__m128i*)(vm_base + at), swapWords(_mm_loadu_si128((const __m128i*)&number)));
        _mm_storeu_si128((__m128i*)(vm_base + at + 16), swapWords(_mm_loadu_si128((const __m128i*)&entries)));
    }
};
static_assert(sizeof(List) == 32, "as in the game's memory");

constexpr uint32_t kPiece = 0x4000;                              /* the longest transfer */
PC_INLINE uint32_t pieces(uint32_t bytes) { return (bytes + (kPiece - 1)) >> 14; }

/* The job under construction, at +0x58 of the animation context: its own lists, and those of the job that runs before it
 * and prepares its transfers. */
struct JobWriter {
    enum : uint32_t { kAt = 0x58, kIn = 0x18, kBefore = 0x48, kUses = 0x78, kBytes = 0xA0 };
    Addr job;
    uint32_t limit, uses, closed, open, sums;
    List in, before;

    MEMBER bool load(Addr at)                                 /* false: its page is watched, stores have to go one by one */
    {
        job = at;
        if (UNLIKELY(!plainPages(at, kBytes))) return false;
        read();
        return true;
    }
    MEMBER void read()
    {
        const Addr at = job;
        limit = load32(at);
        uses = load32(at + kUses);
        closed = load32(at + 0x84);
        open = load32(at + 0x88);
        sums = load32(at + 0x98);
        in.load(at + kIn);
        before.load(at + kBefore);
    }
    MEMBER void store() const
    {
        in.store(job + kIn);
        before.store(job + kBefore);
        const uint32_t n = __builtin_bswap32(uses);
        memcpy(vm_base + job + kUses, &n, 4);
        storedPages(job, kBytes);
    }

    /* 003F0900: does so much more fit? (halfwords of commands, bytes, transfers; the same for the job before) */
    MEMBER bool fits(uint32_t halfwords, uint32_t bytes, uint32_t transfers, uint32_t beforeHalfwords, uint32_t beforeBytes, uint32_t beforeTransfers) const
    {
        const uint32_t commandBytes = (halfwords * 2 + in.write - in.commands + 17) & ~15u;
        if (commandBytes + (bytes + in.bytes + 784) > limit) return false;
        uint32_t transferBytes = transfers * 8 + in.used + 8;
        if (in.room < transferBytes || in.commandRoom < commandBytes) return false;
        transferBytes += 16;
        if (!before.commands) return !beforeHalfwords && limit >= transferBytes;
        const uint32_t used = before.write - before.commands;
        const uint32_t closing = beforeHalfwords ? 1 : used > load32(before.entries + closed + 8) ? 1 : 0;
        const uint32_t beforeCommandBytes = ((closing + beforeHalfwords) * 2 + (used + 15)) & ~15u;
        if (beforeCommandBytes + (transferBytes + (beforeBytes + before.bytes)) > limit) return false;
        if (!(beforeBytes | beforeHalfwords | beforeTransfers)) return true;
        if (beforeTransfers && !before.entries) return false;
        if (beforeTransfers * 8 + (before.used - closed + open + 8) > limit) return false;
        return beforeCommandBytes <= before.commandRoom && before.commandRoom >= beforeTransfers * 8 + (before.used + 8);
    }
    MEMBER void countUse() { uses = ((uses & 0x7FFFFFFF) + 1) | 0x80000000; }    /* (003F2EA0 counts, 003EFF90 marks) */

    /* 003F0A90: one more block to fetch -> where the job will have it. The room was looked at before. */
    MEMBER uint32_t fetch(List& list, Addr from, uint32_t bytes)
    {
        if (UNLIKELY(sums != 0)) {                               /* statistics: bytes, whole cache lines */
            const uint32_t lines = load32(sums + 8) + 128 + (((from + bytes - 1) & ~127u) - (from & ~127u));
            store32(sums, load32(sums) + bytes);
            store32(sums + 8, lines);
        }
        Addr at = list.entries + list.used;
        uint32_t left = bytes;
        if (UNLIKELY(left > kPiece)) {                           /* the first piece ends at a cache line if that costs no piece more */
            const uint32_t into = from & 127;
            uint32_t piece = into + (bytes & (kPiece - 1)) > kPiece ? kPiece : kPiece - into;
            do {
                storeHalfwords<8>(at, (uint64_t)piece << 32 | from, 0, 0);
                at += 8;
                from += piece;
                left -= piece;
                piece = kPiece;
            } while (left > kPiece);
        }
        storeHalfwords<8>(at, (uint64_t)left << 32 | from, 0, 0);
        const uint32_t place = list.bytes & 0xFFFF;
        list.used += pieces(bytes) * 8;
        list.bytes += (bytes + 15) & ~15u;
        return place;
    }
    template <uint32_t kLength> MEMBER void command(List& list, uint64_t a, uint64_t b, uint64_t d)
    {
        storeHalfwords<kLength>(list.write, a, b, d);
        list.write += kLength;
    }
};

/* ---- the memory of all this ---- */

/* The animation system's memory manager gives out memory by kind. +0x10/+0x14 the free part and its length: from its end
 * come the job's finished lists (kind 4), at its begin the block of the tree under construction grows (kind 9). A block:
 * {next, its begin, its length, its data}. */
namespace memory {
enum : uint32_t {
    kAllocate = 0x003FF4E8,
    kFree = 0x10, kLeft = 0x14, kGaps = 0x18, kFlags = 0x20, kEntryList = 0x30, kEntryListSize = 0x34, kScratch = 0x38, kScratchSize = 0x44, kStack = 0x48, kStackEntries = 0x4C, kEntriesSize = 0x50,
    kTree = 0x5C, kTreeLast = 0x60, kFinished = 0x6C,
};
PC_INLINE bool isKnown(Addr manager) { return method(manager, 8).code == kAllocate; }

/* kind 9: the tree's block grows. 0: it cannot, or there is none yet. */
PC_INLINE Addr growTree(Addr manager, uint32_t bytes)
{
    const Addr block = load32(manager + kTree);
    if (UNLIKELY(!block || !bytes)) return 0;
    const Addr begin = load32(block + 4), end = begin + load32(block + 8);
    const uint32_t left = load32(manager + kLeft);
    if (UNLIKELY(load32(manager + kFree) != end || left < bytes)) return 0;
    store32(manager + kLeft, left - bytes);
    store32(manager + kFree, end + bytes);
    store32(block + 8, end + bytes - begin);
    store32(manager + kTreeLast, end);
    return end;
}
/* kind 4, from the end of the free part; the blocks are kept in a list {first, last}, the one with the highest address
 * first, so a new one goes to its end. 0: the game has to look for another place. */
PC_INLINE Addr finishedList(Addr manager, uint32_t bytes, uint32_t alignment)
{
    const uint32_t left = load32(manager + kLeft), end = load32(manager + kFree) + left;
    const uint64_t needed = (uint64_t)((end - bytes) & (alignment > 4 ? alignment - 1 : 3)) + (uint32_t)(bytes + 16);
    if (UNLIKELY(left < needed)) return 0;
    const Addr block = end - (uint32_t)needed, data = block + 16;
    const Addr first = load32(manager + kFinished), last = load32(manager + kFinished + 4);
    if (UNLIKELY(first && load32(last + 12) <= data)) return 0;
    store32(manager + kLeft, left - (uint32_t)needed);
    store32(block, 0);
    store32(block + 4, block);
    store32(block + 8, (uint32_t)needed);
    store32(block + 12, data);
    store32(first ? last : manager + kFinished, block);
    store32(manager + kFinished + 4, block);
    return data;
}
/* kind 3, the transfers of the job under construction, from the front of the free part. 0: not here, nothing has changed */
PC_INLINE Addr entryList(Addr manager, uint32_t bytes, uint32_t alignment)
{
    const uint32_t before = load32(manager + kEntryListSize), size = before < bytes ? (bytes + 511) & ~511u : before;
    const Addr block = load32(manager + kFree);
    const uint32_t skip = (0u - (block + 16)) & (alignment > 4 ? alignment - 1 : 3), all = skip + size + 16, left = load32(manager + kLeft);
    if (UNLIKELY(load32(manager + kEntryList) || left < all || block & 3)) return 0;
    if (UNLIKELY(size != before)) store32(manager + kEntryListSize, size);
    const Addr data = block + skip + 16;
    store32(block, 0);
    store32(block + 4, block);
    store32(block + 8, all);
    store32(block + 12, data);
    store32(manager + kFree, block + all);
    store32(manager + kLeft, left - all);
    store32(manager + kEntryList, block);
    return data;
}
/* kind 2, one of the three buffers for lists under construction. They are all as long as the longest one anyone wanted.
 * Which one is free and long enough for that: 0..2, or -1 */
PC_INLINE uint32_t scratchSize(Addr manager, uint32_t bytes)
{
    const uint32_t size = load32(manager + kScratchSize);
    return size < bytes ? (bytes + 1023) & ~1023u : size;
}
PC_INLINE int freeScratch(Addr manager, uint32_t bytes)
{
    const uint32_t flags = load32(manager + kFlags), size = scratchSize(manager, bytes);
    for (uint32_t i = 0; i < 3; i++)
        if (flags >> i & 1 && size < load32(load32(manager + kScratch + i * 4) + 8)) return (int)i;
    return -1;
}
PC_INLINE Addr takeScratch(Addr manager, int which, uint32_t bytes)
{
    const uint32_t size = scratchSize(manager, bytes);
    if (UNLIKELY(size != load32(manager + kScratchSize))) store32(manager + kScratchSize, size);
    store32(manager + kFlags, load32(manager + kFlags) & ~(1u << which));
    return load32(load32(manager + kScratch + (uint32_t)which * 4) + 12);
}
/* 003FED18 gives a buffer (kind 2) or the list of transfers (kind 3) back */
PC_INLINE void give(ppu_context* c, Addr manager, Addr data, uint32_t kind)
{
    if (!data) return;
    const uint32_t flags = load32(manager + kFlags);
    if (kind == 2) {
        for (uint32_t i = 0; i < 3; i++) {
            const Addr block = load32(manager + kScratch + i * 4);
            if (!block || load32(block + 12) != data) continue;
            if (UNLIKELY(flags >> i & 0x10000)) break;           /* (there is a longer one already) */
            store32(manager + kFlags, flags | 1u << i);
            return;
        }
    } else if (const Addr block = load32(manager + kEntryList)) {
        const Addr begin = load32(block + 4), all = load32(block + 8);
        if (LIKELY(load32(block + 12) == data && begin + all == load32(manager + kFree) && !load32(manager + kGaps))) {
            store32(manager + kEntryList, 0);
            store32(block + 12, 0);
            store32(manager + kFree, begin);
            store32(manager + kLeft, load32(manager + kLeft) + all);
            return;
        }
    }
    c->gpr[3] = manager; c->gpr[4] = data; c->gpr[5] = kind;
    callFunction(c, func_003FED18, 0x003F1A78);
}
}   /* namespace memory */

/* The job's own fields, beside the two lists (JobWriter) */
enum : uint32_t { kJobMemory = 0x14, kJobClosed = 0x84, kJobOpen = 0x88, kFirstNote = 0x8C, kLastNote = 0x90, kJobLink = 0x94, kJobSums = 0x98 };
/* 003F0800: a place for a finished list, and behind it a note {next, the list, bytes} for who gives the lists back. 0: not
 * here, nothing has changed. */
PC_INLINE Addr placeForList(Addr job, uint32_t bytes, bool first, uint32_t alignment)
{
    const Addr manager = load32(job + kJobMemory);
    if (UNLIKELY(!memory::isKnown(manager))) return 0;
    const Addr list = memory::finishedList(manager, bytes + 12, alignment);
    if (UNLIKELY(!list)) return 0;
    const Addr note = list + bytes, others = load32(job + kFirstNote);
    store32(note, others && first ? others : 0);
    store32(note + 4, list);
    store32(note + 8, bytes);
    if (others && !first) store32(load32(job + kLastNote), note);
    if (!others || first) store32(job + kFirstNote, note);
    if (!others || !first) store32(job + kLastNote, note);
    return list;
}

/* What a command needs: halfwords of commands, bytes and transfers for its data; the same in the job before */
struct Need { uint32_t halfwords, bytes, transfers, beforeHalfwords, beforeBytes, beforeTransfers; };
enum Closed { kNotClosed, kClosed, kNoMemory };
Closed closeJob(ppu_context* c, Addr job);                       /* (003F22E0, below) */

/* A function here that calls one of the game's and may still leave its own work to the game's version: that one finds its arguments
 * where they were (nobody else puts them back: hookPc in main_thread.cpp) */
struct Arguments {
    ppu_context* const c;
    uint64_t r[8];
    const uint64_t lr;
    const double f1;
    explicit Arguments(ppu_context* of) : c(of), lr(of->lr), f1(of->fpr[1]) { memcpy(r, &of->gpr[3], sizeof r); }
    ~Arguments() { memcpy(&c->gpr[3], r, sizeof r); c->fpr[1] = f1; c->lr = lr; }
};

/* 003F2E58 ends the job under construction with an end mark and begins the next one. false: not done, or no memory: the game's
 * own code can go on with what is in memory */
bool closeAsItIs(ppu_context* c, JobWriter& w)
{
    if (UNLIKELY(g_rehearsal || g_checking)) return false;       /* (the check only knows the job, not the manager's memory) */
    const Arguments own(c);
    const Addr end = w.in.write;
    if (UNLIKELY(w.in.commandRoom < end - w.in.commands + 2)) return false;
    w.in.write += 2;
    w.store();
    store16(end, 1);
    const Closed closed = closeJob(c, w.job);
    if (UNLIKELY(closed == kNotClosed)) {
        w.in.write = end;
        w.store();
        return false;
    }
    return w.load(w.job) && closed == kClosed;
}

/* 003F2EA0 when the job has no room for so much more: it is closed, and a new one begun. Nearly every character's first clip comes
 * here: what looks up where its frame lies has to run one job earlier, and there is no earlier one yet. The new job needs a
 * buffer for its commands, one of the manager's three. -> true: there is room now; false: the game's own code has to go on. */
__attribute__((noinline)) bool roomFor(ppu_context* c, JobWriter& w, const Need& n)
{
    const uint32_t commandBytes = n.halfwords * 2 + 2;
    if (w.in.room < w.in.used + n.transfers * 8 + 8 || w.in.commandRoom < w.in.write - w.in.commands + commandBytes) return false;      /* a list has to grow */
    for (int i = 0; i < 2; i++) {
        if (!closeAsItIs(c, w)) return false;
        if (LIKELY(!w.in.commands && !w.in.write)) {             /* 003F04A8 */
            const Addr buffers = load32(w.job + 0x10);
            const int buffer = LIKELY(memory::isKnown(buffers) && load32(w.job + 0xC) == buffers + 4) ? memory::freeScratch(buffers, commandBytes) : -1;
            if (LIKELY(buffer >= 0)) {
                w.in.commands = w.in.write = memory::takeScratch(buffers, buffer, commandBytes);
                w.in.commandRoom = load32(buffers + memory::kScratchSize);
                w.in.storeAll(w.job + JobWriter::kIn);
                storedPages(w.job, JobWriter::kBytes);
            }
        }
        /* a new buffer, and the lists of the job before, grow as the game does it */
        const auto grow = [&](void (*translated)(ppu_context*), uint32_t bytes, uint32_t returnAddress) {
            const Arguments own(c);
            w.store();
            c->gpr[3] = w.job; c->gpr[4] = bytes;
            callFunction(c, translated, returnAddress);
            return w.load(w.job) && (uint8_t)c->gpr[3];
        };
        const uint32_t commands = w.in.write - w.in.commands + commandBytes;
        if (UNLIKELY(w.in.commandRoom < commands) && !grow(func_003F04A8, commands, 0x003F3194)) return false;
        const uint32_t beforeCommands = w.before.write - w.before.commands + n.beforeHalfwords * 2 + 2, beforeEntries = w.before.used + n.beforeTransfers * 8 + 8;
        if (UNLIKELY(w.before.commandRoom < beforeCommands) && !grow(func_003F02F0, beforeCommands, 0x003F3174)) return false;
        if (UNLIKELY(w.before.room < beforeEntries) && !grow(func_003F0148, beforeEntries, 0x003F3154)) return false;
        if (LIKELY(w.fits(n.halfwords, n.bytes, n.transfers, n.beforeHalfwords, n.beforeBytes, n.beforeTransfers))) return true;
    }
    return true;                                                 /* (more than that the game does not do either) */
}
PC_INLINE bool hasRoom(ppu_context* c, JobWriter& w, const Need& n)
{
    return LIKELY(w.fits(n.halfwords, n.bytes, n.transfers, n.beforeHalfwords, n.beforeBytes, n.beforeTransfers)) || roomFor(c, w, n);
}

/* What a tree is worked out for: up to 128 joints of a character (and up to 128 "user channels"). The poses not blended yet
 * are a stack; for each one the job has a place in its memory, the game keeps which joints it has. */
struct Pose {
    Addr places, masks, skeleton, setAt;                         /* halfwords; 16 bytes each */
    uint32_t joints, channels, parts, firstPart;                 /* how many (0: none); 1 or 2 of both; of the character */
    uint64_t set, depth;                                         /* which 128 of the character's joints; the room of the stack */
    MEMBER Pose() : places(0), masks(0), skeleton(0), setAt(0), joints(0), channels(0), parts(0), firstPart(0), set(0), depth(0) {}
    MEMBER explicit Pose(Addr at)
    {
        places = load32(at); masks = load32(at + 4); skeleton = load32(at + 8); setAt = load32(at + 12);
        const uint32_t counts = load32(setAt);
        joints = counts >> 24; channels = counts >> 16 & 0xFF; parts = counts >> 8 & 0xFF; firstPart = counts & 0xFF;
        set = load64(at + 0x10);
        depth = load64(at + 0x18);
    }
};

/* The animation context, beside the job */
enum : uint32_t {
    kDecoder = 0xFC,                                             /* where the job keeps the decoder's data */
    kHandOver = 0x102,                                           /* 16 places of 16 bytes: what one job leaves for the next */
    kTaken = 0x104, kTakenBefore = 0x106, kTakenIn = 0x108,      /* which are taken: by this job, by the one before; this job's number */
    kStatistics = 0x10C,
};

/* A clip's data for 128 joints (16 bytes each, at clip + [0x14]): +0 where it lies, +4 how long, +8, +0xC an index of its
 * frames, +0xE the most bytes one frame has (0: all of them are in the block) */
struct ClipPart {
    Addr at;
    uint32_t data, bytes, frameBytes;
};

/* which part of the clip belongs to these joints? The clip may be made for another skeleton: then only for whole sets both
 * have. false: the pose gets no joints from it */
PC_INLINE bool findPart(const Pose& p, Addr clip, uint32_t* at)
{
    uint64_t set = p.set;
    const uint32_t bones = load32(clip + 4);                     /* joints, channels */
    if (load32(p.skeleton + 4) != bones && load32(p.skeleton + 0x10) != bones) {
        const uint32_t clipSets = ((bones >> 16) + 127) >> 7;
        if (p.joints) {
            if ((int32_t)clipSets <= (int32_t)set) return false;
        } else {
            set += (int64_t)(int32_t)(clipSets - ((load16(p.skeleton + 0x10) + 127u) >> 7));
            if (load16(clip + 0xC) <= set) return false;
        }
    }
    *at = clip + load32(clip + 0x14) + (uint32_t)set * 16;
    return true;
}

/* The joints' masks of a clip, for the job: they are the first bytes of its data. When only some joints are wanted (`only`: 16 bytes
 * for each part of the character) the masks are others and go into the job's memory (own). */
struct ClipMasks {
    __m128i mask[2];
    Addr own;
    MEMBER bool make(const JobWriter& w, const Pose& p, Addr data, uint32_t kinds, Addr only)      /* false: no room, nothing changed */
    {
        mask[0] = loadMask(data);
        mask[1] = kinds > 1 ? loadMask(data + 16) : mask[0];
        own = 0;
        if (LIKELY(!only)) return true;
        for (uint32_t k = 0; k < kinds; k++) mask[k] = _mm_and_si128(mask[k], loadMask(only + (p.firstPart + k) * 16));
        own = placeForList(w.job, kinds * 16, false, 16);
        if (UNLIKELY(!own)) return false;
        for (uint32_t k = 0; k < kinds; k++) storeMask(own + 16 * k, mask[k]);
        return true;
    }
};

/* 003FAE70 decode a clip (partAt: findPart) at a time (0..frames, as its bits) into the stack; only: 0, or which joints of it.
 * false: not done: the game's own function has to do it (perhaps in a new job) */
PC_INLINE bool clipCommands(ppu_context* c, JobWriter& w, Addr context, const Pose& p, uint32_t depth, Addr clip, Addr partAt, Addr only, uint32_t time)
{
    ClipPart part;
    part.at = partAt;
    part.data = load32(part.at);
    part.bytes = load16(part.at + 4);
    part.frameBytes = load16(part.at + 0xE);
    const uint32_t kinds = (p.joints != 0) + (p.channels != 0), masks = kinds * 16, block = part.bytes + masks;
    const uint32_t need = part.bytes + p.parts * 16;
    /* what is asked for: with masks of its own the data is one piece, they are another */
    const uint32_t asked = LIKELY(!only) ? pieces(need) : pieces(part.bytes) + 1, taken0 = LIKELY(!only) ? pieces(block) : pieces(part.bytes) + 1;
    if (UNLIKELY(only && (w.sums || !kinds))) return false;
    ClipMasks m;

    /* the joints' masks are the first bytes of the data */
    const Addr from = clip + part.data, mask = p.masks + p.parts * depth * 16, place = p.places + p.parts * depth * 2;
    const uint32_t decoder = load16(context + kDecoder), first = load16(place);
    const uint32_t second = p.channels ? load16(place + (p.joints != 0) * 2) : first;

    uint32_t frame = 0, handOver = 0;                            /* where the job will have the frame, where it learns which */
    if (!part.frameBytes) {
        if (UNLIKELY(!hasRoom(c, w, {11, need, asked, 0, 0, 0}) || w.in.used + taken0 * 8 > w.in.room)) return false;
        if (UNLIKELY(!m.make(w, p, from, kinds, only))) return false;
    } else {
        /* The frame is fetched alone. Where it lies the job before finds out, from an index it fetches, and writes that
         * into this job's transfer. */
        const uint32_t flags = load16(clip + 0x20), frames = load16(clip + 0x22);
        const uint32_t bits = ((frames + 31) & ~31u) / 8 + (frames + 127) / 128 * 4;
        uint32_t index = 0, beforeBytes = 32, beforeTransfers = 2, indexHere = 0;
        if (flags & 0x20) {
            index = (bits + load16(part.at + 0xC) * 4 + 15) & ~15u;
            beforeBytes = index + 16;
            beforeTransfers = (pieces(index) & 0xFF) + 1;
        } else if (flags & 0x10) {
            index = (bits + 15) & ~15u;
            beforeBytes = index + 32;
            beforeTransfers = (pieces(index) & 0x7F) + 2;
            indexHere = pieces(index);                           /* (it counts for the job before, but this one fetches it) */
        }
        uint32_t taken, takenBefore, free;
        const auto look = [&]() {                                /* 003F7318: a job and the one after it share the sixteen places */
            const uint32_t last = load16(context + kTakenIn);
            taken = load16(context + kTaken);
            takenBefore = load16(context + kTakenBefore);
            if ((uint16_t)w.in.number != last) {
                takenBefore = (uint16_t)(w.in.number - last) == 1 ? taken : 0;
                taken = 0;
            }
            free = ~(taken | takenBefore) & 0xFFFF;
        };
        look();
        while (UNLIKELY(!free)) {                                /* (two jobs on, all are free) */
            if (!closeAsItIs(c, w)) return false;
            look();
        }
        if (UNLIKELY(!hasRoom(c, w, {11, need + part.frameBytes, asked + (pieces(part.frameBytes) & 7), 8, beforeBytes, beforeTransfers}))) return false;
        look();                                                  /* (it may be a new job) */
        const uint32_t number = w.in.number;
        if (UNLIKELY(w.in.used + (taken0 + pieces(part.frameBytes) + indexHere) * 8 > w.in.room)) return false;
        if (UNLIKELY(w.before.used + (1 + (flags & 0x20 ? pieces(index) : 1)) * 8 > w.before.room)) return false;

        if (UNLIKELY(!m.make(w, p, from, kinds, only))) return false;

        const uint32_t k = (uint32_t)__builtin_ctz(free);
        handOver = (load16(context + kHandOver) + 16 * k) & 0xFFFF;
        store16(context + kTaken, (uint16_t)(taken | 1u << k));
        store16(context + kTakenBefore, (uint16_t)takenBefore);
        store16(context + kTakenIn, (uint16_t)number);

        if (kinds) storeMask(mask, m.mask[0]);
        if (kinds > 1) storeMask(mask + 16, m.mask[1]);
        w.countUse();
        const uint32_t data = w.fetch(w.in, UNLIKELY(m.own != 0) ? m.own : from, UNLIKELY(m.own != 0) ? masks : block);
        const uint32_t joints = UNLIKELY(m.own != 0) ? w.fetch(w.in, from + masks, part.bytes) : data + masks;
        const uint32_t transfer = w.in.used + 4;                 /* the address in the frame's transfer */
        frame = w.fetch(w.in, w.in.entries, part.frameBytes);
        const uint32_t header = w.fetch(w.before, clip + 32, 16);
        if (flags & 0x20) w.fetch(w.before, clip + load32(part.at + 8), index);
        else {
            w.fetch(w.before, part.at, 16);
            if (flags & 0x10) w.fetch(w.in, clip + load32(clip + 0x10), index);
        }
        w.command<16>(w.before, four(0x73C, transfer, handOver, time >> 16), four(time, clip >> 16, clip, header), 0);
        w.command<22>(w.in, four(0x71F, p.joints << 8 | p.channels, data, first), four(second, frame, handOver, decoder), four(0x202, joints, decoder, 0));
        return true;
    }
    if (kinds) storeMask(mask, m.mask[0]);
    if (kinds > 1) storeMask(mask + 16, m.mask[1]);
    w.countUse();
    const uint32_t data = w.fetch(w.in, UNLIKELY(m.own != 0) ? m.own : from, UNLIKELY(m.own != 0) ? masks : block);
    const uint32_t joints = UNLIKELY(m.own != 0) ? w.fetch(w.in, from + masks, part.bytes) : data + masks;
    w.command<22>(w.in, four(0x71F, p.joints << 8 | p.channels, data, first), four(second, 0, 0, decoder), four(0x202, joints, decoder, 0));
    return true;
}

/* A pose without joints, at the stack's place. The bytes of its mask come out of the game's constants (the game puts sixteen new
 * zeros into the job's memory for each one, and gives them back when the job is through). false: not done */
constexpr Addr kZeros = 0x005767F0;                              /* in the middle of a kilobyte of them */
PC_INLINE bool emptyCommands(ppu_context* c, JobWriter& w, const Pose& p, uint32_t depth)
{
    const __m128i none = loadMask(kZeros);
    if (UNLIKELY(p.parts != 1 || !_mm_testz_si128(none, none))) return false;
    if (UNLIKELY(!hasRoom(c, w, {4, 16, 1, 0, 0, 0}) || w.in.used + 8 > w.in.room)) return false;
    storeMask(p.masks + depth * 16, none);
    w.countUse();
    const uint32_t data = w.fetch(w.in, kZeros, 16);
    const uint32_t mask = 48 + (p.joints ? p.joints * 48 : ((p.channels + 3) & ~3u) * 4);     /* where a pose has it */
    w.command<8>(w.in, four(0x308, 16, data, load16(p.places + depth * 2) + mask), 0, 0);
    return true;
}

struct Blend {
    uint32_t a, b;                                               /* their depths in the stack */
    uint32_t intoB;                                              /* 1: the result replaces b */
    uint32_t mode, weight;                                       /* 2 = the joints of a only; a float's bits */
    Addr counts, weights;                                        /* 0, or for each part of the character: a halfword at +2, the address of weights per joint */
};

/* the weights per joint of one part, if there are some the job can use */
PC_INLINE uint32_t jointWeights(const Blend& m, uint32_t part, Addr* from)
{
    if (LIKELY(!m.counts)) return 0;
    const uint32_t n = load16(m.counts + part * 4 + 2);
    if (!n || !m.weights) return 0;
    *from = load32(m.weights + part * 4);
    return *from && !(*from & 15) ? n : 0;
}

/* 003FA538 blend two poses of the stack. false: not done: the game's own function has to do it (perhaps in a new job) */
PC_INLINE bool blendCommands(ppu_context* c, JobWriter& w, Addr context, const Pose& p, const Blend& m)
{
    const uint32_t a = m.a * p.parts, b = m.b * p.parts, decoder = load16(context + kDecoder);
    const uint32_t flags = (m.mode << 2 & 0x3FFFC) | m.intoB, joints = p.joints != 0;
    Addr from[2] = {0, 0};
    const uint32_t n0 = joints ? jointWeights(m, p.firstPart, &from[0]) : 0, n1 = p.channels ? jointWeights(m, p.firstPart + joints, &from[1]) : 0;
    const uint32_t bytes0 = n0 * 8, bytes1 = n1 * 8;
    const uint32_t halfwords = (joints ? n0 ? 9 : 7 : 0) + (p.channels ? n1 ? 9 : 7 : 0);
    /* room for both parts at once: what is asked for the second one comes after the first one's */
    const uint32_t transfers = p.channels ? pieces(bytes0) + (n1 != 0) : n0 != 0;
    const Need all = {halfwords, ((bytes0 + 15) & ~15u) + bytes1, transfers, 0, 0, 0};
    if (UNLIKELY(halfwords && !w.fits(halfwords, all.bytes, transfers, 0, 0, 0))) {
        /* the game asks for one part after the other: if the first one still fits, it is written before the job is closed */
        if (joints && p.channels && w.fits(n0 ? 9 : 7, bytes0, n0 != 0, 0, 0, 0)) return false;
        if (!roomFor(c, w, all)) return false;
    }
    if (UNLIKELY(w.in.used + (pieces(bytes0) + pieces(bytes1)) * 8 > w.in.room)) return false;

    if (m.mode != 2) {
        const Addr to = p.masks + (m.intoB ? b : a) * 16;
        for (uint32_t k = 0; k < p.parts * 16; k += 16)
            storeMask(to + k, _mm_or_si128(loadMask(p.masks + a * 16 + k), loadMask(p.masks + b * 16 + k)));
    }
    Addr placeA = p.places + a * 2, placeB = p.places + b * 2;
    const auto one = [&](uint32_t command, uint32_t count, uint32_t n, uint32_t bytes, Addr weights) {
        w.countUse();
        const uint64_t which = four(0, 0, load16(placeA), load16(placeB));
        if (LIKELY(!n))
            w.command<14>(w.in, which | four(command, count << 8 | flags, 0, 0), four(m.weight >> 16, m.weight, decoder, 0), 0);
        else {
            const uint32_t at = w.fetch(w.in, weights, bytes);
            w.command<18>(w.in, which | four(command + 0x200, count << 8 | flags | 2, 0, 0), four(m.weight >> 16, m.weight, decoder, n), four(at, 0, 0, 0));
        }
        placeA += 2;
        placeB += 2;
    };
    if (joints) one(0x622, p.joints, n0, bytes0, from[0]);
    if (p.channels) one(0x623, p.channels, n1, bytes1, from[1]);
    return true;
}

/* ---- the tree -------------------------------------------------------------------------------------------------- */

enum : uint32_t {
    kFailed = 0x40000000,                                        /* in a result: stop */
    kStackFull = 0xC00A0003, kUnknownNode = 0xC00A0004,
};

/* Poses without joints are left out of the commands: PS3_PC_EMPTY_POSES=0 writes them all, as the game does (the check does, too) */
bool s_leaveOut;
uint32_t s_leftOut;                                              /* (the main thread's only) */
__attribute__((noinline, cold)) void sayLeftOut() { fprintf(stderr, "[poses] %u clips had nothing for the pose they were asked for: left out, with their blends\n", s_leftOut); }
__attribute__((constructor)) void readSwitch()
{
    const char* e = getenv("PS3_PC_EMPTY_POSES");
    s_leaveOut = !(e && e[0] == '0') && !(getenv("PS3_PC_MAIN1_CHECK") && *getenv("PS3_PC_MAIN1_CHECK") != '0');
}

/* A node's first halfword: 1 = clip {time, clip, 0 or which joints of it}, 0x2002 = blend {left, right, mode, weight, two
 * tables of weights per joint}; its second one: negative if the right side needs the deeper stack */
struct Tree {
    ppu_context* c;
    Addr context, poseAt;
    Pose pose;
    JobWriter w;
    bool ready;                                                  /* w has the job's state (the memory's is old) */
    Addr noJoints = 0;                                           /* the last clip that has nothing for this pose */

    Tree(ppu_context* ctx, Addr contextAt, Addr at) : c(ctx), context(contextAt), poseAt(at), pose(at) { ready = w.load(context + JobWriter::kAt); }
    enum Later { kNoPoseYet };
    Tree(ppu_context* ctx, Addr contextAt, Addr at, Later) : c(ctx), context(contextAt), poseAt(at), pose() { ready = w.load(context + JobWriter::kAt); }
    ~Tree() { if (ready) w.store(); }

    /* the game's function for a node: r6 and up are set. It may send the job and begin a new one. */
    uint32_t game(void (*translated)(ppu_context*), uint32_t depth, uint32_t returnAddress)
    {
        c->gpr[4] = poseAt; c->gpr[5] = depth;
        return callGame(translated, returnAddress);
    }
    uint32_t callGame(void (*translated)(ppu_context*), uint32_t returnAddress)
    {
        if (ready) w.store();
        c->gpr[3] = context;
        callFunction(c, translated, returnAddress);
        ready = w.load(context + JobWriter::kAt);
        return (uint32_t)c->gpr[3];
    }

    /* empty: the pose has no joints, and no command was written for it */
    uint32_t clip(Addr node, uint32_t depth, bool* empty)
    {
        const Addr clipAt = load32(node + 8);
        Addr part;
        if (UNLIKELY(!findPart(pose, clipAt, &part))) {
            if (LIKELY(s_leaveOut && pose.parts == 1)) {
                noJoints = node;
                *empty = true;
                if (UNLIKELY(!(++s_leftOut & 0xFFFFF))) sayLeftOut();
                return 0;
            }
        } else if (LIKELY(ready && !g_checking) && LIKELY(clipCommands(c, w, context, pose, depth, clipAt, part, load32(node + 12), load32(node + 4)))) return 0;
        return gameClip(node, depth);
    }
    uint32_t gameClip(Addr node, uint32_t depth)
    {
        c->gpr[6] = load32(node + 8); c->gpr[8] = load32(node + 12); c->gpr[9] = 0; c->fpr[1] = loadFloat(node + 4);
        return game(func_003FAE70, depth, 0x003FD1B0);
    }

    uint32_t blend(Addr node, uint32_t a, uint32_t b, uint32_t intoB)
    {
        const Blend m = {a, b, intoB, load32(node + 0xC), load32(node + 0x10), load32(node + 0x14), load32(node + 0x18)};
        if (LIKELY(ready && !g_checking) && LIKELY(blendCommands(c, w, context, pose, m))) return 0;
        StackFrame f(c, 16);                                     /* the ninth and tenth argument */
        store32(f.room(), 0); store32(f.room() + 4, m.weights);
        store32(f.room() + 8, 0); store32(f.room() + 12, 0);
        c->gpr[6] = b; c->gpr[7] = intoB; c->gpr[8] = m.mode; c->gpr[9] = m.weights; c->gpr[10] = m.counts; c->fpr[1] = fromBits(m.weight);
        return game(func_003FA538, a, 0x003FD2FC);
    }

    /* the first error counts, or else the first result that is not 0 */
    static uint32_t both(uint32_t first, uint32_t second) { return second && (second & kFailed || !first) ? second : first; }

    /* 003FD108 writes the commands of this node and all below; its pose goes to the stack at depth. -> 0, or what went wrong */
    uint32_t commands(Addr node, uint32_t depth)
    {
        bool empty = false;
        const uint32_t result = build(node, depth, &empty);
        if (LIKELY(!empty) || (LIKELY(ready) && LIKELY(emptyCommands(c, w, pose, depth)))) return result;
        return both(result, gameClip(noJoints, depth));
    }

    /* The same, but a pose without joints is only said to be one. More than a quarter of all clips have nothing for the pose they are
     * asked for (the loose floats, the joints behind the first 128). Blended with such a pose the other one stays as it is, so
     * neither the pose nor the blend is written, and the other pose goes straight to where the result belongs. */
    uint32_t build(Addr node, uint32_t depth, bool* empty)
    {
        const uint32_t kind = load16(node);
        if ((kind & 0x3000) == 0x2000) {
            if (UNLIKELY(pose.depth <= (uint64_t)depth + 1)) return kStackFull;
            const uint32_t rightFirst = load16(node + 2) >> 15;  /* the side that goes first gets this depth, the other one the next */
            const Addr firstSide = load32(node + (rightFirst ? 8 : 4)), secondSide = load32(node + (rightFirst ? 4 : 8));
            const uint32_t mode = load32(node + 0xC);
            const bool adds = mode == 2;                         /* the right side is added to what the left one has: without that, nothing is left */
            uint32_t first, second;
            if (LIKELY(kind == 0x2002 && (mode < 2 || mode == 3 || (adds && !rightFirst)))) {
                bool noFirst = false, noSecond = false;
                first = build(firstSide, depth, &noFirst);
                if (UNLIKELY(first & kFailed)) return first;
                if (noFirst) {
                    if (adds) { *empty = true; return first; }
                    return both(first, build(secondSide, depth, empty));
                }
                second = build(secondSide, depth + 1, &noSecond);
                if (noSecond) return both(first, second);
            } else {
                first = commands(firstSide, depth);
                if (UNLIKELY(first & kFailed)) return first;
                second = commands(secondSide, depth + 1);
            }
            const uint32_t so_far = both(first, second);
            if (UNLIKELY(second & kFailed)) return so_far;
            const uint32_t a = depth + rightFirst, b = depth + !rightFirst;
            if (LIKELY(kind == 0x2002)) return both(so_far, blend(node, a, b, rightFirst));
            if (kind != 0x2004) return kUnknownNode;
            c->gpr[6] = b; c->gpr[7] = depth; c->gpr[8] = load32(node + 0x10); c->gpr[9] = load32(node + 0xC);
            return both(so_far, game(func_003F7198, a, 0x003FD33C));
        }
        if (LIKELY(kind == 1)) return clip(node, depth, empty);
        if ((kind & 0x3000) == 0x1000) {                         /* a pose that is changed */
            const uint32_t below = commands(load32(node + 4), depth);
            if (UNLIKELY(below & kFailed)) return below;
            const uint32_t w8 = load32(node + 8), w12 = load32(node + 12);
            switch (kind) {
            case 0x1003:
                c->gpr[6] = w8; c->gpr[7] = w12; c->gpr[8] = load32(node + 0x10);
                return both(below, game(func_003FA180, depth, 0x003FD4B4));
            case 0x1004:
                c->gpr[6] = w12; c->gpr[7] = w8;
                return both(below, game(func_003F7108, depth, 0x003FD4D0));
            case 0x1000:
                c->gpr[6] = w12; c->gpr[7] = load32(node + 0x10); c->gpr[8] = w8;
                return both(below, game(func_003FBEE8, depth, 0x003FD494));
            default: return kUnknownNode;
            }
        }
        if (kind == 0) {
            c->gpr[6] = load32(node + 8); c->gpr[7] = load32(node + 12); c->gpr[8] = load32(node + 4);
            return game(func_003FC710, depth, 0x003FD1B0);
        }
        if (kind == 4) {
            c->gpr[6] = load32(node + 8); c->gpr[7] = load32(node + 4);
            return game(func_003F7108, depth, 0x003FD1B0);
        }
        return kUnknownNode;
    }

    /* 003FB830 the joints and floats that no clip has given anything stand as they do in the skeleton: from the first such joint to
     * the last one they are fetched in one piece, and the job takes those that are missing. -> 0, or what went wrong */
    uint32_t restPose(Addr restJoints, Addr restChannels)
    {
        const uint32_t firstJoint = load16(pose.setAt + 4), firstChannel = load16(pose.setAt + 6);
        for (uint32_t part = 0; part < 2; part++) {
            const uint32_t count = part ? pose.channels : pose.joints;
            if (!count) continue;
            const uint32_t k = part && pose.joints;              /* its place in the pose */
            const Addr mask = pose.masks + 16 * k;
            uint64_t high = load64(mask), low = load64(mask + 8);
            const uint64_t noHigh = ~high & ~0ull << (count < 64 ? 64 - count : 0), noLow = count > 64 ? ~low & ~0ull << (128 - count) : 0;
            if (LIKELY(!(noHigh | noLow))) continue;
            uint32_t first = noHigh ? (uint32_t)__builtin_clzll(noHigh) : 64 + (uint32_t)__builtin_clzll(noLow);
            const uint32_t last = noLow ? 127 - (uint32_t)__builtin_ctzll(noLow) : 63 - (uint32_t)__builtin_ctzll(noHigh);
            const uint32_t place = load16(pose.places + 2 * k);
            uint32_t bytes;
            Addr from;
            if (part) {                                          /* floats go by fours */
                first &= ~3u;
                bytes = 4 * ((last & ~3u) - first + 4);
                from = restChannels + 4 * (firstChannel + first);
            } else {
                bytes = 48 * (last - first + 1);
                from = restJoints + 48 * (firstJoint + first);
            }
            if (UNLIKELY(!ready || !hasRoom(c, w, {part ? 4u : 5u, bytes, 1, 0, 0, 0}))) {
                c->gpr[6] = restChannels;
                return game(func_003FB830, restJoints, 0x003FD59C);
            }
            w.countUse();
            const uint32_t data = w.fetch(w.in, from, bytes);
            if (part) w.command<8>(w.in, four(0x325, first << 8 | count, data, place), 0, 0);
            else w.command<10>(w.in, four(0x424, first << 8 | count, data, place), four(load16(context + kDecoder), 0, 0, 0), 0);
            store64(mask, high | noHigh);                        /* (for the game's version, if the job is full after the first part) */
            store64(mask + 8, low | noLow);
        }
        return 0;
    }

    /* The clips lie all over the memory, and of each one three things are needed that lead from one to the next: its header,
     * the entry of its part, the masks in the data. Asks for all clips' headers first, then for all entries, then all masks. */
    void prefetchClips(Addr node) const
    {
        enum { kMost = 24 };
        Addr clips[kMost], parts[kMost];
        int n = 0;
        for (;;) {
            const uint32_t kind = load16(node);
            if (kind == 1) { if (n < kMost) prefetch(clips[n++] = load32(node + 8)); break; }
            if (kind != 0x2002) break;
            const Addr right = load32(node + 8);
            if (load16(right) == 1 && n < kMost) prefetch(clips[n++] = load32(right + 8));
            node = load32(node + 4);
        }
        int found = 0;
        for (int i = 0; i < n; i++)
            if (findPart(pose, clips[i], &parts[found])) { prefetch(parts[found]); clips[found++] = clips[i]; }
        for (int i = 0; i < found; i++) prefetch(clips[i] + load32(parts[i]));
    }
};

}   /* namespace */

/* 003FAE70 (context, pose, depth, clip, -, which joints or 0, where to note the command's place or 0, time) */
bool clip_commands(ppu_context* c)
{
    const Addr context = argInt(c, 3), pose = argInt(c, 4);
    if (UNLIKELY(argInt(c, 9) || (argInt(c, 8) && g_rehearsal))) return false;      /* (the check does not know the masks' place) */
    JobWriter w;
    const Pose p(pose);
    Addr part;
    if (UNLIKELY(!findPart(p, argInt(c, 6), &part))) return false;
    if (UNLIKELY(!w.load(context + JobWriter::kAt))) return false;
    if (UNLIKELY(!clipCommands(c, w, context, p, argInt(c, 5), argInt(c, 6), part, argInt(c, 8), bitsOf((float)c->fpr[1])))) return false;
    w.store();
    returnInt(c, 0);
    return true;
}

/* 003FA538 (context, pose, depth of a, of b, 0: into a, mode, weights per joint, their counts, the weights again on the
 * stack, there also where to note the command's place or 0; weight) */
bool blend_commands(ppu_context* c)
{
    const Addr context = argInt(c, 3), pose = argInt(c, 4), stack = argInt(c, 1) + 0x70;
    if (UNLIKELY(load32(stack + 12))) return false;
    JobWriter w;
    if (UNLIKELY(!w.load(context + JobWriter::kAt))) return false;
    const Blend m = {argInt(c, 5), argInt(c, 6), argInt(c, 7) != 0, argInt(c, 8), bitsOf((float)c->fpr[1]), argInt(c, 10), load32(stack + 4)};
    if (UNLIKELY(!blendCommands(c, w, context, Pose(pose), m))) return false;
    w.store();
    returnInt(c, 0);
    return true;
}

/* 003FD108 the commands of a whole tree (context, pose, depth, node). Declines when the game keeps statistics. */
bool tree_commands(ppu_context* c)
{
    const Addr context = argInt(c, 3), pose = argInt(c, 4), node = argInt(c, 6);
    if (UNLIKELY(load32(context + kStatistics))) return false;
    uint32_t result;
    {
        Tree tree(c, context, pose);
        tree.prefetchClips(node);
        result = tree.commands(node, argInt(c, 5));
    }
    c->gpr[3] = result;
    return true;
}

/* ---- places in the job's memory --------------------------------------------------------------------------------- */

/* The context begins with a list of what lies where in the job's memory. Poses and what else goes from job to job grow from its
 * begin, what is needed for a while from its end. A table has the entries in the order of their places, the first ones
 * from its begin on, the last ones from its end back; an entry: {kind, its first joint, how many, which pose of the stack,
 * where, how long, -, the next free entry}. */
namespace {
namespace places {
enum : uint32_t { kFree = 4, kTable = 8, kEnd = 0x10, kBase = 0x18, kLow = 0x20, kHigh = 0x28, kLowCount = 0x30, kHighCount = 0x38, kRoom = 0x40, kMost = 0x50 };
enum : uint32_t { eKind = 0, eFirst = 4, eCount = 8, eDepth = 0xC, eAt = 0x10, eBytes = 0x14, eNext = 0x1C };

PC_INLINE uint32_t count(Addr list, uint32_t which) { return load32(list + which + 4); }      /* (64 bits, the upper half is 0) */
PC_INLINE void setCount(Addr list, uint32_t which, uint32_t n) { store64(list + which, n); }
PC_INLINE Addr slot(Addr list, uint32_t i) { return load32(list + kTable) + 4 * i; }

/* 0: there is none (the game then makes more of them) */
PC_INLINE Addr newEntry(Addr list, uint32_t kind, uint32_t first, uint32_t howMany, uint32_t depth, uint32_t at, uint32_t bytes)
{
    const Addr e = load32(list + kFree);
    if (UNLIKELY(!e)) return 0;
    store32(list + kFree, load32(e + eNext));
    store32(e + eKind, kind);
    store32(e + eFirst, first);
    store32(e + eCount, howMany);
    store32(e + eDepth, depth);
    store32(e + eAt, at);
    store32(e + eBytes, bytes);
    return e;
}
PC_INLINE void freeEntry(Addr list, Addr e)
{
    store32(e + eNext, load32(list + kFree));
    store32(list + kFree, e);
}
/* statistics: the most entries there were */
PC_INLINE void noteMost(Addr list, uint32_t entries)
{
    const Addr sums = load32(list + kMost);
    if (LIKELY(!sums) || load32(sums + 0x30) >= entries) return;
    store32(sums + 0x30, entries);
    store32(sums + 0x34, 36 * entries);
}
PC_INLINE uint32_t asPlace(Addr list, uint32_t at) { return (at | load32(list + kBase + 4)) & 0xFFFF; }

/* 003EF048 from the end. false: no room, nothing changed */
PC_INLINE bool fromEnd(Addr list, uint32_t bytes, uint32_t kind, uint32_t first, uint32_t howMany, uint32_t depth, uint32_t* place)
{
    const uint64_t high = load64(list + kHigh);
    if (UNLIKELY(load64(list + kLow) + bytes > high)) return false;
    const uint32_t at = (uint32_t)high - bytes;
    const Addr e = newEntry(list, kind, first, howMany, depth, at, bytes);
    if (UNLIKELY(!e)) return false;
    const uint32_t others = count(list, kHighCount);
    store32(slot(list, count(list, kRoom) - others - 1), e);
    store64(list + kHigh, high - bytes);
    setCount(list, kHighCount, others + 1);
    noteMost(list, count(list, kLowCount) + others + 1);
    *place = asPlace(list, at);
    return true;
}

/* 003EF188 from the begin. false: no room, nothing changed */
PC_INLINE bool fromBegin(Addr list, uint32_t bytes, uint32_t kind, uint32_t first, uint32_t howMany, uint32_t depth, uint32_t* place)
{
    const uint64_t low = load64(list + kLow);
    if (UNLIKELY(low + bytes > load64(list + kHigh))) return false;
    const Addr e = newEntry(list, kind, first, howMany, depth, (uint32_t)low, bytes);
    if (UNLIKELY(!e)) return false;
    const uint32_t others = count(list, kLowCount);
    store32(slot(list, others), e);
    store64(list + kLow, low + bytes);
    setCount(list, kLowCount, others + 1);
    noteMost(list, count(list, kHighCount) + others + 1);
    *place = asPlace(list, (uint32_t)low);
    return true;
}

/* 003EE598 the entry at a place, or -1 */
PC_INLINE uint32_t find(Addr list, uint32_t at)
{
    if (at < load64(list + kLow)) {
        const uint32_t n = count(list, kLowCount);
        for (uint32_t i = 0; i < n; i++) {
            const uint32_t its = load32(load32(slot(list, i)) + eAt);
            if (at <= its) return at == its ? i : ~0u;
        }
        return ~0u;
    }
    if (at < load64(list + kHigh)) return ~0u;
    const uint32_t room = count(list, kRoom), n = count(list, kHighCount);
    for (uint32_t i = 1; i <= n; i++) {
        const uint32_t its = load32(load32(slot(list, room - i)) + eAt);
        if (at >= its) return at == its ? room - i : ~0u;
    }
    return ~0u;
}
/* 003EEA48 gives a place back. false: it is not one */
PC_INLINE bool giveBack(Addr list, uint32_t at)
{
    const uint32_t i = find(list, at), room = count(list, kRoom);
    if (UNLIKELY(i >= room)) return false;
    const Addr table = load32(list + kTable), e = load32(table + 4 * i);
    const uint32_t low = count(list, kLowCount);
    if (i < low) {
        if (i + 1 == low) {
            const Addr before = i ? load32(table + 4 * (i - 1)) : 0;
            store64(list + kLow, before ? (uint32_t)(load32(before + eAt) + load32(before + eBytes)) : 0);
        } else for (uint32_t k = i; k + 1 < low; k++) store32(table + 4 * k, load32(table + 4 * (k + 1)));
        setCount(list, kLowCount, low - 1);
        store32(table + 4 * (low - 1), 0);
    } else {
        const uint32_t high = count(list, kHighCount), first = room - high;
        if (i == first) store64(list + kHigh, room - 1 <= i ? load64(list + kEnd) : load32(load32(table + 4 * (i + 1)) + eAt));
        else for (uint32_t k = i; k > first; k--) store32(table + 4 * k, load32(table + 4 * (k - 1)));
        setCount(list, kHighCount, high - 1);
        store32(table + 4 * first, 0);
    }
    freeEntry(list, e);
    return true;
}
/* 003EF740 poses that lie one behind the other and go on with the next joints become one; only among the first entries.
 * -> how long it is, 0: there is none at this place */
PC_INLINE uint32_t join(Addr list, uint32_t i)
{
    const uint32_t n = count(list, kLowCount);
    const Addr table = load32(list + kTable), e = load32(table + 4 * i);
    const uint32_t kind = load32(e + eKind);
    uint32_t next = i + 1, joints = load32(e + eCount), bytes = load32(e + eBytes);
    for (; next < n; next++) {
        const Addr other = load32(table + 4 * next);
        if (load32(other + eKind) != kind || load32(other + eAt) != load32(e + eAt) + bytes || load32(other + eFirst) != load32(e + eFirst) + joints) break;
        joints += load32(other + eCount);
        bytes += load32(other + eBytes);
        freeEntry(list, other);
    }
    const uint32_t gone = next - i - 1;
    if (!gone) return bytes;
    store32(e + eCount, joints);
    store32(e + eBytes, bytes);
    for (uint32_t k = next; k < n; k++) store32(table + 4 * (k - gone), load32(table + 4 * k));
    for (uint32_t k = n - gone; k < n; k++) store32(table + 4 * k, 0);
    setCount(list, kLowCount, n - gone);
    return bytes;
}
}   /* namespace places */

enum : uint32_t { kPoseJoints = 0xF4, kPoseChannels = 0xF6 };      /* of the context: the places of the finished pose */
enum : uint32_t { kNoPose = 0xC00A0001, kNoRoom = 0xC00A0002, kNothing = 0xC00A0003 };

/* 003FD4D8 one set of joints of a character. The stack of its poses lies at the begin of the job's memory; the lowest one stays there
 * as the result. The game makes two entries for each pose of the stack (it and its mask) and takes all but the first back
 * at the end; here only the one that stays is made. */
struct PoseSet {
    uint32_t joints, channels, parts, jointBytes, channelBytes, stride;
    explicit PoseSet(Addr set)
    {
        joints = load8(set); channels = load8(set + 1);
        jointBytes = joints * 48;
        channelBytes = ((channels + 3) & ~3u) * 4;
        parts = (joints != 0) + (channels != 0);
        stride = (joints ? jointBytes + 64 : 0) + (channels ? channelBytes + 64 : 0);      /* a mask lies 16 bytes long 48 behind its pose */
    }
};
/* false: something is not as usual, nothing changed */
PC_INLINE bool poseSet(Tree& tree, Addr skeleton, Addr root, uint32_t depth, uint32_t number, uint32_t* result)
{
    using namespace places;
    const Addr list = tree.context, setAt = skeleton + load32(skeleton + 0x48) + 8 * number, pose = tree.poseAt;
    const PoseSet set(setAt);
    if (UNLIKELY(!set.parts || set.parts != load8(setAt + 2) || depth > 32)) return false;
    const uint32_t low = (uint32_t)load64(list + kLow), entries = count(list, kLowCount), high = count(list, kHighCount), all = 2 * set.parts * depth;
    const Addr spare = load32(list + kFree);
    if (UNLIKELY(low + set.stride * depth > load64(list + kHigh) || all + entries + high > count(list, kRoom))) return false;
    if (UNLIKELY(!asPlace(list, low) || !spare || (set.parts > 1 && !load32(spare + eNext)))) return false;

    const Addr at = pose + 32, masks = at + ((2 * depth * set.parts + 15) & ~15u);
    store32(pose, at); store32(pose + 4, masks); store32(pose + 8, skeleton); store32(pose + 12, setAt);
    store64(pose + 16, number); store64(pose + 24, depth);
    /* (with joints and floats the game goes on by twice the length of a pose, past the end of what it has asked for) */
    const uint32_t step = LIKELY(s_leaveOut) ? set.stride : set.stride * set.parts;
    uint32_t place = asPlace(list, low);
    for (uint32_t d = 0; d < depth; d++, place += step) {
        store16(at + 2 * d * set.parts, (uint16_t)place);
        if (set.parts > 1) store16(at + 4 * d + 2, (uint16_t)(place + set.jointBytes + 64));
    }
    uint32_t mine = entries, end = low;
    if (set.joints) {
        store32(slot(list, mine++), newEntry(list, 1, load16(setAt + 4), set.joints, 0, low, set.jointBytes));
        end = low + set.jointBytes;
    }
    if (set.channels) {
        const uint32_t from = set.joints ? end + 64 : low;
        store32(slot(list, mine++), newEntry(list, 2, load16(setAt + 6), set.channels, 0, from, set.channelBytes));
        end = from + set.channelBytes;
    }
    setCount(list, kLowCount, mine);
    store64(list + kLow, low + set.stride * depth);
    noteMost(list, all + entries + high);

    tree.pose = Pose(pose);
    tree.prefetchClips(root);
    uint32_t r = tree.commands(root, 0);
    if (LIKELY(!(r & kFailed))) r = Tree::both(r, tree.restPose(skeleton + load32(skeleton + 0x2C), skeleton + load32(skeleton + 0x30)));

    if (LIKELY(count(list, kLowCount) == mine)) store64(list + kLow, end);
    if (set.joints && !load16(setAt + 4)) store16(list + kPoseJoints, load16(at));
    if (set.channels && !load16(setAt + 6)) store16(list + kPoseChannels, load16(at + (set.joints ? 2 : 0)));
    *result = r;
    return true;
}
/* 003F81A8 the sets' poses become one. -> 0, or what is wrong */
PC_INLINE uint32_t joinSets(Addr context, uint32_t howMany, uint32_t bytes, uint32_t where)
{
    if (!howMany) return 0;
    const uint32_t place = load16(context + where);
    if (UNLIKELY(!place)) return kNothing;
    const uint32_t i = places::find(context, place & 0xFFF0);
    if (UNLIKELY(i >= places::count(context, places::kLowCount))) return kNoRoom;      /* (a pose lies at the begin) */
    return places::join(context, i) == bytes ? 0 : (uint32_t)kNoRoom;
}

}   /* namespace */

/* 003EF048 a place from the end of the job's memory (r3: the list): bytes, kind, first joint, how many, which -> it, or 0 */
bool place_from_end(ppu_context* c)
{
    uint32_t place;
    if (UNLIKELY(!places::fromEnd(argInt(c, 3), argInt(c, 4), argInt(c, 5), argInt(c, 6), argInt(c, 7), argInt(c, 8), &place))) return false;
    returnInt(c, place);
    return true;
}
/* 003EEA48 gives the place at r4 back -> 1, or 0 */
bool place_free(ppu_context* c)
{
    returnInt(c, places::giveBack(argInt(c, 3), argInt(c, 4)));
    return true;
}

/* 003FD620 the commands for a whole character: context, skeleton, the tree of its clips. -> 0, or what went wrong.
 * Declines when the game keeps statistics. */
bool character_commands(ppu_context* c)
{
    const Addr context = argInt(c, 3), skeleton = argInt(c, 4), root = argInt(c, 5);
    if (UNLIKELY(load32(context + kStatistics) || !load16(context + places::kBase + 6))) return false;
    const uint32_t depth = load8(root + 3), sets = load8(skeleton + 0x14);
    if (UNLIKELY(!depth)) return false;
    uint32_t scratch;
    if (UNLIKELY(!places::fromEnd(context, 0x1380, 0, 0, 0x1380, 0, &scratch))) return false;
    store16(context + kDecoder, (uint16_t)scratch);

    uint32_t result = 0;
    {
        const uint32_t kMostPoses = 2 * 32;
        StackFrame f(c, 32 + (2 + 16) * kMostPoses);             /* the stack of poses: Pose, its places, its masks */
        Tree tree(c, context, f.room(), Tree::kNoPoseYet);
        for (uint32_t i = 0; i < sets; i++) {
            uint32_t r;
            if (UNLIKELY(!poseSet(tree, skeleton, root, depth, i, &r))) {
                c->gpr[4] = skeleton; c->gpr[5] = root; c->gpr[6] = depth; c->gpr[7] = i;
                r = tree.callGame(func_003FD4D8, 0x003FD6CC);
            }
            result = Tree::both(result, r);
            if (UNLIKELY(r & kFailed)) break;
        }
    }
    if (LIKELY(!(result & kFailed))) {
        uint32_t r = joinSets(context, load16(skeleton + 0x12), ((load16(skeleton + 0x12) + 3u) * 4) & 0x7FFF0, kPoseChannels);
        if (LIKELY(!r)) r = joinSets(context, load16(skeleton + 0x10), 48 * load16(skeleton + 0x10), kPoseJoints);
        result = Tree::both(result, r);
    }
    places::giveBack(context, load16(context + kDecoder) & 0xFFF0);
    store16(context + kDecoder, 0);
    returnInt(c, result);
    return true;
}

/* 003F33A8 a step by a program of its own (a look, a foot on the ground). r3: the job, r4: where it has the program, r5: what the
 * program gets: {how many, bytes, -, -, transfers, halfwords of commands; +0x21C twelve bytes each: how it is given, and two words}.
 * The job reads a list of halfwords: numbers, or where it has what was fetched. -> 1, 0: no memory */
bool module_command(ppu_context* c)
{
    enum : uint32_t { kFetched = 1, kCopied = 2, kLooked = 3, kFetchedParts = 4, kCopiedParts = 5, kList = 6 };
    const Addr job = argInt(c, 3), given = argInt(c, 5);
    const uint32_t program = argInt(c, 4) & 0xFFFF, count = load32(given);      /* (r4 is another's after the first call below) */
    JobWriter w;
    if (UNLIKELY(count > 8 || !w.load(job) || w.sums)) return false;
    /* what is copied has to begin at 16 bytes: the game then copies whole sixteens, else it fills up with zeros */
    const auto whole = [](Addr from, uint32_t bytes) { return !(from & 15) && bytes > 2; };
    uint32_t pieceCount = 0;
    for (uint32_t i = 0; i < count; i++) {
        const Addr item = given + 0x21C + 12 * i;
        const uint32_t how = load32(item), a = load32(item + 4), b = load32(item + 8);
        if (UNLIKELY(how == kLooked || how == kList || (how == kCopied && !whole(b, a)))) return false;
        if (how == kFetched) pieceCount += pieces(a);
        if (how == kCopied) pieceCount += pieces(a);
        if (how != kFetchedParts && how != kCopiedParts) continue;
        const uint32_t parts = b > 1 ? b : 1;
        if (UNLIKELY(parts > 64)) return false;
        for (uint32_t k = 0; k < parts; k++) {
            if (UNLIKELY(how == kCopiedParts && !whole(load32(a + 8 * k + 4), load32(a + 8 * k)))) return false;
            pieceCount += pieces(load32(a + 8 * k));
        }
    }
    if (UNLIKELY(!hasRoom(c, w, {load32(given + 20) + 3, load32(given + 4), load32(given + 16), 0, 0, 0}))) return false;
    if (UNLIKELY(w.in.used + 8 * (pieceCount + 2) > w.in.room)) return false;

    bool noMemory = false;
    const auto placeFor = [&](uint32_t bytes) -> Addr {
        Addr list = placeForList(job, bytes, false, 16);
        if (LIKELY(list)) return list;
        w.store();                                               /* the manager has to look further */
        c->gpr[3] = job; c->gpr[4] = bytes; c->gpr[5] = 0; c->gpr[6] = 16;
        callFunction(c, func_003F0800, 0x003F0C54);
        list = argInt(c, 3);
        w.load(job);
        noMemory = !list;
        return list;
    };
    const auto copied = [&](Addr from, uint32_t bytes) -> uint32_t {
        const uint32_t all = (bytes + 15) & ~15u;
        const Addr list = placeFor(all);
        if (UNLIKELY(!list)) return 0;
        for (uint32_t k = 0; k < all; k += 16) storeMask(list + k, loadMask(from + k));
        return w.fetch(w.in, list, all);
    };
    w.uses = (w.uses & 0x7FFFFFFF) + 1;
    uint16_t places[8] = {};
    for (uint32_t i = 0; i < count && !noMemory; i++) {
        const Addr item = given + 0x21C + 12 * i;
        const uint32_t how = load32(item), a = load32(item + 4), b = load32(item + 8);
        uint32_t place;
        if (how == kFetched) place = w.fetch(w.in, b, a);
        else if (how == kCopied) place = copied(b, a);
        else if (how == kFetchedParts || how == kCopiedParts) {  /* one behind the other; the first one's place */
            place = how == kFetchedParts ? w.fetch(w.in, load32(a + 4), load32(a)) : copied(load32(a + 4), load32(a));
            for (uint32_t k = 1; k < b && !noMemory; k++)
                if (how == kFetchedParts) w.fetch(w.in, load32(a + 8 * k + 4), load32(a + 8 * k));
                else copied(load32(a + 8 * k + 4), load32(a + 8 * k));
        } else place = load16(item + 4);
        places[i] = (uint16_t)place;
    }
    uint32_t list = 0;
    if (count && !noMemory)
        if (const Addr at = placeFor(16)) {
            storeHalfwords<16>(at, four(places[0], places[1], places[2], places[3]), four(places[4], places[5], places[6], places[7]), 0);
            list = w.fetch(w.in, at, 16);
        }
    if (LIKELY(!noMemory)) {
        w.command<6>(w.in, four(0x206, program, list, 0), 0, 0);
        w.uses |= 0x80000000;
    }
    w.store();
    returnInt(c, !noMemory);
    return true;
}

/* ---- the memory of all this ------------------------------------------------------------------------------------- */

/* 003FF4E8 memory from the manager (r3): bytes (r4), alignment (r5), kind (r6). Here: what needs only its own fields. */
bool animation_allocate(ppu_context* c)
{
    using namespace memory;
    const Addr manager = argInt(c, 3);
    const uint32_t bytes = argInt(c, 4);
    Addr got = 0;
    switch (argInt(c, 6)) {
    case 2: {
        const int which = freeScratch(manager, bytes);
        if (UNLIKELY(which < 0)) return false;
        got = takeScratch(manager, which, bytes);
        break;
    }
    case 3:
        got = entryList(manager, bytes, argInt(c, 5));
        if (UNLIKELY(!got)) return false;
        break;
    case 4:
        got = finishedList(manager, bytes, argInt(c, 5));
        if (UNLIKELY(!got)) return false;
        break;
    case 7: {                                                    /* a tree begins */
        const uint32_t flags = load32(manager + kFlags);
        if (UNLIKELY(!(flags & 8))) return false;
        store32(manager + kTreeLast, 0);
        store32(manager + kTree, 0);
        store32(manager + kFlags, flags & ~8u);
        got = load32(load32(manager + kStack) + 12);
        break;
    }
    case 8: {
        const uint32_t before = load32(manager + kEntriesSize), size = before < bytes ? (bytes + 255) & ~255u : before, flags = load32(manager + kFlags);
        const Addr block = load32(manager + kStackEntries);
        if (UNLIKELY(!(flags & 16) || size >= load32(block + 8))) return false;
        if (UNLIKELY(size != before)) store32(manager + kEntriesSize, size);
        store32(manager + kFlags, flags & ~16u);
        got = load32(block + 12);
        break;
    }
    case 9:
        got = growTree(manager, bytes);
        if (UNLIKELY(!got)) return false;
        break;
    default: return false;
    }
    returnAddr(c, got);
    return true;
}

bool list_place(ppu_context* c)
{
    const Addr list = placeForList(argInt(c, 3), argInt(c, 4), argInt(c, 5) != 0, argInt(c, 6));
    if (UNLIKELY(!list)) return false;
    returnAddr(c, list);
    return true;
}

/* 003F22E0 the job under construction is full or done -> 1, 0: no memory. The job before it is finished: its list goes to a
 * place of its own, and the one before that learns where. Then this one takes the other's place, with its transfers behind
 * its commands; the buffers go round. */
namespace {
Closed closeJob(ppu_context* c, Addr job)
{
    if (UNLIKELY(!plainPages(job, JobWriter::kBytes))) return kNotClosed;
    List in, before;
    in.load(job + JobWriter::kIn);
    before.load(job + JobWriter::kBefore);
    const uint32_t closed = load32(job + kJobClosed), used = before.used, commandBytes = before.write - before.commands;
    if (UNLIKELY(((used | in.used | in.entries) & 7) || ((before.entries | before.commands) & 15))) return kNotClosed;

    uint32_t listBytes = 0, mark = 0;
    bool marked = false;                                         /* the commands need an end mark */
    if (used) {
        mark = load32(before.entries + closed + 8);
        marked = commandBytes > mark;
        listBytes = used + (used & 15 ? 8 : 16);                 /* the transfers end with an empty one, or two */
        if (UNLIKELY(before.room < listBytes)) return kNotClosed;
    }
    const uint32_t end = (commandBytes + (marked ? 2 : 0) + 15) & ~15u, needed = ((in.used + 16) & ~15u) + end + 16;
    const bool grows = needed > before.commandRoom;
    const Addr buffers = load32(job + 0x10);
    int buffer = -1;                                             /* a job's first list has no buffer yet: one of the manager's */
    if (grows) {
        if (LIKELY(!before.commands && memory::isKnown(buffers) && load32(job + 0xC) == buffers + 4)) buffer = memory::freeScratch(buffers, needed & ~15u);
        if (UNLIKELY(buffer < 0 && g_rehearsal)) return kNotClosed;   /* (a new one is made only once) */
    }

    if (used) {
        const Addr link = load32(job + kJobLink), list = placeForList(job, listBytes, !link, 16);
        if (UNLIKELY(!list)) return kNotClosed;
        if (marked) store16(before.write, 0);
        for (uint32_t i = used; i < listBytes; i += 4) store32(before.entries + i, 0);
        if (LIKELY(plainPages(list, listBytes))) {
            memcpy(vm_base + list, vm_base + before.entries, listBytes);
            storedPages(list, listBytes);
        } else for (uint32_t i = 0; i < listBytes; i += 4) store32(list + i, load32(before.entries + i));
        const Addr sums = load32(job + kJobSums);
        if (sums) {                                              /* statistics */
            const uint32_t bytes = (listBytes + 27) & ~15u;
            store32(sums + 0x14, load32(sums + 0x14) + 1);
            store32(sums + 0x18, load32(sums + 0x18) + bytes);
            if (load32(sums + 0x20) < bytes) store32(sums + 0x20, bytes);
            if (load32(sums + 0x24) < closed) store32(sums + 0x24, closed);
            if (load32(sums + 0x2C) < listBytes) store32(sums + 0x2C, listBytes);
        }
        if (!link) store32(list + 0x14, list);                   /* the first one of all begins with itself */
        else {
            store32(link + 4, list);
            store32(link, listBytes);
        }
        if (sums) {
            const uint32_t bytes = link ? listBytes : 16;
            store32(sums + 8, load32(sums + 8) + 128 + (((list + bytes - 1) & ~127u) - (list & ~127u)));
            store32(sums, load32(sums) + bytes);
        }
        const Addr head = list + closed;                         /* {bytes it fetches, + its commands, where the mark is, bytes of transfers} */
        store32(head, before.bytes);
        store32(head + 12, listBytes - closed - 16);
        store32(head + 8, marked ? mark + before.bytes : 0);
        store32(head + 4, end + before.bytes);
        store32(job + kJobLink, list + used);
    }

    store32(job + JobWriter::kUses, load32(job + JobWriter::kUses) | 0x80000000);
    store32(job + kJobOpen, end + before.bytes);
    store32(job + kJobClosed, end);
    List now = {in.number, in.bytes, end, before.write + (marked ? 2 : 0), before.commands, before.commandRoom, before.commands, before.commandRoom};
    if (LIKELY(buffer >= 0)) {
        now.entries = memory::takeScratch(buffers, buffer, needed & ~15u);
        now.room = load32(buffers + memory::kScratchSize);
    } else if (UNLIKELY(grows)) {
        now.storeAll(job + JobWriter::kBefore);
        storedPages(job, JobWriter::kBytes);
        c->gpr[3] = job; c->gpr[4] = needed & ~15u;
        callFunction(c, func_003F0148, 0x003F2E0C);
        if (!(uint8_t)c->gpr[3]) return kNoMemory;
        now.entries = load32(job + JobWriter::kBefore + 16);
        now.room = load32(job + JobWriter::kBefore + 20);
    }
    const Addr head = now.entries + end;
    store32(head, 0);
    store32(head + 4, 0);
    store32(head + 8, in.write - in.commands);
    store32(head + 12, 0);
    if (in.used) {
        if (LIKELY(plainPages(head + 16, in.used))) {
            memmove(vm_base + head + 16, vm_base + in.entries, in.used);
            storedPages(head + 16, in.used);
        } else for (uint32_t i = 0; i < in.used; i += 4) store32(head + 16 + i, load32(in.entries + i));
    }
    now.used = end + in.used + 16;
    now.write = in.write;
    now.commands = in.commands;
    now.commandRoom = in.commandRoom;
    now.storeAll(job + JobWriter::kBefore);
    const List fresh = {in.number + 1, 0, 0, before.entries, in.entries, in.room, before.entries, before.room};
    fresh.storeAll(job + JobWriter::kIn);
    storedPages(job, JobWriter::kBytes);
    return kClosed;
}
}   /* namespace */

bool job_close(ppu_context* c)
{
    const Closed closed = closeJob(c, argInt(c, 3));
    if (UNLIKELY(closed == kNotClosed)) return false;
    returnInt(c, closed == kClosed);
    return true;
}

/* for list_reserve: what still comes from the game's own code */
bool job_room(ppu_context* c, Addr job, uint32_t halfwords, uint32_t bytes, uint32_t transfers, uint32_t beforeHalfwords, uint32_t beforeBytes, uint32_t beforeTransfers)
{
    JobWriter w;
    if (UNLIKELY(!w.load(job)) || !roomFor(c, w, {halfwords, bytes, transfers, beforeHalfwords, beforeBytes, beforeTransfers})) return false;
    w.uses = (w.uses & 0x7FFFFFFF) + 1;
    w.store();
    return true;
}

/* ---- a character's whole job --------------------------------------------------------------------------------------
 *
 * 003F6FB8: a job is begun, the tree's commands are written into it, then what is done with the pose: the steps that change it (a
 * look, a foot on the ground, a hand on a ledge), its floats, the matrices of all joints, where they go; then the job is closed and
 * its lists get places of their own. The game does this in some forty functions that hand the job's fields to each other in
 * memory. Here they stay in registers from one step to the next, and nothing is asked for that is known.
 *   PS3_PC_MAIN1_OFF=003F6FB8   the game's own begin and end; ...,003F6C28 also its own steps in between */
namespace {

/* Of the context: more places in the job's memory (16 bits, 0: none) */
enum : uint32_t { kFloats = 0xF8, kMatrices = 0xFA, kScales = 0xFE, kHead = 0x100 };
/* Of the skeleton: how many of each thing a character has, and where the tables lie (from its begin) */
enum : uint32_t {
    kJoints = 0xC, kMoreMatrices = 0xE, kChannels = 0x12, kBlocks = 0x16, kFirstBlocks = 0x17, kNextBlocks = 0x18, kFloatCount = 0x1A, kRootFloats = 0x1C,
    kScaleBytes = 0x1E, kInputs = 0x20, kOutputs = 0x21, kHasRoot = 0x22, kFirstOwn = 0x26, kInputTable = 0x38, kOutputTable = 0x3C, kBindTable = 0x44, kBlockTable = 0x4C,
};
constexpr Addr kOpen = 0x009A2230, kContext = 0x009A2244;        /* {a job is being written, statistics}; the context */

/* one step of a character: {when, a function, -, an object} */
uint32_t callStep(ppu_context* c, Addr context, Addr skeleton, Addr one)
{
    enum : uint32_t { kAlways = 0x000286D8 };                    /* the function most of them have: the object's method 5 */
    const Addr function = load32(one + 4), object = load32(one + 12);
    if (LIKELY(load32(function) == kAlways)) {
        const Method step = method(object, 0x14);
        const uint32_t kept = UNLIKELY(g_poseRate == 1) ? pose_step_before(object, step.code) : 0;
        c->gpr[3] = object; c->gpr[4] = context; c->gpr[5] = context + JobWriter::kAt; c->gpr[6] = skeleton;
        call(c, step, 0x0002871C);
        if (UNLIKELY(g_poseRate == 1)) pose_step_after(object, step.code, kept);
    } else {
        c->gpr[3] = context; c->gpr[4] = context + JobWriter::kAt; c->gpr[5] = skeleton; c->gpr[6] = object;
        call(c, Method{load32(function), load32(function + 4)}, 0x003F6D3C);
    }
    return (uint32_t)c->gpr[3];
}

/* a place of the context goes back */
PC_INLINE void freePlace(Addr context, uint32_t where)
{
    if (const uint32_t place = load16(context + where)) {
        places::giveBack(context, place & 0xFFF0);
        store16(context + where, 0);
    }
}

/* What is done with a pose. Every part: -> 0, or what went wrong */
struct Behind {
    ppu_context* c;
    Addr context, skeleton;
    JobWriter w;
    bool ready;                                                  /* false: something is unusual, the game's own functions have to do it */
    uint32_t result = 0;

    Behind(ppu_context* ctx, Addr contextAt, Addr skeletonAt) : c(ctx), context(contextAt), skeleton(skeletonAt)
    {
        ready = !g_checking && w.load(context + JobWriter::kAt) && !w.sums;
    }

    MEMBER bool add(uint32_t r)                                  /* false: it failed */
    {
        if (UNLIKELY(r & kFailed)) { result = r; return false; }
        if (!result) result = r;
        return true;
    }
    template <typename Set> uint32_t game(void (*translated)(ppu_context*), uint32_t returnAddress, Set set)
    {
        w.store();
        set(c->gpr);
        callFunction(c, translated, returnAddress);
        w.read();
        return (uint32_t)c->gpr[3];
    }
    /* 003F2EA0, and 003EFF90 already: a command always follows */
    MEMBER bool room(const Need& n)
    {
        if (LIKELY(hasRoom(c, w, n))) { w.countUse(); return true; }
        const uint32_t got = game(func_003F2EA0, 0x003FB308, [&](uint64_t* r) {
            r[3] = w.job; r[4] = n.halfwords; r[5] = n.bytes; r[6] = n.transfers; r[7] = n.beforeHalfwords; r[8] = n.beforeBytes; r[9] = n.beforeTransfers;
        });
        w.uses |= 0x80000000;
        return (uint8_t)got;
    }
    /* 003EFFA0 the next command's result goes to the game's memory; -> where the job has it until then */
    MEMBER uint32_t put(Addr to, uint32_t bytes)
    {
        store32(w.job + 0x7C, load32(w.job + 0x7C) + load32(w.job + 0x80));
        store32(w.job + 0x80, bytes);
        w.command<8>(w.in, four(0x303, bytes, to >> 16, to), 0, 0);
        return 8;
    }
    template <bool kEnd> MEMBER uint32_t place(uint32_t bytes, uint32_t kind, uint32_t howMany)
    {
        uint32_t at;
        if (LIKELY(kEnd ? places::fromEnd(context, bytes, kind, 0, howMany, 0, &at) : places::fromBegin(context, bytes, kind, 0, howMany, 0, &at))) return at;
        return game(kEnd ? func_003EF048 : func_003EF188, 0x003F7E90, [&](uint64_t* r) {      /* (it makes more entries for the list) */
            r[3] = context; r[4] = bytes; r[5] = kind; r[6] = 0; r[7] = howMany; r[8] = 0;
        }) & 0xFFFF;
    }

    /* 003F7808 the place for the character's floats */
    MEMBER bool floats()
    {
        const uint32_t n = load16(skeleton + kFloatCount);
        if (!n || load16(context + kFloats)) return true;
        const uint32_t at = place<true>(16 * n & 0xFFFF0, 5, n);
        store16(context + kFloats, (uint16_t)at);
        return at != 0;
    }
    /* 003F7E90 the places of the matrices, and the head of what the character's own programs get */
    uint32_t prepare()
    {
        if (load16(context + kHead)) return 0;
        const uint32_t joints = load16(skeleton + kJoints), more = load16(skeleton + kMoreMatrices), scales = load16(skeleton + kScaleBytes);
        if (joints) {                                            /* the pose has to be whole */
            const uint32_t pose = load16(context + kPoseJoints), i = pose ? places::find(context, pose & 0xFFF0) : ~0u;
            if (UNLIKELY(i >= places::count(context, places::kRoom) || load32(load32(places::slot(context, i)) + places::eCount) != joints))
                return game(func_003F7E90, 0x003F65A0, [&](uint64_t* r) { r[3] = context; r[4] = skeleton; });
        }
        if (scales && !load16(context + kScales)) {
            const uint32_t at = place<false>(scales, 0, 1);
            store16(context + kScales, (uint16_t)at);
            if (UNLIKELY(!at)) return kNoRoom;
        }
        if (joints + more && !load16(context + kMatrices)) {
            const uint32_t at = place<false>((joints + more) * 64 + 64, 4, joints + more + 1);
            store16(context + kMatrices, (uint16_t)at);
            if (UNLIKELY(!at)) return kNoRoom;
        }
        if (UNLIKELY(!floats())) return kNoRoom;
        const uint32_t head = place<true>(0x30, 10, 1);
        store16(context + kHead, (uint16_t)head);
        if (UNLIKELY(!head)) return kNoRoom;
        if (UNLIKELY(!room({5, 0, 0, 0, 0, 0}))) return kNoPose;
        w.command<10>(w.in, four(0x426, load16(context + kPoseJoints), load16(context + kMatrices), load16(context + kFloats)), four(head, 0, 0, 0), 0);
        return 0;
    }
    /* 003F9FA8, 003F9E08, 003FACD8 the skeleton's programs from one to another: each a block that is fetched and run */
    uint32_t blocks(uint32_t from, uint32_t to)
    {
        if (from >= to) return 0;
        const uint32_t prepared = prepare();
        if (UNLIKELY(prepared & kFailed)) return prepared;
        for (Addr at = skeleton + load32(skeleton + kBlockTable) + 8 * from; from < to; from++, at += 8) {
            const uint32_t bytes = load16(at + 2);
            if (UNLIKELY(!room({3, bytes, pieces(bytes), 0, 0, 0}))) return kNoPose;
            const uint32_t data = w.fetch(w.in, skeleton + load32(at + 4), bytes);
            w.command<6>(w.in, four(0x202, data, load16(context + kHead), 0), 0, 0);
        }
        return prepared;
    }
    /* 003F99C8 what goes into the character's floats: values of the skeleton, of the game (given), or of the pose */
    uint32_t inputs(Addr given)
    {
        const uint32_t n = load8(skeleton + kInputs);
        if (!n) return 0;
        if (UNLIKELY(!floats())) return kNoRoom;
        const uint32_t to = load16(context + kFloats), channels = load16(context + kPoseChannels);
        const uint32_t rootBytes = load16(skeleton + kRootFloats) ? (4 * (load16(skeleton + kRootFloats) + 3u)) & 0x7FFF0 : 0;
        const bool root = given && load16(skeleton + kHasRoot);
        uint32_t r = 0;
        Addr at = skeleton + load32(skeleton + kInputTable);
        for (uint32_t i = 0; i < n; i++, at += 12) {
            const uint32_t how = load16(at), howMany = load16(at + 2), where = load16(at + 6) + to;
            if (how == 0x2B) {
                const uint32_t bytes = load16(at + 4), first = root ? rootBytes < bytes ? rootBytes : bytes : 0;
                const Addr own = skeleton + load32(at + 8);
                if (UNLIKELY(!room({4, bytes, pieces(first) + pieces(bytes - first), 0, 0, 0}))) return kNoPose;
                const uint32_t data = !root ? w.fetch(w.in, own, bytes) : !rootBytes ? w.fetch(w.in, given, bytes) : w.fetch(w.in, own, first);
                if (root && rootBytes) w.fetch(w.in, given, bytes - first);
                w.command<8>(w.in, four(0x32B, howMany, data, where), 0, 0);
            } else if (how == 0x802B) {
                if (channels) {
                    if (UNLIKELY(!room({4, 0, 0, 0, 0, 0}))) return kNoPose;
                    w.command<8>(w.in, four(0x32B, howMany, channels, where), 0, 0);
                } else if (!r) r = 0x800A0003;
            }
        }
        return r;
    }
    /* 003F8DA8 the loose floats behind the skeleton's own go to the game */
    uint32_t looseFloats(Addr to, uint32_t* howMany)
    {
        const uint32_t first = load16(skeleton + kFirstOwn), n = (load16(skeleton + kChannels) - first + 3) & ~3u;
        *howMany = n;
        if (!n) return 0;
        const uint32_t channels = load16(context + kPoseChannels);
        if (UNLIKELY(!channels)) return kNothing;
        if (UNLIKELY(!room({first & 3 ? 9u : 8u, 0, 0, 0, 0, 0}))) return kNoPose;
        const uint32_t out = put(to, 4 * n & 0xFFF0);
        if (!(first & 3)) w.command<8>(w.in, four(0x308, 4 * n, 4 * first + channels, out), 0, 0);
        else w.command<10>(w.in, four(0x409, 4 * n, (4 * first & 0xFFF0) + channels, out), four((first & 3) << 10, 0, 0, 0), 0);
        return 0;
    }
    /* 003F9540 the pose's floats move to the end of the job's memory */
    uint32_t moveChannels()
    {
        const uint32_t n = load16(skeleton + kChannels), bytes = 4 * ((n + 3) & ~3u);
        if (!bytes) return 0;
        const uint32_t to = place<true>(bytes, 2, n);
        if (UNLIKELY(!to)) return kNoRoom;
        room({4, 0, 0, 0, 0, 0});
        w.command<8>(w.in, four(0x308, bytes, load16(context + kPoseChannels), to), 0, 0);
        freePlace(context, kPoseChannels);
        store16(context + kPoseChannels, (uint16_t)to);
        return 0;
    }
    /* 003F91B8 results of the skeleton's programs go to the game */
    uint32_t outputs(Addr to)
    {
        const uint32_t n = load8(skeleton + kOutputs), from = load16(context + kFloats);
        if (UNLIKELY(!from)) return kNothing;
        Addr at = skeleton + load32(skeleton + kOutputTable);
        for (uint32_t i = 0; i < n; i++, at += 12) {
            if (load16(at) != 0x2E) continue;
            const uint32_t howMany = load16(at + 2);
            if (UNLIKELY(!room({8, 0, 0, 0, 0, 0}))) return kNoPose;
            const uint32_t out = put(to, 4 * howMany);
            w.command<8>(w.in, four(0x32E, howMany, out, load16(at + 6) + from), 0, 0);
        }
        return 0;
    }

    /* 003FD7F0 the joints' matrices, 003FDEF8 and 003FDB38 (12 floats each) those that move a skin: after another matrix (0: none) */
    uint32_t matrices(uint32_t kind, Addr matrix, Addr to, uint32_t first, uint32_t howMany)
    {
        const uint32_t joints = load16(skeleton + kJoints), at0 = load16(context + kMatrices);
        if (joints <= first) return 0;
        if (UNLIKELY(!at0)) return kNothing;
        const uint32_t most = kind == 2 ? 338 : 254, size = kind == 2 ? 48 : 64;
        uint32_t left = joints - first < howMany ? joints - first : howMany, at = at0 + 64 + first * 64;
        Addr bind = skeleton + load32(skeleton + kBindTable) + 48 * first, rows = 0;
        for (;;) {
            const uint32_t n = left < most ? left : most;
            if (UNLIKELY(!room(kind ? Need{10, 48 * n + 48, pieces(48 * n) + 1, 0, 0, 0} : Need{9, 48, 1, 0, 0, 0}))) return kNoPose;
            const uint32_t out = put(to, n * size);
            if (!rows) {                                         /* the matrix with its rows as columns */
                rows = placeForList(w.job, 48, false, 16);
                if (UNLIKELY(!rows)) rows = game(func_003F0800, 0x003F0C54, [&](uint64_t* r) { r[3] = w.job; r[4] = 48; r[5] = 0; r[6] = 16; });
                if (UNLIKELY(!rows)) return kNoPose;
                Vec column[3] = {_mm_setr_ps(1, 0, 0, 0), _mm_setr_ps(0, 1, 0, 0), _mm_setr_ps(0, 0, 1, 0)};
                if (matrix) {
                    const Vec a = loadVec(matrix), b = loadVec(matrix + 16), d = loadVec(matrix + 32), e = loadVec(matrix + 48);
                    const Vec ab = _mm_unpacklo_ps(a, b), de = _mm_unpacklo_ps(d, e);
                    column[0] = _mm_movelh_ps(ab, de);
                    column[1] = _mm_movehl_ps(de, ab);
                    column[2] = _mm_movelh_ps(_mm_unpackhi_ps(a, b), _mm_unpackhi_ps(d, e));
                }
                for (uint32_t k = 0; k < 3; k++) storeVec(rows + 16 * k, column[k]);
            }
            const uint32_t with = w.fetch(w.in, rows, 48);
            if (kind) {
                const uint32_t data = w.fetch(w.in, bind, 48 * n);
                w.command<12>(w.in, four(0x537 + kind, n, at, data), four(with, out, 0, 0), 0);
            } else w.command<10>(w.in, four(0x437, n, at, with), four(out, 0, 0, 0), 0);
            left -= n;
            if (LIKELY(!left)) return 0;
            at += 64 * n; to += n * size; bind += 48 * n;
        }
    }

    /* the steps of one kind that come now */
    MEMBER bool steps(uint32_t kind, Addr* one, Addr end)
    {
        if (*one >= end || load32(*one) != kind) return true;
        w.store();
        do {
            if (!add(callStep(c, context, skeleton, *one))) return false;
            *one += 16;
        } while (*one < end && load32(*one) == kind);
        w.read();
        return true;
    }
    /* 003F6450 (given: floats of the game or 0; to: where loose floats go or 0). false: it failed (result) */
    bool pose(Addr given, Addr to, Addr one, Addr end)
    {
        const uint32_t first = load8(skeleton + kFirstBlocks), next = first + load8(skeleton + kNextBlocks), all = load8(skeleton + kBlocks);
        if (!steps(4, &one, end) || !add(inputs(given))) return false;
        if (to && load16(skeleton + kChannels) > load16(skeleton + kFirstOwn)) {
            uint32_t howMany;
            if (!add(looseFloats(to, &howMany))) return false;
            to += 4 * howMany;
        }
        if (!add(moveChannels()) || !add(prepare()) || !add(blocks(first, next)) || !steps(1, &one, end)) return false;
        if (!add(blocks(0, first)) || !add(blocks(next, all)) || !steps(2, &one, end) || !steps(3, &one, end) || !steps(5, &one, end)) return false;
        freePlace(context, kPoseChannels);
        if (!add(blocks(0, first)) || !steps(6, &one, end) || !add(blocks(next, all)) || !steps(7, &one, end)) return false;
        if (to && load8(skeleton + kOutputs) && !add(outputs(to))) return false;
        if (!steps(8, &one, end)) return false;
        freePlace(context, kHead);
        freePlace(context, kFloats);
        freePlace(context, kScales);
        return true;
    }
    /* 003F6218 where the matrices go: {kind, a matrix or 0, to, first joint, how many (16 bits each)} */
    bool deliver(Addr item, uint32_t n)
    {
        for (; n; n--, item += 16) {
            const uint32_t kind = load32(item), howMany = load16(item + 14), first = load16(item + 12);
            const Addr to = load32(item + 8);
            if (!howMany || kind > 5) continue;
            const uint32_t r = LIKELY(kind < 3) ? matrices(kind, load32(item + 4), to, first, howMany)
                                                : game(kind == 3 ? func_003F8318 : kind == 4 ? func_003F8B90 : func_003F8990, 0x003F637C, [&](uint64_t* g) {
                                                      g[3] = context; g[4] = skeleton; g[5] = to; g[6] = first; g[7] = howMany; g[8] = 0;
                                                  });
            if (!add(r)) return false;
        }
        freePlace(context, kPoseJoints);
        freePlace(context, kMatrices);
        return true;
    }
};

/* 003F6160 a new job. false: something is not as it always is, nothing changed */
bool beginJob(Addr context)
{
    const Addr job = context + JobWriter::kAt, manager = load32(job + 0x10);
    if (UNLIKELY(!plainPages(context, 0x110) || !memory::isKnown(manager) || load32(job + 0xC) != manager + 4)) return false;
    if (UNLIKELY(load32(job + 0x28) | load32(job + 0x30) | load32(job + 0x58) | load32(job + 0x60))) return false;      /* the last one's lists */
    if (UNLIKELY(places::count(context, places::kLowCount) | places::count(context, places::kHighCount) || !load32(context + places::kFree))) return false;
    if (UNLIKELY(load64(context + places::kLow) + 0x100 > load64(context + places::kHigh))) return false;
    const uint32_t entryRoom = load32(manager + memory::kEntryListSize), commandRoom = load32(manager + memory::kScratchSize);
    const int buffer = memory::freeScratch(manager, commandRoom);
    if (UNLIKELY(entryRoom < 8 || !commandRoom || buffer < 0)) return false;
    const Addr entries = memory::entryList(manager, entryRoom, 16);
    if (UNLIKELY(!entries)) return false;
    const Addr commands = memory::takeScratch(manager, buffer, commandRoom);

    store64(entries, (uint64_t)16 << 32);                        /* the first transfer: the job's own head */
    store32(context + kStatistics, 0);
    store32(context + places::kMost, 0);
    store64(context + kPoseJoints, 0);
    store64(context + kPoseJoints + 8, 0);
    store32(context + kPoseJoints + 16, 0);
    store16(context + kTakenIn, 0);
    store32(job + kJobMemory, manager);
    const List in = {0, 16, 8, commands, entries, entryRoom, commands, commandRoom}, before = {};
    in.storeAll(job + JobWriter::kIn);
    before.storeAll(job + JobWriter::kBefore);
    store32(job + JobWriter::kUses, 0x80000000);
    store32(job + 0x7C, 0);
    for (uint32_t at = 0x80; at <= kJobSums; at += 4) store32(job + at, 0);
    storedPages(job, JobWriter::kBytes);
    uint32_t place = 0;
    places::fromEnd(context, 0x100, 11, 0, 16, 0, &place);
    store16(context + kHandOver, (uint16_t)place);
    store8(kOpen, 1);
    store32(kOpen + 4, 0);
    return true;
}

/* 003F0800, with the game's own way when there is no simple one */
Addr finishedPlace(ppu_context* c, Addr job, uint32_t bytes, bool first)
{
    const Addr list = placeForList(job, bytes, first, 16);
    if (LIKELY(list)) return list;
    c->gpr[3] = job; c->gpr[4] = bytes; c->gpr[5] = first; c->gpr[6] = 16;
    callFunction(c, func_003F0800, 0x003F1B58);
    return argInt(c, 3);
}
PC_INLINE void copyList(Addr to, Addr from, uint32_t bytes)
{
    if (LIKELY(plainPages(to, bytes))) {
        memcpy(vm_base + to, vm_base + from, bytes);
        storedPages(to, bytes);
    } else for (uint32_t i = 0; i < bytes; i += 4) store32(to + i, load32(from + i));
}
/* 003F1A00 the last job's lists go to places of their own, the buffers back. -> false: no memory */
bool finishLists(ppu_context* c, Addr job)
{
    const Addr manager = load32(job + 0x10);
    List in, before;
    in.load(job + JobWriter::kIn);
    before.load(job + JobWriter::kBefore);
    const uint32_t used = before.used, bytes = used + (used & 15 ? 8 : 16);
    if (UNLIKELY(!memory::isKnown(manager) || before.room < bytes || !before.commands || load32(job + kJobSums) || !plainPages(job, JobWriter::kBytes))) {
        c->gpr[3] = job;
        callFunction(c, func_003F1A00, 0x003F36F8);
        return (uint8_t)c->gpr[3];
    }
    memory::give(c, manager, in.entries, 3);
    memory::give(c, manager, in.commands, 2);
    const List none = {in.number, 0, 0, 0, 0, 0, 0, 0};
    none.storeAll(job + JobWriter::kIn);
    for (uint32_t i = used; i < bytes; i += 4) store32(before.entries + i, 0);

    const Addr link = load32(job + kJobLink), list = finishedPlace(c, job, bytes, !link);
    if (UNLIKELY(!list)) return false;
    copyList(list, before.entries, bytes);
    memory::give(c, manager, before.entries, 2);
    if (!link) store32(list + 0x14, list);
    else {
        store32(link + 4, list);
        store32(link, bytes);
    }
    const uint32_t closed = load32(job + kJobClosed), commandBytes = (before.write - before.commands + 15) & ~15u;
    const Addr head = list + closed;
    store32(head, before.bytes);
    store32(head + 4, 0);
    store32(head + 8, 0);
    store32(head + 12, bytes - closed - 16);
    const Addr commands = finishedPlace(c, job, commandBytes, false);
    if (UNLIKELY(!commands)) return false;
    copyList(commands, before.commands, commandBytes);
    memory::give(c, manager, before.commands, 2);
    store32(list + used + 4, commands);
    store32(list + used, commandBytes);
    const List gone = {before.number, 0, 0, 0, 0, 0, 0, 0};
    gone.storeAll(job + JobWriter::kBefore);
    store32(job + kJobClosed, 0);
    store32(job + kJobOpen, 0);
    store32(job + kJobLink, 0);
    storedPages(job, JobWriter::kBytes);
    return true;
}
/* 003F60A8 the job is through: {its first transfers, how many bytes, the list of its places} -> 0, or what went wrong */
uint32_t finishJob(ppu_context* c, Addr context, Addr result)
{
    const Addr job = context + JobWriter::kAt;
    const uint32_t all[7] = {kPoseChannels, kFloats, kHead, kPoseJoints, kMatrices, kScales, kHandOver};
    for (uint32_t k = 0; k < 7; k++) freePlace(context, all[k]);
    if (UNLIKELY(places::count(context, places::kLowCount) | places::count(context, places::kHighCount))) {
        c->gpr[3] = context;
        callFunction(c, func_003EF6C0, 0x003F94D0);
    }
    const Addr end = load32(job + JobWriter::kIn + 12);
    store32(job + JobWriter::kIn + 12, end + 2);
    store16(end, 0);
    const Closed closed = closeJob(c, job);
    bool fine = closed == kClosed;
    if (UNLIKELY(closed == kNotClosed)) {
        c->gpr[3] = job;
        callFunction(c, func_003F22E0, 0x003F36DC);
        fine = (uint8_t)c->gpr[3];
    }
    fine = fine && finishLists(c, job);
    store32(job + kJobMemory, 0);
    if (LIKELY(fine)) {
        const Addr places = load32(job + kFirstNote), first = load32(places + 4);
        store32(result + 8, places);
        store32(result, first + 16);
        store32(result + 4, load32(first + 12));
    } else {
        c->gpr[3] = context;
        callFunction(c, func_003F93D8, 0x003F6124);
    }
    store8(kOpen, 0);
    store32(kOpen + 4, 0);
    return fine ? 0 : (uint32_t)kNoPose;
}

/* 003F6C28 r3: {its tree, floats of the game, (2) where loose floats go, (3) how many of (4): where the matrices go, (5) how many of (6): the
 * steps that change the pose}, r4: the skeleton. The steps' objects (up to a dozen) lie all over the memory and each leads to its method
 * over two more places. They are asked for here before the tree is written, so they are there when it is their turn. */
uint32_t characterJob(ppu_context* c, Addr context, Addr job, Addr skeleton)
{
    const Addr tree = load32(job);
    Addr one = load32(job + 0x18);
    const Addr end = one ? one + 16 * load32(job + 0x14) : 0;
    for (Addr o = one; o < end; o += 16) {
        const Addr object = load32(o + 12);
        prefetch(object);
        prefetch(object + 64);
    }

    c->gpr[3] = context; c->gpr[4] = skeleton; c->gpr[5] = tree;
    callFunction(c, func_003FD620, 0x003F6CC0);
    uint32_t result = (uint32_t)c->gpr[3];
    const auto failed = [&](uint32_t why) -> uint32_t {          /* the whole job is given up */
        c->gpr[3] = context;
        callFunction(c, func_003F93D8, 0x003F6F88);
        store8(kOpen, 0);
        return why;
    };
    if (UNLIKELY(result & kFailed)) return failed(result);

    for (; one < end && !load32(one); one += 16) {
        const uint32_t r = callStep(c, context, skeleton, one);
        if (UNLIKELY(r & kFailed)) return failed(r);
        result = Tree::both(result, r);
    }

    const uint32_t loose = load32(job + 8), others = load32(job + 12);
    if (!loose && !others) {                                     /* nobody wants the pose */
        freePlace(context, kPoseJoints);
        freePlace(context, kPoseChannels);
        return result;
    }
    {
        Behind b(c, context, skeleton);
        if (LIKELY(b.ready)) {
            const bool fine = b.pose(load32(job + 4), loose, one, end) && b.deliver(load32(job + 16), others);
            if (LIKELY(fine)) b.w.store();
            return UNLIKELY(!fine) ? failed(b.result) : Tree::both(result, b.result);
        }
    }
    c->gpr[3] = context; c->gpr[4] = skeleton; c->gpr[5] = load32(job + 4); c->gpr[6] = loose; c->gpr[7] = one; c->gpr[8] = (end - one) >> 4;
    callFunction(c, func_003F6450, 0x003F6DEC);
    uint32_t r = (uint32_t)c->gpr[3];
    if (UNLIKELY(r & kFailed)) return failed(r);
    result = Tree::both(result, r);
    c->gpr[3] = context; c->gpr[4] = skeleton; c->gpr[5] = load32(job + 16); c->gpr[6] = load32(job + 12);
    callFunction(c, func_003F6218, 0x003F6E0C);
    r = (uint32_t)c->gpr[3];
    if (UNLIKELY(r & kFailed)) return failed(r);
    return Tree::both(result, r);
}

}   /* namespace */

bool character_job(ppu_context* c)
{
    const Addr job = argInt(c, 3), skeleton = argInt(c, 4);
    if (UNLIKELY(!load8(kOpen) || !load8(load32(job) + 3) || load32(kOpen + 4))) return false;
    returnInt(c, characterJob(c, load32(kContext), job, skeleton));
    return true;
}

/* 003F6FB8 r3: where the finished job is noted, r4 and r5: as r3 and r4 above, r6: statistics or 0 */
bool character_animation(ppu_context* c)
{
    const Addr out = argInt(c, 3), job = argInt(c, 4), skeleton = argInt(c, 5), context = load32(kContext);
    if (UNLIKELY(g_checking || argInt(c, 6) || load8(kOpen) || !load8(load32(job) + 3))) return false;
    if (UNLIKELY(!beginJob(context))) return false;
    uint32_t result = characterJob(c, context, job, skeleton);
    if (LIKELY(!(result & kFailed))) result = Tree::both(result, finishJob(c, context, out));
    returnInt(c, result);
    return true;
}

/* ---- the tree of a character, built anew each frame ------------------------------------------------------------- */

namespace {

/* the scalar math of the game: every step rounded to float; a product and a sum in one step, as the translated code has it */
PC_INLINE float mulThenAdd(float a, float b, float d) { return (float)((double)a * (double)b + (double)d); }
PC_INLINE float atLeast0(float v) { return v >= 0.0f ? v : 0.0f; }                      /* (0 for what is no number) */
PC_INLINE float atMost1(float v) { return v - 1.0f >= 0.0f ? 1.0f : v; }

const Addr kIterators = 0x009B6B24;                              /* loops over lists of layers under way, for who removes one */
const Addr kNodeMemory = 0x009A2238;                             /* -> the memory manager the nodes come from */
const Addr kFirstWeight = 0x0078EDE8;                            /* the largest float */
const float kLittle = 1.0e-4f, kTick = 1.0f / 1440.0f;

/* A layer: one animation that plays on a character, 96 bytes: +0 the set of clips, +4 the state it plays in, +8 the next
 * layer, +0xC the one before, +0x10 flags, +0x14 its channel; its weight goes from +0x20 (at the tick +0x18) to +0x24 (at
 * +0x1C); +0x28 where it is and +0x2C how long it is, in seconds */
enum : uint32_t {
    kSet = 0, kState = 4, kNext = 8, kBefore = 12, kFlags = 0x10, kChannel = 0x14, kBegin = 0x18, kEnd = 0x1C, kFrom = 0x20, kTo = 0x24,
    kTime = 0x28, kLength = 0x2C,
    kStays = 0x80, kHasAttachment = 0x40,                        /* (of the first byte of the flags) */
};

/* 00024F98 a layer's weight at a tick */
PC_INLINE float weightAt(Addr layer, int32_t now)
{
    const int32_t begin = (int32_t)load32(layer + kBegin), end = (int32_t)load32(layer + kEnd);
    if (begin > now) return loadFloat(layer + kFrom);
    if (end <= now) return loadFloat(layer + kTo);
    const float gone = (float)(int32_t)((uint32_t)now - (uint32_t)begin) * kTick, all = (float)(int32_t)((uint32_t)end - (uint32_t)begin) * kTick;
    const float from = loadFloat(layer + kFrom);
    return mulThenAdd(gone / all, loadFloat(layer + kTo) - from, from);
}

/* The nodes of a tree under construction: a stack, 12 bytes: +0 the index of the top, +4 its room, +8 its entries. A clip is
 * pushed, a blend takes two and leaves one. The nodes lie one after the other in a block of the memory manager that grows at
 * its end (003FF4E8, kind 9), and go all at once with the next tree. */
struct TreeStack {
    ppu_context* c;
    Addr at, manager, entries;
    int32_t top;
    uint32_t room;
    bool known;                                                  /* the memory manager is the one known here */

    TreeStack(ppu_context* ctx, Addr stack) : c(ctx), at(stack), manager(load32(kNodeMemory))
    {
        known = memory::isKnown(manager);
        load();
    }
    void load() { top = (int32_t)load32(at); room = load32(at + 4); entries = load32(at + 8); }
    void store() const { store32(at, (uint32_t)top); }

    MEMBER Addr allocate(uint32_t bytes, uint32_t line, uint32_t returnAddress)
    {
        if (LIKELY(known))
            if (const Addr node = memory::growTree(manager, bytes)) return node;
        c->gpr[3] = manager; c->gpr[4] = bytes; c->gpr[5] = 4; c->gpr[6] = 9; c->gpr[7] = 0x005EB7D0; c->gpr[8] = line;
        call(c, method(manager, 8), returnAddress);
        return argInt(c, 3);
    }
    /* 00400DB0: a clip at a time in frames; weights: of the joints, or 0 */
    void clip(Addr clip, float frame, Addr weights)
    {
        if (UNLIKELY(room <= (uint32_t)top + 1)) {
            store();
            c->gpr[3] = at; c->gpr[4] = (uint32_t)top + 1;
            callFunction(c, func_00400CA0, 0x00400E00);
            const bool grown = (uint8_t)c->gpr[3] != 0;
            load();
            if (!grown) return;
        }
        const Addr node = allocate(16, 82, 0x00400E48);
        if (UNLIKELY(!node)) return;
        store16(node, 1);
        store32(node + 4, bitsOf(frame));
        store32(node + 8, clip);
        store32(node + 12, weights);
        top++;
        store32(entries + (uint32_t)top * 4, node);
    }
    /* 00400EE8: the two on top become one. mode 0: b with this weight; 1: what is added to a */
    void blend(uint32_t mode, float weight)
    {
        if (top <= 0) return;
        const Addr node = allocate(28, 219, 0x00400FA4);
        if (UNLIKELY(!node)) return;
        const Addr two = entries + (uint32_t)top * 4 - 4;
        store16(node, 0x2002);
        store32(node + 4, load32(two));
        store32(node + 8, load32(two + 4));
        store32(node + 12, mode);
        store32(node + 16, bitsOf(weight));
        store32(node + 20, 0);
        store32(node + 24, 0);
        top--;
        store32(two, node);
    }
};

/* What a set of clips has: at +0x14 of it the description, there: +0xC a number, +0x5C a number for each clip, +0x60 how
 * many. What a state has: +0x14 its description, +0x1C -> +0x98 a weight for each clip. A description of a state: +0x40
 * {the clips: 48 bytes each: the clip, how long it is; how many}, +0x48 {the axes, 20 bytes each; how many}, +0x3C and +0x4C
 * (further poses), +0x69 how it is blended, +0x6C a time. */
struct PoseBuilder {
    ppu_context* c;
    Addr character;
    int32_t now;
    TreeStack tree;
    /* of the layer at work */
    Addr layer, set, state, about, clips;
    int32_t count;

    PoseBuilder(ppu_context* ctx, Addr who, int32_t tick, Addr stack) : c(ctx), character(who), now(tick), tree(ctx, stack) {}

    /* 000295D0: things the character holds may change the pose of this clip (number: of the clip in its set, or -1) */
    MEMBER void attachments(int32_t number)
    {
        const Addr things = character + 0x674;
        if (LIKELY((int32_t)load32(things + 4) <= 0)) return;
        tree.store();
        c->gpr[3] = things;
        c->gpr[4] = (uint64_t)(int64_t)(int32_t)load32(load32(set + 0x14) + 12);
        c->gpr[5] = (uint64_t)(int64_t)(int32_t)load32(load32(state + 0x14) + 12);
        c->gpr[6] = (uint64_t)(int64_t)number;
        c->gpr[7] = tree.at;
        callFunction(c, func_000295D0, 0x00027014);
        tree.load();
    }
    void attachmentOfClip(int32_t i) { attachments((int32_t)load32(load32(load32(set + 0x14) + 0x5C) + (uint32_t)i * 4)); }
    void attachmentOfSet()
    {
        const Addr description = load32(set + 0x14);
        attachments(load32(description + 0x60) ? (int32_t)load32(load32(description + 0x5C)) : -1);
    }
    /* 00025030: the character carries something that has a pose of its own */
    void carried()
    {
        tree.store();
        c->gpr[3] = load32(character + 0x610); c->gpr[4] = tree.at;
        callFunction(c, func_00025030, 0x00027A24);
        tree.load();
    }

    Addr clipAt(int32_t i) const { return load32(clips + (uint32_t)i * 48); }
    float lengthOf(int32_t i) const { return loadFloat(clips + (uint32_t)i * 48 + 4); }
    static float lastFrame(Addr clip) { return (float)((int32_t)load16(clip + 0x22) - 1); }
    /* where the layer is, 0..1 */
    float progress() const { return atLeast0(atMost1(loadFloat(layer + kTime) / loadFloat(layer + kLength))); }
    /* 00388588 v modulo length, not negative */
    MEMBER float wrapped(float v, float length)
    {
        if (LIKELY(__builtin_fabsf(v) < length)) return v >= 0.0f ? v : v + length;
        c->fpr[1] = v; c->fpr[2] = length;
        callFunction(c, func_00388588, 0x00027400);
        return (float)c->fpr[1];
    }

    /* All clips of the set that have a weight, one blended over the other; the negative weights in a second round, which there
     * is only if the least weight is below 0. one(i, weight): puts the clip there. started: the first one is blended, too. */
    template <typename WeightOf, typename One> MEMBER void weighted(bool started, WeightOf weightOf, One one)
    {
        float least = loadFloat(kFirstWeight), sum = 0.0f, sign = 1.0f;
        for (int round = 0; round < 2; round++, sign = -sign) {
            for (int32_t i = 0; i < count; i++) {
                const float weight = weightOf(i);
                if (sign * weight < kLittle) {
                    if (!(least < weight)) least = weight;
                    continue;
                }
                const Addr clip = clipAt(i);
                if (!clip) continue;
                sum += weight;
                one(i, clip);
                attachmentOfClip(i);
                if (started) tree.blend(0, weight / sum);
                started = true;
            }
            if (least > -kLittle) return;
        }
    }
    float stateWeight(int32_t i) const { return loadFloat(load32(load32(state + 0x1C) + 0x98) + (uint32_t)i * 4); }

    /* the set's clips at the layer's place in time */
    void plain(bool started, Addr weights)
    {
        const float at = progress();
        weighted(started, [&](int32_t i) { return stateWeight(i); }, [&](int32_t, Addr clip) { tree.clip(clip, at * lastFrame(clip), weights); });
    }

    /* One axis (its key times: +4 how many, +8 per clip one after the other; +0x10 weights per joint): walks and runs whose
     * steps fall on different times. The layer's time says how far it is between which two steps, each clip is put at the
     * same place between its own two. false: only in a rehearsal, see layerState. */
    bool steps(Addr axis, uint32_t number, float time)
    {
        const int32_t keys = (int32_t)load32(axis + 4);
        const Addr times = load32(axis + 8);
        const auto key = [&](int32_t i, int32_t k) { return loadFloat(times + (uint32_t)(i * keys + k) * 4); };
        const auto after = [&](int32_t k) { return keys ? (k + 1) % keys : k + 1; };
        const float length = loadFloat(layer + kLength);

        /* the first key of all clips together, as a part of their length; the first clip decides on which side of 0 */
        float first = 0.0f, offsets = 0.0f, sum = 0.0f;
        bool any = false;
        for (int32_t i = 0; i < count; i++) {
            const float weight = stateWeight(i);
            if (!(weight > 0.0f)) continue;
            float part = key(i, 0) / lengthOf(i);
            if (!any) first = part;
            else {
                part = part - first;
                if (part < -0.5f || part > 0.5f) part = wrapped(part + 0.5f, 1.0f) - 0.5f;
                offsets = mulThenAdd(part, weight, offsets);
            }
            sum += weight;
            any = true;
        }
        const float begin = mulThenAdd(first, sum, offsets) / sum;
        float rest = wrapped(-(float)((double)length * (double)begin - (double)time), length);

        /* the step it is in, the part of it that is over */
        int32_t k = 0;
        float over;
        for (;;) {
            float all = 0.0f, weights = 0.0f;
            for (int32_t i = 0; i < count; i++) {
                const float weight = stateWeight(i);
                if (!(weight > 0.0f)) continue;
                weights += weight;
                float step = key(i, after(k)) - key(i, k);
                if (step < 0.0f) step += lengthOf(i);
                all = mulThenAdd(step, weight, all);
            }
            const float step = all / weights;
            if (!(rest > step)) { over = rest / step; break; }
            if (keys <= ++k) { k--; over = 1.0f; break; }
            rest -= step;
        }

        if (UNLIKELY(!layerState(number, k))) return false;
        const Addr weights = load32(axis + 0x10);
        const int32_t next = after(k);
        weighted(false, [&](int32_t i) { return stateWeight(i); }, [&](int32_t i, Addr clip) {
            const float from = key(i, k), whole = lengthOf(i);
            const float at = wrapped(mulThenAdd(over, wrapped(key(i, next) - from, whole), from), whole);
            tree.clip(clip, at / whole * lastFrame(clip), weights);
        });
        return true;
    }

    /* 0001DE70: the state remembers the step of each axis and tells others when it changes. That must not happen twice: the
     * rehearsal of the check stops here. */
    bool layerState(uint32_t number, int32_t step)
    {
        if (LIKELY((int32_t)load32(load32(state + 0x38) + number * 4) == step)) return true;
        if (g_rehearsal) return false;
        tree.store();
        c->gpr[3] = state; c->gpr[4] = layer; c->gpr[5] = number; c->gpr[6] = (uint64_t)(int64_t)step;
        callFunction(c, func_0001DE70, 0x000275F0);
        tree.load();
        return true;
    }

    /* the pose of a set with axes */
    bool axes()
    {
        const float time = loadFloat(layer + kTime), length = loadFloat(layer + kLength);
        float inside = 0.0f;
        if (!(time < 0.0f)) inside = time - length >= 0.0f ? length : time;
        int32_t k = 0;
        for (; k < (int32_t)load32(about + 0x4C); k++) {
            if (UNLIKELY(!steps(load32(about + 0x48) + (uint32_t)k * 20, (uint32_t)k, inside))) return false;
            if (k) tree.blend(0, 0.5f);
        }
        if (const Addr weights = load32(about + 0x3C)) plain(k > 0, weights);
        return true;
    }

    /* Something that is added to the pose: the set at the time it is meant to begin from is taken off again */
    void takeOff(uint32_t kind, float weight)
    {
        tree.blend(1, weight / (weight + 1.0f));
        const float from = loadFloat(about + 0x6C);
        if (count == 1 || (kind & 2)) {
            const Addr clip = clipAt(0);
            const float at = kind & 9 ? from : progress();
            tree.clip(clip, at * lastFrame(clip), 0);
            attachmentOfSet();
        } else {
            const float at = kind & 8 ? progress() : 0.0f;       /* how far from the first clip alone to the blend */
            weighted(false, [&](int32_t i) {
                const float w = stateWeight(i);
                return at != 0.0f ? mulThenAdd(at, (i == 0 ? 1.0f : 0.0f) - w, w) : w;
            }, [&](int32_t, Addr clip) { tree.clip(clip, from * lastFrame(clip), 0); });
        }
        if (load8(layer + kFlags) & kHasAttachment) carried();
        tree.blend(1, -weight);
    }
};

/* Several layers of a channel, and a new one that begins to fade in: the older ones' fades are made so that they are over
 * when the new one is there (in ticks: a second is 1440) */
PC_INLINE void fadeOthers(Addr layer, Addr next, int32_t channel)
{
    const float from = loadFloat(layer + kFrom), to = loadFloat(layer + kTo);
    const uint32_t begin = load32(layer + kBegin);
    const float perWeight = (float)(int32_t)(load32(layer + kEnd) - begin) * kTick / (to - from);
    if (!next || (int32_t)load32(next + kChannel) != channel) return;
    Addr last = next;
    for (Addr one = load32(last + kNext); one && (int32_t)load32(one + kChannel) == channel; one = load32(one + kNext)) last = one;
    if (!(loadFloat(last + kTo) < loadFloat(last + kFrom))) return;
    const float ticks = perWeight * 1440.0f;
    uint32_t at = begin;
    for (Addr one = last;;) {
        const float weight = weightAt(one, (int32_t)begin);
        if (!(weight < 0.0f)) {
            const float v = mulThenAdd(weight, ticks, 0.5f);
            const int32_t length = v >= 2147483648.0f ? INT32_MAX : _mm_cvttss_si32(_mm_set_ss(v));
            storeFloat(one + kFrom, weight);
            store32(one + kBegin, at);
            at += (uint32_t)length;
            store32(one + kEnd, at);
        }
        one = load32(one + kBefore);
        if (!one || !(loadFloat(one + kTo) < loadFloat(one + kFrom))) return;
    }
}

}   /* namespace */

/* 00026970 the tree of clips and blends for what plays on a character -> its root, 0: nothing plays. A character: +0x10 room
 * for 16 layers, +0x618 the first one, +0x610 what it carries, +0x674 what it holds, +0x698 channels that got a new layer
 * (a bit each). The layers come channel by channel, in a channel the newest first; each one is blended over all before. */
bool pose_build_tree(ppu_context* c)
{
    const Addr character = argInt(c, 3);
    const Addr clock = 0x007BC650, carried = load32(character + 0x610);
    const int32_t now = (int32_t)load32(clock + (carried && load8(carried + 0x1C) ? 0x24 : 4));
    StackFrame f(c, 16);
    callFunction(c, func_004013C0, 0x00026A40);                     /* a new stack for the nodes */
    const Addr stack = argInt(c, 3);
    if (UNLIKELY(!stack)) return false;
    PoseBuilder b(c, character, now, stack);

    uint32_t started = load32(character + 0x698);
    if (started) store32(character + 0x698, 0);
    const Addr iterator = f.room();                              /* {the place of the next layer's address, the next iterator} */
    Addr cell = character + 0x618;
    store32(iterator, cell);
    store32(iterator + 4, load32(kIterators));
    store32(kIterators, iterator);

    int32_t channelBefore = INT32_MIN;
    float below = 0.0f;                                          /* what the layers so far in this channel leave of the weight */
    bool any = false;
    for (Addr layer; (layer = load32(cell)) != 0;) {
        cell = layer + kNext;
        const Addr next = load32(cell), state = load32(layer + kState), about = load32(state + 0x14);
        const int32_t channel = (int32_t)load32(layer + kChannel);
        const uint32_t kind = load8(about + 0x69);
        if (next) prefetch(next);

        if (UNLIKELY(started != 0)) {
            const uint32_t bit = 1u << ((channel > 15 ? 15 : channel < -16 ? -16 : channel) + 16);
            if (started & bit) {
                started &= ~bit;
                if (loadFloat(layer + kFrom) < loadFloat(layer + kTo)) {
                    fadeOthers(layer, next, channel);
                    if (kind == 4) store32(layer + kFrom, load32(load32(state + 0x1C) + 0x80));
                }
            }
        }

        const uint8_t flags = load8(layer + kFlags);
        /* a layer without weight: over, it goes; unless it is to stay */
        const auto over = [&]() -> bool {
            if (flags & kStays) return true;
            if (g_rehearsal) return false;                       /* (it goes only once: such a call is not compared) */
            b.tree.store();
            store32(iterator, cell);
            c->gpr[3] = character; c->gpr[4] = layer;
            callFunction(c, func_000257F0, 0x00026C84);
            cell = load32(iterator);
            return true;
        };
        const float weight = weightAt(layer, now);
        if (__builtin_fabsf(weight) < kLittle) {
            if (UNLIKELY(!over())) return false;
            continue;
        }
        if (channel != channelBefore) {                          /* its older layers come next: what do they weigh together? */
            float sum = weight;
            for (Addr one = next; one && (int32_t)load32(one + kChannel) == channel; one = load32(one + kNext)) {
                const Addr its = load32(load32(one + kState) + 0x14);
                if (load8(its + 0x69) & 11) continue;
                const uint32_t clips = load32(its + 0x44);
                if (!clips || (clips == 1 && !load32(load32(its + 0x40)))) continue;
                sum += weightAt(one, now);
            }
            below = atLeast0(1.0f - sum);
        }
        float share = weight;                                    /* what blending it over all before takes */
        const uint32_t adds = kind == 4 ? 0 : kind & 11;
        if (kind == 4) {                                         /* two layers of the same state that take turns: no pose if they cancel out */
            bool none = next && load32(next + kState) == state && __builtin_fabsf(weight + weightAt(next, now)) < kLittle;
            if (!none)
                if (const Addr one = load32(layer + kBefore))
                    none = load32(one + kState) == state && __builtin_fabsf(weight + weightAt(one, now)) < kLittle;
            if (none) { channelBefore = channel; continue; }
        }
        if (!adds) {
            const float upTo = below + weight, all = upTo - 1.0f >= 0.0f ? 1.0f : upTo;
            share = (all - below) / all;
            below = all;
            if (__builtin_fabsf(share) < kLittle) {
                channelBefore = channel;
                if (UNLIKELY(!over())) return false;
                continue;
            }
        }
        channelBefore = channel;

        b.layer = layer;
        b.set = load32(layer + kSet);
        b.state = state;
        b.about = about;
        b.clips = load32(about + 0x40);
        b.count = (int32_t)load32(about + 0x44);
        if (!b.count) continue;
        if (b.count == 1) {
            const Addr clip = b.clipAt(0);
            if (!clip) continue;
            b.tree.clip(clip, b.progress() * PoseBuilder::lastFrame(clip), 0);
            b.attachmentOfSet();
        } else if (!load32(about + 0x4C)) {
            b.plain(false, 0);
        } else {
            store32(iterator, cell);
            if (UNLIKELY(!b.axes())) return false;
            cell = load32(iterator);
        }
        if (UNLIKELY(load8(layer + kFlags) & kHasAttachment)) b.carried();
        if (!any) { any = true; continue; }
        if (adds && (b.count == 1 || (kind & 2) || !load32(about + 0x4C))) b.takeOff(kind, share);
        else b.tree.blend(0, share);
    }

    Addr root = 0;
    b.tree.store();
    if (LIKELY(any)) {
        c->gpr[3] = stack;
        callFunction(c, func_004012C8, 0x00026CB0);                 /* counts how deep the tree is, frees the stack */
        root = argInt(c, 3);
    } else {
        const Addr manager = b.tree.manager;
        c->gpr[3] = manager; c->gpr[4] = load32(stack + 8); c->gpr[5] = 8; c->gpr[6] = 0x005A07F0; c->gpr[7] = 1889;
        call(c, method(manager, 0x10), 0x00027CAC);
        c->gpr[3] = manager; c->gpr[4] = stack; c->gpr[5] = 7; c->gpr[6] = 0x005A07F0; c->gpr[7] = 1890;
        call(c, method(manager, 0x10), 0x00027CE8);
    }
    if (LIKELY(load32(kIterators) == iterator)) store32(kIterators, load32(iterator + 4));
    else {
        c->gpr[3] = iterator;
        callFunction(c, func_0046F0C0, 0x00026CC0);
    }
    returnAddr(c, root);
    return true;
}

/* ---- the clocks of a character's layers ------------------------------------------------------------------------- */

namespace {

/* What the update of the clocks works on, on the caller's stack: +0 the character, +4 the entry at work, +8 the first entry
 * of those that run in step, +0xC an event has changed the layers, +0x10 how far an event lies back, +0x20 the entries
 * {layer, its part of the time}, +0x24 how many. While it runs its address stands at kClocks: events use it. */
struct Clocks {
    ppu_context* c;
    Addr at, entry, layer;

    MEMBER bool changed() const { return load8(at + 0xC) != 0; }
    MEMBER bool hasEvents() const { return load8(layer + kFlags) & 0x80; }
    MEMBER Addr about() const { return load32(load32(layer + kState) + 0x14); }

    /* 00024818: the events between two times. Nearly always there is none, which is seen here. false: only in a rehearsal
     * (events happen once). */
    MEMBER bool events(float from, float to, uint32_t returnAddress)
    {
        const Addr list = about() + 0x24;                        /* {12 bytes each: when (0..1), ...; how many}; the layer's next one at +0x3C */
        const uint32_t count = load32(list + 4);
        if (!count) return true;
        const float length = loadFloat(layer + kLength), end = to / length, begin = from / length;
        const int32_t next = (int32_t)load32(layer + 0x3C);
        bool due = false;
        if (begin < end) due = (int32_t)count > next && !(loadFloat(load32(list) + (uint32_t)next * 12) > end);
        else if (begin > end) due = next > 0 && !(loadFloat(load32(list) + (uint32_t)(next - 1) * 12) < end);
        if (LIKELY(!due)) { store32(at + 0x10, 0); return true; }
        if (g_rehearsal) return false;
        c->gpr[3] = at; c->gpr[4] = entry; c->gpr[5] = layer; c->fpr[1] = from; c->fpr[2] = to;
        callFunction(c, func_00024818, returnAddress);
        return true;
    }
    /* 00020F98: the layer has reached its end (or its begin), the set of clips decides what comes next */
    MEMBER bool reachedEnd(float before, float now, uint32_t returnAddress)
    {
        if (g_rehearsal) return false;
        storeFloat(at + 0x10, (now - loadFloat(layer + kTime)) * loadFloat(entry + 4) / (now - before));
        c->gpr[3] = load32(layer + kSet); c->gpr[4] = 0;
        callFunction(c, func_00020F98, returnAddress);
        return true;
    }

    enum Result { kNextLayer, kChanged, kOnlyOnce };
    /* one layer by so many seconds */
    MEMBER Result advance(float step)
    {
        const float scaled = step * loadFloat(entry + 4);
        if (scaled == 0.0f) return kNextLayer;
        const float before = loadFloat(layer + kTime), length = loadFloat(layer + kLength), speed = loadFloat(layer + 0x38);
        float now = scaled + before;
        const bool past = now > length && speed > 0.0f, ahead = !past && now < 0.0f && speed < 0.0f;
        if (LIKELY(!past && !ahead)) {
            storeFloat(layer + kTime, now);
            if (hasEvents() && !events(before, now, 0x00024D90)) return kOnlyOnce;
            return changed() ? kChanged : kNextLayer;
        }
        storeFloat(layer + kTime, past ? length : 0.0f);
        if (hasEvents()) {
            if (!events(before, now, past ? 0x00024E48 : 0x00024EEC)) return kOnlyOnce;
            if (changed()) return kChanged;
            if (hasEvents()) {
                if (!reachedEnd(before, now, past ? 0x00024E8C : 0x00024F30)) return kOnlyOnce;
                if (changed()) return kChanged;
            }
        }
        if (!load8(about() + 0x6A)) {                            /* it plays once: it stands still */
            storeFloat(layer + 0x38, 0.0f);
            return kNextLayer;
        }
        if (past) {
            for (float whole = loadFloat(layer + kLength); !(now < whole); whole = loadFloat(layer + kLength)) {
                if (changed()) return kChanged;
                now -= whole;
                if (!hasEvents()) continue;
                store32(layer + 0x3C, 0);
                if (!events(0.0f, now, 0x00024BFC)) return kOnlyOnce;
            }
        } else {
            do {
                if (changed()) return kChanged;
                const float whole = loadFloat(layer + kLength);
                now += whole;
                if (!hasEvents()) continue;
                store32(layer + 0x3C, load32(about() + 0x28));
                if (!events(whole, now, 0x00024E28)) return kOnlyOnce;
            } while (now < 0.0f);
        }
        if (changed()) return kChanged;
        storeFloat(layer + kTime, now);
        return kNextLayer;
    }
};
const Addr kClocks = 0x007B88B0;

}   /* namespace */

/* 00024A10 moves the layers of a character on by the time of the frame. Those that run in step (+0x66 of their description:
 * walks at different speeds) go by the same part of their length as the first of them. */
bool layers_advance(ppu_context* c)
{
    Clocks k = {c, argInt(c, 3), 0, 0};
    const Addr character = load32(k.at), list = k.at + 0x20;
    store32(kClocks, k.at);
    {
        const Addr entries = load32(list);
        uint32_t n = load32(list + 4);
        for (Addr layer = load32(character + 0x618); layer; layer = load32(layer + kNext), n++) {
            prefetch(load32(layer + kState) + 0x14);
            store32(entries + n * 8, layer);
            store32(entries + n * 8 + 4, 0x3F800000);
        }
        store32(list + 4, n);
    }
    const Addr carried = load32(character + 0x610);
    const float seconds = loadFloat(0x007BC650 + (carried && load8(carried + 0x1C) ? 0x28 : 8));
    float inStep = 0.0f;
    bool first = true;
    store32(k.at + 4, 0);
    for (int32_t i = 0; (int32_t)load32(list + 4) > i;) {
        k.entry = load32(list) + (uint32_t)i * 8;
        k.layer = load32(k.entry);
        const float length = loadFloat(k.layer + kLength);
        if (length != 0.0f) {
            float step;
            if (!load8(k.about() + 0x66)) step = seconds * loadFloat(k.layer + 0x38);
            else if (!first) step = length * inStep;
            else {
                first = false;
                step = seconds * loadFloat(k.layer + 0x38);
                store32(k.at + 8, (uint32_t)i);
                inStep = step / length;
            }
            const Clocks::Result result = k.advance(step);
            if (UNLIKELY(result == Clocks::kOnlyOnce)) return false;
            if (UNLIKELY(result == Clocks::kChanged)) {
                if (!load32(k.at)) break;                        /* the character is gone */
                store8(k.at + 0xC, 0);
            }
        }
        i = (int32_t)load32(k.at + 4) + 1;
        store32(k.at + 4, (uint32_t)i);
    }
    store32(kClocks, 0);
    return true;
}

}   /* namespace game */
