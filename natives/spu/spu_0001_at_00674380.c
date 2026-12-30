/* The video decoder (an SPU thread of its own, program 1 at 0x00674380): its two most used functions as PC code.
 *
 * What it is for. The logos, the films and the televisions in the city. The program waits for a frame, takes its picture
 * apart in blocks of 8 x 8 and builds them from the frame before, plain patterns and transformed blocks. Everything about the
 * format, the queues and the copies to main memory stays with the translation; here are
 *
 *   0xEAD0 (block, reader)   the 63 numbers of a transformed block behind the first one, from the bit stream
 *   0xCF00 (to, stride, block, scale, from, stride)   the transform back, added to the picture of the frame before
 *
 * Every picture is built on the one before, so a difference would grow from frame to frame: both give exactly the same numbers
 * as the original. That costs nothing here, it is whole numbers all the way.
 *
 *   reader   +0 bits held   +4 where the next word of the stream is   +8 how many bits are held (0 .. 31)
 *            the stream is words, their lowest bit first
 *
 * Instead of the original's steps: bits come from a 64-bit register that is filled a word at a time, not tested before each bit;
 * a number goes to its place in the block at once, not by way of a list in the order of the stream; the transform does eight
 * columns, then eight rows at a time; a block of one plain colour change skips it.
 *
 * Declines (return 0, nothing written): addresses that are not aligned or run out of local store, a scale the format does not have, a
 * reader whose held bits do not fit their count. */
#include "native.h"

enum { SCALES = 0x15C60, SCALE_SIZE = 0x100, LAST = 0x3FE00 };

static inline uint32_t be32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }

/* ---- the numbers of a block ---- */

/* where the n-th number of the stream's order goes: it runs through squares of 2 x 2, and those through squares again */
static const uint8_t PLACE[64] = {
     0,  1,  8,  9,  2,  3, 10, 11,  4,  5, 12, 13,  6,  7, 14, 15,
    20, 21, 28, 29, 22, 23, 30, 31, 16, 17, 24, 25, 32, 33, 40, 41,
    34, 35, 42, 43, 48, 49, 56, 57, 50, 51, 58, 59, 18, 19, 26, 27,
    36, 37, 44, 45, 38, 39, 46, 47, 52, 53, 60, 61, 54, 55, 62, 63
};

/* An entry of the list of what is still to come: a number's position in the stream's order * 4 + what it stands for */
enum { SIXTEEN = 0, TWELVE = 1, FOUR = 2, ONE = 3 };     /* four and three fours behind them; three fours; four numbers; one */

typedef struct { uint64_t held; uint32_t count, next; const uint8_t* ls; } reader;

static inline void fill(reader* r)          /* at least 32 bits */
{
    if (r->count >= 32) return;
    r->held |= (uint64_t)be32(r->ls + r->next) << r->count;
    r->next += 4;
    r->count += 32;
}
static inline uint32_t take(reader* r, uint32_t n) { const uint32_t v = (uint32_t)r->held & ((1u << n) - 1); r->held >>= n; r->count -= n; return v; }

static inline void put(uint8_t* block, uint32_t n, int32_t v)
{
    const uint16_t be = __builtin_bswap16((uint16_t)v);
    memcpy(block + 2 * PLACE[n & 63], &be, 2);
}
/* bits - 1 of the number, below its highest bit, and its sign */
static inline int32_t number(reader* r, uint32_t bits)
{
    const uint32_t v = take(r, bits), top = 1u << (bits - 1);
    const int32_t size = (int32_t)((v & (top - 1)) | top);
    return v & top ? -size : size;
}

static int read_block(spu_context* c)
{
    uint8_t* const ls = c->ls;
    const uint32_t to = c->gpr[3]._u32[0] & 0x3FFFFu, from = c->gpr[4]._u32[0] & 0x3FFFFu, sp = c->gpr[1]._u32[0] & 0x3FFFFu;
    if ((to | from) & 3u || to > LAST || from > LAST || sp < 0x130) return 0;
    reader r = { ls_u32(c, from), ls_u32(c, from + 8), ls_u32(c, from + 4), ls };
    if (r.count > 31 || r.held >> r.count || r.next & 3u || r.next > LAST) return 0;     /* a block is at most some 200 bytes */

    uint8_t list[256];
    uint32_t start = 128, end = 128;
    static const uint8_t first[6] = { 4 << 2 | SIXTEEN, 24 << 2 | SIXTEEN, 44 << 2 | SIXTEEN, 1 << 2 | ONE, 2 << 2 | ONE, 3 << 2 | ONE };
    memcpy(list + end, first, sizeof first);
    end += sizeof first;

    uint8_t block[128] = { 0 };
    fill(&r);
    for (uint32_t bits = take(&r, 4); bits; bits--) {               /* from the largest numbers to 1 */
        const uint32_t begin = start;
        for (uint32_t i = begin; i < end;) {
            const uint32_t e = list[i];
            if (!e) { i++; continue; }
            fill(&r);
            if (!take(&r, 1)) { i++; continue; }
            uint32_t n = e >> 2;
            switch (e & 3) {
            case ONE:
                put(block, n, number(&r, bits));
                list[i++] = 0;
                continue;
            case TWELVE:                                            /* the first of them is looked at now, the others after the rest */
                list[i] = (uint8_t)(n << 2 | FOUR);
                for (uint32_t k = 1; k < 4; k++) list[end++] = (uint8_t)((n + 4 * k) << 2 | FOUR);
                continue;
            case SIXTEEN:
                list[i] = (uint8_t)((n + 4) << 2 | TWELVE);
                break;
            default:
                list[i++] = 0;
            }
            for (uint32_t k = 0; k < 4; k++, n++) {
                fill(&r);
                if (take(&r, 1)) list[--start] = (uint8_t)(n << 2 | ONE);       /* smaller: from the next round on */
                else put(block, n, number(&r, bits));
            }
        }
    }
    if (r.count >= 32) {                                            /* a word that was not needed goes back */
        r.count -= 32;
        r.next -= 4;
        r.held &= (1ull << r.count) - 1;
    }
    memcpy(ls + to + 2, block + 2, 126);                            /* the first number is there already */
    ls_put32(c, from, (uint32_t)r.held);
    ls_put32(c, from + 4, r.next);
    ls_put32(c, from + 8, r.count);
    spu_native_dead_ls(sp - 0x130, sp);
    return 1;
}

/* ---- the transform back ---- */

typedef int32_t eight __attribute__((vector_size(32)));
typedef uint8_t bytes32 __attribute__((vector_size(32)));
typedef int16_t shorts8 __attribute__((vector_size(16)));
typedef uint8_t bytes16 __attribute__((vector_size(16)));
#define INLINE static inline __attribute__((always_inline))

/* x * k / 2048, k = 2048 * a cosine or a sum of two */
#define TIMES(x, k) (((x) * (k)) >> 11)

/* eight transforms of eight numbers at once: lane i of v[0 .. 7] is one of them */
INLINE void back(eight v[8])
{
    const eight a = v[0] + v[4], b = v[0] - v[4], c = v[2] + v[6], d = TIMES(v[2] - v[6], 2896) - c;
    const eight e = a + c, f = b + d, g = b - d, h = a - c;
    const eight i = v[3] + v[5], j = v[5] - v[3], k = v[1] + v[7], l = v[1] - v[7];
    const eight m = TIMES(j + l, 3784);
    const eight p = i + k;
    const eight q = TIMES(j, -5352) + m - p;
    const eight r = TIMES(k - i, 2896) - q;
    const eight s = TIMES(l, 2217) - m + r;
    v[0] = e + p; v[7] = e - p;
    v[1] = f + q; v[6] = f - q;
    v[2] = g + r; v[5] = g - r;
    v[4] = h + s; v[3] = h - s;
}

INLINE void turn_over(eight v[8])
{
    eight a[8], b[8];
    for (int i = 0; i < 4; i++) {
        a[2 * i]     = __builtin_shufflevector(v[2 * i], v[2 * i + 1], 0, 8, 1, 9, 4, 12, 5, 13);
        a[2 * i + 1] = __builtin_shufflevector(v[2 * i], v[2 * i + 1], 2, 10, 3, 11, 6, 14, 7, 15);
    }
    for (int i = 0; i < 8; i += 4) {
        b[i]     = __builtin_shufflevector(a[i], a[i + 2], 0, 1, 8, 9, 4, 5, 12, 13);
        b[i + 1] = __builtin_shufflevector(a[i], a[i + 2], 2, 3, 10, 11, 6, 7, 14, 15);
        b[i + 2] = __builtin_shufflevector(a[i + 1], a[i + 3], 0, 1, 8, 9, 4, 5, 12, 13);
        b[i + 3] = __builtin_shufflevector(a[i + 1], a[i + 3], 2, 3, 10, 11, 6, 7, 14, 15);
    }
    for (int i = 0; i < 4; i++) {
        v[i]     = __builtin_shufflevector(b[i], b[i + 4], 0, 1, 2, 3, 8, 9, 10, 11);
        v[i + 4] = __builtin_shufflevector(b[i], b[i + 4], 4, 5, 6, 7, 12, 13, 14, 15);
    }
}

static int transform_block(spu_context* c)
{
    uint8_t* const ls = c->ls;
    uint32_t to = c->gpr[3]._u32[0] & 0x3FFFFu, from = c->gpr[7]._u32[0] & 0x3FFFFu;
    const uint32_t to_stride = c->gpr[4]._u32[0], from_stride = c->gpr[8]._u32[0], scale = c->gpr[6]._u32[0];
    const uint32_t at = c->gpr[5]._u32[0] & 0x3FFFFu, sp = c->gpr[1]._u32[0] & 0x3FFFFu;
    if (scale > 15 || at & 1u || at > LAST || sp < 0x120 || to_stride > 0x1000 || from_stride > 0x1000) return 0;
    if (to + 7 * to_stride > LAST || from + 7 * from_stride > LAST) return 0;
    const uint8_t* const block = ls + at;
    const uint8_t* const scales = ls + SCALES + SCALE_SIZE * scale;

    uint64_t half[2], rest;
    memcpy(half, block, 16);
    rest = (half[0] & ~0xFFFFull) | half[1];                        /* everything but the first number */
    for (int i = 1; i < 8; i++) { memcpy(half, block + 16 * i, 16); rest |= half[0] | half[1]; }
    if (!rest) {
        const int32_t first = (int16_t)(block[0] << 8 | block[1]);
        const uint8_t add = (uint8_t)(((int32_t)((uint32_t)first * be32(scales)) >> 11) + 127 >> 8);
        const __m128i all = _mm_set1_epi8((char)add);
        for (int i = 0; i < 8; i++, to += to_stride, from += from_stride)
            _mm_storel_epi64((__m128i*)(ls + to), _mm_add_epi8(_mm_loadl_epi64((const __m128i*)(ls + from)), all));
        spu_native_dead_ls(sp - 0x120, sp);
        return 1;
    }

    eight v[8];
    for (int i = 0; i < 8; i++) {
        bytes16 n; bytes32 s;
        memcpy(&n, block + 16 * i, 16);
        memcpy(&s, scales + 32 * i, 32);
        n = __builtin_shufflevector(n, n, 1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14);
        s = __builtin_shufflevector(s, s, 3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12,
                                    19, 18, 17, 16, 23, 22, 21, 20, 27, 26, 25, 24, 31, 30, 29, 28);
        v[i] = TIMES(__builtin_convertvector((shorts8)n, eight), (eight)s);
    }
    back(v);
    turn_over(v);
    back(v);
    turn_over(v);
    for (int i = 0; i < 8; i++, to += to_stride, from += from_stride) {
        const bytes32 n = (bytes32)((v[i] + 127) >> 8);             /* only the lowest byte counts: the sum wraps as the original's */
        const bytes16 row = __builtin_shufflevector(n, n, 0, 4, 8, 12, 16, 20, 24, 28, 0, 4, 8, 12, 16, 20, 24, 28);
        _mm_storel_epi64((__m128i*)(ls + to), _mm_add_epi8(_mm_loadl_epi64((const __m128i*)(ls + from)), (__m128i)row));
    }
    spu_native_dead_ls(sp - 0x120, sp);
    return 1;
}

SPU_NATIVE(spu_0001_at_00674380, 0xEAD0, read_block)
SPU_NATIVE(spu_0001_at_00674380, 0xCF00, transform_block)
