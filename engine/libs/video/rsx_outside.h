/* rsx_outside.h -- is anything of a draw inside its target? What rsx_outside.inc asks; no engine in here (tests/test_rsx_outside.c).
 *
 * A vertex program whose position is a linear sum of attribute 0 (x, y, z, 1) with constants moves a box to a box: then one look at
 * the mesh's box says that a draw makes no pixel. Whether a program is such a one is worked out from its instructions, backwards from
 * the position: moves, products with a constant and sums are allowed, everything else that the position needs (another attribute, a
 * condition, a branch, an indexed constant, a texture, 1/x ..) makes the answer "not known", and such a draw is drawn as ever.
 * The instructions mean what rsx_vp_decompiler.c makes of them, in the same order. */
#ifndef RSX_OUTSIDE_H
#define RSX_OUTSIDE_H
#include <stdint.h>
#include <string.h>
#include <emmintrin.h>

#define OUT_OPS  32                             /* instructions the position may need */
#define OUT_REGS 12                             /* temporaries; the one behind them is the position */
enum { OUT_MOV = 1, OUT_MUL, OUT_ADD, OUT_MAD, OUT_DP3, OUT_DPH, OUT_DP4 };     /* (the chip's numbers) */
enum { OUT_TEMP = 1, OUT_INPUT = 2, OUT_CONST = 3 };
typedef struct { uint8_t type, reg, neg, swz[4]; uint16_t row; } out_src;
typedef struct { uint8_t op, mask, to, too, fixed; out_src s[3]; } out_op;      /* to, too: registers, 255 none; fixed: where A is the constant one */
typedef struct { uint64_t hash; int ok; uint32_t n; out_op op[OUT_OPS]; } out_prog;

static inline uint32_t out_word(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static inline uint32_t out_through(const out_src* s, uint32_t lanes)            /* which numbers of the source these lanes read */
{
    uint32_t m = 0;
    for (uint32_t k = 0; k < 4; k++) if (lanes >> k & 1) m |= 1u << s->swz[k];
    return m;
}

/* 1 = P->op gives the position; 0 = not such a program */
static int out_prog_make(const uint8_t* code, uint32_t instrs, out_prog* P)
{
    enum { MOST = 512 };
    typedef struct { uint8_t op, mask, odd; int8_t o, r; out_src s[3]; } raw;
    static __thread raw R[2 * MOST];
    uint32_t n = 0;
    P->ok = 0; P->n = 0;
    if (!instrs || instrs > MOST) return 0;
    for (uint32_t i = 0; i < instrs; i++, code += 16) {
        const uint32_t d0 = out_word(code), d1 = out_word(code + 4), d2 = out_word(code + 8), d3 = out_word(code + 12);
        const uint32_t vec = d1 >> 22 & 31, sca = d1 >> 27;
        const uint32_t f[3] = { (d2 >> 23 & 0x1FF) | (d1 & 0xFF) << 9, d2 >> 6 & 0x1FFFF, (d3 >> 21 & 0x7FF) | (d2 & 0x3F) << 11 };
        const uint32_t out = d3 >> 2 & 31, owner = d0 >> 30 & 1, conditional = (d0 >> 13 & 1) && (d0 >> 10 & 7) != 7;
        out_src s[3]; uint8_t wild[3];
        if (sca > 0x10 || (sca >= 0x08 && sca <= 0x0C) || vec == 0x17 || vec == 0x18 || vec > 0x19) return 0;       /* branches; not known */
        for (uint32_t k = 0; k < 3; k++) {
            s[k].type = (uint8_t)(f[k] & 3); s[k].neg = f[k] >> 16 & 1; s[k].row = (uint16_t)(d1 >> 12 & 511);
            s[k].reg = (uint8_t)(s[k].type == OUT_INPUT ? d1 >> 8 & 15 : f[k] >> 2 & 31);
            if (!s[k].type) s[k].type = OUT_TEMP;
            for (uint32_t c = 0; c < 4; c++) s[k].swz[c] = (uint8_t)(f[k] >> (14 - 2 * c) & 3);
            wild[k] = (d0 >> (21 + k) & 1) || (s[k].type == OUT_CONST && ((d3 >> 1 & 1) || d1 >> 21 & 1)) ||         /* |x|; an indexed row or none */
                      (s[k].type == OUT_TEMP && f[k] >> 7 & 1);                                                     /* no such temporary */
        }
        if (((d0 >> 15 & 63) > 31 && (d0 >> 15 & 63) != 63) || ((d3 >> 7 & 63) > 31 && (d3 >> 7 & 63) != 63)) return 0;
        const uint32_t odd = conditional || (d0 >> 26 & 1);                                                       /* (saturated) */
        const uint32_t vm = (d3 >> 16 & 1) | (d3 >> 15 & 1) << 1 | (d3 >> 14 & 1) << 2 | (d3 >> 13 & 1) << 3;
        const uint32_t sm = (d3 >> 20 & 1) | (d3 >> 19 & 1) << 1 | (d3 >> 18 & 1) << 2 | (d3 >> 17 & 1) << 3;
        if (vec && vm && vec != 0x0D) {                                                                           /* (0x0D: an address, only for indexed rows) */
            raw* q = &R[n++];
            q->op = (uint8_t)vec; q->mask = (uint8_t)vm; q->o = owner && out != 31 ? (int8_t)(out & 15) : -1; q->r = (d0 >> 15 & 63) != 63 ? (int8_t)(d0 >> 15 & 31) : -1;
            q->s[0] = s[0]; q->s[1] = s[vec == OUT_ADD ? 2 : 1]; q->s[2] = s[2];
            q->odd = (uint8_t)(odd || vec > OUT_DP4 || wild[0] || (vec != OUT_MOV && wild[vec == OUT_ADD ? 2 : 1]) || (vec == OUT_MAD && wild[2]));
        }
        if (sca && sm) {
            raw* q = &R[n++];
            q->op = (uint8_t)sca; q->mask = (uint8_t)sm; q->o = !owner && out != 31 ? (int8_t)(out & 15) : -1; q->r = (d3 >> 7 & 63) != 63 ? (int8_t)(d3 >> 7 & 31) : -1;
            q->s[0] = q->s[1] = q->s[2] = s[2];
            q->odd = (uint8_t)(odd || sca != OUT_MOV || wild[2]);
        }
    }
    uint8_t need[33] = { 0 }, place[33], keep[2 * MOST];                         /* backwards: what of each register the position still needs */
    uint32_t nk = 0, np = 0;
    need[32] = 15;
    for (uint32_t i = n; i--;) {
        const raw* q = &R[i];
        const uint32_t a = q->o == 0 ? q->mask & need[32] : 0u, b = q->r >= 0 ? q->mask & need[(int)q->r] : 0u, m = a | b;
        keep[i] = (uint8_t)m;
        if (!m) continue;
        if (q->odd || ++nk > OUT_OPS) return 0;
        if (q->o == 0) need[32] &= (uint8_t)~m;
        if (q->r >= 0) need[(int)q->r] &= (uint8_t)~m;
        const uint32_t lanes[3] = { q->op == OUT_DP3 || q->op == OUT_DPH ? 7u : q->op == OUT_DP4 ? 15u : m, q->op == OUT_DP3 ? 7u : q->op >= OUT_DPH ? 15u : m, m };
        for (uint32_t k = 0; k < (q->op == OUT_MOV ? 1u : q->op == OUT_MAD ? 3u : 2u); k++) {
            if (q->s[k].type == OUT_INPUT && q->s[k].reg) return 0;              /* another attribute than the place */
            if (q->s[k].type == OUT_TEMP) need[q->s[k].reg] |= (uint8_t)out_through(&q->s[k], lanes[k]);
        }
    }
    memset(place, 255, sizeof place); place[32] = OUT_REGS;                      /* forwards: the registers in use, and which numbers are constants */
    uint8_t constant[OUT_REGS + 1];
    memset(constant, 15, sizeof constant);
    for (uint32_t i = 0; i < n; i++) {
        const raw* q = &R[i];
        const uint32_t m = keep[i];
        if (!m) continue;
        out_op* t = &P->op[P->n++];
        memset(t, 0, sizeof *t);
        t->op = q->op; t->mask = (uint8_t)m; t->to = t->too = 255;
        const uint32_t ns = q->op == OUT_MOV ? 1u : q->op == OUT_MAD ? 3u : 2u;
        uint32_t still[3] = { 15, 15, 15 };                                      /* by lane: a constant */
        for (uint32_t k = 0; k < ns; k++) {
            t->s[k] = q->s[k];
            if (t->s[k].type == OUT_TEMP) {
                uint8_t* at = &place[t->s[k].reg];
                if (*at == 255) { if (np == OUT_REGS) return 0; *at = (uint8_t)np++; }              /* read before it is written: 0 */
                t->s[k].reg = *at;
            }
            if (t->s[k].type != OUT_CONST) {
                const uint32_t c = t->s[k].type == OUT_INPUT ? 8u : constant[t->s[k].reg];             /* (the place's fourth number is 1) */
                still[k] = 0;
                for (uint32_t l = 0; l < 4; l++) still[k] |= (c >> t->s[k].swz[l] & 1) << l;
            }
        }
        const uint32_t dot = q->op >= OUT_DP3, lanes = !dot ? m : q->op == OUT_DP4 ? 15u : 7u, product = q->op == OUT_MUL || q->op == OUT_MAD || dot;
        if (product && (lanes & ~(still[0] | still[1]))) return 0;               /* two that move, multiplied */
        t->fixed = (uint8_t)still[0];
        uint32_t c;
        if (dot) c = (still[0] & still[1] & lanes) == lanes && (q->op != OUT_DPH || still[1] >> 3) ? 15u : 0u;
        else c = still[0] & (ns > 1 ? still[1] : 15u) & (ns > 2 ? still[2] : 15u);
        if (q->o == 0) { t->to = OUT_REGS; constant[OUT_REGS] = (uint8_t)((constant[OUT_REGS] & ~m) | (c & m)); }
        if (q->r >= 0) {
            uint8_t* at = &place[(int)q->r];
            if (*at == 255) { if (np == OUT_REGS) return 0; *at = (uint8_t)np++; }
            *(t->to == 255 ? &t->to : &t->too) = *at;
            constant[*at] = (uint8_t)((constant[*at] & ~m) | (c & m));
        }
    }
    return P->ok = 1;
}

/* the position's four numbers, each as {x, y, z, 1} times the place; rows: the program's constants */
static inline __m128 out_lane(const out_src* s, uint32_t k, __m128 (*r)[4], const uint32_t (*rows)[4])
{
    static const uint32_t one[4][4] = { { 0x3F800000u, 0, 0, 0 }, { 0, 0x3F800000u, 0, 0 }, { 0, 0, 0x3F800000u, 0 }, { 0, 0, 0, 0x3F800000u } };
    const uint32_t c = s->swz[k];
    const __m128 v = s->type == OUT_CONST ? _mm_castsi128_ps(_mm_slli_si128(_mm_cvtsi32_si128((int)rows[s->row][c]), 12))
                   : s->type == OUT_INPUT ? _mm_loadu_ps((const float*)one[c]) : r[s->reg][c];
    return s->neg ? _mm_xor_ps(v, _mm_set1_ps(-0.0f)) : v;
}
static inline __m128 out_times(__m128 a, __m128 b, int a_fixed)
{
    return a_fixed ? _mm_mul_ps(_mm_shuffle_ps(a, a, 0xFF), b) : _mm_mul_ps(a, _mm_shuffle_ps(b, b, 0xFF));
}
static void out_prog_run(const out_prog* P, const uint32_t (*rows)[4], __m128 clip[4])
{
    __m128 r[OUT_REGS + 1][4];
    memset(r, 0, sizeof r);
    r[OUT_REGS][3] = _mm_setr_ps(0, 0, 0, 1);
    for (uint32_t i = 0; i < P->n; i++) {
        const out_op* t = &P->op[i];
        __m128 v[4];
        if (t->op >= OUT_DP3) {
            __m128 sum = _mm_setzero_ps();
            for (uint32_t k = 0; k < (t->op == OUT_DP4 ? 4u : 3u); k++) sum = _mm_add_ps(sum, out_times(out_lane(&t->s[0], k, r, rows), out_lane(&t->s[1], k, r, rows), t->fixed >> k & 1));
            if (t->op == OUT_DPH) sum = _mm_add_ps(sum, out_lane(&t->s[1], 3, r, rows));
            v[0] = v[1] = v[2] = v[3] = sum;
        } else for (uint32_t k = 0; k < 4; k++) {
            if (!(t->mask >> k & 1)) continue;
            const __m128 a = out_lane(&t->s[0], k, r, rows);
            v[k] = t->op == OUT_MOV ? a : t->op == OUT_ADD ? _mm_add_ps(a, out_lane(&t->s[1], k, r, rows)) : out_times(a, out_lane(&t->s[1], k, r, rows), t->fixed >> k & 1);
            if (t->op == OUT_MAD) v[k] = _mm_add_ps(v[k], out_lane(&t->s[2], k, r, rows));
        }
        for (uint32_t k = 0; k < 4; k++) if (t->mask >> k & 1) {
            r[t->to][k] = v[k];
            if (t->too != 255) r[t->too][k] = v[k];
        }
    }
    memcpy(clip, r[OUT_REGS], sizeof r[0]);
}

/* 1 = the whole box b {x0 x1 y0 y1 z0 z1} lies on one side outside of the w x h pixels, by more than `apart` pixels, and in front of the
 * eye. scale, move: the viewport's, in pixels. A number that is none (NaN) answers 0. */
static int out_box_outside(const __m128 clip[4], const float* b, const float scale[2], const float move[2], float w, float h, float apart)
{
    const __m128 lo = _mm_setr_ps(b[0], b[2], b[4], 1.0f), hi = _mm_setr_ps(b[1], b[3], b[5], 1.0f), half = _mm_set1_ps(0.5f);
    const __m128 mid = _mm_mul_ps(_mm_add_ps(lo, hi), half), ext = _mm_mul_ps(_mm_sub_ps(hi, lo), half), sign = _mm_set1_ps(-0.0f);
#define OUT_SUM(v) (_mm_storeu_ps(q, v), q[0] + q[1] + q[2] + q[3])
#define OUT_MID(f) OUT_SUM(_mm_mul_ps(f, mid))
#define OUT_EXT(f) OUT_SUM(_mm_mul_ps(_mm_andnot_ps(sign, f), ext))
    float q[4];
    if (!(OUT_MID(clip[3]) - OUT_EXT(clip[3]) > 0.0f)) return 0;
    const float size[2] = { w, h };
    for (int a = 0; a < 2; a++) {
        const __m128 p = _mm_mul_ps(_mm_set1_ps(scale[a]), clip[a]);
        const __m128 below = _mm_add_ps(p, _mm_mul_ps(_mm_set1_ps(move[a] + apart), clip[3]));
        const __m128 above = _mm_add_ps(p, _mm_mul_ps(_mm_set1_ps(move[a] - size[a] - apart), clip[3]));
        if (OUT_MID(below) + OUT_EXT(below) < 0.0f || OUT_MID(above) - OUT_EXT(above) > 0.0f) return 1;
    }
    return 0;
#undef OUT_SUM
#undef OUT_MID
#undef OUT_EXT
}

/* The same position the long way, for the checks: every instruction in turn on one vertex, plain numbers. What out_prog_make refuses gives a NaN. */
static inline void out_vertex(const uint8_t* code, uint32_t instrs, const uint32_t (*rows)[4], const float at[4], float pos[4])
{
    float r[33][4], in[3][4], nan;
    const uint32_t bits = 0x7FC00000u;
    memcpy(&nan, &bits, 4);
    memset(r, 0, sizeof r);
    r[32][3] = 1.0f;
    for (uint32_t i = 0; i < instrs; i++, code += 16) {
        const uint32_t d[4] = { out_word(code), out_word(code + 4), out_word(code + 8), out_word(code + 12) };
        const uint32_t f[3] = { (d[2] >> 23 & 0x1FF) | (d[1] & 0xFF) << 9, d[2] >> 6 & 0x1FFFF, (d[3] >> 21 & 0x7FF) | (d[2] & 0x3F) << 11 };
        const uint32_t vec = d[1] >> 22 & 31, sca = d[1] >> 27, out = d[3] >> 2 & 31, vr = d[0] >> 15 & 63, sr = d[3] >> 7 & 63, owner = d[0] >> 30 & 1;
        const int odd = ((d[0] >> 13 & 1) && (d[0] >> 10 & 7) != 7) || (d[0] >> 26 & 1), place = out != 31 && !(out & 15);
        for (uint32_t part = 0; part < 2; part++) {             /* the scalar half reads what the vector half wrote */
            for (uint32_t k = 0; k < 3; k++) for (uint32_t c = 0; c < 4; c++) {
                const uint32_t from = f[k] >> (14 - 2 * c) & 3, type = f[k] & 3;
                float v;
                if (type == 2) v = d[1] >> 8 & 15 ? nan : at[from];
                else if (type == 3) { if (d[3] >> 1 & 1) v = nan; else memcpy(&v, &rows[d[1] >> 12 & 511][from], 4); }
                else v = r[f[k] >> 2 & 31][from];
                if (d[0] >> (21 + k) & 1) v = nan;
                in[k][c] = f[k] >> 16 & 1 ? -v : v;
            }
            const float *a = in[0], *b = in[1], *c = in[2];
            const float dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
            const uint32_t to = part ? sr : vr;
            if (part ? !sca : !vec || vec == 0x0D) continue;
            for (uint32_t k = 0; k < 4; k++) {
                if (!(d[3] >> ((part ? 20 : 16) - k) & 1)) continue;
                const float v = odd ? nan : part ? (sca == OUT_MOV ? c[k] : nan) :
                                vec == OUT_MOV ? a[k] : vec == OUT_MUL ? a[k] * b[k] : vec == OUT_ADD ? a[k] + c[k] : vec == OUT_MAD ? a[k] * b[k] + c[k] :
                                vec == OUT_DP3 ? dot : vec == OUT_DPH ? dot + b[3] : vec == OUT_DP4 ? dot + a[3] * b[3] : nan;
                if (to != 63) r[to & 31][k] = v;
                if (place && owner == !part) r[32][k] = v;
            }
        }
    }
    memcpy(pos, r[32], 16);
}
#endif
