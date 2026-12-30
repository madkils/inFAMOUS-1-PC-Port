/* The game's C library: copying and filling memory, the remainder of a division; and its pools of small objects. */
#include "game_functions.h"
#include "memory_areas.h"
#include "../spoons.h"
#include <stdio.h>

namespace game {

/* 0037DCD0 makes a pool: r5 so many objects, r6 so many more whenever it is empty (0: never), r10 their alignment, and by the stack their size.
 * Five of the game's pools never get more: sound effects 2,500, what is in the water 8 sets of 512 contacts, events that count for
 * experience 384 with 1,536 details. Without a sound effect left a sound is not played, but the other four write into the object they did not
 * get: the ninth thing in one piece of water overwrites the beginning of memory. Everybody who takes an object asks for more
 * by himself when the pool has a number here, so it gets one (PS3_PC_SPOONS, word `pools`; memory only when a pool runs dry). */
static const bool s_poolsGrow = spoons_word("pools") != 0;

bool pool_make(ppu_context* c)
{
    const int32_t first = (int32_t)argInt(c, 5);
    if (s_poolsGrow && first > 0 && !(int32_t)argInt(c, 6)) c->gpr[6] = first < 32 ? (uint32_t)first : (uint32_t)first / 4;
    return false;                                                /* the rest is the game's */
}

/* ---- the particles' memory: two halves, one for each frame in turn. What does not fit any more is thrown away with all its particles ----
 * The object (0x8F8D60): +0 the two halves in main memory, +4 in video memory, +8 {begin, next free, end, most} of this frame's half, +0x18
 * the same for video memory (what the graphics chip reads: the sprites), +0x28 which half. Everybody asks for the end that stands
 * there, so a half may have any size.
 * PS3_PC_SPOONS, word `particles`: 4 MB a half in both instead of 1.5 and 1.75 MB. The explosion at the start of a new game asks for more than
 * 2.5 MB of video memory a frame, for 150 frames: with 1.75 MB a quarter of its fire and dust was thrown away. The larger halves are
 * memory of their own that the chip is told of; the game's place for them stays empty. */
static const uint32_t kPs3Half = 0x180000, kHalf = 0x400000, kPs3VideoHalf = 0x1C0000, kVideoHalf = 0x400000;
static uint32_t s_particleHalf = kPs3Half, s_videoHalf = kPs3VideoHalf;

/* so many bytes from the system, in pages of 1 MB; 0: there are none. `chip`: the graphics chip can read them, too */
Addr systemMemory(ppu_context* c, uint32_t bytes, bool chip)
{
    StackFrame f(c, 16);
    store32(f.room(), 0);
    c->gpr[3] = bytes; c->gpr[4] = 0x400; c->gpr[5] = f.room();                            /* sys_memory_allocate */
    c->gpr[11] = 348;
    lv2_syscall(c);
    const Addr at = argInt(c, 3) ? 0 : load32(f.room());
    if (!at || !chip) return at;
    const uint64_t toc = c->gpr[2], back = c->lr;
    c->gpr[3] = at; c->gpr[4] = bytes; c->gpr[5] = f.room();                               /* cellGcmMapMainMemory */
    callFunction(c, func_0055D64C, 0x0021A2B4);
    c->gpr[2] = toc; c->lr = back;
    if (!argInt(c, 3)) return at;
    c->gpr[3] = at;                                                                        /* sys_memory_free */
    c->gpr[11] = 349;
    lv2_syscall(c);
    return 0;
}

/* 0021A268 gets it, once, when the game begins */
bool particles_make(ppu_context* c)
{
    s_particleHalf = kPs3Half;
    s_videoHalf = kPs3VideoHalf;
    if (g_checking || !spoons_word("particles")) return false;
    const Addr o = argInt(c, 3);
    const uint64_t r3 = c->gpr[3];
    const Addr main = systemMemory(c, kHalf * 2, false);
    if (!main) { c->gpr[3] = r3; return false; }                                           /* no room for it: the game's own size */
    Addr video = systemMemory(c, kVideoHalf * 2, true);
    if (!video) video = load32(0x00918120 + 0x2020) + 0x310000;                            /* the game's: behind the copies of shader programs */
    else s_videoHalf = kVideoHalf;
    s_particleHalf = kHalf;
    store32(o, main);
    store32(o + 4, video);
    returnAddr(c, video);
    return true;
}

/* 0021A080 a frame's half begins, unless it has already */
bool particles_begin(ppu_context* c)
{
    if (s_particleHalf == kPs3Half) return false;
    const Addr o = argInt(c, 3);
    const uint32_t half = load32(o + 0x28);
    const auto begin = [](Addr area, Addr at, uint32_t bytes) {
        if (load32(area + 4)) return;
        store32(area + 8, at + bytes);
        store32(area + 4, at);
        store32(area, at);
    };
    begin(o + 8, load32(o) + s_particleHalf * half, s_particleHalf);
    begin(o + 0x18, load32(o + 4) + s_videoHalf * half, s_videoHalf);
    returnAddr(c, o + 0x18);
    return true;
}

/* ---- what the walks through the scene find: two blocks for all views of a frame, filled by the walk jobs, read by the draw lists' jobs ----
 * One walk goes through one loaded part of the world for one view and leaves an entry of 256 bytes in the directory, one more for every 1,792
 * things, and 12 bytes for each thing. The PS3 has room for 100 entries and 30,720 things. What a walk finds after that is not drawn, and
 * nobody is told. The object (0x914E80): +0x100 {the directory's end so far, its begin, its limit}, +0x180 the same for the things.
 * PS3_PC_SPOONS, word `scene`: 400 entries and 122,880 things (1.2 MB more). The PC versions of the draw lists' jobs take the directory's
 * room from here (directory_length in natives/spu/draw_list.h); the translated ones read the first 100 entries, as ever.
 * 00250638 makes them, once, when the game begins. */
bool scene_lists_make(ppu_context* c)
{
    static const uint32_t kPs3Entries = 25600, kPs3Things = 368640, kMore = 4;
    if (g_checking || !spoons_word("scene")) return false;
    const Addr o = argInt(c, 3);
    const uint64_t r3 = c->gpr[3], back = c->lr;
    const auto get = [&](uint32_t bytes) {
        c->gpr[3] = bytes;
        c->gpr[4] = 128;
        callFunction(c, func_003622E0, 0x00250658);
        return argInt(c, 3);
    };
    const auto begin = [](Addr area, Addr at, uint32_t bytes) {
        store32(area, at);
        store32(area + 4, at);
        store32(area + 8, at + bytes);
    };
    const Addr entries = get(kPs3Entries * kMore), things = entries ? get(kPs3Things * kMore) : 0;
    c->lr = back;
    if (!things) {                                               /* no memory for it: the game's own size */
        if (entries) { c->gpr[3] = entries; callFunction(c, func_003621E0, 0x00250658); c->lr = back; }
        c->gpr[3] = r3;
        return false;
    }
    begin(o + 0x100, entries, kPs3Entries * kMore);
    begin(o + 0x180, things, kPs3Things * kMore);
    returnAddr(c, things);
    return true;
}

/* more than this stays with the game's version (none of the frame's own copies are that large) */
static const uint32_t kMostBytes = 1u << 20;

/* 00447DAC memcpy(to, from, bytes) -> to. false: blocks that overlap and pages the engine watches. */
bool memory_copy(ppu_context* c)
{
    const Addr to = argInt(c, 3), from = argInt(c, 4);
    if (c->gpr[5] > kMostBytes) return false;
    const uint32_t n = (uint32_t)c->gpr[5];
    if (UNLIKELY(to - from < n || from - to < n)) return false;
    if (n) {
        if (UNLIKELY(!plainPages(to, n))) return false;
        uint8_t* d = vm_base + to;
        const uint8_t* s = vm_base + from;
        if (n > 512) {
            memcpy(d, s, n);
        } else if (n >= 16) {                                    /* the last 16 bytes may lie over the ones before */
            const __m128i end = _mm_loadu_si128((const __m128i*)(s + n - 16));
            for (uint32_t k = 0; k + 16 < n; k += 16) _mm_storeu_si128((__m128i*)(d + k), _mm_loadu_si128((const __m128i*)(s + k)));
            _mm_storeu_si128((__m128i*)(d + n - 16), end);
        } else if (n >= 8) {
            uint64_t a, b;
            memcpy(&a, s, 8); memcpy(&b, s + n - 8, 8);
            memcpy(d, &a, 8); memcpy(d + n - 8, &b, 8);
        } else if (n >= 4) {
            uint32_t a, b;
            memcpy(&a, s, 4); memcpy(&b, s + n - 4, 4);
            memcpy(d, &a, 4); memcpy(d + n - 4, &b, 4);
        } else {
            for (uint32_t k = 0; k < n; k++) ((volatile uint8_t*)d)[k] = s[k];
        }
        storedPages(to, n);
    }
    returnAddr(c, to);
    return true;
}

/* 00448368 memmove(to, from, bytes) -> to: the blocks may overlap */
bool memory_move(ppu_context* c)
{
    const Addr to = argInt(c, 3), from = argInt(c, 4);
    if (c->gpr[5] > kMostBytes) return false;
    const uint32_t n = (uint32_t)c->gpr[5];
    if (to - from >= n && from - to >= n) return memory_copy(c);
    if (n && to != from) {
        if (UNLIKELY(!plainPages(to, n))) return false;
        uint8_t* d = vm_base + to;
        const uint8_t* s = vm_base + from;
        if (n >= 16) {                                           /* towards the side the block moves away from; what is left over, read before */
            if (to < from) {
                const __m128i end = _mm_loadu_si128((const __m128i*)(s + n - 16));
                for (uint32_t k = 0; k + 16 < n; k += 16) _mm_storeu_si128((__m128i*)(d + k), _mm_loadu_si128((const __m128i*)(s + k)));
                _mm_storeu_si128((__m128i*)(d + n - 16), end);
            } else {
                const __m128i start = _mm_loadu_si128((const __m128i*)s);
                for (uint32_t k = n; k > 16; k -= 16) _mm_storeu_si128((__m128i*)(d + k - 16), _mm_loadu_si128((const __m128i*)(s + k - 16)));
                _mm_storeu_si128((__m128i*)d, start);
            }
        } else {
            uint8_t b[16];
            for (uint32_t k = 0; k < n; k++) b[k] = ((const volatile uint8_t*)s)[k];
            for (uint32_t k = 0; k < n; k++) ((volatile uint8_t*)d)[k] = b[k];
        }
        storedPages(to, n);
    }
    returnAddr(c, to);
    return true;
}

/* 00452AB0 memset(to, byte, bytes); r3 stays as it is */
bool memory_fill(ppu_context* c)
{
    const Addr to = argInt(c, 3);
    const uint32_t n = argInt(c, 5);
    if (n > kMostBytes) return false;
    if (!n) return true;
    if (UNLIKELY(!plainPages(to, n))) return false;
    uint8_t* d = vm_base + to;
    const uint8_t byte = (uint8_t)c->gpr[4];
    if (n > 512) {
        memset(d, byte, n);
    } else if (n >= 16) {
        const __m128i v = _mm_set1_epi8((char)byte);
        for (uint32_t k = 0; k + 16 < n; k += 16) _mm_storeu_si128((__m128i*)(d + k), v);
        _mm_storeu_si128((__m128i*)(d + n - 16), v);
    } else if (n >= 4) {
        const uint32_t v = byte * 0x01010101u;
        for (uint32_t k = 0; k + 4 < n; k += 4) memcpy(d + k, &v, 4);
        memcpy(d + n - 4, &v, 4);
    } else {
        for (uint32_t k = 0; k < n; k++) ((volatile uint8_t*)d)[k] = byte;
    }
    storedPages(to, n);
    return true;
}

/* x mod y of finite numbers, y not zero: exact, with the sign of x (the game subtracts y times powers of two, which is
 * exact too) */
static float exactRemainder(float x, float y)
{
    uint32_t ux = bitsOf(x);
    const uint32_t uy = bitsOf(y) & 0x7FFFFFFFu, sign = ux & 0x80000000u;
    ux &= 0x7FFFFFFFu;
    if (ux <= uy) return ux == uy ? fromBits(sign) : x;
    int ex = (int)(ux >> 23), ey = (int)(uy >> 23);
    uint32_t mx = ux & 0x7FFFFFu, my = uy & 0x7FFFFFu;
    if (ex) mx |= 0x800000u; else { ex = 1; while (!(mx & 0x800000u)) { mx <<= 1; ex--; } }
    if (ey) my |= 0x800000u; else { ey = 1; while (!(my & 0x800000u)) { my <<= 1; ey--; } }
    for (; ex > ey; ex--) { if (mx >= my) mx -= my; mx <<= 1; }
    if (mx >= my) mx -= my;
    if (!mx) return fromBits(sign);
    while (!(mx & 0x800000u)) { mx <<= 1; ex--; }
    const uint32_t r = ex > 0 ? ((uint32_t)ex << 23) | (mx & 0x7FFFFFu) : mx >> (1 - ex);
    return fromBits(r | sign);
}

/* 004447C0 fmodf(f1, f2) -> f1. Not for this code: what is no finite number, and a division by zero (the game notes an error). */
bool fmod_float(ppu_context* c)
{
    const float x = (float)c->fpr[1], y = (float)c->fpr[2];
    if (!(__builtin_fabsf(x) <= 3.40282347e+38f && __builtin_fabsf(y) <= 3.40282347e+38f) || y == 0.0f) return false;
    c->fpr[1] = x == 0.0f ? x : exactRemainder(x, y);
    return true;
}

}   /* namespace game */
