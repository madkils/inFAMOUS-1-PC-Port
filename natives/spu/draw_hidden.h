/* draw_hidden.h -- an object with some of its parts switched off: which triangles are left, and the draw that shows only them.
 *
 * Every triangle of such an object has a part number (0..63), and the object 64 bits: part n is visible if bit n is set. The PS3
 * wrote a shorter index list for each draw of each frame, into memory that starts over with every frame. But the triangles of a
 * part lie together: an object of 500 triangles has one to five runs of visible ones. So here the draw's own batches name the
 * runs of the object's one index list, which never changes: no list is read, written or taken memory for, and the renderer,
 * which keeps an index list it has seen by its address, finds the same one in every frame.
 *
 * A draw of the PS3 is a row of batches of up to 256 indices: {(count - 1) << 24 | first}.
 */
#ifndef NATIVES_SPU_DRAW_HIDDEN_H
#define NATIVES_SPU_DRAW_HIDDEN_H

#include <stdint.h>
#include <string.h>
#include <immintrin.h>

enum {
    HIDDEN_INDICES_MAX   = 8192,                                /* of one draw; the game leaves larger ones alone */
    HIDDEN_TRIANGLES_MAX = HIDDEN_INDICES_MAX / 3,
    HIDDEN_KEEP_WORDS    = (HIDDEN_TRIANGLES_MAX + 63) / 64 + 2,    /* two words to end the search */
    HIDDEN_BATCHES_MAX   = 160,                                 /* the renderer takes 256 runs in a draw */
};

/* One bit per triangle: is its part visible? Parts from 64 on never are. Returns 1 if all of them are visible. Reads the part
 * numbers in blocks of 16, so up to 15 bytes behind them. */
static inline int hidden_visible(uint64_t* keep, const uint8_t* parts, uint32_t triangles, uint64_t visible)
{
    /* byte n >> 3 of the 64 bits, zero from 64 on: the shuffle gives zero for an index with its top bit set */
    const __m128i bytes = _mm_cvtsi64_si128((long long)visible);
    const __m128i bit = _mm_setr_epi8(1, 2, 4, 8, 16, 32, 64, (char)128, 1, 2, 4, 8, 16, 32, 64, (char)128);
    const __m128i low3 = _mm_set1_epi8(7), byte_index = _mm_set1_epi8(0x1F), top = _mm_set1_epi8((char)0x80);
    uint64_t hidden = 0;
    for (uint32_t at = 0; at < triangles; at += 64) {
        const uint32_t n = triangles - at < 64 ? triangles - at : 64;
        uint64_t k = 0;
        for (uint32_t i = 0; i < n; i += 16) {
            const __m128i p = _mm_loadu_si128((const __m128i*)(parts + at + i));
            const __m128i index = _mm_or_si128(_mm_and_si128(_mm_srli_epi16(p, 3), byte_index), _mm_and_si128(p, top));
            const __m128i test = _mm_and_si128(_mm_shuffle_epi8(bytes, index), _mm_shuffle_epi8(bit, _mm_and_si128(p, low3)));
            const uint32_t off = (uint32_t)_mm_movemask_epi8(_mm_cmpeq_epi8(test, _mm_setzero_si128()));
            k |= (uint64_t)(~off & 0xFFFFu) << i;
        }
        const uint64_t all = ~0ull >> (64 - n);
        keep[at >> 6] = k & all;
        hidden |= ~k & all;
    }
    /* a word of ones and a word of zeros end every search for either */
    keep[(triangles + 63) >> 6] = ~0ull;
    keep[((triangles + 63) >> 6) + 1] = 0;
    return !hidden;
}

/* The first bit from `at` on that is set (want = 0) or clear (want = ~0). */
static inline uint32_t hidden_next(const uint64_t* bits, uint32_t at, uint64_t want)
{
    uint32_t w = at >> 6;
    uint64_t v = (bits[w] ^ want) >> (at & 63) << (at & 63);
    while (!v) v = bits[++w] ^ want;
    return w * 64 + (uint32_t)__builtin_ctzll(v);
}

/* The next run of visible triangles from *end on: its first one, and *end behind its last; 0 = there is none. */
static inline int hidden_run(const uint64_t* keep, uint32_t triangles, uint32_t* first, uint32_t* end)
{
    if (*end >= triangles) return 0;
    *first = hidden_next(keep, *end, 0);
    if (*first >= triangles) return 0;
    *end = hidden_next(keep, *first, ~0ull);
    if (*end > triangles) *end = triangles;
    return 1;
}

/* The runs as batches of the object's own index list. How many; -1 = more than max. */
static inline int hidden_batches(const uint64_t* keep, uint32_t triangles, uint32_t* out, int max)
{
    int n = 0;
    for (uint32_t first, end = 0; hidden_run(keep, triangles, &first, &end);)
        for (uint32_t at = first * 3, to = end * 3; at < to; at += 256) {
            if (n == max) return -1;
            out[n++] = ((to - at < 256 ? to - at : 256) - 1) << 24 | at;
        }
    return n;
}

static inline uint32_t hidden_count(const uint64_t* keep, uint32_t triangles)
{
    uint32_t n = 0;
    for (uint32_t w = 0; w < (triangles + 63) >> 6; w++) n += (uint32_t)__builtin_popcountll(keep[w]);
    return n;
}

/* The shorter list: the indices (3 x 16 bit) of the visible triangles one behind the other; how many indices. Writes up to 15
 * bytes more, and reads as many behind the list. */
static inline uint32_t hidden_copy(uint8_t* to, const uint8_t* from, const uint64_t* keep, uint32_t triangles)
{
    uint8_t* out = to;
    for (uint32_t first, end = 0; hidden_run(keep, triangles, &first, &end);) {
        const uint8_t* const s = from + first * 6;
        const uint32_t size = (end - first) * 6;
        for (uint32_t i = 0; i < size; i += 16) _mm_storeu_si128((__m128i*)(out + i), _mm_loadu_si128((const __m128i*)(s + i)));
        out += size;
    }
    return (uint32_t)(out - to) / 2;
}

#endif
