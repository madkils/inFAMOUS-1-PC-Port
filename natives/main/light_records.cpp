/* The step of a light: it moves as any node does, what hangs on it follows, and the renderer's record of it is written anew. */
#include "game_functions.h"
#include "scene_nodes.h"

namespace game {
namespace {

/* a float as a half: the low bits are cut off; what is too small becomes the least ordinary number, what is too large the greatest
 * exponent (four at once: the halves are in the low 16 bits) */
PC_INLINE __m128i halves(__m128i v)
{
    const __m128i exponent = _mm_and_si128(_mm_srli_epi32(v, 13), _mm_set1_epi32(0x3FC00));
    const __m128i limited = _mm_min_epi32(_mm_max_epi32(_mm_sub_epi32(exponent, _mm_set1_epi32(112 << 10)), _mm_set1_epi32(0x400)), _mm_set1_epi32(0x7C00));
    const __m128i sign = _mm_and_si128(_mm_srli_epi32(v, 16), _mm_set1_epi32(0x8000)), rest = _mm_and_si128(_mm_srli_epi32(v, 13), _mm_set1_epi32(0x3FF));
    return _mm_or_si128(_mm_or_si128(sign, rest), _mm_and_si128(limited, _mm_cmpgt_epi32(exponent, _mm_setzero_si128())));
}
PC_INLINE void storeThree(Addr to, __m128i h)
{
    store16(to, (uint16_t)_mm_extract_epi16(h, 0));
    store16(to + 2, (uint16_t)_mm_extract_epi16(h, 2));
    store16(to + 4, (uint16_t)_mm_extract_epi16(h, 4));
}

/* 000C1620 the numbers of a light that change (light, its record): where it is and how far it reaches (halves), its colour's
 * two numbers, and what its kind (form +0xC4) needs: 2 a cone: the width of its edge and where that ends; 3 a direction.
 * It only copies and works out: a number that is none goes through as in the game. */
PC_INLINE bool writeRecord(Addr self, Addr out)
{
    const Addr form = load32(self + 0x14);
    const Vec forward = loadVec(self + 0xD0);
    const float reach = lengthOf(dot3f(forward, forward));
    if (UNLIKELY(reach != reach)) return false;
    const uint32_t kind = load32(form + 0xC4);
    if (kind == 2) {
        const Vec edge = loadVec(form + 0xB0);
        const float wide = reciprocal(first(lane<1>(edge)) - first(edge)), scaled = loadFloat(form + 0xC0) * reach + 0.0f;
        if (UNLIKELY(wide != wide || scaled != scaled)) return false;
        storeFloat(out + 0x14, wide);
        store32(out + 0x18, load32(form + 0xB4));
        storeFloat(out + 0x1C, scaled);
    }
    storeThree(out + 2, halves(_mm_castps_si128(loadVec(self + 0x1D0))));
    store16(out + 8, (uint16_t)_mm_cvtsi128_si32(halves(_mm_castps_si128(_mm_set_ss(reach)))));
    if (kind == 1 || kind == 2) {
        store32(out + 0xC, load32(form + 0x90));
        store32(out + 0x10, load32(form + 0x94));
    } else if (kind == 3) {
        store32(out + 0x14, load32(form + 0x150));
        storeThree(out + 0xC, halves(_mm_castps_si128(loadVec(form + 0x140))));
    }
    return true;
}

/* the PC version directly; through its hook where the check has to see it, and where it declines */
template <bool (*Pc)(ppu_context*)> PC_INLINE void run(ppu_context* c, void (*translated)(ppu_context*), Addr self, uint32_t returnAddress)
{
    c->gpr[3] = self;
    if (UNLIKELY(g_checking) || UNLIKELY(!Pc(c))) callFunction(c, translated, returnAddress);
}
/* 00166660 what stands at the light follows it (+0x1E0; its record is a part of that) */
PC_INLINE void follow(ppu_context* c, Addr self)
{
    const Addr hung = load32(self + 0x1E0);
    run<attachment_follow>(c, func_00114250, hung, 0x00166688);
    const Method way = method(self, 0x60);
    if (LIKELY(way.code == 0x000C1620) && LIKELY(!g_checking) && LIKELY(writeRecord(self, hung + 112))) return;
    c->gpr[3] = self;
    c->gpr[4] = hung + 112;
    call(c, way, 0x001666B0);
}

}   /* namespace */

/* 000C1620 (light, record) */
bool light_write_record(ppu_context* c) { return writeRecord(argInt(c, 3), argInt(c, 4)); }
/* 00166660 (light) */
bool light_follow(ppu_context* c) { follow(c, argInt(c, 3)); return true; }
/* 00166708 a light's whole step (light) -> 1 */
bool light_step(ppu_context* c)
{
    const Addr self = argInt(c, 3);
    run<node_step>(c, func_00354F20, self, 0x00166720);
    follow(c, self);
    returnInt(c, 1);
    return true;
}

}   /* namespace game */
