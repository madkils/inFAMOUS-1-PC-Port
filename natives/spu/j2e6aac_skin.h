/* One group of four vertices, skinned. Included by jobmod_2e6aac472eee.c once per way of doing SPU float arithmetic; the
 * includer defines SK(name) and the V_* operations (see there), j2e6aac_cull.h uses them too and removes them. The formulas and their order are the translated code's:
 * an SPU multiply-add rounds once, so which product of "a*b - c*d" is rounded first is part of the result. */

typedef struct {
    V m[3][4];   /* bone matrix, one row per output axis: x' = m0*x + m1*y + m2*z + m3; four vertices side by side */
    V c[3][3];   /* its cofactors: what turns the normals (modes 3 and 7) */
} SK(mat);

/* One influence of a group whose vertices have a bone each: a[row][vertex] (+)= weight[vertex] * row of its bone. */
FORCE_INLINE void SK(add_bones)(const skin_in* in, uint32_t idx, uint32_t wgt, V a[3][4], const int first, V_CHK* k)
{
    const __m128 w4 = quad_ps(in->ls, wgt);
    const V w[4] = { V_SPLAT(w4, 0), V_SPLAT(w4, 1), V_SPLAT(w4, 2), V_SPLAT(w4, 3) };
    for (int v = 0; v < 4; v++) {
        const uint32_t bone = in->palette + be16(in->ls + idx + 2u * (unsigned)(v ^ 1));   /* stored 1 0 3 2 */
        for (int r = 0; r < 3; r++) {
            const V row = V_PS(quad_ps(in->ls, bone + 16u * (unsigned)r));
            a[r][v] = first ? V_FM_B(w[v], row, k) : V_FMA_B(w[v], row, a[r][v], k);
        }
    }
}

/* One influence of a group whose vertices share the bone and differ in the weight. */
FORCE_INLINE void SK(add_shared)(const skin_in* in, uint32_t rigid, uint32_t wgt, V a[3][4], const int first, V_CHK* k)
{
    const __m128 w4 = quad_ps(in->ls, wgt);
    const V w[4] = { V_SPLAT(w4, 0), V_SPLAT(w4, 1), V_SPLAT(w4, 2), V_SPLAT(w4, 3) };
    const uint32_t bone = in->palette + be16(in->ls + rigid);
    for (int r = 0; r < 3; r++) {
        const V row = V_PS(quad_ps(in->ls, bone + 16u * (unsigned)r));
        for (int v = 0; v < 4; v++) a[r][v] = first ? V_FM_B(w[v], row, k) : V_FMA_B(w[v], row, a[r][v], k);
    }
}

/* rows of four vertices -> matrix elements */
FORCE_INLINE void SK(turn)(V a[3][4], SK(mat)* M)
{
    for (int r = 0; r < 3; r++) V_TR4(a[r][0], a[r][1], a[r][2], a[r][3], M->m[r][0], M->m[r][1], M->m[r][2], M->m[r][3]);
}

FORCE_INLINE void SK(cofactors)(SK(mat)* M, V_CHK* k)
{
    const V m00 = M->m[0][0], m01 = M->m[0][1], m02 = M->m[0][2];
    const V m10 = M->m[1][0], m11 = M->m[1][1], m12 = M->m[1][2];
    const V m20 = M->m[2][0], m21 = M->m[2][1], m22 = M->m[2][2];
    M->c[0][0] = V_FNMS(m21, m12, V_FM(m22, m11, k), k);
    M->c[0][1] = V_FNMS(m22, m10, V_FM(m12, m20, k), k);
    M->c[0][2] = V_FMS(m21, m10, V_FM(m20, m11, k), k);
    M->c[1][0] = V_FMS(m21, m02, V_FM(m22, m01, k), k);
    M->c[1][1] = V_FMS(m22, m00, V_FM(m20, m02, k), k);
    M->c[1][2] = V_FNMS(m00, m21, V_FM(m01, m20, k), k);
    M->c[2][0] = V_FMS(m12, m01, V_FM(m11, m02, k), k);
    M->c[2][1] = V_FMS(m10, m02, V_FM(m00, m12, k), k);
    M->c[2][2] = V_FNMS(m10, m01, V_FM(m00, m11, k), k);
}

/* One bone for the whole group, weight 1: the cofactors are three cross products of its rows. The two modes differ in
 * the rounding of two of the nine. */
FORCE_INLINE void SK(one_bone)(const skin_in* in, const int mode, uint32_t rigid, SK(mat)* M, V_CHK* k)
{
    const uint32_t bone = in->palette + be16(in->ls + rigid);
    __m128 row[3];
    for (int r = 0; r < 3; r++) {
        row[r] = quad_ps(in->ls, bone + 16u * (unsigned)r);
        V_INPUT(row[r], k);
        const V e = V_PS(row[r]);
        M->m[r][0] = V_LANE(e, 0); M->m[r][1] = V_LANE(e, 1); M->m[r][2] = V_LANE(e, 2); M->m[r][3] = V_LANE(e, 3);
    }
    if (mode == SKIN_P) return;
    const V a = V_XYZ(row[0]), b = V_XYZ(row[1]), d = V_XYZ(row[2]);
    const V ar = V_YZX(a), br = V_YZX(b), dr = V_YZX(d);
    const V x2 = V_FNMS(b, ar, V_FM(a, br, k), k);        /* row 0 x row 1, as (z, x, y) */
    const V x0 = V_FNMS(d, br, V_FM(b, dr, k), k);        /* row 1 x row 2 */
    const V x1 = V_FNMS(a, dr, V_FM(d, ar, k), k);        /* row 2 x row 0 */
    M->c[2][2] = V_LANE(x2, 0); M->c[2][0] = V_LANE(x2, 1); M->c[2][1] = V_LANE(x2, 2);
    M->c[0][2] = V_LANE(x0, 0); M->c[0][0] = V_LANE(x0, 1);
    M->c[1][2] = V_LANE(x1, 0); M->c[1][1] = V_LANE(x1, 2);
    if (mode == SKIN_PNT) {
        M->c[0][1] = V_LANE(x0, 2);
        M->c[1][0] = V_LANE(x1, 1);
    } else {
        const V y0 = V_FMS(b, dr, V_FM(d, br, k), k);
        const V y1 = V_FMS(d, ar, V_FM(a, dr, k), k);
        M->c[0][1] = V_LANE(y0, 2);
        M->c[1][0] = V_LANE(y1, 1);
    }
}

/* The matrices of the next group, read from the streams. Not for SKIN_SAME. */
FORCE_INLINE void SK(matrices)(const skin_in* in, const int mode, int kind, skin_cursor* cur, SK(mat)* M, V_CHK* k)
{
    V a[3][4];
    switch (kind) {
    case SKIN_ONE_BONE:
        SK(one_bone)(in, mode, cur->rigid, M, k);
        cur->rigid += 2;
        return;
    case SKIN_BONE_EACH:
        for (int v = 0; v < 4; v++) {
            const uint32_t bone = in->palette + be16(in->ls + cur->idx + 2u * (unsigned)(v ^ 1));
            for (int r = 0; r < 3; r++) {
                const __m128 row = quad_ps(in->ls, bone + 16u * (unsigned)r);
                V_INPUT(row, k);
                a[r][v] = V_PS(row);
            }
        }
        cur->idx += 8;
        break;
    case SKIN_BLEND_SHARED: {
        int more;
        SK(add_shared)(in, cur->rigid, cur->wgt, a, 1, k);
        do {
            cur->rigid += 2; cur->wgt += 16;
            SK(add_shared)(in, cur->rigid, cur->wgt, a, 0, k);
            more = in->ls[cur->rigid + 1] & SKIN_MORE;
        } while (more);
        cur->rigid += 2; cur->wgt += 16;
        break; }
    default: {   /* SKIN_BLEND */
        int more;
        SK(add_bones)(in, cur->idx, cur->wgt, a, 1, k);
        do {
            cur->idx += 8; cur->wgt += 16;
            SK(add_bones)(in, cur->idx, cur->wgt, a, 0, k);
            more = in->ls[cur->idx + 7] & SKIN_MORE;
        } while (more);
        cur->idx += 8; cur->wgt += 16;
        break; }
    }
    SK(turn)(a, M);
    if (mode != SKIN_P) SK(cofactors)(M, k);
}

/* (x, y, z) made unit length: out = v * 1/sqrt(x*x + y*y + z*z) */
FORCE_INLINE void SK(unit)(V x, V y, V z, __m128 out[3], V_CHK* k)
{
    const __m128 len2 = V_OUT_FMA(z, z, V_FMA(y, y, V_FM(x, x, k), k), k);
    const V s = V_PS(V_RSQRT(len2, k));
    out[0] = V_OUT_FM(s, x, k);
    out[1] = V_OUT_FM(s, y, k);
    out[2] = V_OUT_FM(s, z, k);
}

/* Positions, normals, tangents of one group with the matrices M. x_first: the order of the normals' sums, which depends
 * on where the matrices came from. */
FORCE_INLINE void SK(transform)(const SK(mat)* M, const int mode, int x_first, const skin_soa* p, const skin_soa* n,
                                const skin_soa* t, __m128 out[9], V_CHK* k)
{
    for (int i = 0; i < 3; i++) V_INPUT(p->v[i], k);
    const V px = V_PS(p->v[0]), py = V_PS(p->v[1]), pz = V_PS(p->v[2]);
    for (int r = 0; r < 3; r++)
        out[r] = V_OUT_FMA(M->m[r][1], py, V_FMA(M->m[r][2], pz, V_FMA(px, M->m[r][0], M->m[r][3], k), k), k);
    if (mode == SKIN_P) return;

    for (int i = 0; i < 3; i++) V_INPUT(n->v[i], k);
    const V nx = V_PS(n->v[0]), ny = V_PS(n->v[1]), nz = V_PS(n->v[2]);
    V q[3];
    if (mode == SKIN_PN && x_first)
        for (int r = 0; r < 3; r++)
            q[r] = V_FMA(M->c[r][1], ny, V_FMA(M->c[r][2], nz, V_FM(M->c[r][0], nx, k), k), k);
    else
        for (int r = 0; r < 3; r++)
            q[r] = V_FMA(M->c[r][1], ny, V_FMA(M->c[r][0], nx, V_FM(M->c[r][2], nz, k), k), k);
    SK(unit)(q[0], q[1], q[2], out + 3, k);
    if (mode == SKIN_PN) return;

    for (int i = 0; i < 3; i++) V_INPUT(t->v[i], k);
    const V tx = V_PS(t->v[0]), ty = V_PS(t->v[1]), tz = V_PS(t->v[2]);
    for (int r = 0; r < 3; r++)
        q[r] = V_FMA(M->m[r][1], ty, V_FMA(M->m[r][0], tx, V_FM(M->m[r][2], tz, k), k), k);
    SK(unit)(q[0], q[1], q[2], out + 6, k);
}
