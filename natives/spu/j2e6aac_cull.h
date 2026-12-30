/* One group of four vertices, projected to the screen for the triangle tests. Included by jobmod_2e6aac472eee.c after
 * j2e6aac_skin.h, once per way of doing SPU float arithmetic; removes the V_* operations at its end. */

typedef struct { V x[4], y[4], z[4], w[4]; } SK(view);   /* position -> screen x * w, screen y * w, z, w: one row each */

FORCE_INLINE void SK(view_set)(SK(view)* v, const __m128 row[4], V_CHK* k)
{
    for (int r = 0; r < 4; r++) V_INPUT(row[r], k);
    v->x[0] = V_SPLAT(row[0], 0); v->x[1] = V_SPLAT(row[0], 1); v->x[2] = V_SPLAT(row[0], 2); v->x[3] = V_SPLAT(row[0], 3);
    v->y[0] = V_SPLAT(row[1], 0); v->y[1] = V_SPLAT(row[1], 1); v->y[2] = V_SPLAT(row[1], 2); v->y[3] = V_SPLAT(row[1], 3);
    v->z[0] = V_SPLAT(row[2], 0); v->z[1] = V_SPLAT(row[2], 1); v->z[2] = V_SPLAT(row[2], 2); v->z[3] = V_SPLAT(row[2], 3);
    v->w[0] = V_SPLAT(row[3], 0); v->w[1] = V_SPLAT(row[3], 1); v->w[2] = V_SPLAT(row[3], 2); v->w[3] = V_SPLAT(row[3], 3);
}

/* out: x, y on the screen, "in front of the near plane" (z < -|w|) and "behind the far plane" (z > |w|) as masks */
FORCE_INLINE void SK(project)(const SK(view)* v, const skin_soa* p, __m128 out[4], V_CHK* k)
{
    const __m128 sign = _mm_castsi128_ps(_mm_set1_epi32((int)0x80000000u));
    for (int i = 0; i < 3; i++) V_INPUT(p->v[i], k);
    const V px = V_PS(p->v[0]), py = V_PS(p->v[1]), pz = V_PS(p->v[2]);
    const V x = V_FMA(pz, v->x[2], V_FMA(v->x[1], py, V_FMA(v->x[0], px, v->x[3], k), k), k);
    const V y = V_FMA(pz, v->y[2], V_FMA(v->y[1], py, V_FMA(v->y[0], px, v->y[3], k), k), k);
    const V w = V_FMA(v->w[2], pz, V_FMA(v->w[1], py, V_FMA(v->w[0], px, v->w[3], k), k), k);
    const __m128 z = V_OUT_FMA(pz, v->z[2], V_FMA(v->z[1], py, V_FMA(px, v->z[0], v->z[3], k), k), k);

    /* 1/w: the SPU's estimate for |w|, then one step with w itself (so it is about 3/|w| behind the camera) */
    const __m128 wf = V_F(w);
    const V est = V_PS(V_RECIP(wf, k));
    const V rw = V_FMA(est, V_FNMS(est, w, V_PS(_mm_set1_ps(1.0f)), k), est, k);
    const V half = V_PS(_mm_set1_ps(1.0f / 64));
    out[0] = V_OUT_FMS(rw, x, half, k);
    out[1] = V_OUT_FMS(y, rw, half, k);
    out[2] = V_GT(_mm_or_ps(wf, sign), z);
    out[3] = V_GT(z, _mm_andnot_ps(sign, wf));
}

#undef SK
#undef V
#undef V_CHK
#undef V_PS
#undef V_SPLAT
#undef V_LANE
#undef V_XYZ
#undef V_YZX
#undef V_TR4
#undef V_FM
#undef V_FMA
#undef V_FMS
#undef V_FNMS
#undef V_FM_B
#undef V_FMA_B
#undef V_OUT_FM
#undef V_OUT_FMA
#undef V_INPUT
#undef V_RSQRT
#undef V_F
#undef V_OUT_FMS
#undef V_RECIP
#undef V_GT
