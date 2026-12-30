/* The game's heap, and the memory areas that live for the length of a function.
 *
 * THE HEAP is a dlmalloc 2.8: free chunks in 32 lists by their size (every 8 bytes, up to 255) and in 32 trees for larger ones,
 * a "rest" that small pieces are cut from as long as it lasts, and a "top" at the end of the memory.
 *   A chunk: +0 the size of the chunk before it (only while that one is free), +4 its own size | 1: the one before it is in
 *   use | 2: it is itself; its memory starts at +8. Free: +8 the next, +0xC the previous of its size; a large one also
 *   +0x10, +0x14 the branches below it, +0x18 what it hangs on (0: it is only in the list of one that does), +0x1C its tree.
 * Its state stays in the game's memory as the game knows it: growing the heap, giving memory back to the system, aligned
 * blocks and resizing are still the game's code and work on the same chunks under the same lock.
 * What the PC version saves is the way there: five small functions around each call, two calls into the PS3's library for
 * the lock (here one compare-and-swap), and the frames of all of them.
 *
 * THE AREAS (memory_areas.h): a scope that needs more than its block makes a new one and frees it at its end, and the next frame
 * does it again. Here a closed scope leaves its area a few of those blocks, empty: the next one finds them where the game looks
 * first anyway. PS3_PC_AREA_KEEP = how many KB an area may keep that way (512; 0 = none, as the game does).
 *
 * Not taken over, before anything is changed: a heap somebody records (a tool of the developers). */
#include <stdio.h>
#include <stdlib.h>
#include "game_functions.h"
#include "memory_areas.h"

namespace game {

namespace {

/* the heap's state */
enum : uint32_t { kListMap = 0, kTreeMap = 4, kRestBytes = 8, kTopBytes = 12, kLowest = 16, kRest = 20, kTop = 24, kTrimAt = 28, kLists = 36, kTrees = 300, kHeapLock = 440 };
const Addr kHeap = 0x009B61C8;                                   /* the one all of the game's own memory comes from */
const Addr kRecorder = 0x009EED50;                               /* {who records, is it on}: 0 in the game as it was sold */
/* +0, +4 a range of memory that is never freed, +8 the lock of all areas, +0x20 has it been made? */
const Addr kAreas = 0x00925810;

/* ---- the lock of the PS3's library: +0 the thread that has it, +4 how many wait, +8 kind (0x10: the same thread may take it again),
 * +0xC how often again (engine/libs/system/pc_lwmutex.c does the same, and the waiting) ---- */
enum : uint32_t { kNobody = 0xFFFFFFFFu, kAgain = 0x10 };
PC_INLINE uint32_t threadNumber(const ppu_context* c) { return load32((Addr)c->gpr[13] - 0x7030 + 4); }

__attribute__((noinline)) bool askLibrary(ppu_context* c, void (*what)(ppu_context*), Addr lock, uint32_t returnAddress)
{
    const uint64_t toc = c->gpr[2];
    StackFrame f(c, 16);
    c->gpr[3] = lock;
    c->gpr[4] = 0;                                               /* wait as long as it takes */
    callFunction(c, what, returnAddress);
    c->gpr[2] = toc;
    return argInt(c, 3) == 0;
}
PC_INLINE bool lock(ppu_context* c, Addr at, uint32_t returnAddress)
{
    const uint32_t me = threadNumber(c);
    uint32_t owner = kNobody;
    if (LIKELY(swapWord(at, owner, __builtin_bswap32(me)))) return true;
    if (owner == __builtin_bswap32(me) && load32(at + 8) & kAgain) {
        const uint32_t again = load32(at + 12);
        if (LIKELY(again != 0xFFFFFFFFu)) { store32(at + 12, again + 1); return true; }
    }
    return askLibrary(c, func_0055D80C, at, returnAddress);
}
PC_INLINE void unlock(ppu_context* c, Addr at, uint32_t returnAddress)
{
    const uint32_t me = threadNumber(c);
    if (LIKELY(load32(at) == me)) {
        if (const uint32_t again = load32(at + 12)) { store32(at + 12, again - 1); return; }
        if (LIKELY(plainPage(at))) {                             /* mine and nobody waits -> free and nobody waits */
            uint64_t was = __builtin_bswap64((uint64_t)me << 32);
            if (LIKELY(__atomic_compare_exchange_n((uint64_t*)(void*)(vm_base + at), &was, __builtin_bswap64((uint64_t)kNobody << 32), false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))) {
                if (UNLIKELY(!plainPage(at))) ppu_store_pm_recheck(at, 8);
                return;
            }
        }
    }
    askLibrary(c, func_0055D82C, at, returnAddress);
}

/* ---- the heap ---- */

PC_INLINE uint32_t lowestBit(uint32_t x) { return (uint32_t)__builtin_ctz(x); }
/* the bits above bit i */
PC_INLINE uint32_t above(uint32_t i) { return i > 30 ? 0 : ~0u << (i + 1); }
/* The trees: two for every power of two from 256 on. Inside one, the size's next bits say left or right. */
PC_INLINE uint32_t treeOf(uint32_t size)
{
    const uint32_t x = size >> 8;
    if (!x) return 0;
    if (x > 0xFFFF) return 31;
    const uint32_t k = 31 - (uint32_t)__builtin_clz(x);
    return 2 * k + (size >> (k + 7) & 1);
}
PC_INLINE uint32_t branchBits(uint32_t size, uint32_t tree) { return tree == 31 ? size : size << (25 - (tree >> 1)); }

/* What the game's own checks find makes a heap unsound (somebody wrote over it): nothing goes on from there. */
struct Heap {
    const Addr m;
    uint32_t lowest;
    bool sound;

    explicit Heap(Addr at) : m(at), lowest(load32(at + kLowest)), sound(true) {}
    void need(bool good) { if (UNLIKELY(!good)) sound = false; }
    uint32_t get(uint32_t field) const { return load32(m + field); }
    void set(uint32_t field, uint32_t v) { store32(m + field, v); }
    static uint32_t sizeAt(Addr chunk) { return load32(chunk + 4) & ~3u; }

    /* a free chunk's size stands in it and behind it */
    static void setFree(Addr chunk, uint32_t size) { store32(chunk + 4, size | 1); store32(chunk + size, size); }
    static void setUsed(Addr chunk, uint32_t size) { store32(chunk + 4, size | 3); }
    static void setUsedWhole(Addr chunk, uint32_t size) { setUsed(chunk, size); store32(chunk + size + 4, load32(chunk + size + 4) | 1); }

    void intoList(Addr chunk, uint32_t size)
    {
        const uint32_t i = size >> 3, map = get(kListMap);
        const Addr list = m + kLists + 8 * i;                    /* (looks like a chunk whose +8 and +0xC are the list's ends) */
        Addr next = list;
        need(size >= 16);
        if (map >> i & 1) { next = load32(list + 8); need(next >= lowest); }
        else set(kListMap, map | 1u << i);
        if (!sound) return;
        store32(list + 8, chunk);
        store32(next + 12, chunk);
        store32(chunk + 8, next);
        store32(chunk + 12, list);
    }
    void outOfList(Addr chunk, uint32_t size)
    {
        const Addr next = load32(chunk + 8), before = load32(chunk + 12), list = m + kLists + (size & ~7u);
        need(next != chunk && before != chunk && sizeAt(chunk) == size);
        need((next == list || next >= lowest) && (before == list || before >= lowest));
        if (!sound) return;
        if (next == before) { set(kListMap, get(kListMap) & ~(1u << (size >> 3))); return; }      /* (the ends of the list keep pointing at it, as the game's do) */
        store32(next + 12, before);
        store32(before + 8, next);
    }
    /* the first chunk of list i, which is not empty */
    Addr firstOfList(uint32_t i)
    {
        const Addr list = m + kLists + 8 * i, chunk = load32(list + 8), next = load32(chunk + 8);
        need(chunk != list && chunk != next && sizeAt(chunk) == 8 * i);
        if (next == list) set(kListMap, get(kListMap) & ~(1u << i));
        else {
            need(next >= lowest);
            if (!sound) return 0;
            store32(list + 8, next);
            store32(next + 12, list);
        }
        return chunk;
    }

    void intoTree(Addr chunk, uint32_t size)
    {
        const uint32_t i = treeOf(size), map = get(kTreeMap);
        const Addr root = m + kTrees + 4 * i;
        store32(chunk + 0x10, 0);
        store32(chunk + 0x14, 0);
        store32(chunk + 0x1C, i);
        const auto hang = [&](Addr place, Addr on) {
            store32(place, chunk);
            store32(chunk + 8, chunk);
            store32(chunk + 12, chunk);
            store32(chunk + 0x18, on);
        };
        if (!(map >> i & 1)) { set(kTreeMap, map | 1u << i); hang(root, root); return; }
        Addr at = load32(root);
        for (uint32_t bits = branchBits(size, i); sizeAt(at) != size; bits <<= 1) {
            const Addr place = at + 0x10 + (bits >> 31) * 4, below = load32(place);
            if (below) { at = below; continue; }
            need(place >= lowest);
            if (sound) hang(place, at);
            return;
        }
        const Addr next = load32(at + 8);                        /* one of this size hangs there: into its list */
        need(at >= lowest && next >= lowest);
        if (!sound) return;
        store32(at + 8, chunk);
        store32(next + 12, chunk);
        store32(chunk + 8, next);
        store32(chunk + 12, at);
        store32(chunk + 0x18, 0);
    }
    void outOfTree(Addr chunk)
    {
        const Addr on = load32(chunk + 0x18), before = load32(chunk + 12);
        Addr instead = 0;                                        /* what hangs in its place from now on */
        if (before != chunk) {                                   /* another of its size */
            const Addr next = load32(chunk + 8);
            need(next >= lowest);
            if (!sound) return;
            store32(next + 12, before);
            store32(before + 8, next);
            instead = before;
        } else {                                                 /* or any leaf below it */
            Addr place = 0, down = chunk;
            for (;;) {
                Addr at = down + 0x14;
                if (!load32(at) && !load32(at = down + 0x10)) break;
                place = at;
                down = load32(at);
            }
            if (place) {
                need(place >= lowest);
                if (!sound) return;
                store32(place, 0);
                instead = down;
            }
        }
        if (!on) return;
        const uint32_t i = load32(chunk + 0x1C);
        const Addr root = m + kTrees + 4 * (i & 31);
        if (load32(root) == chunk) {
            store32(root, instead);
            if (!instead) { set(kTreeMap, get(kTreeMap) & ~(1u << (i & 31))); return; }
        } else {
            need(on >= lowest);
            if (!sound) return;
            store32(on + (load32(on + 0x10) == chunk ? 0x10 : 0x14), instead);
            if (!instead) return;
        }
        need(instead >= lowest);
        if (!sound) return;
        store32(instead + 0x18, on);
        for (uint32_t side = 0x10; side <= 0x14; side += 4)
            if (const Addr below = load32(chunk + side)) {
                need(below >= lowest);
                if (!sound) return;
                store32(instead + side, below);
                store32(below + 0x18, instead);
            }
    }
    void intoFree(Addr chunk, uint32_t size) { if (size < 256) intoList(chunk, size); else intoTree(chunk, size); }
    void outOfFree(Addr chunk, uint32_t size) { if (size < 256) outOfList(chunk, size); else outOfTree(chunk); }

    /* what is left of a small piece is where the next ones are cut from; the old rest goes to its list */
    void newRest(Addr chunk, uint32_t size)
    {
        if (const uint32_t old = get(kRestBytes)) {
            need(old < 256);
            if (!sound) return;
            intoList(get(kRest), old);
        }
        set(kRestBytes, size);
        set(kRest, chunk);
    }
    /* `size` bytes of a free chunk that is in no list any more; it had `more` too many */
    Addr cut(Addr chunk, uint32_t size, uint32_t more, bool small)
    {
        if (!sound) return 0;
        if (more < 16) { setUsedWhole(chunk, size + more); return chunk; }
        setUsed(chunk, size);
        setFree(chunk + size, more);
        if (small) newRest(chunk + size, more); else intoFree(chunk + size, more);
        return chunk;
    }
    static Addr leftmost(Addr at) { const Addr a = load32(at + 0x10); return a ? a : load32(at + 0x14); }
    /* the smallest of the trees that is large enough for `size` (small: any will do); 0: the rest fits better, or none does */
    Addr fromTrees(uint32_t size, bool small)
    {
        const uint32_t map = get(kTreeMap);
        Addr best = 0, at = 0;
        uint32_t more = 0u - size;                               /* what the best one has too many */
        if (small) at = load32(m + kTrees + 4 * lowestBit(map));
        else {
            const uint32_t i = treeOf(size);
            Addr right = 0;                                      /* the last branch to larger ones that was passed */
            uint32_t bits = branchBits(size, i);
            for (at = load32(m + kTrees + 4 * i); at; bits <<= 1) {
                const uint32_t has = sizeAt(at) - size;
                if (has < more) { best = at; if (!(more = has)) break; }
                const Addr larger = load32(at + 0x14);
                at = load32(at + 0x10 + (bits >> 31) * 4);
                if (larger && larger != at) right = larger;
            }
            if (!at) at = right;                                 /* (an exact fit ends the search, below too) */
            if (!at && !best)
                if (const uint32_t trees = map & above(i)) at = load32(m + kTrees + 4 * lowestBit(trees));
        }
        for (; at && more; at = leftmost(at)) {
            const uint32_t has = sizeAt(at) - size;
            if (has < more) { best = at; more = has; }
        }
        if (!best || (!small && more >= get(kRestBytes) - size)) return 0;
        need(best >= lowest && best + size > best);
        if (!sound) return 0;
        outOfTree(best);
        return cut(best, size, more, small);
    }

    /* -> a chunk for so many bytes; 0: the heap has to grow (nothing is changed) */
    Addr take(uint32_t bytes)
    {
        const bool small = bytes <= 236;
        const uint32_t size = bytes < 11 ? 16 : bytes > 0xFFFFFFBFu ? ~0u : (bytes + 19) & ~15u;
        if (small) {
            const uint32_t i = size >> 3, lists = get(kListMap) >> i;
            if (lists & 3) {                                     /* one of this size or 8 bytes more */
                const uint32_t at = i + (~lists & 1);
                const Addr chunk = firstOfList(at);
                if (sound) setUsedWhole(chunk, 8 * at);
                return chunk;
            }
            if (size > get(kRestBytes)) {
                if (lists) {
                    const uint32_t at = i + lowestBit(lists);
                    return cut(firstOfList(at), size, 8 * at - size, true);
                }
                if (get(kTreeMap)) return fromTrees(size, true);
            }
        } else if (size != ~0u && get(kTreeMap)) {
            const Addr chunk = fromTrees(size, false);
            if (chunk || !sound) return chunk;
        }
        const uint32_t rest = get(kRestBytes), top = get(kTopBytes);
        if (size <= rest) {
            const Addr chunk = get(kRest);
            if (rest - size < 16) { set(kRestBytes, 0); set(kRest, 0); setUsedWhole(chunk, rest); return chunk; }
            set(kRestBytes, rest - size);
            set(kRest, chunk + size);
            setFree(chunk + size, rest - size);
            setUsed(chunk, size);
            return chunk;
        }
        if (size >= top) return 0;
        const Addr chunk = get(kTop);
        set(kTopBytes, top - size);
        set(kTop, chunk + size);
        store32(chunk + size + 4, (top - size) | 1);
        setUsed(chunk, size);
        return chunk;
    }

    /* -> false: the heap would give memory back to the system (nothing is changed) */
    bool release(Addr chunk)
    {
        const uint32_t head = load32(chunk + 4);
        uint32_t size = head & ~3u;
        const Addr next = chunk + size, top = get(kTop), rest = get(kRest);
        need(chunk >= lowest && head & 2);
        if (!sound) return true;
        const uint32_t before = head & 1 ? 0 : load32(chunk);    /* the free chunk in front of it */
        if (before & 1) return true;                             /* (memory straight from the system: the game keeps it) */
        if (next == top && get(kTopBytes) + size + before > get(kTrimAt)) return false;
        const uint32_t nextHead = load32(next + 4);
        if (before) {
            chunk -= before;
            size += before;
            need(chunk >= lowest);
            if (!sound) return true;
            if (chunk != rest) outOfFree(chunk, before);
            else if ((nextHead & 3) == 3) {                      /* the rest grows */
                set(kRestBytes, size);
                store32(next + 4, nextHead & ~1u);
                setFree(chunk, size);
                return true;
            }
        }
        need(next > chunk && nextHead & 1);
        if (!sound) return true;
        if (nextHead & 2) {
            store32(next + 4, nextHead & ~1u);
            setFree(chunk, size);
            intoFree(chunk, size);
            return true;
        }
        if (next == top) {
            size += get(kTopBytes);
            set(kTopBytes, size);
            set(kTop, chunk);
            store32(chunk + 4, size | 1);
            if (chunk == rest) { set(kRest, 0); set(kRestBytes, 0); }
            return true;
        }
        if (next == rest) {
            size += get(kRestBytes);
            set(kRest, chunk);
            set(kRestBytes, size);
            setFree(chunk, size);
            return true;
        }
        const uint32_t behind = nextHead & ~3u;
        outOfFree(next, behind);
        if (!sound) return true;
        size += behind;
        setFree(chunk, size);
        if (chunk == rest) set(kRestBytes, size); else intoFree(chunk, size);
        return true;
    }
};

PC_INLINE bool recorded() { return UNLIKELY(load32(kRecorder) != 0) && load32(kRecorder + 4) != 0; }

__attribute__((noinline, cold)) void broken(ppu_context* c, const char* what, Addr at)
{
    fprintf(stderr, "[heap] the game's memory is damaged (%s %08X): it stops, as it would by itself\n", what, at);
    StackFrame f(c, 16);
    callFunction(c, func_003727C8, 0x00453674);
}

/* false: the game's version has to do it, nothing is changed */
bool heapTake(ppu_context* c, Addr heap, uint32_t bytes, Addr& memory)
{
    if (recorded()) return false;
    if (UNLIKELY(!lock(c, heap + kHeapLock, 0x0045312C))) { broken(c, "its lock", heap); memory = 0; return true; }
    Heap h(heap);
    const Addr chunk = h.take(bytes);
    if (UNLIKELY(!h.sound)) { broken(c, "looking for memory in", heap); memory = 0; return true; }
    unlock(c, heap + kHeapLock, 0x004531E4);
    memory = chunk + 8;
    return chunk != 0;
}
bool heapRelease(ppu_context* c, Addr heap, Addr memory)
{
    if (!memory) return true;
    if (recorded()) return false;
    if (UNLIKELY(!lock(c, heap + kHeapLock, 0x0045312C))) { broken(c, "its lock", heap); return true; }
    Heap h(heap);
    const bool done = h.release(memory - 8);
    if (UNLIKELY(!h.sound)) { broken(c, "giving back", memory); return true; }
    unlock(c, heap + kHeapLock, 0x004531E4);
    return done;
}

/* the same for the rest of the PC code: whoever does it */
Addr takeMemory(ppu_context* c, uint32_t bytes, uint32_t alignment)
{
    Addr memory = 0;
    if (LIKELY((int32_t)alignment <= 16) && LIKELY(heapTake(c, kHeap, bytes, memory))) return memory;
    StackFrame f(c, 16);
    if ((int32_t)alignment <= 16) {
        c->gpr[3] = kHeap; c->gpr[4] = bytes;
        callFunction(c, func_004541D0, 0x00456470);
    } else {
        c->gpr[3] = alignment; c->gpr[4] = bytes;
        callFunction(c, func_004563B8, 0x00362280);
    }
    return argInt(c, 3);
}
void giveBack(ppu_context* c, Addr memory)
{
    if (!memory || (memory >= load32(kAreas) && memory < load32(kAreas + 4))) return;
    if (LIKELY(heapRelease(c, kHeap, memory))) return;
    StackFrame f(c, 16);
    c->gpr[3] = kHeap; c->gpr[4] = memory;
    callFunction(c, func_00453480, 0x00456440);
}

/* ---- the areas ---- */

enum : uint32_t { kKeptBlocks = 8 };
/* how many bytes a closed scope leaves its area */
uint32_t keptBytes()
{
    static uint32_t s_kept;                                      /* + 1; 0: not asked yet */
    if (UNLIKELY(!s_kept)) {
        const char* e = getenv("PS3_PC_AREA_KEEP");
        const int kb = e && *e ? atoi(e) : 512;
        s_kept = (kb < 0 ? 0u : kb > 16384 ? 16384u : (uint32_t)kb) * 1024 + 1;
        fprintf(stderr, "[areas] a closed scope leaves its area up to %u KB of blocks (PS3_PC_AREA_KEEP)\n", (s_kept - 1) / 1024);
    }
    return s_kept - 1;
}

}   /* namespace */

/* What these two leave to the game (the heap has to grow or to shrink) begins with r3 and r4 again: where another thread had the lock,
 * or waited for it, the library's answer stands there */
bool leftToGame(ppu_context* c, uint64_t r3, uint64_t r4, uint64_t lr)
{
    c->gpr[3] = r3;
    c->gpr[4] = r4;
    c->lr = lr;
    return false;
}

/* 004541D0 memory from a heap (r3): bytes (r4) -> it, or 0 */
bool heap_take(ppu_context* c)
{
    const uint64_t r3 = c->gpr[3], r4 = c->gpr[4], lr = c->lr;
    Addr memory;
    if (UNLIKELY(!heapTake(c, (Addr)r3, (uint32_t)r4, memory))) return leftToGame(c, r3, r4, lr);
    returnAddr(c, memory);
    return true;
}
/* 00453480 and back to it (r4) */
bool heap_release(ppu_context* c)
{
    const uint64_t r3 = c->gpr[3], r4 = c->gpr[4], lr = c->lr;
    return LIKELY(heapRelease(c, (Addr)r3, (Addr)r4)) || leftToGame(c, r3, r4, lr);
}

/* the game's "new": 003624D0 bytes (r3), 003622E0 with their alignment (r4), 003622B8 the two as a pair at r3 (nothing for none) */
bool memory_new(ppu_context* c)
{
    const int32_t bytes = (int32_t)argInt(c, 3);
    returnAddr(c, takeMemory(c, (uint32_t)(bytes < 4 ? 4 : bytes), 16));
    return true;
}
bool memory_new_aligned(ppu_context* c)
{
    const int32_t bytes = (int32_t)argInt(c, 3);
    returnAddr(c, takeMemory(c, (uint32_t)(bytes < 4 ? 4 : bytes), argInt(c, 4)));
    return true;
}
bool memory_new_pair(ppu_context* c)
{
    const Addr pair = argInt(c, 3);
    const uint32_t bytes = load32(pair);
    returnAddr(c, bytes ? takeMemory(c, bytes, load32(pair + 4)) : 0);
    return true;
}
/* 003621E0, 00361FD8 its "delete" */
bool memory_delete(ppu_context* c)
{
    giveBack(c, argInt(c, 3));
    return true;
}

/* 00361B78 memory (r4) back to where it is from (r3, area_ask; its method +0x14): an area does not want it */
bool memory_return(ppu_context* c)
{
    const Addr kind = argInt(c, 3), memory = argInt(c, 4);
    c->gpr[3] = kind;
    if (!memory) return true;
    const Method back = method(kind, 0x14);
    if (back.code == 0x004D12F0) return true;
    if (back.code == 0x003621D8) { giveBack(c, memory); return true; }
    StackFrame f(c, 16);
    c->gpr[4] = memory;
    call(c, back, 0x00361BB8);
    return true;
}

/* 00362588 opens a scope of an area (r3) -> how far its block at work is used. One thread at a time has scopes, in whatever area:
 * the lock is held until the scope is closed. */
bool area_open(ppu_context* c)
{
    const Addr area = argInt(c, 3);
    if (UNLIKELY(!load8(kAreas + 0x20))) return false;           /* (the very first one makes the lock) */
    lock(c, kAreas + 8, 0x003625D0);
    uint32_t open = load32(area + kScopeCount);
    if (UNLIKELY((int32_t)load32(area + kScopeRoom) < (int32_t)open + 1)) {
            StackFrame f(c, 16);
        c->gpr[3] = area + kScopes;
        c->gpr[4] = (uint64_t)(int64_t)((int32_t)open + 1);
        callFunction(c, func_004D1B88, 0x003625F0);
            open = load32(area + kScopeCount);
    }
    const Addr scope = load32(area + kScopes) + 8 * open;
    const uint32_t block = load32(area + kBlockIndex);
    const uint32_t used = (int32_t)load32(area + kBlockCount) > 0 ? load32(load32(area + kBlocks) + 12 * block + 8) : 0;
    store32(area + kScopeCount, open + 1);
    store32(scope, block);
    store32(scope + 4, used);
    returnAddr(c, used);
    return true;
}

/* 00362820 closes it: everything the area gave since is free again */
bool area_close(ppu_context* c)
{
    const Addr area = argInt(c, 3);
    const uint32_t open = load32(area + kScopeCount) - 1;
    int32_t count = (int32_t)load32(area + kBlockCount);
    if (count > 0) {
        const Addr blocks = load32(area + kBlocks), scope = load32(area + kScopes) + 8 * open;
        const uint32_t block = load32(scope), used = load32(scope + 4);
        for (uint32_t i = load32(area + kBlockIndex); (int32_t)i > (int32_t)block; i--) store32(blocks + 12 * i + 8, load32(blocks + 12 * i));
        store32(area + kBlockIndex, block);
        store32(blocks + 12 * block + 8, used ? used : load32(blocks + 12 * block));
        int32_t keep = (int32_t)block + 1;                       /* the blocks behind it: the first few stay */
        if (keep < count) {
            uint32_t room = keptBytes();
            for (uint32_t k = 0; k < kKeptBlocks && keep < count; k++, keep++) {
                const uint32_t bytes = load32(blocks + 12 * (uint32_t)keep + 4) - load32(blocks + 12 * (uint32_t)keep);
                if (bytes > room) break;
                room -= bytes;
            }
            while (count > keep) {
                store32(area + kBlockCount, (uint32_t)--count);
                giveBack(c, load32(blocks + 12 * (uint32_t)count));
            }
        }
    }
    store32(area + kScopeCount, open);
    unlock(c, kAreas + 8, 0x0036294C);
    return true;
}

}   /* namespace game */
