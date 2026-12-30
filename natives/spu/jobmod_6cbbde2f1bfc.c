/* jobmod_6cbbde2f1bfc.c -- the animation job: the poses of characters and objects, and the matrices that draw them.
 *
 * What it does. The job is an interpreter. Its input is a list of batches in main memory; a batch holds byte-coded command
 * lists and their data (compressed key frames, joint lists, bind matrices). While one batch is worked on in one half of
 * the buffer, the next is read into the other half. A command is one byte count, one byte operation, then that many
 * halfword arguments; most arguments are addresses: the low four bits choose one of four base addresses (this batch, the
 * work memory, the output buffer, the current list's frame), the rest is an offset. Command 2 calls a sub-list, 0 returns.
 *
 * A usual list for one character:
 *     3C            time of an animation -> which key frame, how far to the next, and the DMA piece that holds it
 *     1F            sets up the work memory for a pose
 *     16, 18, 08    joints that do not move: scales and positions from half floats, rotations from three 15-bit parts
 *     0B, 1B        joints that move: cut the bit fields of two neighbouring frames out of the stream, widen them
 *     1E, 10        rotations: vectors -> quaternions, then along the arc between the two frames
 *     0F            scales and positions between the two frames
 *     22, 23        blend two poses, or lay one over the other; 23 does the same for loose floats (face, properties)
 *     05, 06, 07    procedures the game loads with the batch: springs, look-at, inverse kinematics (overlay modules)
 *     28            joint chain: every joint under its parent's matrix, four joints at a time
 *     37, 38        joint matrices through the view and bind matrices: what the renderer reads
 *     3             queues a result for the DMA list that writes everything back
 *
 * What is native here: the interpreter with its batches, sub-lists and output queue, and the commands 03 08 0B 0F 10 16 18
 * 1B 1E 1F 22 23 26 28 2B 37 38 3C. Every other command, and one with arguments outside of what is known, goes to the
 * translated handler from here, one command at a time. A command byte the interpreter does not know hands the rest of the
 * job to the translated interpreter: all state it needs lies in local store and in r1, r80, r81 and r85 as it expects.
 *
 * Exactness. The SPU's fused steps cut to 24 bits. Without FMA they are done in double (the product is exact, the sum cut
 * once to 53 bits and again to 24, which is the same as cutting once). What a double does not do is flush results below
 * 2^-126 to 0. The fast way makes sure that none can appear: every value that is multiplied is 0 or at least 2^-40, so
 * that every product, and every sum of products, is a multiple of 2^-126. If a group of four fails that test, the same
 * steps run again with every result checked, and if that fails too, with the exact helpers. */
#include "native.h"

#define FORCE_INLINE static inline __attribute__((always_inline))
#define COLD static __attribute__((noinline, cold))
#define P_BITS(x) _mm_castsi128_ps(_mm_set1_epi32((int)(x)))

/* ---- the job's variables in local store --------------------------------------------------------------------------- */
enum {
    V_OUT_BUFFER = 0xE840,  /* four quadwords the job manager's allocator gets */
    V_HANDLERS   = 0xE850,  /* 62 handler addresses; the first two change inside sub-lists */
    V_ALLOC      = 0xE950,  /* the allocator's own copy: E840, E990, E9A0 */
    V_BASE       = 0xE9D0,  /* the four base addresses */
    V_IN_SLOT    = 0xE9E0,  /* {4 or 8 = the current one, slot, slot, done}; a slot = tag << 24 | address */
    V_OUT_SLOT   = 0xE9F0,
    V_OUT_USED   = 0xEA00,  /* {bytes of results, bytes of the DMA list} */
    V_LIST_HEAD  = 0xEA18,  /* the first quadword of each output slot, to see that nothing ran over it */
    V_MANAGER    = 0xEA40,
    COMMANDS     = 62,
    OP_END       = 0xDC98,  /* handlers of command 0: end of the job, of a prologue list, of a sub-list */
    OP_NEXT      = 0xD46C,  /* handler of command 1 */
    OP_END_PRE   = 0xD5C0,
    OP_END_SUB   = 0xD764,
    INTERPRETER  = 0xD674,
    LS_SIZE      = 0x40000
};

static const uint16_t home[COMMANDS] = {
    0xDC98, 0xD46C, 0xD700, 0xD7A8, 0xDA08, 0xA5F0, 0xA638, 0xA690, 0x6598, 0x63D8, 0xD170, 0x66B8, 0x68E8, 0x8770, 0x8650, 0x97F0,
    0x9978, 0x90C0, 0x9318, 0x94E0, 0x9140, 0x5AF8, 0x5948, 0x6040, 0x5DE8, 0x5C18, 0x6C60, 0x6DC0, 0x7000, 0xAEC0, 0xB0D0, 0x8F80,
    0x8B60, 0x8E40, 0x7540, 0x7840, 0x7E00, 0x7F18, 0x9060, 0x6B18, 0x9C18, 0xCB88, 0xCA18, 0xBD40, 0xC060, 0xD068, 0xBE20, 0xBF18,
    0xC570, 0xC7A0, 0xA700, 0xA0C0, 0xB480, 0x49C0, 0xA480, 0x80B8, 0x8248, 0x8468, 0xB340, 0x6100, 0x7240, 0x4040
};

typedef struct { uint32_t at, value; } leftover;     /* a word of local store, and what is in it instead */
enum { LEFTOVERS = 256 };

typedef struct {
    spu_context* ctx;
    uint8_t*     ls;
    const uint8_t* a;       /* the command's arguments, big-endian halfwords */
    uint32_t     base[4];
    uint32_t     leftovers; /* replay only, see leftover_add */
    leftover     left[LEFTOVERS];
} job;

/* ---- reading and writing ------------------------------------------------------------------------------------------ */
FORCE_INLINE uint32_t be16(const uint8_t* p) { return (uint32_t)p[0] << 8 | p[1]; }
FORCE_INLINE uint32_t be32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
FORCE_INLINE uint64_t be64(const uint8_t* p) { uint64_t v; memcpy(&v, p, 8); return __builtin_bswap64(v); }
FORCE_INLINE __m128i raw(const uint8_t* p) { return _mm_loadu_si128((const __m128i*)(const void*)p); }
FORCE_INLINE void put_raw(uint8_t* p, __m128i v) { _mm_storeu_si128((__m128i*)(void*)p, v); }
FORCE_INLINE __m128i words(const uint8_t* p) { return _mm_shuffle_epi8(raw(p), NATIVE_BSWAP); }
FORCE_INLINE void put_words(uint8_t* p, __m128i v) { put_raw(p, _mm_shuffle_epi8(v, NATIVE_BSWAP)); }
FORCE_INLINE __m128 floats(const uint8_t* p) { return _mm_castsi128_ps(words(p)); }
FORCE_INLINE void put_floats(uint8_t* p, __m128 v) { put_words(p, _mm_castps_si128(v)); }
FORCE_INLINE __m128 floats_at(const job* j, uint32_t a) { return _mm_castsi128_ps(ls_quad(j->ctx, a)); }

FORCE_INLINE uint32_t arg(const job* j, int i) { return be16(j->a + 2 * i); }
FORCE_INLINE int32_t arg_signed(const job* j, int i) { return (int16_t)be16(j->a + 2 * i); }
FORCE_INLINE uint32_t arg_word(const job* j, int i) { return be32(j->a + 2 * i); }
/* an address argument; the callers make sure with aligned() that its two lowest bits are 0 */
FORCE_INLINE uint32_t arg_address(const job* j, int i)
{
    const uint32_t h = arg(j, i);
    return (j->base[(h >> 2) & 3] + (h & 0xFFF0u)) & 0x3FFFFu;
}
FORCE_INLINE int aligned(uint32_t args) { return (args & 3u) == 0; }
FORCE_INLINE int fits(uint32_t a, uint32_t size) { return size <= LS_SIZE && a <= LS_SIZE - size; }
FORCE_INLINE int apart(uint32_t a, uint32_t an, uint32_t b, uint32_t bn) { return a + an <= b || b + bn <= a; }

/* ---- what the original leaves behind by chance -------------------------------------------------------------------- */
/* Every pose has one unused joint behind its last one. Command 22 of the original stores there whatever its registers hold
 * when it begins (cmd_blend_poses), and later commands may carry such a word on with a quadword that they copy whole: the
 * scale of a joint, whose fourth word nobody reads. This file cannot have the same value there. For the replay of recorded
 * jobs, which compares local store word by word, it keeps a list of these words. One that somebody wrote since does not
 * hold the noted value any more and is compared like all others (the same value written again is no difference either). */
FORCE_INLINE int replaying(void) { return __builtin_expect((g_spu_jobrec_mode & SPU_JOBREC_REPLAY) != 0, 0); }

COLD void leftover_add(job* j, uint32_t at, uint32_t size)
{
    for (uint32_t end = at + size; at < end; at += 4) {
        uint32_t i = 0;
        while (i < j->leftovers && j->left[i].at != at) i++;
        if (i == LEFTOVERS) return;                          /* then the replay shows it */
        if (i == j->leftovers) j->leftovers++;
        j->left[i] = (leftover){ at, ls_u32(j->ctx, at) };
    }
}
COLD void leftover_copy(job* j, uint32_t from, uint32_t to, uint32_t size)
{
    for (uint32_t i = 0, n = j->leftovers; i < n; i++) {
        const leftover l = j->left[i];
        if (l.at - from < size && ls_u32(j->ctx, l.at) == l.value) leftover_add(j, to + (l.at - from), 4);
    }
}
COLD void leftovers_dead(const job* j)
{
    for (uint32_t i = 0; i < j->leftovers; i++)
        if (ls_u32(j->ctx, j->left[i].at) == j->left[i].value) spu_native_dead_ls(j->left[i].at, j->left[i].at + 4);
}

/* ---- range checks (running unsigned maxima of values shifted left by one: no sign) -------------------------------- */
typedef struct {
    __m128i big;      /* operands */
    __m128i small;    /* operands, minus 2^-40: a value below it wraps to more than the 0 does */
    __m128i dbig;     /* high halves of doubles */
    __m128i dsmall;   /* the same, minus 2^-40 (first attempt) or 2^-126 (careful) */
    __m128i out;      /* careful: results as floats */
    __m128  fail;
} range;

#define F_2M40   0x57000000u     /* 2^-40 as a float, shifted */
#define F_2P20   0x93000000u
#define F_2P63   0xBE000000u
#define F_MAX    0xFEFFFFFDu     /* just below the largest float: a sum that overflowed is that float in this mode */
#define D_2M40   0x7AE00000u     /* the high half of 2^-40 as a double, shifted */
#define D_2M126  0x70200000u
#define D_2P127  0x8FC00000u
#define D_NEAR   0x803C0000u     /* 7.5 */

FORCE_INLINE range range_new(void)
{
    const __m128i z = _mm_setzero_si128();
    return (range){ z, z, z, z, z, _mm_setzero_ps() };
}
FORCE_INLINE __m128i above(__m128i max, uint32_t limit)
{
    const __m128i l = _mm_set1_epi32((int)limit);
    return _mm_xor_si128(_mm_max_epu32(max, l), l);
}
FORCE_INLINE int in_range(const range* k, const int careful)
{
    __m128i bad = _mm_or_si128(_mm_castps_si128(k->fail), above(k->big, careful ? F_2P63 : F_2P20));
    bad = _mm_or_si128(bad, above(k->small, 0u - F_2M40));
    bad = _mm_or_si128(bad, above(k->dbig, careful ? D_2P127 : D_NEAR));
    bad = _mm_or_si128(bad, above(k->dsmall, careful ? 0u - D_2M126 : 0u - D_2M40));
    if (careful) bad = _mm_or_si128(bad, above(k->out, F_MAX));
    return _mm_testz_si128(bad, bad);
}
FORCE_INLINE __m128i twice_bits(__m128 v) { const __m128i i = _mm_castps_si128(v); return _mm_add_epi32(i, i); }

/* ---- estimates ---------------------------------------------------------------------------------------------------- */
FORCE_INLINE __m128i lookup(const uint32_t* table, __m128i i)
{
    uint32_t n[4];
    _mm_storeu_si128((__m128i*)n, i);
    return _mm_setr_epi32((int)table[n[0]], (int)table[n[1]], (int)table[n[2]], (int)table[n[3]]);
}
/* frsqest + fi for an ordinary x (0 fails the check): t = 13 bits of base and 10 bits of slope */
FORCE_INLINE __m128 rsqrt_spu(__m128 x, range* k)
{
    const __m128i i = _mm_castps_si128(x);
    const __m128i exp = _mm_srli_epi32(_mm_add_epi32(i, i), 24);
    k->fail = _mm_or_ps(k->fail, _mm_castsi128_ps(_mm_cmpeq_epi32(exp, _mm_setzero_si128())));
    const __m128i t = lookup(spu_frsqest_fraction_lut, _mm_and_si128(_mm_srli_epi32(i, 18), _mm_set1_epi32(63)));
    const __m128i e = _mm_sub_epi32(_mm_set1_epi32(190), _mm_srli_epi32(_mm_add_epi32(exp, _mm_set1_epi32(1)), 1));
    const __m128i base = _mm_slli_epi32(_mm_and_si128(t, _mm_set1_epi32(0x7FFC00)), 9);
    const __m128i drop = _mm_mullo_epi32(_mm_and_si128(t, _mm_set1_epi32(0x3FF)), _mm_and_si128(i, _mm_set1_epi32(0x7FFFF)));
    const __m128i d = _mm_sub_epi32(base, drop);
    const __m128i whole = _mm_cmpeq_epi32(_mm_max_epu32(base, drop), base);   /* still 1.something: no shift needed */
    const __m128i frac = _mm_blendv_epi8(_mm_sub_epi32(_mm_srli_epi32(d, 8), _mm_set1_epi32(0x1000000)),
                                         _mm_srli_epi32(d, 9), whole);
    return _mm_castsi128_ps(_mm_add_epi32(_mm_slli_epi32(e, 23), frac));
}

/* ---- the fast way ------------------------------------------------------------------------------------------------- */
enum { CLIP_COSINE, CLIP_SQUARE };

FORCE_INLINE __m128 f_plus0(__m128 v) { return _mm_add_ps(v, _mm_setzero_ps()); }   /* -0 -> +0 */
FORCE_INLINE __m128 f_out(__m128 v, const int careful, range* k)
{
    v = f_plus0(v);
    if (careful) k->out = _mm_max_epu32(k->out, twice_bits(v));
    return v;
}
FORCE_INLINE void f_in(__m128 v, const int careful, range* k)
{
    const __m128i h = twice_bits(v);
    k->big = _mm_max_epu32(k->big, h);
#if !defined(__FMA__)
    if (!careful) k->small = _mm_max_epu32(k->small, _mm_sub_epi32(h, _mm_set1_epi32((int)F_2M40)));
#else
    (void)careful;
#endif
}

/* four floats as two pairs of doubles; each value has 24 significant bits */
typedef struct { __m128d lo, hi; } vd;
FORCE_INLINE vd d_ps(__m128 x) { return (vd){ _mm_cvtps_pd(x), _mm_cvtps_pd(_mm_movehl_ps(x, x)) }; }
FORCE_INLINE __m128 d_float(__m128d lo, __m128d hi) { return _mm_movelh_ps(_mm_cvtpd_ps(lo), _mm_cvtpd_ps(hi)); }

#if defined(__FMA__)
/* The host's fused multiply-add is the SPU's in this rounding mode, also for results that become 0. */
FORCE_INLINE __m128 f_step(__m128 r, const int careful, range* k)
{
    if (careful) k->out = _mm_max_epu32(k->out, twice_bits(r));
    return r;
}
FORCE_INLINE void f_near(__m128 x, const int careful, range* k)    /* its powers must not overflow */
{
    if (!careful) k->fail = _mm_or_ps(k->fail, _mm_cmpgt_ps(x, _mm_set1_ps(7.5f)));
}
#define SK(name) fast_##name
#define V __m128
#define V_CHK range
#define V_PS(x) (x)
#define V_F(x) f_plus0(x)
#define V_LANE(x, l) _mm_shuffle_ps((x), (x), (l) * 0x55)
#define V_TWICE(x) _mm_add_ps((x), (x))
#define V_FM(a, b, c_, k) f_step(_mm_mul_ps((a), (b)), (c_), (k))
#define V_FMA(a, b, c, c_, k) f_step(_mm_fmadd_ps((a), (b), (c)), (c_), (k))
#define V_FNMS(a, b, c, c_, k) f_step(_mm_fnmadd_ps((a), (b), (c)), (c_), (k))
#define V_OUT_FM(a, b, c_, k) f_out(_mm_mul_ps((a), (b)), (c_), (k))
#define V_PRODUCT V_OUT_FM
#define V_OUT_FMA(a, b, c, c_, k) f_out(_mm_fmadd_ps((a), (b), (c)), (c_), (k))
#define V_OUT_FNMS(a, b, c, c_, k) f_out(_mm_fnmadd_ps((a), (b), (c)), (c_), (k))
#define V_IN(x, c_, k) f_in((x), (c_), (k))
#define V_MUL(x, c_, k) ((void)0)
#define V_NEAR(x, c_, k) f_near((x), (c_), (k))
#else
FORCE_INLINE __m128d d_cut(__m128d x) { return _mm_and_pd(x, _mm_castsi128_pd(_mm_set1_epi64x(~0x1FFFFFFFll))); }
FORCE_INLINE __m128i d_high(vd r)
{
    const __m128i h = _mm_castps_si128(_mm_shuffle_ps(_mm_castpd_ps(r.lo), _mm_castpd_ps(r.hi), _MM_SHUFFLE(3, 1, 3, 1)));
    return _mm_add_epi32(h, h);
}
FORCE_INLINE vd d_step(__m128d lo, __m128d hi, const int careful, range* k)
{
    const vd r = { d_cut(lo), d_cut(hi) };
    if (careful) {
        const __m128i h = d_high(r);
        k->dbig = _mm_max_epu32(k->dbig, h);
        k->dsmall = _mm_max_epu32(k->dsmall, _mm_sub_epi32(h, _mm_set1_epi32((int)D_2M126)));
    }
    return r;
}
FORCE_INLINE void d_mul(vd x, const int careful, range* k)
{
    if (!careful) k->dsmall = _mm_max_epu32(k->dsmall, _mm_sub_epi32(d_high(x), _mm_set1_epi32((int)D_2M40)));
}
FORCE_INLINE void d_near(vd x, const int careful, range* k)
{
    if (!careful) k->dbig = _mm_max_epu32(k->dbig, d_high(x));
}
FORCE_INLINE vd d_lane(vd x, const int l)
{
    const __m128d h = l < 2 ? x.lo : x.hi;
    const __m128d s = l & 1 ? _mm_unpackhi_pd(h, h) : _mm_unpacklo_pd(h, h);
    return (vd){ s, s };
}
FORCE_INLINE vd d_fm(vd a, vd b, const int careful, range* k)
{
    return d_step(_mm_mul_pd(a.lo, b.lo), _mm_mul_pd(a.hi, b.hi), careful, k);
}
FORCE_INLINE vd d_fma(vd a, vd b, vd c, const int careful, range* k)
{
    return d_step(_mm_add_pd(_mm_mul_pd(a.lo, b.lo), c.lo), _mm_add_pd(_mm_mul_pd(a.hi, b.hi), c.hi), careful, k);
}
FORCE_INLINE vd d_fnms(vd a, vd b, vd c, const int careful, range* k)
{
    return d_step(_mm_sub_pd(c.lo, _mm_mul_pd(a.lo, b.lo)), _mm_sub_pd(c.hi, _mm_mul_pd(a.hi, b.hi)), careful, k);
}
FORCE_INLINE __m128 d_out_fm(vd a, vd b, const int careful, range* k)
{
    return f_out(d_float(_mm_mul_pd(a.lo, b.lo), _mm_mul_pd(a.hi, b.hi)), careful, k);
}
FORCE_INLINE __m128 d_out_fma(vd a, vd b, vd c, const int careful, range* k)
{
    return f_out(d_float(_mm_add_pd(_mm_mul_pd(a.lo, b.lo), c.lo), _mm_add_pd(_mm_mul_pd(a.hi, b.hi), c.hi)), careful, k);
}
FORCE_INLINE __m128 d_out_fnms(vd a, vd b, vd c, const int careful, range* k)
{
    return f_out(d_float(_mm_sub_pd(c.lo, _mm_mul_pd(a.lo, b.lo)), _mm_sub_pd(c.hi, _mm_mul_pd(a.hi, b.hi))), careful, k);
}
#define SK(name) fast_##name
#define V vd
#define V_CHK range
#define V_PS(x) d_ps(x)
#define V_F(x) f_plus0(d_float((x).lo, (x).hi))
#define V_LANE(x, l) d_lane((x), (l))
#define V_TWICE(x) d_ps(_mm_add_ps((x), (x)))
#define V_FM(a, b, c_, k) d_fm((a), (b), (c_), (k))
#define V_FMA(a, b, c, c_, k) d_fma((a), (b), (c), (c_), (k))
#define V_FNMS(a, b, c, c_, k) d_fnms((a), (b), (c), (c_), (k))
#define V_OUT_FM(a, b, c_, k) d_out_fm((a), (b), (c_), (k))
#define V_PRODUCT(a, b, c_, k) f_out(_mm_mul_ps((a), (b)), (c_), (k))
#define V_OUT_FMA(a, b, c, c_, k) d_out_fma((a), (b), (c), (c_), (k))
#define V_OUT_FNMS(a, b, c, c_, k) d_out_fnms((a), (b), (c), (c_), (k))
#define V_IN(x, c_, k) f_in((x), (c_), (k))
#define V_MUL(x, c_, k) d_mul((x), (c_), (k))
#define V_NEAR(x, c_, k) d_near((x), (c_), (k))
#endif
#define V_ROOT(x, k) ((k)->fail = _mm_or_ps((k)->fail, _mm_cmplt_ps((x), _mm_set1_ps(0x1p-20f))))
#define V_RSQRT(x, k) rsqrt_spu((x), (k))
#define V_GT(a, b) _mm_cmpgt_ps((a), (b))
#if defined(__FMA__)
typedef __m128 fast_v;
#else
typedef vd fast_v;
#endif
FORCE_INLINE fast_v fast_ps(__m128 x) { return V_PS(x); }
#include "j6cbbde_pose.h"

/* ---- the exact way: the helpers the translated code uses ---------------------------------------------------------- */
FORCE_INLINE u128 x_ps(__m128 v) { u128 r; _mm_storeu_si128((__m128i*)r._u8, _mm_castps_si128(v)); return r; }
FORCE_INLINE __m128 x_out(u128 v) { return _mm_castsi128_ps(_mm_loadu_si128((const __m128i*)v._u8)); }
FORCE_INLINE u128 x_lane(u128 v, const int l)
{
    u128 r;
    r._u32[0] = r._u32[1] = r._u32[2] = r._u32[3] = v._u32[l];
    return r;
}
#define SK(name) exact_##name
#define V u128
#define V_CHK int
#define V_PS(x) x_ps(x)
#define V_F(x) x_out(x)
#define V_LANE(x, l) x_lane((x), (l))
#define V_TWICE(x) spu_fa_lean(x_ps(x), x_ps(x))
#define V_FM(a, b, c_, k) spu_fm_lean((a), (b))
#define V_FMA(a, b, c, c_, k) spu_fma_lean((a), (b), (c))
#define V_FNMS(a, b, c, c_, k) spu_fnms_lean((a), (b), (c))
#define V_OUT_FM(a, b, c_, k) x_out(spu_fm_lean((a), (b)))
#define V_PRODUCT(a, b, c_, k) x_out(spu_fm_lean(x_ps(a), x_ps(b)))
#define V_OUT_FMA(a, b, c, c_, k) x_out(spu_fma_lean((a), (b), (c)))
#define V_OUT_FNMS(a, b, c, c_, k) x_out(spu_fnms_lean((a), (b), (c)))
#define V_IN(x, c_, k) ((void)(x))
#define V_MUL(x, c_, k) ((void)0)
#define V_NEAR(x, c_, k) ((void)0)
#define V_ROOT(x, k) ((void)0)
#define V_RSQRT(x, k) x_out(spu_fi(x_ps(x), spu_frsqest(x_ps(x))))
#define V_GT(a, b) x_out(spu_fcgt_lean(x_ps(a), x_ps(b)))
#include "j6cbbde_pose.h"

/* The second and third attempt of each group. */
COLD void slow_lerp(__m128 a, __m128 b, __m128 w, __m128* out)
{
    range k = range_new();
    int none = 0;
    f_in(w, 1, &k);
    *out = fast_lerp(a, b, fast_ps(w), 1, &k);
    if (!in_range(&k, 1)) *out = exact_lerp(a, b, x_ps(w), 0, &none);
}
COLD void slow_blend4(const __m128 a[12], const __m128 b[12], __m128 w, int arc, __m128 out[12])
{
    range k = range_new();
    int none = 0;
    if (arc) fast_blend4(a, b, w, 1, out, 1, &k);
    else fast_blend4(a, b, w, 0, out, 1, &k);
    if (in_range(&k, 1)) return;
    if (arc) exact_blend4(a, b, w, 1, out, 0, &none);
    else exact_blend4(a, b, w, 0, out, 0, &none);
}
COLD void slow_slerp(const __m128 a[4], const __m128 b[4], __m128 t, __m128 out[4])
{
    range k = range_new();
    int none = 0;
    fast_slerp(a, b, t, CLIP_COSINE, out, 1, &k);
    if (!in_range(&k, 1)) exact_slerp(a, b, t, CLIP_COSINE, out, 0, &none);
}
COLD void slow_rotation(const __m128 v[3], const __m128 a[4], const __m128 b[4], __m128 out[4])
{
    range k = range_new();
    int none = 0;
    fast_rotation(v, a, b, out, 1, &k);
    if (!in_range(&k, 1)) exact_rotation(v, a, b, out, 0, &none);
}
COLD void slow_largest(__m128i i0, __m128i i1, __m128i i2, __m128 r[4])
{
    int none = 0;
    exact_largest(i0, i1, i2, r, 0, &none);
}
COLD void slow_under_parent(const __m128 q[4], const __m128 t[3], const __m128 s[3], const __m128 ps[3], const __m128 p[3][4],
                            __m128 o[3][4])
{
    range k = range_new();
    int none = 0;
    fast_under_parent(q, t, s, ps, p, o, 1, &k);
    if (!in_range(&k, 1)) exact_under_parent(q, t, s, ps, p, o, 0, &none);
}
COLD void slow_place(const __m128 m[4], const __m128* bind, const __m128 view[3], __m128 out[4])
{
    range k = range_new();
    int none = 0;
    fast_v col[4];
    fast_columns(view, col, 1, &k);
    fast_place(m, bind, col, out, 1, &k);
    if (in_range(&k, 1)) return;
    u128 xcol[4];
    exact_columns(view, xcol, 0, &none);
    exact_place(m, bind, xcol, out, 0, &none);
}

/* ---- commands: joints that do not move ---------------------------------------------------------------------------- */
/* Where the joints of a list go: n offsets (halfwords) from a pose's first joint. 0 if they leave local store or are not
 * quadword addresses. *end = one past the last byte written. */
FORCE_INLINE int offsets_ok(const uint8_t* ofs, uint32_t n, uint32_t out, uint32_t* end)
{
    const __m128i swap = _mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14);
    __m128i max = _mm_setzero_si128(), bits = max;
    for (uint32_t i = 0; i < n; i += 4) {
        const __m128i v = _mm_shuffle_epi8(_mm_loadl_epi64((const __m128i*)(const void*)(ofs + 2 * i)), swap);
        max = _mm_max_epu16(max, v);
        bits = _mm_or_si128(bits, v);
    }
    /* the largest = 0xFFFF - the smallest of the complements */
    const uint32_t top = 0xFFFFu - (uint32_t)(_mm_cvtsi128_si32(_mm_minpos_epu16(_mm_xor_si128(max, _mm_set1_epi32(-1)))) & 0xFFFF);
    *end = out + top + 16;
    return _mm_testz_si128(bits, _mm_set1_epi16(15)) && !(out & 15u) && *end <= LS_SIZE;
}

/* 16: joints as three half floats (scales, positions). The SPU knows no infinity: exponent 31 is a number. */
static int cmd_half_floats(job* j)
{
    const uint32_t n = arg(j, 0);
    if (n == 0 || (n & 7u) || n > 0x1000u || !aligned(arg(j, 1) | arg(j, 2))) return 0;
    const uint32_t pose = arg_address(j, 1), list = arg_address(j, 2), out = ls_u32(j->ctx, pose + 0x20) & 0x3FFFFu;
    const uint8_t* ofs = j->ls + list;
    uint32_t end;
    if (!fits(list, 8 * n + 16) || !offsets_ok(ofs, n, out, &end) || !apart(list, 8 * n, out, end - out)) return 0;

    static const uint8_t order[8] = { 0, 3, 2, 1, 4, 5, 6, 7 };   /* two entries may name the same joint: the last one stays */
    const __m128i pick = _mm_setr_epi8(-128, -128, 1, 0, -128, -128, 3, 2, -128, -128, 5, 4, -128, -128, -128, -128);
    const __m128i sign = _mm_set1_epi32((int)0x80000000u), exp_bits = _mm_set1_epi32(0x0F800000);
    const uint8_t* src = ofs + 2 * n;
    for (uint32_t g = 0; g < n; g += 8, ofs += 16, src += 48)
        for (int i = 0; i < 8; i++) {
            const uint32_t e = order[i];
            const __m128i h = _mm_shuffle_epi8(_mm_loadl_epi64((const __m128i*)(const void*)(src + 6 * e)), pick);
            const __m128i m = _mm_srli_epi32(_mm_andnot_si128(sign, h), 3);
            __m128i v = _mm_add_epi32(_mm_or_si128(m, _mm_and_si128(h, sign)), _mm_set1_epi32(112 << 23));
            v = _mm_andnot_si128(_mm_cmpeq_epi32(_mm_and_si128(m, exp_bits), _mm_setzero_si128()), v);
            put_words(j->ls + out + be16(ofs + 2 * e), v);
        }
    return 1;
}

/* 18: rotations as their three smaller parts: 16, 15 and 15 bits; the last two bits tell which part is missing. */
static int cmd_small_quats(job* j)
{
    const uint32_t n = arg(j, 0);
    if (n == 0 || (n & 7u) || n > 0x1000u || !aligned(arg(j, 1) | arg(j, 2))) return 0;
    const uint32_t pose = arg_address(j, 1), list = arg_address(j, 2), out = ls_u32(j->ctx, pose + 0x20) & 0x3FFFFu;
    const uint8_t* ofs = j->ls + list;
    uint32_t end;
    if (!fits(list, 8 * n + 16) || !offsets_ok(ofs, n, out, &end) || !apart(list, 8 * n, out, end - out)) return 0;

    /* from the order (first, second, third, largest) of host words to x, y, z, w as they lie in memory */
#define PART(l) 4 * (l) + 3, 4 * (l) + 2, 4 * (l) + 1, 4 * (l)
    static const uint8_t place[4][16] = {
        { PART(3), PART(1), PART(2), PART(0) }, { PART(0), PART(3), PART(2), PART(1) },
        { PART(0), PART(1), PART(3), PART(2) }, { PART(0), PART(1), PART(2), PART(3) }
    };
#undef PART
    const uint8_t* src = ofs + 2 * n;
    for (uint32_t g = 0; g < n; g += 4, ofs += 8, src += 24) {
        uint32_t first[4], w[4];
        for (int i = 0; i < 4; i++) { first[i] = be16(src + 6 * i); w[i] = be32(src + 6 * i + 2); }
        const __m128i i0 = _mm_loadu_si128((const __m128i*)first), iw = _mm_loadu_si128((const __m128i*)w);
        const __m128i i1 = _mm_srli_epi32(iw, 17), i2 = _mm_and_si128(_mm_srli_epi32(iw, 2), _mm_set1_epi32(0x7FFF));
        __m128 r[4];
        range k = range_new();
        fast_largest(i0, i1, i2, r, 0, &k);
        if (__builtin_expect(!in_range(&k, 0), 0)) slow_largest(i0, i1, i2, r);
        _MM_TRANSPOSE4_PS(r[0], r[1], r[2], r[3]);
        for (int i = 0; i < 4; i++)
            put_raw(j->ls + out + be16(ofs + 2 * i), _mm_shuffle_epi8(_mm_castps_si128(r[i]), raw(place[w[i] & 3u])));
    }
    return 1;
}

/* 08: a copy of whole quadwords. */
static int cmd_copy(job* j)
{
    const uint32_t size = (arg(j, 0) + 15u) & ~15u;
    if (!aligned(arg(j, 1) | arg(j, 2))) return 0;
    if (size == 0) return 1;
    const uint32_t from = arg_address(j, 1), to = arg_address(j, 2);
    if (!fits(from, size) || !fits(to, size) || !apart(from, size, to, size)) return 0;
    memcpy(j->ls + to, j->ls + from, size);
    if (replaying()) leftover_copy(j, from, to, size);
    return 1;
}

/* ---- commands: joints that move ----------------------------------------------------------------------------------- */
/* 0B: cuts entry after entry (all of its bit fields together) out of two streams, the frame before and the frame after:
 * 16 bytes each from the entry's first bit on. The original takes them from the quadword of this entry's first bit and
 * that of the next entry's, turned: if both are the same, the end of the 16 bytes is the quadword's own beginning. */
static int cmd_cut_streams(job* j)
{
    const uint32_t mode = arg(j, 0) >> 13, n = arg(j, 0) & 0x7FFu;
    if (n == 0 || (mode & 3u) || (arg(j, 0) & 0x1800u) || !aligned(arg(j, 1) | arg(j, 2))) return 0;
    const uint32_t work = arg_address(j, 1), widths = arg_address(j, 2), count = (n + 3u) & ~3u;
    const uint32_t out = (ls_u32(j->ctx, work) + (uint32_t)arg_signed(j, 3)) & 0x3FFFFu;
    const uint32_t one = ls_u32(j->ctx, work + 0x10) + (uint32_t)arg_signed(j, 4), two = one + (uint32_t)arg_signed(j, 5);
    const uint32_t a = one & 0x3FFFFu, b = two & 0x3FFFFu;
    if ((out & 15u) || !fits(out, 32 * count) || !fits(widths, count)) return 0;
    const uint8_t* width = j->ls + widths;
    uint32_t bits = 0;
    if (mode) for (uint32_t i = 0; i < count; i++) bits += width[i];
    else bits = count * width[0];
    const uint32_t size = bits / 8 + 32;
    if (!fits(a, size) || !fits(b, size) || !apart(a & ~15u, size + 16, out, 32 * count) || !apart(b & ~15u, size + 16, out, 32 * count) ||
        !apart(widths, count, out, 32 * count)) return 0;

    static const uint8_t turn[48] = {   /* from byte 16 + k: bytes k..15 of the first quadword; from byte k: 0..k-1 of the second */
        0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
        0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15,
        0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80
    };
    const __m128i halves = _mm_setr_epi8(7, 6, 5, 4, 3, 2, 1, 0, 15, 14, 13, 12, 11, 10, 9, 8);
    const uint8_t* ls = j->ls;
    uint8_t* to = j->ls + out;
    uint32_t pos = 0;
    for (uint32_t i = 0; i < count; i++, to += 32) {
        const uint32_t next = pos + width[mode ? i : 0];
        const __m128i left = _mm_cvtsi32_si128((int)(pos & 7u)), right = _mm_cvtsi32_si128((int)(64u - (pos & 7u)));
        for (int s = 0; s < 2; s++) {
            const uint32_t at = (s ? b : a) + (pos >> 3), then = (s ? b : a) + (next >> 3), t = at & 15u;
            const __m128i q0 = _mm_shuffle_epi8(raw(ls + (at & ~15u)), raw(turn + 16 + t));
            const __m128i q1 = _mm_shuffle_epi8(raw(ls + (then & ~15u)), raw(turn + t));
            const __m128i q = _mm_shuffle_epi8(_mm_or_si128(q0, q1), halves);
            const __m128i r = _mm_or_si128(_mm_sll_epi64(q, left), _mm_srl_epi64(_mm_shuffle_epi32(q, 0x4E), right));
            put_raw(to + 16 * s, _mm_shuffle_epi8(r, halves));
        }
        pos = next;
    }
    return 1;
}

/* 1B: the three bit fields of an entry become floats: field * scale + base, in place. Fields may be stored as the
 * difference to a field of the entry before. */
typedef struct { __m128 scale, base; } field_range;
FORCE_INLINE field_range field_ranges(const uint8_t* p)
{
    /* two packed triples (22 + 21 + 21 bits: the upper bits of three floats); the scale one bit lower */
    const __m128i v = _mm_shuffle_epi8(raw(p), _mm_setr_epi8(7, 6, 5, 4, 3, 2, 1, 0, 15, 14, 13, 12, 11, 10, 9, 8));
    const __m128 x = _mm_castsi128_ps(v), y = _mm_castsi128_ps(_mm_slli_epi64(v, 22)), z = _mm_castsi128_ps(_mm_slli_epi64(v, 43));
    const __m128 xy = _mm_shuffle_ps(x, y, _MM_SHUFFLE(3, 1, 3, 1)), z0 = _mm_shuffle_ps(z, _mm_setzero_ps(), _MM_SHUFFLE(3, 1, 3, 1));
    const __m128i keep = _mm_setr_epi32((int)0xFFFFFC00u, (int)0xFFFFF800u, (int)0xFFFFF800u, 0);
    const __m128i s = _mm_and_si128(_mm_castps_si128(_mm_shuffle_ps(xy, z0, _MM_SHUFFLE(2, 0, 2, 0))), keep);
    const __m128i b = _mm_and_si128(_mm_castps_si128(_mm_shuffle_ps(xy, z0, _MM_SHUFFLE(3, 1, 3, 1))), keep);
    return (field_range){ _mm_castsi128_ps(_mm_srli_epi32(s, 1)), _mm_castsi128_ps(b) };
}
FORCE_INLINE uint32_t field_mask(uint32_t shift, uint32_t width) { return (uint32_t)(0xFFFFFFFF00000000ull >> width) >> shift; }

COLD __m128 slow_fields(const uint32_t f[4], field_range r, __m128 prev, int odd)
{
    const u128 x = x_ps(_mm_setr_ps((float)f[0], (float)f[1], (float)f[2], 0.0f)), p = x_ps(prev);   /* at most 24 bits each */
    if (odd) return x_out(spu_fa_lean(spu_fma_lean(x, x_ps(r.scale), x_ps(r.base)), p));
    return x_out(spu_fma_lean(x, x_ps(r.scale), spu_fa_lean(x_ps(r.base), p)));
}

static int cmd_fields(job* j)
{
    const uint32_t mode = arg(j, 0) >> 13, n = arg(j, 0) & 0x7FFu;
    if (n == 0 || (mode & 3u) || (arg(j, 0) & 0x1800u) || !aligned(arg(j, 1) | arg(j, 2))) return 0;
    const uint32_t work = arg_address(j, 1), ranges = arg_address(j, 2), count = (n + 1u) & ~1u;
    const uint32_t at = (ls_u32(j->ctx, work) + (uint32_t)arg_signed(j, 3)) & 0x3FFFFu, layouts = ranges + 16 * n;
    const uint32_t end = layouts + 4 * count;
    if ((at & 15u) || !fits(at, 32 * count) || !fits(ranges, end - ranges + 16) || !apart(ranges, end - ranges + 16, at, 32 * count)) return 0;
    const uint8_t* layout = j->ls + layouts;
    const uint32_t step = mode ? 4 : 0;
    for (uint32_t i = 0; i < count; i++) {   /* at most 24 bits: exact as a float, and never across five bytes */
        const uint8_t* l = layout + step * i;
        if ((l[0] & 63u) > 24 || (l[1] & 63u) > 24 || (l[3] & 63u) > 24) return 0;
        if (!step) break;
    }
    if ((be32(layout) & 0xC0C000C0u) != 0) return 0;   /* the first entry has none before it */

    static const double power[33] = {                  /* power[i] = 2^-i */
        0x1p0, 0x1p-1, 0x1p-2, 0x1p-3, 0x1p-4, 0x1p-5, 0x1p-6, 0x1p-7, 0x1p-8, 0x1p-9, 0x1p-10, 0x1p-11, 0x1p-12, 0x1p-13,
        0x1p-14, 0x1p-15, 0x1p-16, 0x1p-17, 0x1p-18, 0x1p-19, 0x1p-20, 0x1p-21, 0x1p-22, 0x1p-23, 0x1p-24, 0x1p-25, 0x1p-26,
        0x1p-27, 0x1p-28, 0x1p-29, 0x1p-30, 0x1p-31, 0x1p-32
    };
    static const uint32_t part[4] = { 0x80808080u, 0x03020100u, 0x07060504u, 0x0B0A0908u };
    const __m128i top = _mm_set1_epi32((int)0x80000000u);
    const __m128d half_range = _mm_set1_pd(0x1p31);
    const uint8_t* rp = j->ls + ranges;
    uint8_t* p = j->ls + at;
    __m128 before[2] = { _mm_setzero_ps(), _mm_setzero_ps() };
    for (uint32_t i = 0; i < count; i++, p += 32, rp += 16) {
        const uint8_t* l = layout + step * i;
        const uint32_t w0 = l[0] & 63u, w1 = l[1] & 63u, w2 = l[3] & 63u, s1 = l[0] & 63u, s2 = l[2] & 63u;
        const field_range r = field_ranges(rp);
        /* each field stays where it lies in the 32 bits from its first byte on; its place goes into the scale */
        const __m128i pick = _mm_setr_epi32(0x00010203, (int)(0x00010203u + 0x01010101u * (s1 >> 3)),
                                            (int)(0x00010203u + 0x01010101u * (s2 >> 3)), (int)0x80808080u);
        const uint32_t b1 = s1 & 7u, b2 = s2 & 7u;
        const __m128i keep = _mm_setr_epi32((int)field_mask(0, w0), (int)field_mask(b1, w1), (int)field_mask(b2, w2), 0);
        const vd scale = d_ps(r.scale), base = d_ps(r.base);
        const __m128d slo = _mm_mul_pd(scale.lo, _mm_set_pd(power[32 - b1 - w1], power[32 - w0]));
        const __m128d shi = _mm_mul_sd(scale.hi, _mm_load_sd(&power[32 - b2 - w2]));   /* the fourth is 0 */
        const uint32_t add = be32(l) & 0xC0C000C0u;
        const __m128i huge = above(_mm_max_epu32(twice_bits(r.scale), twice_bits(r.base)), F_2P63);
        for (int s = 0; s < 2; s++) {
            const __m128i q = raw(p + 16 * s);
            const __m128i f = _mm_and_si128(_mm_shuffle_epi8(q, pick), keep);
            __m128 prev = _mm_setzero_ps(), v;
            if (add)
                prev = _mm_castsi128_ps(_mm_shuffle_epi8(_mm_castps_si128(before[s]),
                    _mm_setr_epi32((int)part[l[0] >> 6], (int)part[l[1] >> 6], (int)part[l[3] >> 6], (int)0x80808080u)));
            if (__builtin_expect(_mm_testz_si128(huge, huge), 1)) {
                /* unsigned -> double: 2^31 lower as a signed number, then back */
                const __m128i t = _mm_xor_si128(f, top);
                const __m128d lo = _mm_mul_pd(_mm_add_pd(_mm_cvtepi32_pd(t), half_range), slo);
                const __m128d hi = _mm_mul_pd(_mm_add_pd(_mm_cvtepi32_pd(_mm_shuffle_epi32(t, 0x4E)), half_range), shi);
                if (!add) v = f_plus0(d_float(_mm_add_pd(lo, base.lo), _mm_add_pd(hi, base.hi)));
                else if (i & 1u) v = f_plus0(_mm_add_ps(d_float(_mm_add_pd(lo, base.lo), _mm_add_pd(hi, base.hi)), prev));
                else {
                    const vd b = d_ps(_mm_add_ps(r.base, prev));
                    v = f_plus0(d_float(_mm_add_pd(lo, b.lo), _mm_add_pd(hi, b.hi)));
                }
            } else {
                uint32_t x[4];
                _mm_storeu_si128((__m128i*)x, f);
                x[0] = (uint32_t)((uint64_t)x[0] >> (32 - w0));
                x[1] = (uint32_t)((uint64_t)x[1] >> (32 - b1 - w1));
                x[2] = (uint32_t)((uint64_t)x[2] >> (32 - b2 - w2));
                v = slow_fields(x, r, prev, (int)(i & 1u));
            }
            before[s] = v;
            put_floats(p + 16 * s, v);
        }
    }
    return 1;
}

/* 1E: rotation vectors -> quaternions, in place; two entries (two frames each) at a time. An entry's two fixed quaternions
 * are eight signed 16-bit fractions: the upper halves of four words, and the lower halves. */
static int cmd_rotations(job* j)
{
    const uint32_t n = arg(j, 0) & 0x7FFu, count = (n + 1u) & ~1u;
    if (n == 0 || !aligned(arg(j, 1) | arg(j, 2))) return 0;
    const uint32_t work = arg_address(j, 1), fixed = arg_address(j, 2);
    const uint32_t at = (ls_u32(j->ctx, work) + (uint32_t)arg_signed(j, 3)) & 0x3FFFFu;
    if ((at & 15u) || !fits(at, 32 * count) || !fits(fixed, 16 * count) || !apart(fixed, 16 * count, at, 32 * count)) return 0;
    const __m128 unit = _mm_set1_ps(0x1p-15f);
    const uint8_t* fp = j->ls + fixed;
    uint8_t* p = j->ls + at;
    for (uint32_t i = 0; i < count; i += 2, p += 64, fp += 32) {
        const __m128i f0 = words(fp), f1 = words(fp + 16);
        const __m128i lo = _mm_unpacklo_epi32(f0, f1), hi = _mm_unpackhi_epi32(f0, f1);   /* x of both, y of both; z, w */
        const __m128i f[4] = { _mm_shuffle_epi32(lo, 0x50), _mm_shuffle_epi32(lo, 0xFA), _mm_shuffle_epi32(hi, 0x50), _mm_shuffle_epi32(hi, 0xFA) };
        __m128 a[4], b[4], v[4] = { floats(p), floats(p + 16), floats(p + 32), floats(p + 48) }, out[4];
        for (int c = 0; c < 4; c++) {
            a[c] = _mm_mul_ps(_mm_cvtepi32_ps(_mm_srai_epi32(f[c], 16)), unit);
            b[c] = _mm_mul_ps(_mm_cvtepi32_ps(_mm_srai_epi32(_mm_slli_epi32(f[c], 16), 16)), unit);
        }
        _MM_TRANSPOSE4_PS(v[0], v[1], v[2], v[3]);
        range k = range_new();
        fast_rotation(v, a, b, out, 0, &k);
        if (__builtin_expect(!in_range(&k, 0), 0)) slow_rotation(v, a, b, out);
        _MM_TRANSPOSE4_PS(out[0], out[1], out[2], out[3]);
        for (int c = 0; c < 4; c++) put_floats(p + 16 * c, out[c]);
    }
    return 1;
}

/* 0F: scales and positions between two frames, straight; the results go to the joints of a list. */
static int cmd_between(job* j)
{
    const uint32_t n = arg(j, 0), count = (n + 7u) & ~7u;
    if (n == 0 || n > 0x1000u || !aligned(arg(j, 1) | arg(j, 2))) return 0;
    const uint32_t work = arg_address(j, 1), list = arg_address(j, 2), out = ls_u32(j->ctx, work + 0x20) & 0x3FFFFu;
    const uint32_t from = (ls_u32(j->ctx, work) + (uint32_t)arg_signed(j, 3)) & 0x3FFFFu;
    const uint8_t* ofs = j->ls + list;
    uint32_t end;
    if ((from & 15u) || !fits(from, 32 * count) || !fits(list, 2 * count) || !offsets_ok(ofs, count, out, &end) ||
        !apart(list, 2 * count, out, end - out) || !apart(from, 32 * count, out, end - out)) return 0;
    static const uint8_t order[8] = { 0, 1, 3, 5, 7, 2, 4, 6 };
    const __m128 w = floats_at(j, work + 0x40);
    const fast_v vw = fast_ps(w);
    const uint8_t* p = j->ls + from;
    for (uint32_t g = 0; g < count; g += 8, ofs += 16, p += 256)
        for (int i = 0; i < 8; i++) {
            const uint32_t e = order[i];
            const __m128 a = floats(p + 32 * e), b = floats(p + 32 * e + 16);
            range k = range_new();
            f_in(w, 0, &k);
            __m128 r = fast_lerp(a, b, vw, 0, &k);
            if (__builtin_expect(!in_range(&k, 0), 0)) slow_lerp(a, b, w, &r);
            put_floats(j->ls + out + be16(ofs + 2 * e), r);
        }
    return 1;
}

/* 10: rotations between two frames, along the arc. */
static int cmd_between_arc(job* j)
{
    const uint32_t n = arg(j, 0) & 0x1FFu, count = (n + 3u) & ~3u;
    if (n == 0 || (arg(j, 0) >> 9) || !aligned(arg(j, 1) | arg(j, 2))) return 0;
    const uint32_t work = arg_address(j, 1), list = arg_address(j, 2), out = ls_u32(j->ctx, work + 0x20) & 0x3FFFFu;
    const uint32_t from = (ls_u32(j->ctx, work) + (uint32_t)arg_signed(j, 3)) & 0x3FFFFu;
    const uint8_t* ofs = j->ls + list;
    uint32_t end;
    if ((from & 15u) || !fits(from, 32 * count) || !fits(list, 2 * count) || !offsets_ok(ofs, count, out, &end) ||
        !apart(list, 2 * count, out, end - out) || !apart(from, 32 * count, out, end - out)) return 0;
    const __m128 t = floats_at(j, work + 0x40);
    const uint8_t* p = j->ls + from;
    for (uint32_t g = 0; g < count; g += 4, ofs += 8, p += 128) {
        __m128 a[4] = { floats(p), floats(p + 32), floats(p + 64), floats(p + 96) };
        __m128 b[4] = { floats(p + 16), floats(p + 48), floats(p + 80), floats(p + 112) }, r[4];
        _MM_TRANSPOSE4_PS(a[0], a[1], a[2], a[3]);
        _MM_TRANSPOSE4_PS(b[0], b[1], b[2], b[3]);
        range k = range_new();
        fast_slerp(a, b, t, CLIP_COSINE, r, 0, &k);
        if (__builtin_expect(!in_range(&k, 0), 0)) slow_slerp(a, b, t, r);
        _MM_TRANSPOSE4_PS(r[0], r[1], r[2], r[3]);
        for (int i = 0; i < 4; i++) put_floats(j->ls + out + be16(ofs + 2 * i), r[i]);
    }
    return 1;
}

/* ---- commands: whole poses ---------------------------------------------------------------------------------------- */
/* 22: two poses into one of them. A pose = joints of 48 bytes, one unused, then a mask of the joints it has. Joints that
 * both have are blended, those that only the other has are copied. */
FORCE_INLINE void blend_joints(const uint8_t* A, const uint8_t* B, uint8_t* to, const uint32_t ofs[4], uint32_t used, __m128 w, const int arc)
{
    __m128 a[12], b[12], r[12];
    for (int i = 0; i < 4; i++)
        for (int q = 0; q < 3; q++) {
            a[3 * i + q] = floats(A + ofs[i] + 16 * q);
            b[3 * i + q] = floats(B + ofs[i] + 16 * q);
        }
    range k = range_new();
    fast_blend4(a, b, w, arc, r, 0, &k);
    if (__builtin_expect(!in_range(&k, 0), 0)) slow_blend4(a, b, w, arc, r);
    for (uint32_t i = 0; i < used; i++)
        for (int q = 0; q < 3; q++) put_floats(to + ofs[i] + 16 * q, r[3 * i + (uint32_t)q]);
}

static int cmd_blend_poses(job* j)
{
    const uint32_t joints = arg(j, 0) >> 8, flags = arg(j, 0) & 0xFFu;
    if (joints == 0 || joints > 128 || (flags & ~5u) || !aligned(arg(j, 1) | arg(j, 2) | arg(j, 5))) return 0;
    const uint32_t a = arg_address(j, 1), b = arg_address(j, 2), scratch = arg_address(j, 5), size = 48 * joints + 64;
    if (!fits(a, size) || !fits(b, size) || !fits(scratch, 0x230) || !apart(a, size, b, size) || !apart(a, size, scratch, 0x230) ||
        !apart(b, size, scratch, 0x230)) return 0;
    uint8_t *A = j->ls + a, *B = j->ls + b, *to = flags & 1u ? B : A;
    const uint8_t* other = flags & 1u ? A : B;
    const uint32_t mask_at = 48 * joints + 48;
    const uint64_t ma[2] = { be64(A + mask_at), be64(A + mask_at + 8) }, mb[2] = { be64(B + mask_at), be64(B + mask_at + 8) };
    uint64_t both[2], only[2];
    for (int i = 0; i < 2; i++) {
        both[i] = ma[i] & mb[i];
        only[i] = (flags & 1u ? ma[i] : mb[i]) & ~both[i];
    }
    /* no joints beyond the count */
    const uint64_t rest0 = joints >= 64 ? 0 : ~0ull >> joints, rest1 = joints <= 64 ? ~0ull : joints == 128 ? 0 : ~0ull >> (joints - 64);
    if (((both[0] | only[0]) & rest0) | ((both[1] | only[1]) & rest1)) return 0;

    const __m128 w = _mm_castsi128_ps(_mm_set1_epi32((int)arg_word(j, 3)));
    put_raw(to + mask_at, _mm_or_si128(raw(A + mask_at), raw(B + mask_at)));
    uint32_t ofs[4], used = 0;
    for (uint32_t i = 0; i < 2; i++)
        for (uint64_t m = both[i]; m; ) {
            const uint32_t bit = (uint32_t)__builtin_clzll(m);
            m &= ~(0x8000000000000000ull >> bit);
            ofs[used++] = 48 * (64 * i + bit);
            if (used < 4) continue;
            if (flags & 4u) blend_joints(A, B, to, ofs, 4, w, 1);
            else blend_joints(A, B, to, ofs, 4, w, 0);
            used = 0;
        }
    if (used) {
        for (uint32_t i = used; i < 4; i++) ofs[i] = ofs[0];
        if (flags & 4u) blend_joints(A, B, to, ofs, used, w, 1);
        else blend_joints(A, B, to, ofs, used, w, 0);
    }
    /* The original's blend loop works on three groups at a time and begins before the first one is loaded: its lead-in
     * stores leftover registers, into the unused joint. */
    const uint32_t unused = 48 * joints, out = flags & 1u ? b : a, from = flags & 1u ? a : b;
    if (replaying() && (both[0] | both[1])) leftover_add(j, out + unused, 48);
    uint32_t copied = 0;
    for (uint32_t i = 0; i < 2; i++)
        for (uint64_t m = only[i]; m; copied++) {
            const uint32_t bit = (uint32_t)__builtin_clzll(m), o = 48 * (64 * i + bit);
            m &= ~(0x8000000000000000ull >> bit);
            memcpy(to + o, other + o, 48);
            if (replaying()) leftover_copy(j, from + o, out + o, 48);
        }
    if (copied & 3u) {                                       /* it copies groups of four, filled up with the unused joint */
        memcpy(to + unused, other + unused, 48);
        if (replaying()) leftover_copy(j, from + unused, out + unused, 48);
    }
    spu_native_dead_ls(scratch, scratch + 0x230);            /* the original's lists of joints */
    return 1;
}

/* 23: the same for loose floats, one mask bit each. */
static int cmd_blend_floats(job* j)
{
    const uint32_t count = arg(j, 0) >> 8, flags = arg(j, 0) & 0xFFu;
    if (count == 0 || (flags & ~5u) || !aligned(arg(j, 1) | arg(j, 2) | arg(j, 5))) return 0;
    const uint32_t a = arg_address(j, 1), b = arg_address(j, 2), scratch = arg_address(j, 5);
    const uint32_t mask_at = ((arg(j, 0) >> 6) + 60u) & ~15u, quads = ((count + 15u) >> 3) * 2;
    const uint32_t size = mask_at + 16 > 16 * quads ? mask_at + 16 : 16 * quads, ssize = 4 * count + 48;
    if (!fits(a, size) || !fits(b, size) || !fits(scratch, ssize) || !apart(a, size, b, size) || !apart(a, size, scratch, ssize) ||
        !apart(b, size, scratch, ssize) || mask_at < 16 * quads) return 0;
    uint8_t *A = j->ls + a, *B = j->ls + b, *to = flags & 1u ? B : A;
    const uint32_t weight = arg_word(j, 3);
    if ((weight << 1) > F_2P20) return 0;
    uint8_t ma[48] = { 0 }, mb[48] = { 0 };                      /* no float beyond the 128th has a bit */
    memcpy(ma, A + mask_at, 16);
    memcpy(mb, B + mask_at, 16);
    put_raw(to + mask_at, _mm_or_si128(raw(ma), raw(mb)));

    const __m128i bit = _mm_setr_epi32(8, 4, 2, 1);
    const __m128 one = _mm_set1_ps(1.0f), w = _mm_castsi128_ps(_mm_set1_epi32((int)weight));
    const __m128 rest = _mm_sub_ps(one, w);
    put_floats(j->ls + scratch, w);
    for (uint32_t i = 0; i < quads; i++) {
        const uint32_t shift = i & 1u ? 0 : 4;
        const __m128i ba = _mm_and_si128(_mm_set1_epi32(ma[i >> 1] >> shift), bit), bb = _mm_and_si128(_mm_set1_epi32(mb[i >> 1] >> shift), bit);
        const __m128 ha = _mm_castsi128_ps(_mm_cmpeq_epi32(ba, bit)), hb = _mm_castsi128_ps(_mm_cmpeq_epi32(bb, bit));
        const __m128 wa = _mm_and_ps(_mm_blendv_ps(one, rest, hb), ha), wb = _mm_and_ps(_mm_blendv_ps(one, w, ha), hb);
        const __m128 va = floats(A + 16 * i), vb = floats(B + 16 * i);
        range k = range_new();
        k.big = _mm_max_epu32(twice_bits(va), twice_bits(vb));
        __m128 r;
        if (__builtin_expect(in_range(&k, 0), 1)) {
            /* one step, and the sum is a result: nothing here can come out too small */
            const vd x = d_ps(vb), y = d_ps(wb), z = d_ps(_mm_mul_ps(va, wa));
            r = f_plus0(d_float(_mm_add_pd(_mm_mul_pd(x.lo, y.lo), z.lo), _mm_add_pd(_mm_mul_pd(x.hi, y.hi), z.hi)));
        } else r = x_out(spu_fma_lean(x_ps(wb), x_ps(vb), spu_fm_lean(x_ps(va), x_ps(wa))));
        put_floats(to + 16 * i, r);
    }
    const uint32_t used = (scratch + 4 * count + 16) & ~15u;   /* the original's two spare quadwords */
    spu_native_dead_ls(used, used + 32);
    return 1;
}

/* ---- commands: matrices ------------------------------------------------------------------------------------------- */
/* 28: the joint chain. A list of groups of four joints that do not depend on each other; each word names the joint, its
 * parent, and whether the parent's scale stays out of the joint's axes. Matrix 0 is the root: the identity. A matrix =
 * three rows and the joint's own scale. */
static int cmd_chain(job* j)
{
    const uint32_t groups = arg(j, 0);
    if (groups == 0 || !aligned(arg(j, 1) | arg(j, 2))) return 0;
    const uint32_t work = arg_address(j, 1), list = arg_address(j, 2);
    const uint32_t pose = ls_u32(j->ctx, work) - 48, mats = ls_u32(j->ctx, work + 0x10);
    if (((pose | mats) & 15u) || !fits(list, 16 * groups)) return 0;
    spu_context* c = j->ctx;
    const __m128 one = _mm_set1_ps(1.0f);
    ls_put_quad(c, mats, _mm_castps_si128(_mm_setr_ps(1.0f, 0.0f, 0.0f, 0.0f)));
    ls_put_quad(c, mats + 0x10, _mm_castps_si128(_mm_setr_ps(0.0f, 1.0f, 0.0f, 0.0f)));
    ls_put_quad(c, mats + 0x20, _mm_castps_si128(_mm_setr_ps(0.0f, 0.0f, 1.0f, 0.0f)));
    ls_put_quad(c, mats + 0x30, _mm_castps_si128(one));
    for (uint32_t g = 0; g < groups; g++) {
        const __m128i entry = ls_quad(c, list + 16 * g);
        uint32_t e[4];
        _mm_storeu_si128((__m128i*)e, entry);
        __m128i own[4];
        __m128 q[4], t[4], p[4][4], o[3][4];
        for (int i = 0; i < 4; i++) {
            const uint32_t joint = pose + 3 * (e[i] >> 16) + ((e[i] >> 15) & 1u), parent = mats + ((e[i] << 2) & 0x3FFF0u);
            own[i] = raw(j->ls + (joint & 0x3FFF0u));
            q[i] = floats_at(j, joint + 0x10);
            t[i] = floats_at(j, joint + 0x20);
            for (uint32_t r = 0; r < 4; r++) p[r][i] = floats_at(j, parent + 16 * r);
        }
        _MM_TRANSPOSE4_PS(q[0], q[1], q[2], q[3]);
        _MM_TRANSPOSE4_PS(t[0], t[1], t[2], t[3]);
        for (int r = 0; r < 4; r++) _MM_TRANSPOSE4_PS(p[r][0], p[r][1], p[r][2], p[r][3]);
        const __m128 apart_ = _mm_castsi128_ps(_mm_slli_epi32(entry, 31));   /* bit 0: the parent's scale stays out */
        const __m128 s[3] = { _mm_blendv_ps(p[3][0], one, apart_), _mm_blendv_ps(p[3][1], one, apart_), _mm_blendv_ps(p[3][2], one, apart_) };
        range k = range_new();
        fast_under_parent(q, t, s, p[3], (const __m128(*)[4])p, o, 0, &k);
        if (__builtin_expect(!in_range(&k, 0), 0)) slow_under_parent(q, t, s, p[3], (const __m128(*)[4])p, o);
        for (int r = 0; r < 3; r++) _MM_TRANSPOSE4_PS(o[r][0], o[r][1], o[r][2], o[r][3]);
        for (int i = 0; i < 4; i++) {
            const uint32_t to = mats + ((e[i] >> 14) & 0x3FFF0u);
            for (uint32_t r = 0; r < 3; r++) ls_put_quad(c, to + 16 * r, _mm_castps_si128(o[r][i]));
            put_raw(j->ls + ((to + 0x30) & 0x3FFF0u), own[i]);
        }
    }
    if (replaying())
        for (uint32_t i = 0; i < 4 * groups; i++) {
            const uint32_t e = ls_u32(c, list + 4 * i);
            leftover_copy(j, (pose + 3 * (e >> 16) + ((e >> 15) & 1u)) & 0x3FFF0u, (mats + ((e >> 14) & 0x3FFF0u) + 0x30) & 0x3FFF0u, 16);
        }
    return 1;
}

/* 37, 38: the matrices of `count` joints, scaled, for 38 times the bind matrix, seen through the view, as columns. */
FORCE_INLINE int place_all(job* j, const int with_bind)
{
    const uint32_t count = arg(j, 0), last = with_bind ? 4 : 3;
    if (count == 0 || count > 0x1000u || !aligned(arg(j, 1) | arg(j, 2) | arg(j, 3) | (with_bind ? arg(j, 4) : 0))) return 0;
    const uint32_t mats = arg_address(j, 1), bind = arg_address(j, 2), view = arg_address(j, (int)last - 1), out = arg_address(j, (int)last);
    if (!fits(mats, 64 * count) || !fits(out, 64 * count) || !fits(view, 48) || !apart(mats, 64 * count, out, 64 * count) ||
        !apart(view, 48, out, 64 * count)) return 0;
    if (with_bind && (!fits(bind, 48 * count) || !apart(bind, 48 * count, out, 64 * count))) return 0;
    const __m128 rows[3] = { floats(j->ls + view), floats(j->ls + view + 16), floats(j->ls + view + 32) };
    range kv = range_new();
    fast_v col[4];
    fast_columns(rows, col, 0, &kv);
    const uint8_t *m = j->ls + mats, *b = j->ls + bind;
    uint8_t* to = j->ls + out;
    for (uint32_t i = 0; i < count; i++, m += 64, to += 64) {
        const __m128 mat[4] = { floats(m), floats(m + 16), floats(m + 32), floats(m + 48) };
        __m128 bm[3], r[4];
        if (with_bind) {
            for (int c = 0; c < 3; c++) bm[c] = floats(b + 16 * c);
            b += 48;
        }
        range k = kv;
        fast_place(mat, with_bind ? bm : 0, col, r, 0, &k);
        if (__builtin_expect(!in_range(&k, 0), 0)) slow_place(mat, with_bind ? bm : 0, rows, r);
        for (int c = 0; c < 4; c++) put_floats(to + 16 * c, r[c]);
    }
    return 1;
}
static int cmd_place(job* j) { return place_all(j, 0); }
static int cmd_place_bound(job* j) { return place_all(j, 1); }

/* 2B: four floats become four quadwords, each beginning with another of them. */
static int cmd_spread(job* j)
{
    const uint32_t n = arg(j, 0), count = (n + 3u) & ~3u;
    if (n == 0 || n > 0x4000u || !aligned(arg(j, 1) | arg(j, 2))) return 0;
    const uint32_t from = arg_address(j, 1), to = arg_address(j, 2);
    if (!fits(from, 4 * count) || !fits(to, 16 * count) || !apart(from, 4 * count, to, 16 * count)) return 0;
    const uint8_t* s = j->ls + from;
    uint8_t* d = j->ls + to;
    for (uint32_t i = 0; i < count; i += 4, s += 16, d += 64) {
        const __m128i v = raw(s);
        put_raw(d, v);
        put_raw(d + 16, _mm_shuffle_epi32(v, 0x39));
        put_raw(d + 32, _mm_shuffle_epi32(v, 0x4E));
        put_raw(d + 48, _mm_shuffle_epi32(v, 0x93));
    }
    return 1;
}

/* ---- commands: set-up --------------------------------------------------------------------------------------------- */
/* An address argument as the original works it out: a whole quadword, of which only the first word is the address. The
 * other three are stored with it. Both the base addresses and the arguments are turned: the arguments by `skip` bytes, so
 * that the address argument is the low half of word 0, the bases by the four low bits of that. */
FORCE_INLINE __m128i quad_turned(__m128i v, uint32_t by)
{
    const __m128i i = _mm_add_epi8(_mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12), _mm_set1_epi8((char)by));
    return _mm_shuffle_epi8(v, _mm_and_si128(i, _mm_set1_epi8(15)));
}
FORCE_INLINE __m128i address_quad(const uint8_t* args, __m128i args_raw, __m128i base_raw, const int skip)
{
    return _mm_add_epi32(quad_turned(base_raw, args[skip + 3] & 15u), _mm_and_si128(quad_turned(args_raw, (uint32_t)skip), _mm_set1_epi32((int)0xFFF0FFF0u)));
}
FORCE_INLINE uint32_t word0(__m128i v) { return (uint32_t)_mm_cvtsi128_si32(v); }

/* 1F: the work memory of a pose: addresses of its parts, and the default joints. */
static int cmd_new_pose(job* j)
{
    if (!aligned(arg(j, 1) | arg(j, 2) | arg(j, 3) | arg(j, 4) | arg(j, 5) | arg(j, 6))) return 0;
    const uint32_t joints = j->a[0], floats_ = j->a[1];
    const __m128i ar = raw(j->a), br = raw(j->ls + V_BASE);
    const __m128i pose = address_quad(j->a, ar, br, 2), loose = address_quad(j->a, ar, br, 4), stream = address_quad(j->a, ar, br, 6);
    const uint32_t from = arg_address(j, 1), source = arg_address(j, 5), work = arg_address(j, 6);
    const __m128i heap = _mm_add_epi32(address_quad(j->a, ar, br, 10), _mm_set1_epi32(96));
    const __m128i src = ls_quad(j->ctx, source);
    const __m128i mask0 = raw(j->ls + (from & 0x3FFF0u)), mask1 = raw(j->ls + ((from + 16) & 0x3FFF0u));
    spu_context* c = j->ctx;
    ls_put_quad(c, work + 0x20, pose);
    ls_put_quad(c, work + 0x30, loose);
    ls_put_quad(c, work, heap);
    ls_put_quad(c, work + 0x50, _mm_add_epi32(heap, _mm_set1_epi32(0x1100)));
    ls_put_quad(c, work + 0x40, _mm_shuffle_epi32(src, 0));
    ls_put_quad(c, work + 0x10, _mm_add_epi32(_mm_shuffle_epi32(src, 0x39), stream));
    /* the masks behind the floats and behind the joints; which of the two addresses gets which depends on the counts */
    const uint32_t size = (4 * ((floats_ + 15u) & 255u)) & ~15u;
    const uint32_t behind_floats = word0(loose) + size, behind_joints = word0(pose) + 48 * (joints + 1);
    put_raw(j->ls + ((size == 48 ? behind_joints : behind_floats) & 0x3FFF0u), mask1);
    put_raw(j->ls + ((joints == 0 ? behind_floats : behind_joints) & 0x3FFF0u), mask0);
    return 1;
}

/* 26: three addresses for the matrix commands. */
static int cmd_new_matrices(job* j)
{
    if (!aligned(arg(j, 0) | arg(j, 1) | arg(j, 2) | arg(j, 3))) return 0;
    const __m128i ar = raw(j->a), br = raw(j->ls + V_BASE);
    const __m128i first = _mm_add_epi32(quad_turned(br, j->a[1] & 15u),
                                        _mm_and_si128(_mm_srli_epi32(_mm_shuffle_epi8(ar, NATIVE_BSWAP), 16), _mm_set1_epi32((int)0xFFF0FFF0u)));
    const __m128i second = address_quad(j->a, ar, br, 0), third = address_quad(j->a, ar, br, 2);
    const uint32_t to = arg_address(j, 3);
    ls_put_quad(j->ctx, to, first);
    ls_put_quad(j->ctx, to + 0x10, second);
    ls_put_quad(j->ctx, to + 0x20, third);
    return 1;
}

/* 3C: a time in an animation -> its key frame, how far to the next, and where the frame's data lies in main memory (goes
 * into a DMA list element of the next batch). */
static int cmd_key_frame(job* j)
{
    if (!aligned(arg(j, 0) | arg(j, 1) | arg(j, 6))) return 0;
    const uint32_t clip = arg_address(j, 6), head = ls_u32(j->ctx, clip), flags = head >> 16, frames = head & 0xFFFFu;
    if (flags & 48u) return 0;                                   /* frames of different sizes */
    const uint32_t tb = arg_word(j, 2), rb = ls_u32(j->ctx, clip + 4), lb = ls_u32(j->ctx, clip + 8);
    if ((tb << 1) >= F_2P63 || (rb << 1) >= F_2P63 || (lb << 1) >= F_2P63) return 0;
    const __m128 t = _mm_castsi128_ps(_mm_cvtsi32_si128((int)tb)), rate = _mm_castsi128_ps(_mm_cvtsi32_si128((int)rb));
    const __m128 length = _mm_castsi128_ps(_mm_cvtsi32_si128((int)lb)), zero = _mm_setzero_ps();
    __m128 at;
    if (flags & 1u) {                                            /* it repeats: `rate` = 1 / length */
        const __m128 rounds = _mm_andnot_ps(_mm_set1_ps(-0.0f), _mm_mul_ss(t, rate));
        if (word0(_mm_castps_si128(rounds)) >= 0x4B000000u) return 0;
        const __m128 part = _mm_sub_ss(rounds, _mm_cvtsi32_ss(zero, _mm_cvttss_si32(rounds)));
        if (tb >> 31) {
            const __m128d l = _mm_cvtss_sd(_mm_setzero_pd(), length);
            at = _mm_cvtsd_ss(zero, _mm_sub_sd(l, _mm_mul_sd(_mm_cvtss_sd(_mm_setzero_pd(), part), l)));
        } else at = _mm_mul_ss(part, length);
        at = _mm_add_ss(at, zero);
    } else if (_mm_comigt_ss(t, length)) at = length;
    else at = tb >> 31 ? zero : t;
    const uint32_t ab = word0(_mm_castps_si128(at));
    if (ab >= 0x4B000000u) return 0;                             /* also a negative one */
    const uint32_t last = frames > 1 ? frames - 2 : 0, whole = (uint32_t)_mm_cvttss_si32(at), frame = whole < last ? whole : last;
    const int32_t stride = (int16_t)(ls_u32(j->ctx, clip + 0x1C) >> 16);
    if (stride < 0 || frame > 0x7FFFu) return 0;
    const uint32_t ofs = frame * (uint32_t)stride, size = ((2 * (uint32_t)stride + ofs + 15u) & ~15u) - (ofs & ~15u);
    const uint32_t data = ls_u32(j->ctx, clip + 0x18), to = arg_address(j, 1);
    const uint32_t rest = word0(_mm_castps_si128(_mm_add_ss(_mm_sub_ss(at, _mm_cvtsi32_ss(zero, (int)frame)), zero)));
    ls_put32(j->ctx, j->base[3] + arg(j, 0), (ofs & ~15u) + data + arg_word(j, 4));
    ls_put_quad(j->ctx, to, _mm_setr_epi32((int)rest, (int)(ofs & 15u), (int)size, 0));
    return 1;
}

/* 03: room for a result: the third base address = the next free bytes of the output buffer, and the DMA list gets the
 * pieces that write them to main memory. A full buffer, and the first use, are left to the translated handler. */
static int cmd_result(job* j)
{
    spu_context* c = j->ctx;
    const uint32_t size = arg(j, 0), which = ls_u32(c, V_OUT_SLOT), slot = ls_u32(c, V_OUT_SLOT + (which & 12u));
    const uint32_t used = ls_u32(c, V_OUT_USED), list = ls_u32(c, V_OUT_USED + 4);
    if (size == 0 || size > 0x3F80u || slot == 0) return 0;
    if ((int32_t)used > (int32_t)(0x3F80u - size) || (int32_t)((((size - 1) >> 11) & ~7u) + list) > 120) return 0;
    if (list & 7u) return 0;
    ls_put32(c, V_BASE + 8, slot + 128 + used);
    ls_put32(c, slot + list, size);                              /* one piece: they hold 16 KB */
    ls_put32(c, slot + list + 4, arg_word(j, 1));
    ls_put_quad(c, V_LIST_HEAD + which, ls_quad(c, slot));
    ls_put32(c, V_OUT_USED, used + size);
    ls_put32(c, V_OUT_USED + 4, list + 8);
    return 1;
}

/* ---- the interpreter ---------------------------------------------------------------------------------------------- */
#define WRCH(c, ch, v) spu_wrch((c), (ch), spu_make_preferred_u32(v))

/* A call into translated code, as the translation makes it. */
FORCE_INLINE void call_translated(spu_context* c, uint32_t target, uint32_t back)
{
    spu_native_call(c, target, back);
}
/* One of the job manager's functions: interrupts are off inside. */
static void call_manager(spu_context* c, uint32_t target, uint32_t back)
{
    c->int_enable = 0;
    call_translated(c, target, back);
    c->int_enable = 1;
}
FORCE_INLINE uint32_t slot_of(const u128 r3) { return r3._u32[0] << 24 | ((r3._u32[1] >> 14) & ~3u); }

typedef struct {
    job      j;
    uint32_t manager;       /* the job manager's table of functions */
    uint32_t ip;
    u128     head;          /* the current batch: {commands, next batch's list, prologue, size of that list} */
    uint32_t next, list;    /* where the next batch goes, and the DMA list that reads it */
} interpreter;

FORCE_INLINE void push(spu_context* c, int32_t size)
{
    const uint32_t sp = c->gpr[1]._u32[0];
    ls_put_quad(c, sp - (uint32_t)size, spu__xl(c->gpr[1]));
    ls_put_quad(c, sp + 0x10, spu__xl(spu_link(INTERPRETER)));
    c->gpr[1] = spu_ai(c->gpr[1], -size);
}
FORCE_INLINE __m128i one_word(uint32_t w) { return _mm_cvtsi32_si128((int)w); }

static void read_next(interpreter* t)
{
    spu_context* c = t->j.ctx;
    c->int_enable = 0;
    WRCH(c, MFC_LSA, t->next);
    WRCH(c, MFC_EAH, 0);
    WRCH(c, MFC_EAL, t->list);
    WRCH(c, MFC_Size, t->head._u32[3]);
    WRCH(c, MFC_TagID, t->next >> 24);
    WRCH(c, MFC_Cmd, MFC_GETL_CMD);
    c->int_enable = 1;
}

/* Command 1: wait for the batch that was read meanwhile, begin with it, and start to read the one after it, whose address
 * list lies in this one. A batch may have a prologue: commands that complete that list first. */
static void next_batch(interpreter* t)
{
    spu_context* c = t->j.ctx;
    const uint32_t which = ls_u32(c, V_IN_SLOT), slot = ls_u32(c, V_IN_SLOT + (which & 12u)), tag = (slot >> 24) & 63u;
    const uint32_t mask = tag < 32 ? 1u << tag : 0;
    for (;;) {
        c->int_enable = 0;
        WRCH(c, MFC_WrTagMask, mask);
        WRCH(c, MFC_WrTagUpdate, 0);
        const uint32_t done = spu_rdch(c, MFC_RdTagStat)._u32[0];
        c->int_enable = 1;
        if (done == mask) break;
    }
    const uint32_t other = 12u - which, more = t->head._u32[1], prologue = t->head._u32[2] ? slot + t->head._u32[2] : 0;
    ls_put32(c, V_BASE, slot);
    ls_put32(c, V_BASE + 12, slot);
    ls_put32(c, V_IN_SLOT, other);
    t->ip = slot + t->head._u32[0];
    const uint32_t other_at = V_IN_SLOT + (other & 12u);

    if (more == 0) {                                             /* the last one: its buffer goes back */
        c->gpr[4] = spu_ila(0);
        c->gpr[5] = spu_make_preferred_u32((other - 4) >> 2);
        call_manager(c, ls_u32(c, t->manager + 0x18), 0xD63C);
        ls_put32(c, other_at, 0);
        ls_put32(c, V_IN_SLOT + 12, 0xFFFFFFFFu);
        call_manager(c, ls_u32(c, t->manager + 0x14), 0xD66C);
        return;
    }
    t->list = slot + more + 16;
    _mm_storeu_si128((__m128i*)t->head._u8, ls_quad(c, slot + more));
    t->next = ls_u32(c, other_at);
    if (t->next == 0) {
        c->gpr[4] = spu_ila(0);
        c->gpr[5] = spu_ila(1);
        c->gpr[6] = spu_ila(1);
        call_manager(c, ls_u32(c, t->manager + 4), 0xD53C);
        t->next = slot_of(c->gpr[3]);
        ls_put32(c, other_at, t->next);
    }
    if (prologue == 0) { read_next(t); return; }

    /* the state goes to the stack; the prologue's command 0 (or 1) brings it back */
    push(c, 112);
    const uint32_t sp = c->gpr[1]._u32[0];
    const __m128i handlers = ls_quad(c, V_HANDLERS), base = ls_quad(c, V_BASE);
    ls_put_quad(c, sp + 0x20, handlers);
    ls_put_quad(c, sp + 0x30, base);
    ls_put_quad(c, sp + 0x40, one_word(t->next));
    ls_put_quad(c, sp + 0x50, one_word(t->list));
    ls_put_quad(c, sp + 0x60, one_word(t->ip));
    ls_put32(c, V_BASE + 12, t->list);
    ls_put32(c, V_HANDLERS, OP_END_PRE);
    ls_put32(c, V_HANDLERS + 4, OP_END_PRE);
    t->ip = prologue;
}
static void end_prologue(interpreter* t)
{
    spu_context* c = t->j.ctx;
    const uint32_t sp = c->gpr[1]._u32[0];
    ls_put_quad(c, V_HANDLERS, ls_quad(c, sp + 0x20));
    ls_put_quad(c, V_BASE, ls_quad(c, sp + 0x30));
    t->next = ls_u32(c, sp + 0x40);
    t->list = ls_u32(c, sp + 0x50);
    t->ip = ls_u32(c, sp + 0x60);
    c->gpr[1] = spu_ai(c->gpr[1], 112);
    read_next(t);
}

/* Command 2: a sub-list with its own first and last base address. */
FORCE_INLINE void sub_list(interpreter* t, uint32_t back)
{
    spu_context* c = t->j.ctx;
    const job* j = &t->j;
    const uint32_t h0 = arg(j, 0), h1 = arg(j, 1);
    push(c, 80);
    const uint32_t sp = c->gpr[1]._u32[0];
    ls_put_quad(c, sp + 0x20, one_word(back));
    ls_put_quad(c, sp + 0x30, ls_quad(c, V_BASE));
    ls_put_quad(c, sp + 0x40, ls_quad(c, V_HANDLERS));
    t->ip = j->base[(h0 >> 2) & 3] + (h0 & 0xFFF0u);
    ls_put32(c, V_BASE, t->ip);
    /* the original adds both offsets as one word: the first one ends up above the address, and stays there */
    ls_put32(c, V_BASE + 12, j->base[(h1 >> 2) & 3] + ((h0 & 0xFFF0u) << 16 | (h1 & 0xFFF0u)));
    ls_put32(c, V_HANDLERS, OP_END_SUB);
}
FORCE_INLINE void end_sub_list(interpreter* t)
{
    spu_context* c = t->j.ctx;
    const uint32_t sp = c->gpr[1]._u32[0];
    t->ip = ls_u32(c, sp + 0x20);
    ls_put32(c, V_BASE, ls_u32(c, sp + 0x30));
    ls_put32(c, V_BASE + 12, ls_u32(c, sp + 0x3C));
    ls_put_quad(c, V_HANDLERS, ls_quad(c, sp + 0x40));
    c->gpr[1] = spu_ai(c->gpr[1], 80);
}

/* Command 0 of the outermost list: write the results that are still in the buffer. 0 = something is not as it should be. */
static int end_job(interpreter* t)
{
    spu_context* c = t->j.ctx;
    if (ls_u32(c, V_IN_SLOT + 12) == 0) return 0;
    if (ls_u32(c, V_OUT_USED) == 0) return 1;
    const uint32_t which = ls_u32(c, V_OUT_SLOT), slot = ls_u32(c, V_OUT_SLOT + (which & 12u));
    const __m128i d = _mm_xor_si128(ls_quad(c, slot), ls_quad(c, V_LIST_HEAD + which));
    if (!_mm_testz_si128(d, d)) return 0;
    const uint32_t size = ls_u32(c, V_OUT_USED + 4);
    c->int_enable = 0;
    WRCH(c, MFC_EAL, slot);
    WRCH(c, MFC_EAH, 0);
    WRCH(c, MFC_Size, size);
    WRCH(c, MFC_LSA, slot + 128);
    WRCH(c, MFC_TagID, slot >> 24);
    WRCH(c, MFC_Cmd, MFC_PUTL_CMD);
    c->int_enable = 1;
    return 1;
}

FORCE_INLINE int command(job* j, uint32_t op)
{
    switch (op) {
    case 0x03: return cmd_result(j);
    case 0x08: return cmd_copy(j);
    case 0x0B: return cmd_cut_streams(j);
    case 0x0F: return cmd_between(j);
    case 0x10: return cmd_between_arc(j);
    case 0x16: return cmd_half_floats(j);
    case 0x18: return cmd_small_quats(j);
    case 0x1B: return cmd_fields(j);
    case 0x1E: return cmd_rotations(j);
    case 0x1F: return cmd_new_pose(j);
    case 0x22: return cmd_blend_poses(j);
    case 0x23: return cmd_blend_floats(j);
    case 0x26: return cmd_new_matrices(j);
    case 0x28: return cmd_chain(j);
    case 0x2B: return cmd_spread(j);
    case 0x37: return cmd_place(j);
    case 0x38: return cmd_place_bound(j);
    case 0x3C: return cmd_key_frame(j);
    default:   return 0;
    }
}

/* 0xD340: the job's main function. r1 = stack, r0 = the way back. */
static int animation_job(spu_context* ctx)
{
    const uint32_t sp0 = ctx->gpr[1]._u32[0];
    if ((sp0 & 15u) || sp0 < 0x11000u || sp0 > LS_SIZE - 0x100u || !SPU__RZ_ON) return 0;
    if (ls_u8(ctx, V_OUT_BUFFER + 13) != 0x10) return 0;         /* buffers of 16 KB */
    for (uint32_t i = 0; i < COMMANDS; i++)
        if (ls_u32(ctx, V_HANDLERS + 4 * i) != home[i]) return 0;

    const u128 r0 = ctx->gpr[0], r1 = ctx->gpr[1];
    u128 saved[8];
    memcpy(saved, &ctx->gpr[80], sizeof saved);
    ls_put_quad(ctx, sp0 - 176, spu__xl(r1));
    ctx->gpr[1] = spu_ai(r1, -176);
    ls_put_quad(ctx, sp0 + 0x10, spu__xl(r0));
    for (uint32_t i = 0; i < 8; i++) ls_put_quad(ctx, sp0 - 176 + 0x20 + 16 * i, spu__xl(saved[i]));

    interpreter t;
    t.j.ctx = ctx;
    t.j.ls = ctx->ls;
    t.j.leftovers = 0;
    t.manager = (ls_u32(ctx, V_MANAGER) + 48) & 0x3FFF0u;
    ctx->gpr[80] = spu_make_preferred_u32(ls_u32(ctx, V_MANAGER) + 48);

    /* one buffer with two halves for the batches, and one for the results */
    ls_put_quad(ctx, V_ALLOC, ls_quad(ctx, V_OUT_BUFFER));
    ls_put_quad(ctx, V_ALLOC + 0x10, ls_quad(ctx, 0xE990));
    ls_put_quad(ctx, V_ALLOC + 0x20, ls_quad(ctx, 0xE9A0));
    ctx->gpr[3] = spu_ila(V_ALLOC);
    call_manager(ctx, ls_u32(ctx, t.manager), 0xD3C0);
    ctx->gpr[4] = spu_ila(0);
    ctx->gpr[5] = spu_ila(0);
    ctx->gpr[6] = spu_ila(1);
    call_manager(ctx, ls_u32(ctx, t.manager + 4), 0xD3E0);
    const uint32_t first = slot_of(ctx->gpr[3]);
    ctx->gpr[4] = spu_ila(1);
    ctx->gpr[5] = spu_ila(0);
    ctx->gpr[6] = spu_ila(0);
    call_manager(ctx, ls_u32(ctx, t.manager + 4), 0xD42C);
    const uint32_t work = (ctx->gpr[3]._u32[1] >> 14) & ~3u;
    ls_put_quad(ctx, V_OUT_USED, _mm_setzero_si128());
    ls_put_quad(ctx, V_IN_SLOT, _mm_setr_epi32(4, (int)first, 0, 0));
    ls_put_quad(ctx, V_OUT_SLOT, _mm_setr_epi32(4, 0, 0, 0));
    ls_put_quad(ctx, V_BASE, _mm_setr_epi32((int)(first & 0x00FFFFFFu), (int)work, 0, 0));
    _mm_storeu_si128((__m128i*)t.head._u8, ls_quad(ctx, first));
    next_batch(&t);

    for (;;) {
        const uint32_t at = t.ip & 0x3FFFFu;
        if ((at & 1u) || at > LS_SIZE - 32) break;
        const uint32_t n = ctx->ls[at], op = ctx->ls[at + 1];
        if (n > 8 || op >= COMMANDS) break;
        const uint32_t handler = ls_u32(ctx, V_HANDLERS + 4 * op), next = t.ip + 2 + 2 * n;
        if (op < 2) {
            if (handler == OP_END_SUB) end_sub_list(&t);
            else if (handler == OP_END_PRE) end_prologue(&t);
            else if (handler == OP_NEXT) { t.ip = next; next_batch(&t); }
            else if (handler == OP_END && end_job(&t)) {
                ctx->gpr[0] = r0;
                ctx->gpr[1] = r1;
                memcpy(&ctx->gpr[80], saved, sizeof saved);
                spu_native_dead_ls(sp0 - 0x1000u, sp0);
                spu_native_dead_ls(0x3F9C0, 0x3FEC0);    /* the interrupt handler's save area: it is taken at other places */
                if (replaying()) leftovers_dead(&t.j);
                return 1;
            } else break;
            continue;
        }
        t.j.a = ctx->ls + at + 2;
        const __m128i base = ls_quad(ctx, V_BASE);
        _mm_storeu_si128((__m128i*)t.j.base, base);
        const int known = handler == home[op] && _mm_testz_si128(base, _mm_set1_epi32(15));
        if (op == 0x02) {
            if (!known || !aligned(arg(&t.j, 0) | arg(&t.j, 1))) break;
            sub_list(&t, next);
            continue;
        }
        t.ip = next;
        if (known && command(&t.j, op)) continue;
        _mm_storeu_si128((__m128i*)ctx->gpr[3]._u8, words(t.j.a));
        _mm_storeu_si128((__m128i*)ctx->gpr[4]._u8, base);
        ctx->gpr[81] = spu_make_preferred_u32(next);
        call_translated(ctx, handler, INTERPRETER);
    }

    /* Not understood: the translated interpreter goes on from this command to the end of the job. */
    ctx->gpr[81] = spu_make_preferred_u32(t.ip);
    ctx->gpr[85] = t.head;
    ctx->pc = INTERPRETER;
    const int32_t image = (int32_t)ctx->image_id;
    ctx->host_depth++;
    spu_indirect_branch(ctx);
    spu_drain_call(ctx, r0._u32[0]);
    ctx->host_depth--;
    spu_img_restore(ctx, image);
    spu_native_dead_ls(sp0 - 0x1000u, sp0);
    spu_native_dead_ls(0x3F9C0, 0x3FEC0);
    if (replaying()) leftovers_dead(&t.j);
    return 1;
}

SPU_NATIVE(jobmod_6cbbde2f1bfc_e9d68, 0xD340, animation_job)
