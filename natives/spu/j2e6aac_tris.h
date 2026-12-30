/* The triangle tests of the geometry job (0xF400 and the commands that call it, opcodes 37 and 38). Included by
 * jobmod_2e6aac472eee.c, which has a description at its head; j2e6aac_cull.h has the careful projection. */

#define WILD 0x9BFFFFFFu   /* screen coordinates below 2^29 (as in skin_check): their differences, products and conversions
                              to integers cannot leave the range. From below there is no danger: a coordinate is an exact
                              product minus 1/64, so it is 0 or at least 2^-54 */
enum { IN_FRONT = 1, BEHIND = 2 };                    /* a vertex: in front of the near plane, behind the far plane */
enum { LOOK_CLIPPED = 1, LOOK_WILD = 2 };             /* all vertices: some have one of these marks; some are WILD */
#if defined(__AVX2__) && defined(__FMA__)
#define CULL_GROUP 8u
#else
#define CULL_GROUP 4u
#endif
#define MAX_VERTS 0x1000u
#define MAX_TRIS  0x1000u

typedef uint16_t tri_index[4];

/* ---- vertices to the screen --------------------------------------------------------------------------------------- */
/* xy: 8 bytes a vertex, side: one byte. The vertices that fill up the last group are copies of the last real one (the SPU
 * projects what lies there; no triangle uses it). */
FORCE_INLINE const uint8_t* whole_group(const uint8_t* pos, unsigned i, unsigned count, const unsigned group, uint8_t* room)
{
    if (count - i >= group) return pos + 16u * i;
    for (unsigned n = 0; n < group; n++) memcpy(room + 16u * n, pos + 16u * (i + n < count ? i + n : count - 1u), 16);
    return room;
}

FORCE_INLINE uint32_t largest(__m128i v)
{
    v = _mm_max_epu32(v, _mm_shuffle_epi32(v, 0x4E));
    return (uint32_t)_mm_cvtsi128_si32(_mm_max_epu32(v, _mm_shuffle_epi32(v, 0xB1)));
}
FORCE_INLINE uint32_t smallest(__m128i v)
{
    v = _mm_min_epu32(v, _mm_shuffle_epi32(v, 0x4E));
    return (uint32_t)_mm_cvtsi128_si32(_mm_min_epu32(v, _mm_shuffle_epi32(v, 0xB1)));
}

#define W_SMALLEST 0x43000000u   /* 2^-60, doubled: |w| from here on */

#if defined(__AVX2__) && defined(__FMA__)
FORCE_INLINE __m256i twice8(__m256 v) { const __m256i i = _mm256_castps_si256(v); return _mm256_add_epi32(i, i); }

/* recip_spu for eight numbers in the ordinary range */
FORCE_INLINE __m256 recip8(__m256 x)
{
    const __m256i i = _mm256_castps_si256(x), n = _mm256_srli_epi32(i, 18);
    const __m256i* const lut = (const __m256i*)(const void*)spu_frest_fraction_lut;
    const __m256 bit3 = _mm256_castsi256_ps(_mm256_slli_epi32(i, 10)), bit4 = _mm256_castsi256_ps(_mm256_slli_epi32(i, 9));
    const __m256 t0 = _mm256_castsi256_ps(_mm256_permutevar8x32_epi32(_mm256_loadu_si256(lut), n));
    const __m256 t1 = _mm256_castsi256_ps(_mm256_permutevar8x32_epi32(_mm256_loadu_si256(lut + 1), n));
    const __m256 t2 = _mm256_castsi256_ps(_mm256_permutevar8x32_epi32(_mm256_loadu_si256(lut + 2), n));
    const __m256 t3 = _mm256_castsi256_ps(_mm256_permutevar8x32_epi32(_mm256_loadu_si256(lut + 3), n));
    const __m256i t = _mm256_castps_si256(_mm256_blendv_ps(_mm256_blendv_ps(t0, t1, bit3), _mm256_blendv_ps(t2, t3, bit3), bit4));

    const __m256i base = _mm256_slli_epi32(_mm256_and_si256(t, _mm256_set1_epi32(0x7FFC00)), 9);
    const __m256i drop = _mm256_mullo_epi32(_mm256_and_si256(t, _mm256_set1_epi32(0x3FF)), _mm256_and_si256(i, _mm256_set1_epi32(0x7FFFF)));
    const __m256i d = _mm256_sub_epi32(base, drop);
    const __m256i whole = _mm256_cmpeq_epi32(_mm256_max_epu32(base, drop), base);
    const __m256i frac = _mm256_blendv_epi8(_mm256_sub_epi32(_mm256_srli_epi32(d, 8), _mm256_set1_epi32(0x1000000)),
                                            _mm256_srli_epi32(d, 9), whole);
    const __m256i e = _mm256_sub_epi32(_mm256_set1_epi32(253), _mm256_srli_epi32(_mm256_add_epi32(i, i), 24));
    return _mm256_castsi256_ps(_mm256_add_epi32(_mm256_slli_epi32(e, 23), frac));
}

/* Same formulas as exact_project. With positions and matrix below 2^31 and |w| from 2^-60 on nothing can overflow on the way,
 * and a fused operation of the host turns a result below 2^-126 into 0 as the SPU does. Returns LOOK_*, or -1 if a number is
 * outside: then nothing it wrote counts. */
static __attribute__((noinline)) int project_quick(const uint8_t* pos, uint8_t* xy, uint8_t* side, unsigned count, const __m128 row[4])
{
    __m128i view_big = _mm_setzero_si128();
    __m256 m[4][4];
    for (int r = 0; r < 4; r++) {
        note(&view_big, row[r]);
        const __m256 v = _mm256_insertf128_ps(_mm256_castps128_ps256(row[r]), row[r], 1);
        m[r][0] = _mm256_shuffle_ps(v, v, 0x00); m[r][1] = _mm256_shuffle_ps(v, v, 0x55);
        m[r][2] = _mm256_shuffle_ps(v, v, 0xAA); m[r][3] = _mm256_shuffle_ps(v, v, 0xFF);
    }
    const __m256 sign = _mm256_set1_ps(-0.0f), one = _mm256_set1_ps(1.0f), half = _mm256_set1_ps(1.0f / 64), zero = _mm256_setzero_ps();
    __m256i big = _mm256_setzero_si256(), far_out = big, w_small = _mm256_set1_epi32(-1);
    __m128i marks = _mm_setzero_si128();
    uint8_t room[128];
    for (unsigned i = 0; i < count; i += 8) {
        const uint8_t* const p = whole_group(pos, i, count, 8, room);
        const __m256 a = two_quads(p, p + 64), b = two_quads(p + 16, p + 80), c = two_quads(p + 32, p + 96), d = two_quads(p + 48, p + 112);
        const __m256 xy0 = _mm256_unpacklo_ps(a, b), xy1 = _mm256_unpacklo_ps(c, d);
        const __m256 px = bswap8(_mm256_shuffle_ps(xy0, xy1, 0x44)), py = bswap8(_mm256_shuffle_ps(xy0, xy1, 0xEE));
        const __m256 pz = bswap8(_mm256_shuffle_ps(_mm256_unpackhi_ps(a, b), _mm256_unpackhi_ps(c, d), 0x44));
        big = _mm256_max_epu32(big, _mm256_max_epu32(twice8(px), _mm256_max_epu32(twice8(py), twice8(pz))));

        const __m256 x = _mm256_fmadd_ps(pz, m[0][2], _mm256_fmadd_ps(m[0][1], py, _mm256_fmadd_ps(m[0][0], px, m[0][3])));
        const __m256 y = _mm256_fmadd_ps(pz, m[1][2], _mm256_fmadd_ps(m[1][1], py, _mm256_fmadd_ps(m[1][0], px, m[1][3])));
        const __m256 z = _mm256_fmadd_ps(pz, m[2][2], _mm256_fmadd_ps(m[2][1], py, _mm256_fmadd_ps(m[2][0], px, m[2][3])));
        const __m256 w = _mm256_fmadd_ps(pz, m[3][2], _mm256_fmadd_ps(m[3][1], py, _mm256_fmadd_ps(m[3][0], px, m[3][3])));
        w_small = _mm256_min_epu32(w_small, twice8(w));

        const __m256 est = recip8(w), rw = _mm256_fmadd_ps(est, _mm256_fnmadd_ps(est, w, one), est);
        const __m256 sx = _mm256_add_ps(_mm256_fmsub_ps(rw, x, half), zero), sy = _mm256_add_ps(_mm256_fmsub_ps(y, rw, half), zero);
        far_out = _mm256_max_epu32(far_out, _mm256_max_epu32(twice8(sx), twice8(sy)));
        const __m256 lo = _mm256_unpacklo_ps(sx, sy), hi = _mm256_unpackhi_ps(sx, sy);
        _mm256_storeu_ps((float*)(void*)(xy + 8u * i), _mm256_permute2f128_ps(lo, hi, 0x20));
        _mm256_storeu_ps((float*)(void*)(xy + 8u * i + 32), _mm256_permute2f128_ps(lo, hi, 0x31));

        const __m256i front = _mm256_castps_si256(_mm256_cmp_ps(_mm256_or_ps(w, sign), z, _CMP_GT_OQ));
        const __m256i behind = _mm256_castps_si256(_mm256_cmp_ps(z, _mm256_andnot_ps(sign, w), _CMP_GT_OQ));
        const __m256i mark = _mm256_or_si256(_mm256_and_si256(front, _mm256_set1_epi32(IN_FRONT)), _mm256_and_si256(behind, _mm256_set1_epi32(BEHIND)));
        const __m128i mark8 = _mm_packs_epi32(_mm256_castsi256_si128(mark), _mm256_extracti128_si256(mark, 1));
        marks = _mm_or_si128(marks, mark8);
        _mm_storel_epi64((__m128i*)(void*)(side + i), _mm_packus_epi16(mark8, mark8));
    }
    if (largest(_mm_max_epu32(_mm256_castsi256_si128(big), _mm256_extracti128_si256(big, 1))) > CHECK_INPUT || largest(view_big) > CHECK_INPUT ||
        smallest(_mm_min_epu32(_mm256_castsi256_si128(w_small), _mm256_extracti128_si256(w_small, 1))) < W_SMALLEST)
        return -1;
    const int wild = largest(_mm_max_epu32(_mm256_castsi256_si128(far_out), _mm256_extracti128_si256(far_out, 1))) > WILD;
    return (_mm_testz_si128(marks, marks) ? 0 : LOOK_CLIPPED) | (wild ? LOOK_WILD : 0);
}
#else
#define P_SMALLEST 0x57000000u   /* 2^-40, doubled */

#define P_SPLAT(x, l) d_both(_mm_cvtps_pd(_mm_shuffle_ps((x), (x), (l) * 0x55)))

typedef struct { __m128i big, small; } input_range;   /* small: 0 counts as large */
FORCE_INLINE void look_at(input_range* k, __m128 v)
{
    const __m128i i = _mm_castps_si128(v), two = _mm_add_epi32(i, i);
    k->big = _mm_max_epu32(k->big, two);
    k->small = _mm_min_epu32(k->small, _mm_add_epi32(two, _mm_set1_epi32(-1)));
}
FORCE_INLINE vd p_cut(__m128d lo, __m128d hi) { return (vd){ d_cut(lo), d_cut(hi) }; }
FORCE_INLINE vd p_fma(vd a, vd b, vd c)
{
    return p_cut(_mm_add_pd(_mm_mul_pd(a.lo, b.lo), c.lo), _mm_add_pd(_mm_mul_pd(a.hi, b.hi), c.hi));
}
FORCE_INLINE vd p_row(const vd m[4], vd x, vd y, vd z) { return p_fma(z, m[2], p_fma(m[1], y, p_fma(m[0], x, m[3]))); }
FORCE_INLINE __m128 p_screen(vd rw, vd v, __m128d half)
{
    return _mm_add_ps(d_float(_mm_sub_pd(_mm_mul_pd(rw.lo, v.lo), half), _mm_sub_pd(_mm_mul_pd(rw.hi, v.hi), half)), _mm_setzero_ps());
}
/* recip_spu for four numbers in the ordinary range */
FORCE_INLINE __m128 recip4(__m128 x)
{
    const __m128i i = _mm_castps_si128(x);
    const __m128i t = lookup(spu_frest_fraction_lut, _mm_and_si128(_mm_srli_epi32(i, 18), _mm_set1_epi32(31)));
    return interpolate(t, i, _mm_sub_epi32(_mm_set1_epi32(253), _mm_srli_epi32(_mm_add_epi32(i, i), 24)));
}

/* Same formulas as exact_project, in double, each value cut to a float's 24 bits. Positions and matrix are 0 or from 2^-40 to
 * 2^31: so every term is a multiple of 2^-126, and no sum that is not 0 lies below what the SPU keeps; with |w| from 2^-60 on
 * nothing overflows either. Returns LOOK_*, or -1 if a number is outside: then nothing it wrote counts. */
static __attribute__((noinline)) int project_quick(const uint8_t* pos, uint8_t* xy, uint8_t* side, unsigned count, const __m128 row[4])
{
    input_range in = { _mm_setzero_si128(), _mm_set1_epi32(-1) };
    vd m[4][4];
    for (int r = 0; r < 4; r++) {
        look_at(&in, row[r]);
        m[r][0] = P_SPLAT(row[r], 0); m[r][1] = P_SPLAT(row[r], 1); m[r][2] = P_SPLAT(row[r], 2); m[r][3] = P_SPLAT(row[r], 3);
    }
    const __m128 sign = _mm_set1_ps(-0.0f);
    const __m128d one = _mm_set1_pd(1.0), half = _mm_set1_pd(1.0 / 64);
    __m128i far_out = _mm_setzero_si128(), w_small = _mm_set1_epi32(-1), marks = _mm_setzero_si128();
    uint8_t room[64];
    for (unsigned i = 0; i < count; i += 4) {
        skin_soa p;
        load_group(whole_group(pos, i, count, 4, room), &p);
        for (int k = 0; k < 3; k++) look_at(&in, p.v[k]);
        const vd px = d_ps(p.v[0]), py = d_ps(p.v[1]), pz = d_ps(p.v[2]);
        const vd x = p_row(m[0], px, py, pz), y = p_row(m[1], px, py, pz), w = p_row(m[3], px, py, pz), zd = p_row(m[2], px, py, pz);
        const __m128 z = d_float(zd.lo, zd.hi), wf = d_float(w.lo, w.hi);
        const __m128i w2 = _mm_add_epi32(_mm_castps_si128(wf), _mm_castps_si128(wf));
        w_small = _mm_min_epu32(w_small, w2);

        const vd est = d_ps(recip4(wf));
        const vd rest = p_cut(_mm_sub_pd(one, _mm_mul_pd(est.lo, w.lo)), _mm_sub_pd(one, _mm_mul_pd(est.hi, w.hi)));
        const vd rw = p_fma(est, rest, est);
        const __m128 sx = p_screen(rw, x, half), sy = p_screen(rw, y, half);
        note(&far_out, sx);
        note(&far_out, sy);
        _mm_storeu_ps((float*)(void*)(xy + 8u * i), _mm_unpacklo_ps(sx, sy));
        _mm_storeu_ps((float*)(void*)(xy + 8u * i + 16), _mm_unpackhi_ps(sx, sy));

        const __m128i front = _mm_castps_si128(_mm_cmpgt_ps(_mm_or_ps(wf, sign), z)), behind = _mm_castps_si128(_mm_cmpgt_ps(z, _mm_andnot_ps(sign, wf)));
        __m128i mark = _mm_or_si128(_mm_and_si128(front, _mm_set1_epi32(IN_FRONT)), _mm_and_si128(behind, _mm_set1_epi32(BEHIND)));
        marks = _mm_or_si128(marks, mark);
        mark = _mm_packs_epi32(mark, mark);
        const int32_t mark4 = _mm_cvtsi128_si32(_mm_packus_epi16(mark, mark));
        memcpy(side + i, &mark4, 4);
    }
    if (largest(in.big) > CHECK_INPUT || smallest(in.small) < P_SMALLEST - 1u || smallest(w_small) < W_SMALLEST) return -1;
    return (_mm_testz_si128(marks, marks) ? 0 : LOOK_CLIPPED) | (largest(far_out) > WILD ? LOOK_WILD : 0);
}
#endif

COLD void project_exact(const __m128 row[4], const skin_soa* p, __m128 out[4])
{
    exact_view v;
    int k = 0;
    exact_view_set(&v, row, &k);
    exact_project(&v, p, out, &k);
}

/* The same for any numbers: every group is checked, and computed again with the exact helpers if it has to be. */
COLD int project_careful(const uint8_t* pos, uint8_t* xy, uint8_t* side, unsigned count, const __m128 row[4])
{
    const __m128i z = _mm_setzero_si128();
    skin_check view_check = { z, z, z, z };
    fast_view v;
    fast_view_set(&v, row, &view_check);
    __m128i far_out = z;
    int marks = 0;
    uint8_t room[64];
    for (unsigned i = 0; i < count; i += 4) {
        skin_soa p;
        __m128 out[4];
        load_group(whole_group(pos, i, count, 4, room), &p);
        skin_check k = view_check;
        fast_project(&v, &p, out, &k);
        if (!check_ok(&k)) project_exact(row, &p, out);
        note(&far_out, out[0]);
        note(&far_out, out[1]);
        _mm_storeu_ps((float*)(void*)(xy + 8u * i), _mm_unpacklo_ps(out[0], out[1]));
        _mm_storeu_ps((float*)(void*)(xy + 8u * i + 16), _mm_unpackhi_ps(out[0], out[1]));
        const int front = _mm_movemask_ps(out[2]), behind = _mm_movemask_ps(out[3]);
        for (int n = 0; n < 4; n++) side[i + (unsigned)n] = (uint8_t)((front >> n & 1 ? IN_FRONT : 0) | (behind >> n & 1 ? BEHIND : 0));
        marks |= front | behind;
    }
    return (marks ? LOOK_CLIPPED : 0) | (largest(far_out) > WILD ? LOOK_WILD : 0);
}

/* ---- the tests ---------------------------------------------------------------------------------------------------- */
typedef struct {
    const uint8_t *xy, *side;
    float width, height;
    int whole_pixels;       /* one sample per pixel; otherwise one per half pixel */
    int flip, two_sided;    /* which side is the front; keep both */
} cull_in;

typedef struct { __m128 x, y; } corner;              /* of four triangles */
typedef struct { unsigned gone, back; } verdict;     /* bit n = triangle n: is dropped; is turned away */

FORCE_INLINE __m128 two_points(const uint8_t* xy, unsigned a, unsigned b)
{
    return _mm_loadh_pi(_mm_castsi128_ps(_mm_loadl_epi64((const __m128i*)(const void*)(xy + 8u * a))), (const __m64*)(const void*)(xy + 8u * b));
}
FORCE_INLINE corner load_corner(const cull_in* in, const tri_index* i, const int c)
{
    const __m128 a = two_points(in->xy, i[0][c], i[1][c]), b = two_points(in->xy, i[2][c], i[3][c]);
    return (corner){ _mm_shuffle_ps(a, b, 0x88), _mm_shuffle_ps(a, b, 0xDD) };
}

/* Off the screen on one side; between the sample points; without area. The area gets a small bias (the sum of the edges'
 * sizes * 2^-23 + 2^-46) before its sign counts; a triangle whose area vanishes beside the bias is flat. */
FORCE_INLINE verdict test4(const cull_in* in, const corner c[3], int* ok)
{
    const __m128 ax = c[0].x, ay = c[0].y, bx = c[1].x, by = c[1].y, cx = c[2].x, cy = c[2].y;
    const __m128 grow = _mm_set1_ps(1.0f / 32), two = _mm_set1_ps(2.0f), abs = _mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF));
    const __m128 x0 = _mm_min_ps(cx, _mm_min_ps(ax, bx)), x1 = _mm_add_ps(_mm_max_ps(cx, _mm_max_ps(ax, bx)), grow);
    const __m128 y0 = _mm_min_ps(cy, _mm_min_ps(ay, by)), y1 = _mm_add_ps(_mm_max_ps(cy, _mm_max_ps(ay, by)), grow);
    const unsigned off = (unsigned)_mm_movemask_ps(_mm_or_ps(_mm_or_ps(x1, y1),
        _mm_or_ps(_mm_cmpgt_ps(x0, _mm_set1_ps(in->width)), _mm_cmpgt_ps(y0, _mm_set1_ps(in->height)))));

    const __m128i grid = _mm_set1_epi32(in->whole_pixels ? -2 : -1);
    const __m128i ix1 = _mm_and_si128(_mm_cvttps_epi32(_mm_mul_ps(x1, two)), grid);
    const __m128i iy1 = _mm_and_si128(_mm_cvttps_epi32(_mm_mul_ps(y1, two)), grid);
    const unsigned hit = (unsigned)_mm_movemask_ps(_mm_castsi128_ps(_mm_and_si128(
        _mm_cmpgt_epi32(ix1, _mm_cvttps_epi32(_mm_mul_ps(x0, two))), _mm_cmpgt_epi32(iy1, _mm_cvttps_epi32(_mm_mul_ps(y0, two))))));

    const __m128 bax = _mm_sub_ps(bx, ax), bay = _mm_sub_ps(by, ay), cax = _mm_sub_ps(cx, ax), cay = _mm_sub_ps(cy, ay);
    const __m128 size = _mm_add_ps(_mm_add_ps(_mm_and_ps(cay, abs), _mm_and_ps(bay, abs)),
                                   _mm_add_ps(_mm_and_ps(cax, abs), _mm_and_ps(bax, abs)));
    /* the product is exact: a multiply and an add round like the SPU's one */
    const __m128 eps = _mm_add_ps(_mm_mul_ps(size, _mm_set1_ps(0x1p-23f)), _mm_set1_ps(0x1p-46f));
    unsigned flat, negative;
#if defined(__FMA__)
    const __m128 area = _mm_add_ps(_mm_fmadd_ps(cax, bay, _mm_fnmadd_ps(bax, cay, eps)), _mm_setzero_ps());
    flat = (unsigned)_mm_movemask_ps(_mm_castsi128_ps(_mm_cmpeq_epi32(_mm_castps_si128(area), _mm_castps_si128(eps))));
    negative = (unsigned)_mm_movemask_ps(area);
    *ok = 1;
#else
    const __m128i z = _mm_setzero_si128();
    skin_check k = { z, z, z, z };
    const vd e = d_ps(eps);
    const vd area = d_fma(d_ps(cax), d_ps(bay), d_fnms(d_ps(bax), d_ps(cay), e, &k), 0, &k);
    flat = (unsigned)(_mm_movemask_pd(_mm_cmpeq_pd(area.lo, e.lo)) | _mm_movemask_pd(_mm_cmpeq_pd(area.hi, e.hi)) << 2);
    negative = (unsigned)(_mm_movemask_pd(area.lo) | _mm_movemask_pd(area.hi) << 2);
    *ok = _mm_movemask_epi8(below(k.tiny, CHECK_TINY)) == 0xFFFF;
#endif
    return (verdict){ off | (~hit & 15u) | flat, in->two_sided ? 0 : negative ^ (in->flip ? 15u : 0u) };
}

FORCE_INLINE u128 x_pick(u128 a, u128 b, u128 m)   /* m ? b : a */
{
    return x_ps(_mm_blendv_ps(x_out(a), x_out(b), x_out(m)));
}
FORCE_INLINE unsigned x_signs(u128 v) { return (unsigned)_mm_movemask_ps(x_out(v)); }

COLD verdict test4_exact(const cull_in* in, const corner c[3])
{
    const u128 grow = x_ps(_mm_set1_ps(1.0f / 32)), abs = x_ps(_mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF)));
    const u128 limit[2] = { x_ps(_mm_set1_ps(in->width)), x_ps(_mm_set1_ps(in->height)) };
    const uint32_t grid = in->whole_pixels ? ~1u : ~0u;
    u128 ba[2], ca[2], size[2];
    unsigned off = 0, hit = 15;
    for (int i = 0; i < 2; i++) {
        const u128 a = x_ps(i ? c[0].y : c[0].x), b = x_ps(i ? c[1].y : c[1].x), d = x_ps(i ? c[2].y : c[2].x);
        const u128 ab = spu_fcgt_lean(a, b);
        u128 lo = x_pick(a, b, ab), hi = x_pick(b, a, ab);
        lo = x_pick(d, lo, spu_fcgt_lean(d, lo));
        hi = spu_fa_lean(x_pick(hi, d, spu_fcgt_lean(d, hi)), grow);
        off |= x_signs(hi) | x_signs(spu_fcgt_lean(lo, limit[i]));
        const u128 first = spu_cflts(lo, 172), last = spu_cflts(hi, 172);
        u128 span;
        for (int n = 0; n < 4; n++) span._u32[n] = first._u32[n] - (last._u32[n] & grid);
        hit &= x_signs(span);
        ba[i] = spu_fs_lean(b, a);
        ca[i] = spu_fs_lean(d, a);
        size[i] = spu_fa_lean(x_ps(_mm_and_ps(x_out(ca[i]), x_out(abs))), x_ps(_mm_and_ps(x_out(ba[i]), x_out(abs))));
    }
    const u128 eps = spu_fma_lean(spu_fa_lean(size[1], size[0]), x_ps(_mm_set1_ps(0x1p-23f)), x_ps(_mm_set1_ps(0x1p-46f)));
    const u128 area = spu_fma_lean(ca[0], ba[1], spu_fnms_lean(ba[0], ca[1], eps));
    unsigned flat = 0;
    for (int n = 0; n < 4; n++) flat |= (unsigned)(area._u32[n] == eps._u32[n]) << n;
    return (verdict){ off | (~hit & 15u) | flat, in->two_sided ? 0 : x_signs(area) ^ (in->flip ? 15u : 0u) };
}

FORCE_INLINE int is_wild(const corner c[3])
{
    __m128i m = _mm_setzero_si128();
    for (int i = 0; i < 3; i++) { note(&m, c[i].x); note(&m, c[i].y); }
    return _mm_movemask_epi8(below(m, WILD)) != 0xFFFF;
}

#if defined(__AVX2__) && defined(__FMA__)
FORCE_INLINE void load_corner8(const cull_in* in, const tri_index* i, const int c, __m256* x, __m256* y)
{
    const __m256 a = _mm256_insertf128_ps(_mm256_castps128_ps256(two_points(in->xy, i[0][c], i[1][c])), two_points(in->xy, i[4][c], i[5][c]), 1);
    const __m256 b = _mm256_insertf128_ps(_mm256_castps128_ps256(two_points(in->xy, i[2][c], i[3][c])), two_points(in->xy, i[6][c], i[7][c]), 1);
    *x = _mm256_shuffle_ps(a, b, 0x88);
    *y = _mm256_shuffle_ps(a, b, 0xDD);
}

/* test4 for eight triangles, none of them WILD */
FORCE_INLINE verdict test8(const cull_in* in, const tri_index* i)
{
    __m256 ax, ay, bx, by, cx, cy;
    load_corner8(in, i, 0, &ax, &ay);
    load_corner8(in, i, 1, &bx, &by);
    load_corner8(in, i, 2, &cx, &cy);
    const __m256 grow = _mm256_set1_ps(1.0f / 32), two = _mm256_set1_ps(2.0f), abs = _mm256_castsi256_ps(_mm256_set1_epi32(0x7FFFFFFF));
    const __m256 x0 = _mm256_min_ps(cx, _mm256_min_ps(ax, bx)), x1 = _mm256_add_ps(_mm256_max_ps(cx, _mm256_max_ps(ax, bx)), grow);
    const __m256 y0 = _mm256_min_ps(cy, _mm256_min_ps(ay, by)), y1 = _mm256_add_ps(_mm256_max_ps(cy, _mm256_max_ps(ay, by)), grow);
    const __m256 off = _mm256_or_ps(_mm256_or_ps(x1, y1), _mm256_or_ps(_mm256_cmp_ps(x0, _mm256_set1_ps(in->width), _CMP_GT_OQ),
                                                                       _mm256_cmp_ps(y0, _mm256_set1_ps(in->height), _CMP_GT_OQ)));

    const __m256i grid = _mm256_set1_epi32(in->whole_pixels ? -2 : -1);
    const __m256i ix1 = _mm256_and_si256(_mm256_cvttps_epi32(_mm256_mul_ps(x1, two)), grid);
    const __m256i iy1 = _mm256_and_si256(_mm256_cvttps_epi32(_mm256_mul_ps(y1, two)), grid);
    const __m256i hit = _mm256_and_si256(_mm256_cmpgt_epi32(ix1, _mm256_cvttps_epi32(_mm256_mul_ps(x0, two))),
                                         _mm256_cmpgt_epi32(iy1, _mm256_cvttps_epi32(_mm256_mul_ps(y0, two))));

    const __m256 bax = _mm256_sub_ps(bx, ax), bay = _mm256_sub_ps(by, ay), cax = _mm256_sub_ps(cx, ax), cay = _mm256_sub_ps(cy, ay);
    const __m256 size = _mm256_add_ps(_mm256_add_ps(_mm256_and_ps(cay, abs), _mm256_and_ps(bay, abs)),
                                      _mm256_add_ps(_mm256_and_ps(cax, abs), _mm256_and_ps(bax, abs)));
    const __m256 eps = _mm256_add_ps(_mm256_mul_ps(size, _mm256_set1_ps(0x1p-23f)), _mm256_set1_ps(0x1p-46f));
    const __m256 area = _mm256_add_ps(_mm256_fmadd_ps(cax, bay, _mm256_fnmadd_ps(bax, cay, eps)), _mm256_setzero_ps());
    const __m256 flat = _mm256_castsi256_ps(_mm256_cmpeq_epi32(_mm256_castps_si256(area), _mm256_castps_si256(eps)));
    const unsigned missed = ~(unsigned)_mm256_movemask_ps(_mm256_castsi256_ps(hit)) & 255u;
    return (verdict){ (unsigned)_mm256_movemask_ps(_mm256_or_ps(off, flat)) | missed,
                      in->two_sided ? 0 : (unsigned)_mm256_movemask_ps(area) ^ (in->flip ? 255u : 0u) };
}
#endif

/* Which of CULL_GROUP triangles go? With clipped: also those with all corners in front of the near plane or all behind the
 * far plane; and one that the near plane cuts is not dropped for being turned away. */
FORCE_INLINE unsigned test_group(const cull_in* in, const tri_index* i, const int clipped, const int wild)
{
    verdict v = { 0, 0 };
#if defined(__AVX2__) && defined(__FMA__)
    if (!wild) v = test8(in, i);
    else
#endif
    for (unsigned g = 0; g < CULL_GROUP; g += 4) {
        const corner c[3] = { load_corner(in, i + g, 0), load_corner(in, i + g, 1), load_corner(in, i + g, 2) };
        int ok = 0;
        verdict q = { 0, 0 };
        if (!wild || !is_wild(c)) q = test4(in, c, &ok);
        if (UNLIKELY(!ok)) q = test4_exact(in, c);
        v.gone |= q.gone << g;
        v.back |= q.back << g;
    }
    if (clipped)
        for (unsigned n = 0; n < CULL_GROUP; n++) {
            const unsigned a = in->side[i[n][0]], b = in->side[i[n][1]], c = in->side[i[n][2]];
            v.gone |= (unsigned)((a & b & c) != 0) << n;
            v.back &= ~(((a | b | c) & IN_FRONT) << n);
        }
    return v.gone | v.back;
}

/* Tests all triangles and moves the kept ones up; returns how many. idx: the triangles before that, in host order, up to a
 * multiple of four. The SPU writes every triangle where the next kept one goes, 16 bytes at a time, with the first half of
 * the write before it as the other half; the two places behind the last kept triangle get what that leaves there. */
FORCE_INLINE unsigned cull_all(const cull_in* in, const tri_index* idx, uint8_t* tris, const unsigned count, const int clipped, const int wild)
{
    const __m128i order[2] = { _mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14),
                               _mm_setr_epi8(9, 8, 11, 10, 13, 12, 15, 14, 1, 0, 3, 2, 5, 4, 7, 6) };
    unsigned to = 0, keep = 0, t = 0;
    for (; t < count; t += CULL_GROUP) {
        const tri_index* i = idx + t;
        tri_index part[CULL_GROUP];
        unsigned real = CULL_GROUP;
        if (UNLIKELY(count - t < CULL_GROUP)) {
            real = count - t;
            memset(part, 0, sizeof part);
            memcpy(part, i, 8u * real);
            i = part;
        }
        keep = ~test_group(in, i, clipped, wild) & ((1u << real) - 1u);
        for (unsigned n = 0; n < real; n += 2) {
            const unsigned two = keep >> n & 3u;
            store_i(tris + 8u * to, _mm_shuffle_epi8(load_i((const uint8_t*)idx[t + n]), order[two == 2]));
            to += (two & 1u) + (two >> 1);
        }
    }

    const unsigned whole = (count + 3u) & ~3u, last = whole - 1u, start = t - CULL_GROUP;
    const unsigned at = to - (keep >> (last - start) & 1u);           /* where the last write went */
    for (unsigned p = to; p < to + 2u && p < whole; p++) {
        const uint8_t* from = (const uint8_t*)idx[p];                 /* not written to at all */
        if (p == at) from = (const uint8_t*)idx[last];
        else if (p == at + 1u && !(at & 1u)) {
            if (keep >> (last - 1u - start) & 1u) { memcpy(tris + 8u * p, tris + 8u * (at - 2u), 8); continue; }
            from = (const uint8_t*)idx[last - 1u];
        }
        const __m128i v = _mm_loadl_epi64((const __m128i*)(const void*)from);
        _mm_storel_epi64((__m128i*)(void*)(tris + 8u * p), _mm_shuffle_epi8(v, order[0]));
    }
    return to;
}
static __attribute__((noinline)) unsigned cull_plain(const cull_in* in, const tri_index* idx, uint8_t* tris, unsigned count)
{
    return cull_all(in, idx, tris, count, 0, 0);
}
static __attribute__((noinline)) unsigned cull_clipped(const cull_in* in, const tri_index* idx, uint8_t* tris, unsigned count)
{
    return cull_all(in, idx, tris, count, 1, 0);
}
COLD unsigned cull_wild(const cull_in* in, const tri_index* idx, uint8_t* tris, unsigned count)
{
    return cull_all(in, idx, tris, count, 1, 1);
}

/* ---- the vertices still in use (0xFED8) --------------------------------------------------------------------------- */
/* Lists the vertices of the kept triangles and numbers the triangles' corners by their places in the list. The SPU goes
 * through the vertices in groups of four, from the last group to the first. The triangles come in fours too: those behind
 * the last kept one are renumbered as well (a vertex that is not in the list gets the number of the ones before it), and
 * the first of them counts as used if it is the second of its four. */
#define NUMBERS(m) (((m) & 1) * 0x0001000100010000ull + ((m) >> 1 & 1) * 0x0001000100000000ull + ((m) >> 2 & 1) * 0x0001000000000000ull)

static __attribute__((noinline)) unsigned list_used(uint8_t* tris, unsigned kept, uint8_t* list, unsigned verts4)
{
    static const uint64_t numbers[16] = {
        NUMBERS(0), NUMBERS(1), NUMBERS(2), NUMBERS(3), NUMBERS(4), NUMBERS(5), NUMBERS(6), NUMBERS(7),
        NUMBERS(8), NUMBERS(9), NUMBERS(10), NUMBERS(11), NUMBERS(12), NUMBERS(13), NUMBERS(14), NUMBERS(15) };
    uint64_t used[MAX_VERTS / 64];
    uint16_t place[MAX_VERTS];
    memset(used, 0, (verts4 + 63u) / 64u * 8u);
    const unsigned marked = kept + ((kept & 3u) == 1u);
    for (unsigned t = 0; t < marked; t++)
        for (unsigned c = 0; c < 3; c++) {
            const uint32_t v = be16(tris + 8u * t + 2u * c);
            used[v >> 6] |= 1ull << (v & 63u);
        }

    unsigned n = 0;
    for (unsigned g = verts4 / 4u; g-- > 0;) {
        unsigned m = (unsigned)(used[g >> 4] >> (4u * (g & 15u))) & 15u;
        const uint64_t four = n * 0x0001000100010001ull + numbers[m];
        memcpy(place + 4u * g, &four, 8);
        for (; m; m &= m - 1u, n++) {
            const uint32_t offset = 16u * (4u * g + (unsigned)__builtin_ctz(m));
            list[2u * n] = (uint8_t)(offset >> 8);
            list[2u * n + 1u] = (uint8_t)offset;
        }
    }
    /* what the SPU leaves in the rest of the last 16 bytes: the entries of the 16 bytes before */
    if ((n & 7u) || !(used[0] >> 3 & 1u)) {
        const uint32_t end = (16u * verts4 - 16u) & 0xFFFFu;
        uint8_t* const quad = list + 2u * (n & ~7u);
        for (unsigned k = n & 7u; k < 8; k++) {
            const uint32_t v = n >= 8 ? be16(quad - 16 + 2u * k) : k & 1u ? end >> 8 : end;
            quad[2u * k] = (uint8_t)(v >> 8);
            quad[2u * k + 1u] = (uint8_t)v;
        }
    }

    for (unsigned t = 0; t < ((kept + 3u) & ~3u); t++) {
        uint8_t* const p = tris + 8u * t;
        const uint64_t v = (uint64_t)place[be16(p)] << 48 | (uint64_t)place[be16(p + 2)] << 32 | (uint64_t)place[be16(p + 4)] << 16;
        const uint64_t big = __builtin_bswap64(v);
        memcpy(p, &big, 8);
    }
    return n;
}

/* ---- the function ------------------------------------------------------------------------------------------------- */
FORCE_INLINE u128 ls_x(const spu_context* ctx, uint32_t a) { return x_ps(_mm_castsi128_ps(ls_quad(ctx, a))); }

/* row * (the four rows of m) */
static u128 row_times(u128 row, const u128 m[4])
{
    u128 r = spu_fm_lean(m[0], x_shuf(row, 0, 0, 0, 0));
    r = spu_fma_lean(x_shuf(row, 1, 1, 1, 1), m[1], r);
    r = spu_fma_lean(x_shuf(row, 2, 2, 2, 2), m[2], r);
    return spu_fma_lean(x_shuf(row, 3, 3, 3, 3), m[3], r);
}

/* Local-store addresses, and the counts. View: +0 sample mode, winding; +8 left, right, top, bottom (16 bits each); +0x10
 * projection, 4 rows; +0x50 screen scale and offset of x, of y. */
typedef struct {
    uint32_t tris, count, pos, verts;
    uint32_t view;
    int32_t  model, sides;   /* > 0: a matrix before the view's; a byte that says "keep both sides" */
    uint32_t work;           /* the SPU's buffer for the projected vertices; dead afterwards */
    int32_t  list;           /* > 0: where the list of the vertices still in use goes */
    uint32_t whole_list_for; /* a context whose list of all vertices has to be made first; 0 = none */
} cull_call;

int spu_edge_vp_scales(uint32_t w, uint32_t h, float k[2]);

/* The rows that take a position to screen x * w, screen y * w, z, w. larger: how much larger the picture is drawn than the
 * viewport says (PS3RECOMP_RENDER_SCALE, PS3RECOMP_SHADOW_RES), or NULL: a triangle between the pixel centres of 1280x720
 * may well cover some of 1920x1080. */
static void view_rows(const spu_context* ctx, const cull_call* a, uint8_t mode, const float* larger, __m128 row[4])
{
    u128 m[4], full[4], centre;
    for (unsigned r = 0; r < 4; r++) {
        if (a->model > 0) m[r] = ls_x(ctx, ((uint32_t)a->model & 0x3FFF0u) + 16u * r);
        else for (unsigned e = 0; e < 4; e++) m[r]._u32[e] = e == r ? 0x3F800000u : 0;
    }
    for (unsigned r = 0; r < 4; r++) full[r] = row_times(ls_x(ctx, a->view + 0x10u + 16u * r), m);
    /* where the sample lies in the pixel */
    const u128 at = spu_fa_lean(x_ps(_mm_set1_ps(0.5f)), x_ps(_mm_castsi128_ps(_mm_set1_epi32(mode ? (int)0xBE80BE80u : 0))));
    centre._u32[0] = centre._u32[2] = 0;
    centre._u32[1] = centre._u32[3] = at._u32[0];
    u128 place = ls_x(ctx, a->view + 0x50);                       /* scale x, offset x, scale y, offset y */
    if (UNLIKELY(larger != NULL)) place = x_ps(_mm_mul_ps(x_out(place), _mm_setr_ps(larger[0], larger[0], larger[1], larger[1])));
    const u128 s = spu_fa_lean(centre, place);
    row[0] = x_out(spu_fma_lean(x_shuf(s, 1, 1, 1, 1), full[3], spu_fm_lean(full[0], x_shuf(s, 0, 0, 0, 0))));
    row[1] = x_out(spu_fma_lean(x_shuf(s, 3, 3, 3, 3), full[3], spu_fm_lean(x_shuf(s, 2, 2, 2, 2), full[1])));
    row[2] = x_out(full[2]);
    row[3] = x_out(full[3]);
}

/* Returns how many triangles are left and how many vertices the list has (*used is left alone without a list, or without a
 * triangle); -1 = not done, nothing changed. */
static __attribute__((noinline)) int cull_run(spu_context* ctx, const cull_call* a, uint32_t* used)
{
    uint8_t* const ls = ctx->ls;
    const uint32_t count = a->count, verts = a->verts;
    if (((a->tris | a->view | a->work | a->pos) & 15u) || !SPU__RZ_ON) return -1;
    if (!count || count > MAX_TRIS || !verts || verts > MAX_VERTS) return -1;
    const uint32_t whole = (count + 3u) & ~3u, verts4 = (verts + 3u) & ~3u, tri_size = (count * 8u + 31u) & ~31u, vert_size = verts4 * 16u;
    if (!fits(a->tris, tri_size) || !fits(a->work, vert_size) || !fits(a->pos, vert_size) || !fits(a->view, 0x60)) return -1;
    if (!apart(a->tris, tri_size, a->work, vert_size) || !apart(a->pos, vert_size, a->work, vert_size) ||
        !apart(a->view, 0x60, a->work, vert_size) || !apart(a->tris, tri_size, a->pos, vert_size) || !apart(a->view, 0x60, a->tris, tri_size))
        return -1;
    const uint8_t mode = ls[a->view];
    if ((mode | 4) == 5) return -1;                               /* the 8x8 sample table */
    const uint32_t list = (uint32_t)a->list, list_size = 2u * verts4 + 16u;
    if (a->list > 0 && ((list & 15u) || !fits(list, list_size) || !apart(list, list_size, a->tris, tri_size) ||
                        !apart(list, list_size, a->work, vert_size) || !apart(list, list_size, a->pos, vert_size) ||
                        !apart(list, list_size, a->view, 0x60)))
        return -1;

    const uint32_t groups8 = (verts + 7u) & ~7u;
    uint8_t* const room = (uint8_t*)__builtin_alloca_with_align(8u * whole + 9u * groups8, 256);
    tri_index* const idx = (tri_index*)(void*)room;
    uint8_t* const xy = room + 8u * whole;
    uint8_t* const side = xy + 8u * groups8;

    const __m128i swap = _mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14);
    __m128i top = _mm_setzero_si128();
    uint32_t t = 0;
#if defined(__AVX2__)
    __m256i top2 = _mm256_setzero_si256();
    for (; t + 4u <= count; t += 4) {
        const __m256i v = _mm256_shuffle_epi8(_mm256_loadu_si256((const __m256i*)(const void*)(ls + a->tris + 8u * t)), _mm256_broadcastsi128_si256(swap));
        top2 = _mm256_max_epu16(top2, v);
        _mm256_storeu_si256((__m256i*)(void*)idx[t], v);
    }
    top = _mm_max_epu16(_mm256_castsi256_si128(top2), _mm256_extracti128_si256(top2, 1));
#else
    for (; t + 2u <= count; t += 2) {
        const __m128i v = _mm_shuffle_epi8(load_i(ls + a->tris + 8u * t), swap);
        top = _mm_max_epu16(top, v);
        store_i((uint8_t*)idx[t], v);
    }
#endif
    tri_index far[2];
    store_i((uint8_t*)far, top);
    for (int c = 0; c < 3; c++) if (far[0][c] >= verts || far[1][c] >= verts) return -1;
    for (; t < whole; t++)
        for (unsigned c = 0; c < 4; c++) {
            idx[t][c] = (uint16_t)be16(ls + a->tris + 8u * t + 2u * c);
            /* what lies behind the last triangle is looked at only for the list */
            if (c < 3 && (t < count ? idx[t][c] >= verts : a->list > 0 && idx[t][c] >= verts4)) return -1;
        }

    if (a->whole_list_for) make_whole_list(ctx, a->whole_list_for);
    cull_in in;
    in.xy = xy;
    in.side = side;
    in.width = (float)((int)ls_u16(ctx, a->view + 10) - (int)ls_u16(ctx, a->view + 8));
    in.height = (float)((int)ls_u16(ctx, a->view + 14) - (int)ls_u16(ctx, a->view + 12));
    float larger[2];
    const int scaled = in.width > 0.0f && in.height > 0.0f && spu_edge_vp_scales((uint32_t)in.width, (uint32_t)in.height, larger);
    if (UNLIKELY(scaled)) { in.width *= larger[0]; in.height *= larger[1]; }
    __m128 row[4];
    view_rows(ctx, a, mode, scaled ? larger : NULL, row);
    in.whole_pixels = !mode;
    in.flip = (int8_t)ls[a->view + 1] > 0;
    in.two_sided = a->sides > 0 && (int8_t)ls[(uint32_t)a->sides & 0x3FFF0u] > 0;

    int look = project_quick(ls + a->pos, xy, side, verts, row);
    if (UNLIKELY(look < 0)) look = project_careful(ls + a->pos, xy, side, verts, row);
    const unsigned left = look & LOOK_WILD ? cull_wild(&in, idx, ls + a->tris, count)
                        : look & LOOK_CLIPPED ? cull_clipped(&in, idx, ls + a->tris, count) : cull_plain(&in, idx, ls + a->tris, count);
    if (a->list > 0 && left) *used = list_used(ls + a->tris, left, ls + list, verts4);
    return (int)left;
}

/* 0xF400(triangles, {triangles, vertices, out: triangles left, vertices left}, view, matrix or 0, sides or 0, work buffer,
 *        vertex list or 0, positions) */
static int cull_triangles(spu_context* ctx)
{
    const uint32_t args = ctx->gpr[4]._u32[0] & 0x3FFFFu, sp = ctx->gpr[1]._u32[0] & 0x3FFF0u;
    if ((args & 15u) || sp < 0x1000u || !fits(args, 16)) return 0;
    cull_call a;
    a.tris = ctx->gpr[3]._u32[0] & 0x3FFFFu;
    a.count = ls_u32(ctx, args);
    a.pos = ctx->gpr[10]._u32[0] & 0x3FFFFu;
    a.verts = ls_u32(ctx, args + 4);
    a.view = ctx->gpr[5]._u32[0] & 0x3FFFFu;
    a.model = (int32_t)ctx->gpr[6]._u32[0];
    a.sides = (int32_t)ctx->gpr[7]._u32[0];
    a.work = ctx->gpr[8]._u32[0] & 0x3FFFFu;
    a.list = (int32_t)ctx->gpr[9]._u32[0];
    a.whole_list_for = 0;
    if (a.count > MAX_TRIS || a.verts > MAX_VERTS || !apart(args, 16, a.tris, a.count * 8u + 32u) ||
        !apart(args, 16, a.work, a.verts * 16u + 64u) || (a.list > 0 && !apart(args, 16, (uint32_t)a.list, a.verts * 2u + 32u)))
        return 0;
    uint32_t used = ls_u32(ctx, args + 12);
    const int left = cull_run(ctx, &a, &used);
    if (left < 0) return 0;
    ls_put32(ctx, args + 8, (uint32_t)left);
    ls_put32(ctx, args + 12, used);
    ls_put_quad(ctx, sp + 0x10u, _mm_loadu_si128((const __m128i*)ctx->gpr[0]._u8));
    spu_native_dead_ls(sp - 320u, sp);                                       /* the frame */
    spu_native_dead_ls(a.work, a.work + ((a.verts + 3u) & ~3u) * 16u);       /* the projected vertices: the caller gives the buffer back */
    return 1;
}

/* 0x8788 / 0x8780(context): opcodes 37 and 38, the tests for the context's triangles, without and with the list of the
 * vertices still in use. Context: +0x110 triangles, +0x114 indices, +0x118 the first of them; +0x1E0 view, +0x1F0 matrix,
 * +0x240 sides, +0x2B0 positions, +0x340 list, vertices in it, -1 (all of them) or 0. */
FORCE_INLINE int cull_command(spu_context* ctx, const int with_list)
{
    const uint32_t geo = ctx->gpr[3]._u32[0] & 0x3FFFFu;
    if (geo & 15u) return 0;
    const uint32_t indices = (ls_u32(ctx, geo + 0x114) - ls_u32(ctx, geo + 0x118)) & 0xFFFFu;
    if (indices >= 0xC000u) return 0;              /* the SPU's way of dividing by 3 goes wrong from there on */
    cull_call a;
    a.tris = ls_u32(ctx, geo + 0x110);
    a.count = indices / 3u;
    a.pos = ls_u32(ctx, geo + 0x2B0);
    a.verts = ls_u32(ctx, geo + 0x104);
    a.view = ls_u32(ctx, geo + 0x1E0);
    a.model = (int32_t)ls_u32(ctx, geo + 0x1F0);
    a.sides = (int32_t)ls_u32(ctx, geo + 0x240);
    a.work = ls_u32(ctx, geo + 0xA0);
    a.list = 0;
    a.whole_list_for = 0;
    if (with_list) {
        a.list = (int32_t)ls_u32(ctx, geo + 0x340);
        if (!a.list) {
            if (!whole_list_fits(ctx, geo)) return 0;
            a.list = (int32_t)ls_u32(ctx, geo + 0xA0);
            a.work = ls_u32(ctx, geo + 0xA0) + whole_list_size(ls_u32(ctx, geo + 0x100));
            a.whole_list_for = geo;
        }
        if (a.list <= 0) return 0;
    }
    if (a.verts > MAX_VERTS || !apart(geo, 0x500, a.tris, a.count * 8u + 32u) || !apart(geo, 0x500, a.work, a.verts * 16u + 64u) ||
        !apart(geo, 0x500, a.pos, a.verts * 16u + 64u) || (with_list && !apart(geo, 0x500, (uint32_t)a.list, a.verts * 2u + 32u)))
        return 0;
    uint32_t used = 0;
    const int left = cull_run(ctx, &a, &used);
    if (left < 0) return 0;
    ls_put32(ctx, geo + 0x114, 3u * (uint32_t)left);
    ls_put32(ctx, geo + 0x118, 0);
    if (with_list) {
        ls_put32(ctx, geo + 0x344, used);
        ls_put32(ctx, geo + 0x348, 0);
    }
    spu_native_dead_ls(a.work, a.work + ((a.verts + 3u) & ~3u) * 16u);
    return 1;
}
static int cull_command_plain(spu_context* ctx)  { return cull_command(ctx, 0); }
static int cull_command_listed(spu_context* ctx) { return cull_command(ctx, 1); }
