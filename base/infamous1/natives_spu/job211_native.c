/* inFamous 1: job 211 (jobmod_8be4e1baa334_e27d0), the index list compaction of 0x4030, natively.
 *
 * Written from the game's own SPU code (0x40D0..0x4190), 2026-12-27. For every triangle i: g = the group byte
 * LS[base + 0x20000 + i]; the three u16 indices at LS[base + 0x18000 + 6 i] are stored at the write position, which moves
 * on by 3 when bit g of the 64-bit visibility mask is set (g > 63: never). The store is made for a hidden triangle too.
 *
 * Called by the region code at the head of the loop (spu_regions.py loop=40D0/...). Does every triangle but the last: the
 * translated code does that one, so the registers it leaves are the game's. PS3_NATIVE_J211=0 = off. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "spu_context.h"
#include "spu_helpers.h"

static int s_on211 = -1;
static __attribute__((noinline, cold)) int j211_init(void)
{
    const char* e = getenv("PS3_NATIVE_J211"); int m = !(e && *e == '0');
    e = getenv("PS3_SPU_NATIVE"); if (e && e[0] == '0') m = 0;
    __atomic_store_n(&s_on211, m, __ATOMIC_RELEASE);
    return m;
}
/* r13 = the read position, r14 = base, r15 = i, r20 = indices written, r22 = the number of triangles, r23 = the mask */
u128 j211_tris(spu_context* ctx)
{
    int on = __atomic_load_n(&s_on211, __ATOMIC_RELAXED);
    if (__builtin_expect(on < 0, 0)) on = j211_init();
    const uint32_t base = ctx->gpr[14]._u32[0], i0 = ctx->gpr[15]._u32[0], n = ctx->gpr[22]._u32[0], w0 = ctx->gpr[20]._u32[0];
    if (!on || i0 + 1u >= n) return ctx->gpr[13];
    if ((base & 15u) || base > 0x1F000u || n > 0x1555u || n > 0x20000u - base || w0 > 3u * i0
        || ctx->gpr[13]._u32[0] != base + 0x18000u + 6u * i0) return ctx->gpr[13];
    const uint64_t mask = (uint64_t)ctx->gpr[23]._u32[0] << 32 | ctx->gpr[23]._u32[1];
    uint8_t* const ix = ctx->ls + base + 0x18000u; const uint8_t* const g = ctx->ls + base + 0x20000u;
    uint8_t* o = ix + 2u * w0; const uint32_t end = n - 1u;
    const uint8_t* s = ix + 6u * i0;
    for (uint32_t i = i0; i < end; i++, s += 6) {
        uint32_t a; uint16_t b;
        memcpy(&a, s, 4); memcpy(&b, s + 4, 2);
        memcpy(o, &a, 4); memcpy(o + 4, &b, 2);
        const uint32_t v = g[i];
        o += 6u * (uint32_t)((mask >> (v & 63u)) & (v < 64u));
    }
    const uint32_t w = (uint32_t)(o - ix) / 2u - w0, d = end - i0;
    for (int k = 0; k < 4; k++) { ctx->gpr[13]._u32[k] += 6u * d; ctx->gpr[15]._u32[k] += d; ctx->gpr[20]._u32[k] += w; }
    return ctx->gpr[13];
}
