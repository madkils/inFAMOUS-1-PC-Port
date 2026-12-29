/* spu_region.h -- used by the generated rg_<module>/spu_recomp.c files only (tools/spu_regions.py).
 * From ps3recomp (Drakfix fork, MIT licence), adapted to this engine. Include after spu_helpers.h. */
#ifndef SPU_REGION_H
#define SPU_REGION_H
#include <stdlib.h>
#include "spu_context.h"
/* 1 = run regions, 0 = the ordinary lift (PS3_SPU_REGIONS=0) */
__declspec(selectany) int g_spu_rg = 1;
static __attribute__((constructor, used)) void spu_rg_init(void) { const char* e = getenv("PS3_SPU_REGIONS"); if (e && e[0] == '0') g_spu_rg = 0; }
/* A pending SPU interrupt (same test as SPU_DIRECT). */
#define SPU_RG_EV_ON(ctx) (__builtin_expect(!(ctx)->irq_saved && (spu_ev_get(ctx) & (ctx)->event_mask) != 0, 0))
#define SPU_RG_EV(ctx)    (__builtin_expect((ctx)->int_enable != 0 && !(ctx)->irq_saved && (spu_ev_get(ctx) & (ctx)->event_mask) != 0, 0))
/* the register file around a native loop called inside a region (spu_regions.py loop=) */
#define SPU_RG_PUT(ctx, n, v) ((ctx)->gpr[n] = (v))
#define SPU_RG_GET(ctx, n)    ((ctx)->gpr[n])
#define SPU_XFER(ctx, FN) SPU_DIRECT(ctx, (ctx)->pc, FN)
static inline uint32_t spu__lane0_u32(u128 a) { return (uint32_t)_mm_cvtsi128_si32(spu__xl(a)); }
static inline uint16_t spu__lane0_u16(u128 a) { return (uint16_t)_mm_cvtsi128_si32(spu__xl(a)); }
/* shufb whose control c comes from cwd/cdd/chd/cbd: control bytes below 0x10 take the inserted element. */
static inline __attribute__((always_inline)) u128 spu_rg_ins(u128 b, u128 c, __m128i a)
{
    return spu__xs(_mm_blendv_epi8(spu__xl(b), a, _mm_cmpgt_epi8(_mm_set1_epi8(0x10), spu__xl(c))));
}
#define spu_shufb_i4(a, b, c) spu_rg_ins(b, c, _mm_shuffle_epi32(spu__xl(a), 0))
#define spu_shufb_i8(a, b, c) spu_rg_ins(b, c, _mm_shuffle_epi32(spu__xl(a), 0x44))
#define spu_shufb_i2(a, b, c) spu_rg_ins(b, c, _mm_broadcastw_epi16(spu__xl(a)))
#define spu_shufb_i1(a, b, c) spu_rg_ins(b, c, _mm_broadcastb_epi8(spu__xl(a)))
#endif
