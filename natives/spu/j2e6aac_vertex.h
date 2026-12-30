/* Vertices and indices of the geometry job: unpacking what came from main memory (opcodes 10, 11, 12) and packing what the
 * RSX reads (opcode 42). Included by jobmod_2e6aac472eee.c.
 *
 * PACKED VERTICES
 * One stream per attribute: a run of bits, most significant bit first, x y z (w) of a vertex after each other, each with its
 * own width. A field is the upper part of the fraction's lowest bits of a float in [1, 2); value = that float * scale +
 * offset. A component of width 0 is the same number for every vertex.
 *
 * VERTEX STREAMS FOR THE RSX
 * A table says which attributes a stream has and how each is written. The three forms the game uses are done here:
 *     position as 3 floats (12 bytes); normal and tangent as 3 + 4 half floats (14 bytes); both as 11-11-10 bits (8 bytes)
 * A list says which vertices are written: all of them, or the ones the triangle tests left.
 */

FORCE_INLINE int fits(uint32_t a, uint32_t size) { return a < LS_SIZE && size <= LS_SIZE - a; }
FORCE_INLINE __m128i load_i(const uint8_t* p) { return _mm_loadu_si128((const __m128i*)(const void*)p); }
FORCE_INLINE void store_i(uint8_t* p, __m128i v) { _mm_storeu_si128((__m128i*)(void*)p, v); }

/* ---- opcode 10: one vertex attribute ------------------------------------------------------------------------------ */
typedef struct {
    __m128i shuffle[8];   /* for vertex n of eight: brings each field into a big-endian word that ends with its last byte */
    __m128i up[8];        /* moves the field's lowest bit to bit 7: a factor (SSE) or a shift (AVX2) */
    __m128i field;        /* the field's bits, moved to bit 2 */
    __m128i one;          /* 1.0 (+ the stream's bias), as bits */
    __m128 scale, offset;
    __m128i live, fixed;  /* components that have bits; the big-endian words of the others */
    unsigned stride;      /* bits a vertex = bytes per eight vertices */
} unpack_plan;

/* x is in [1, 2): with these exponents nothing leaves the range of ordinary floats and a sum that is not 0 stays above it */
FORCE_INLINE int is_tame(uint32_t f) { const uint32_t e = f >> 23 & 255u; return !f || (e >= 67u && e <= 227u); }

static int unpack_prepare(unpack_plan* u, const uint8_t width[4], const u128* scale, const u128* offset, const u128* bias)
{
    uint32_t end[4], mask[4], live[4];
    u128 one;
    uint32_t sum = 0;
    for (int k = 0; k < 4; k++) {
        const uint32_t w = width[k];
        if (w > 21) return 0;
        sum += w;
        end[k] = sum;
        mask[k] = ((1u << w) - 1u) << 2;
        live[k] = w ? ~0u : 0;
        one._u32[k] = 0x3F800000u + bias->_u32[k];
        if (w && (bias->_u32[k] >= 0x800000u || bias->_u32[k] + mask[k] >= 0x800000u || !is_tame(scale->_u32[k]) ||
                  !is_tame(offset->_u32[k])))
            return 0;
    }
    if (!sum) return 0;
    u->stride = sum;
    u->field = _mm_loadu_si128((const __m128i*)mask);
    u->live = _mm_loadu_si128((const __m128i*)live);
    u->one = _mm_loadu_si128((const __m128i*)one._u8);
    u->scale = _mm_loadu_ps((const float*)(const void*)scale->_u8);
    u->offset = _mm_loadu_ps((const float*)(const void*)offset->_u8);
    const u128 constant = spu_fma_lean(one, *scale, *offset);
    u->fixed = _mm_andnot_si128(u->live, _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)constant._u8), NATIVE_BSWAP));

    const __m128i ends = _mm_loadu_si128((const __m128i*)end), seven = _mm_set1_epi32(7);
    for (unsigned n = 0; n < 8; n++) {
        const __m128i e = _mm_add_epi32(ends, _mm_set1_epi32((int)(n * sum & 7u)));               /* where each field ends */
        const __m128i last = _mm_sub_epi32(_mm_srli_epi32(_mm_add_epi32(e, seven), 3), _mm_set1_epi32(4));  /* its word's start */
        const __m128i low = _mm_and_si128(_mm_sub_epi32(_mm_setzero_si128(), e), seven);          /* bits behind it */
        u->shuffle[n] = _mm_add_epi8(_mm_shuffle_epi8(last, _mm_setr_epi8(0, 0, 0, 0, 4, 4, 4, 4, 8, 8, 8, 8, 12, 12, 12, 12)),
                                     _mm_set1_epi32(0x00010203));   /* a byte before the start is negative: reads as 0 */
#if defined(__AVX2__) && defined(__FMA__)
        u->up[n] = _mm_sub_epi32(seven, low);
#else
        u->up[n] = _mm_shuffle_epi8(_mm_setr_epi8(-128, 64, 32, 16, 8, 4, 2, 1, 0, 0, 0, 0, 0, 0, 0, 0),
                                    _mm_or_si128(low, _mm_set1_epi32((int)0x80808000u)));
#endif
    }
    return 1;
}

static __attribute__((noinline)) void unpack_run(const unpack_plan* u, const uint8_t* from, uint8_t* to, unsigned eights)
{
    unsigned at[8];
    for (unsigned n = 0; n < 8; n++) at[n] = n * u->stride >> 3;
#if defined(__AVX2__) && defined(__FMA__)
    const __m256i field = _mm256_broadcastsi128_si256(u->field), one = _mm256_broadcastsi128_si256(u->one);
    const __m256i live = _mm256_broadcastsi128_si256(u->live), fixed = _mm256_broadcastsi128_si256(u->fixed);
    const __m256i swap = _mm256_broadcastsi128_si256(NATIVE_BSWAP);
    const __m256 scale = _mm256_broadcast_ps(&u->scale), offset = _mm256_broadcast_ps(&u->offset);
    for (; eights; eights--, from += u->stride, to += 128)
        for (unsigned n = 0; n < 8; n += 2) {
            __m256i v = _mm256_inserti128_si256(_mm256_castsi128_si256(load_i(from + at[n])), load_i(from + at[n + 1]), 1);
            v = _mm256_shuffle_epi8(v, _mm256_loadu_si256((const __m256i*)&u->shuffle[n]));
            v = _mm256_srli_epi32(_mm256_sllv_epi32(v, _mm256_loadu_si256((const __m256i*)&u->up[n])), 5);
            v = _mm256_add_epi32(_mm256_and_si256(v, field), one);
            v = _mm256_castps_si256(_mm256_fmadd_ps(_mm256_castsi256_ps(v), scale, offset));
            v = _mm256_or_si256(_mm256_and_si256(_mm256_shuffle_epi8(v, swap), live), fixed);
            _mm256_storeu_si256((__m256i*)(void*)(to + 16 * n), v);
        }
#else
    const __m128d scale0 = _mm_cvtps_pd(u->scale), scale1 = _mm_cvtps_pd(_mm_movehl_ps(u->scale, u->scale));
    const __m128d offset0 = _mm_cvtps_pd(u->offset), offset1 = _mm_cvtps_pd(_mm_movehl_ps(u->offset, u->offset));
    const __m128i field = u->field, one = u->one, live = u->live, fixed = u->fixed, swap = NATIVE_BSWAP;
    for (; eights; eights--, from += u->stride, to += 128)
        for (unsigned n = 0; n < 8; n++) {
            __m128i v = _mm_shuffle_epi8(load_i(from + at[n]), u->shuffle[n]);
            v = _mm_srli_epi32(_mm_mullo_epi32(v, u->up[n]), 5);
            const __m128 x = _mm_castsi128_ps(_mm_add_epi32(_mm_and_si128(v, field), one));
            const __m128d a = _mm_add_pd(_mm_mul_pd(_mm_cvtps_pd(x), scale0), offset0);
            const __m128d b = _mm_add_pd(_mm_mul_pd(_mm_cvtps_pd(_mm_movehl_ps(x, x)), scale1), offset1);
            v = _mm_castps_si128(_mm_movelh_ps(_mm_cvtpd_ps(a), _mm_cvtpd_ps(b)));
            store_i(to + 16 * n, _mm_or_si128(_mm_and_si128(_mm_shuffle_epi8(v, swap), live), fixed));
        }
#endif
}

/* 0x7A38(context, command): attribute (first word >> 20) & 15 of the vertex layout, from the input at (first word & 0xFFFF),
 * to the top of the context's stack. */
static int unpack_vertices(spu_context* ctx)
{
    const uint32_t geo = ctx->gpr[3]._u32[0] & 0x3FFFFu, cmd = ctx->gpr[4]._u32[0];
    if ((geo & 15u) || !SPU__RZ_ON) return 0;
    const uint32_t layout = ls_u32(ctx, geo + 0x2D4), record = layout + (cmd >> 17 & 0x78u) + 8u;
    const uint32_t src = ls_u32(ctx, geo + 0x90) + (cmd & 0xFFFFu), dst = ls_u32(ctx, geo + 0xA0);
    const uint32_t slot = ls_u32(ctx, geo + 0x250);
    if ((record & 7u) || !fits(record, 8) || slot > 15u || (dst & 15u)) return 0;

    const uint8_t* const r = ctx->ls + record;   /* meaning, flags, where the numbers are (16 bits), four widths */
    const unsigned meaning = r[0], flags = r[1], comps = flags & 15u;
    if ((comps != 3 && comps != 4) || (flags & 0x90u)) return 0;
    const uint32_t numbers = (flags & 0x40 ? layout : ls_u32(ctx, geo + 0x2D0)) + be16(r + 2);
    if ((numbers & 3u) || !fits(numbers, 48)) return 0;
    u128 scale, offset, bias;
    for (unsigned k = 0; k < 4; k++) {
        scale._u32[k] = ls_u32(ctx, numbers + 4u * k);
        offset._u32[k] = ls_u32(ctx, numbers + 4u * (comps + k));
        bias._u32[k] = flags & 0x20 ? ls_u32(ctx, numbers + 4u * (2u * comps + k)) : 0;
    }

    uint32_t count = (ls_u32(ctx, geo + 0x100) + 3u) & 0xFFFCu;
    if (count == 8) count = 12;                  /* the SPU's loops are unrolled: this many come out */
    const uint32_t eights = (count + 7u) >> 3;
    unpack_plan u;
    if (!eights || !unpack_prepare(&u, r + 4, &scale, &offset, &bias)) return 0;
    const uint32_t in_size = eights * u.stride + 16u, out_size = eights * 128u;
    if (!fits(src, in_size) || !fits(dst, out_size) || !apart(src, in_size, dst, out_size) || !apart(geo, 0x500, dst, out_size) ||
        !apart(record, 8, dst, out_size) || !apart(numbers, 48, dst, out_size))
        return 0;

    unpack_run(&u, ctx->ls + src, ctx->ls + dst, eights);
    ls_put32(ctx, geo + 0x250, slot + 1u);
    ls_put32(ctx, geo + 0xA0, dst + ((ls_u32(ctx, geo + 0x108) + 15u) & ~15u));
    if (meaning >= 1 && meaning <= 5) ls_put32(ctx, geo + 0x2AC + 4u * meaning, dst);
    ls_put32(ctx, geo + 0x260 + 4u * slot, dst);
    ctx->ls[geo + 0x2A0 + slot] = (uint8_t)meaning;
    return 1;
}

/* ---- opcodes 11, 12: triangles ------------------------------------------------------------------------------------ */
/* 0x7E08 / 0x7E00(context, command): plain 16-bit indices, three a triangle, to 8 bytes a triangle (the first index again
 * as the fourth). Format 0 only; the packed ones (1, 2) stay with the translated code. what: the triangles' place in the
 * context. */
FORCE_INLINE int unpack_triangles(spu_context* ctx, const uint32_t what)
{
    const uint32_t geo = ctx->gpr[3]._u32[0] & 0x3FFFFu, cmd = ctx->gpr[4]._u32[0], counts = ctx->gpr[4]._u32[1];
    const uint32_t src = ls_u32(ctx, geo + 0x90) + (cmd & 0xFFFFu), dst = ls_u32(ctx, geo + 0xA0);
    const uint32_t count = counts >> 16, eights = (count + 7u) >> 3;
    if ((geo & 15u) || (cmd >> 16 & 15u) || !count || (src & 15u) || (dst & 15u)) return 0;
    const uint32_t in_size = eights * 48u + 16u, out_size = eights * 64u;
    if (!fits(src, in_size) || !fits(dst, out_size) || !apart(src, in_size, dst, out_size) || !apart(geo, 0x500, dst, out_size)) return 0;

    const uint8_t* from = ctx->ls + src;
    uint8_t* to = ctx->ls + dst;
    const __m128i spread = _mm_setr_epi8(0, 1, 2, 3, 4, 5, 0, 1, 6, 7, 8, 9, 10, 11, 6, 7);
    for (uint32_t n = 0; n < eights; n++, from += 48, to += 64)
        for (unsigned k = 0; k < 4; k++) store_i(to + 16 * k, _mm_shuffle_epi8(load_i(from + 12 * k), spread));

    ls_put32(ctx, geo + 0xA0, dst + out_size);
    ls_put_quad(ctx, geo + what, _mm_setr_epi32((int)dst, (int)(3u * count), (int)(3u * (counts & 0xFFFFu)), 0));
    return 1;
}
static int unpack_triangles_a(spu_context* ctx) { return unpack_triangles(ctx, 0x110); }
static int unpack_triangles_b(spu_context* ctx) { return unpack_triangles(ctx, 0x120); }

/* 0x9800(from, to, triangles): back to three indices a triangle, for the RSX. Always whole groups of eight. */
static int pack_triangles(spu_context* ctx)
{
    const uint32_t src = ctx->gpr[3]._u32[0], dst = ctx->gpr[4]._u32[0], count = ctx->gpr[5]._u32[0];
    if (!count) return 1;
    const uint32_t eights = (count + 7u) >> 3;
    if (count > 0x4000u || (src & 15u) || (dst & 15u) || !fits(src, eights * 64u) || !fits(dst, eights * 48u) ||
        !apart(src, eights * 64u, dst, eights * 48u))
        return 0;
    const uint8_t* from = ctx->ls + src;
    uint8_t* to = ctx->ls + dst;
    const __m128i close = _mm_setr_epi8(0, 1, 2, 3, 4, 5, 8, 9, 10, 11, 12, 13, -1, -1, -1, -1);
    for (uint32_t n = 0; n < eights; n++, from += 64, to += 48) {
        const __m128i a = _mm_shuffle_epi8(load_i(from), close), b = _mm_shuffle_epi8(load_i(from + 16), close);
        const __m128i c = _mm_shuffle_epi8(load_i(from + 32), close), d = _mm_shuffle_epi8(load_i(from + 48), close);
        store_i(to, _mm_or_si128(a, _mm_slli_si128(b, 12)));
        store_i(to + 16, _mm_or_si128(_mm_srli_si128(b, 4), _mm_slli_si128(c, 8)));
        store_i(to + 32, _mm_or_si128(_mm_srli_si128(c, 8), _mm_slli_si128(d, 4)));
    }
    return 1;
}

/* ---- the list of all vertices ------------------------------------------------------------------------------------- */
/* A vertex in a list is its byte offset, 16 * n; the list of all has + 8 (nobody looks at the low bits). */
#define LIST_MAX 0xF00u

/* 0x8BA4(context, 1), if the context has no list yet: its place in the context: +0x340 list, vertices, -1, 0. All four words
 * at +0xA0 move on, only the first means something. */
FORCE_INLINE uint32_t whole_list_size(uint32_t count) { return ((count << 1 | count >> 31) + 63u) & ~31u; }

static void make_whole_list(spu_context* ctx, uint32_t geo)
{
    const uint32_t list = ls_u32(ctx, geo + 0xA0), count = ls_u32(ctx, geo + 0x104);
    for (unsigned k = 0; k < 4; k++)
        ls_put32(ctx, geo + 0xA0 + 4u * k, ls_u32(ctx, geo + 0xA0 + 4u * k) + whole_list_size(ls_u32(ctx, geo + 0x100 + 4u * k)));
    const __m128i swap = _mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14);
    __m128i v = _mm_setr_epi16(8, 24, 40, 56, 72, 88, 104, 120);
    for (uint32_t n = 0; n < count; n += 8, v = _mm_add_epi16(v, _mm_set1_epi16(128)))
        store_i(ctx->ls + list + 2u * n, _mm_shuffle_epi8(v, swap));
    ls_put_quad(ctx, geo + 0x340, _mm_setr_epi32((int)list, (int)count, -1, 0));
}

/* May make_whole_list run? The place it takes has to be free of what else is used (the caller checks that). */
FORCE_INLINE int whole_list_fits(const spu_context* ctx, uint32_t geo)
{
    const uint32_t list = ls_u32(ctx, geo + 0xA0), count = ls_u32(ctx, geo + 0x104), all = ls_u32(ctx, geo + 0x100);
    return count && count <= LIST_MAX && all <= LIST_MAX && !(list & 15u) && fits(list, 2u * count + 32u) &&
           apart(geo, 0x500, list, 2u * count + 32u);
}

/* ---- opcode 42: a vertex stream for the RSX ----------------------------------------------------------------------- */
typedef enum { OUT_NONE, OUT_FLOAT3, OUT_HALF7, OUT_PACKED2 } out_form;

/* The vertices of a group: straight from the arrays, or through a list of offsets (16 bits, big-endian). */
FORCE_INLINE const uint8_t* vertex(const uint8_t* array, const uint8_t* list, uint32_t n)
{
    return array + (list ? be16(list + 2u * n) & ~15u : 16u * n);
}

FORCE_INLINE void write_float3(const uint8_t* pos, const uint8_t* list, uint8_t* to, uint32_t count)
{
    for (uint32_t n = 0; n < count; n += 4, to += 48) {
        const __m128i a = load_i(vertex(pos, list, n)), b = load_i(vertex(pos, list, n + 1));
        const __m128i c = load_i(vertex(pos, list, n + 2)), d = load_i(vertex(pos, list, n + 3));
        store_i(to, _mm_blend_epi16(a, _mm_slli_si128(b, 12), 0xC0));                              /* x0 y0 z0 x1 */
        store_i(to + 16, _mm_blend_epi16(_mm_srli_si128(b, 4), _mm_slli_si128(c, 8), 0xF0));       /* y1 z1 x2 y2 */
        store_i(to + 32, _mm_blend_epi16(_mm_srli_si128(c, 8), _mm_slli_si128(d, 4), 0xFC));       /* z2 x3 y3 z3 */
    }
}

/* Float to half as the SPU code does it: the sign, the exponent's highest bit and the 14 bits below its next three. From 2^17
 * on: 0x7BFF, also for negative numbers; below 2^-15: 0. high, low: the halves of the floats. */
#if defined(__AVX2__) && defined(__FMA__)
#define H __m256i
#define H_(op) _mm256_##op
#define H_AND _mm256_and_si256
#define H_ANDNOT _mm256_andnot_si256
#define H_OR _mm256_or_si256
#else
#define H __m128i
#define H_(op) _mm_##op
#define H_AND _mm_and_si128
#define H_ANDNOT _mm_andnot_si128
#define H_OR _mm_or_si128
#endif
FORCE_INLINE H halves(H high, H low)
{
    const H rest = H_AND(H_OR(H_(slli_epi16)(high, 3), H_(srli_epi16)(low, 13)), H_(set1_epi16)(0x3FFF));
    const H value = H_OR(H_AND(high, H_(set1_epi16)((short)0xC000)), rest);
    const H exponent = H_AND(high, H_(set1_epi16)(0x7800));
    const H big = H_(cmpgt_epi16)(exponent, H_(set1_epi16)(0x4000)), small = H_(cmpgt_epi16)(H_(set1_epi16)(0x3800), exponent);
    return H_ANDNOT(small, H_(blendv_epi8)(value, H_(set1_epi16)(0x7BFF), big));
}

/* 14 bytes a vertex: a store reaches two bytes into the next one */
FORCE_INLINE void write_half7(const uint8_t* nrm, const uint8_t* tan, const uint8_t* list, uint8_t* to, uint32_t count)
{
    const __m128i split1 = _mm_setr_epi8(1, 0, 5, 4, 9, 8, 13, 12, 3, 2, 7, 6, 11, 10, 15, 14);   /* four high halves, four low */
    const __m128i order1 = _mm_setr_epi8(1, 0, 3, 2, 5, 4, 9, 8, 11, 10, 13, 12, 15, 14, -1, -1);
    uint8_t* const end = to + 14u * count;
    uint8_t behind[2];
    memcpy(behind, end, 2);
#if defined(__AVX2__) && defined(__FMA__)
    const __m256i split = _mm256_broadcastsi128_si256(split1), order = _mm256_broadcastsi128_si256(order1);
    for (uint32_t i = 0; i < count; i += 2, to += 28) {
        const __m256i n = _mm256_shuffle_epi8(_mm256_inserti128_si256(_mm256_castsi128_si256(load_i(vertex(nrm, list, i))),
                                                                      load_i(vertex(nrm, list, i + 1)), 1), split);
        const __m256i t = _mm256_shuffle_epi8(_mm256_inserti128_si256(_mm256_castsi128_si256(load_i(vertex(tan, list, i))),
                                                                      load_i(vertex(tan, list, i + 1)), 1), split);
        const __m256i h = _mm256_shuffle_epi8(halves(_mm256_unpacklo_epi64(n, t), _mm256_unpackhi_epi64(n, t)), order);
        store_i(to, _mm256_castsi256_si128(h));
        store_i(to + 14, _mm256_extracti128_si256(h, 1));
    }
#else
    for (uint32_t i = 0; i < count; i++, to += 14) {
        const __m128i n = _mm_shuffle_epi8(load_i(vertex(nrm, list, i)), split1), t = _mm_shuffle_epi8(load_i(vertex(tan, list, i)), split1);
        store_i(to, _mm_shuffle_epi8(halves(_mm_unpacklo_epi64(n, t), _mm_unpackhi_epi64(n, t)), order1));
    }
#endif
    memcpy(end, behind, 2);
}

/* A unit vector in a word: v = component * (1 - 2^-11) - 2^-11 (z: 2^-10), as a fraction of 32 bits (too large ones stop at
 * the ends), then the upper 10 bits of z, 11 of y, 11 of x. The scale by 2^31 is part of the constants: a power of two
 * changes no rounding. A float whose bits, as a signed number, are at least 2^31's is too large; that holds for the
 * exponent the host calls infinite too. */
#define UNIT_XY 0x4EFFE000
#define UNIT_Z  0x4EFFC000
#define HALF_XY ((int)0xC9800000u)
#define HALF_Z  ((int)0xCA000000u)

#if defined(__AVX2__) && defined(__FMA__)
FORCE_INLINE __m256i unit_fixed(__m256 v, const int scale, const int offset)
{
    const __m256 r = _mm256_fmadd_ps(v, _mm256_castsi256_ps(_mm256_set1_epi32(scale)), _mm256_castsi256_ps(_mm256_set1_epi32(offset)));
    return _mm256_xor_si256(_mm256_cvttps_epi32(r), _mm256_cmpgt_epi32(_mm256_castps_si256(r), _mm256_set1_epi32(0x4EFFFFFF)));
}
FORCE_INLINE __m256 two_quads(const uint8_t* a, const uint8_t* b)
{
    return _mm256_insertf128_ps(_mm256_castps128_ps256(_mm_loadu_ps((const float*)(const void*)a)), _mm_loadu_ps((const float*)(const void*)b), 1);
}
FORCE_INLINE __m256 bswap8(__m256 v) { return _mm256_castsi256_ps(_mm256_shuffle_epi8(_mm256_castps_si256(v), _mm256_broadcastsi128_si256(NATIVE_BSWAP))); }

FORCE_INLINE void write_packed2(const uint8_t* nrm, const uint8_t* tan, const uint8_t* list, uint8_t* to, uint32_t count)
{
    for (uint32_t i = 0; i < count; i += 4, to += 32) {   /* lower half: four normals, upper half: their tangents */
        const __m256 a = two_quads(vertex(nrm, list, i), vertex(tan, list, i));
        const __m256 b = two_quads(vertex(nrm, list, i + 1), vertex(tan, list, i + 1));
        const __m256 c = two_quads(vertex(nrm, list, i + 2), vertex(tan, list, i + 2));
        const __m256 d = two_quads(vertex(nrm, list, i + 3), vertex(tan, list, i + 3));
        const __m256 xy0 = _mm256_unpacklo_ps(a, b), xy1 = _mm256_unpacklo_ps(c, d);
        const __m256 z0 = _mm256_unpackhi_ps(a, b), z1 = _mm256_unpackhi_ps(c, d);
        const __m256i x = unit_fixed(bswap8(_mm256_shuffle_ps(xy0, xy1, 0x44)), UNIT_XY, HALF_XY);
        const __m256i y = unit_fixed(bswap8(_mm256_shuffle_ps(xy0, xy1, 0xEE)), UNIT_XY, HALF_XY);
        const __m256i z = unit_fixed(bswap8(_mm256_shuffle_ps(z0, z1, 0x44)), UNIT_Z, HALF_Z);
        __m256i w = _mm256_or_si256(_mm256_srli_epi32(x, 21), _mm256_and_si256(_mm256_srli_epi32(y, 10), _mm256_set1_epi32(0x3FF800)));
        w = _mm256_or_si256(w, _mm256_and_si256(z, _mm256_set1_epi32((int)0xFFC00000u)));
        w = _mm256_shuffle_epi8(w, _mm256_broadcastsi128_si256(NATIVE_BSWAP));
        const __m128i n = _mm256_castsi256_si128(w), t = _mm256_extracti128_si256(w, 1);
        store_i(to, _mm_unpacklo_epi32(n, t));
        store_i(to + 16, _mm_unpackhi_epi32(n, t));
    }
}
#else
FORCE_INLINE __m128i unit_fixed(__m128 v, const int scale, const int offset)
{
    const __m128d s = _mm_cvtps_pd(_mm_castsi128_ps(_mm_set1_epi32(scale))), o = _mm_cvtps_pd(_mm_castsi128_ps(_mm_set1_epi32(offset)));
    const __m128 r = _mm_movelh_ps(_mm_cvtpd_ps(_mm_add_pd(_mm_mul_pd(_mm_cvtps_pd(v), s), o)),
                                   _mm_cvtpd_ps(_mm_add_pd(_mm_mul_pd(_mm_cvtps_pd(_mm_movehl_ps(v, v)), s), o)));
    return _mm_xor_si128(_mm_cvttps_epi32(r), _mm_cmpgt_epi32(_mm_castps_si128(r), _mm_set1_epi32(0x4EFFFFFF)));
}
/* four vectors, as big-endian words */
FORCE_INLINE __m128i unit_words(const uint8_t* array, const uint8_t* list, uint32_t i)
{
    const __m128 a = _mm_castsi128_ps(load_i(vertex(array, list, i))), b = _mm_castsi128_ps(load_i(vertex(array, list, i + 1)));
    const __m128 c = _mm_castsi128_ps(load_i(vertex(array, list, i + 2))), d = _mm_castsi128_ps(load_i(vertex(array, list, i + 3)));
    const __m128 xy0 = _mm_unpacklo_ps(a, b), xy1 = _mm_unpacklo_ps(c, d), z0 = _mm_unpackhi_ps(a, b), z1 = _mm_unpackhi_ps(c, d);
    const __m128i x = unit_fixed(bswap_ps(_mm_shuffle_ps(xy0, xy1, 0x44)), UNIT_XY, HALF_XY);
    const __m128i y = unit_fixed(bswap_ps(_mm_shuffle_ps(xy0, xy1, 0xEE)), UNIT_XY, HALF_XY);
    const __m128i z = unit_fixed(bswap_ps(_mm_shuffle_ps(z0, z1, 0x44)), UNIT_Z, HALF_Z);
    const __m128i w = _mm_or_si128(_mm_srli_epi32(x, 21), _mm_and_si128(_mm_srli_epi32(y, 10), _mm_set1_epi32(0x3FF800)));
    return _mm_shuffle_epi8(_mm_or_si128(w, _mm_and_si128(z, _mm_set1_epi32((int)0xFFC00000u))), NATIVE_BSWAP);
}
FORCE_INLINE void write_packed2(const uint8_t* nrm, const uint8_t* tan, const uint8_t* list, uint8_t* to, uint32_t count)
{
    for (uint32_t i = 0; i < count; i += 4, to += 32) {
        const __m128i n = unit_words(nrm, list, i), t = unit_words(tan, list, i);
        store_i(to, _mm_unpacklo_epi32(n, t));
        store_i(to + 16, _mm_unpackhi_epi32(n, t));
    }
}
#endif
#undef H
#undef H_
#undef H_AND
#undef H_ANDNOT
#undef H_OR

FORCE_INLINE void write_stream(out_form form, const uint8_t* a, const uint8_t* b, const uint8_t* list, uint8_t* to, uint32_t count)
{
    if (form == OUT_FLOAT3) write_float3(a, list, to, count);
    else if (form == OUT_HALF7) write_half7(a, b, list, to, count);
    else write_packed2(a, b, list, to, count);
}
static __attribute__((noinline)) void write_all(out_form form, const uint8_t* a, const uint8_t* b, uint8_t* to, uint32_t count)
{
    write_stream(form, a, b, NULL, to, count);
}
static __attribute__((noinline)) void write_listed(out_form form, const uint8_t* a, const uint8_t* b, const uint8_t* list, uint8_t* to, uint32_t count)
{
    write_stream(form, a, b, list, to, count);
}

/* Where the attribute with this meaning was unpacked to; 0 = the vertices have none. */
static uint32_t find_attribute(const spu_context* ctx, uint32_t geo, unsigned meaning)
{
    for (unsigned slot = 0; slot < 16; slot++)
        if (ctx->ls[geo + 0x2A0 + slot] == meaning) return ls_u32(ctx, geo + 0x260 + 4u * slot);
    return 0;
}

/* The list, as far as it is read: 1 = all vertices in order, 2 = others, 0 = not understood. The SPU adds an entry to the
 * array's address together with the entry before it in the upper half, whose two lowest bits would reach the address. */
static int look_at_list(const uint8_t* list, uint32_t count, uint32_t* far)
{
    const __m128i swap = _mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14);
    __m128i want = _mm_setr_epi16(0, 16, 32, 48, 64, 80, 96, 112), odd = _mm_setzero_si128(), bits = odd, top = odd;
    for (uint32_t n = 0; n < count; n += 8, want = _mm_add_epi16(want, _mm_set1_epi16(128))) {
        const __m128i v = _mm_shuffle_epi8(load_i(list + 2u * n), swap);
        bits = _mm_or_si128(bits, v);
        top = _mm_max_epu16(top, v);
        odd = _mm_or_si128(odd, _mm_xor_si128(_mm_and_si128(v, _mm_set1_epi16(-16)), want));
    }
    if (!_mm_testz_si128(bits, _mm_set1_epi16(3))) return 0;
    uint16_t t[8];
    _mm_storeu_si128((__m128i*)t, top);
    *far = 0;
    for (int k = 0; k < 8; k++) if (t[k] > *far) *far = t[k];
    return _mm_testz_si128(odd, odd) ? 1 : 2;
}

/* 0x6628(context, command): stream (first word >> 20) & 7. The output comes from the context's current output buffer (0x4970);
 * when that is full a new one has to be asked for, which stays with the translated code, as do streams with a callback. */
static int pack_vertices(spu_context* ctx)
{
    const uint32_t geo = ctx->gpr[3]._u32[0] & 0x3FFFFu, stream = ctx->gpr[4]._u32[0] >> 20 & 7u;
    const uint32_t tables = ls_u32(ctx, geo + 0x2D0);
    if ((geo & 15u) || (tables & 15u) || !fits(tables, 32)) return 0;
    const uint32_t desc = tables + ls_u16(ctx, tables + 2u * stream + 2u);
    if ((desc & 3u) || !fits(desc, 12)) return 0;
    const uint32_t head = ls_u32(ctx, desc), first = ls_u32(ctx, desc + 4), second = ls_u32(ctx, desc + 8);
    out_form form = OUT_NONE;
    uint32_t a = 0, b = 0;
    if (head == 0x0001000Cu && first == 0x01030000u) {
        form = OUT_FLOAT3;
        a = b = find_attribute(ctx, geo, 1);
    } else if (head == 0x0002000Eu && first == 0x02130000u && second == 0x03140006u) form = OUT_HALF7;
    else if (head == 0x00020008u && first == 0x02430000u && second == 0x03430004u) form = OUT_PACKED2;
    if (form == OUT_HALF7 || form == OUT_PACKED2) {
        a = find_attribute(ctx, geo, 2);
        b = find_attribute(ctx, geo, 3);
    }
    if (form == OUT_NONE || !a || !b || ((a | b) & 15u)) return 0;

    const int fresh = !ls_u32(ctx, geo + 0x340);       /* no list yet: all vertices */
    uint32_t list, count;
    if (fresh) {
        if (!whole_list_fits(ctx, geo)) return 0;
        list = ls_u32(ctx, geo + 0xA0);
        count = ls_u32(ctx, geo + 0x104);
    } else {
        list = ls_u32(ctx, geo + 0x340);
        count = ls_u32(ctx, geo + 0x344);
        if (!count || count > LIST_MAX) return 0;
    }
    count = (count + 3u) & ~3u;
    const uint32_t list_size = (2u * count + 15u) & ~15u;
    if ((list & 15u) || !fits(list, list_size)) return 0;
    uint32_t far = 16u * (count - 1u);
    const int kind = fresh ? 1 : look_at_list(ctx->ls + list, count, &far);
    if (!kind) return 0;
    const uint32_t in_size = (far & ~15u) + 16u;

    const uint32_t region = ls_u32(ctx, geo + 0xC4 + (ls_u32(ctx, geo + 0xC0) & ~3u)) & 0x3FFFFu;
    const uint32_t size = (count * (head & 0xFFFFu) + 15u) & ~15u, to = (ls_u32(ctx, geo + 0xD0) + 15u) & ~15u;
    const uint32_t taken = ls_u32(ctx, geo + 0x430), entry = geo + 0x300 + 4u * stream;
    if (!region || size > region - to + 0x7800u || taken > 15u || ls_u32(ctx, geo + 0x320 + 4u * stream)) return 0;
    if (!fits(to, size + 16u) || !fits(a, in_size) || !fits(b, in_size) || !apart(a, in_size, to, size) || !apart(b, in_size, to, size) ||
        !apart(list, list_size, to, size) || !apart(geo, 0x500, to, size) ||
        (fresh && (!apart(a, in_size, list, list_size + 16u) || !apart(b, in_size, list, list_size + 16u))))
        return 0;

    if (fresh) make_whole_list(ctx, geo);
    ls_put32(ctx, geo + 0xD0, to + size);
    ls_put32(ctx, geo + 0x430, taken + 1u);
    ls_put32(ctx, geo + 0x440 + 4u * taken, entry);
    ls_put32(ctx, entry, to - ls_u32(ctx, geo + 0xE0));
    if (kind == 1) write_all(form, ctx->ls + a, ctx->ls + b, ctx->ls + to, count);
    else write_listed(form, ctx->ls + a, ctx->ls + b, ctx->ls + list, ctx->ls + to, count);
    return 1;
}
