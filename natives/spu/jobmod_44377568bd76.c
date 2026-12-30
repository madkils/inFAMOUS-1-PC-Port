/* jobmod_44377568bd76.c -- the sound's sampler of MP3 voices, a job of the sound's own SPURS instance (module base 0x4000).
 *
 * WHAT THE JOB DOES
 * Every voice that plays an MP3 sample is decoded, a frame at a time, brought to its pitch and added up. The decoder is
 * MPEG audio layer 3 as in the music's job (jobmod_cbe85abb417c.c), but written for four numbers at once and with its data
 * in another order.
 *
 * TWO WAYS
 * The whole job on the game's memory: the second half of this file, with sound_job.h (what a voice is told, busses) and
 * sound_parts.h (envelope, gain). The frames are read where they lie, the decoder's numbers stay in the host's order for the
 * whole job, and of the 9856 bytes of its state only the 5 K that one channel uses go in and out.
 * It hands back: two channels (there is no room for them in the game's work area), everything but MPEG 1 layer 3, a frame that
 * is broken, blocks of more than 256 samples (the original writes past its own buffers there).
 * Then, or with this job in PS3_PC_JOBS_OFF, the translated job runs with these loops:
 *
 *   0xA1E8  the Huffman codes of one channel's granule -> 576 lines, with their scale factors.
 *   0x9BE0  the hybrid step of one channel: 32 subbands x 18 lines -> 18 slots x 32 band samples, with the overlap from
 *           the granule before (0x91F0 long blocks, 0x7CE8 short ones).
 *   0xCAF8  the filter bank of one granule: 18 slots x 32 band samples -> 32 output samples each, for each channel:
 *           a 32 point cosine transform (0xC550) and a window of 16 products for each sample (0xE100).
 *   0xD880  the resampler: each output sample is a sum of four input samples with one of 256 sets of factors.
 *
 * HOW IT IS FASTER
 *   - Every transform runs for eight subbands or eight slots at once (four without AVX2), so no number changes its place
 *     inside of a register.
 *   - A code is looked up by its next nine bits, where the original goes down a tree bit by bit.
 *   - Samples i and 32 - i are sums over the same 16 numbers with other factors: both are made in one register.
 *   - Everything stays in the host's byte order between the first and the last step.
 *
 * NUMBERS
 * As in jobmod_cbe85abb417c.c: the SPU threads round toward zero and have no denormals; numbers from 2^60 on are refused,
 * and the sign of a zero is put right where bits are stored. The order of all sums is the original's.
 * The whole job: places, lengths, status and which frames are read are the original's; the sound is within -90 dB of full scale
 * (SOUND_LIMIT) of it, at every sample. Three differences on purpose:
 *   - A voice nobody hears (gain or envelope 0) is decoded, because the next frame is built on this one, but not resampled.
 *   - A loop's seam. The original can put a frame only at every fourth sample of its buffer. When the end of a loop or what
 *     counts of its first frame is not a multiple of four, about a frame of sound comes one to three samples early, and one to
 *     three old numbers fill the gap: a click. Here the samples follow each other. The loop is as long as the original's to the
 *     sample, and after the seam both are at the same place again, so its rhythm is the same.
 *   - When 16 samples or fewer are left over for the next call, the original keeps what was in its registers instead of them,
 *     in any voice. Here they are the right ones. The same above a pitch of 2.25, where two frames can be too long for its
 *     buffer.
 * A check compares the whole numbers in these calls, and not the samples the original has wrong.
 */
#include "sound_parts.h"
#include <stddef.h>

#define NOINLINE    static __attribute__((noinline))
/* what these loops need on top of sound_mix.h's; vn = as many floats as the processor has in one register */
#if WIDE
typedef __m256  vy;
#define N_MSUB(a, b, c)  _mm256_fmsub_ps(a, b, c)       /* a * b - c */
#define N_NMSUB(a, b, c) _mm256_fnmadd_ps(a, b, c)      /* c - a * b */
#define N_AND(a, b)      _mm256_and_ps(a, b)
#define N_SIZE           _mm256_castsi256_ps(_mm256_set1_epi32(0x7FFFFFFF))      /* all bits but the sign */
#define N_MOST(a, b)     _mm256_castsi256_ps(_mm256_max_epi32(_mm256_castps_si256(a), _mm256_castps_si256(b)))
#else
#define N_MSUB(a, b, c)  spu__xfma_rz(a, b, _mm_xor_ps(c, _mm_set1_ps(-0.0f)))
#define N_NMSUB(a, b, c) spu__xfma_rz(_mm_xor_ps(a, _mm_set1_ps(-0.0f)), b, c)
#define N_AND(a, b)      _mm_and_ps(a, b)
#define N_SIZE           _mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF))
#define N_MOST(a, b)     _mm_castsi128_ps(_mm_max_epi32(_mm_castps_si128(a), _mm_castps_si128(b)))
#endif

/* n floats (a multiple of 4) from and to the SPU's byte order */
INLINE void floats_in(float* to, const uint8_t* from, uint32_t n)
{
    for (uint32_t i = 0; i < n; i += 4) _mm_storeu_ps(to + i, swap(_mm_loadu_ps((const float*)(const void*)(from + 4 * i))));
}
INLINE void floats_out(uint8_t* to, const float* from, uint32_t n)
{
    for (uint32_t i = 0; i < n; i += 4) _mm_storeu_ps((float*)(void*)(to + 4 * i), swap(_mm_loadu_ps(from + i)));
}
INLINE void from_ls(float* to, const spu_context* c, uint32_t a, uint32_t n) { floats_in(to, c->ls + a, n); }
INLINE void to_ls(spu_context* c, uint32_t a, const float* from, uint32_t n) { floats_out(c->ls + a, from, n); }
/* the largest size (the bits without the sign) among n floats */
static uint32_t largest(const float* v, uint32_t n)
{
    vi most = _mm_setzero_si128();
    for (uint32_t i = 0; i < n; i += 4) most = _mm_max_epi32(most, _mm_and_si128(_mm_castps_si128(_mm_loadu_ps(v + i)), _mm_set1_epi32(0x7FFFFFFF)));
    most = _mm_max_epi32(most, _mm_shuffle_epi32(most, 0x4E));
    most = _mm_max_epi32(most, _mm_shuffle_epi32(most, 0xB1));
    return (uint32_t)_mm_cvtsi128_si32(most);
}
#define TOO_LARGE 0x5D800000u           /* 2^60 */

#if WIDE
/* eight rows of eight -> eight columns */
INLINE void turn_8(vy* v)
{
    const vy a0 = _mm256_unpacklo_ps(v[0], v[1]), a1 = _mm256_unpackhi_ps(v[0], v[1]), a2 = _mm256_unpacklo_ps(v[2], v[3]), a3 = _mm256_unpackhi_ps(v[2], v[3]);
    const vy a4 = _mm256_unpacklo_ps(v[4], v[5]), a5 = _mm256_unpackhi_ps(v[4], v[5]), a6 = _mm256_unpacklo_ps(v[6], v[7]), a7 = _mm256_unpackhi_ps(v[6], v[7]);
    const vy b0 = _mm256_shuffle_ps(a0, a2, 0x44), b1 = _mm256_shuffle_ps(a0, a2, 0xEE), b2 = _mm256_shuffle_ps(a1, a3, 0x44), b3 = _mm256_shuffle_ps(a1, a3, 0xEE);
    const vy b4 = _mm256_shuffle_ps(a4, a6, 0x44), b5 = _mm256_shuffle_ps(a4, a6, 0xEE), b6 = _mm256_shuffle_ps(a5, a7, 0x44), b7 = _mm256_shuffle_ps(a5, a7, 0xEE);
    v[0] = _mm256_permute2f128_ps(b0, b4, 0x20); v[1] = _mm256_permute2f128_ps(b1, b5, 0x20);
    v[2] = _mm256_permute2f128_ps(b2, b6, 0x20); v[3] = _mm256_permute2f128_ps(b3, b7, 0x20);
    v[4] = _mm256_permute2f128_ps(b0, b4, 0x31); v[5] = _mm256_permute2f128_ps(b1, b5, 0x31);
    v[6] = _mm256_permute2f128_ps(b2, b6, 0x31); v[7] = _mm256_permute2f128_ps(b3, b7, 0x31);
}
#endif

enum { SLOTS = 18, BANDS = 32, STACK = 0x1000 };

/* ------------------------------------------------------------------------------------------------------------------ */
/* Bits -> lines (0xA1E8)                                                                                              */
/* ------------------------------------------------------------------------------------------------------------------ */
enum {
    LINES_ALL   = SLOTS * BANDS,
    CODE_BITS   = 9,                /* looked up at once; what is longer goes down the tree */
    /* the module's tables */
    T_BOOKS     = 0x1A580,          /* 32 x { extra bits, tree } */
    T_QUADS     = 0x18EC0,          /* codes of four small numbers, by 6 bits: 16..31, then 0..15; signs << 4 | length */
    T_BAND_LONG = 0x198C0,          /* [rate] 22 bytes: pairs in a band */
    T_NO_MIXED  = 0x19860,          /* the number of a short band: with two long subbands first */
    T_NO_SHORT  = 0x19890,          /* .. and without */
    T_MORE      = 0x199A0,          /* [2] 24 ints on top of the scale factors of the upper bands: nothing, or the standard's list */
    T_ENTRIES   = 0x19990,          /* [not mixed] short bands in all */
    P_COUNT     = 0x1BBC0,          /* [2 * rate + not mixed] -> pairs in a short band, */
    P_PLACE     = 0x1BC10,          /* .. its first line */
    P_WINDOW    = 0x1BC60,          /* .. and its window (3 = one of the long bands) */
    /* the decoder */
    D_TABLES    = 4,
    D_BIT       = 8,                /* the place in the frame: bit, address */
    D_AT        = 12,
    D_RATE      = 44,
    K_POWERS    = 2300,             /* n^(4/3), 256 floats */
    K_USED_LONG = 6156,             /* [23 * rate + bands] subbands in use */
    K_USED_SHORT = 6984,            /* [14 * rate + bands] */
    /* a granule of a channel */
    G_BITS      = 4,                /* its length, scale factors included */
    G_PAIRS     = 8,                /* pairs with a code each; the rest goes in fours */
    G_BLOCK     = 16,               /* 0 long, 1 start, 2 short, 3 stop */
    G_MIXED     = 28,               /* the first two subbands are long ones */
    G_BOOK      = 32,               /* [3] */
    G_LAST      = 56,               /* [3 windows], long bands: the last band with something in it, + 1 */
    G_BANDS     = 72,               /* subbands with something in them */
    G_REGIONS   = 76,               /* [2] the pairs where the second and the third book begin */
    G_MORE      = 84,
    G_SHIFT     = 88,
    G_QUADS     = 92,               /* the codes of four numbers: 0 = by table, else 4 bits */
    G_POWERS    = 96,               /* -> the factor of a scale factor of 0 */
    G_WINDOW    = 100               /* [3] the same for each window of a short block */
};

/* A channel's granule. Tables are named by their address in local store. */
typedef struct granule_t {
    uint32_t bits, pairs, block, mixed, gain, squeeze;          /* see G_ above; squeeze = the lengths of the scale factors */
    uint32_t extra[3], tree[3];                                 /* its books */
    uint32_t region[2], more, shift, quads;
    uint32_t powers, window[3];
    uint32_t count, place, windows;                             /* the bands of its short blocks */
    uint32_t last[4], bands;                                    /* found on the way */
} granule_t;

typedef struct book_t { uint32_t tree; uint8_t head[16]; uint16_t code[1 << CODE_BITS]; } book_t;    /* length << 8 | the two numbers */
#define LONGER 0xFFFFu
#define MAKING 1u                       /* no tree's address */
static book_t g_book[24];

/* one code of a tree: { node: < 0: a 1 goes on -2 * node bytes later, a 0 with the next node; else the two numbers } */
static uint32_t walk(const uint8_t* m, uint32_t tree, uint64_t v, uint32_t most)
{
    for (uint32_t n = 0; n <= most && tree < 0x3FFFEu; n++, v <<= 1) {
        const int32_t node = (int16_t)(m[tree] << 8 | m[tree + 1]);
        if (node >= 0) return node < 256 ? n << 8 | (uint32_t)node : LONGER;
        tree += 2 + ((v >> 63) ? (uint32_t)(-2 * node) : 0);
    }
    return LONGER;
}
static const book_t* book(const uint8_t* m, uint32_t tree)
{
    if ((tree & 1u) || tree < 0x100u || tree > 0x40000u - 16) return NULL;
    for (uint32_t i = 0; i < sizeof g_book / sizeof g_book[0]; i++) {
        book_t* const b = &g_book[i];
        uint32_t now = __atomic_load_n(&b->tree, __ATOMIC_ACQUIRE);
        if (!now && __atomic_compare_exchange_n(&b->tree, &now, MAKING, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            for (uint32_t k = 0; k < 1u << CODE_BITS; k++) b->code[k] = (uint16_t)walk(m, tree, (uint64_t)k << (64 - CODE_BITS), CODE_BITS);
            memcpy(b->head, m + tree, sizeof b->head);
            __atomic_store_n(&b->tree, tree, __ATOMIC_RELEASE);
            return b;
        }
        while (UNLIKELY(now == MAKING)) { _mm_pause(); now = __atomic_load_n(&b->tree, __ATOMIC_ACQUIRE); }
        if (now == tree) return memcmp(b->head, m + tree, sizeof b->head) ? NULL : b;
    }
    return NULL;
}

typedef struct band_t {
    const uint8_t* m;                                           /* + an address in local store = where a table is */
    uint32_t low, high;                                         /* the tables lie between these */
    int exact;                                                  /* the original's bits are asked for */
    const granule_t* g;
    const uint32_t* scale;                                      /* the next scale factor */
    uint32_t more, pairs, numbers, entries;                     /* the bands' tables */
    uint32_t next, left;                                        /* the next band; pairs left in this one */
    uint32_t at, stride, window, no;                            /* the next line; what this band is */
    uint32_t gain;                                              /* a float's bits */
    int32_t  last[4];                                           /* by window */
} band_t;

INLINE int band_gain(band_t* b, uint32_t factor, uint32_t powers)
{
    const uint32_t a = powers + (factor << b->g->shift << 2);
    if (UNLIKELY((a & 3u) || a < b->low || a > b->high)) return 0;
    b->gain = g32(b->m + a);
    return (b->gain & 0x7FFFFFFFu) < TOO_LARGE;
}
/* the next band; 0 = something is not as it should be */
NOINLINE int band_next(band_t* b, int is_short)
{
    const uint8_t* const m = b->m;
    const uint32_t k = b->next++;
    if (k >= b->entries) return 0;
    b->left = m[b->pairs + k];
    if (!b->left || b->left > 127) return 0;
    const uint32_t factor = *b->scale;
    if (!is_short) {
        b->no = k;
        if (k == 21) { b->gain = 0; return 1; }                 /* what lies above the last band is not heard */
        const uint32_t more = g32(m + b->more + 4 * k);
        b->scale++;
        return band_gain(b, factor + more, b->g->powers);
    }
    b->window = m[b->g->windows + k];
    b->no = m[b->numbers + k];
    b->at = (uint32_t)m[b->g->place + 2 * k] << 8 | m[b->g->place + 2 * k + 1];
    b->stride = b->window == 3 ? 1 : 3;
    b->scale++;
    if (b->window > 3 || b->no > 127 || b->at + b->stride * (2 * b->left - 1) >= LINES_ALL) return 0;
    return band_gain(b, factor, b->window == 3 ? b->g->powers : b->g->window[b->window]);
}

INLINE uint64_t bits_at(const uint8_t* p, uint32_t bit) { uint64_t v; memcpy(&v, p + (bit >> 3), 8); return __builtin_bswap64(v) << (bit & 7u); }
INLINE void line_put(float* lines, uint32_t at, uint32_t v) { memcpy(lines + at, &v, 4); }

#define REFUSED UINT32_MAX
/* n^(4/3) as a float in the SPU's byte order; seldom needed */
NOINLINE uint32_t large_power(uint32_t n)
{
    const double x = (double)n;
    double root = 1.0;                                          /* the cube root: from above by Newton */
    while (root * root * root < x) root *= 2.0;
    if (n) for (uint32_t i = 0; i < 6; i++) root -= (root * root * root - x) / (3.0 * root * root);
    const float y = (float)(x * root);
    uint32_t v;
    memcpy(&v, &y, 4);
    return __builtin_bswap32(v);
}
/* n pairs with one book -> the place after them */
INLINE uint32_t pairs(band_t* restrict b, float* restrict lines, const uint8_t* data, uint32_t bit, const book_t* codes, uint32_t extra, uint32_t n, uint32_t powers, int is_short)
{
    const uint8_t* const power = b->m + powers;
    for (; n; n--) {
        if (!b->left && UNLIKELY(!band_next(b, is_short))) return REFUSED;
        b->left--;
        /* a code (19 bits at most), then for each number its extra bits (13) and its sign: 47 of the 57 there are */
        uint64_t v = bits_at(data, bit);
        uint32_t e = codes->code[v >> (64 - CODE_BITS)];
        if (UNLIKELY(e == LONGER) && (e = walk(b->m, codes->tree, v, 24)) == LONGER) return REFUSED;
        v <<= e >> 8; bit += e >> 8;
        const uint32_t both = e & 255u;
        if (both) b->last[is_short ? b->window : 0] = (int32_t)b->no;
        uint32_t x = both >> 4, y = both & 15u, u, w;
        if (extra && UNLIKELY(x == 15)) { x += (uint32_t)(v >> (64 - extra)); v <<= extra; bit += extra; }
        const uint32_t sx = (uint32_t)(v >> 32) & 0x80000000u, nx = x != 0;
        v <<= nx; bit += nx;
        if (extra && UNLIKELY(y == 15)) { y += (uint32_t)(v >> (64 - extra)); v <<= extra; bit += extra; }
        const uint32_t sy = (uint32_t)(v >> 32) & 0x80000000u;
        bit += y != 0;
        if (UNLIKELY((x | y) > 255)) {                                /* those are calculated, not looked up */
            if (b->exact) return REFUSED;
            u = large_power(x); w = large_power(y);
        } else { memcpy(&u, power + 4 * x, 4); memcpy(&w, power + 4 * y, 4); }
        const vf f = _mm_castsi128_ps(_mm_unpacklo_epi32(_mm_cvtsi32_si128((int)(__builtin_bswap32(u) ^ sx)), _mm_cvtsi32_si128((int)(__builtin_bswap32(w) ^ sy))));
        const vf r = _mm_add_ps(_mm_mul_ps(f, _mm_castsi128_ps(_mm_set1_epi32((int)b->gain))), _mm_setzero_ps());
        const uint32_t stride = is_short ? b->stride : 1;
        _mm_store_ss(lines + b->at, r);
        _mm_store_ss(lines + b->at + stride, _mm_shuffle_ps(r, r, 1));
        b->at += 2 * stride;
    }
    return bit;
}
NOINLINE uint32_t pairs_long(band_t* b, float* lines, const uint8_t* data, uint32_t bit, const book_t* codes, uint32_t extra, uint32_t n, uint32_t powers)
{
    return extra ? pairs(b, lines, data, bit, codes, extra, n, powers, 0) : pairs(b, lines, data, bit, codes, 0, n, powers, 0);
}
NOINLINE uint32_t pairs_short(band_t* b, float* lines, const uint8_t* data, uint32_t bit, const book_t* codes, uint32_t extra, uint32_t n, uint32_t powers)
{
    return extra ? pairs(b, lines, data, bit, codes, extra, n, powers, 1) : pairs(b, lines, data, bit, codes, 0, n, powers, 1);
}

/* n times four numbers of -1, 0 or 1, as long as there are bits -> 1, 0 = refused. *bit = where it stopped; *cut = the bits ran out. */
static int quads(band_t* b, float* lines, const uint8_t* data, uint32_t* bit, int32_t end, uint32_t n, int by_table, int is_short, int* cut)
{
    const uint8_t* const code = b->m + T_QUADS;
    int32_t p = (int32_t)*bit;
    for (; n; n--) {
        if (end <= p) goto none_left;
        uint64_t v = bits_at(data, (uint32_t)p);
        uint32_t some, length = 4;
        if (by_table) {
            const uint32_t six = (uint32_t)(v >> 58), e = six & 32u ? 1u : code[six ^ 16u];
            some = e >> 4; length = e & 15u;
        } else some = ~(uint32_t)(v >> 60) & 15u;
        v <<= length; p += (int32_t)length;
        if ((is_short || !by_table) && end <= p) goto none_left;
        for (uint32_t i = 0; i < 4; i++) {
            if (!(i & 1u)) {
                if (!b->left && UNLIKELY(!band_next(b, is_short))) return 0;
                b->left--;
            }
            uint32_t r = 0;
            if (some & 8u >> i) {
                b->last[is_short ? b->window : 0] = (int32_t)b->no;
                if (end <= p) goto none_left;
                r = b->gain ^ ((uint32_t)(v >> 32) & 0x80000000u);
                v <<= 1; p++;
            }
            line_put(lines, b->at, r);
            b->at += is_short ? b->stride : 1;
        }
    }
    *bit = (uint32_t)p;
    return 1;
none_left:
    *bit = (uint32_t)p;
    *cut = 1;
    return 1;
}

/* The lines of a granule: data = the frame's bytes, first = the bit behind the scale factors, end = where the granule ends.
 * lines has room for 64 more; a cut short block leaves some as they were. *place = where the next granule begins. */
static int read_lines(band_t* b, granule_t* g, uint32_t tables, uint32_t rate, const uint8_t* data, uint32_t first, int32_t end, float* lines, int32_t* place)
{
    const uint8_t* const m = b->m;
    const int is_short = g->block == 2;
    b->g = g;
    b->last[0] = b->last[1] = b->last[2] = is_short && g->mixed ? 2 : -1;        /* the three short bands the long ones stand for */
    b->last[3] = -1;
    b->next = b->left = b->at = b->no = b->gain = 0;
    b->stride = 1; b->window = 3;
    if (g->shift > 31 || g->mixed > 1 || g->pairs > LINES_ALL / 2) return 0;
    if (is_short) {
        b->pairs = g->count;
        b->numbers = g->mixed ? T_NO_MIXED : T_NO_SHORT;
        b->entries = g32(m + T_ENTRIES + 4 * (1 - g->mixed));
        if (b->entries > 48) return 0;
    } else {
        b->pairs = T_BAND_LONG + 22 * rate;
        b->more = T_MORE + (g->more ? 96 : 0);
        b->entries = 22;
    }
    uint32_t bit = first, done = 0;
    for (uint32_t i = 0; i < (is_short ? 2u : 3u) && done < g->pairs; i++) {     /* a short block has only two books */
        const uint32_t to = i < 2 ? g->region[i] : g->pairs, stop = to < g->pairs ? to : g->pairs;
        if (stop < done) return 0;
        const uint32_t n = stop - done;
        done = stop;
        if (!n) continue;
        const book_t* const codes = book(m, g->tree[i]);
        if (!codes || g->extra[i] > 13) return 0;
        bit = is_short ? pairs_short(b, lines, data, bit, codes, g->extra[i], n, tables + K_POWERS) : pairs_long(b, lines, data, bit, codes, g->extra[i], n, tables + K_POWERS);
        if (bit == REFUSED) return 0;
    }
    int cut = 0;
    if (!quads(b, lines, data, &bit, end, (LINES_ALL / 2 - g->pairs) / 2, !g->quads, is_short, &cut)) return 0;

    uint32_t used;
    if (is_short) {
        /* what is left of the three windows of this band */
        while (b->window < 3) {
            for (; b->left; b->left--, b->at += 6) { line_put(lines, b->at, 0); line_put(lines, b->at + 3, 0); }
            if (b->next >= b->entries) break;
            const uint32_t k = b->next++;
            b->at = (uint32_t)m[g->place + 2 * k] << 8 | m[g->place + 2 * k + 1];
            b->left = m[b->pairs + k];
            if (b->left > 127 || (b->left && b->at + 3 * (2 * b->left - 1) >= LINES_ALL)) return 0;
            if (!m[g->windows + k]) break;
        }
        const int32_t most = b->last[0] > b->last[1] ? b->last[0] : b->last[1], all = (most > b->last[2] ? most : b->last[2]) + 1;
        used = all ? K_USED_SHORT + 4 * (14 * rate + (uint32_t)all) : K_USED_LONG + 4 * (23 * rate + (uint32_t)(b->last[3] + 1));
        for (uint32_t i = 0; i < 4; i++) g->last[i] = (uint32_t)(b->last[i] + 1);
    } else {
        used = K_USED_LONG + 4 * (23 * rate + (uint32_t)(b->last[0] + 1));
        g->last[3] = (uint32_t)(b->last[0] + 1);
    }
    g->bands = g32(m + tables + used);
    if (b->at < LINES_ALL) memset(lines + b->at, 0, 4 * (LINES_ALL - b->at));
    /* The next granule begins where this one ends. The original goes there from where it stopped; back over a part of a
     * byte it comes out a byte too far. */
    const int32_t rest = end - (int32_t)bit;
    *place = end + (!cut && rest < 0 && (rest & 7) ? 8 : 0);
    return 1;
}

/* 0xA1E8(r3 = the decoder, r4 = 576 lines, r5 -> scale factors, r6 = the granule, r7 = bits the scale factors took) */
static int lines_of_bits(spu_context* ctx)
{
    const uint32_t d = ctx->gpr[3]._u32[0], out = ctx->gpr[4]._u32[0], scale = ctx->gpr[5]._u32[0], at = ctx->gpr[6]._u32[0], sp = ctx->gpr[1]._u32[0];
    if (((d | out | scale | at) & 3u) || d > 0x3FF00u || at > 0x3FF00u || scale > 0x3FF00u || out > 0x40000u - 4 * LINES_ALL || (sp & 15u) || sp > 0x40000u - 32u || sp < STACK) return 0;
    const uint32_t tables = ls_u32(ctx, d + D_TABLES), rate = ls_u32(ctx, d + D_RATE), from = ls_u32(ctx, d + D_AT), first = ls_u32(ctx, d + D_BIT), bytes = 4 * LINES_ALL;
    granule_t g;
    g.bits = ls_u32(ctx, at + G_BITS); g.pairs = ls_u32(ctx, at + G_PAIRS); g.block = ls_u32(ctx, at + G_BLOCK); g.mixed = ls_u32(ctx, at + G_MIXED);
    g.more = ls_u32(ctx, at + G_MORE); g.shift = ls_u32(ctx, at + G_SHIFT); g.quads = ls_u32(ctx, at + G_QUADS); g.powers = ls_u32(ctx, at + G_POWERS);
    const int32_t end = (int32_t)(first + g.bits - ctx->gpr[7]._u32[0]);
    if ((tables & 3u) || tables > 0x40000u - 0x2000 || rate > 8 || first > 7 || from > 0x40000u - 0x1000 || g.mixed > 1) return 0;
    if (end < -0x10000 || end > 0x10000 || ls_u32(ctx, tables + K_POWERS)) return 0;
    if (!apart(out, bytes, tables, 0x2000) || !apart(out, bytes, from, 0x1000) || !apart(out, bytes, d, 64) || !apart(out, bytes, at, 128)) return 0;
    if (!apart(out, bytes, scale, 256) || !apart(out, bytes, 0x14000, 0x8000) || !apart(out, bytes, sp - STACK, STACK + 32)) return 0;
    for (uint32_t i = 0; i < 3; i++) {
        const uint32_t which = ls_u32(ctx, at + G_BOOK + 4 * i);
        g.extra[i] = which > 31 ? 0 : ls_u32(ctx, T_BOOKS + 8 * which);
        g.tree[i] = which > 31 ? 0 : ls_u32(ctx, T_BOOKS + 8 * which + 4);
        g.window[i] = ls_u32(ctx, at + G_WINDOW + 4 * i);
        if (i < 2) g.region[i] = ls_u32(ctx, at + G_REGIONS + 4 * i);
    }
    if (g.block == 2) {
        const uint32_t which = 4 * (2 * rate + 1 - g.mixed);
        g.count = ls_u32(ctx, P_COUNT + which); g.place = ls_u32(ctx, P_PLACE + which); g.windows = ls_u32(ctx, P_WINDOW + which);
        if (g.count > 0x3FF00u || g.place > 0x3FF00u || g.windows > 0x3FF00u || (g.place & 1u)) return 0;
    }
    uint32_t factors[64];
    for (uint32_t i = 0; i < 64; i++) factors[i] = ls_u32(ctx, scale + 4 * i);
    band_t b;
    b.m = ctx->ls; b.low = 0x14000; b.high = 0x1BFFC;            /* where the module has its tables */
    b.exact = 1;
    b.scale = factors;
    float lines[LINES_ALL + 64] ALIGNED;
    from_ls(lines, ctx, out, LINES_ALL);
    int32_t place;
    if (!read_lines(&b, &g, tables, rate, ctx->ls + from, first, end, lines, &place)) return 0;
    to_ls(ctx, out, lines, LINES_ALL);
    for (uint32_t i = g.block == 2 ? 0 : 3; i < 4; i++) ls_put32(ctx, at + G_LAST + 4 * i, g.last[i]);
    ls_put32(ctx, at + G_BANDS, g.bands);
    ls_put32(ctx, d + D_AT, from + (uint32_t)(place >> 3));
    ls_put32(ctx, d + D_BIT, (uint32_t)place & 7u);
    if (g_spu_jobrec_mode) spu_native_dead_ls(sp - STACK, sp);
    return 1;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Lines -> band samples (0x9BE0)                                                                                      */
/* ------------------------------------------------------------------------------------------------------------------ */
enum {
    LINES     = SLOTS,          /* of a subband */
    LINE_BYTES = 4 * LINES * BANDS,
    /* the decoder's tables */
    K_SHORT   = 0x17A4,         /* 1 + 1 floats */
    K_TURN    = 0x17AC,         /* then: 9 floats: turns the second transform of a long block, last line first */
    K_TURN_3  = 0x17D0,         /* 3 floats: the same for a short block */
    K_NINE    = 0x17E0,         /* 8 floats: the nine point transform */
    K_WINDOWS = 3388,           /* [odd subband][block type] 36 floats; short blocks (type 2) use 12 */
    K_ACROSS  = 3324            /* 8 + 8 floats: what neighbouring subbands take from each other and what they keep */
};
typedef struct hybrid_t { float two[2], turn[9], turn_3[3], gap, nine[8], after, window[2][4][36]; } hybrid_t;
_Static_assert(offsetof(hybrid_t, turn_3) == K_TURN_3 - K_SHORT && offsetof(hybrid_t, nine) == K_NINE - K_SHORT, "as in local store");

/* The lines of a subband lie one after the other in the game's memory and in local store; here a row has one line of all 32 subbands,
 * as the band samples have: eight subbands (four) are one register. */
#if WIDE
#define TURN(v) turn_8(v)
static const uint8_t g_first_line[] = { 0, 8, 10 };             /* the last ones overlap */
#else
#define TURN(v) turn_4(v)
static const uint8_t g_first_line[] = { 0, 4, 8, 12, 14 };
#endif
INLINE void rows_of_bands(float (*rows)[BANDS], const uint8_t* bands, uint32_t n, int be)
{
    for (uint32_t b = 0; b < n; b += N)
        for (uint32_t i = 0; i < sizeof g_first_line; i++) {
            vn t[N];
            for (uint32_t k = 0; k < N; k++) t[k] = n_get(bands + 72 * (b + k) + 4 * g_first_line[i], be);
            TURN(t);
            for (uint32_t k = 0; k < N; k++) N_STORE(rows[g_first_line[i] + k] + b, t[k]);
        }
}
INLINE void bands_of_rows(uint8_t* bands, const float (*rows)[BANDS])       /* always in the SPU's byte order */
{
    for (uint32_t b = 0; b < BANDS; b += N)
        for (uint32_t i = 0; i < sizeof g_first_line; i++) {
            vn t[N];
            for (uint32_t k = 0; k < N; k++) t[k] = N_LOAD(rows[g_first_line[i] + k] + b);
            TURN(t);
            for (uint32_t k = 0; k < N; k++) N_STORE(bands + 72 * (b + k) + 4 * g_first_line[i], N_SWAP(t[k]));
        }
}

/* Nine points: r[k] = even[k] - odd[k], r[8 - k] = even[k] + odd[k], k = 0..3, and r[4]. */
INLINE void nine(const vn* z, const vn* c, vn* r)
{
    const vn h = N_MAD(z[6], c[5], z[0]), j = N_MUL(z[3], c[2]), minus = N_SUB(N_ZERO(), z[2]);
    const vn e0 = N_MAD(z[8], c[7], N_MAD(z[2], c[1], N_MAD(z[4], c[3], h)));
    const vn o0 = N_MAD(z[7], c[6], N_MAD(z[5], c[4], N_MAD(z[1], c[0], j)));
    const vn e1 = N_ADD(z[0], N_MSUB(N_SUB(N_SUB(z[2], z[4]), z[8]), c[5], z[6]));
    const vn o1 = N_MUL(N_SUB(N_SUB(z[1], z[5]), z[7]), c[2]);
    const vn e2 = N_MAD(z[8], c[3], N_ADD(h, N_MSUB(minus, c[7], N_MUL(z[4], c[1]))));
    const vn o2 = N_MAD(z[7], c[0], N_NMSUB(z[5], c[6], N_MSUB(z[1], c[4], j)));
    const vn e3 = N_NMSUB(z[8], c[1], N_MAD(minus, c[3], N_MAD(z[4], c[7], h)));
    const vn o3 = N_NMSUB(z[7], c[4], N_MAD(z[5], c[0], N_MSUB(z[1], c[6], j)));
    r[0] = N_SUB(e0, o0); r[8] = N_ADD(e0, o0);
    r[1] = N_SUB(e1, o1); r[7] = N_ADD(e1, o1);
    r[2] = N_SUB(e2, o2); r[6] = N_ADD(e2, o2);
    r[3] = N_SUB(e3, o3); r[5] = N_ADD(e3, o3);
    r[4] = N_ADD(z[8], N_SUB(N_ADD(z[4], N_SUB(z[0], z[2])), z[6]));
}
/* A long block (0x91F0): 18 lines and the overlap -> 18 samples and the next overlap. w = the 36 factors by subband. */
NOINLINE void long_block(const vn* x, const vn* over, const vn* w, const hybrid_t* k, vn* out, vn* next)
{
    vn c[8], d[9], a[9], b[9], p[9], q[9];
    for (uint32_t i = 0; i < 8; i++) c[i] = N_ALL(k->nine[i]);
    for (uint32_t i = 0; i < 9; i++) d[i] = N_ADD(x[2 * i], x[2 * i + 1]);
    a[0] = x[0]; b[0] = d[0];
    for (uint32_t i = 1; i < 9; i++) { a[i] = N_ADD(x[2 * i - 1], x[2 * i]); b[i] = N_ADD(d[i - 1], d[i]); }
    nine(a, c, p);
    nine(b, c, q);
    for (uint32_t i = 0; i < 9; i++) {
        static const uint8_t turn[9] = { 8, 7, 6, 5, 4, 3, 2, 1, 0 };
        const vn t = N_MUL(q[i], N_ALL(k->turn[turn[i]])), sum = N_ADD(t, p[i]), rest = N_SUB(p[i], t);
        out[i]       = N_ADD(N_MAD(rest, w[i], over[i]), N_ZERO());
        out[17 - i]  = N_ADD(N_MAD(rest, w[17 - i], over[17 - i]), N_ZERO());
        next[i]      = N_ADD(N_MUL(sum, w[18 + i]), N_ZERO());
        next[17 - i] = N_ADD(N_MUL(sum, w[35 - i]), N_ZERO());
    }
}
/* Three short blocks (0x7CE8), the second and the third 6 samples later than the one before */
NOINLINE void short_blocks(const vn* x, const vn* over, const vn* w, const hybrid_t* k, vn* out, vn* next)
{
    const vn k0 = N_ALL(k->two[0]), k1 = N_ALL(k->two[1]);
    vn less[3][3], more[3][3];
    for (uint32_t n = 0; n < 3; n++) {
        const vn* const a = x + n;                                                              /* its lines are 3 apart */
        const vn s = N_ADD(a[9], a[12]), h1 = N_MAD(s, k1, a[0]), h2 = N_MUL(N_ADD(a[3], a[6]), k0);
        const vn b0 = N_ADD(a[0], a[3]), b1 = N_ADD(a[6], a[9]), b2 = N_ADD(a[12], a[15]), c = N_ADD(b1, b2);
        const vn g1 = N_MAD(c, k1, b0), g2 = N_MUL(N_ADD(b0, b1), k0);
        const vn e[3] = { N_SUB(h1, h2), N_SUB(a[0], s), N_ADD(h2, h1) };
        const vn o[3] = { N_MUL(N_SUB(g1, g2), N_ALL(k->turn_3[2])), N_MUL(N_SUB(b0, c), N_ALL(k->turn_3[1])), N_MUL(N_ADD(g2, g1), N_ALL(k->turn_3[0])) };
        for (uint32_t i = 0; i < 3; i++) { less[n][i] = N_SUB(e[i], o[i]); more[n][i] = N_ADD(e[i], o[i]); }
    }
    for (uint32_t i = 0; i < 6; i++) {
        const uint32_t m = i < 3 ? i : 5 - i;
        out[i]       = over[i];
        out[6 + i]   = N_ADD(N_MAD(less[0][m], w[i], over[6 + i]), N_ZERO());
        out[12 + i]  = N_ADD(N_MAD(less[1][m], w[i], N_MAD(more[0][m], w[6 + i], over[12 + i])), N_ZERO());
        next[i]      = N_ADD(N_MAD(less[2][m], w[i], N_MUL(more[1][m], w[6 + i])), N_ZERO());
        next[6 + i]  = N_ADD(N_MUL(more[2][m], w[6 + i]), N_ZERO());
        next[12 + i] = N_ZERO();
    }
}

/* the factors of a block type for N subbands: even, odd, even, .. */
INLINE void windows(vn* w, const hybrid_t* k, uint32_t type, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) w[i] = PICK(N_ALL(k->window[0][type][i]), N_ALL(k->window[1][type][i]),
#if WIDE
        _mm256_castsi256_ps(_mm256_set1_epi64x((long long)0xFFFFFFFF00000000ull)));
#else
        _mm_castsi128_ps(_mm_set1_epi64x((long long)0xFFFFFFFF00000000ull)));
#endif
}
/* all bits in the lanes of the subbands below n, counted from the register's first */
INLINE vn bands_below(int32_t n)
{
#if WIDE
    return _mm256_castsi256_ps(_mm256_cmpgt_epi32(_mm256_set1_epi32(n), _mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7)));
#else
    return _mm_castsi128_ps(_mm_cmpgt_epi32(_mm_set1_epi32(n), _mm_setr_epi32(0, 1, 2, 3)));
#endif
}

INLINE void hybrid_tables(hybrid_t* k, const uint8_t* tables)
{
    floats_in(k->two, tables + K_SHORT, sizeof(*k) / 4 - 2 * 4 * 36);        /* two .. nine lie one after the other */
    for (uint32_t i = 0; i < 8; i++) floats_in(k->window[i / 4][i % 4], tables + K_WINDOWS + 144 * i, 36);
}
/* One channel's granule. bands = subbands with something in them: x counts as 0 above them. over = the overlap, afterwards that for
 * the next granule. -> the largest size among the numbers that went in */
static uint32_t band_samples(const float (*x)[BANDS], float (*over)[BANDS], const hybrid_t* k, uint32_t type, uint32_t mixed, int32_t bands, float (*out)[BANDS])
{
    bands = bands < 0 ? 0 : (bands + 1) & ~1;                   /* they are done in twos */
    if (mixed && bands < 2) bands = 2;
    vn w[36], w0[36], most = N_ZERO();
    windows(w, k, type, type == 2 ? 12 : 36);
    if (mixed) windows(w0, k, 0, 36);
    for (uint32_t b = 0; b < BANDS; b += N) {
        vn o[LINES], v[LINES], y[LINES], z[LINES];
        if ((int32_t)b >= bands) {
            for (uint32_t i = 0; i < LINES; i++) { N_STORE(out[i] + b, N_LOAD(over[i] + b)); N_STORE(over[i] + b, N_ZERO()); }
            continue;
        }
        const vn in = bands_below(bands - (int32_t)b);
        for (uint32_t i = 0; i < LINES; i++) {
            v[i] = N_AND(N_LOAD(x[i] + b), in);
            o[i] = N_LOAD(over[i] + b);
            most = N_MOST(most, N_MOST(N_AND(v[i], N_SIZE), N_AND(o[i], N_SIZE)));
        }
        if (type == 2) short_blocks(v, o, w, k, y, z);
        else long_block(v, o, w, k, y, z);
        if (mixed && b == 0) {
            vn y0[LINES], z0[LINES];
            const vn first = bands_below(2);
            long_block(v, o, w0, k, y0, z0);
            for (uint32_t i = 0; i < LINES; i++) { y[i] = PICK(y[i], y0[i], first); z[i] = PICK(z[i], z0[i], first); }
        }
        for (uint32_t i = 0; i < LINES; i++) { N_STORE(out[i] + b, y[i]); N_STORE(over[i] + b, z[i]); }
    }
    float sizes[8] ALIGNED;
    N_STORE(sizes, most);
    return largest(sizes, N);
}

/* 0x9BE0(r3 -> { overlap memory, tables }, r4 = room for the new overlap, r5 = the lines, r6 = where the band samples go,
 * r7 = channel, r8 = its granule). The original makes the new overlap in r4 and copies it. */
static int hybrid(spu_context* ctx)
{
    const uint32_t bank = ctx->gpr[3]._u32[0], room = ctx->gpr[4]._u32[0], lines = ctx->gpr[5]._u32[0], to = ctx->gpr[6]._u32[0];
    const uint32_t ch = ctx->gpr[7]._u32[0], g = ctx->gpr[8]._u32[0], sp = ctx->gpr[1]._u32[0];
    if (ch > 1 || ((bank | g) & 3u) || bank > 0x3FFF8u || g > 0x40000u - 128 || (sp & 15u) || sp > 0x40000u - 32u || sp < STACK) return 0;
    const uint32_t memory = ls_u32(ctx, bank) + LINE_BYTES * ch, tables = ls_u32(ctx, bank + 4);
    if ((tables & 3u) || tables > 0x40000u - 0x1800) return 0;
    const uint32_t area[4] = { memory, room, lines, to };
    for (uint32_t i = 0; i < 4; i++) {
        if ((area[i] & 7u) || area[i] > 0x40000u - LINE_BYTES || !apart(area[i], LINE_BYTES, sp - STACK, STACK + 32) || !apart(area[i], LINE_BYTES, tables, 0x1800)) return 0;
        if (!apart(area[i], LINE_BYTES, bank, 8) || !apart(area[i], LINE_BYTES, g, 128)) return 0;
        for (uint32_t j = 0; j < i; j++) if (!apart(area[i], LINE_BYTES, area[j], LINE_BYTES)) return 0;
    }
    if (to & 15u) return 0;
    const uint32_t type = ls_u32(ctx, g + G_BLOCK), mixed = ls_u32(ctx, g + G_MIXED);
    const int32_t bands = (int32_t)ls_u32(ctx, g + G_BANDS);
    if (type > 3 || bands > 32) return 0;

    hybrid_t k;
    float x[LINES][BANDS] ALIGNED, over[LINES][BANDS] ALIGNED, out[LINES][BANDS] ALIGNED;
    hybrid_tables(&k, ctx->ls + tables);
    rows_of_bands(x, ctx->ls + lines, BANDS, 1);
    rows_of_bands(over, ctx->ls + memory, BANDS, 1);
    if (band_samples((const float (*)[BANDS])x, over, &k, type, mixed, bands, out) > TOO_LARGE) return 0;
    to_ls(ctx, to, out[0], LINES * BANDS);
    bands_of_rows(ctx->ls + memory, (const float (*)[BANDS])over);
    if (g_spu_jobrec_mode) { spu_native_dead_ls(sp - STACK, sp); spu_native_dead_ls(room, room + LINE_BYTES); }
    return 1;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The filter bank (0xCAF8)                                                                                            */
/* ------------------------------------------------------------------------------------------------------------------ */
enum {
    ROWS = 17, COLUMNS = 16,
    /* the bank's tables */
    W_COSINES = 0x880,          /* 16 + 8 + 4 + 2 + 1 floats; before them the window, 17 rows of 32 floats */
    /* the bank's state */
    V_FIRST   = 4608,           /* [channel] 2304 bytes: two halves of 1152: rows of 16 floats, a column for each of the last 16 slots */
    V_CHANNEL = 2304,
    V_HALF    = 1152,
    V_AT      = 9728            /* the column of the last slot */
};

typedef struct window_t {
#if WIDE
    float  a[ROWS][32] ALIGNED;     /* the window, every other number negative: samples 0..16 */
    float  b[COLUMNS][32] ALIGNED;  /* backwards and negative: samples 32 - row */
#else
    double a[ROWS][32] ALIGNED;
    double b[COLUMNS][32] ALIGNED;
#endif
} window_t;

/* The cosine transform, one column of x and y for each slot. Ends are added and subtracted, 32 -> 2 x 16 -> 4 x 8 -> 8 x 4
 * points; y[g] are the four results of group g. */
#define COSINES(name, V, ADD, SUB, MUL, SET, ZERO)                                                                       \
NOINLINE void name(const V* x, const float* k, V* r)                                                                     \
{                                                                                                                        \
    V s[2][16], t[4][8], y[8][4];                                                                                        \
    for (uint32_t i = 0; i < 16; i++) {                                                                                  \
        s[0][i] = ADD(x[i], x[31 - i]);                                                                                  \
        s[1][i] = MUL(SUB(x[i], x[31 - i]), SET(k[15 - i]));                                                             \
    }                                                                                                                    \
    for (uint32_t g = 0; g < 2; g++)                                                                                     \
        for (uint32_t i = 0; i < 8; i++) {                                                                               \
            t[2 * g][i] = ADD(s[g][i], s[g][15 - i]);                                                                    \
            t[2 * g + 1][i] = MUL(SUB(s[g][i], s[g][15 - i]), SET(k[16 + 7 - i]));                                       \
        }                                                                                                                \
    const V d0 = SET(k[28]), d1 = SET(k[29]), h = SET(k[30]);                                                            \
    for (uint32_t g = 0; g < 8; g++) {                                                                                   \
        V u[4];                                                                                                          \
        for (uint32_t i = 0; i < 4; i++) {                                                                               \
            const V p = t[g / 2][i], q = t[g / 2][7 - i];                                                                \
            u[i] = g & 1 ? MUL(SUB(p, q), SET(k[24 + 3 - i])) : ADD(p, q);                                               \
        }                                                                                                                \
        const V s0 = ADD(u[0], u[3]), s1 = ADD(u[1], u[2]);                                                              \
        const V m0 = MUL(SUB(u[0], u[3]), d0), m1 = MUL(SUB(u[1], u[2]), d1);                                            \
        y[g][0] = ADD(s0, s1);                                                                                           \
        y[g][1] = MUL(SUB(s0, s1), h);                                                                                   \
        y[g][3] = MUL(SUB(m0, m1), h);                                                                                   \
        y[g][2] = ADD(ADD(m0, m1), y[g][3]);                                                                             \
    }                                                                                                                    \
    /* the sums at the end, in the original's order; r[0..16] and r[17..32] go to the two halves */                      \
    const V z = ZERO();                                                                                                  \
    const V a = ADD(y[7][2], y[7][1]), b = ADD(y[5][0], y[5][2]), c = ADD(y[5][2], y[5][1]), e = ADD(y[3][2], y[3][1]);  \
    const V f = ADD(ADD(y[7][2], y[7][0]), y[6][2]), g = ADD(a, y[6][1]), i = ADD(a, y[6][2]);                           \
    const V j = ADD(ADD(y[7][2], y[7][0]), y[6][0]), l = ADD(y[3][0], y[3][2]);                                          \
    const V m = ADD(y[7][1], y[7][3]), n = ADD(m, y[6][1]), o = ADD(m, y[6][3]), p = ADD(y[5][1], y[5][3]);              \
    const V q = ADD(y[3][1], y[3][3]), w = ADD(y[6][3], y[7][3]);                                                        \
    r[0]  = ADD(y[0][1], z);                                                                                             \
    r[1]  = ADD(ADD(g, y[4][1]), z);                                                                                     \
    r[2]  = ADD(ADD(e, y[2][1]), z);                                                                                     \
    r[3]  = ADD(ADD(g, c), z);                                                                                           \
    r[4]  = ADD(ADD(y[1][2], y[1][1]), z);                                                                               \
    r[5]  = ADD(ADD(i, c), z);                                                                                           \
    r[6]  = ADD(ADD(e, y[2][2]), z);                                                                                     \
    r[7]  = ADD(ADD(i, y[4][2]), z);                                                                                     \
    r[8]  = ADD(y[0][2], z);                                                                                             \
    r[9]  = ADD(ADD(f, y[4][2]), z);                                                                                     \
    r[10] = ADD(ADD(l, y[2][2]), z);                                                                                     \
    r[11] = ADD(ADD(f, b), z);                                                                                           \
    r[12] = ADD(ADD(y[1][0], y[1][2]), z);                                                                               \
    r[13] = ADD(ADD(j, b), z);                                                                                           \
    r[14] = ADD(ADD(y[2][0], l), z);                                                                                     \
    r[15] = ADD(ADD(j, y[4][0]), z);                                                                                     \
    r[16] = ADD(y[0][0], z);                                                                                             \
    r[17] = r[0];                                                                                                        \
    r[18] = ADD(ADD(n, y[4][1]), z);                                                                                     \
    r[19] = ADD(ADD(q, y[2][1]), z);                                                                                     \
    r[20] = ADD(ADD(n, p), z);                                                                                           \
    r[21] = ADD(ADD(y[1][1], y[1][3]), z);                                                                               \
    r[22] = ADD(ADD(o, p), z);                                                                                           \
    r[23] = ADD(ADD(q, y[2][3]), z);                                                                                     \
    r[24] = ADD(ADD(o, y[4][3]), z);                                                                                     \
    r[25] = ADD(y[0][3], z);                                                                                             \
    r[26] = ADD(ADD(w, y[4][3]), z);                                                                                     \
    r[27] = ADD(ADD(y[2][3], y[3][3]), z);                                                                               \
    r[28] = ADD(ADD(w, y[5][3]), z);                                                                                     \
    r[29] = ADD(y[1][3], z);                                                                                             \
    r[30] = ADD(ADD(y[5][3], y[7][3]), z);                                                                               \
    r[31] = ADD(y[3][3], z);                                                                                             \
    r[32] = ADD(y[7][3], z);                                                                                             \
}
COSINES(cosines_4, vf, _mm_add_ps, _mm_sub_ps, _mm_mul_ps, _mm_set1_ps, _mm_setzero_ps)

#if WIDE
COSINES(cosines_8, vy, _mm256_add_ps, _mm256_sub_ps, _mm256_mul_ps, _mm256_set1_ps, _mm256_setzero_ps)
#endif

/* All 18 slots of a channel: to[i][t] = result i of slot t. */
static void transform(const float (*x)[BANDS], const float* k, float (*to)[20])
{
    vf in[32], out[33];
#if WIDE
    for (uint32_t t = 0; t < 16; t += 8) {
        vy in[32], out[33];
        for (uint32_t b = 0; b < 32; b += 8) {
            for (uint32_t i = 0; i < 8; i++) in[b + i] = _mm256_loadu_ps(x[t + i] + b);
            turn_8(in + b);
        }
        cosines_8(in, k, out);
        for (uint32_t i = 0; i < 33; i++) _mm256_storeu_ps(to[i] + t, out[i]);
    }
#else
    for (uint32_t t = 0; t < 16; t += 4) {
        for (uint32_t b = 0; b < 32; b += 4) {
            for (uint32_t i = 0; i < 4; i++) in[b + i] = _mm_loadu_ps(x[t + i] + b);
            _MM_TRANSPOSE4_PS(in[b], in[b + 1], in[b + 2], in[b + 3]);
        }
        cosines_4(in, k, out);
        for (uint32_t i = 0; i < 33; i++) _mm_storeu_ps(to[i] + t, out[i]);
    }
#endif
    for (uint32_t b = 0; b < 32; b += 4) {
        const vf p = _mm_loadu_ps(x[16] + b), q = _mm_loadu_ps(x[17] + b), lo = _mm_unpacklo_ps(p, q), hi = _mm_unpackhi_ps(p, q);
        in[b] = lo; in[b + 1] = _mm_movehl_ps(lo, lo); in[b + 2] = hi; in[b + 3] = _mm_movehl_ps(hi, hi);
    }
    cosines_4(in, k, out);
    for (uint32_t i = 0; i < 33; i++) _mm_storeu_ps(to[i] + 16, out[i]);
}

/* All sums over four parts end as (0 + 1) + (2 + 3): "hadd" twice. */
INLINE float sum_4(vf s) { s = _mm_hadd_ps(s, s); return _mm_cvtss_f32(_mm_hadd_ps(s, s)); }

#if WIDE
static void window_make(window_t* w, const float* from)
{
    const vy sign = _mm256_set1_ps(-0.0f), other = _mm256_castsi256_ps(_mm256_set1_epi64x(0x0000000080000000ll));
    for (uint32_t r = 0; r < ROWS; r++)
        for (uint32_t i = 0; i < 32; i += 8) {
            const vy v = _mm256_loadu_ps(from + 32 * r + i);
            _mm256_store_ps(w->a[r] + i, _mm256_xor_ps(v, other));
            if (r < COLUMNS) _mm256_store_ps(w->b[r] + 24 - i, _mm256_xor_ps(_mm256_permutevar8x32_ps(v, _mm256_setr_epi32(7, 6, 5, 4, 3, 2, 1, 0)), sign));
        }
}
/* 32 samples from one half of the ring; at = the column of the newest slot (always odd). out has room for 33. */
static void window_32(const float (*v)[COLUMNS], const window_t* w, uint32_t at, float* out)
{
    const float* const a = w->a[0] + 16 - at, * const b = w->b[0] + 16 - at;
    for (uint32_t i = 0; i < 16; i += 4) {
        vy s[4];
        for (uint32_t r = 0; r < 4; r++) {
            const float* const p = v[i + r], * const f = a + 32 * (i + r), * const g = b + 32 * (i + r);
            s[r] = _mm256_mul_ps(_mm256_broadcast_ps((const vf*)(const void*)p), _mm256_loadu2_m128(g, f));
            s[r] = _mm256_fmadd_ps(_mm256_broadcast_ps((const vf*)(const void*)(p + 4)), _mm256_loadu2_m128(g + 4, f + 4), s[r]);
            s[r] = _mm256_fmadd_ps(_mm256_broadcast_ps((const vf*)(const void*)(p + 8)), _mm256_loadu2_m128(g + 8, f + 8), s[r]);
            s[r] = _mm256_fmadd_ps(_mm256_broadcast_ps((const vf*)(const void*)(p + 12)), _mm256_loadu2_m128(g + 12, f + 12), s[r]);
        }
        const vy h = _mm256_hadd_ps(_mm256_hadd_ps(s[0], s[1]), _mm256_hadd_ps(s[2], s[3]));
        const vf up = _mm256_extractf128_ps(h, 1);
        _mm_storeu_ps(out + i, _mm256_castps256_ps128(h));                      /* i .. i + 3 */
        _mm_storeu_ps(out + 29 - i, _mm_shuffle_ps(up, up, 0x1B));              /* 32 - i .. 29 - i */
    }
    /* sample 16: every other number */
    const float* const p = v[16], * const f = a + 32 * 16;
#define EVEN(q, i) _mm_shuffle_ps(_mm_loadu_ps((q) + (i)), _mm_loadu_ps((q) + (i) + 4), 0x88)
    out[16] = sum_4(_mm_fmadd_ps(EVEN(p, 8), EVEN(f, 8), _mm_mul_ps(EVEN(p, 0), EVEN(f, 0))));
#undef EVEN
}
#else
/* Without a fused multiply-add: in double, where a product of two floats is exact. The sum is truncated to 53 bits by the
 * mode and to 24 by the mask: together one truncation to 24. What is missing is the flush of results below 2^-126: when
 * the smallest number of the ring times the smallest of the window is at least 2^-80, all products and sums are
 * multiples of 2^-126. */
typedef double ring_t[2][ROWS][COLUMNS];

static void window_make(window_t* w, const float* from)
{
    for (uint32_t r = 0; r < ROWS; r++)
        for (uint32_t i = 0; i < 32; i++) {
            const double v = from[32 * r + i];
            w->a[r][i] = i & 1 ? v : -v;
            if (r < COLUMNS) w->b[r][31 - i] = -v;
        }
}
static void window_32(const double (*v)[COLUMNS], const window_t* w, uint32_t at, float* out)
{
    const __m128d mask = _mm_castsi128_pd(_mm_set1_epi64x((long long)0xFFFFFFFFE0000000ull));
    const double* const a = w->a[0] + 16 - at, * const b = w->b[0] + 16 - at;
#define FIRST(x, y)     _mm_and_pd(_mm_mul_pd(x, y), mask)
#define STEP(sum, x, y) sum = _mm_and_pd(_mm_add_pd(sum, _mm_mul_pd(x, y)), mask)
    for (uint32_t i = 0; i < 16; i += 4) {
        vf s[4], n[4];
        for (uint32_t r = 0; r < 4; r++) {
            const double* const p = v[i + r], * const f = a + 32 * (i + r), * const g = b + 32 * (i + r);
            __m128d m = _mm_load_pd(p), q = _mm_load_pd(p + 2);
            __m128d x0 = FIRST(m, _mm_loadu_pd(f)), x1 = FIRST(q, _mm_loadu_pd(f + 2)), y0 = FIRST(m, _mm_loadu_pd(g)), y1 = FIRST(q, _mm_loadu_pd(g + 2));
            for (uint32_t k = 4; k < 16; k += 4) {
                m = _mm_load_pd(p + k); q = _mm_load_pd(p + k + 2);
                STEP(x0, m, _mm_loadu_pd(f + k)); STEP(x1, q, _mm_loadu_pd(f + k + 2));
                STEP(y0, m, _mm_loadu_pd(g + k)); STEP(y1, q, _mm_loadu_pd(g + k + 2));
            }
            s[r] = _mm_movelh_ps(_mm_cvtpd_ps(x0), _mm_cvtpd_ps(x1));
            n[r] = _mm_movelh_ps(_mm_cvtpd_ps(y0), _mm_cvtpd_ps(y1));
        }
        const vf up = _mm_hadd_ps(_mm_hadd_ps(n[0], n[1]), _mm_hadd_ps(n[2], n[3]));
        _mm_storeu_ps(out + i, _mm_hadd_ps(_mm_hadd_ps(s[0], s[1]), _mm_hadd_ps(s[2], s[3])));      /* i .. i + 3 */
        _mm_storeu_ps(out + 29 - i, _mm_shuffle_ps(up, up, 0x1B));                                  /* 32 - i .. 29 - i */
    }
    /* sample 16: every other number */
    const double* const p = v[16], * const f = a + 32 * 16;
#define EVEN(q, i) _mm_setr_pd((q)[i], (q)[(i) + 2])
    __m128d x0 = FIRST(EVEN(p, 0), EVEN(f, 0)), x1 = FIRST(EVEN(p, 4), EVEN(f, 4));
    STEP(x0, EVEN(p, 8), EVEN(f, 8)); STEP(x1, EVEN(p, 12), EVEN(f, 12));
    out[16] = sum_4(_mm_movelh_ps(_mm_cvtpd_ps(x0), _mm_cvtpd_ps(x1)));
#undef EVEN
#undef STEP
#undef FIRST
}
INLINE void ring_in(ring_t to, const float (*from)[ROWS][COLUMNS])
{
    for (uint32_t i = 0; i < 2 * ROWS * COLUMNS; i += 2) _mm_store_pd(to[0][0] + i, _mm_cvtps_pd(_mm_castsi128_ps(_mm_loadl_epi64((const vi*)(const void*)(from[0][0] + i)))));
}
/* the exponent of the smallest number but 0 */
static int32_t smallest(const float* v, uint32_t n)
{
    vi least = _mm_set1_epi32(0x7F7FFFFF);
    for (uint32_t i = 0; i < n; i += 4) {
        const vi size = _mm_and_si128(_mm_castps_si128(_mm_loadu_ps(v + i)), _mm_set1_epi32(0x7FFFFFFF));
        least = _mm_min_epi32(least, _mm_or_si128(size, _mm_and_si128(_mm_cmpeq_epi32(size, _mm_setzero_si128()), _mm_set1_epi32(0x7F7FFFFF))));
    }
    least = _mm_min_epi32(least, _mm_shuffle_epi32(least, 0x4E));
    least = _mm_min_epi32(least, _mm_shuffle_epi32(least, 0xB1));
    return (_mm_cvtsi128_si32(least) >> 23) - 127;
}
/* The same for all numbers, one row after the other; v = a half of the ring, w = the window as it is stored. */
NOINLINE void window_32_small(const float* v, const float* w, uint32_t at, float* out)
{
    const vf odd = _mm_castsi128_ps(_mm_setr_epi32(0, (int)0x80000000, 0, (int)0x80000000)), all = _mm_set1_ps(-0.0f);
    for (uint32_t r = 0; r < 16; r++) {
        const float* const p = v + 16 * r, * const f = w + 32 * r + 16 - at, * const g = w + 32 * r + at + 12;
#define PART(k) _mm_loadu_ps(p + (k))
#define BACK(k) _mm_xor_ps(_mm_shuffle_ps(_mm_loadu_ps(g - (k)), _mm_loadu_ps(g - (k)), 0x1B), all)
        vf x = _mm_mul_ps(_mm_xor_ps(PART(0), odd), _mm_loadu_ps(f)), y = _mm_mul_ps(PART(0), BACK(0));
        for (uint32_t k = 4; k < 16; k += 4) {
            x = spu__xfma_rz(_mm_xor_ps(PART(k), odd), _mm_loadu_ps(f + k), x);
            y = spu__xfma_rz(PART(k), BACK(k), y);
        }
        out[r] = sum_4(x);
        out[32 - r] = sum_4(y);
#undef PART
#undef BACK
    }
    const float* const p = v + 16 * 16, * const f = w + 32 * 16 + 16 - at;
#define EVEN(q, i) _mm_setr_ps((q)[i], (q)[(i) + 2], (q)[(i) + 4], (q)[(i) + 6])
    out[16] = sum_4(spu__xfma_rz(EVEN(p, 8), EVEN(f, 8), _mm_mul_ps(EVEN(p, 0), EVEN(f, 0))));
#undef EVEN
}
#endif

/* A channel's granule: 18 x 32 samples from x; half = the last 16 slots, *at = the column of the newest, table = the bank's tables
 * (NULL: numbers next to nothing may be lost). */
static void bank_samples(const float (*x)[BANDS], const float* cosines, const window_t* w, const float* table, float (*half)[ROWS][COLUMNS], uint32_t* column, float* out)
{
    float rows[33][20] ALIGNED, samples[36] ALIGNED;
    transform(x, cosines, rows);
#if WIDE
    float (* const ring)[ROWS][COLUMNS] = half;
    (void)table;
#else
    ring_t ring ALIGNED;
    int fine = 1;
    ring_in(ring, (const float (*)[ROWS][COLUMNS])half);
    if (table) {
        const int32_t e0 = smallest(half[0][0], 2 * ROWS * COLUMNS), e1 = smallest(rows[0], 33 * 20);
        fine = (e0 < e1 ? e0 : e1) + smallest(table, ROWS * 32) >= -80;
    }
#endif
    uint32_t at = *column;
    for (uint32_t t = 0; t < SLOTS; t++, out += 32) {
        at = (at - 1) & 15;
        /* The first 17 results go to the half `odd`, the other 16 to the other half: always the even columns get the first ones. */
        const uint32_t odd = at & 1, even_column = (at + odd) & 15, odd_column = at | 1;
        for (uint32_t i = 0; i < 17; i++) half[odd][i][even_column] = rows[i][t];
        for (uint32_t i = 0; i < 16; i++) half[odd ^ 1][i][odd_column] = rows[17 + i][t];
#if !WIDE
        for (uint32_t i = 0; i < 17; i++) ring[odd][i][even_column] = rows[i][t];
        for (uint32_t i = 0; i < 16; i++) ring[odd ^ 1][i][odd_column] = rows[17 + i][t];
        if (UNLIKELY(!fine)) window_32_small(half[odd ^ 1][0], table, odd_column, samples);
        else
#endif
        window_32((const void*)ring[odd ^ 1], w, odd_column, samples);
        for (uint32_t i = 0; i < 32; i += N) N_STORE(out + i, N_ADD(N_LOAD(samples + i), N_ZERO()));
    }
    *column = at;
}

/* 0xCAF8(r3 -> { state, tables }, r4 -> [channel] where the samples go, r5 -> [channel] the band samples, r6 = channels).
 * The places in r4 move on by what was written. */
static int filter_bank(spu_context* ctx)
{
    const uint32_t bank = ctx->gpr[3]._u32[0], outs = ctx->gpr[4]._u32[0], ins = ctx->gpr[5]._u32[0], channels = ctx->gpr[6]._u32[0];
    const uint32_t sp = ctx->gpr[1]._u32[0], bytes = 4 * SLOTS * BANDS;
    if (channels < 1 || channels > 2 || ((bank | outs | ins) & 3u) || (sp & 15u) || sp > 0x40000u - 32u || sp < STACK) return 0;
    if (bank > 0x3FFF8u || outs > 0x3FFF8u || ins > 0x3FFF8u) return 0;
    const uint32_t state = ls_u32(ctx, bank), tables = ls_u32(ctx, bank + 4);
    if (((state | tables) & 15u) || state > 0x40000u - V_AT - 16 || tables > 0x40000u - W_COSINES - 128) return 0;
    uint32_t in[2], out[2];
    for (uint32_t ch = 0; ch < channels; ch++) {
        in[ch] = ls_u32(ctx, ins + 4 * ch); out[ch] = ls_u32(ctx, outs + 4 * ch);
        if (((in[ch] | out[ch]) & 15u) || in[ch] > 0x40000u - bytes || out[ch] > 0x40000u - bytes) return 0;
        if (!apart(out[ch], bytes, state, V_AT + 16) || !apart(out[ch], bytes, tables, W_COSINES + 128) || !apart(out[ch], bytes, sp - STACK, STACK + 32)) return 0;
        if (!apart(out[ch], bytes, bank, 8) || !apart(out[ch], bytes, outs, 8) || !apart(out[ch], bytes, ins, 8)) return 0;
    }
    if (channels == 2 && (!apart(out[0], bytes, out[1], bytes) || !apart(out[0], bytes, in[1], bytes) || !apart(out[1], bytes, in[0], bytes))) return 0;

    float table[ROWS * 32 + 32] ALIGNED, x[2][SLOTS][BANDS] ALIGNED, half[2][2][ROWS][COLUMNS] ALIGNED;
    from_ls(table, ctx, tables, ROWS * 32 + 32);
    table[ROWS * 32 + 31] = 0.0f;                       /* not one of the bank's numbers */
    uint32_t most = largest(table, ROWS * 32 + 32);
    for (uint32_t ch = 0; ch < channels; ch++) {
        from_ls(x[ch][0], ctx, in[ch], SLOTS * BANDS);
        const uint32_t v = state + V_FIRST + V_CHANNEL * ch;
        from_ls(half[ch][0][0], ctx, v, ROWS * COLUMNS);
        from_ls(half[ch][1][0], ctx, v + V_HALF, ROWS * COLUMNS);
        const uint32_t p = largest(x[ch][0], SLOTS * BANDS), q = largest(half[ch][0][0], 2 * ROWS * COLUMNS);
        most = most > p ? most : p; most = most > q ? most : q;
    }
    if (most > TOO_LARGE) return 0;

    window_t window;
    window_make(&window, table);
    const uint32_t first = ls_u32(ctx, state + V_AT);
    for (uint32_t ch = 0; ch < channels; ch++) {
        float samples[SLOTS * 32] ALIGNED;
        uint32_t at = first;
        bank_samples((const float (*)[BANDS])x[ch], table + ROWS * 32, &window, table, half[ch], &at, samples);
        to_ls(ctx, out[ch], samples, SLOTS * 32);
        const uint32_t v = state + V_FIRST + V_CHANNEL * ch;
        to_ls(ctx, v, half[ch][0][0], ROWS * COLUMNS);
        to_ls(ctx, v + V_HALF, half[ch][1][0], ROWS * COLUMNS);
        ls_put32(ctx, outs + 4 * ch, out[ch] + bytes);
    }
    ls_put32(ctx, state + V_AT, (first - SLOTS) & 15);
    spu_ls_write128(ctx, sp + 16, ctx->gpr[0]);         /* where the original keeps the way back: stays there after the job */
    if (g_spu_jobrec_mode) spu_native_dead_ls(sp - STACK, sp);
    return 1;
}

/* 0xD880: the resampler, see sound_mix.h */
enum { FACTORS = 0x1A7B0 };     /* 256 x 4 floats */
static int resample_204(spu_context* ctx) { return resample(ctx, FACTORS); }

SPU_NATIVE(jobmod_44377568bd76_e80, 0xA1E8, lines_of_bits)
SPU_NATIVE(jobmod_44377568bd76_e80, 0x9BE0, hybrid)
SPU_NATIVE(jobmod_44377568bd76_e80, 0xCAF8, filter_bank)
SPU_NATIVE(jobmod_44377568bd76_e80, 0xD880, resample_204)

/* ------------------------------------------------------------------------------------------------------------------ */
/* The whole job: a frame                                                                                              */
/* ------------------------------------------------------------------------------------------------------------------ */
enum {
    IMAGE = 97136,                  /* the module's bytes from 0x4000 on */
    TABLES = 0x14E00,               /* the decoder's */
    T_RATES = 0x18FA0,              /* [4 * version + rate] samples a second */
    T_KBITS = 0x18F20,              /* [15 * (not version 1) + number] */
    T_FIRST = 0x19AB0,              /* [number] the bits of a scale factor: the upper bands', and from + 0x10 on the lower ones' */
    T_REGIONS = 0x19AD0,            /* [37 * rate + band] the band's first line, 16 bits */
    FRAME = 1152,                   /* samples */
    FRAME_MOST = 1792 + 6,          /* bytes */
    KEPT_BYTES = 512,               /* of the frames before, for data that begins there */
    /* a voice's work area */
    A_DECODER = 2304,               /* before it: samples decoded and not played, 16 bits each */
    A_BYTES = 9856,                 /* the overlap, the bank's slots (two channels, one in use), what is kept, the bank's column */
    A_KEPT = 9216
};

/* the module's tables as the loops want them; made once */
typedef struct decoder_tables {
    int      state;                 /* 1 = being made, 2 = there */
    float    cosines[32] ALIGNED;
    window_t window;
    hybrid_t hybrid;
    float    take[8], keep[8];
} decoder_tables;
static decoder_tables g_tables ALIGNED;

static const decoder_tables* tables_of(const uint8_t* m)
{
    decoder_tables* const k = &g_tables;
    int now = __atomic_load_n(&k->state, __ATOMIC_ACQUIRE);
    if (LIKELY(now == 2)) return k;
    if (!now && __atomic_compare_exchange_n(&k->state, &now, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        float bank[ROWS * 32 + 32] ALIGNED;
        floats_in(bank, m + TABLES, ROWS * 32 + 32);
        window_make(&k->window, bank);
        memcpy(k->cosines, bank + ROWS * 32, sizeof k->cosines);
        hybrid_tables(&k->hybrid, m + TABLES);
        floats_in(k->take, m + TABLES + K_ACROSS, 16);
        __atomic_store_n(&k->state, 2, __ATOMIC_RELEASE);
        return k;
    }
    while (__atomic_load_n(&k->state, __ATOMIC_ACQUIRE) != 2) _mm_pause();
    return k;
}
_Static_assert(offsetof(decoder_tables, keep) == offsetof(decoder_tables, take) + 32, "one after the other in the module, too");

/* A voice's decoder; numbers in the host's byte order */
typedef struct decoder_t {
    float    over[LINES][BANDS] ALIGNED;
    float    half[2][ROWS][COLUMNS] ALIGNED;
    uint32_t column, kept;                          /* kept = how many of the bytes before a frame's are known to be right */
    uint8_t  data[KEPT_BYTES + FRAME_MOST + 0x1000];    /* those, then a frame's; no code ends more than 0x1000 behind */
} decoder_t;

typedef struct bits_t { const uint8_t* p; uint32_t at; } bits_t;
INLINE uint32_t take_bits(bits_t* b, uint32_t n) { const uint64_t v = bits_at(b->p, b->at); b->at += n; return n ? (uint32_t)(v >> (64 - n)) : 0; }

/* the trees of the 32 books */
INLINE uint32_t tree_of(uint32_t which)
{
    static const uint16_t at[16] = { 10560, 10562, 10576, 10610, 10560, 10644, 10706, 10768, 10910, 11052, 11194, 11448, 11702, 11956, 10560, 12978 };
    return TABLES + (which < 16 ? at[which] : which < 24 ? 14000u : 15022u);
}
/* what the frame says about a granule -> 0 = not a granule */
static int granule_read(const uint8_t* m, bits_t* b, uint32_t rate, granule_t* g)
{
    g->bits = take_bits(b, 12);
    g->pairs = take_bits(b, 9);
    g->gain = take_bits(b, 8);
    g->squeeze = take_bits(b, 4);
    const uint32_t other = take_bits(b, 1);
    uint32_t books[3] = { 0, 0, 0 }, less[3] = { 0, 0, 0 };
    if (g->pairs > LINES_ALL / 2) return 0;
    if (other) {
        g->block = take_bits(b, 2);
        g->mixed = take_bits(b, 1);
        books[0] = take_bits(b, 5); books[1] = take_bits(b, 5);
        for (uint32_t i = 0; i < 3; i++) less[i] = take_bits(b, 3);
        if (!g->block) return 0;
        g->region[0] = 18; g->region[1] = LINES_ALL / 2;
    } else {
        g->block = g->mixed = 0;
        for (uint32_t i = 0; i < 3; i++) books[i] = take_bits(b, 5);
        const uint32_t first = 37 * rate + take_bits(b, 4), second = first + take_bits(b, 3) + 2;
#define LINE(band) (((uint32_t)m[T_REGIONS + 2 * (band)] << 8 | m[T_REGIONS + 2 * (band) + 1]) / 2)
        g->region[0] = LINE(first + 1); g->region[1] = LINE(second);
#undef LINE
    }
    g->more = take_bits(b, 1);
    g->shift = take_bits(b, 1) + 1;
    g->quads = take_bits(b, 1);
    g->powers = TABLES + 4540 + 1024 - 4 * g->gain;
    for (uint32_t i = 0; i < 3; i++) {
        g->window[i] = g->powers + 32 * less[i];
        g->extra[i] = g32(m + T_BOOKS + 8 * books[i]);
        g->tree[i] = tree_of(books[i]);
    }
    const uint32_t whole = 1 - g->mixed;
    g->count = whole ? 0x19130 + 39 * rate : 0x18FD0 + 38 * rate;
    g->place = whole ? 0x19540 + 78 * rate : 0x19290 + 76 * rate;
    g->windows = whole ? 0x19830 : 0x19800;
    return 1;
}
/* same: bit 3 - i = part i is the granule's before. The factors stay in f from granule to granule. */
static void factors_read(const uint8_t* m, bits_t* b, const granule_t* g, uint32_t same, uint32_t f[64])
{
    const uint32_t low = m[T_FIRST + 16 + g->squeeze], high = m[T_FIRST + g->squeeze];
    if (g->block == 2) {
        uint32_t n = g->mixed ? 17 : 18;
        for (uint32_t i = 0; i < n; i++) f[i] = take_bits(b, low);
        for (uint32_t i = 0; i < 18; i++) f[n++] = take_bits(b, high);
        f[n] = f[n + 1] = f[n + 2] = 0;
        return;
    }
    static const uint8_t part[5] = { 0, 6, 11, 16, 21 };
    for (uint32_t k = 0; k < 4; k++)
        if (!(same & 8u >> k)) for (uint32_t i = part[k]; i < part[k + 1]; i++) f[i] = take_bits(b, k < 2 ? low : high);
    f[21] = 0;
}
/* neighbouring subbands of a long block: the last eight lines of one and the first of the next, mirrored */
static void across(float (*x)[BANDS], const decoder_tables* k, uint32_t bands)
{
    for (uint32_t i = 0; i < 8; i++) {
        float* const lower = x[17 - i], * const upper = x[i] + 1;
        const vn take = N_ALL(k->take[i]), keep = N_ALL(k->keep[i]);
        uint32_t b = 0;
        for (; b + N < bands; b += N) {
            const vn p = N_LOAD(lower + b), q = N_LOAD(upper + b);
            N_STORE(lower + b, N_SUB(N_MUL(p, keep), N_MUL(q, take)));
            N_STORE(upper + b, N_ADD(N_MUL(q, keep), N_MUL(p, take)));
        }
        for (; b + 1 < bands; b++) {
            const float p = lower[b], q = upper[b];
            lower[b] = p * k->keep[i] - q * k->take[i];
            upper[b] = q * k->keep[i] + p * k->take[i];
        }
    }
}
INLINE int all_zero(const float* v, uint32_t n) { return !largest(v, n); }

/* One frame of `bytes` bytes -> FRAME samples; 0 = nothing for this decoder (other formats, two channels, something broken) */
static int frame_decode(const uint8_t* m, decoder_t* d, const uint8_t* from, uint32_t bytes, float* out)
{
    const decoder_tables* const k = tables_of(m);
    if (bytes < 40) return 0;
    const uint32_t head = g32(from), number = head >> 12 & 15, rate = head >> 10 & 3, before = head >> 16 & 1 ? 4 : 6;
    if (head >> 17 != 0xFFFBu >> 1 || number == 15 || !number || rate == 3 || (head >> 6 & 3) != 3) return 0;
    const uint32_t size = g32(m + T_KBITS + 4 * number) * 1000u * 144u / g32(m + T_RATES + 4 * (4 + rate)) + (head >> 9 & 1);
    enum { SIDE = 17 };
    if (size > bytes || size < before + SIDE || size > FRAME_MOST) return 0;

    uint8_t side[SIDE + 8];
    memcpy(side, from + before, SIDE);
    memset(side + SIDE, 0, 8);
    bits_t b = { side, 0 };
    const uint32_t earlier = take_bits(&b, 9), length = size - before - SIDE;
    take_bits(&b, 5);
    const uint32_t same = take_bits(&b, 4);
    granule_t g[2];
    if (!granule_read(m, &b, rate, &g[0]) || !granule_read(m, &b, rate, &g[1])) return 0;
    if (((g[0].bits + g[1].bits + 7) >> 3) > earlier + size - before) return 0;     /* (the original counts the header twice) */
    memcpy(d->data + KEPT_BYTES, from + before + SIDE, length);
    memset(d->data + KEPT_BYTES + length, 0, 8);

    band_t band;
    band.m = m; band.low = 0x14000; band.high = 0x4000 + IMAGE - 4; band.exact = 0;
    uint32_t factors[64] = { 0 };
    const uint8_t* const data = d->data + KEPT_BYTES - earlier;
    int32_t at = 0;
    for (uint32_t i = 0; i < 2; i++, out += SLOTS * BANDS) {
        float lines[LINES_ALL + 64] ALIGNED, x[LINES][BANDS] ALIGNED, y[LINES][BANDS] ALIGNED;
        b.p = data; b.at = (uint32_t)at;
        const int32_t end = at + (int32_t)g[i].bits;
        factors_read(m, &b, &g[i], i ? same : 0, factors);
        band.scale = factors;
        if (g[i].block == 2) memset(lines, 0, sizeof lines);
        if (!read_lines(&band, &g[i], TABLES, rate, data, b.at, end, lines, &at)) return 0;
        if (at < 0 || at > 8 * (KEPT_BYTES + FRAME_MOST)) return 0;
        const int32_t bands = (int32_t)g[i].bands;
        if (bands > 32) return 0;
        const int quiet = bands <= 0 && !g[i].mixed;
        if (quiet && all_zero(d->over[0], LINES * BANDS)) memset(y, 0, sizeof y);
        else {
            if (!quiet) rows_of_bands(x, (const uint8_t*)lines, (uint32_t)(bands < 2 ? 2 : bands), 0);
            if (g[i].block != 2) across(x, k, bands < 0 ? 0 : (uint32_t)bands);
            else if (g[i].mixed) across(x, k, 2);
            band_samples((const float (*)[BANDS])x, d->over, &k->hybrid, g[i].block, g[i].mixed, bands, y);
        }
        if (all_zero(y[0], SLOTS * BANDS) && all_zero(d->half[0][0], 2 * ROWS * COLUMNS)) {
            memset(out, 0, 4 * SLOTS * BANDS);
            d->column = (d->column - SLOTS) & 15;
        } else bank_samples((const float (*)[BANDS])y, k->cosines, &k->window, NULL, d->half, &d->column, out);
    }
    memmove(d->data, d->data + length, KEPT_BYTES);
    d->kept = earlier + length > KEPT_BYTES ? KEPT_BYTES : earlier + length;
    return largest(d->over[0], LINES * BANDS) < TOO_LARGE && largest(d->half[0][0], 2 * ROWS * COLUMNS) < TOO_LARGE;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The whole job: the voice                                                                                            */
/* ------------------------------------------------------------------------------------------------------------------ */
/* states: 0 address, bytes, the loop's first byte, its length, 0x10 the next byte, the last one's end, bytes of a frame, samples in front
 * that do not count, 0x20 length in samples (0 = all), samples still to leave out in front and at the end, channels, 0x30 ended (1 = played
 * to the end, 2 = no more frames), samples needed, made, calls, 0x40 two places in local store, pitch, fraction, 0x50 samples kept
 * before the first one and for the next call, 0x58 these, 0x70 (2) samples taken from what is kept, to be decoded, 0x80 samples too many,
 * kept, of them used, where, 0x90 the decoder's address */
enum { MP3_ENVELOPE = 0xA0, MP3_GAIN = 0x110, SAMPLES_MOST = 4 * SJ_FRAMES + 2, ROOM_THERE = FRAME + FRAME / 2 /* the original's buffer */ };

typedef struct mp3_out {            /* written when the job is done */
    int      decoded;
    uint32_t decoder_ea, cache_ea, n;               /* n samples to keep */
    int      fresh;                                 /* the decoder began in this call */
    int      seam;                                  /* the original has some of this call's samples wrong */
    decoder_t d;
    uint8_t  cache[A_DECODER + 128];
} mp3_out;

static void mp3_setup(const sj_job* j, sj_voice* v, const uint8_t* p, uint8_t* s)
{
    if (p) {
        const uint32_t ea = g32(p), bytes = g32(p + 4), loop = g32(p + 8), loops = g32(p + 12), frame = g32(p + 16), front = g32(p + 20), length = g32(p + 24), channels = g32(p + 28);
        const uint32_t wrong = !ea || (ea & 15u) ? 0 : !frame ? 4 : channels - 1 > 1 ? 7 : ~0u;
        if (wrong != ~0u) { v->status |= SJ_NO_SOURCE; sj_wrong(v, 0x1CB8F, 1, wrong); return; }
        if (v->flags & SJ_START) {
            const uint32_t frames = bytes / frame, work = g32(v->par + 8);
            p32(s, ea); p32(s + 4, bytes); p32(s + 8, loop); p32(s + 12, loops);
            p32(s + 0x10, 0); p32(s + 0x14, frames * frame); p32(s + 0x18, frame); p32(s + 0x1C, front);
            p32(s + 0x20, length); p32(s + 0x24, front); p32(s + 0x28, length ? frames * FRAME - (length + front) : 0); p32(s + 0x2C, channels);
            p32(s + 0x30, 0);
            p32(s + 0x50, 3); p32(s + 0x54, 3);
            p32(s + 0x84, 0); p32(s + 0x88, 0); p32(s + 0x8C, work);
            p32(s + 0x90, work + A_DECODER * channels);
        } else p32(s, ea);
        if ((int32_t)loop > (int32_t)bytes || loop + loops > bytes) sj_wrong(v, 0x1CB8F, 1, loop + loops > bytes ? 3 : 2);
    }
    const float upto = m_mad((float)j->frames, gf(s + 0x48), gf(s + 0x4C));
    const int need = (int)upto, left = (int)(g32(s + 0x84) - g32(s + 0x88)), kept = left > need ? need : left, ended = g32(s + 0x30) & 2u;
    p32(s + 0x38, j->frames);
    p32(s + 0x54, upto - (float)need > 0.0f ? 4 : 3);
    p32(s + 0x34, (uint32_t)need);
    p32(s + 0x78, (uint32_t)kept);
    p32(s + 0x7C, ended ? 0 : (uint32_t)(need - kept));
    if (ended && left <= 0) { v->status &= ~(uint32_t)SJ_ON; p32(s + 0x30, g32(s + 0x30) | 1u); }
}

/* The address of the voice's next frame; the samples of it that do not count are added to front and back. 0 = there is none. */
static uint32_t next_frame(uint8_t* s, uint32_t* front, uint32_t* back)
{
    const uint32_t frame = g32(s + 0x18), end = g32(s + 0x14);
    uint32_t at = g32(s + 0x10);
    for (uint32_t turns = 0; (int32_t)(end - at) <= 0; turns++) {
        if (!g32(s + 12) || turns) { p32(s + 0x30, g32(s + 0x30) | 2u); return 0; }
        at = g32(s + 8);
        p32(s + 0x24, g32(s + 0x1C));
        p32(s + 0x28, g32(s + 0x20) ? g32(s + 4) / frame * FRAME - (g32(s + 0x20) + g32(s + 0x1C)) : 0);
    }
    const uint32_t ea = g32(s) + at;
    at += frame;
    p32(s + 0x10, at);
    const uint32_t less = g32(s + 0x24) > FRAME ? FRAME : g32(s + 0x24), rest = g32(s + 0x28);
    *front += less;
    p32(s + 0x24, g32(s + 0x24) - less);
    if (rest) {                                                 /* the end: the last frames are left out, or a part of one */
        const uint32_t frames = (end - at) / frame;
        if ((int32_t)((rest + FRAME - 1) / FRAME) > (int32_t)frames) {
            const uint32_t now = rest - frames * FRAME;
            *back += now;
            p32(s + 0x28, rest - now);
        }
    }
    return ea;
}

/* the voice's samples at its pitch into y; heard = 0: they are decoded (the next call builds on them) and not brought to the pitch */
static int mp3_sound(sj_job* j, sj_voice* v, uint8_t* s, mp3_out* o, float* y, int heard)
{
    const uint32_t need = g32(s + 0x34), kept = g32(s + 0x78), wanted = g32(s + 0x7C), used = g32(s + 0x88);
    const uint32_t frame = g32(s + 0x18), cache = g32(s + 0x8C), decoder = g32(s + 0x90);
    const float pitch = gf(s + 0x48), place = gf(s + 0x4C);
    if (!g32(s) || g32(s + 0x2C) != 1 || !frame || g32(s + 0x14) % frame || g32(s + 0x10) % frame || (int32_t)g32(s + 0x14) < 0) return sj_no(v->nj, SJ_NO_STREAM, g32(s + 0x2C), frame);
    if (need > SAMPLES_MOST || kept > need || wanted > need || used + kept > FRAME || !(pitch >= 0.0f && pitch <= 4.0f && place >= 0.0f && place < 1.0f)) return sj_no(v->nj, SJ_NO_PLACE, need, kept);
    if (g32(v->par + 8) != cache || decoder != cache + A_DECODER) return sj_no(v->nj, SJ_NO_ROOM, cache, decoder);
    float room[8 + SAMPLES_MOST + 2 * FRAME + 32] ALIGNED;
    float* const x = room + 8;
    memset(room, 0, 8 * 4);
    memset(x + kept, 0, 4 * (need - kept + 8));

    p32(s + 0x80, 0);
    if (kept) {
        /* the resampler looks at one more now and then; a recording does not always have it */
        uint32_t n = kept + (g32(s + 0x84) - used > kept);
        const uint8_t* from = j->nj->read(j->nj, cache + 2 * used, 2 * n);
        if (!from && n > kept) from = j->nj->read(j->nj, cache + 2 * used, 2 * --n);
        if (!from) return sj_no(v->nj, SJ_NO_INPUT, cache + 2 * used, 2 * n);
        const vi turn = _mm_setr_epi8(-1, -1, 1, 0, -1, -1, 3, 2, -1, -1, 5, 4, -1, -1, 7, 6);
        uint32_t i = 0;
        for (; i + 4 <= n; i += 4) _mm_storeu_ps(x + i, _mm_mul_ps(_mm_cvtepi32_ps(_mm_shuffle_epi8(_mm_loadl_epi64((const vi*)(const void*)(from + 2 * i)), turn)), _mm_set1_ps(0x1p-31f)));
        for (; i < n; i++) x[i] = (float)(int16_t)(from[2 * i] << 8 | from[2 * i + 1]) * 0x1p-15f;
        p32(s + 0x88, used + kept);
    }
    uint32_t got = 0;
    if (wanted) {
        decoder_t* const d = &o->d;
        o->fresh = (v->flags & SJ_START) != 0;
        if (o->fresh) {
            memset(d->over, 0, sizeof d->over);
            memset(d->half, 0, sizeof d->half);
            memset(d->data, 0, KEPT_BYTES);
            d->column = d->kept = 0;
        } else {
            const uint8_t* const from = j->nj->read(j->nj, decoder, A_BYTES);
            if (!from) return sj_no(v->nj, SJ_NO_INPUT, decoder, A_BYTES);
            rows_of_bands(d->over, from, BANDS, 1);
            floats_in(d->half[0][0], from + V_FIRST, ROWS * COLUMNS);
            floats_in(d->half[1][0], from + V_FIRST + V_HALF, ROWS * COLUMNS);
            memcpy(d->data, from + A_KEPT, KEPT_BYTES);
            d->column = g32(from + V_AT) & 15u;
            d->kept = KEPT_BYTES;
        }
        uint32_t place_there = 0;                                                       /* where the original is in its buffer */
        for (uint32_t turns = 0; got <= wanted; turns++) {
            uint32_t front = 0, back = 0;
            if (turns > 64) return sj_no(v->nj, SJ_NO_STREAM, turns, wanted);                           /* a loop without a sample */
            const uint32_t ea = next_frame(s, &front, &back);
            if (!ea) break;
            if (back == FRAME) continue;
            const uint8_t* const from = j->nj->read(j->nj, ea, frame);
            if (!from || front + back > FRAME) return sj_no(v->nj, SJ_NO_INPUT, ea, frame);
            float* const to = x + kept + got;
            if (!frame_decode(j->image - 0x4000, d, from, frame, to)) return sj_no(v->nj, SJ_NO_STREAM, ea, frame);
            const uint32_t n = FRAME - front - back;
            if ((place_there & 3u) || place_there + FRAME > ROOM_THERE) o->seam = 1;    /* it writes from the last multiple of four on */
            if (front && n) {
                memmove(to, to + front, 4 * n);
                const uint32_t gap = (0u - n) & 3u;                 /* it moves them to the next one, and its first sample as far */
                if (gap && got) o->seam = 1;
                place_there += gap;
            }
            place_there += n;
            got += n;
        }
        if (o->seam) { j->rough[0].at = 0x58; j->rough[0].n = 16; }
        o->decoded = 1;
        o->decoder_ea = decoder;
        memset(x + kept + got, 0, 4 * ((got < wanted ? wanted - got : 0) + 8));
        if (got > wanted) {
            /* what was decoded and is not needed yet */
            const uint32_t n = got - wanted;
            if (n > FRAME) return sj_no(v->nj, SJ_NO_PLACE, n, FRAME);
            const float* const from = x + kept + wanted;
            const vi turn = _mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14);
#define WHOLE(i) _mm_cvttps_epi32(_mm_mul_ps(_mm_max_ps(_mm_min_ps(_mm_loadu_ps(from + (i)), _mm_set1_ps(0x1.fffffep-1f)), _mm_set1_ps(-1.0f)), _mm_set1_ps(32768.0f)))
            for (uint32_t i = 0; i < n; i += 8) _mm_storeu_si128((vi*)(void*)(o->cache + 2 * i), _mm_shuffle_epi8(_mm_packs_epi32(WHOLE(i), WHOLE(i + 4)), turn));
#undef WHOLE
            o->n = n; o->cache_ea = cache;
            p32(s + 0x80, n); p32(s + 0x84, n); p32(s + 0x88, 0);
        }
    }
    p32(s + 0x3C, g32(s + 0x3C) + 1);
    p32(s + 0x44, 0);
    if (wanted) p32(s + 0x40, 0);

    const uint32_t total = kept + wanted, back = g32(s + 0x50), next = g32(s + 0x54);
    if (!total) { memset(y, 0, 4 * j->frames); return 1; }
    if (back - 3 > 1) return sj_no(v->nj, SJ_NO_PLACE, back, next);
    for (uint32_t i = 0; i < back; i++) x[(int)i - (int)back] = gf(s + 0x58 + 4 * i);
    for (uint32_t i = 0; i < next; i++) pf(s + 0x58 + 4 * i, x[(int)need - (int)next + (int)i]);
    const float upto = m_mad((float)j->frames, pitch, place);
    pf(s + 0x4C, heard ? resample_run((const uint8_t*)(x - back), sj_table(j, FACTORS), (uint8_t*)y, j->frames, pitch, place, 0) : upto - (float)(int)upto);
    p32(s + 0x50, next);
    return 1;
}

static int run_mp3(sj_job* j)
{
    sj_voice* const v = &j->v[0];
    mp3_out* const o = j->own;
    o->decoded = 0; o->n = 0; o->seam = 0;
    if (j->n != 1 || j->frames > 256 || g32(v->state + 0x1C) < A_DECODER + A_BYTES || (v->port[1].channels && v->port[1].channels != 1)) return sj_no(j->nj, SJ_NO_ROOM, j->frames, g32(v->state + 0x1C));
    if (!sj_rests(v)) {
        const uint8_t* const pitch = sj_changed(v, 0x1017A7D, 0x24);
        if (pitch) {
            sj_range(v, 0x1017A7D, 0, gf(pitch), -16.0f, 16.0f);
            if (!(v->status & SJ_BAD)) { const float x = gf(pitch) > 4.0f ? 4.0f : gf(pitch); pf(v->S + 0x48, 0.0f > x ? 0.0f : x); }
        }
        const uint8_t* const source = sj_changed(v, 0x1CB8F, 0);
        if (source && (v->flags & SJ_START) && g32(source + 28) == 2) return sj_no(j->nj, SJ_NO_CHANNELS, 2, 0);
        mp3_setup(j, v, source, v->S);
        if (!envelope_setup(j, v, sj_changed(v, 0x2016F1E, 0x28), MP3_ENVELOPE, 0x70)) return 0;
        if (v->port[1].channels) gain_setup(j, v, 0x3013A27, sj_changed(v, 0x3013A27, 0x6C), MP3_GAIN);
    }
    if (!sj_settle(j)) return 1;
    float y[SJ_FRAMES + 16] ALIGNED;
    uint8_t* const gain = v->S + MP3_GAIN;
    const int shut = envelope_shut(v->S + MP3_ENVELOPE), heard = !shut && v->port[1].channels && gain_heard(gain, gain + 4, v->port[1].to[0]);
    if (!mp3_sound(j, v, v->S, o, y, heard)) return 0;
    if (!heard) memset(y, 0, 4 * j->frames);
    envelope_sound(v->S + MP3_ENVELOPE, y, y, j->frames);
    if (v->port[1].channels) gain_sound(j, gain, gain + 4, v->port[1].to[0], heard ? y : NULL);
    return 1;
}
/* the decoder and the samples left over */
static void close_mp3(sj_job* j)
{
    const mp3_out* const o = j->own;
    wws_njob* const nj = j->nj;
    if (o->decoded) {
        const decoder_t* const d = &o->d;
        uint8_t all[A_BYTES] ALIGNED, kind[A_BYTES];
        /* what is in use: the rest is the second channel's and nobody's */
        static const uint16_t part[][2] = { { 0, LINE_BYTES }, { V_FIRST, 4 * ROWS * COLUMNS }, { V_FIRST + V_HALF, 4 * ROWS * COLUMNS }, { A_KEPT, KEPT_BYTES + 4 } };
        if (j->checked) {
            const uint8_t* const was = o->fresh ? NULL : nj->read(nj, o->decoder_ea, A_BYTES);
            if (was) memcpy(all, was, A_BYTES); else memset(all, 0, A_BYTES);
        }
        bands_of_rows(all, (const float (*)[BANDS])d->over);
        floats_out(all + V_FIRST, d->half[0][0], ROWS * COLUMNS);
        floats_out(all + V_FIRST + V_HALF, d->half[1][0], ROWS * COLUMNS);
        memcpy(all + A_KEPT, d->data, KEPT_BYTES);
        p32(all + V_AT, d->column);
        if (j->checked) {
            memset(kind, 1, sizeof kind);
            for (uint32_t i = 0; i < 3; i++) memset(kind + part[i][0], WWS_DC_FLOAT, part[i][1]);
            memset(kind + A_KEPT + KEPT_BYTES - d->kept, 0, d->kept + 4);
            nj->put(nj, o->decoder_ea, all, A_BYTES, kind);
        } else for (uint32_t i = 0; i < 4; i++) nj->put(nj, o->decoder_ea + part[i][0], all + part[i][0], part[i][1], NULL);
    }
    if (o->n) {
        const uint32_t bytes = (2 * o->n + 127) & ~127u;
        uint8_t kind[A_DECODER + 128];
        memset(kind, o->n > 16 && !o->seam ? WWS_DC_HALF : 1, 2 * o->n);
        memset(kind + 2 * o->n, 1, sizeof kind - 2 * o->n);
        nj->put(nj, o->cache_ea, o->cache, j->checked ? bytes : 2 * o->n, j->checked ? kind : NULL);
    }
}

/* what the states are, for the checks */
#define FLOATS(from, to) [from ... (to) - 1] = WWS_DC_FLOAT
static const uint8_t k_mp3_kinds[0x1000] = { FLOATS(0x48, 0x50), FLOATS(0x58, 0x68), FLOATS(MP3_ENVELOPE + 0x10, MP3_ENVELOPE + 0x30), FLOATS(MP3_GAIN, MP3_GAIN + 8) };
static const sj_plugin k_play_mp3 = { 0x14A30, 0x43A0, 0x4578, run_mp3, k_mp3_kinds, 0, 0, close_mp3 };
static int run(wws_njob* nj)
{
    static const sj_plugin* const plugins[] = { &k_play_mp3 };
    mp3_out own;
    return sj_run(nj, plugins, 1, IMAGE, &own);
}

SOUND_JOB(jobmod_44377568bd76_e80, "sound MP3 voices", run)
