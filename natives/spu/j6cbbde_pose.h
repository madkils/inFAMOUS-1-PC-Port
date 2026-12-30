/* j6cbbde_pose.h -- the arithmetic of the animation job (jobmod_6cbbde2f1bfc.c), four joints at a time.
 *
 * Included three times: for the fast way and for the exact way of the job in local store, which give the PS3's bits, and for the
 * job on the game's memory (anim_math.h), whose steps are the PC's own. The includer defines SK(name) and the V_ macros:
 *   V                 four floats that are operands of further steps
 *   V_PS(x)           __m128 -> V;  V_LANE(x, l) = one lane in all four
 *   V_FM/FMA/FNMS     a * b, a * b + c, c - a * b, each fused and cut to 24 bits as the SPU does
 *   V_OUT_...         the same for a value that is needed as __m128 (a zero is +0, as on the SPU)
 *   V_PRODUCT(a, b)   a * b of two __m128
 *   V_IN(x)           x comes from memory and is multiplied: its size decides whether the fast way is exact
 *   V_MUL(x)          the same for an intermediate value that may have lost its leading digits
 *   V_RSQRT(x)        the SPU's frsqest + fi
 *   V_EXACT_ROOTS     defined: V_RSQRT(x) is 1 / sqrt(x) itself, there is nothing to refine
 * `careful` (a constant) = the second attempt of the fast way: every result is checked instead of the operands. */

/* a + (b - a) * w */
FORCE_INLINE __m128 SK(lerp)(__m128 a, __m128 b, V w, const int careful, V_CHK* k)
{
    V_IN(a, careful, k);
    V_IN(b, careful, k);
    const V va = V_PS(a);
    return V_OUT_FMA(V_PS(b), w, V_FNMS(va, w, va, careful, k), careful, k);
}

FORCE_INLINE __m128 SK(dot)(const V a[4], const V b[4], const int careful, V_CHK* k)
{
    const V xy = V_FMA(b[1], a[1], V_FM(b[0], a[0], careful, k), careful, k);
    return V_OUT_FMA(a[3], b[3], V_FMA(a[2], b[2], xy, careful, k), careful, k);
}

/* The estimate e of 1 / sqrt(s), improved by one Newton step. */
FORCE_INLINE V SK(newton)(V s, V e, const int careful, V_CHK* k)
{
#if defined(V_EXACT_ROOTS)
    (void)s; (void)careful; (void)k;
    return e;
#endif
    const V one = V_PS(_mm_set1_ps(1.0f)), half = V_PS(_mm_set1_ps(0.5f));
    const V miss = V_FNMS(e, V_FM(s, e, careful, k), one, careful, k);
    return V_FMA(miss, V_FM(half, e, careful, k), e, careful, k);
}

/* Four quaternions (x, y, z, w of all four together): the straight blend, normalised. b goes in with the sign that keeps
 * the way short. */
FORCE_INLINE void SK(nlerp)(const __m128 a[4], const __m128 b[4], __m128 w, __m128 out[4], const int careful, V_CHK* k)
{
    V va[4], vb[4], r[4];
    for (int c = 0; c < 4; c++) {
        V_IN(a[c], careful, k);
        V_IN(b[c], careful, k);
        va[c] = V_PS(a[c]);
        vb[c] = V_PS(b[c]);
    }
    const __m128 d = SK(dot)(va, vb, careful, k);
    const V wa = V_PS(w), wb = V_PS(_mm_xor_ps(w, _mm_and_ps(d, _mm_set1_ps(-0.0f))));
    for (int c = 0; c < 4; c++) {
        r[c] = V_FMA(vb[c], wb, V_FNMS(va[c], wa, va[c], careful, k), careful, k);
        V_MUL(r[c], careful, k);
    }
    const __m128 n = SK(dot)(r, r, careful, k);
    const V g = SK(newton)(V_PS(n), V_PS(V_RSQRT(n, k)), careful, k);
    for (int c = 0; c < 4; c++) out[c] = V_OUT_FM(r[c], g, careful, k);
}

/* sin(p) * r */
FORCE_INLINE __m128 SK(sine)(V p, V r, const int careful, V_CHK* k)
{
    const V x = V_FM(p, r, careful, k), q = V_FM(p, p, careful, k);
    const V s = V_FMA(q, V_PS(P_BITS(0xB9426D4D)), V_PS(P_BITS(0x3C0838B4)), careful, k);
    const V y = V_FMA(s, q, V_PS(P_BITS(0xBE2AA8EB)), careful, k);
    return V_OUT_FMA(x, V_FM(q, y, careful, k), x, careful, k);
}

/* Four quaternions along the arc, weight t of each. `clip` = which test keeps the sine of the angle away from 0:
 * command 0x10 tests the cosine, command 0x22 its square. */
FORCE_INLINE void SK(slerp)(const __m128 a[4], const __m128 b[4], __m128 t, const int clip, __m128 out[4], const int careful,
                            V_CHK* k)
{
    const __m128 sign = _mm_set1_ps(-0.0f), one = _mm_set1_ps(1.0f);
    V va[4], vb[4];
    for (int c = 0; c < 4; c++) {
        V_IN(a[c], careful, k);
        V_IN(b[c], careful, k);
        va[c] = V_PS(a[c]);
        vb[c] = V_PS(b[c]);
    }
    V_IN(t, careful, k);
    const __m128 d = SK(dot)(va, vb, careful, k);
    V_IN(d, careful, k);
    const V vd_ = V_PS(d);
    const __m128 below0 = _mm_or_ps(d, sign);                               /* -|d| */
    const __m128 cc = V_OUT_FM(vd_, vd_, careful, k);                       /* the cosine squared */
    const __m128 near1 = clip == CLIP_COSINE ? V_GT(P_BITS(0xBF7FFFFE), below0) : V_GT(cc, P_BITS(0x3F7FFFFE));
    const __m128 ss = _mm_blendv_ps(V_OUT_FNMS(vd_, vd_, V_PS(one), careful, k),
                                    clip == CLIP_COSINE ? P_BITS(0x34000000) : P_BITS(0x347FFFFF), near1);   /* the sine squared */
    const __m128 wide = V_GT(ss, cc);                                       /* above 45 degrees: arc sine of the cosine */
    const V u = V_PS(_mm_blendv_ps(ss, cc, wide));
    const V vs = V_PS(ss);
    const V r = SK(newton)(vs, V_PS(V_RSQRT(ss, k)), careful, k);           /* 1 / sine */
    V p = V_FMA(u, V_PS(P_BITS(0x3D8BAB9D)), V_PS(P_BITS(0x3D0F5C29)), careful, k);
    p = V_FMA(p, u, V_PS(P_BITS(0x3D99999A)), careful, k);
    p = V_FMA(p, u, V_PS(P_BITS(0x3E2AAAAB)), careful, k);
    p = V_FMA(p, u, V_PS(one), careful, k);
    const __m128 side = _mm_blendv_ps(V_OUT_FM(vs, r, careful, k), below0, wide);
    const V angle = V_FMA(p, V_PS(side), V_PS(_mm_and_ps(wide, P_BITS(0x3FC90FDB))), careful, k);
    const V vt = V_PS(t);
    const __m128 ka = SK(sine)(V_FNMS(angle, vt, angle, careful, k), r, careful, k);
    const __m128 kb = _mm_xor_ps(SK(sine)(V_FM(angle, vt, careful, k), r, careful, k), _mm_and_ps(d, sign));
    V_IN(ka, careful, k);
    V_IN(kb, careful, k);
    const V wa = V_PS(ka), wb = V_PS(kb);
    for (int c = 0; c < 4; c++) out[c] = V_OUT_FMA(vb[c], wb, V_FM(va[c], wa, careful, k), careful, k);
}

/* Four joints of two poses: a joint = scale, rotation, position (three quadwords). */
FORCE_INLINE void SK(blend4)(const __m128 a[12], const __m128 b[12], __m128 w, const int arc, __m128 out[12], const int careful,
                             V_CHK* k)
{
    __m128 qa[4] = { a[1], a[4], a[7], a[10] }, qb[4] = { b[1], b[4], b[7], b[10] }, q[4];
    V_IN(w, careful, k);
    const V vw = V_PS(w);
    for (int i = 0; i < 12; i += 3) {
        out[i] = SK(lerp)(a[i], b[i], vw, careful, k);
        out[i + 2] = SK(lerp)(a[i + 2], b[i + 2], vw, careful, k);
    }
    _MM_TRANSPOSE4_PS(qa[0], qa[1], qa[2], qa[3]);
    _MM_TRANSPOSE4_PS(qb[0], qb[1], qb[2], qb[3]);
    if (arc) SK(slerp)(qa, qb, w, CLIP_SQUARE, q, careful, k);
    else SK(nlerp)(qa, qb, w, q, careful, k);
    _MM_TRANSPOSE4_PS(q[0], q[1], q[2], q[3]);
    out[1] = q[0]; out[4] = q[1]; out[7] = q[2]; out[10] = q[3];
}

/* Four rotation vectors v (half angle * axis) as quaternions: exp(v). */
FORCE_INLINE void SK(turn)(const __m128 v[3], V e[4], const int careful, V_CHK* k)
{
    const V one = V_PS(_mm_set1_ps(1.0f));
    V p[3];
    for (int c = 0; c < 3; c++) { V_IN(v[c], careful, k); p[c] = V_PS(v[c]); }

    const V t = V_FMA(p[2], p[2], V_FMA(p[1], p[1], V_FM(p[0], p[0], careful, k), careful, k), careful, k);
    V_NEAR(t, careful, k);
    V s = V_FMA(t, V_PS(P_BITS(0xB94242D3)), V_PS(P_BITS(0x3C08453F)), careful, k);
    s = V_FMA(s, t, V_PS(P_BITS(0xBE2AAAAB)), careful, k);
    s = V_FMA(s, t, one, careful, k);                                       /* sin(|v|) / |v| */
    V c = V_FMA(V_PS(P_BITS(0xBAA6A55D)), t, V_PS(P_BITS(0x3D2A14C8)), careful, k);
    c = V_FMA(c, t, V_PS(P_BITS(0xBF000000)), careful, k);
    c = V_FMA(c, t, one, careful, k);                                       /* cos(|v|) */
    for (int i = 0; i < 3; i++) e[i] = V_FM(p[i], s, careful, k);
    e[3] = c;
}

/* a * e * b, four at a time. */
FORCE_INLINE void SK(between)(const V a[4], const V e[4], const V b[4], __m128 out[4], const int careful, V_CHK* k)
{
    const V x = e[0], y = e[1], z = e[2], c = e[3];
    const V ry = V_FNMS(a[0], z, V_FMA(y, a[3], V_FMA(x, a[2], V_FM(c, a[1], careful, k), careful, k), careful, k), careful, k);
    const V rw = V_FNMS(z, a[2], V_FNMS(y, a[1], V_FNMS(x, a[0], V_FM(c, a[3], careful, k), careful, k), careful, k), careful, k);
    const V rx = V_FMA(z, a[1], V_FNMS(y, a[2], V_FMA(x, a[3], V_FM(a[0], c, careful, k), careful, k), careful, k), careful, k);
    const V rz = V_FMA(z, a[3], V_FMA(y, a[0], V_FNMS(x, a[1], V_FM(c, a[2], careful, k), careful, k), careful, k), careful, k);

    out[0] = V_OUT_FMA(ry, b[2], V_FNMS(b[1], rz, V_FMA(b[0], rw, V_FM(b[3], rx, careful, k), careful, k), careful, k), careful, k);
    out[1] = V_OUT_FNMS(b[2], rx, V_FMA(rw, b[1], V_FMA(b[0], rz, V_FM(b[3], ry, careful, k), careful, k), careful, k), careful, k);
    out[2] = V_OUT_FMA(rw, b[2], V_FMA(rx, b[1], V_FNMS(ry, b[0], V_FM(b[3], rz, careful, k), careful, k), careful, k), careful, k);
    out[3] = V_OUT_FNMS(rz, b[2], V_FNMS(ry, b[1], V_FNMS(b[0], rx, V_FM(b[3], rw, careful, k), careful, k), careful, k), careful, k);
}

/* Four rotation vectors as quaternions between two fixed ones: a * exp(v) * b. */
FORCE_INLINE void SK(rotation)(const __m128 v[3], const __m128 fa[4], const __m128 fb[4], __m128 out[4], const int careful, V_CHK* k)
{
    V a[4], b[4], e[4];
    for (int c = 0; c < 4; c++) { a[c] = V_PS(fa[c]); b[c] = V_PS(fb[c]); }
    SK(turn)(v, e, careful, k);
    SK(between)(a, e, b, out, careful, k);
}

/* Four quaternions stored as three of their parts, 16 + 15 + 15 bits; the fourth, r[3], is the largest and follows from
 * the length 1. */
FORCE_INLINE void SK(largest)(__m128i i0, __m128i i1, __m128i i2, __m128 r[4], const int careful, V_CHK* k)
{
    const V off = V_PS(P_BITS(0xBF3504F3)), one = V_PS(_mm_set1_ps(1.0f));
    const V p = V_FMA(V_PS(_mm_cvtepi32_ps(i0)), V_PS(P_BITS(0x37B504F3)), off, careful, k);
    const V q = V_FMA(V_PS(_mm_cvtepi32_ps(i1)), V_PS(P_BITS(0x383504F3)), off, careful, k);
    const V s = V_FMA(V_PS(_mm_cvtepi32_ps(i2)), V_PS(P_BITS(0x383504F3)), off, careful, k);
    const __m128 left = V_OUT_FNMS(p, p, V_FNMS(q, q, V_FNMS(s, s, one, careful, k), careful, k), careful, k);
    r[0] = V_F(p);
    r[1] = V_F(q);
    r[2] = V_F(s);
#if defined(V_EXACT_ROOTS)
    r[3] = _mm_sqrt_ps(_mm_max_ps(left, _mm_setzero_ps()));
#else
    V_ROOT(left, k);
    const V vl = V_PS(left);
    const V e = V_PS(V_RSQRT(left, k));
    const V miss = V_FNMS(e, V_FM(vl, e, careful, k), one, careful, k);
    const V g = V_FMA(V_FM(V_PS(_mm_set1_ps(0.5f)), e, careful, k), miss, e, careful, k);
    r[3] = V_OUT_FM(vl, g, careful, k);
#endif
}

/* Four joints (rotation q, position t) under the matrices of their parents (rows p[0..2], scale ps). S = the scale that
 * goes into the joint's axes: the parent's, or 1. o = the three rows of each. */
FORCE_INLINE void SK(under_parent)(const __m128 q[4], const __m128 t[3], const __m128 fs[3], const __m128 ps[3],
                                   const __m128 fp[3][4], __m128 o[3][4], const int careful, V_CHK* k)
{
    V S[3], D[3], T[3], p[3][4], L[3][3];
    for (int c = 0; c < 4; c++) V_IN(q[c], careful, k);
    for (int c = 0; c < 3; c++) {
        V_IN(ps[c], careful, k);                                            /* fs is this or 1 */
        V_IN(t[c], careful, k);
        S[c] = V_PS(fs[c]);
        D[c] = V_TWICE(fs[c]);
        T[c] = V_PS(V_PRODUCT(t[c], ps[c], careful, k));
        V_MUL(T[c], careful, k);
        for (int e = 0; e < 4; e++) { V_IN(fp[c][e], careful, k); p[c][e] = V_PS(fp[c][e]); }
    }
    const V x = V_PS(q[0]), y = V_PS(q[1]), z = V_PS(q[2]), w = V_PS(q[3]);
    const V xx = V_FM(x, x, careful, k), yy = V_FM(y, y, careful, k);
    const V zy = V_FM(z, y, careful, k), xy = V_FM(x, y, careful, k), xz = V_FM(x, z, careful, k);
    L[0][0] = V_FNMS(D[0], V_FMA(z, z, yy, careful, k), S[0], careful, k);
    L[0][1] = V_FM(D[0], V_FNMS(w, z, xy, careful, k), careful, k);
    L[0][2] = V_FM(D[0], V_FMA(y, w, xz, careful, k), careful, k);
    L[1][0] = V_FM(D[1], V_FMA(z, w, xy, careful, k), careful, k);
    L[1][1] = V_FNMS(V_FMA(z, z, xx, careful, k), D[1], S[1], careful, k);
    L[1][2] = V_FM(D[1], V_FNMS(x, w, zy, careful, k), careful, k);
    L[2][0] = V_FM(D[2], V_FNMS(y, w, xz, careful, k), careful, k);
    L[2][1] = V_FM(D[2], V_FMA(x, w, zy, careful, k), careful, k);
    L[2][2] = V_FNMS(D[2], V_FMA(y, y, xx, careful, k), S[2], careful, k);
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) V_MUL(L[r][c], careful, k);
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++)
            o[r][c] = V_OUT_FMA(p[r][2], L[2][c], V_FMA(p[r][1], L[1][c], V_FM(p[r][0], L[0][c], careful, k), careful, k), careful, k);
        o[r][3] = V_OUT_FMA(p[r][2], T[2], V_FMA(p[r][1], T[1], V_FMA(p[r][0], T[0], p[r][3], careful, k), careful, k), careful, k);
    }
}

/* The columns of a 3x4 matrix (its fourth row is 0, 0, 0, 1). */
FORCE_INLINE void SK(columns)(const __m128 row[3], V col[4], const int careful, V_CHK* k)
{
    __m128 a = row[0], b = row[1], c = row[2], d = _mm_setr_ps(0.0f, 0.0f, 0.0f, 1.0f);
    V_IN(a, careful, k); V_IN(b, careful, k); V_IN(c, careful, k);
    _MM_TRANSPOSE4_PS(a, b, c, d);
    col[0] = V_PS(a); col[1] = V_PS(b); col[2] = V_PS(c); col[3] = V_PS(d);
}

/* One joint matrix m (three rows, scale), times the bind matrix (three rows) if there is one, seen through `view`: the four
 * columns of the result. */
FORCE_INLINE void SK(place)(const __m128 m[4], const __m128* bind, const V view[4], __m128 out[4], const int careful, V_CHK* k)
{
    V x[3];
    const __m128 fs = _mm_blend_ps(m[3], _mm_set1_ps(1.0f), 8);
    V_IN(fs, careful, k);
    V b[3];
    if (bind)
        for (int c = 0; c < 3; c++) { V_IN(bind[c], careful, k); b[c] = V_PS(bind[c]); }
    for (int r = 0; r < 3; r++) {
        V_IN(m[r], careful, k);
        const __m128 row = V_PRODUCT(m[r], fs, careful, k);
        x[r] = V_PS(row);
        if (bind) {
            V_IN(row, careful, k);
            const V last = V_PS(_mm_blend_ps(_mm_setzero_ps(), row, 8));
            const V r0 = V_FMA(V_LANE(x[r], 0), b[0], last, careful, k);
            const V r1 = V_FMA(V_LANE(x[r], 1), b[1], r0, careful, k);
            x[r] = V_FMA(V_LANE(x[r], 2), b[2], r1, careful, k);
        }
        V_MUL(x[r], careful, k);
    }
#define PLACE_COLUMN(c, first)                                                                                         \
    out[c] = V_OUT_FMA(V_LANE(x[2], c), view[2], V_FMA(V_LANE(x[1], c), view[1], (first), careful, k), careful, k)
    PLACE_COLUMN(0, V_FM(V_LANE(x[0], 0), view[0], careful, k));
    PLACE_COLUMN(1, V_FM(V_LANE(x[0], 1), view[0], careful, k));
    PLACE_COLUMN(2, V_FM(V_LANE(x[0], 2), view[0], careful, k));
    PLACE_COLUMN(3, V_FMA(V_LANE(x[0], 3), view[0], view[3], careful, k));
#undef PLACE_COLUMN
}

#undef SK
#undef V
#undef V_CHK
#undef V_PS
#undef V_F
#undef V_LANE
#undef V_TWICE
#undef V_FM
#undef V_FMA
#undef V_FNMS
#undef V_OUT_FM
#undef V_PRODUCT
#undef V_OUT_FMA
#undef V_OUT_FNMS
#undef V_IN
#undef V_MUL
#undef V_NEAR
#undef V_ROOT
#undef V_RSQRT
#undef V_GT
#undef V_EXACT_ROOTS
