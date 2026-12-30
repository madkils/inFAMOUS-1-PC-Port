/* The game's own data, as the PC code in this folder reads and writes it.
 *
 * The game keeps its objects in the PS3's format: big-endian, pointers of 32 bits ("guest addresses"), at
 * vm_base + address. The PC code works on plain host values (uint32_t, float, __m128) and converts where it
 * loads and stores, nowhere else.
 *
 * A store of a word to a page the engine watches (SPU reservations, the table of contents, the null page) has
 * to go through the engine: g_ppu_st_pmap holds 1 for every page that needs nothing. 3 is such a page on which a line
 * (128 bytes) was reserved once, by an SPU or by a lwarx of the translated code: it stays 3 for good, and one bit a line in
 * g_spu_coh_bitmap says which. Only those lines are watched; to refuse the whole page would turn PC versions off for ever
 * after one call of the game's own code near their data. Vectors are stored without that test, as the translated code's
 * stvx does. */
#pragma once
#include <stdint.h>
#include <string.h>
#include <immintrin.h>

#include "ppu_recomp.h"             /* the registers (ppu_context) and the engine's side of game memory, as the translated code sees them */
#include "ps3emu/ppu_hooks.h"

extern "C" uint64_t g_ppu_icall_tbl[8192];
extern "C" void ps3_indirect_call(ppu_context* ctx);      /* (a macro in the module build: one declaration a line, no block) */
extern "C" uint64_t spu_lockline_mask_ea(uint32_t ea);     /* the lock of a line the SPUs reserve (spu_coherency.h) */
extern "C" void spu_lockline_lock_mask(uint64_t mask);
extern "C" void spu_lockline_unlock_mask(uint64_t mask);
extern "C" void spu_coh_notify_write_except(uint32_t ea, const void* self);
extern "C" PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);      /* a translated function that ends with a jump leaves the target here */

#define PC_INLINE static inline __attribute__((always_inline))
#define LIKELY(x) __builtin_expect(!!(x), 1)
#define UNLIKELY(x) __builtin_expect(!!(x), 0)

namespace game {

typedef uint32_t Addr;
typedef __m128 Vec;                 /* x, y, z, w in lanes 0..3, host floats */
/* r2 of all of the game's code. A place in its table of contents, or in a source file's own table, is written as the difference of
 * two addresses, not as the number in the game's code: tools/edition.py changes addresses for another edition of the game. */
constexpr Addr kToc = 0x0078BFC0;

/* ---- scalars ---- */
PC_INLINE uint8_t load8(Addr a) { return *(volatile const uint8_t*)(vm_base + a); }
PC_INLINE uint16_t load16(Addr a) { uint16_t v; memcpy(&v, vm_base + a, 2); return __builtin_bswap16(v); }
PC_INLINE uint32_t load32(Addr a) { uint32_t v; memcpy(&v, vm_base + a, 4); return __builtin_bswap32(v); }
PC_INLINE uint64_t load64(Addr a) { uint64_t v; memcpy(&v, vm_base + a, 8); return __builtin_bswap64(v); }
PC_INLINE uint32_t bitsOf(float f) { uint32_t v; memcpy(&v, &f, 4); return v; }
PC_INLINE float fromBits(uint32_t v) { float f; memcpy(&f, &v, 4); return f; }
PC_INLINE float loadFloat(Addr a) { return fromBits(load32(a)); }

/* the lines of a page that were reserved, bit 0 = its first 128 bytes */
PC_INLINE uint32_t watchedLines(uint32_t page)
{
    uint32_t v;
    memcpy(&v, (const void*)(g_spu_coh_bitmap + 4 * (size_t)page), 4);
    return v;
}
/* may a word there be stored without the engine? */
PC_INLINE bool plainPage(Addr a)
{
    const uint8_t v = __atomic_load_n(&g_ppu_st_pmap[a >> 12], __ATOMIC_RELAXED);
    return LIKELY(v == 1) || (v == 3 && !(watchedLines(a >> 12) >> (a >> 7 & 31) & 1));
}
/* the game's memory, watched or not (not the null page, the table of contents, a device) */
PC_INLINE bool gamePage(Addr a) { return (__atomic_load_n(&g_ppu_st_pmap[a >> 12], __ATOMIC_RELAXED) & 5) == 1; }
/* is no line of a block (bytes > 0) watched? */
PC_INLINE bool plainPages(Addr a, uint32_t bytes)
{
    for (uint32_t p = a >> 12, last = (a + bytes - 1) >> 12; ; p++) {
        const uint8_t v = __atomic_load_n(&g_ppu_st_pmap[p], __ATOMIC_RELAXED);
        if (UNLIKELY(v != 1)) {
            const uint32_t from = p == a >> 12 ? a >> 7 & 31 : 0, to = p == last ? (a + bytes - 1) >> 7 & 31 : 31;
            if (v != 3 || (watchedLines(p) & (~0u << from) & (~0u >> (31 - to)))) return false;
        }
        if (p == last) return true;
    }
}
/* after the stores into such a block: a watch that came meanwhile hears of them */
PC_INLINE void storedPages(Addr a, uint32_t bytes)
{
    __atomic_signal_fence(__ATOMIC_SEQ_CST);
    if (UNLIKELY(!plainPages(a, bytes)))
        for (Addr line = a & ~127u; line < a + bytes; line += 128) ppu_store_pm_recheck(line, 128);
}
/* The word at a (gamePage) becomes `now` if it still is `was`, both as they lie in memory; else `was` is what it is. On a watched
 * line it goes under the line's lock and is told, as the translated stwcx. does it. */
static __attribute__((noinline, cold, unused)) bool swapWatched(Addr a, uint32_t& was, uint32_t now)
{
    const uint64_t lines = spu_lockline_mask_ea(a);
    spu_lockline_lock_mask(lines);
    const bool done = __atomic_compare_exchange_n((uint32_t*)(void*)(vm_base + a), &was, now, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    if (done) spu_coh_notify_write_except(a, nullptr);           /* under the same lock: it was taken a second time for this */
    spu_lockline_unlock_mask(lines);
    return done;
}
PC_INLINE bool swapWord(Addr a, uint32_t& was, uint32_t now)
{
    if (UNLIKELY(!plainPage(a))) return swapWatched(a, was, now);
    if (!__atomic_compare_exchange_n((uint32_t*)(void*)(vm_base + a), &was, now, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) return false;
    if (UNLIKELY(!plainPage(a))) ppu_store_pm_recheck(a, 4);
    return true;
}
PC_INLINE void store32(Addr a, uint32_t v)
{
    if (LIKELY(plainPage(a))) {
        v = __builtin_bswap32(v);
        memcpy(vm_base + a, &v, 4);
        __atomic_signal_fence(__ATOMIC_SEQ_CST);
        if (UNLIKELY(!plainPage(a))) ppu_store_pm_recheck(a, 4);
        return;
    }
    ppu_lean_st32(a, v);
}
PC_INLINE void store16(Addr a, uint16_t v)
{
    if (LIKELY(plainPage(a))) {
        v = __builtin_bswap16(v);
        memcpy(vm_base + a, &v, 2);
        __atomic_signal_fence(__ATOMIC_SEQ_CST);
        if (UNLIKELY(!plainPage(a))) ppu_store_pm_recheck(a, 2);
        return;
    }
    ppu_lean_st16(a, v);
}
PC_INLINE void store8(Addr a, uint8_t v)
{
    if (LIKELY(plainPage(a))) {
        *(volatile uint8_t*)(vm_base + a) = v;
        __atomic_signal_fence(__ATOMIC_SEQ_CST);
        if (UNLIKELY(!plainPage(a))) ppu_store_pm_recheck(a, 1);
        return;
    }
    ppu_lean_st8(a, v);
}
PC_INLINE void storeFloat(Addr a, float f) { store32(a, bitsOf(f)); }

/* the same words somewhere else: 64 bytes, a matrix (16-byte aligned; as stvx, without the page test) */
PC_INLINE void copyMatrix(Addr to, Addr from)
{
    to &= ~15u;
    from &= ~15u;
    const __m128i a = _mm_loadu_si128((const __m128i*)(vm_base + from)), b = _mm_loadu_si128((const __m128i*)(vm_base + from + 16));
    const __m128i d = _mm_loadu_si128((const __m128i*)(vm_base + from + 32)), e = _mm_loadu_si128((const __m128i*)(vm_base + from + 48));
    _mm_storeu_si128((__m128i*)(vm_base + to), a); _mm_storeu_si128((__m128i*)(vm_base + to + 16), b);
    _mm_storeu_si128((__m128i*)(vm_base + to + 32), d); _mm_storeu_si128((__m128i*)(vm_base + to + 48), e);
}

/* this data is needed soon */
PC_INLINE void prefetch(Addr a) { _mm_prefetch((const char*)(vm_base + a), _MM_HINT_T0); }

/* ---- vectors (16-byte aligned in the game's data) ---- */
PC_INLINE __m128i swapWords(__m128i v)
{
    return _mm_shuffle_epi8(v, _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12));
}
PC_INLINE Vec loadVec(Addr a)
{
    return _mm_castsi128_ps(swapWords(_mm_loadu_si128((const __m128i*)(vm_base + (a & ~15u)))));
}
PC_INLINE void storeVec(Addr a, Vec v)
{
    _mm_storeu_si128((__m128i*)(vm_base + (a & ~15u)), swapWords(_mm_castps_si128(v)));
}
/* three floats at any address: x, y, z and w = z (what the game's unaligned load of a point leaves there) */
PC_INLINE Vec loadPoint(Addr a)
{
    uint64_t xy;
    uint32_t z;
    memcpy(&xy, vm_base + a, 8);
    memcpy(&z, vm_base + a + 8, 4);
    const __m128i v = _mm_unpacklo_epi64(_mm_cvtsi64_si128((long long)xy), _mm_cvtsi32_si128((int)z));
    return _mm_castsi128_ps(_mm_shuffle_epi8(v, _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 11, 10, 9, 8)));
}

/* ---- the registers a function gets its arguments in and gives its result in ---- */
PC_INLINE uint32_t argInt(const ppu_context* c, int r) { return (uint32_t)c->gpr[r]; }
PC_INLINE Vec argVec(const ppu_context* c, int v)
{
    return _mm_castsi128_ps(swapWords(_mm_loadu_si128((const __m128i*)&c->vr[v])));
}
PC_INLINE void setVec(ppu_context* c, int r, Vec v)
{
    _mm_storeu_si128((__m128i*)&c->vr[r], swapWords(_mm_castps_si128(v)));
}
PC_INLINE void returnInt(ppu_context* c, int32_t v) { c->gpr[3] = (uint64_t)(int64_t)v; }
PC_INLINE void returnAddr(ppu_context* c, Addr v) { c->gpr[3] = v; }
PC_INLINE void returnVec(ppu_context* c, Vec v) { setVec(c, 2, v); }

/* ---- calling code the game still runs itself ---- */

/* Room on the game's stack for the out parameters of such calls (their addresses are guest addresses). */
struct StackFrame {
    ppu_context* c;
    uint64_t old;
    StackFrame(ppu_context* ctx, uint32_t bytes) : c(ctx), old(ctx->gpr[1])      /* bytes: a multiple of 16 */
    {
        c->gpr[1] = old - (0x70 + bytes);
        store32((Addr)c->gpr[1], 0);                      /* the back chain, for stack dumps */
        store32((Addr)c->gpr[1] + 4, (uint32_t)old);
    }
    ~StackFrame() { c->gpr[1] = old; }
    Addr room() const { return (Addr)c->gpr[1] + 0x70; }  /* above the area the callee may use */
};

/* A C++ virtual method of a game object: vtable slot -> descriptor {code, the module's table of contents} */
struct Method { uint32_t code, toc; };
PC_INLINE Method method(Addr object, uint32_t slot)
{
    const Addr desc = load32(load32(object) + slot);
    return Method{load32(desc), load32(desc + 4)};
}
/* a translated function that ends with a jump leaves the target to its caller */
PC_INLINE void finishJumps(ppu_context* c)
{
    while (UNLIKELY(g_trampoline_fn != 0)) {
        void (*next)(void*) = g_trampoline_fn;
        g_trampoline_fn = 0;
        next(c);
    }
}
/* runs it: the arguments are in gpr[3..] already. returnAddress = where the game's own call site returns to
 * (diagnostics and a few engine hooks look at it). */
void call(ppu_context* c, Method m, uint32_t returnAddress);
/* the same for a function of the game known by its address (func_XXXXXXXX of the translation) */
PC_INLINE void callFunction(ppu_context* c, void (*translated)(ppu_context*), uint32_t returnAddress)
{
    c->lr = returnAddress;
    translated(c);
    finishJumps(c);
}

PC_INLINE bool mainThread(const ppu_context* c) { return c->thread_id == 1; }

}   /* namespace game */
