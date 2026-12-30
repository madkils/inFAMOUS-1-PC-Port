/* The file unpacker (SPURS task spu_0000 at 0x005F6500): the inner loop of its inflate as PC code.
 *
 * 0x8200 (stream, start) decodes literals and copies as long as at least six bytes of input and 258 bytes of room are
 * left; everything else of the format (headers, code tables, the last bytes) stays with the translation. The original
 * reads its code tables, its input and its window from local store, and so does this.
 *
 *   stream  +0 next in   +4 bytes left   +12 next out   +16 room left   +24 message   +28 state
 *   state   +0 mode   +40 window size   +44 bytes in the window   +48 where the window is written   +52 window
 *           +56 bits held   +60 how many   +76 table of lengths   +80 table of distances   +84, +88 their first index bits
 *   entry of a table: what (a byte), bits it uses (a byte), value (a halfword)
 *           what: 0 = a byte; 16 + n = a length or distance with n extra bits; 64 = none or end; else n bits of a second table
 *
 * The original keeps its place in the input as a bit position; here up to 63 bits wait in a register. A place in the
 * input is the same in both: next byte - held bits / 8.
 */
#include "native.h"

enum { MODE_TYPE = 11, MODE_BAD = 27 };                      /* what the state says after the end of a block, after bad data */
enum { BAD_DISTANCE = 0xBAB0, BAD_LENGTH = 0xBAD0, FAR_DISTANCE = 0xBAF0 };      /* the original's messages, as linked */

static inline uint64_t le64(const uint8_t* p) { uint64_t v; memcpy(&v, p, 8); return v; }
static inline uint32_t be32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }

/* n bytes from d bytes back; `wide`: up to 32 bytes behind the end may be written, too */
static inline void copy_back(uint8_t* out, uint32_t d, uint32_t n, int wide)
{
    const uint8_t* from = out - d;
    if (wide && d >= 16) {
        const uint8_t* const end = out + n;
        do {
            _mm_storeu_si128((__m128i*)out, _mm_loadu_si128((const __m128i*)from));
            out += 16; from += 16;
        } while (out < end);
        return;
    }
    if (wide && d == 1) {
        const __m128i v = _mm_set1_epi8((char)from[0]);
        const uint8_t* const end = out + n;
        do { _mm_storeu_si128((__m128i*)out, v); out += 16; } while (out < end);
        return;
    }
    if (wide && d >= 8) {
        const uint8_t* const end = out + n;
        do { const uint64_t v = le64(from); memcpy(out, &v, 8); out += 8; from += 8; } while (out < end);
        return;
    }
    while (n--) *out++ = *from++;
}

static int inflate_fast(spu_context* c)
{
    uint8_t* const ls = c->ls;
    const uint32_t strm = c->gpr[3]._u32[0] & 0x3FFFFu, start = c->gpr[4]._u32[0];
    if (strm & 3u || strm > 0x3FF00u) return 0;
    const uint32_t state = ls_u32(c, strm + 28), in0 = ls_u32(c, strm), left = ls_u32(c, strm + 4), out0 = ls_u32(c, strm + 12), room = ls_u32(c, strm + 16);
    if (state & 3u || state > 0x3FF00u) return 0;
    const uint32_t held = ls_u32(c, state + 60);
    const uint32_t wsize = ls_u32(c, state + 40), whave = ls_u32(c, state + 44), wput = ls_u32(c, state + 48), window = ls_u32(c, state + 52);
    const uint32_t lens = ls_u32(c, state + 76), dists = ls_u32(c, state + 80), len_bits = ls_u32(c, state + 84), dist_bits = ls_u32(c, state + 88);
    /* everything inside local store, with some space behind it, and enough of both for at least one round */
    if (left < 6 || left > 0x40000u || in0 > 0x3FFC0u || in0 + left > 0x3FFC0u || in0 < 4) return 0;
    if (room < 258 || room > 0x40000u || out0 > 0x3FFC0u || out0 + room > 0x3FFC0u) return 0;
    if (held > 32 || start < room || start - room > out0) return 0;
    if (lens & 3u || dists & 3u || lens > 0x3E000u || dists > 0x3E000u || len_bits > 10 || dist_bits > 10) return 0;
    if (whave > wsize || wput > wsize || window > 0x3FFFFu || window + wsize > 0x3FFC0u) return 0;

    const uint8_t* const lt = ls + lens, * const dt = ls + dists;
    const uint64_t len_mask = (1u << len_bits) - 1, dist_mask = (1u << dist_bits) - 1;
    const uint8_t* const last = ls + in0 + (left - 5);
    const uint8_t* const beg = ls + out0 - (start - room), * const end = ls + out0 + (room - 257), * const all = ls + out0 + room;
    const uint8_t* in = ls + in0;
    uint8_t* out = ls + out0;
    uint64_t hold = held < 32 ? ls_u32(c, state + 56) & ((1u << held) - 1) : ls_u32(c, state + 56);
    uint32_t bits = held, message = 0, mode = 0;
    const int apart = in0 >= out0 + room || in0 + left <= out0;      /* input behind the output in one buffer: write no byte too many */

#define REFILL() do { hold |= le64(in) << bits; in += (63 - bits) >> 3; bits |= 56; } while (0)
#define DROP(n)  do { const uint32_t n_ = (n); hold >>= n_; bits -= n_; } while (0)
#define KIND(e)  ((e) >> 24)
#define USES(e)  ((e) >> 16 & 63)
#define VALUE(e) ((e) & 0xFFFF)
#define NEXT(n)  ((uint32_t)hold & ((1u << (n)) - 1))
    /* the two conditions of the loop, asked before every code, as the original does */
    while (in - (bits >> 3) < last && out < end) {
        uint32_t e;
        if (last - in > 16 && end - out > 4) {                /* far from both ends they hold for the next few codes */
            REFILL();
            e = be32(lt + 4 * (hold & len_mask));
            if (!KIND(e)) {
                DROP(USES(e)); *out++ = (uint8_t)e;
                e = be32(lt + 4 * (hold & len_mask));
                if (!KIND(e)) {
                    DROP(USES(e)); *out++ = (uint8_t)e;
                    e = be32(lt + 4 * (hold & len_mask));
                    if (!KIND(e)) { DROP(USES(e)); *out++ = (uint8_t)e; continue; }
                }
                REFILL();                                     /* the same code, with everything behind it */
            }
        } else {
            if (bits < 48) REFILL();                          /* length 15 + 5, distance 15 + 13 */
            e = be32(lt + 4 * (hold & len_mask));
        }
        while (KIND(e) && !(KIND(e) & 16)) {
            DROP(USES(e));
            if (KIND(e) & 64) {
                if (KIND(e) & 32) mode = MODE_TYPE;           /* the end of the block */
                else { mode = MODE_BAD; message = BAD_LENGTH; }
                goto done;
            }
            e = be32(lt + 4 * (VALUE(e) + NEXT(KIND(e) & 15)));      /* a second table, by so many bits more */
        }
        DROP(USES(e));
        if (!KIND(e)) { *out++ = (uint8_t)e; continue; }
        uint32_t len = VALUE(e) + NEXT(KIND(e) & 15);
        DROP(KIND(e) & 15);

        e = be32(dt + 4 * (hold & dist_mask));
        while (!(KIND(e) & 16)) {
            DROP(USES(e));
            if (KIND(e) & 64) { mode = MODE_BAD; message = BAD_DISTANCE; goto done; }
            e = be32(dt + 4 * (VALUE(e) + NEXT(KIND(e) & 15)));
        }
        DROP(USES(e));
        const uint32_t dist = VALUE(e) + NEXT(KIND(e) & 15);
        DROP(KIND(e) & 15);

        const uint32_t made = (uint32_t)(out - beg);
        const int wide = apart && out + len + 32 <= all;
        if (dist > made) {                                    /* begins in the window */
            uint32_t back = dist - made;
            if (back > whave) { mode = MODE_BAD; message = FAR_DISTANCE; goto done; }
            /* the window is a ring: its newest byte is before `wput`, or at its end when that is 0 */
            uint32_t at = wput >= back ? wput - back : wsize + wput - back;
            uint32_t n = back < len ? back : len;
            len -= n;
            while (n--) { *out++ = ls[window + at]; if (++at == wsize) at = 0; }
            if (!len) continue;
        }
        copy_back(out, dist, len, wide);
        out += len;
    }
done:;
    const uint32_t whole = bits >> 3;                         /* bytes not begun go back */
    in -= whole;
    bits &= 7;
    hold &= (1u << bits) - 1;
    const uint32_t in1 = (uint32_t)(in - ls), out1 = (uint32_t)(out - ls);
    if (mode) ls_put32(c, state, mode);
    if (message) ls_put32(c, strm + 24, message);
    ls_put32(c, strm, in1);
    ls_put32(c, strm + 4, (uint32_t)(in0 + left - in1));
    ls_put32(c, strm + 12, out1);
    ls_put32(c, strm + 16, (uint32_t)(out0 + room - out1));
    ls_put32(c, state + 56, (uint32_t)hold);
    ls_put32(c, state + 60, bits);
    return 1;
}

SPU_NATIVE(spu_0000_at_005F6500, 0x8200, inflate_fast)
#undef REFILL
#undef DROP
#undef KIND
#undef USES
#undef VALUE
#undef NEXT
