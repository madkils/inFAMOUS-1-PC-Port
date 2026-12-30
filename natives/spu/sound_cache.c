/* The sound's jobs read main memory through a small cache in local store. This is its lookup, the same code in all four
 * modules of the sound (203, 204, 206, 208): every sample block, filter state and voice goes through it.
 *
 *   cache + 16   how many places are in use (128 at most)
 *         + 32   log2 of a place's size
 *         + 60   the end of the memory it uses, places go down from there
 *         + 64   one word a place: the address it holds
 *
 * (cache, address, &place) -> where the data lies, 0 = not there; place = its number or -1. The original compares one
 * address at a time.
 */
#include "native.h"

static int cache_find(spu_context* c)
{
    const uint32_t cache = c->gpr[3]._u32[0], what = c->gpr[4]._u32[0], place = c->gpr[5]._u32[0];
    if (cache & 3u || cache > 0x3F000u || place & 3u || place > 0x3FFFCu) return 0;
    const uint32_t used = ls_u32(c, cache + 16);
    if (used > 128) return 0;
    if (place - (cache + 16) < 48u + 4 * 128) return 0;      /* the number is written first: not into what is read next */
    const uint8_t* const tags = c->ls + cache + 64;
    uint32_t at = used;
#ifdef __AVX2__
    const __m256i key = _mm256_set1_epi32((int)__builtin_bswap32(what));
    for (uint32_t i = 0; i < used; i += 8) {
        const uint32_t hit = (uint32_t)_mm256_movemask_ps(_mm256_castsi256_ps(_mm256_cmpeq_epi32(_mm256_loadu_si256((const __m256i*)(tags + 4 * i)), key)));
        if (hit) { at = i + (uint32_t)__builtin_ctz(hit); break; }
    }
#else
    const __m128i key = _mm_set1_epi32((int)__builtin_bswap32(what));
    for (uint32_t i = 0; i < used; i += 4) {
        const uint32_t hit = (uint32_t)_mm_movemask_ps(_mm_castsi128_ps(_mm_cmpeq_epi32(_mm_loadu_si128((const __m128i*)(tags + 4 * i)), key)));
        if (hit) { at = i + (uint32_t)__builtin_ctz(hit); break; }
    }
#endif
    if (at >= used) {                                        /* a match behind the last place in use is none */
        ls_put32(c, place, 0xFFFFFFFFu);
        c->gpr[3] = spu_make_preferred_u32(0);
        return 1;
    }
    const uint32_t shift = ls_u32(c, cache + 32) & 63, below = shift < 32 ? (at + 1) << shift : 0;
    ls_put32(c, place, at);
    c->gpr[3] = spu_make_preferred_u32(ls_u32(c, cache + 60) - below);
    return 1;
}

SPU_NATIVE(jobmod_42f77b31ebf2_e80, 0xECA0, cache_find)
SPU_NATIVE(jobmod_44377568bd76_e80, 0x10350, cache_find)
SPU_NATIVE(jobmod_542edebc6499_e80, 0x15F20, cache_find)
SPU_NATIVE(jobmod_68fb7b34a4d0_e80, 0x6AA0, cache_find)
