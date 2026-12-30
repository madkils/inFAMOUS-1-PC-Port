/* jobmod_cbe85abb417c.c -- the MP3 decoder job: one frame of music or speech (entry 0x16058, module base 0x4000).
 *
 * WHAT THE JOB DOES
 * The game's streams (music, radio, dialogue) are MPEG audio layer 3. One job decodes one frame: 1152 samples for one or
 * two channels, written as floats. The decoder's state (0xB110 bytes: header, bit reservoir, spectra, the two overlap
 * memories) comes in by DMA and goes back whole.
 *
 *   1. Read the header and the side information, copy the frame's data into the bit reservoir (0xE350, 0x5960).
 *   2. For each of the two granules (576 samples a channel):
 *        scale factors (0xD2C8), Huffman codes -> 576 whole numbers (0x60C0),
 *        x = sign * |n|^(4/3) * 2^(a quarter of the band's gain) (0xC908),
 *        joint stereo: sum and difference back to left and right (0xF678), short blocks put in order (0x10278),
 *        aliasing between neighbouring bands (0x104E8), 32 inverse transforms of 18 values with overlap (0x90D8),
 *        and the filter bank: 18 times 32 band samples -> 32 output samples (0x14FC0), a 32 point cosine transform and
 *        a 512 tap window over the last 16 of them.
 *   3. The state and the samples are sent (0x162C4).
 *
 * WHAT THIS FILE REPLACES
 *   0xB2A0  step 2, about 95 % of the job.
 *   0x57F0, 0x5960  the frame's bytes into a ring, and from there into the reservoir: five sixths of the rest.
 *
 * Not taken over: output as separate channels (0x14780), a sum of both channels, output at a half or a quarter of the
 * rate; none of the recorded jobs has any: 0xB2A0 declines. Inside of a job, rare kinds of frames (mixed blocks, intensity
 * stereo, scale factors of short blocks and of MPEG-2) run the translated function of that step, called from here.
 *
 * HOW IT IS FASTER
 *   - The bits are read once per pair of values, 57 at a time; a code is looked up by 8 bits, not by 4.
 *   - |n|^(4/3) and the gains are tables, made once with the original's own approximation (its bits, not exact powers).
 *   - The spectrum stays in host memory between the steps; local store gets what the original leaves there at the end.
 *   - Transforms run on four bands (or four time slots) at once; the original works on one number at a time.
 *
 * NUMBERS
 * SPU floats: round toward zero, no denormals, no infinity, zero is always +0. The SPU threads run the host's SSE that
 * way too, except for numbers from 2^128 on and for the sign of a zero. Nothing gets near 2^128: a spectral value is
 * below 2^33 by its format, and the state that comes in is checked. Signs of zeros are put right (plus_zero) where bits
 * are stored or a sign is flipped. The SPU's double precision rounds to nearest: those steps run in functions of
 * their own between nearest() and as_spu().
 */
#if defined(__AVX__) && !defined(__FMA__)
#define SPU_XFMA_AVX1 1         /* the fused multiply-add as one 256-bit double operation (same bits) */
#endif
#include "native.h"

void spu_indirect_branch(spu_context* ctx);

#define LIKELY(x)   __builtin_expect(!!(x), 1)
#define UNLIKELY(x) __builtin_expect(!!(x), 0)
#define INLINE      static inline __attribute__((always_inline))
#define COLD        static __attribute__((noinline, cold))
#define NOINLINE    static __attribute__((noinline))
#define ALIGNED     __attribute__((aligned(16)))
#define FENCE()     __asm__ volatile("" : : : "memory")

typedef __m128  vf;
typedef __m128i vi;
typedef __m128d vd;

/* ------------------------------------------------------------------------------------------------------------------ */
/* Local store                                                                                                         */
/* ------------------------------------------------------------------------------------------------------------------ */
enum {
    /* constants of the module */
    T_BANDS      = 0x1C120,     /* first line of each band: [version][rate] { long[23], short[14] } words, 148 bytes each */
    T_LONG       = 0,
    T_SHORT      = 92,
    T_HUFFMAN    = 0x168C0,     /* 34 x { extra bits, tree } */
    T_PREEMPHASIS= 0x1C960,     /* words: what "pre" adds to each long band's scale factor */
    T_FACTOR_BITS= 0x1C9C0,     /* [2][16] words: bits of a scale factor, by the granule's setting */
    T_FACTOR_SETS= 0x1CA40,     /* 0, 6, 11, 16, 21: the four groups of bands that share their scale factors */
    T_WINDOWS    = 0x1C6A0,     /* [4][36] floats: the block windows; 2 = short blocks (12 values, three times) */
    T_TWELVE     = 0x1C660,     /* doubles: constants of the 12 point transform */
    T_HALF_ROOT  = 0x1CBA0,     /* double: 1/sqrt(2) */
    T_SYNTHESIS  = 0x1CEE0,     /* [8][4][16] floats: the filter bank's window */

    /* the decoder's state, called D */
    D_BOOK       = 8,           /* the code book in use */
    D_SYMBOL     = 16,          /* its last symbol */
    D_SIGN       = 32,          /* the last sign bit read */
    D_EXTRA_BITS = 40,
    D_EXTRA      = 44,          /* the last extra bits read */
    D_SHORT_TEMP = 48,          /* 36 floats: the last short block's transform before the overlap */
    D_LONG_TEMP  = 48 + 144,    /* 18 floats: the last long block's two half transforms */
    D_KIND       = 264,         /* -> header block, for the hybrid step */
    D_OVERLAP    = 268,         /* [2][32][18] floats */
    D_SHIFT      = 4876,        /* the output rate's shift, for the hybrid step */
    D_SYNTH      = 4880,        /* the filter bank: position, then [2][512] floats, then: */
    S_RING       = 4,
    S_KIND       = 4100,        /* -> header block */
    S_SHIFT      = 4104,
    S_ONE_SUM    = 4112,
    D_HEADER     = 9040,        /* H: see below */
    D_KIND_2     = 9076,
    D_BITS       = 9080,        /* B: the bit reservoir's reader */
    D_REUSE      = 9132,        /* [ch] words, 232 bytes apart: granule 1 keeps granule 0's scale factors, by group */
    D_GRANULE    = 9148,        /* G: [ch][granule], 232 and 108 bytes apart */
    D_FACTORS    = 9596,        /* F: [ch], 392 bytes: long[23] at 0, short[3][13] at 92; intensity positions at 248 */
    D_LINES      = 10380,       /* [2][576] words: the decoded whole numbers */
    D_SPECTRUM   = 14988,       /* [2][576] floats: [band][18] */
    D_SLOTS      = 19596,       /* [2][18][32] floats: the same, by time */
    D_SHIFT_2    = 24204,
    D_ONE_SUM    = 24212,
    D_SIZE       = 24216,       /* the reservoir's bytes come after it */

    /* H: the frame's header */
    H_MODE       = 0,           /* channels: 1, 2 */
    H_RATE       = 4,
    H_JOINT      = 12,          /* 1: joint stereo */
    H_HOW        = 16,          /* bit 0: intensity, bit 1: sum and difference */
    H_VERSION    = 24,
    H_MPEG1      = 32,          /* byte: 1: MPEG-1 (two granules) */

    /* B: a ring of bits */
    B_BYTES      = 8,
    B_SIZE       = 12,          /* in bits */
    B_LEFT       = 16,
    B_FILLED     = 20,          /* where the next byte goes */
    B_USED       = 24,
    B_AT         = 28,
    B_DATA       = 36,          /* -> bytes */

    /* G: one granule of one channel */
    G_BITS       = 0,           /* length of scale factors and codes */
    G_PAIRS      = 4,
    G_GAIN       = 8,
    G_FACTOR_BITS= 12,
    G_SWITCHED   = 16,
    G_BLOCK      = 20,          /* 0 long, 1 start, 2 short, 3 stop */
    G_MIXED      = 24,
    G_BOOKS      = 28,          /* [3] */
    G_WINDOW_GAIN= 40,          /* [3] */
    G_REGION_0   = 52,
    G_REGION_1   = 56,
    G_PRE        = 60,
    G_SCALE      = 64,
    G_BOOK_4     = 68,
    G_END        = 76,          /* from here on all lines are 0 */
    G_IS_LONG    = 80,
    G_LONG_END   = 84,          /* bands with something in them */
    G_SHORT_END  = 88,          /* the same for the short blocks; [3] at 92: by window */
    G_LAST       = 104,         /* subbands with something in them */

    LINES        = 576,
    BANDS        = 32,
    SLOTS        = 18,
    FRAME        = 480,         /* the original's stack frame */
    STACK        = 0x1400,      /* what it and the functions it calls may use below it */
    COPY_STACK   = 0x100,       /* the same for the two that copy bytes */
};

INLINE uint32_t ls_block_short(const spu_context* c, uint32_t g) { return ls_u32(c, g + G_SWITCHED) && ls_u32(c, g + G_BLOCK) == 2; }

/* ------------------------------------------------------------------------------------------------------------------ */
/* Numbers                                                                                                             */
/* ------------------------------------------------------------------------------------------------------------------ */
INLINE vi I(vf v) { return _mm_castps_si128(v); }
INLINE vf F(vi v) { return _mm_castsi128_ps(v); }
INLINE vf all(float v) { return _mm_set1_ps(v); }
INLINE vf bits(uint32_t v) { return F(_mm_set1_epi32((int)v)); }
#define ADD(a, b) _mm_add_ps(a, b)
#define SUB(a, b) _mm_sub_ps(a, b)
#define MUL(a, b) _mm_mul_ps(a, b)
#define MAD(a, b, c) spu__xfma_rz(a, b, c)              /* a * b + c with one truncation */
#define SIGN bits(0x80000000)
INLINE vf neg(vf v) { return _mm_xor_ps(v, SIGN); }
#define MSUB(a, b, c) MAD(a, b, neg(c))                 /* a * b - c */
#define NMSUB(a, b, c) MAD(neg(a), b, c)                /* c - a * b */
INLINE vf plus_zero(vf v) { return ADD(v, _mm_setzero_ps()); }
INLINE vi swap(vi v) { return _mm_shuffle_epi8(v, NATIVE_BSWAP); }
INLINE vf backwards(vf v) { return _mm_shuffle_ps(v, v, _MM_SHUFFLE(0, 1, 2, 3)); }

/* The SPU's double precision unit rounds to nearest and keeps denormals: the host's own default. */
INLINE uint32_t nearest(void) { const uint32_t mode = _mm_getcsr(); _mm_setcsr(0x1F80); FENCE(); return mode; }
INLINE void as_spu(uint32_t mode) { FENCE(); _mm_setcsr(mode); }

INLINE vd to_double(vf v) { return _mm_cvtps_pd(v); }
INLINE vd to_double_high(vf v) { return _mm_cvtps_pd(_mm_movehl_ps(v, v)); }
INLINE vf to_float(vd lo, vd hi) { return _mm_movelh_ps(_mm_cvtpd_ps(lo), _mm_cvtpd_ps(hi)); }
INLINE vd ls_double(const spu_context* c, uint32_t a)
{
    const uint64_t v = (uint64_t)ls_u32(c, a) << 32 | ls_u32(c, a + 4);
    return _mm_castsi128_pd(_mm_set1_epi64x((long long)v));
}

#define TRANSPOSE4(a, b, c, d) do {                                                                                     \
        const vf t0_ = _mm_unpacklo_ps(a, b), t1_ = _mm_unpacklo_ps(c, d);                                              \
        const vf t2_ = _mm_unpackhi_ps(a, b), t3_ = _mm_unpackhi_ps(c, d);                                              \
        a = _mm_movelh_ps(t0_, t1_); b = _mm_movehl_ps(t1_, t0_);                                                       \
        c = _mm_movelh_ps(t2_, t3_); d = _mm_movehl_ps(t3_, t2_);                                                       \
    } while (0)

/* n floats (a multiple of 4) from and to local store, at any word */
INLINE void from_ls(float* to, const spu_context* c, uint32_t a, uint32_t n)
{
    for (uint32_t i = 0; i < n; i += 4)
        _mm_storeu_ps(to + i, F(swap(_mm_loadu_si128((const vi*)(const void*)(c->ls + a + 4 * i)))));
}
INLINE void to_ls(spu_context* c, uint32_t a, const float* from, uint32_t n)
{
    for (uint32_t i = 0; i < n; i += 4)
        _mm_storeu_si128((vi*)(void*)(c->ls + a + 4 * i), swap(I(_mm_loadu_ps(from + i))));
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Tables, made at the first job from the module's constants                                                           */
/* ------------------------------------------------------------------------------------------------------------------ */
enum { LARGEST = 15 + 8191, BOOKS = 34, LEAF = 0x10000 };
static float    g_power[(LARGEST + 4) & ~3] ALIGNED;    /* n^(4/3) */
static float    g_gain[128] ALIGNED;                    /* 2^(15 - i/4) */
static uint32_t g_codes[BOOKS][256];                    /* by the next 8 bits: LEAF | length << 8 | symbol, or a tree's node */
static float    g_window[8][4][16] ALIGNED;             /* the filter bank's; the one place that is not used is 0 */
#if !defined(__FMA__)
static vd       g_window_d[8][4][8];                    /* the same as doubles */
#endif
static uint32_t g_ready;

/* x^y for x in lanes, the way the module's math library does it: 2^(y * log2(x)) by two polynomials */
COLD vf power(vf x, vf y)
{
    const vf one = all(1.0f);
    const vi w = I(x);
    vf m = F(_mm_or_si128(_mm_and_si128(w, _mm_set1_epi32(0x007FFFFF)), _mm_set1_epi32(0x3F000000)));
    const vf small = _mm_cmpgt_ps(bits(0x3F3504F3), m);
    const vi e = _mm_add_epi32(_mm_sub_epi32(_mm_srli_epi32(w, 23), _mm_set1_epi32(126)), I(small));
    m = ADD(m, _mm_and_ps(small, m));
    const vf z = SUB(m, one), d = ADD(m, one);
    const u128 du = spu__xs(I(d));
    const vf r = F(spu__xl(spu_fi(du, spu_frest(du))));
    const vf g = MUL(z, r);
    const vf t = MAD(NMSUB(d, r, bits(0x3F800001)), g, g);
    const vf t2 = MUL(t, t);
    const vf p = MAD(MAD(MAD(t2, bits(0x3E990214), bits(0x3ECCAE10)), t2, bits(0x3F2AAABF)), t2, neg(z));
    const vf tail = MAD(z, bits(0x32A5705F), MUL(MUL(t, p), bits(0x3FB8AA3B)));
    const vf log2 = ADD(MAD(z, bits(0x3FB8AA3A), _mm_cvtepi32_ps(e)), tail);

    const vf v = MUL(log2, y);
    const vf up = _mm_and_ps(_mm_cmpgt_ps(v, _mm_setzero_ps()), bits(0x3F7FFFFF));
    const vi n = _mm_cvttps_epi32(ADD(v, up));
    const vf two_n = F(_mm_add_epi32(_mm_slli_epi32(n, 23), _mm_set1_epi32(0x3F000000)));
    const vf f = MUL(SUB(_mm_cvtepi32_ps(n), v), bits(0x3F317217));
    const vf f2 = MUL(f, f), f4 = MUL(f2, f2);
    const vf hi = MAD(f, MAD(f, MAD(f, bits(0xB9142E40), bits(0x3AAE4F6F)), bits(0xBC08026D)), bits(0x3D2AA0E5));
    const vf lo = MAD(f, MAD(f, MAD(f, bits(0xBE2AAA4F), bits(0x3EFFFFFD)), bits(0xBF800000)), one);
    return MUL(MAD(f4, hi, lo), ADD(two_n, two_n));
}

COLD void make_tables(const spu_context* c)
{
    for (uint32_t i = 0; i <= LARGEST; i += 4) {
        const vi n = _mm_add_epi32(_mm_set1_epi32((int)i), _mm_setr_epi32(0, 1, 2, 3));
        const vf v = power(_mm_cvtepi32_ps(_mm_max_epi32(n, _mm_set1_epi32(1))), bits(0x3FAAAAAA));
        _mm_storeu_ps(g_power + i, _mm_and_ps(v, F(_mm_cmpgt_epi32(n, _mm_setzero_si128()))));
    }
    for (uint32_t i = 0; i < 128; i += 4) {
        const vi n = _mm_add_epi32(_mm_set1_epi32((int)i), _mm_setr_epi32(0, 1, 2, 3));
        _mm_storeu_ps(g_gain + i, power(all(2.0f), MAD(_mm_cvtepi32_ps(n), all(-0.25f), all(15.0f))));
    }
    for (uint32_t book = 0; book < BOOKS; book++) {
        /* a tree's node: 16 words, by the next 4 bits: length << 8 | symbol, or the next node */
        const uint32_t tree = ls_u32(c, T_HUFFMAN + 8 * book + 4);
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t v = 0;
            if (tree) {
                v = ls_u32(c, tree + 4 * (i >> 4));
                if (!(v & 0xFF00u)) v = ls_u32(c, tree + 64 * (v & 0xFFu) + 4 * (i & 15u));
                v = (v & 0xFF00u) ? (v & 0xFFFFu) | LEAF : v & 0xFFu;
            }
            g_codes[book][i] = v;
        }
    }
    for (uint32_t k = 0; k < 8; k++)
        for (uint32_t s = 0; s < 4; s++) {
            float w[16] ALIGNED;                            /* only finished numbers go into the table: another thread may use it already */
            from_ls(w, c, T_SYNTHESIS + 256 * k + 64 * s, 16);
            if (s == 1) w[0] = 0.0f;                        /* (the module has a number there) */
            memcpy(g_window[k][s], w, sizeof w);
        }
#if !defined(__FMA__)
    for (uint32_t k = 0; k < 8; k++)
        for (uint32_t s = 0; s < 4; s++)
            for (uint32_t i = 0; i < 4; i++) {
                const vf v = _mm_loadu_ps(g_window[k][s] + 4 * i);
                g_window_d[k][s][2 * i] = to_double(v);
                g_window_d[k][s][2 * i + 1] = to_double_high(v);
            }
#endif
    __atomic_store_n(&g_ready, 1u, __ATOMIC_RELEASE);       /* two threads may both have made them: the same bits */
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The job                                                                                                             */
/* ------------------------------------------------------------------------------------------------------------------ */
typedef struct {
    float x[2][LINES] ALIGNED;          /* the spectrum, then the bands' samples: [band][18] */
    float ring[2][512] ALIGNED;         /* the filter bank's memory */
#if !defined(__FMA__)
    vd    ring_d[2][256];               /* the same as doubles */
    uint32_t tiny;                      /* bit n: row n (32 floats) of a ring has a number below 2^-60 in it */
#endif
    float short_temp[36], long_temp[20];
    uint32_t d, header, reader, bands;  /* local store addresses; bands = the table of this rate */
    uint32_t sp;
    uint32_t channels, x_in_ls;         /* x_in_ls: local store has the same spectrum */
    uint32_t has_short_temp, has_long_temp;
} dec_t;

/* ---- bits ---- */
typedef struct {
    const uint8_t* data;
    uint32_t bytes, mask;       /* a power of two; mask: of a position in bits */
    uint32_t at, used;
} reader_t;

COLD uint64_t look_around_the_end(const reader_t* r)
{
    uint64_t v = 0;
    for (uint32_t i = 0; i < 8; i++) v = v << 8 | r->data[((r->at >> 3) + i) & (r->bytes - 1)];
    return v << (r->at & 7u);
}
/* the next bits from the top bit on: 57 at least */
INLINE uint64_t look(const reader_t* r)
{
    const uint32_t byte = r->at >> 3;
    if (UNLIKELY(byte + 8 > r->bytes)) return look_around_the_end(r);
    uint64_t v;
    memcpy(&v, r->data + byte, 8);
    return __builtin_bswap64(v) << (r->at & 7u);
}
INLINE void take(reader_t* r, uint32_t n) { r->at = (r->at + n) & r->mask; r->used += n; }

INLINE void open_reader(const dec_t* d, const spu_context* c, reader_t* r)
{
    r->data = c->ls + ls_u32(c, d->reader + B_DATA);
    r->bytes = ls_u32(c, d->reader + B_BYTES);
    r->mask = 8 * r->bytes - 1;
    r->at = ls_u32(c, d->reader + B_AT);
    r->used = 0;
}
INLINE void close_reader(const dec_t* d, spu_context* c, const reader_t* r)
{
    ls_put32(c, d->reader + B_AT, r->at);
    ls_put32(c, d->reader + B_USED, ls_u32(c, d->reader + B_USED) + r->used);
    ls_put32(c, d->reader + B_LEFT, ls_u32(c, d->reader + B_LEFT) - r->used);
}

/* ---- translated functions ---- */
static void call(spu_context* ctx, uint32_t fn, uint32_t link)
{
    const int32_t image = (int32_t)ctx->image_id;
    ctx->gpr[0] = spu_link(link);
    ctx->pc = fn;
    ctx->host_depth++;
    spu_indirect_branch(ctx);
    spu_drain_call(ctx, link);
    ctx->host_depth--;
    spu_img_restore(ctx, image);
}
INLINE void set(spu_context* ctx, int r, uint32_t v) { ctx->gpr[r] = spu__xs(_mm_set1_epi32((int)v)); }

static void spectrum_to_ls(dec_t* d, spu_context* c)
{
    if (d->x_in_ls) return;
    for (uint32_t ch = 0; ch < d->channels; ch++) to_ls(c, d->d + D_SPECTRUM + 4 * LINES * ch, d->x[ch], LINES);
    d->x_in_ls = 1;
}
static void spectrum_from_ls(dec_t* d, const spu_context* c)
{
    for (uint32_t ch = 0; ch < d->channels; ch++) from_ls(d->x[ch], c, d->d + D_SPECTRUM + 4 * LINES * ch, LINES);
    d->x_in_ls = 1;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Scale factors (0xD2C8): long blocks of MPEG-1                                                                       */
/* ------------------------------------------------------------------------------------------------------------------ */
static void scale_factors(dec_t* d, spu_context* c, uint32_t granule, uint32_t ch, uint32_t g, uint32_t f)
{
    const uint32_t reuse = d->d + D_REUSE + 232 * ch, setting = ls_u32(c, g + G_FACTOR_BITS);
    if (UNLIKELY(!ls_u8(c, d->header + H_MPEG1) || ls_block_short(c, g) || setting > 15)) {
        set(c, 3, d->reader); set(c, 4, g); set(c, 5, f); set(c, 6, d->header); set(c, 7, reuse); set(c, 8, granule); set(c, 9, ch);
        call(c, 0xD2C8, 0xB3F0);
        return;
    }
    ls_put32(c, d->reader + B_USED, 0);
    reader_t r;
    open_reader(d, c, &r);
    for (uint32_t set_ = 0; set_ < 4; set_++) {
        if (granule && ls_u32(c, reuse + 4 * set_)) continue;
        const uint32_t from = ls_u32(c, T_FACTOR_SETS + 4 * set_), to = ls_u32(c, T_FACTOR_SETS + 4 * set_ + 4);
        const uint32_t n = ls_u32(c, T_FACTOR_BITS + 4 * setting + (set_ > 1 ? 64 : 0));
        uint64_t v = look(&r);          /* at most 6 factors of 4 bits */
        for (uint32_t i = from; i < to; i++) {
            ls_put32(c, f + 4 * i, n ? (uint32_t)(v >> (64 - n)) : 0);
            v <<= n;
        }
        take(&r, n * (to - from));
    }
    close_reader(d, c, &r);
    ls_put32(c, f + 84, 0);
    ls_put32(c, f + 88, 0);
    for (uint32_t i = 0; i < 23; i++) ls_put32(c, f + 248 + 4 * i, 7);
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Huffman codes (0x60C0)                                                                                              */
/* ------------------------------------------------------------------------------------------------------------------ */
/* length << 8 | symbol of the code at the top of v */
INLINE uint32_t code(const spu_context* c, uint32_t book, uint64_t v)
{
    uint32_t e = g_codes[book][v >> 56];
    if (LIKELY(e & LEAF)) return e;
    const uint32_t tree = ls_u32(c, T_HUFFMAN + 8 * book + 4);
    for (uint32_t i = 2; i < 5; i++) {
        e = ls_u32(c, tree + 64 * (e & 0xFFu) + 4 * (uint32_t)(v >> (60 - 4 * i) & 15u));
        if (e & 0xFF00u) break;
    }
    return e;
}
/* the sign of a value that is not 0 */
#define SIGNED(n) do {                                                                                                  \
        const uint32_t there_ = (n) != 0, minus_ = (uint32_t)(v >> 63) & there_;                                        \
        sign = there_ ? minus_ : sign;                                                                                  \
        n = (n ^ (0u - minus_)) + minus_;                                                                               \
        v <<= there_; length += there_;                                                                                 \
    } while (0)

static void lines(dec_t* d, spu_context* c, uint32_t g, uint32_t x)
{
    const uint32_t short_blocks = ls_block_short(c, g), pairs = ls_u32(c, g + G_PAIRS);
    if (UNLIKELY(pairs > LINES / 2 || (short_blocks && ls_u32(c, g + G_MIXED)))) {
        /* (more than 288 pairs, a broken frame: it writes past the second channel's lines, into the first one's spectrum) */
        spectrum_to_ls(d, c);
        set(c, 3, d->d); set(c, 4, d->reader); set(c, 5, x); set(c, 6, g); set(c, 7, d->header);
        call(c, 0x60C0, 0xB408);
        spectrum_from_ls(d, c);
        return;
    }
    const uint32_t bands = d->bands;
    uint32_t end[3];
    if (short_blocks) {
        end[0] = 3 * ls_u32(c, bands + T_SHORT + 4 * ((ls_u32(c, g + G_REGION_0) + 1) / 3));
        end[1] = LINES;
    } else {
        const uint32_t region_0 = ls_u32(c, g + G_REGION_0), region_1 = ls_u32(c, g + G_REGION_1);
        end[0] = ls_u32(c, bands + 4 + 4 * region_0);
        end[1] = ls_u32(c, bands + 8 + 4 * region_0 + 4 * region_1);
    }
    end[2] = 2 * pairs;
    if ((int32_t)end[0] > (int32_t)end[2]) end[0] = end[2];
    if ((int32_t)end[1] > (int32_t)end[2]) end[1] = end[2];

    reader_t r;
    open_reader(d, c, &r);
    uint32_t symbol = ls_u32(c, d->d + D_SYMBOL), sign = ls_u32(c, d->d + D_SIGN), extra = ls_u32(c, d->d + D_EXTRA);
    uint8_t* const to = c->ls + x;
    int32_t i = 0;
    for (uint32_t region = 0; region < 3; region++) {
        const uint32_t book = ls_u32(c, g + G_BOOKS + 4 * region) & 31u;
        const int32_t stop = (int32_t)end[region];
        ls_put32(c, d->d + D_BOOK, book);
        if (!ls_u32(c, T_HUFFMAN + 8 * book + 4)) {         /* book 0: nothing but zeros */
            if (i < stop) { memset(to + 4 * i, 0, 4 * (uint32_t)(stop - i)); i = stop; }
            continue;
        }
        const uint32_t more = ls_u32(c, T_HUFFMAN + 8 * book);
        ls_put32(c, d->d + D_EXTRA_BITS, more);
        for (; i < stop; i += 2) {
            uint64_t v = look(&r);                          /* a pair takes 19 + 2 * 13 + 2 bits at most */
            const uint32_t e = code(c, book, v);
            uint32_t length = e >> 8 & 0xFFu;
            symbol = e & 0xFFu;
            v <<= length;
            uint32_t a = symbol >> 4, b = symbol & 15u;
            if (more && a == 15) { extra = (uint32_t)(v >> (64 - more)); a += extra; v <<= more; length += more; }
            SIGNED(a);
            if (more && b == 15) { extra = (uint32_t)(v >> (64 - more)); b += extra; v <<= more; length += more; }
            SIGNED(b);
            take(&r, length);
            const uint64_t both = (uint64_t)__builtin_bswap32(b) << 32 | __builtin_bswap32(a);
            memcpy(to + 4 * i, &both, 8);
        }
    }

    /* the rest: four values of 0 or 1 to a code, until the granule's bits are used up */
    const uint32_t book = 32 + ls_u32(c, g + G_BOOK_4);
    const int32_t before = (int32_t)ls_u32(c, d->reader + B_USED), bits_ = (int32_t)ls_u32(c, g + G_BITS);
    ls_put32(c, d->d + D_BOOK, book);
    i = (int32_t)end[2];
    while (bits_ > before + (int32_t)r.used && i <= LINES - 4) {
        uint64_t v = look(&r);
        const uint32_t e = code(c, book, v);
        uint32_t length = e >> 8 & 0xFFu;
        symbol = e & 0xFFu;
        v <<= length;
        for (uint32_t k = 0; k < 4; k++) {
            uint32_t a = symbol >> (3 - k) & 1u;
            SIGNED(a);
            a = __builtin_bswap32(a);
            memcpy(to + 4 * i + 4 * k, &a, 4);
        }
        take(&r, length);
        i += 4;
    }
    const int32_t left = bits_ - (before + (int32_t)r.used);
    if (left < 0) i -= 4;                                   /* the last code went too far: it does not count */
    if (left) take(&r, (uint32_t)left);
    close_reader(d, c, &r);
    ls_put32(c, d->d + D_SYMBOL, symbol);
    ls_put32(c, d->d + D_SIGN, sign);
    ls_put32(c, d->d + D_EXTRA, extra);

    /* the last line that is not 0 */
    int32_t n = i;
    if (i > 1) {
        n = i - 1;
        while (n > 0 && !ls_u32(c, x + 4 * (uint32_t)n)) n--;
        n++;
    }
    if (n < LINES) memset(to + 4 * n, 0, 4 * (uint32_t)(LINES - n));
    ls_put32(c, g + G_END, (uint32_t)n);

    if (!short_blocks) {
        uint32_t band = 0;
        while (band < 22 && n > (int32_t)ls_u32(c, bands + T_LONG + 4 * band)) band++;
        ls_put32(c, g + G_IS_LONG, 1);
        ls_put32(c, g + G_LONG_END, band);
        return;
    }
    ls_put32(c, g + G_IS_LONG, 0);
    uint32_t band = 0;
    while (band < 13 && n > (int32_t)(3 * ls_u32(c, bands + T_SHORT + 4 * band))) band++;
    for (uint32_t w = 0; w < 4; w++) ls_put32(c, g + G_SHORT_END + 4 * w, band);
    for (uint32_t w = 0; w < 3; w++)
        for (uint32_t b = band; b > 0; b--) {
            const uint32_t first = ls_u32(c, bands + T_SHORT + 4 * b - 4), wide = ls_u32(c, bands + T_SHORT + 4 * b) - first;
            uint32_t any = 0;
            for (uint32_t k = 0; k < wide; k++) any |= ls_u32(c, x + 4 * (3 * first + wide * w + k));
            if (any) { ls_put32(c, g + G_SHORT_END + 4 + 4 * w, b); break; }
        }
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Whole numbers -> spectrum (0xC908)                                                                                  */
/* ------------------------------------------------------------------------------------------------------------------ */
/* lines from..to: x = sign(n) * |n|^(4/3) * 2^(15 - gain/4); a gain out of the table's range gives 0 */
INLINE void scale_band(float* x, const uint8_t* lines_, uint32_t from, uint32_t to, uint32_t gain)
{
    if (UNLIKELY(gain > 127)) {
        for (uint32_t i = from; i < to; i++) x[i] = 0.0f;
        return;
    }
    const vf scale = all(g_gain[gain]);
    for (uint32_t i = from; i < to; i++) {
        int32_t n;
        memcpy(&n, lines_ + 4 * i, 4);
        n = (int32_t)__builtin_bswap32((uint32_t)n);
        const uint32_t minus = (uint32_t)n & 0x80000000u, size = (uint32_t)(n < 0 ? -n : n);
        const vf v = _mm_mul_ss(_mm_load_ss(&g_power[size]), scale);
        _mm_store_ss(&x[i], _mm_xor_ps(v, F(_mm_cvtsi32_si128((int)minus))));
    }
}

static void spectrum(dec_t* d, spu_context* c, uint32_t ch, uint32_t g, uint32_t f, uint32_t lines_)
{
    const uint32_t short_blocks = ls_block_short(c, g);
    const uint32_t long_end = ls_u32(c, g + G_LONG_END), short_end = ls_u32(c, g + G_SHORT_END);
    const int32_t end = (int32_t)ls_u32(c, g + G_END);      /* below 0: a broken frame, zeros in front of the lines */
    if (UNLIKELY(end < 0 || (short_blocks ? ls_u32(c, g + G_MIXED) || short_end > 13 : long_end > 22))) {
        const uint32_t x = d->d + D_SPECTRUM + 4 * LINES * ch;
        spectrum_to_ls(d, c);
        set(c, 3, lines_); set(c, 4, x); set(c, 5, g); set(c, 6, f); set(c, 7, d->header);
        call(c, 0xC908, 0xB420);
        spectrum_from_ls(d, c);
        return;
    }
    float* const x = d->x[ch];
    const uint8_t* const from = c->ls + lines_;
    const uint32_t gain = 210u - ls_u32(c, g + G_GAIN), step = 2 * (ls_u32(c, g + G_SCALE) + 1);
    d->x_in_ls = 0;
    if (!short_blocks) {
        const uint32_t pre = ls_u32(c, g + G_PRE);
        for (uint32_t b = 0; b < long_end; b++)
            scale_band(x, from, ls_u32(c, d->bands + T_LONG + 4 * b), ls_u32(c, d->bands + T_LONG + 4 * b + 4),
                       step * (pre * ls_u32(c, T_PREEMPHASIS + 4 * b) + ls_u32(c, f + 4 * b)) + gain);
    } else {
        for (uint32_t b = 0; b < short_end; b++) {
            const uint32_t first = ls_u32(c, d->bands + T_SHORT + 4 * b), wide = ls_u32(c, d->bands + T_SHORT + 4 * b + 4) - first;
            for (uint32_t w = 0; w < 3; w++)
                scale_band(x, from, 3 * first + wide * w, 3 * first + wide * w + wide,
                           step * ls_u32(c, f + 92 + 4 * b + 52 * w) + 8 * ls_u32(c, g + G_WINDOW_GAIN + 4 * w) + gain);
        }
    }
    for (int32_t i = end; i < LINES; i++) x[i] = 0.0f;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Joint stereo (0xD040, 0xF678)                                                                                       */
/* ------------------------------------------------------------------------------------------------------------------ */
/* left = (a + b) / sqrt(2), right = (a - b) / sqrt(2): the sums truncated, the products in double, rounded to nearest */
NOINLINE void sum_and_difference(float* a, float* b, uint32_t n, vd half_root)
{
    for (uint32_t i = 0; i < n; i += 4) {
        const vf p = _mm_loadu_ps(a + i), q = _mm_loadu_ps(b + i);
        _mm_storeu_ps(a + i, plus_zero(ADD(p, q)));
        _mm_storeu_ps(b + i, plus_zero(SUB(p, q)));
    }
    const uint32_t mode = nearest();
    for (uint32_t k = 0; k < 2; k++) {
        float* const x = k ? b : a;
        for (uint32_t i = 0; i < n; i += 4) {
            const vf p = _mm_loadu_ps(x + i);
            _mm_storeu_ps(x + i, to_float(_mm_mul_pd(to_double(p), half_root), _mm_mul_pd(to_double_high(p), half_root)));
        }
    }
    as_spu(mode);
}

static void stereo(dec_t* d, spu_context* c, uint32_t g0, uint32_t g1, uint32_t f1)
{
    if (ls_u32(c, d->header + H_MODE) != 2 || ls_u32(c, d->header + H_JOINT) != 1) return;
    const uint32_t how = ls_u32(c, d->header + H_HOW), short_blocks = ls_block_short(c, g0);
    const uint32_t which = short_blocks ? G_SHORT_END : G_LONG_END;
    const int32_t end_0 = (int32_t)ls_u32(c, g0 + which), end_1 = (int32_t)ls_u32(c, g1 + which), end = end_0 > end_1 ? end_0 : end_1;
    if (UNLIKELY((how & 1u) || (short_blocks && ls_u32(c, g0 + G_MIXED)) || end < 0 || end > (short_blocks ? 13 : 22))) {
        spectrum_to_ls(d, c);
        set(c, 3, g0); set(c, 4, g1); set(c, 5, d->header); set(c, 6, f1);
        call(c, 0xD040, 0xB460);
        set(c, 3, d->d + D_SPECTRUM); set(c, 4, d->d + D_SPECTRUM + 4 * LINES); set(c, 5, g0); set(c, 6, g1); set(c, 7, f1);
        set(c, 8, d->header); set(c, 9, 0);
        call(c, 0xF678, 0xB490);
        spectrum_from_ls(d, c);
        return;
    }
    if (how & 2u) {
        /* all bands with something in them. The lines after them are not always 0: one channel can have short blocks and
         * the other long ones, and the band is counted in the first one's kind. */
        const uint32_t n = short_blocks ? 3 * ls_u32(c, d->bands + T_SHORT + 4 * (uint32_t)end) : ls_u32(c, d->bands + T_LONG + 4 * (uint32_t)end);
        const uint32_t over = (4 - (n & 3u)) & 3u;          /* it works on whole fours */
        float keep[2][4];
        for (uint32_t i = 0; i < over; i++) { keep[0][i] = d->x[0][n + i]; keep[1][i] = d->x[1][n + i]; }
        sum_and_difference(d->x[0], d->x[1], n, ls_double(c, T_HALF_ROOT));
        for (uint32_t i = 0; i < over; i++) { d->x[0][n + i] = keep[0][i]; d->x[1][n + i] = keep[1][i]; }
        d->x_in_ls = 0;
    }
    /* both channels are as long as the longer one now */
    static const uint8_t fields[6] = { G_END, G_LONG_END, G_SHORT_END, G_SHORT_END + 4, G_SHORT_END + 8, G_SHORT_END + 12 };
    for (uint32_t i = 0; i < 6; i++) {
        const uint32_t a = ls_u32(c, g0 + fields[i]), b = ls_u32(c, g1 + fields[i]), more = (int32_t)a > (int32_t)b ? a : b;
        ls_put32(c, g0 + fields[i], more);
        ls_put32(c, g1 + fields[i], more);
    }
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Order of the short blocks (0x10278) and aliasing (0x104E8)                                                          */
/* ------------------------------------------------------------------------------------------------------------------ */
/* A band has its three windows one after the other: the transform wants line by line. */
static void order_short(const dec_t* d, const spu_context* c, float* x, uint32_t g)
{
    float t[LINES];
    for (uint32_t b = ls_u32(c, g + G_MIXED) ? 3 : 0; b < 13; b++) {
        const uint32_t first = ls_u32(c, d->bands + T_SHORT + 4 * b), wide = ls_u32(c, d->bands + T_SHORT + 4 * b + 4) - first;
        float* const at = x + 3 * first;
        for (uint32_t i = 0; i < wide; i++) {
            t[3 * i] = at[i];
            t[3 * i + 1] = at[wide + i];
            t[3 * i + 2] = at[2 * wide + i];
        }
        memcpy(at, t, 12 * wide);
    }
}

static const float g_alias[2][8] ALIGNED = {
    { 0.857492924f, 0.881741941f, 0.949628592f, 0.983314574f, 0.99551779f, 0.999160528f, 0.999899149f, 0.999993145f },
    { -0.51449573f, -0.471731961f, -0.31337744f, -0.181913197f, -0.0945741907f, -0.0409655795f, -0.0141985677f, -0.00369997462f },
};
/* eight butterflies on each side of a border between two subbands */
static void aliasing(float* x, uint32_t borders)
{
    for (uint32_t b = 1; b <= borders; b++) {
        float* const up = x + SLOTS * b;
        float* const down = up - 4;
        for (uint32_t i = 0; i < 2; i++) {
            const vf cs = _mm_loadu_ps(g_alias[0] + 4 * i), ca = _mm_loadu_ps(g_alias[1] + 4 * i);
            const vf u = _mm_loadu_ps(up + 4 * i), v = backwards(_mm_loadu_ps(down - 4 * (int32_t)i));
            _mm_storeu_ps(up + 4 * i, MAD(u, cs, MUL(v, ca)));
            _mm_storeu_ps(down - 4 * (int32_t)i, backwards(MSUB(v, cs, MUL(u, ca))));
        }
    }
}

/* -> subbands with something in them */
static uint32_t borders(const dec_t* d, spu_context* c, float* x, uint32_t g)
{
    const uint32_t short_blocks = ls_block_short(c, g);
    const int32_t end = short_blocks ? 3 * (int32_t)ls_u32(c, d->bands + T_SHORT + 4 * ls_u32(c, g + G_SHORT_END)) : (int32_t)ls_u32(c, g + G_END);
    const int32_t last = end / SLOTS + (end % SLOTS != 0);
    ls_put32(c, g + G_LAST, (uint32_t)last);
    if (!short_blocks) {
        if (last > 0) aliasing(x, last > BANDS - 1 ? BANDS - 1 : (uint32_t)last);
    } else if (ls_u32(c, g + G_MIXED)) {
        aliasing(x, ls_u32(c, d->header + H_VERSION) == 2 && ls_u32(c, d->header + H_RATE) == 2 ? 3 : 1);
    }
    return last + 1 > BANDS ? BANDS : last + 1 < 0 ? 0 : (uint32_t)(last + 1);
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Spectrum -> 18 samples per subband (0x90D8), four subbands at once                                                  */
/* ------------------------------------------------------------------------------------------------------------------ */
/* The 9 point transform (0x8030) up to its last step: r[k] = a[k] + b[k], r[8 - k] = a[k] - b[k], k = 0..3, and r[4]. */
INLINE void nine(const vf* x, uint32_t s, vf* a, vf* b, vf* r4)
{
    const vf x0 = x[0], x1 = x[s], x2 = x[2 * s], x3 = x[3 * s], x4 = x[4 * s], x5 = x[5 * s], x6 = x[6 * s], x7 = x[7 * s], x8 = x[8 * s];
    const vf half = all(0.5f), root = all(0.866025388f);
    const vf c1 = all(0.98480773f), c2 = all(0.939692616f), c4 = all(0.766044438f), c5 = all(0.642787576f), c7 = all(0.342020124f), c8 = all(0.173648164f);
    const vf m3 = MUL(x3, root), h6 = MUL(x6, half);
    *r4 = plus_zero(ADD(SUB(ADD(SUB(x0, x2), x4), x6), x8));
    a[1] = MAD(SUB(SUB(x2, x4), x8), half, SUB(x0, x6));
    b[1] = MUL(SUB(SUB(x1, x5), x7), root);
    a[0] = ADD(MAD(x4, c4, h6), MAD(x8, c8, MAD(x2, c2, x0)));
    b[0] = ADD(MAD(x1, c1, m3), MAD(x5, c5, MUL(x7, c7)));
    a[2] = ADD(NMSUB(x4, c2, NMSUB(x2, c8, x0)), MAD(x6, half, MUL(x8, c4)));
    b[2] = MAD(x7, c1, NMSUB(x5, c7, MSUB(x1, c5, m3)));
    a[3] = NMSUB(x8, c2, ADD(NMSUB(x2, c4, x0), MAD(x4, c8, h6)));
    b[3] = NMSUB(x7, c5, MAD(x5, c1, MSUB(x1, c7, m3)));
}
/* The last step: the SPU's double precision, so rounded to nearest. (The sum of two floats rounded to double and then to
 * float is the sum rounded to float.) */
NOINLINE void nine_end(const vf a[2][4], const vf b[2][4], vf r[2][9])
{
    const uint32_t mode = nearest();
    for (uint32_t h = 0; h < 2; h++)
        for (uint32_t k = 0; k < 4; k++) {
            r[h][k] = plus_zero(ADD(a[h][k], b[h][k]));
            r[h][8 - k] = plus_zero(SUB(a[h][k], b[h][k]));
        }
    as_spu(mode);
}

/* rows of up to four subbands <-> one register per line. A lane without a subband repeats lane 0. */
INLINE void rows_in(vf* v, const float* const* p)
{
    for (uint32_t i = 0; i < 16; i += 4) {
        v[i] = _mm_loadu_ps(p[0] + i); v[i + 1] = _mm_loadu_ps(p[1] + i); v[i + 2] = _mm_loadu_ps(p[2] + i); v[i + 3] = _mm_loadu_ps(p[3] + i);
        TRANSPOSE4(v[i], v[i + 1], v[i + 2], v[i + 3]);
    }
    v[16] = _mm_setr_ps(p[0][16], p[1][16], p[2][16], p[3][16]);
    v[17] = _mm_setr_ps(p[0][17], p[1][17], p[2][17], p[3][17]);
}
INLINE void rows_out(float (*to)[20], const vf* v)
{
    for (uint32_t i = 0; i < 16; i += 4) {
        vf a = v[i], b = v[i + 1], c = v[i + 2], d = v[i + 3];
        TRANSPOSE4(a, b, c, d);
        _mm_storeu_ps(to[0] + i, a); _mm_storeu_ps(to[1] + i, b); _mm_storeu_ps(to[2] + i, c); _mm_storeu_ps(to[3] + i, d);
    }
    vf a = v[16], b = v[17], c = v[16], d = v[17];
    TRANSPOSE4(a, b, c, d);
    _mm_storeu_ps(to[0] + 16, a); _mm_storeu_ps(to[1] + 16, b); _mm_storeu_ps(to[2] + 16, c); _mm_storeu_ps(to[3] + 16, d);
}

/* A long block (0x8C68, 0x8380): x = 18 lines, over = 18 values from the block before; out, next = the same for after. */
static void long_block(vf* x, const vf* over, const float* window, vf* out, vf* next, vf r[2][9])
{
    static const float turn[9] = { 1.99238932f, 1.93185163f, 1.81261551f, 1.638304f, 1.41421354f, 1.14715278f, 0.84523648f, 0.517638087f, 0.174311474f };
    vf a[2][4], b[2][4];
    for (int32_t i = 16; i >= 0; i--) x[i] = SUB(x[i], x[i + 1]);
    for (int32_t i = 15; i > 0; i -= 2) x[i] = SUB(x[i], x[i + 2]);
    x[0] = MUL(x[0], all(0.5f));
    x[1] = MUL(x[1], all(0.5f));
    nine(x, 2, a[0], b[0], &r[0][4]);
    nine(x + 1, 2, a[1], b[1], &r[1][4]);
    nine_end((const vf (*)[4])a, (const vf (*)[4])b, r);
    for (uint32_t i = 0; i < 9; i++) r[1][i] = plus_zero(MUL(r[1][i], all(turn[i])));
    for (uint32_t i = 0; i < 9; i++) {
        const vf p = r[0][8 - i], q = r[1][8 - i], less = SUB(p, q), more = ADD(p, q);
        out[i] = MAD(less, all(window[i]), over[i]);
        out[17 - i] = MAD(less, all(window[17 - i]), over[17 - i]);
        next[i] = plus_zero(MUL(more, all(window[18 + i])));
        next[17 - i] = plus_zero(MUL(more, all(window[35 - i])));
    }
}

/* Three short blocks (0x7F00, 0x7C20): transforms of 12 in double precision ... */
NOINLINE void twelve(const vf* x, const vd* k, vf y[3][6])
{
    const uint32_t mode = nearest();
    const vd two = _mm_add_pd(k[4], k[4]);
    for (uint32_t w = 0; w < 3; w++) {
        vd r[6][2];
        for (uint32_t h = 0; h < 2; h++) {
            vd v[6];
            for (uint32_t i = 0; i < 6; i++) v[i] = h ? to_double_high(x[w + 3 * i]) : to_double(x[w + 3 * i]);
            const vd d4 = _mm_sub_pd(v[4], v[5]), d3 = _mm_sub_pd(v[3], d4), d2 = _mm_sub_pd(v[2], d3);
            const vd d1 = _mm_sub_pd(v[1], d2), d0 = _mm_sub_pd(v[0], d1), e3 = _mm_sub_pd(d3, v[5]), e1 = _mm_sub_pd(d1, e3);
            const vd p = _mm_add_pd(d4, d0), q = _mm_sub_pd(d0, _mm_mul_pd(d4, two));
            const vd a = _mm_mul_pd(e3, k[0]), b = _mm_mul_pd(d2, k[0]), s = _mm_add_pd(v[5], e1);
            const vd t5 = _mm_mul_pd(_mm_sub_pd(e1, _mm_mul_pd(v[5], two)), k[1]);
            const vd t6 = _mm_mul_pd(_mm_add_pd(a, s), k[2]), t7 = _mm_mul_pd(_mm_sub_pd(s, a), k[3]);
            const vd hi = _mm_add_pd(b, p), lo = _mm_sub_pd(p, b);
            r[0][h] = _mm_sub_pd(lo, t7);           /* places 0 and 5 */
            r[1][h] = _mm_sub_pd(q, t5);            /* 1, 4 */
            r[2][h] = _mm_sub_pd(hi, t6);           /* 2, 3 */
            r[3][h] = _mm_add_pd(lo, t7);           /* 6, 11 */
            r[4][h] = _mm_add_pd(q, t5);            /* 7, 10 */
            r[5][h] = _mm_add_pd(hi, t6);           /* 8, 9 */
        }
        for (uint32_t i = 0; i < 6; i++) y[w][i] = to_float(r[i][0], r[i][1]);
    }
    as_spu(mode);
}
/* ... windowed and laid over each other, 6 places apart */
static void short_blocks_(const vf* x, const vf* over, const float* window, const vd* k, vf* out, vf* next, vf* t)
{
    static const uint8_t place[12] = { 0, 1, 2, 2, 1, 0, 3, 4, 5, 5, 4, 3 };
    vf y[3][6];
    twelve(x, k, y);
    for (uint32_t i = 0; i < 36; i++) t[i] = _mm_setzero_ps();
    for (uint32_t w = 0; w < 3; w++)
        for (uint32_t i = 0; i < 12; i++) t[6 + 6 * w + i] = MAD(y[w][place[i]], all(window[i]), t[6 + 6 * w + i]);
    for (uint32_t i = 0; i < 36; i++) t[i] = plus_zero(t[i]);
    for (uint32_t i = 0; i < 18; i++) { out[i] = ADD(t[i], over[i]); next[i] = t[18 + i]; }
}

static void hybrid(dec_t* d, spu_context* c, uint32_t ch, uint32_t g, uint32_t subbands)
{
    float* const x = d->x[ch];
    const uint32_t over = d->d + D_OVERLAP + 4 * LINES * ch, kind = ls_u32(c, d->d + D_KIND);
    const uint32_t block = ls_u32(c, g + G_SWITCHED) ? ls_u32(c, g + G_BLOCK) : 0;
    /* a mixed block has long blocks in its first subbands */
    const uint32_t first = !ls_u32(c, g + G_MIXED) ? 0 : ls_u32(c, kind + H_RATE) == 2 && ls_u32(c, kind + H_VERSION) == 2 ? 4 : 2;
    float window[36];
    uint32_t have = 4;
    vd k[5];
    if (block == 2) {
        k[0] = ls_double(c, T_TWELVE); k[1] = ls_double(c, T_TWELVE + 16); k[2] = ls_double(c, T_TWELVE + 32); k[3] = ls_double(c, T_TWELVE + 48);
        k[4] = _mm_castsi128_pd(_mm_set1_epi64x(0x3FF0000000000000ll));
    }
    for (uint32_t b = 0; b < subbands; ) {
        const uint32_t type = b < first ? 0 : block, stop = b < first ? first : subbands;
        uint32_t n = stop < subbands ? stop - b : subbands - b;
        if (n > 4) n = 4;
        if (type != have) { from_ls(window, c, T_WINDOWS + 144 * type, 36); have = type; }
        const float* px[4];
        const float* pv[4];
        float before[4][20], rows[4][20];
        for (uint32_t l = 0; l < 4; l++) {
            const uint32_t at = l < n ? l : 0;
            px[l] = x + SLOTS * (b + at);
            if (l < n) {
                from_ls(before[l], c, over + 72 * (b + l), 16);
                _mm_storeu_ps(before[l] + 16, F(swap(_mm_loadl_epi64((const vi*)(const void*)(c->ls + over + 72 * (b + l) + 64)))));
            }
            pv[l] = before[at];
        }
        vf in[18], o[18], out[18], next[18];
        rows_in(in, px);
        rows_in(o, pv);
        const uint32_t ends = b + n == subbands || (b + n == first && block == 2);
        if (type == 2) {
            vf t[36];
            short_blocks_(in, o, window, k, out, next, t);
            if (ends) {
                for (uint32_t i = 0; i < 36; i++) { float v[4]; _mm_storeu_ps(v, t[i]); d->short_temp[i] = v[n - 1]; }
                d->has_short_temp = 1;
            }
        } else {
            vf r[2][9];
            long_block(in, o, window, out, next, r);
            if (ends) {
                for (uint32_t i = 0; i < 18; i++) { float v[4]; _mm_storeu_ps(v, r[i / 9][i % 9]); d->long_temp[i] = v[n - 1]; }
                d->has_long_temp = 1;
            }
        }
        for (uint32_t i = 0; i < 18; i++) out[i] = plus_zero(out[i]);
        rows_out(rows, out);
        for (uint32_t l = 0; l < n; l++) memcpy(x + SLOTS * (b + l), rows[l], 72);
        rows_out(rows, next);
        for (uint32_t l = 0; l < n; l++) {
            to_ls(c, over + 72 * (b + l), rows[l], 16);
            ls_put32(c, over + 72 * (b + l) + 64, (uint32_t)_mm_cvtsi128_si32(I(_mm_load_ss(&rows[l][16]))));
            ls_put32(c, over + 72 * (b + l) + 68, (uint32_t)_mm_cvtsi128_si32(I(_mm_load_ss(&rows[l][17]))));
        }
        b += n;
    }
    /* above that nothing but the end of the block before */
    if (subbands < BANDS) {
        from_ls(x + SLOTS * subbands, c, over + 72 * subbands, SLOTS * (BANDS - subbands) & ~3u);
        for (uint32_t i = LINES - (SLOTS * (BANDS - subbands) & 3u); i < LINES; i++) x[i] = _mm_cvtss_f32(F(_mm_cvtsi32_si128((int)ls_u32(c, over + 4 * i))));
        memset(c->ls + over + 72 * subbands, 0, 72 * (BANDS - subbands));
    }
    /* every other sample of every other subband is upside down */
    const vf odd = F(_mm_setr_epi32(0, (int)0x80000000u, 0, (int)0x80000000u));
    for (uint32_t b = 1; b < BANDS; b += 2) {
        float* const p = x + SLOTS * b;
        for (uint32_t i = 0; i < 16; i += 4) _mm_storeu_ps(p + i, _mm_xor_ps(_mm_loadu_ps(p + i), odd));
        p[17] = -p[17];
    }
    d->x_in_ls = 0;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The filter bank (0x14FC0)                                                                                           */
/* ------------------------------------------------------------------------------------------------------------------ */
/* The 32 point cosine transform (0x13C58), four time slots at once. n points: the sums of the two ends are n/2 points
 * that give the even results; the differences, turned, give the odd ones, each the sum of two neighbours. */
static const float g_cos_32[16] = { 0.500602961f, 0.505470932f, 0.515447259f, 0.531042576f, 0.553103864f, 0.582934916f, 0.622504115f, 0.674808323f,
                                    0.744536221f, 0.839349627f, 0.972568214f, 1.16943991f, 1.4841646f, 2.05778098f, 3.40760827f, 10.1900072f };
static const float g_cos_16[8] = { 0.502419233f, 0.522498608f, 0.566944003f, 0.646821737f, 0.788154602f, 1.06067765f, 1.72244704f, 5.10114861f };
static const float g_cos_8[4] = { 0.509795547f, 0.601344883f, 0.899976194f, 2.56291533f };

INLINE void cosine_4(const vf* x, vf* y)
{
    const vf s0 = ADD(x[0], x[3]), s1 = ADD(x[1], x[2]);
    const vf d0 = MUL(SUB(x[0], x[3]), all(0.541196048f)), d1 = MUL(SUB(x[1], x[2]), all(1.3065629f));
    const vf half_root = all(0.707106769f);
    y[0] = ADD(s0, s1);
    y[2] = MUL(SUB(s0, s1), half_root);
    y[3] = MUL(SUB(d0, d1), half_root);
    y[1] = ADD(ADD(d0, d1), y[3]);
}
#define COSINE(n, half, inner, table)                                                                                   \
INLINE void cosine_##n(const vf* x, vf* y)                                                                              \
{                                                                                                                       \
    vf s[half], t[half], even[half], odd[half];                                                                         \
    for (uint32_t i = 0; i < half; i++) {                                                                               \
        s[i] = ADD(x[i], x[n - 1 - i]);                                                                                 \
        t[i] = MUL(SUB(x[i], x[n - 1 - i]), all(table[i]));                                                             \
    }                                                                                                                   \
    inner(s, even);                                                                                                     \
    inner(t, odd);                                                                                                      \
    for (uint32_t i = 0; i < half; i++) {                                                                               \
        y[2 * i] = even[i];                                                                                             \
        y[2 * i + 1] = i + 1 < half ? ADD(odd[i], odd[i + 1]) : odd[i];                                                 \
    }                                                                                                                   \
}
COSINE(8, 4, cosine_4, g_cos_8)
COSINE(16, 8, cosine_8, g_cos_16)
COSINE(32, 16, cosine_16, g_cos_32)

/* The window: 16 sums of 16 products for the samples 0..15 (a) and 16, 31, 30 .. 17 (b). `at` = the newest row. */
static void window_sums(const float* ring, uint32_t at, vf a[4], vf b[4])
{
    for (uint32_t i = 0; i < 4; i++) a[i] = b[i] = _mm_setzero_ps();
    for (uint32_t k = 0; k < 8; k++) {
        const float* const p = ring + ((at + 16 + 64 * k) & 511);
        const float* const q = ring + ((at + 32 + 64 * k) & 511);
        for (uint32_t i = 0; i < 4; i++) {
            const vf v = _mm_loadu_ps(p + 4 * i), w = _mm_loadu_ps(q + 4 * i);
            const vf u = i ? w : _mm_blend_ps(w, _mm_load_ss(q + 16), 1);       /* sample 0 is the middle of the next one */
            a[i] = MAD(u, _mm_loadu_ps(g_window[k][2] + 4 * i), MAD(v, _mm_loadu_ps(g_window[k][0] + 4 * i), a[i]));
            b[i] = MAD(w, _mm_loadu_ps(g_window[k][3] + 4 * i), MAD(v, _mm_loadu_ps(g_window[k][1] + 4 * i), b[i]));
        }
    }
    const vf unit = bits(0x38000000);                       /* 2^-15 */
    for (uint32_t i = 0; i < 4; i++) { a[i] = plus_zero(MUL(a[i], unit)); b[i] = plus_zero(MUL(b[i], unit)); }
}

#if !defined(__FMA__)
/* The same without a fused multiply-add: in double, where a product of two floats is exact. The sum is truncated to 53
 * bits by the mode and to 24 by the mask: together one truncation to 24. What is missing is the flush of results
 * below 2^-126: with every number in the ring 0 or at least 2^-60 (d->tiny), all products and with them all sums are
 * multiples of 2^-122 (the window's smallest number is 2^-16). */
static void window_sums_d(const vd* ring, uint32_t at, vf a[4], vf b[4])
{
    const vd mask = _mm_castsi128_pd(_mm_set1_epi64x((long long)0xFFFFFFFFE0000000ull));
    const vd unit = _mm_castsi128_pd(_mm_set1_epi64x(0x3F00000000000000ll));
    for (uint32_t half = 0; half < 2; half++) {
        vd a0 = _mm_setzero_pd(), a1 = a0, a2 = a0, a3 = a0, b0 = a0, b1 = a0, b2 = a0, b3 = a0;
        for (uint32_t k = 0; k < 8; k++) {
            const vd* const p = ring + ((at / 2 + 8 + 32 * k) & 255) + 4 * half;
            const vd* const q = ring + ((at / 2 + 16 + 32 * k) & 255) + 4 * half;
            const vd* const w0 = g_window_d[k][0] + 4 * half;
            const vd* const w1 = g_window_d[k][1] + 4 * half;
            const vd* const w2 = g_window_d[k][2] + 4 * half;
            const vd* const w3 = g_window_d[k][3] + 4 * half;
#define STEP(sum, v, w) sum = _mm_and_pd(_mm_add_pd(sum, _mm_mul_pd(v, w)), mask)
            const vd u = half ? q[0] : _mm_shuffle_pd(q[8], q[0], 2);           /* sample 0 is the middle of the next one */
            STEP(a0, p[0], w0[0]); STEP(a1, p[1], w0[1]); STEP(a2, p[2], w0[2]); STEP(a3, p[3], w0[3]);
            STEP(b0, p[0], w1[0]); STEP(b1, p[1], w1[1]); STEP(b2, p[2], w1[2]); STEP(b3, p[3], w1[3]);
            STEP(a0, u, w2[0]); STEP(a1, q[1], w2[1]); STEP(a2, q[2], w2[2]); STEP(a3, q[3], w2[3]);
            STEP(b0, q[0], w3[0]); STEP(b1, q[1], w3[1]); STEP(b2, q[2], w3[2]); STEP(b3, q[3], w3[3]);
#undef STEP
        }
        a[2 * half] = plus_zero(to_float(_mm_mul_pd(a0, unit), _mm_mul_pd(a1, unit)));
        a[2 * half + 1] = plus_zero(to_float(_mm_mul_pd(a2, unit), _mm_mul_pd(a3, unit)));
        b[2 * half] = plus_zero(to_float(_mm_mul_pd(b0, unit), _mm_mul_pd(b1, unit)));
        b[2 * half + 1] = plus_zero(to_float(_mm_mul_pd(b2, unit), _mm_mul_pd(b3, unit)));
    }
}
/* 1: a number in v that is not 0 and below 2^-60 */
INLINE vi too_small(vf v)
{
    const vi size = _mm_and_si128(I(v), _mm_set1_epi32(0x7FFFFFFF));
    return _mm_and_si128(_mm_cmpgt_epi32(size, _mm_setzero_si128()), _mm_cmplt_epi32(size, _mm_set1_epi32(0x21800000)));
}
static void row_to_double(dec_t* d, uint32_t ch, uint32_t at)
{
    vi small = _mm_setzero_si128();
    for (uint32_t i = 0; i < 32; i += 4) {
        const vf v = _mm_loadu_ps(d->ring[ch] + at + i);
        small = _mm_or_si128(small, too_small(v));
        d->ring_d[ch][(at + i) / 2] = to_double(v);
        d->ring_d[ch][(at + i) / 2 + 1] = to_double_high(v);
    }
    const uint32_t bit = 1u << (16 * ch + at / 32);
    d->tiny = _mm_movemask_epi8(small) ? d->tiny | bit : d->tiny & ~bit;
}
#endif

/* One channel (0x12580): the products are floats, their sums doubles, rounded to nearest. */
static void products(const float* ring, uint32_t at, vf (*to)[16])
{
    for (uint32_t k = 0; k < 8; k++) {
        const float* const p = ring + ((at + 16 + 64 * k) & 511);
        const float* const q = ring + ((at + 32 + 64 * k) & 511);
        for (uint32_t i = 0; i < 4; i++) {
            const vf v = _mm_loadu_ps(p + 4 * i), w = _mm_loadu_ps(q + 4 * i);
            const vf u = i ? w : _mm_blend_ps(w, _mm_load_ss(q + 16), 1);
            to[k][i] = MUL(v, _mm_loadu_ps(g_window[k][0] + 4 * i));
            to[k][4 + i] = MUL(v, _mm_loadu_ps(g_window[k][1] + 4 * i));
            to[k][8 + i] = MUL(u, _mm_loadu_ps(g_window[k][2] + 4 * i));
            to[k][12 + i] = MUL(w, _mm_loadu_ps(g_window[k][3] + 4 * i));
        }
    }
}
NOINLINE void sums_in_double(vf (*p)[16], vf a[4], vf b[4])
{
    const uint32_t mode = nearest();
    const vd unit = _mm_castsi128_pd(_mm_set1_epi64x(0x3F00000000000000ll));        /* 2^-15 */
    for (uint32_t i = 0; i < 8; i++) {
        vd lo = _mm_setzero_pd(), hi = lo;
        for (uint32_t k = 0; k < 8; k++) {
            lo = _mm_add_pd(_mm_add_pd(lo, to_double(p[k][i])), to_double(p[k][8 + i]));
            hi = _mm_add_pd(_mm_add_pd(hi, to_double_high(p[k][i])), to_double_high(p[k][8 + i]));
        }
        const vf v = to_float(_mm_mul_pd(lo, unit), _mm_mul_pd(hi, unit));      /* (a -0 from rounding stays one) */
        if (i < 4) a[i] = v; else b[i - 4] = v;
    }
    as_spu(mode);
}

/* a and b in the order of the samples */
INLINE void in_order(const vf a[4], const vf b[4], vf* s)
{
    for (uint32_t i = 0; i < 4; i++) s[i] = a[i];
    s[4] = _mm_shuffle_ps(_mm_shuffle_ps(b[0], b[3], _MM_SHUFFLE(3, 3, 0, 0)), b[3], _MM_SHUFFLE(1, 2, 2, 0));        /* 0 15 14 13 */
    for (uint32_t i = 5; i < 8; i++)                                                                                     /* 12 11 10 9, .. */
        s[i] = _mm_shuffle_ps(_mm_shuffle_ps(b[8 - i], b[7 - i], _MM_SHUFFLE(3, 3, 0, 0)), b[7 - i], _MM_SHUFFLE(1, 2, 2, 0));
}

static uint32_t filter_bank(dec_t* d, spu_context* c, uint32_t out)
{
    const uint32_t synth = d->d + D_SYNTH, channels = d->channels;
    float rows[2][20][32] ALIGNED;                          /* transformed; 18 slots and two that do not count */
    for (uint32_t ch = 0; ch < channels; ch++)
        for (uint32_t t = 0; t < SLOTS; t += 4) {
            vf in[32], y[32], r[32];
            for (uint32_t b = 0; b < BANDS; b++) {
                const float* const p = d->x[ch] + SLOTS * b + t;
                in[b] = t < 16 ? _mm_loadu_ps(p) : F(_mm_loadl_epi64((const vi*)(const void*)p));
            }
            cosine_32(in, y);
            for (uint32_t i = 0; i < 32; i++) r[i] = plus_zero(y[i > 0 && i < 16 ? 16 - i : i]);    /* 1..15 are kept backwards */
            for (uint32_t i = 0; i < 32; i += 4) {
                vf a = r[i], b = r[i + 1], e = r[i + 2], f = r[i + 3];
                TRANSPOSE4(a, b, e, f);
                _mm_storeu_ps(rows[ch][t] + i, a); _mm_storeu_ps(rows[ch][t + 1] + i, b);
                _mm_storeu_ps(rows[ch][t + 2] + i, e); _mm_storeu_ps(rows[ch][t + 3] + i, f);
            }
        }
    uint32_t at = ls_u32(c, synth);
    for (uint32_t t = 0; t < SLOTS; t++) {
        vf a[4], b[4], s[2][8];
        at = (at - 32) & 511;
        for (uint32_t ch = 0; ch < channels; ch++) {
            memcpy(d->ring[ch] + at, rows[ch][t], 128);
            if (channels == 1) {
                vf p[8][16];
                products(d->ring[0], at, p);
                sums_in_double(p, a, b);
            } else {
#if !defined(__FMA__)
                row_to_double(d, ch, at);
                if (LIKELY(!d->tiny)) window_sums_d(d->ring_d[ch], at, a, b);
                else
#endif
                window_sums(d->ring[ch], at, a, b);
            }
            in_order(a, b, s[ch]);
        }
        vi* const to = (vi*)(void*)(c->ls + out);
        if (channels == 1) {
            for (uint32_t i = 0; i < 8; i++) _mm_storeu_si128(to + i, swap(I(s[0][i])));
        } else {
            for (uint32_t i = 0; i < 8; i++) {
                _mm_storeu_si128(to + 2 * i, swap(I(_mm_unpacklo_ps(s[0][i], s[1][i]))));
                _mm_storeu_si128(to + 2 * i + 1, swap(I(_mm_unpackhi_ps(s[0][i], s[1][i]))));
            }
        }
        out += 128 * channels;
    }
    ls_put32(c, synth, at);
    return out;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* 0xB2A0(r3 = D, r4 = the samples, r5 = channels interleaved) -> 0                                                    */
/* ------------------------------------------------------------------------------------------------------------------ */
/* numbers that the bounds at the top hold for: 0, or up to 2^60 */
static int tame(const float* v, uint32_t n)
{
    vi most = _mm_setzero_si128();
    for (uint32_t i = 0; i < n; i += 4) most = _mm_max_epi32(most, _mm_and_si128(I(_mm_loadu_ps(v + i)), _mm_set1_epi32(0x7FFFFFFF)));
    return !_mm_movemask_epi8(_mm_cmpgt_epi32(most, _mm_set1_epi32(0x5D800000)));
}

static int decode(spu_context* ctx)
{
    dec_t j;
    const uint32_t d = ctx->gpr[3]._u32[0], samples = ctx->gpr[4]._u32[0], sp = ctx->gpr[1]._u32[0];

    /* what it does not know */
    if ((d & 3u) || (samples & 15u) || (sp & 15u) || !ctx->gpr[5]._u32[0]) return 0;
    if (d < 0x1D900 || d > 0x40000u - D_SIZE || sp > 0x40000u - 32u || sp < STACK) return 0;
    const uint32_t header = d + D_HEADER, reader = d + D_BITS, channels = ls_u32(ctx, header + H_MODE);
    if (channels < 1 || channels > 2) return 0;
    const uint32_t granules = ls_u8(ctx, header + H_MPEG1) ? 2 : 1, size = 128 * SLOTS * channels * granules;
    const uint32_t version = ls_u32(ctx, header + H_VERSION), rate = ls_u32(ctx, header + H_RATE);
    if (version > 2 || rate > 2) return 0;
    if (samples < 0x1D900 || samples > 0x40000u - size) return 0;
    if (samples < d + D_SIZE && d < samples + size) return 0;
    if ((sp + 32 > d && sp - STACK < d + D_SIZE) || (sp + 32 > samples && sp - STACK < samples + size)) return 0;
    const uint32_t bytes = ls_u32(ctx, reader + B_BYTES), data = ls_u32(ctx, reader + B_DATA);
    if (bytes < 8 || bytes > 0x8000 || (bytes & (bytes - 1)) || ls_u32(ctx, reader + B_SIZE) != 8 * bytes) return 0;
    if (ls_u32(ctx, reader + B_AT) >= 8 * bytes || data > 0x40000u - bytes) return 0;
    if ((data < d + D_SIZE && d < data + bytes) || (data < samples + size && samples < data + bytes) || (sp + 32 > data && sp - STACK < data + bytes)) return 0;
    if (ls_u32(ctx, d + D_ONE_SUM) || ls_u32(ctx, d + D_SHIFT) || ls_u32(ctx, d + D_SHIFT_2)) return 0;
    if (ls_u32(ctx, d + D_SYNTH + S_SHIFT) || ls_u32(ctx, d + D_SYNTH + S_ONE_SUM) || (ls_u32(ctx, d + D_SYNTH) & ~480u)) return 0;
    if (ls_u32(ctx, ls_u32(ctx, d + D_KIND_2) + 112) != channels || ls_u32(ctx, ls_u32(ctx, d + D_SYNTH + S_KIND)) != channels) return 0;
    for (uint32_t ch = 0; ch < channels; ch++) {
        for (uint32_t gr = 0; gr < granules; gr++)
            if (ls_u32(ctx, d + D_GRANULE + 232 * ch + 108 * gr + G_BLOCK) > 3 || ls_u32(ctx, d + D_GRANULE + 232 * ch + 108 * gr + G_BOOK_4) > 1) return 0;
        from_ls(j.ring[ch], ctx, d + D_SYNTH + S_RING + 2048 * ch, 512);
        if (!tame(j.ring[ch], 512)) return 0;
        from_ls(j.x[ch], ctx, d + D_OVERLAP + 4 * LINES * ch, LINES);
        if (!tame(j.x[ch], LINES)) return 0;
    }

    /* From here on it is sure to succeed. */
    if (UNLIKELY(!__atomic_load_n(&g_ready, __ATOMIC_ACQUIRE))) make_tables(ctx);
    j.d = d; j.header = header; j.reader = reader; j.channels = channels;
    j.bands = T_BANDS + 444 * version + 148 * rate;
    j.has_short_temp = j.has_long_temp = 0;
    spectrum_from_ls(&j, ctx);
#if !defined(__FMA__)
    j.tiny = 0;
    if (channels == 2)
        for (uint32_t ch = 0; ch < 2; ch++)
            for (uint32_t at = 0; at < 512; at += 32) row_to_double(&j, ch, at);
#endif
    /* the frame of the original, for the functions it calls */
    const u128 r0 = ctx->gpr[0], r1 = ctx->gpr[1];
    ls_put_quad(ctx, sp + 16, spu__xl(r0));
    ctx->gpr[1] = spu_ai(r1, -FRAME);
    ls_put_quad(ctx, sp - FRAME, spu__xl(r1));

    uint32_t out = samples;
    for (uint32_t gr = 0; gr < granules; gr++) {
        for (uint32_t ch = 0; ch < channels; ch++) {
            const uint32_t g = d + D_GRANULE + 232 * ch + 108 * gr, f = d + D_FACTORS + 392 * ch, n = d + D_LINES + 4 * LINES * ch;
            scale_factors(&j, ctx, gr, ch, g, f);
            lines(&j, ctx, g, n);
            spectrum(&j, ctx, ch, g, f, n);
        }
        stereo(&j, ctx, d + D_GRANULE + 108 * gr, d + D_GRANULE + 232 + 108 * gr, d + D_FACTORS + 392);
        for (uint32_t ch = 0; ch < channels; ch++) {
            const uint32_t g = d + D_GRANULE + 232 * ch + 108 * gr;
            if (ls_block_short(ctx, g)) order_short(&j, ctx, j.x[ch], g);
            hybrid(&j, ctx, ch, g, borders(&j, ctx, j.x[ch], g));
        }
        out = filter_bank(&j, ctx, out);
    }

    /* what the original leaves in the state besides */
    spectrum_to_ls(&j, ctx);
    for (uint32_t ch = 0; ch < channels; ch++) {
        for (uint32_t t = 0; t < SLOTS; t++)
            for (uint32_t b = 0; b < BANDS; b++)
                memcpy(ctx->ls + d + D_SLOTS + 4 * LINES * ch + 128 * t + 4 * b, ctx->ls + d + D_SPECTRUM + 4 * LINES * ch + 72 * b + 4 * t, 4);
        to_ls(ctx, d + D_SYNTH + S_RING + 2048 * ch, j.ring[ch], 512);
    }
    if (j.has_short_temp) to_ls(ctx, d + D_SHORT_TEMP, j.short_temp, 36);
    if (j.has_long_temp) {
        to_ls(ctx, d + D_LONG_TEMP, j.long_temp, 16);
        for (uint32_t i = 16; i < 18; i++) ls_put32(ctx, d + D_LONG_TEMP + 4 * i, (uint32_t)_mm_cvtsi128_si32(I(_mm_load_ss(&j.long_temp[i]))));
    }
    ctx->gpr[0] = r0; ctx->gpr[1] = r1;
    ctx->gpr[3] = spu__xs(_mm_setzero_si128());
    if (g_spu_jobrec_mode) spu_native_dead_ls(sp - STACK, sp);     /* the stack below the caller */
    return 1;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Bytes on their way through the rings: the original takes a bit reader's step for each byte, 60 instructions.          */
/* ------------------------------------------------------------------------------------------------------------------ */
typedef struct { uint32_t at_ls, bytes, left, at, data; } ring_t;       /* left: bits that are in it */
static inline int overlap(uint32_t a, uint32_t a_size, uint32_t b, uint32_t b_size) { return a < b + b_size && b < a + a_size; }
static int ring_open(const spu_context* c, uint32_t at_ls, ring_t* r)
{
    if ((at_ls & 3u) || at_ls > 0x40000u - 40u) return 0;
    r->at_ls = at_ls;
    r->bytes = ls_u32(c, at_ls + B_BYTES);
    r->left = ls_u32(c, at_ls + B_LEFT);
    r->at = ls_u32(c, at_ls + B_FILLED);
    r->data = ls_u32(c, at_ls + B_DATA);
    return r->bytes >= 8 && r->bytes <= 0x8000 && !(r->bytes & (r->bytes - 1)) && ls_u32(c, at_ls + B_SIZE) == 8 * r->bytes && r->left <= 8 * r->bytes &&
           r->at < r->bytes && r->data <= 0x40000u - r->bytes && !overlap(r->data, r->bytes, at_ls, 40);
}
/* Is [a, a + size) apart from the ring and from the stack? */
static int apart(const ring_t* r, uint32_t sp, uint32_t a, uint32_t size)
{
    return !overlap(a, size, r->at_ls, 40) && !overlap(a, size, r->data, r->bytes) && !overlap(a, size, sp - COPY_STACK, COPY_STACK + 32);
}
static void ring_filled(spu_context* c, const ring_t* r, uint32_t n)
{
    ls_put32(c, r->at_ls + B_LEFT, r->left + 8 * n);
    ls_put32(c, r->at_ls + B_FILLED, (r->at + n) & (r->bytes - 1));
}
static int copied(spu_context* c, uint32_t sp, int32_t n)
{
    ls_put_quad(c, sp + 16, spu__xl(c->gpr[0]));
    c->gpr[3] = spu_make_preferred_u32(n > 0 ? (uint32_t)n : 0u);
    if (g_spu_jobrec_mode) spu_native_dead_ls(sp - COPY_STACK, sp);
    return 1;
}
static inline int32_t least(int32_t a, int32_t b) { return a < b ? a : b; }

/* 0x57F0(r3 = ring, r4 = bytes, r5 = how many) -> how many there was room for */
static int bytes_to_ring(spu_context* c)
{
    const uint32_t from = c->gpr[4]._u32[0], sp = c->gpr[1]._u32[0];
    ring_t to;
    if ((sp & 15u) || sp < COPY_STACK || sp > 0x40000u - 32u || !ring_open(c, c->gpr[3]._u32[0], &to)) return 0;
    if (overlap(to.at_ls, 40, sp - COPY_STACK, COPY_STACK + 32) || overlap(to.data, to.bytes, sp - COPY_STACK, COPY_STACK + 32)) return 0;
    const int32_t n = least((int32_t)c->gpr[5]._u32[0], (int32_t)(8 * to.bytes - to.left) / 8);
    if (n > 0) {
        if (from > 0x40000u - (uint32_t)n || !apart(&to, sp, from, (uint32_t)n)) return 0;
        const uint32_t first = (uint32_t)n < to.bytes - to.at ? (uint32_t)n : to.bytes - to.at;
        memcpy(c->ls + to.data + to.at, c->ls + from, first);
        memcpy(c->ls + to.data, c->ls + from + first, (uint32_t)n - first);
        ring_filled(c, &to, (uint32_t)n);
    }
    return copied(c, sp, n);
}

/* 0x5960(r3 = ring, r4 = another one, read from any bit on, r5 = how many bytes) -> how many there were, and room for */
static int ring_to_ring(spu_context* c)
{
    const uint32_t sp = c->gpr[1]._u32[0];
    ring_t to, from;
    if ((sp & 15u) || sp < COPY_STACK || sp > 0x40000u - 32u || !ring_open(c, c->gpr[3]._u32[0], &to) || !ring_open(c, c->gpr[4]._u32[0], &from)) return 0;
    if (!apart(&to, sp, from.at_ls, 40) || !apart(&to, sp, from.data, from.bytes) || !apart(&from, sp, to.at_ls, 40) || !apart(&from, sp, to.data, to.bytes)) return 0;
    const uint32_t bit = ls_u32(c, from.at_ls + B_AT);
    if (bit >= 8 * from.bytes) return 0;
    const int32_t n = least((int32_t)c->gpr[5]._u32[0], least((int32_t)from.left / 8, (int32_t)(8 * to.bytes - to.left) / 8));
    if (n > 0) {
        const uint8_t* const in = c->ls + from.data;
        uint8_t* const out = c->ls + to.data;
        const uint32_t shift = bit & 7u, in_last = from.bytes - 1, out_last = to.bytes - 1;
        uint32_t i = bit >> 3, o = to.at;
        for (uint32_t left = (uint32_t)n; left;) {              /* up to where one of them begins again */
            uint32_t some = left;
            if (some > to.bytes - o) some = to.bytes - o;
            if (some > from.bytes - i) some = from.bytes - i;
            if (!shift) memcpy(out + o, in + i, some);
            else {
                for (uint32_t k = 0; k + 1 < some; k++) out[o + k] = (uint8_t)(in[i + k] << shift | in[i + k + 1] >> (8 - shift));
                out[o + some - 1] = (uint8_t)(in[i + some - 1] << shift | in[(i + some) & in_last] >> (8 - shift));
            }
            i = (i + some) & in_last;
            o = (o + some) & out_last;
            left -= some;
        }
        ring_filled(c, &to, (uint32_t)n);
        ls_put32(c, from.at_ls + B_LEFT, from.left - 8 * (uint32_t)n);
        ls_put32(c, from.at_ls + B_USED, ls_u32(c, from.at_ls + B_USED) + 8 * (uint32_t)n);
        ls_put32(c, from.at_ls + B_AT, (bit + 8 * (uint32_t)n) & (8 * from.bytes - 1));
    }
    return copied(c, sp, n);
}

SPU_NATIVE(jobmod_cbe85abb417c_e12058, 0xB2A0, decode)
SPU_NATIVE(jobmod_cbe85abb417c_e12058, 0x57F0, bytes_to_ring)
SPU_NATIVE(jobmod_cbe85abb417c_e12058, 0x5960, ring_to_ring)
