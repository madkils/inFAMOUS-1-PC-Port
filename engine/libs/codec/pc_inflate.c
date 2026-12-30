/* pc_inflate.c -- see ps3emu/pc_inflate.h.
 *
 * The usual shape of a quick decoder: 64 bits at hand, a table looked up with the next 11 bits (literals and lengths) or 8 bits
 * (distances) and a second, small table for the few longer codes; copies go in steps of 16 or 8 bytes as long as there is room
 * behind them. The last part of a stream is decoded byte by byte by the same code with its checks on.
 *
 * An entry: bits 0-7 how many bits it takes, its extra bits included; 8-11 how many of them are the code; 16-30 the literal,
 * the base of the length or distance, or where the second table starts; the flags below.
 */
#include "../../include/ps3emu/pc_inflate.h"
#include <string.h>

enum { LIT_BITS = 11, DIST_BITS = 8, LIT_SIZE = 2342 + 2, DIST_SIZE = 402 + 2, MAX_LEN = 15 };
#define F_LITERAL 0x80000000u
#define F_OTHER   0x8000u           /* none of the plain cases: */
#define F_MORE    0x4000u           /* ... a second table, 8-11 how many bits index it */
#define F_END     0x2000u           /* ... the end of the block. Neither: no such code */

static inline uint64_t rd64(const uint8_t* p) { uint64_t v; memcpy(&v, p, 8); return v; }
static inline void cp8(uint8_t* d, const uint8_t* s) { uint64_t v; memcpy(&v, s, 8); memcpy(d, &v, 8); }
static inline void cp16(uint8_t* d, const uint8_t* s) { cp8(d, s); cp8(d + 8, s + 8); }

static inline uint32_t lit_entry(uint32_t s)
{
    static const uint16_t base[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
    static const uint8_t extra[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
    if (s < 256) return F_LITERAL | s << 16;
    if (s == 256) return F_OTHER | F_END;
    if (s > 285) return F_OTHER;
    return (uint32_t)base[s - 257] << 16 | extra[s - 257];
}
static inline uint32_t dist_entry(uint32_t s)
{
    if (s > 29) return F_OTHER;
    if (s < 4) return (s + 1) << 16;
    const uint32_t e = (s >> 1) - 1;
    return (((2u + (s & 1)) << e) + 1) << 16 | e;
}
static inline uint32_t plain_entry(uint32_t s) { return s << 16; }

/* the table for the code lengths len[0, n). 0 = they are no code */
static inline __attribute__((always_inline)) int make_table(uint32_t* t, int bits, int size, const uint8_t* len, int n, uint32_t (*entry)(uint32_t), int may_lack)
{
    uint16_t count[MAX_LEN + 1] = { 0 }, at[MAX_LEN + 2], sorted[288];
    for (int i = 0; i < n; i++) count[len[i]]++;
    count[0] = 0;
    int left = 1, used = 0, top = 0;
    at[1] = 0;
    for (int l = 1; l <= MAX_LEN; l++) {
        left = (left << 1) - count[l];
        if (left < 0) return 0;
        at[l + 1] = (uint16_t)(at[l] + count[l]);
        if (count[l]) { used += count[l]; top = l; }
    }
    if (left) {                                             /* codes are missing: allowed for one code alone (or none) */
        if (!may_lack || used > 1) return 0;
        for (int i = 0; i < 1 << bits; i++) t[i] = F_OTHER;
        if (!used) return 1;
    }
    for (int i = 0; i < n; i++) if (len[i]) sorted[at[len[i]]++] = (uint16_t)i;

    uint32_t code = 0;                                      /* bit-reversed, as it comes out of the stream */
    int k = 0, next = 1 << bits;
    for (int l = 1; l <= top && l <= bits; l++)
        for (int c = count[l]; c; c--, k++) {
            const uint32_t e = entry(sorted[k]);
            const uint32_t v = (e & F_OTHER) ? e | (uint32_t)l : (e & 0xFFFF0000u) | (uint32_t)l << 8 | ((e & 0xFF) + (uint32_t)l);
            for (uint32_t i = code; i < 1u << bits; i += 1u << l) t[i] = v;
            uint32_t b = 1u << (l - 1);
            while (code & b) b >>= 1;
            code = b ? (code & (b - 1)) + b : 0;
        }
    uint32_t sub = ~0u, start = 0, sbits = 0;
    for (int l = bits + 1; l <= top; l++)
        for (int c = count[l]; c; c--, k++) {
            if ((code & ((1u << bits) - 1)) != sub) {       /* the first of its second table: that one is as big as its longest code */
                sub = code & ((1u << bits) - 1);
                sbits = (uint32_t)(l - bits);
                for (int room = (1 << sbits) - c, m = l; room > 0 && m < top; ) { m++; sbits++; room = (room << 1) - count[m]; }
                start = (uint32_t)next;
                next += 1 << sbits;
                if (next > size) return 0;
                t[sub] = F_OTHER | F_MORE | start << 16 | sbits << 8 | (uint32_t)bits;
            }
            const uint32_t e = entry(sorted[k]), sl = (uint32_t)(l - bits);
            const uint32_t v = (e & F_OTHER) ? e | sl : (e & 0xFFFF0000u) | sl << 8 | ((e & 0xFF) + sl);
            for (uint32_t i = code >> bits; i < 1u << sbits; i += 1u << sl) t[start + i] = v;
            uint32_t b = 1u << (l - 1);
            while (code & b) b >>= 1;
            code = b ? (code & (b - 1)) + b : 0;
        }
    return 1;
}

typedef struct { uint32_t lit[LIT_SIZE], dist[DIST_SIZE]; } tables;

static __attribute__((noinline)) int make_both(tables* t, const uint8_t* len, int n_lit, int n_dist)
{
    return make_table(t->lit, LIT_BITS, LIT_SIZE, len, n_lit, lit_entry, 1)
        && make_table(t->dist, DIST_BITS, DIST_SIZE, len + n_lit, n_dist, dist_entry, 1);
}

int pc_inflate(const uint8_t* in, size_t n_in, uint8_t* const out0, size_t n_out)
{
    const uint8_t* const in_end = in + n_in;
    uint8_t *out = out0, *const out_end = out0 + n_out;
    uint64_t b = 0;                                         /* the next bits, the first at the bottom; those above n may be there too */
    uint32_t n = 0, past = 0;                               /* past: bytes "read" behind the end of the input */
    tables t;

/* at least 56 bits; byte by byte near the end, where zeros follow the data */
#define FILL_QUICK() do { b |= rd64(in) << n; in += (63 - n) >> 3; n |= 56; } while (0)
#define FILL() do {                                                                                  \
        if (__builtin_expect(in_end - in >= 8, 1)) FILL_QUICK();                                      \
        else {                                                                                       \
            b &= n ? ~0ull >> (64 - n) : 0;                                                           \
            while (n < 56) { if (in < in_end) b |= (uint64_t)*in++ << n; else past++; n += 8; }       \
        } } while (0)
#define DROP(k) do { b >>= (k); n -= (k); } while (0)

    for (int last = 0; !last; ) {
        FILL();
        last = (int)(b & 1);
        const uint32_t kind = (uint32_t)(b >> 1) & 3;
        DROP(3);
        if (kind == 0) {                                    /* stored */
            DROP(n & 7);
            if ((n >> 3) < past) return 0;
            in -= (n >> 3) - past;                          /* whole bytes go back */
            b = 0; n = 0; past = 0;
            if (in_end - in < 4) return 0;
            const uint32_t len = in[0] | (uint32_t)in[1] << 8, inv = in[2] | (uint32_t)in[3] << 8;
            in += 4;
            if ((len ^ inv) != 0xFFFF || (size_t)(in_end - in) < len || (size_t)(out_end - out) < len) return 0;
            memcpy(out, in, len);
            in += len; out += len;
            continue;
        }
        if (kind == 3) return 0;
        uint8_t len[288 + 32 + 137];
        if (kind == 1) {
            memset(len, 8, 144); memset(len + 144, 9, 112); memset(len + 256, 7, 24); memset(len + 280, 8, 8); memset(len + 288, 5, 32);
            if (!make_both(&t, len, 288, 32)) return 0;
        } else {
            static const uint8_t order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
            const int n_lit = 257 + (int)(b & 31), n_dist = 1 + (int)(b >> 5 & 31), n_pre = 4 + (int)(b >> 10 & 15);
            uint8_t pre[19] = { 0 };
            uint32_t pt[128];
            DROP(14);
            if (n_lit > 286) return 0;
            for (int i = 0; i < n_pre; i++) {
                if (n < 3) FILL();
                pre[order[i]] = (uint8_t)(b & 7);
                DROP(3);
            }
            if (!make_table(pt, 7, 128, pre, 19, plain_entry, 0)) return 0;
            for (int i = 0; i < n_lit + n_dist; ) {
                FILL();
                const uint32_t e = pt[b & 127], s = e >> 16;
                DROP(e & 0xFF);
                if (s < 16) { len[i++] = (uint8_t)s; continue; }
                uint32_t k; uint8_t v = 0;
                if (s == 16) { if (!i) return 0; v = len[i - 1]; k = 3 + (uint32_t)(b & 3); DROP(2); }
                else if (s == 17) { k = 3 + (uint32_t)(b & 7); DROP(3); }
                else { k = 11 + (uint32_t)(b & 127); DROP(7); }
                memset(len + i, v, k);                      /* (at most 138 past the last: len has the room) */
                i += (int)k;
                if (i > n_lit + n_dist) return 0;
            }
            if (!len[256] || !make_both(&t, len, n_lit, n_dist)) return 0;
        }

        for (;;) {
            /* room for everything one turn can read and write? Then nothing below has to ask */
            const int quick = in_end - in >= 16 && out_end - out >= 258 + 16 + 4;
            uint32_t e;
            if (__builtin_expect(quick, 1)) {
                FILL_QUICK();
                e = t.lit[b & ((1u << LIT_BITS) - 1)];
                if (e & F_LITERAL) {
                    *out++ = (uint8_t)(e >> 16); DROP(e & 0xFF);
                    e = t.lit[b & ((1u << LIT_BITS) - 1)];
                    if (e & F_LITERAL) {
                        *out++ = (uint8_t)(e >> 16); DROP(e & 0xFF);
                        e = t.lit[b & ((1u << LIT_BITS) - 1)];
                        if (e & F_LITERAL) {
                            *out++ = (uint8_t)(e >> 16); DROP(e & 0xFF);
                            continue;
                        }
                    }
                    FILL_QUICK();
                }
            } else {
                FILL();
                e = t.lit[b & ((1u << LIT_BITS) - 1)];
            }
            if (e & F_OTHER) {
                if (e & F_MORE) {
                    DROP(LIT_BITS);
                    e = t.lit[(e >> 16) + (b & ((1u << (e >> 8 & 15)) - 1))];
                }
                if (e & F_OTHER) {
                    if (!(e & F_END)) return 0;
                    DROP(e & 0xFF);
                    break;
                }
            }
            if (e & F_LITERAL) {
                if (out == out_end) return 0;
                *out++ = (uint8_t)(e >> 16); DROP(e & 0xFF);
                continue;
            }
            uint32_t len_ = (e >> 16) + (uint32_t)((b & ((1u << (e & 0xFF)) - 1)) >> (e >> 8 & 15));
            DROP(e & 0xFF);
            e = t.dist[b & ((1u << DIST_BITS) - 1)];
            if (e & F_OTHER) {
                if (!(e & F_MORE)) return 0;
                DROP(DIST_BITS);
                e = t.dist[(e >> 16) + (b & ((1u << (e >> 8 & 15)) - 1))];
                if (e & F_OTHER) return 0;
            }
            const uint32_t dist = (e >> 16) + (uint32_t)((b & ((1u << (e & 0xFF)) - 1)) >> (e >> 8 & 15));
            DROP(e & 0xFF);
            if (dist > (size_t)(out - out0)) return 0;
            const uint8_t* s = out - dist;
            if (__builtin_expect(quick, 1)) {
                uint8_t *d = out, *const end = out + len_;
                out = end;
                if (dist >= 16) {
                    do { cp16(d, s); d += 16; s += 16; } while (d < end);
                } else if (dist >= 8) {
                    do { cp8(d, s); d += 8; s += 8; } while (d < end);
                } else if (dist == 1) {
                    const uint64_t v = 0x0101010101010101ull * *s;
                    do { memcpy(d, &v, 8); memcpy(d + 8, &v, 8); d += 16; } while (d < end);
                } else {                                    /* a short pattern: 8 bytes of it, over and over in whole patterns */
                    uint8_t p[8];
                    for (uint32_t i = 0; i < 8; i++) p[i] = s[i % dist];
                    const uint32_t step = 8 - 8 % dist;
                    do { memcpy(d, p, 8); d += step; } while (d < end);
                }
            } else {
                if ((size_t)(out_end - out) < len_) return 0;
                do *out++ = *s++; while (--len_);
            }
        }
        if (past > n >> 3) return 0;                        /* it ended behind its data */
    }
    return out == out_end;
#undef FILL
#undef FILL_QUICK
#undef DROP
}

static uint32_t adler32(const uint8_t* p, size_t n)
{
    uint32_t a = 1, b = 0;
    while (n) {
        size_t k = n < 5552 ? n : 5552;
        n -= k;
        while (k--) { a += *p++; b += a; }
        a %= 65521; b %= 65521;
    }
    return b << 16 | a;
}

int pc_inflate_zlib(const uint8_t* in, size_t n_in, uint8_t* out, size_t n_out, int check)
{
    if (n_in < 6 || (in[0] & 15) != 8 || in[0] >> 4 > 7 || (in[1] & 32) || (in[0] * 256u + in[1]) % 31) return 0;
    if (!pc_inflate(in + 2, n_in - 6, out, n_out)) return 0;
    if (!check) return 1;
    in += n_in - 4;
    return adler32(out, n_out) == ((uint32_t)in[0] << 24 | (uint32_t)in[1] << 16 | (uint32_t)in[2] << 8 | in[3]);
}
