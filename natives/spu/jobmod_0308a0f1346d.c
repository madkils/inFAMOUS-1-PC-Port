/* jobmod_0308a0f1346d.c -- the water job: moves the waves on by one step and makes their normal map.
 *
 * WHAT THE JOB DOES
 * The water is a sum of 64 x 32 waves. The state (buffer set 0) holds each wave's phase and amplitude, the time step, and the
 * address of the texture. Row r, column c is the wave with the wave numbers ky = r K (r < 32) or (r - 64) K and kx = c K.
 *
 *   1. omega dt is added to every phase, omega = +-25 sqrt(|k|) with alternating signs; phases stay within -pi..pi;
 *   2. two spectra are formed, the slope of the surface along each axis: amplitude * (sin, -cos)(phase) * ky, and * kx;
 *   3. an inverse real Fourier transform makes 64 x 64 real numbers of each (radix 4 with bit reversal: 64 rows deep, then 32
 *      complex columns wide);
 *   4. the normals: 1 / sqrt(1 + a^2 + b^2), then b and a times that as two 16-bit numbers around 32768, in the order of a
 *      swizzled texture (row = the even bits of the index, column = the odd ones);
 *   5. six smaller levels, each the average of 2 x 2 texels. They lie one behind the other in the game's memory;
 *   6. the phases go back to where parameter 2 says.
 *
 * WHAT RUNS WHEN
 *   run        the whole job on the game's memory (njob.h): the state is read where it is, nothing is copied in, and there is one
 *              pass from it to the finished texture. It declines if the state holds a number far outside of what waves have (512
 *              or more, a time step of 64 s) or if memory is not there.
 *   water_job  0x8E10, the translated job's entry, with the same core: when run() has declined or is off (PS3_PC_FX without
 *              `water`, fx_pc.h). For strange numbers it calls the translated 0x43B0. PS3_SPU_NATIVE=0: the translated code does
 *              everything.
 *
 * HOW IT IS FAST
 *   - Eight waves or rows at a time. A group of eight columns is made in the order that the transform wants (rows bit-reversed),
 *     transformed, and turned round into strips of eight rows; a strip then goes through the transform along the rows and straight
 *     into the normals and the first smaller level.
 *   - What does not change from frame to frame (omega, wave numbers, rotations) is computed once.
 *
 * WHAT DIFFERS FROM THE PS3
 * Sums are rounded, not cut off, and roots are taken by the PC's own instructions: a phase differs by less than 1/100000 of a turn
 * in a step, a texel by 1 of 65536. The waves have the same size, speed and direction at every frame rate.
 */
#include "fx_check.h"

void spu_indirect_branch(spu_context* ctx);

#define likely(x)   __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)
#define INLINE      static inline __attribute__((always_inline))
#define NOINLINE    static __attribute__((noinline))
#define COLD        static __attribute__((noinline, cold))

/* ------------------------------------------------------------------------------------------------------------------ */
/* Layouts                                                                                                             */
/* ------------------------------------------------------------------------------------------------------------------ */
enum {
    ROWS            = 64,
    WAVES           = 32,        /* waves of a row; as many complex numbers, or 64 real ones, after the transform */
    TEXELS          = 64 * 64,

    /* the state (buffer 0) */
    S_PHASE         = 0x0000,    /* float [ROWS][WAVES] */
    S_AMPLITUDE     = 0x2000,
    S_TEXTURE       = 0x4000,
    S_TIME_STEP     = 0x4004,
    STATE_SAVED     = 0x2000,    /* the bytes that go back: the phases */
    STATE_END       = 0x4008,

    LEVELS          = 0x5554,    /* the texture: 64 x 64 texels of 4 bytes, 32 x 32 .. 1 x 1 */

    /* the translated job's own data */
    LS_MAIN         = 0x9000,    /* the address of main's inner function */
    LS_MANAGER      = 0x9120,    /* the job manager's table (the job's argument) */
    LS_STARTED      = 0x9130,
    LS_CLEARED      = 0x9140,    /* variables of the start-up code, never read */
    LS_CLEARED_END  = 0x9540,
    LS_BI_R0        = 0x59A4,    /* a lone `bi r0` of the module (behind the end of 0x55B0) */
    INNER           = 0x4DC8,    /* what LS_MAIN holds */
    WORK            = 0x43B0,    /* the translated function for steps 1 to 5, and where it returns to */
    WORK_BACK       = 0x4E60,

    /* the manager's table */
    M_JOB           = 0x20,      /* -> the job's 32 bytes of arguments */
    M_BUFFER        = 0x34,      /* a buffer of the job: {tag, address} */
    M_READY         = 0x44,      /* the buffers are taken, the next job may load */

    OUT_END         = 0x5000,    /* the job's buffer 1 */
    WORK_END        = 0xD840,    /* and its work area (buffer 2) */
};

/* ------------------------------------------------------------------------------------------------------------------ */
/* Tables                                                                                                              */
/* ------------------------------------------------------------------------------------------------------------------ */
/* sin(n pi / 32), n = 0..16 */
static const float sines[17] = {
    0.0f, 0.0980171412f, 0.195090324f, 0.290284663f, 0.382683426f, 0.471396744f, 0.555570245f, 0.634393275f, 0.707106769f,
    0.773010433f, 0.831469595f, 0.881921291f, 0.923879504f, 0.956940353f, 0.980785251f, 0.99518472f, 1.0f,
};
/* the same for any n >= 0 */
static float sine_of(uint32_t n)
{
    const uint32_t m = n & 31;
    const float v = sines[m <= 16 ? m : 32 - m];
    return n & 32 ? -v : v;
}

static const uint8_t reversed6[64] = {
    0, 32, 16, 48, 8, 40, 24, 56, 4, 36, 20, 52, 12, 44, 28, 60, 2, 34, 18, 50, 10, 42, 26, 58, 6, 38, 22, 54, 14, 46, 30, 62,
    1, 33, 17, 49, 9, 41, 25, 57, 5, 37, 21, 53, 13, 45, 29, 61, 3, 35, 19, 51, 11, 43, 27, 59, 7, 39, 23, 55, 15, 47, 31, 63,
};
static const uint8_t reversed5[32] = {
    0, 16, 8, 24, 4, 20, 12, 28, 2, 18, 10, 26, 6, 22, 14, 30, 1, 17, 9, 25, 5, 21, 13, 29, 3, 19, 11, 27, 7, 23, 15, 31,
};
/* the bits of a number, a gap after each */
static const uint16_t spread[32] = {
    0x000, 0x001, 0x004, 0x005, 0x010, 0x011, 0x014, 0x015, 0x040, 0x041, 0x044, 0x045, 0x050, 0x051, 0x054, 0x055,
    0x100, 0x101, 0x104, 0x105, 0x110, 0x111, 0x114, 0x115, 0x140, 0x141, 0x144, 0x145, 0x150, 0x151, 0x154, 0x155,
};

/* Made when the program starts */
typedef struct { float r, i; } turn_t;          /* a rotation: r + i sqrt(-1) */
static struct {
    float omega[33][WAVES];                     /* row 64 - r is as row r */
    float k[WAVES + 8];                         /* n K */
    turn_t turns[14][3];                        /* block 2, 3 .. 15 of a transform stage: by the angle of one, two and three steps */
    turn_t halves[15];                          /* from 64 real numbers to 32 complex ones, the pair of columns 16 -+ (n + 1): 1/2 - cos / 2 and sin / 2 */
} table __attribute__((aligned(64)));
static int s_on;

__attribute__((constructor)) static void make_tables(void)
{
    static const uint8_t step[14] = { 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15 };       /* times pi / 32 */
    s_on = fx_switch("water");
    for (uint32_t i = 0; i < WAVES + 8; i++) table.k[i] = (float)i * 0x1.9bc658p-8f;           /* 2 pi / 1000 */
    for (uint32_t row = 0; row <= 32; row++)
        for (uint32_t c = 0; c < WAVES; c++)
            table.omega[row][c] = fx_root(fx_root(table.k[row] * table.k[row] + table.k[c] * table.k[c])) * ((row + c) & 1 ? 25.0f : -25.0f);
    for (uint32_t k = 0; k < 14; k++)
        for (uint32_t i = 0; i < 3; i++) {
            const uint32_t n = step[k] * (i + 1);
            table.turns[k][i].r = sine_of(n + 16);
            table.turns[k][i].i = sine_of(n);
        }
    for (uint32_t n = 1; n <= 15; n++) {
        table.halves[n - 1].r = 0.5f - 0.5f * sine_of(n + 16);
        table.halves[n - 1].i = 0.5f * sine_of(n);
    }
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Steps 1 and 2: the waves                                                                                            */
/* ------------------------------------------------------------------------------------------------------------------ */
typedef struct { f8 re[ROWS], im[ROWS]; } spectrum_t;                               /* eight columns */
typedef struct { float a_re[WAVES][8], a_im[WAVES][8], b_re[WAVES][8], b_im[WAVES][8]; } strip_t;   /* eight rows */

INLINE f8 load_be(const uint8_t* p) { return f8_as(i8_swap(i8_load(p))); }

/* Eight columns from `column` on, the rows in bit-reversed order. Returns the greatest number met (the bits, without its sign:
 * they are in the same order, and what is no number is above all others). */
NOINLINE i8x waves(const uint8_t* state, uint8_t* phases, float time_step, uint32_t column, spectrum_t* a, spectrum_t* b, i8x most)
{
    const f8 sign = f8_signs(), kx = f8_load(table.k + column), dt = f8_all(time_step);
    for (uint32_t i = 0; i < ROWS; i++) {
        const uint32_t row = reversed6[i], offset = (row * WAVES + column) * 4;
        const f8 ky = f8_all(row < 32 ? table.k[row] : -table.k[64 - row]);
        const f8 before = load_be(state + S_PHASE + offset), amplitude = load_be(state + S_AMPLITUDE + offset);
        most = i8_max(most, i8_max(i8_as(f8_andnot(sign, before)), i8_as(f8_andnot(sign, amplitude))));

        f8 phase = f8_mad(dt, f8_load(table.omega[row < 32 ? row : 64 - row] + column), before);
        /* less the nearest number of whole turns (two parts: the first one's products are exact) */
        const f8 turns = f8_mul(phase, f8_all(0.159154943f));
        const f8 n = f8_of(f8_whole(f8_add(turns, f8_or(f8_and(turns, sign), f8_all(0.5f)))));
        phase = f8_nms(n, f8_all(-1.74845553e-7f), f8_nms(n, f8_all(6.28318548f), phase));
        i8_store(phases + offset, i8_swap(i8_as(phase)));

        f8 s, c;
        f8_sincos(phase, &s, &c);
        s = f8_mul(amplitude, s);
        c = f8_mul(amplitude, f8_xor(c, sign));
        a->re[i] = f8_mul(s, ky);
        a->im[i] = f8_mul(c, ky);
        b->re[i] = f8_mul(s, kx);
        b->im[i] = f8_mul(c, kx);
    }
    return most;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Step 3: the transform                                                                                               */
/* ------------------------------------------------------------------------------------------------------------------ */
/* (r p + i q, r q - i p) */
INLINE void turn(const turn_t* w, f8 p, f8 q, f8* re, f8* im)
{
    const f8 r = f8_all(w->r), i = f8_all(w->i);
    *re = f8_mad(r, p, f8_mul(i, q));
    *im = f8_nms(i, p, f8_mul(r, q));
}

/* Four numbers, l apart. The three kinds of block: the first of a stage, the second (an eighth of a turn), the others. */
#define TAKE_FOUR                                                                                        \
    const f8 x0r = f8_add(re[0], re[l]), x0i = f8_add(im[0], im[l]);                                     \
    const f8 x1r = f8_sub(re[0], re[l]), x1i = f8_sub(im[0], im[l]);                                     \
    const f8 x2r = f8_add(re[2 * l], re[3 * l]), x2i = f8_add(im[2 * l], im[3 * l]);                     \
    const f8 x3r = f8_sub(re[2 * l], re[3 * l]), x3i = f8_sub(im[2 * l], im[3 * l]);                     \
    re[0] = f8_add(x0r, x2r);                                                                            \
    im[0] = f8_add(x0i, x2i)

INLINE void four_first(f8* re, f8* im, uint32_t l)
{
    TAKE_FOUR;
    re[2 * l] = f8_sub(x0r, x2r);
    im[2 * l] = f8_sub(x0i, x2i);
    re[l] = f8_add(x1r, x3i);
    im[l] = f8_sub(x1i, x3r);
    re[3 * l] = f8_sub(x1r, x3i);
    im[3 * l] = f8_add(x1i, x3r);
}

INLINE void four_second(f8* re, f8* im, uint32_t l)
{
    TAKE_FOUR;
    const f8 w = f8_all(0x1.6a09e8p-1f);
    re[2 * l] = f8_sub(x0i, x2i);
    im[2 * l] = f8_sub(x2r, x0r);
    const f8 p = f8_add(x1r, x3i), q = f8_sub(x1i, x3r);
    re[l] = f8_mul(w, f8_add(p, q));
    im[l] = f8_mul(w, f8_sub(q, p));
    const f8 s = f8_sub(x3i, x1r), t = f8_add(x1i, x3r);
    re[3 * l] = f8_mul(w, f8_add(s, t));
    im[3 * l] = f8_mul(w, f8_sub(s, t));
}

INLINE void four_turned(f8* re, f8* im, uint32_t l, const turn_t* w)
{
    TAKE_FOUR;
    turn(&w[1], f8_sub(x0r, x2r), f8_sub(x0i, x2i), &re[2 * l], &im[2 * l]);
    turn(&w[0], f8_add(x1r, x3i), f8_sub(x1i, x3r), &re[l], &im[l]);
    turn(&w[2], f8_sub(x1r, x3i), f8_add(x1i, x3r), &re[3 * l], &im[3 * l]);
}

/* One stage of a transform of n numbers. */
INLINE void stage(f8* re, f8* im, uint32_t n, uint32_t l)
{
    const uint32_t m = 4 * l;
    for (uint32_t i = 0; i < l; i++) four_first(re + i, im + i, l);
    if (m < n) for (uint32_t i = m; i < m + l; i++) four_second(re + i, im + i, l);
    for (uint32_t k = 2; k * m < n; k++)
        for (uint32_t i = k * m; i < k * m + l; i++) four_turned(re + i, im + i, l, table.turns[k - 2]);
}

/* Down the 64 rows (which are bit-reversed). */
NOINLINE void transform_rows(spectrum_t* s)
{
    stage(s->re, s->im, 64, 1);
    stage(s->re, s->im, 64, 4);
    stage(s->re, s->im, 64, 16);
}

/* Column 0 comes as the sums of what belongs to rows r and 64 - r: take them apart. (Lane 0, bit-reversed rows.) */
static void split_first_column(spectrum_t* s)
{
    float* const re = (float*)s->re, * const im = (float*)s->im;
    for (uint32_t r = 1; r < 32; r++) {
        const uint32_t i = reversed6[r] * 8u, k = reversed6[64 - r] * 8u;
        const float re_i = re[i], re_k = re[k], im_i = im[i], im_k = im[k];
        re[i] = re_i + re_k;
        re[k] = re_i - re_k;
        im[i] = im_i + im_k;
        im[k] = im_k - im_i;
    }
}

/* Along eight rows: 32 complex numbers each, to 64 real ones, the even ones in re. */
INLINE void transform_strip(const float (*from_re)[8], const float (*from_im)[8], f8* to_re, f8* to_im)
{
    f8 re[WAVES], im[WAVES];
    const f8 first = f8_load(from_re[0]);
    im[0] = f8_mul(f8_sub(first, f8_load(from_im[0])), f8_all(0.5f));
    re[0] = f8_sub(first, im[0]);
    re[1] = f8_load(from_re[16]);                                    /* 16 = 1 reversed */
    im[1] = f8_load(from_im[16]);
    for (uint32_t n = 1; n < 16; n++) {
        const uint32_t i = 16 - n, k = 16 + n;
        const f8 re_i = f8_load(from_re[i]), im_i = f8_load(from_im[i]), re_k = f8_load(from_re[k]), im_k = f8_load(from_im[k]);
        f8 yr, yi;
        turn(&table.halves[n - 1], f8_sub(re_i, re_k), f8_add(im_i, im_k), &yr, &yi);
        re[reversed5[i]] = f8_sub(re_i, yr);
        im[reversed5[i]] = f8_sub(im_i, yi);
        re[reversed5[k]] = f8_add(re_k, yr);
        im[reversed5[k]] = f8_sub(im_k, yi);
    }
    stage(re, im, 32, 1);
    stage(re, im, 32, 4);
    for (uint32_t i = 0; i < 16; i++) {
        to_re[i] = f8_add(re[i], re[i + 16]);
        to_im[i] = f8_add(im[i], im[i + 16]);
        to_re[i + 16] = f8_sub(re[i], re[i + 16]);
        to_im[i + 16] = f8_sub(im[i], im[i + 16]);
    }
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Step 4: the normals                                                                                                 */
/* ------------------------------------------------------------------------------------------------------------------ */
/* 32768 - 32767 a / sqrt(1 + a^2 + b^2), and the same for b */
INLINE void normals(f8 a, f8 b, i8x* out_a, i8x* out_b)
{
    const f8 v = f8_mad(b, b, f8_mad(a, a, f8_all(1.0f))), e = f8_per_root(v);
    const f8 size = f8_mul(f8_mul(e, f8_all(32767.0f)), f8_nms(f8_mul(v, f8_all(0.5f)), f8_mul(e, e), f8_all(1.5f)));
    *out_a = f8_whole(f8_nms(size, a, f8_all(32768.0f)));
    *out_b = f8_whole(f8_nms(size, b, f8_all(32768.0f)));
}

/* The texels {b, a} of eight rows from `row` on, and the averages of 2 x 2 of them. Two rows by two columns are four texels
 * one behind the other. */
INLINE void texels(const f8* a_re, const f8* a_im, const f8* b_re, const f8* b_im, uint32_t row, uint8_t* level0, uint8_t* level1)
{
    const __m128i swap = _mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14);
    const __m128i pick = _mm_setr_epi8(1, 0, 9, 8, 5, 4, 13, 12, -1, -1, -1, -1, -1, -1, -1, -1);
    for (uint32_t c = 0; c < WAVES; c++) {
        const uint32_t block = spread[row >> 1] | (uint32_t)spread[c] << 1;
        i8x a0, b0, a1, b1;                                         /* the even column, the odd one */
        normals(a_re[c], b_re[c], &a0, &b0);
        normals(a_im[c], b_im[c], &a1, &b1);
        const f8 even = f8_as(i8_or(b0, i8_left(a0, 16))), odd = f8_as(i8_or(b1, i8_left(a1, 16)));
        const f8 sum_a = f8_as(i8_add(a0, a1)), sum_b = f8_as(i8_add(b0, b1));
        for (uint32_t half = 0; half < 2; half++) {                 /* rows 0..3, rows 4..7: four blocks on */
            uint8_t* const to = level0 + (block + 4 * half) * 16, * const small = level1 + (block + 4 * half) * 4;
#define HALF(v) _mm_castps_si128(half ? f8_high(v) : f8_low(v))
            const __m128i e = HALF(even), o = HALF(odd), sum = _mm_hadd_epi32(HALF(sum_b), HALF(sum_a));
#undef HALF
            _mm_storeu_si128((__m128i*)(void*)to, _mm_shuffle_epi8(_mm_unpacklo_epi64(e, o), swap));
            _mm_storeu_si128((__m128i*)(void*)(to + 16), _mm_shuffle_epi8(_mm_unpackhi_epi64(e, o), swap));
            _mm_storel_epi64((__m128i*)(void*)small, _mm_shuffle_epi8(_mm_srli_epi32(sum, 2), pick));
        }
    }
}

NOINLINE void strip(const strip_t* s, uint32_t row, uint8_t* level0, uint8_t* level1)
{
    f8 a_re[WAVES], a_im[WAVES], b_re[WAVES], b_im[WAVES];
    transform_strip(s->a_re, s->a_im, a_re, a_im);
    transform_strip(s->b_re, s->b_im, b_re, b_im);
    texels(a_re, a_im, b_re, b_im, row, level0, level1);
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Step 5: a smaller level                                                                                             */
/* ------------------------------------------------------------------------------------------------------------------ */
/* `count` texels (16, 64, 256 ..) to a quarter of them. */
static void smaller(uint8_t* to, const uint8_t* from, uint32_t count)
{
    const __m128i swap = _mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14), low = _mm_set1_epi32(0xFFFF);
    for (uint32_t i = 0; i < count; i += 16, from += 64, to += 16) {
        __m128i x[4];
        for (int k = 0; k < 4; k++) x[k] = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(from + k * 16)), swap);
        const __m128i b = _mm_hadd_epi32(_mm_hadd_epi32(_mm_and_si128(x[0], low), _mm_and_si128(x[1], low)),
                                         _mm_hadd_epi32(_mm_and_si128(x[2], low), _mm_and_si128(x[3], low)));
        const __m128i a = _mm_hadd_epi32(_mm_hadd_epi32(_mm_srli_epi32(x[0], 16), _mm_srli_epi32(x[1], 16)),
                                         _mm_hadd_epi32(_mm_srli_epi32(x[2], 16), _mm_srli_epi32(x[3], 16)));
        const __m128i mean = _mm_or_si128(_mm_srli_epi32(b, 2), _mm_slli_epi32(_mm_srli_epi32(a, 2), 16));
        _mm_storeu_si128((__m128i*)to, _mm_shuffle_epi8(mean, swap));
    }
}

/* 4 texels to the last one. */
static void smallest(uint8_t* to, const uint8_t* from)
{
    uint32_t b = 0, a = 0;
    for (int i = 0; i < 4; i++) {
        b += (uint32_t)from[i * 4] << 8 | from[i * 4 + 1];
        a += (uint32_t)from[i * 4 + 2] << 8 | from[i * 4 + 3];
    }
    b >>= 2; a >>= 2;
    to[0] = (uint8_t)(b >> 8); to[1] = (uint8_t)b; to[2] = (uint8_t)(a >> 8); to[3] = (uint8_t)a;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The whole step                                                                                                      */
/* ------------------------------------------------------------------------------------------------------------------ */
typedef struct {
    strip_t strips[ROWS / 8];
    uint8_t phases[STATE_SAVED];
    uint8_t levels[(LEVELS + 63) & ~63];
    uint8_t seam[(STATE_END + 63) & ~63];       /* a state that lies in two pieces */
} __attribute__((aligned(64))) work_t;
static work_t* get_work(void)
{
    static FX_TLS work_t* work;
    if (!work) work = (work_t*)_mm_malloc(sizeof *work, 64);
    return work;
}

/* w->phases and w->levels from the state; 0 = it holds numbers that waves do not have */
static int step_waves(work_t* w, const uint8_t* state)
{
    const float time_step = fx_f32(state + S_TIME_STEP);
    if (!(__builtin_fabsf(time_step) < 64.0f)) return 0;
    i8x most = i8_all(0);
    for (uint32_t column = 0; column < WAVES; column += 8) {
        spectrum_t a, b;
        most = waves(state, w->phases, time_step, column, &a, &b, most);
        if (column == 0) { split_first_column(&a); split_first_column(&b); }
        transform_rows(&a);
        transform_rows(&b);
        for (uint32_t row = 0; row < ROWS; row += 8) {
            strip_t* const s = &w->strips[row / 8];
            f8* const from[4] = { a.re + row, a.im + row, b.re + row, b.im + row };
            float (* const to[4])[8] = { s->a_re + column, s->a_im + column, s->b_re + column, s->b_im + column };
            for (uint32_t k = 0; k < 4; k++) {
                f8_transpose(from[k]);
                for (uint32_t i = 0; i < 8; i++) f8_store(to[k][i], from[k][i]);
            }
        }
    }
    if (f8_mask(f8_as(i8_gt(i8_as(f8_all(512.0f)), most))) != 255) return 0;

    uint8_t* level = w->levels;
    uint32_t size = TEXELS * 4;
    for (uint32_t row = 0; row < ROWS; row += 8) strip(&w->strips[row / 8], row, level, level + size);
    for (level += size, size >>= 2; size > 16; level += size, size >>= 2) smaller(level + size, level, size / 4);
    smallest(level + size, level);
    return 1;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* For the check (fx_check.h)                                                                                          */
/* ------------------------------------------------------------------------------------------------------------------ */
/* Texels are numbers of 16 bits around 0x8000. 0x7FFF and 0x8000 are neighbours here, but not for a mark that takes its two bytes for
 * a half float or a number with a sign: these two are not compared. */
FX_COLD void mark_texels(uint8_t* m, const uint8_t* p, uint32_t size)
{
    for (uint32_t i = 0; i < size; i += 2) {
        const uint32_t v = fx_u16(p + i);
        memset(m + i, v == 0x7FFFu || v == 0x8000u ? FX_NOBODY : FX_HALF, 2);
    }
}
/* phases: a turn is from -pi to pi */
FX_COLD void mark_phases(uint8_t* m, const uint8_t* p)
{
    for (uint32_t i = 0; i < STATE_SAVED; i += 4)
        memset(m + i, fx_is_near(fx_f32(p + i), 3.14159265f, 1.0e-4f) ? FX_NOBODY : FX_FLOAT, 4);
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The job on the game's memory                                                                                        */
/* ------------------------------------------------------------------------------------------------------------------ */
static int run_water(wws_njob* nj, work_t* w)
{
    fx_input in;
    if (!nj->params || nj->params_len < 12) return fx_decline(nj, FX_PARAMS, 0, nj->params_len);
    const uint32_t result = fx_u32(nj->params + 8);
    if (!fx_open(&in, nj, 0)) return 0;
    const uint8_t* const state = fx_see(&in, 0, STATE_END, w->seam, sizeof w->seam);
    if (!state || (result & 15u)) return fx_decline(nj, FX_ADDRESS, result, in.size);
    const uint32_t texture = fx_u32(state + S_TEXTURE);
    if (!texture || (texture & 15u)) return fx_decline(nj, FX_ADDRESS, texture, LEVELS);
    if (!step_waves(w, state)) return fx_decline(nj, FX_NUMBER, in.piece[0].ea, STATE_END);

    uint8_t* m = fx_marks(nj, LEVELS);
    if (m) mark_texels(m, w->levels, LEVELS);
    fx_put(nj, texture, w->levels, LEVELS & ~15u, m);
    nj->put(nj, texture + (LEVELS & ~15u), w->levels + (LEVELS & ~15u), LEVELS & 15u, m ? m + (LEVELS & ~15u) : NULL);
    m = fx_marks(nj, STATE_SAVED);
    if (m) mark_phases(m, w->phases);
    fx_put_last(nj, result, w->phases, STATE_SAVED, m);
    return 1;
}
static int run(wws_njob* nj)
{
    fx_run_begins(nj);
    work_t* const w = s_on ? get_work() : NULL;
    if (!w) return 0;
    const unsigned floats = fx_floats_on();
    const int done = run_water(nj, w);
    fx_floats_off(floats);
    return done;
}
SPU_NJOB(jobmod_0308a0f1346d_e4e10, "water", run, 0x1, WWS_NMOD_ANY_ORDER | WWS_NMOD_ANY_SPLIT | WWS_NMOD_MARKED, .rel = 0.0f, .abs = 1e-5f, .reasons = fx_reasons)

/* ------------------------------------------------------------------------------------------------------------------ */
/* The same as the translated job's entry: DMA, interrupts, the job manager                                            */
/* ------------------------------------------------------------------------------------------------------------------ */
typedef struct {
    spu_context* c;
    uint8_t* ls;
    int exact;                                  /* recorder on: every command as the SPU issues it */
    uint32_t sp;                                /* the stack pointer the job came with */
} job_t;

INLINE uint32_t rd32(const job_t* j, uint32_t a) { return fx_u32(j->ls + (a & 0x3FFFCu)); }

#define WRCH(c, ch, v) spu_wrch((c), (ch), spu_make_preferred_u32(v))

/* The job manager's interrupt (its DMA lists for the next job stall and notify). The SPU code opens a window for it
 * after every channel sequence; pc = where that window is. The handler runs from a call of a lone `bi r0`; srr0 is then
 * left as the SPU code's own window leaves it. */
COLD void take_interrupt(job_t* j, uint32_t pc)
{
    spu_context* const ctx = j->c;
    const u128 link = ctx->gpr[0];
    const uint32_t srr0 = ctx->srr0;
    const int32_t img = (int32_t)ctx->image_id;
    ctx->srr0 = 0xFFFFFFFFu;
    ctx->gpr[0] = spu_link(LS_BI_R0 - 4);
    ctx->pc = LS_BI_R0;
    g_spu_trampoline_fn = spu_indirect_branch;
    ctx->host_depth++;
    spu_drain_call(ctx, LS_BI_R0 - 4);
    ctx->host_depth--;
    spu_img_restore(ctx, img);
    ctx->gpr[0] = link;
    ctx->srr0 = ctx->srr0 == 0xFFFFFFFFu ? srr0 : pc;       /* (it may have been put off: nothing happened then) */
    if (j->exact) spu_native_dead_ls(0x3F9C0, 0x3FEC0);     /* the handler's save area, 16 bytes for each of r0..r79 of the code it interrupted */
}

INLINE void window(job_t* j, uint32_t pc)
{
    spu_context* const c = j->c;
    c->int_enable = 1;
    if (unlikely(spu_ev_get(c) & c->event_mask) && !c->irq_saved) take_interrupt(j, pc);
}

static void put(job_t* j, uint32_t lsa, uint32_t ea, uint32_t size, uint32_t tag)
{
    spu_context* const c = j->c;
    c->int_enable = 0;
    WRCH(c, MFC_LSA, lsa);
    WRCH(c, MFC_EAL, ea);
    WRCH(c, MFC_Size, size);
    WRCH(c, MFC_TagID, tag);
    WRCH(c, MFC_Cmd, 0x20);
    c->int_enable = 1;
}

/* Nothing to wait for unless each command is issued: a PUT is done when the command is. */
static void tag_wait(job_t* j, uint32_t tag, uint32_t pc)
{
    spu_context* const c = j->c;
    if (likely(!j->exact)) return;
    const uint32_t mask = 1u << (tag & 31);
    for (;;) {
        c->int_enable = 0;
        WRCH(c, MFC_WrTagMask, mask);
        WRCH(c, MFC_WrTagUpdate, 1);
        const u128 stat = spu_rdch(c, MFC_RdTagStat);
        window(j, pc);
        if (stat._u32[0] == mask) return;
    }
}

/* A call of the function at fn that returns to `link`. */
static void call(job_t* j, uint32_t fn, uint32_t link)
{
    spu_context* const ctx = j->c;
    spu_native_call(ctx, fn, link);
}

typedef struct { uint32_t tag, lsa; } buffer_t;
static buffer_t job_buffer(job_t* j, uint32_t which, int32_t r6, uint32_t link)
{
    spu_context* const ctx = j->c;
    ctx->int_enable = 0;                                    /* the manager must not be interrupted in its functions */
    ctx->gpr[3] = spu_il(0);
    ctx->gpr[4] = spu_il((int32_t)which);
    ctx->gpr[5] = spu_il(0);
    ctx->gpr[6] = spu_il(r6);
    call(j, rd32(j, rd32(j, LS_MANAGER) + M_BUFFER), link);
    const buffer_t b = { ctx->gpr[3]._u32[0] & 0xFFFF, ctx->gpr[3]._u32[1] >> 16 << 2 };
    window(j, link + 0x10);
    return b;
}

static void water(job_t* j, buffer_t state_buffer, buffer_t out_buffer, buffer_t work_buffer)
{
    spu_context* const ctx = j->c;
    const uint32_t state_at = state_buffer.lsa & 0x3FFFFu, out_at = out_buffer.lsa & 0x3FFFFu, work_at = work_buffer.lsa & 0x3FFFFu;
    work_t* const w = get_work();
    int done = 0;
    if (w && state_at + STATE_END <= 0x40000u && out_at + OUT_END <= 0x40000u && work_at + WORK_END <= 0x40000u) {
        const unsigned floats = fx_floats_on();
        done = step_waves(w, j->ls + state_at);
        fx_floats_off(floats);
    }
    if (unlikely(!done)) {
        const u128 r1 = ctx->gpr[1];
        const uint32_t frame = r1._u32[0];                          /* main's, with the buffers {tag, address} at 0x30 */
        ls_put_quad(ctx, frame + 0x30, _mm_setr_epi32((int)state_buffer.tag, (int)state_buffer.lsa, (int)out_buffer.tag, (int)out_buffer.lsa));
        ctx->gpr[1] = spu_ai(r1, -96);                              /* the frame of 0x4DC8 */
        ls_put_quad(ctx, frame - 96, spu__xl(r1));
        ctx->gpr[3] = spu_make_preferred_u32(state_buffer.lsa);
        ctx->gpr[4] = spu_make_preferred_u32(frame + 0x38);
        ctx->gpr[5] = spu_make_preferred_u32(work_buffer.lsa);
        call(j, WORK, WORK_BACK);
        ctx->gpr[1] = r1;
        return;
    }
    memcpy(j->ls + state_at, w->phases, STATE_SAVED);
    /* the levels, one after the other through the job's own buffer */
    uint32_t ea = fx_u32(j->ls + state_at + S_TEXTURE);
    const uint8_t* from = w->levels;
    for (uint32_t size = TEXELS * 4; size; from += size, ea += size, size >>= 2) {
        memcpy(j->ls + out_at, from, size);
        put(j, out_buffer.lsa, ea, size, out_buffer.tag);
        tag_wait(j, out_buffer.tag, 0x4D70);
    }
}

static int water_job(spu_context* ctx)
{
    if (ctx->gpr[4]._u32[0]) return 0;                              /* the original stops the SPU then */
    if (ls_u32(ctx, LS_MAIN) != INNER) return 0;
    if ((g_spu_jobrec_mode & SPU_JOBREC_RECORD) || fx_ps3_wanted()) return 0;     /* a recording is what the PS3's code does */
    job_t job = { .c = ctx, .ls = ctx->ls, .exact = (g_spu_jobrec_mode & (SPU_JOBREC_RECORD | SPU_JOBREC_REPLAY)) != 0,
                  .sp = ctx->gpr[1]._u32[0] }, *const j = &job;
    const uint32_t sp = j->sp;
    const u128 r0 = ctx->gpr[0], r1 = ctx->gpr[1];

    /* the start-up code */
    ls_put_quad(ctx, sp + 16, spu__xl(r0));
    const u128 t0 = spu_rdch(ctx, SPU_RdDec);
    const u128 manager = ctx->gpr[3];
    ls_put_quad(ctx, LS_MANAGER, spu__xl(manager));
    const u128 before = spu_sf(spu_rdch(ctx, SPU_RdDec), t0);

    /* main */
    ls_put_quad(ctx, sp - 96, spu__xl(r1));                         /* the back chain */
    ls_put_quad(ctx, sp - 96 - 160, spu__xl(spu_ai(r1, -96)));
    ctx->gpr[1] = spu_ai(r1, -96 - 160);
    const uint32_t result_ea = rd32(j, rd32(j, manager._u32[0] + M_JOB) + 8);
    const buffer_t state = job_buffer(j, 0, 1, 0x4220), out = job_buffer(j, 1, 1, 0x4260), work = job_buffer(j, 2, 0, 0x42A0);
    ls_put_quad(ctx, LS_STARTED, _mm_set1_epi32(1));
    ctx->int_enable = 0;
    ctx->gpr[3] = spu_ai(manager, M_READY);
    call(j, rd32(j, manager._u32[0] + M_READY), 0x42D8);
    window(j, 0x42E0);

    water(j, state, out, work);
    put(j, state.lsa, result_ea, STATE_SAVED, state.tag);

    /* the end of the start-up code: the time it took itself */
    const u128 t1 = spu_rdch(ctx, SPU_RdDec);
    const u128 after = spu_sf(spu_rdch(ctx, SPU_RdDec), t1);
    ctx->gpr[3] = spu_a(before, after);
    ctx->gpr[0] = r0;
    ctx->gpr[1] = r1;
    ctx->int_enable = 0;
    spu_native_dead_ls(LS_CLEARED, LS_CLEARED_END);
    spu_native_dead_ls(work.lsa, work.lsa + WORK_END);
    spu_native_dead_ls(sp > 0x1000u ? sp - 0x1000u : 0, sp & ~15u);
    return 1;
}

SPU_NATIVE(jobmod_0308a0f1346d_e4e10, 0x8E10, water_job)
