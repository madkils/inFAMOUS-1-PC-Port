/* The two functions of the music job that move bytes through rings (../jobmod_cbe85abb417c.c, 0x57F0 and 0x5960) against the plain way:
 * one byte, one bit at a time, as the original does it. Rings of all sizes, any position, full, empty, and running over their ends.
 *   clang -std=gnu17 -O2 -march=x86-64-v3 -DPS3_GAME_MODULE=1 -DSPU_FLOAT_RZ_ONLY=1 -DSPU_LS_FASTPATH=1 -D_CRT_SECURE_NO_WARNINGS -w -Iengine/include
 *         -Iengine/runtime/spu -Iengine/libs/spurs -Inatives/spu -I<the port's folder with native_images.h> natives/spu/tests/test_music_rings.c */
#include <stdio.h>
#include <stdlib.h>
#include "../jobmod_cbe85abb417c.c"

volatile int g_spu_jobrec_mode;
void spu_native_dead_ls(uint32_t lo, uint32_t hi) { (void)lo; (void)hi; }
int spu_native_register(int image, uint32_t at, int (*fn)(spu_context*)) { (void)image; (void)at; (void)fn; return 0; }
void spu_indirect_branch(spu_context* c) { (void)c; }

enum { TO = 0x20000, FROM = 0x20100, TO_DATA = 0x21000, FROM_DATA = 0x29000, LINE = 0x31000, SP = 0x3F000 };
static uint8_t s_mine[0x40000 + 64], s_plain[0x40000 + 64];
static uint32_t s_seed = 1;
static uint32_t rnd(uint32_t n) { s_seed = s_seed * 1664525u + 1013904223u; return (s_seed >> 8) % n; }
static void ring_make(spu_context* c, uint32_t r, uint32_t data)
{
    const uint32_t bytes = 8u << rnd(12);
    ls_put32(c, r + B_BYTES, bytes); ls_put32(c, r + B_SIZE, 8 * bytes); ls_put32(c, r + B_DATA, data);
    ls_put32(c, r + B_LEFT, rnd(4) ? rnd(8 * bytes + 1) : rnd(2) * 8 * bytes);
    ls_put32(c, r + B_FILLED, rnd(3) ? rnd(bytes) : bytes - 1 - rnd(3)); ls_put32(c, r + B_USED, rnd(1u << 30)); ls_put32(c, r + B_AT, rnd(8 * bytes));
}
static void put_byte(spu_context* c, uint32_t r, uint8_t v)
{
    const uint32_t at = ls_u32(c, r + B_FILLED);
    c->ls[ls_u32(c, r + B_DATA) + at] = v;
    ls_put32(c, r + B_FILLED, at + 1 == ls_u32(c, r + B_BYTES) ? 0 : at + 1);
    ls_put32(c, r + B_LEFT, ls_u32(c, r + B_LEFT) + 8);
}
static uint32_t take_bit(spu_context* c, uint32_t r)
{
    const uint32_t at = ls_u32(c, r + B_AT), v = c->ls[ls_u32(c, r + B_DATA) + at / 8] >> (7 - at % 8) & 1;
    ls_put32(c, r + B_AT, at + 1 == ls_u32(c, r + B_SIZE) ? 0 : at + 1);
    ls_put32(c, r + B_LEFT, ls_u32(c, r + B_LEFT) - 1);
    ls_put32(c, r + B_USED, ls_u32(c, r + B_USED) + 1);
    return v;
}
int main(void)
{
    static spu_context a, b;
    uint32_t wrong = 0, bytes = 0, declined = 0;
    a.ls = s_mine; b.ls = s_plain;
    for (uint32_t i = 0; i < 0x40000; i++) s_mine[i] = (uint8_t)rnd(256);
    for (uint32_t k = 0; k < 20000; k++) {
        const int from_ring = k & 1;
        ring_make(&a, TO, TO_DATA); ring_make(&a, FROM, FROM_DATA);
        const int32_t want = rnd(8) ? (int32_t)rnd(600) : (int32_t)rnd(0x9000) - 5;
        a.gpr[1]._u32[0] = SP; a.gpr[3]._u32[0] = TO; a.gpr[4]._u32[0] = from_ring ? FROM : LINE + rnd(16); a.gpr[5]._u32[0] = (uint32_t)want;
        memcpy(s_plain, s_mine, 0x40000);
        uint32_t n = 0;
        while ((int32_t)n < want && ls_u32(&b, TO + B_LEFT) + 8 <= ls_u32(&b, TO + B_SIZE) && (!from_ring || ls_u32(&b, FROM + B_LEFT) >= 8)) {
            uint32_t v = 0;
            if (from_ring) for (int bit = 0; bit < 8; bit++) v = v << 1 | take_bit(&b, FROM);
            else v = b.ls[a.gpr[4]._u32[0] + n];
            put_byte(&b, TO, (uint8_t)v);
            n++;
        }
        if (!(from_ring ? ring_to_ring : bytes_to_ring)(&a)) { declined++; continue; }
        ls_put_quad(&b, SP + 16, spu__xl(a.gpr[0]));
        bytes += n;
        if (a.gpr[3]._u32[0] != n || memcmp(s_mine, s_plain, 0x40000)) { if (!wrong++) printf("case %u: %u bytes, %u wanted\n", k, a.gpr[3]._u32[0], n); }
    }
    printf("music rings: 20000 cases, %u bytes, %u wrong, %u handed back\n", bytes, wrong, declined);
    return wrong || declined;
}
