/* Handing work to the SPUs' job system, and the memory that takes: the lists of a job live in memory areas that are given out
 * front to back and emptied as a whole once a frame.
 *
 * Everything here is written by this side only, until the job stands in the queue. */
#include "game_functions.h"
#include "memory_areas.h"
#include "../spu/small_jobs.h"
#include "ps3emu/pc_stats.h"
#include "../spoons.h"

namespace game {

namespace {

/* the area the job lists come from; its method "so much memory, please" takes {bytes, alignment} */
struct JobMemory {
    static const Addr kArea = 0x00915C28;
    ppu_context* c;
    bool known, rehearsed;

    explicit JobMemory(ppu_context* ctx) : c(ctx), rehearsed(true)
    {
        const uint32_t ask = method(kArea, 0).code;
        known = (ask == 0x00361A30 || ask == 0x00361CE0) && method(kArea, 0xC).code == 0x00362680;
    }
    Addr take(uint32_t bytes, uint32_t returnAddress)
    {
        if (LIKELY(known)) {
            if (!bytes) return 0;
            if (const Addr at = takeFromArea(kArea, bytes, 128, g_rehearsal != 0)) return at;
        }
        if (g_rehearsal) { rehearsed = false; return 0; }        /* (a new block is made only once) */
        StackFrame f(c, 16);
        store32(f.room(), bytes);
        store32(f.room() + 4, 128);
        c->gpr[3] = kArea; c->gpr[4] = f.room();
        call(c, method(kArea, 0), returnAddress);
        return argInt(c, 3);
    }
};

/* consecutive words of 8 bytes in memory the SPUs read */
struct WordWriter {
    Addr at;
    bool plain;
    WordWriter(Addr to, uint32_t bytes) : at(to), plain(!bytes || plainPages(to, bytes)) {}
    void put(uint64_t v)
    {
        if (LIKELY(plain)) { v = __builtin_bswap64(v); memcpy(vm_base + at, &v, 8); }
        else vm_write64(at, v);
        at += 8;
    }
};

const Addr kJobKinds = 0x0078F300;
const Addr kMaterials = 0x00768F88;                              /* -> +0x3C the materials, 122 places for each pass */
const uint32_t kMaterialCount = 120;

}   /* namespace */

/* ---- lists that the game fills without looking whether there is room ----
 * They come from the area that is emptied once a frame, with a size that was enough on a PS3; whatever is found beyond it is written over
 * the next thing in the area, or over what lies behind the area's block. Here such a list is longer from the start (PS3_PC_SPOONS, word
 * `lists`; the memory is the frame's, 128 KB at most). Known by where the request returns to. */
namespace {

struct LongerList { Addr from; uint32_t ps3, bytes; };
constexpr LongerList kLonger[] = {
    {0x0016F350, 0x10000, 0x20000},                              /* 0016F240 the parts of a thing that is taken away: 16,384 */
    {0x0012FEFC, 0x100, 0x800},                                  /* 0012FD88 64 references */
    {0x0016CF10, 0x100, 0x400},                                  /* 0016CE38 the nodes above a node: 64 */
    {0x001BC134, 0x3800, 0x7000},                                /* 001BC070 what is met along a line: 256 of 56 bytes */
    {0x001C5F54, 0xC00, 0x3000},                                 /* 001C5E30 pieces of things in a box: 256 of 12 bytes */
    {0x001DA5D8, 0x400, 0x1000},                                 /* 001DA488 obstacles on the ground that touch each other: 256 */
    {0x001F7F78, 0x100, 0x400},                                  /* 001F7E40 things of one kind at a box: 64 */
    {0x002688A8, 0x4000, 0x20000},                               /* 002686D8 marks that one blow leaves on walls: 256 of 64 bytes */
    {0x002D4D4C, 0x100, 0x400},                                  /* 002D4C08 64 names */
    {0x00311190, 0x600, 0x1800},                                 /* 00311088 64 choices of 24 bytes */
};
const Addr kParkedFrom = 0x00249D54;                             /* 00249A30 free places for parked cars: 512 of 8 bytes */
constexpr uint64_t bitOf(Addr from) { return 1ull << (from >> 2 & 63); }
constexpr uint64_t bitsOfAll() { uint64_t b = bitOf(kParkedFrom); for (const LongerList& l : kLonger) b |= bitOf(l.from); return b; }

bool s_longer;
uint64_t *s_nLonger, *s_places, *s_placesRoom;

/* how many places for parked cars the loaded city has: groups from 008FA4D0 on, the next one at +0xB0, how many at +0xA4 */
uint32_t parkedPlaces()
{
    uint32_t n = 0, groups = 0;
    for (Addr g = load32(0x008FA4D0); g && groups < 65536; g = load32(g + 0xB0), groups++) {
        const int32_t here = (int32_t)load32(g + 0xA4);
        if (here > 0) n += (uint32_t)here;
    }
    return n;
}
__attribute__((noinline)) uint32_t longer(Addr from, uint32_t bytes)
{
    if (from == kParkedFrom && bytes == 0x1000) {
        const uint32_t n = parkedPlaces();
        pc_stat_set(s_places, n);
        if (n <= 512 || n > 1u << 20) return bytes;
        pc_stat_set(s_placesRoom, n);
        pc_stat_add(s_nLonger, 1);
        return n * 8;
    }
    for (const LongerList& l : kLonger)
        if (l.from == from && l.ps3 == bytes) { pc_stat_add(s_nLonger, 1); return l.bytes; }
    return bytes;
}
__attribute__((constructor)) void beginLists()
{
    s_longer = spoons_word("lists") != 0;
    s_nLonger = pc_stat_slot("Room", "lists without a check, made longer", "lists the game fills without looking whether there is room", PC_STAT_COUNT);
    s_places = pc_stat_slot("Room", "places for parked cars", "in the loaded city; the PS3's list of the free ones holds 512", PC_STAT_LEVEL);
    s_placesRoom = pc_stat_slot("Room", "places for parked cars, room", "of that list, where it is longer than the PS3's", PC_STAT_LEVEL);
}

}   /* namespace */

/* 00361A30, 00361CE0 the method "so much memory, please" of an area or of another kind of memory: r3 the kind, r4 {bytes, alignment} */
bool area_ask(ppu_context* c)
{
    const Addr wanted = argInt(c, 4), from = (Addr)c->lr;
    uint32_t bytes = load32(wanted);
    if (UNLIKELY(bitsOfAll() >> (from >> 2 & 63) & 1) && s_longer) bytes = longer(from, bytes);
    askForMemory(c, argInt(c, 3), bytes, load32(wanted + 4), !g_checking);
    return true;
}

/* 00362680 memory from an area (r3): bytes (r4), alignment (r5) */
bool area_allocate(ppu_context* c)
{
    const Addr at = takeFromArea(argInt(c, 3), argInt(c, 4), argInt(c, 5));
    if (UNLIKELY(!at)) return false;
    returnAddr(c, at);
    return true;
}

/* 004841F0 looks up a key of 16 bytes (r4) in a table (r3: how many chains, the chains) -> what belongs to it, or 0.
 * An entry: +0 the key's four words xor'd, +4 the key, +0x14 what belongs to it, +0x18 the next one of the chain */
bool table_find16(ppu_context* c)
{
    const Addr table = argInt(c, 3);
    const uint32_t chains = load32(table);
    Addr entry = 0;
    if (LIKELY(chains)) {
        const __m128i key = _mm_loadu_si128((const __m128i*)(vm_base + argInt(c, 4)));
        const __m128i two = _mm_xor_si128(key, _mm_unpackhi_epi64(key, key));
        const uint32_t raw = (uint32_t)_mm_cvtsi128_si32(_mm_xor_si128(two, _mm_shuffle_epi32(two, 1))), sum = __builtin_bswap32(raw);
        for (entry = load32(load32(table + 4) + sum % chains * 4); entry; entry = load32(entry + 0x18)) {
            const __m128i its = _mm_loadu_si128((const __m128i*)(vm_base + entry + 4));
            if (load32(entry) == sum && _mm_movemask_epi8(_mm_cmpeq_epi8(its, key)) == 0xFFFF) break;
        }
    }
    returnAddr(c, entry ? entry + 0x14 : 0);
    return true;
}

/* 002CEE48 makes a queue of jobs (r3) with room for r4 of them. Every picture (the player's, a mirror's, a shadow's) has one for 430: the game
 * has another for 1,280, and that is what all of them get here (PS3_PC_SPOONS, word `queue`; 6.8 KB more for each). In a full queue a
 * job is refused, and whatever it should have drawn or moved is missing for that frame. */
static const bool s_moreJobs = spoons_word("queue") != 0;
static uint64_t* const s_queueRoom = pc_stat_slot("Room", "jobs in a picture's queue", "a job that finds its queue full is refused", PC_STAT_LEVEL);

bool queue_make(ppu_context* c)
{
    if (argInt(c, 4) == 430) {
        if (s_moreJobs) c->gpr[4] = 1280;
        pc_stat_set(s_queueRoom, argInt(c, 4));
    }
    return false;                                                /* the rest is the game's */
}

/* 002CF5C8 puts a job into a queue.
 * r3 where its number goes {16 bits, the ring, the queue's +0x5C}, r4 the queue, r5 the kind of job, r7 its data: r6 entries
 * {bytes, address, 1 = the SPU reads it, 2 = the SPU writes it}, r8 a counter of the queue that goes up with it, or -1: the
 * SPUs are told at once.
 * A small job of an effect is not put anywhere: it is done here and now (small_jobs.h). Its token then names no group of jobs, which
 * is how a job looks that somebody has already waited for. The same when the queue is full, however large the job is: the game
 * throws a block of particles away that it cannot hand over.
 * A kind of job: +0 how many programs run side by side, +4 for each {how often, tasks, bytes of its stack}, +8 the image.
 * The queue's ring: +0x44 its entries of 8 bytes, +0x48 their number, +0x4C how many are used. */
bool job_submit(ppu_context* c)
{
    const Addr out = argInt(c, 3), queue = argInt(c, 4), list = argInt(c, 7);
    const uint32_t kind = argInt(c, 5);
    const int32_t count = (int32_t)argInt(c, 6), counter = (int32_t)argInt(c, 8);
    const auto refuse = [&]() {
        store16(out, 0);
        store32(out + 4, 0);
        store32(out + 8, 0xFFFFFFFF);
        returnAddr(c, out);
        return true;
    };
    const bool full = load32(queue + 0x4C) >= load32(queue + 0x48) - 1;
    const bool here = counter == -1 && count > 0 && !g_checking && !g_rehearsal && small_job_wanted(kind);
    if (UNLIKELY(full && !here)) return refuse();

    /* what the job is told about its results: how many, for each the KB it needs (0: it writes over its input), where to */
    alignas(16) uint8_t results[32] = {};
    uint32_t input = 0, pieces = 0, resultCount = 0;
    for (int32_t i = 0; i < count; i++) {
        const Addr entry = list + (uint32_t)i * 12;
        const uint32_t bytes = load32(entry), way = load32(entry + 8);
        if (way & 1) {
            input += bytes;
            if (UNLIKELY(input > 0x40000)) return refuse();
            pieces += (bytes + 0x3FFF) >> 14;
        }
        if (way & 2) {
            uint32_t to;
            memcpy(&to, vm_base + entry + 4, 4);
            if (!to) continue;
            if (UNLIKELY(resultCount > 2)) return refuse();
            memcpy(results + 8 + resultCount * 4, &to, 4);
            results[4 + resultCount] = way & 1 ? 0 : (uint8_t)((int32_t)(((bytes + 15) & ~15u) + 1023) / 1024);
            resultCount++;
        }
    }
    results[3] = (uint8_t)resultCount;

    if (here && small_job_do(kind, vm_base + list, (uint32_t)count, results, full)) {
        store16(out, 0);
        store32(out + 4, 0);
        store32(out + 8, load32(queue + 0x5C));
        returnAddr(c, out);
        return true;
    }
    if (UNLIKELY(full)) return refuse();

    /* what it reads, in pieces of at most 16 KB: {bytes, address}, an even number of them */
    JobMemory memory(c);
    const uint32_t transferBytes = (pieces * 8 + 15) & ~15u;
    const Addr transfers = memory.take(transferBytes, 0x003624B8);
    if (UNLIKELY(!memory.rehearsed)) return false;
    {
        WordWriter w(transfers, transferBytes);
        for (int32_t i = 0; i < count; i++) {
            const Addr entry = list + (uint32_t)i * 12;
            if (!(load32(entry + 8) & 1)) continue;
            uint32_t from = load32(entry + 4);
            for (int32_t left = (int32_t)load32(entry); left > 0; left -= 0x4000, from += 0x4000)
                w.put((uint64_t)(uint32_t)(left > 0x4000 ? 0x4000 : left) << 32 | from);
        }
        while (transfers + transferBytes > w.at) w.put(0);
        if (transferBytes && w.plain) storedPages(transfers, transferBytes);
    }

    /* the job's own commands. Each has its number in the bits 41..43, a program's number in 37..40 */
    const Addr about = load32(kJobKinds + kind * 4), programs = load32(about + 4), image = load32(about + 8);
    const uint32_t programCount = load32(about);
    uint32_t tasks = 0;
    for (uint32_t i = 0; i < programCount; i++) tasks += load32(programs + i * 12 + 4);
    const bool counted = counter != -1;
    const uint32_t bytes = (((counted ? 1 : 0) + programCount + 5 + tasks) * 8 & ~15u) + 32;
    const Addr commands = memory.take(bytes, 0x003624B8);
    if (UNLIKELY(!memory.rehearsed)) return false;
    const auto forProgram = [](uint32_t what, uint32_t program) { return (uint64_t)what << 41 | (uint64_t)(program & 15) << 37; };
    const auto block = [](Addr at, uint32_t size) { return (uint64_t)(size >> 4 & 0x3FFF) << 50 | (at & ~15u); };
    const uint32_t imageKb = (load32(image + 0x14) + 1023 + load32(image + 0x18)) >> 10;

    WordWriter w(commands, bytes);
    w.put(forProgram(1, programCount) | 16 << 24 | (uint64_t)(imageKb & 0xFF) << 16 | 1 << 8);
    for (uint32_t i = 0, kb = imageKb + 16; i < programCount; i++) {                    /* where each program's stacks begin */
        const uint32_t times = load32(programs + i * 12), each = load32(programs + i * 12 + 8) >> 10;
        w.put(forProgram(1, i) | (uint64_t)(kb & 0xFF) << 24 | (uint64_t)(each & 0xFF) << 16 | (times & 0x7F) << 8);
        kb += each * times;
    }
    w.put(forProgram(2, programCount) | 1ull << 47 | 1ull << 45 | block(image, load32(about + 12)));
    for (uint32_t i = 0; i < programCount; i++)
        for (uint32_t k = 0, n = load32(programs + i * 12 + 4); k < n; k++) {
            const uint64_t task = forProgram(2, i) | (uint64_t)(k & 31) << 32;
            w.put(input && !(i | k) ? task | 3ull << 46 | block(transfers, transferBytes) : task);      /* the first one gets the input */
        }
    w.put(3ull << 41 | (programCount + 1 > 31 ? 0xFFFFFFFFu : (1u << (programCount + 1)) - 1));
    const Addr counterAt = queue + (uint32_t)counter * 4 + 0x60;
    if (counted) w.put(4ull << 41 | counterAt);
    w.put(forProgram(5, programCount));
    w.at = (w.at + 15) & ~15u;
    for (int i = 0; i < 32; i += 8) {
        uint64_t v;
        memcpy(&v, results + i, 8);
        w.put(__builtin_bswap64(v));
    }
    if (w.plain) storedPages(commands, bytes);
    returnAddr(c, out);
    if (UNLIKELY(g_rehearsal != 0)) return true;                 /* up to here it is only prepared */

    if (counted) {
        /* In one step: jobs of this group that were handed in before may run already, and a job thread that is through with one counts it
         * down at any moment (cell_dec in wws_dispatch.c). Between a load and a store its step would be lost, and what waits for the group
         * would wait for ever. The count is the upper half of the word. */
        uint32_t raw = __atomic_load_n((const uint32_t*)(const void*)(vm_base + counterAt), __ATOMIC_RELAXED);
        while (!swapWord(counterAt, raw, __builtin_bswap32(__builtin_bswap32(raw) + 0x10000u))) {}
    }
    PPU_FENCE(release);                                          /* an SPU that sees the entry sees all of it */
    const uint32_t used = load32(queue + 0x4C);
    store32(queue + 0x4C, used + 1);
    vm_write64(load32(queue + 0x44) + used * 8, (uint64_t)((w.at - commands) & 0xFFF) << 48 | 1ull << 32 | commands);
    PPU_FENCE(release);
    const uint32_t word = load32(queue + 0x5C);
    if (!counted) {
        c->gpr[3] = queue;
        callFunction(c, func_002CEFA0, 0x002CFC90);
        returnAddr(c, out);
    }
    store16(out, (uint16_t)(used + 1));
    store32(out + 4, queue + 0x24);
    store32(out + 8, word);
    return true;
}

/* 000B0ED0 one job for each part of each material: the draws of a scene that go through the SPUs.
 * r3 the scene's batches: +0 the scene, +0x380 their records {memory, how many, -, room}, r5 the pass. A record (80 bytes):
 * +0 how many parts the material has, +4 which one, +0x10 the job's results (+0x18 how many draws it had), +0x30 the pass,
 * +0x34 the material, +0x40 the job. How many parts: as the material's share of the draws of the last frame. */
bool materials_submit(ppu_context* c)
{
    const Addr self = argInt(c, 3), records = self + 0x380, materials = load32(kMaterials) + 0x3C;
    const uint32_t pass = argInt(c, 5);
    const Addr queue = load32(load32(self) + 0x8A0);
    if (UNLIKELY(!queue)) return false;                          /* the first time: the queue is made */

    StackFrame f(c, 0xB0);
    const Addr stack = f.room(), handle = stack + 0x10, shared = stack + 0x20, data = stack + 0x30;      /* (+0: a 9th argument) */
    if (!g_rehearsal) {
        c->gpr[3] = handle; c->gpr[4] = queue; c->gpr[5] = 0;
        callFunction(c, func_002CFDB8, 0x000B0F68);
        c->gpr[3] = self + 0x1B0; c->gpr[4] = shared;
        callFunction(c, func_000FB058, 0x000B0F84);
    }

    uint32_t draws[kMaterialCount] = {}, all = 0;
    {
        Addr record = load32(records);
        for (int32_t left = (int32_t)load32(records + 4); left > 0; left--, record += 80) {
            prefetch(record + 320);
            const uint32_t material = load32(record + 0x34), n = load32(record + 0x18);
            if (material < kMaterialCount) draws[material] += n;
            all += n;
        }
    }
    const auto materialAt = [&](uint32_t i) -> Addr {
        const uint32_t v = load32(materials + (pass * 122 + i) * 4);
        return v + 1 <= 121 ? 0 : v;                             /* (-1..120: not a material) */
    };
    const auto partsOf = [&](Addr material, uint32_t i) {
        return load8(material + 0x88) ? 8 : (int32_t)(draws[i] * 8) / (int32_t)(all + 64) + 1;
    };
    int32_t parts = 0;
    for (uint32_t i = 0; i < kMaterialCount; i++)
        if (const Addr material = materialAt(i)) parts += partsOf(material, i);
    if (UNLIKELY(g_rehearsal != 0)) {                            /* the jobs themselves run only once */
        store32(records + 4, (uint32_t)(parts > 0 ? parts : 0));
        return true;
    }
    if ((int32_t)load32(records + 12) < parts) {
        c->gpr[3] = records; c->gpr[4] = (uint64_t)(int64_t)parts;
        callFunction(c, func_00484A48, 0x000B10D4);
    }
    store32(records + 4, 0);

    const Addr common = load32(shared);
    for (uint32_t i = 0; i < kMaterialCount; i++) {
        const Addr material = materialAt(i);
        if (!material) continue;
        Addr extra = 0;
        if (load8(material + 0x1FC) || load8(material + 0x2C0)) {
            c->gpr[3] = material; c->gpr[4] = load32(self);
            call(c, method(material, 0x14), 0x000B119C);
            c->gpr[3] = material;
            callFunction(c, func_0025A990, 0x000B11A8);
            extra = argInt(c, 3);
        }
        const int32_t n = partsOf(material, i);
        for (int32_t k = 0; k < n; k++) {
            const uint32_t index = load32(records + 4);
            if (UNLIKELY((int32_t)load32(records + 12) < (int32_t)(index + 1))) {
                c->gpr[3] = records; c->gpr[4] = (uint64_t)(int64_t)(int32_t)(index + 1);
                callFunction(c, func_004852B8, 0x000B1210);
            }
            const Addr record = load32(records) + index * 80;
            store32(records + 4, index + 1);
            store16(record + 0x40, 0);
            store32(record + 0x48, 0xFFFFFFFF);
            store32(record + 4, (uint32_t)k);
            store32(record + 0x30, pass);
            store32(record + 0x44, 0);
            store32(record, (uint32_t)n);
            store32(record + 0x10, 0);
            store32(record + 0x34, i);
            store32(record + 0x38, 0);

            /* 00298A50: what the job reads and writes */
            uint32_t entries = 0;
            const auto add = [&](uint32_t bytes, Addr at, uint32_t way) {
                store32(data + entries * 12, bytes);
                store32(data + entries * 12 + 4, at);
                store32(data + entries * 12 + 8, way);
                entries++;
            };
            add(768, self + 0x80, 1);
            add(640, material + 0x80, 1);
            add(16, record, 1);
            add(9216, common, 1);
            if (extra) {
                add(256, load32(material + 0x1C), 1);
                add(3072, extra, 1);
            }
            add(32, record + 0x10, 2);
            add(0, 0, 0);
            c->gpr[3] = handle; c->gpr[4] = queue; c->gpr[5] = 6; c->gpr[6] = entries; c->gpr[7] = data; c->gpr[8] = 1;
            callFunction(c, func_002CF5C8, 0x00298C24);
            store32(record + 0x40, load32(handle));
            store32(record + 0x44, load32(handle + 4));
            store32(record + 0x48, load32(handle + 8));

            const Addr scene = load32(self);
            c->gpr[3] = scene; c->gpr[4] = material; c->gpr[5] = 0; c->gpr[6] = ~index; c->gpr[7] = 0; c->gpr[8] = 0;
            call(c, method(scene, 0x54), 0x000B12F0);
        }
    }
    return true;
}

}   /* namespace game */
