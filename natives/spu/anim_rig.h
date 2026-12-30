/* anim_rig.h -- the animation job's commands behind the finished pose: joints that follow others by rule (a rig), the chain of
 * matrices, and the matrices the renderer gets.
 *
 * A rig's rules work on `values`: numbers in quadwords, the first word counts. Angles of joints become values, curves turn values
 * into others, and values become rotations, positions and scales of the joints that only follow. */
#ifndef NATIVES_SPU_ANIM_RIG_H
#define NATIVES_SPU_ANIM_RIG_H

#include "anim_pose.h"

/* The addresses in the block of command 26, and how much there is behind each. 0 = not all of them lie in work memory */
typedef struct { uint8_t *pose, *matrices, *values; uint32_t pose_room, matrices_room, values_room, values_at; } rig;
ANIM_INLINE uint8_t* room_at(const job* j, uint32_t at, uint32_t* room)
{
    if ((at & 15u) || !in_work(j, at, 16)) { *room = 0; return 0; }
    *room = j->mem.work_at + j->mem.work_size - at;
    return work_ptr(j, at);
}
ANIM_INLINE int rig_of(job* j, uint32_t block, rig* r)
{
    if (!in_work(j, block, 0x30)) return NOT_THERE(j, block);
    touch_through(j, block);
    r->pose = room_at(j, work_u32(j, block), &r->pose_room);
    r->matrices = room_at(j, work_u32(j, block + 0x10), &r->matrices_room);
    r->values = room_at(j, r->values_at = work_u32(j, block + 0x20), &r->values_room);
    return 1;
}
#define INSIDE(at, room) do { if (__builtin_expect((at) + 16 > (room), 0)) return NOT_THERE(j, (at)); } while (0)

/* ---- values --------------------------------------------------------------------------------------------------------- */
/* Four values into their quadwords. What stands behind each, the next of the four and then zeros, means nothing, but may be copied
 * out with it, so it is what the original has there. */
ANIM_INLINE void values_store(uint8_t* const to[4], __m128 v)
{
    const __m128i i = _mm_castps_si128(v);
    v4_store(to[0], v);
    v4_store(to[1], _mm_castsi128_ps(_mm_srli_si128(i, 4)));
    v4_store(to[2], _mm_castsi128_ps(_mm_srli_si128(i, 8)));
    v4_store(to[3], _mm_castsi128_ps(_mm_srli_si128(i, 12)));
}

/* 2F: a value is another one, or that much more. As in most of these lists the entries go in fours, all four read before one is
 * written: a list is filled up with copies of its last entry, and what that adds may count only once. */
static int cmd_copy_values(job* j)
{
    const uint32_t n = j->h[0];
    rig r;
    if (!aligned(j->h[1] | j->h[2]) || n == 0 || (n & 3u)) return ODD_ARGUMENT(j);
    const uint8_t* const l = list_at(j, address(j, 2), 4 * n);
    if (!rig_of(j, address(j, 1), &r)) return 0;
    if (!l) return NOT_THERE(j, address(j, 2));
    for (uint32_t i = 0; i < n; i += 4) {
        __m128 v[4];
        for (uint32_t k = 0; k < 4; k++) {
            const uint32_t e = be_u32(l + 4 * (i + k)), to = e >> 16 & ~15u, from = e & 0xFFF0u;
            INSIDE(to, r.values_room);
            INSIDE(from, r.values_room);
            touch(j, r.values_at + to, 16);
            v[k] = v4_load(r.values + from);
            if (e & 1u) v[k] = _mm_add_ps(v4_load(r.values + to), v[k]);
        }
        for (uint32_t k = 0; k < 4; k++) v4_store(r.values + (be_u32(l + 4 * (i + k)) >> 16 & ~15u), v[k]);
    }
    return 1;
}

/* 31: curves in pieces: y = ((x * d + y) * d + z) * d + w, d = how far x is into the piece. Four curves at a time, each with its
 * own first, last and inner keys. Bit 0: added to what the value is; bit 1: and to what the curve four places before gave. */
static int cmd_curves(job* j)
{
    const uint32_t n = (j->h[0] + 3) & ~3u, list = address(j, 2), segments = j->h[3], inner = segments - 1;
    rig r;
    if (!aligned(j->h[1] | j->h[2]) || n == 0 || segments < 1 || segments > 4) return ODD_ARGUMENT(j);
    const uint32_t keys = list + 4 * n, coefficients = (3 + inner) * 4 * n;
    const uint8_t* const l = list_at(j, list, coefficients + 16 * segments * n);
    if (!rig_of(j, address(j, 1), &r)) return 0;
    if (!l) return NOT_THERE(j, keys);
    __m128 before = _mm_setzero_ps(), x = before, y = before;
    for (uint32_t i = 0; i <= n; i += 4) {
        /* the values of the next four are read before the results of these four are there */
        __m128 next = _mm_setzero_ps();
        if (i < n) {
            float f[4];
            for (uint32_t k = 0; k < 4; k++) {
                const uint32_t from = be_u16(l + 4 * (i + k)) & ~15u;
                INSIDE(from, r.values_room);
                memcpy(&f[k], r.values + from, 4);
            }
            next = _mm_loadu_ps(f);
        }
        if (i) {
            const uint32_t g = i - 4;
            const __m128i e = v4_words_be(l + 4 * g);
            const __m128 add = _mm_castsi128_ps(_mm_slli_epi32(e, 31)), more = _mm_castsi128_ps(_mm_slli_epi32(e, 30)), zero = _mm_setzero_ps();
            float now[4];
            uint8_t* to[4];
            for (uint32_t k = 0; k < 4; k++) {
                const uint32_t at = be_u16(l + 4 * (g + k) + 2) & ~15u;
                INSIDE(at, r.values_room);
                touch(j, r.values_at + at, 16);
                to[k] = r.values + at;
                memcpy(&now[k], to[k], 4);
            }
            y = _mm_add_ps(y, _mm_add_ps(_mm_blendv_ps(zero, before, more), _mm_blendv_ps(zero, _mm_loadu_ps(now), add)));
            before = y;
            values_store(to, y);
        }
        if (i == n) break;
        x = next;
        const __m128 first = v4_load_be(l + 4 * n + 4 * i), last = v4_load_be(l + 8 * n + 4 * i);
        const __m128 at = _mm_blendv_ps(_mm_blendv_ps(x, first, _mm_cmpgt_ps(first, x)), last, _mm_cmpgt_ps(x, last));
        __m128 begin = first;
        __m128i piece_ = _mm_setzero_si128();
        for (uint32_t s = 0; s < inner; s++) {              /* keys in rising order: the last one not above x begins the piece */
            const __m128 key = v4_load_be(l + (12 + 4 * s) * n + 4 * i), on = _mm_cmpgt_ps(key, at);
            begin = _mm_blendv_ps(key, begin, on);
            piece_ = _mm_blendv_epi8(_mm_set1_epi32((int)s + 1), piece_, _mm_castps_si128(on));
        }
        uint32_t s[4];
        __m128 c[4];
        _mm_storeu_si128((__m128i*)(void*)s, piece_);
        for (uint32_t k = 0; k < 4; k++) c[k] = v4_load_be(l + coefficients + 16 * (segments * (i + k) + s[k]));
        q4_turn(c);
        const __m128 d = _mm_sub_ps(at, begin);
        y = v4_madd(v4_madd(v4_madd(c[0], d, c[1]), d, c[2]), d, c[3]);
    }
    return 1;
}

/* 36: single numbers of the pose or of the values go to a list. */
static int cmd_pick_words(job* j)
{
    const uint32_t n = (j->h[0] + 3) & ~3u, list = address(j, 2), out = address(j, 3);
    rig r;
    if (!aligned(j->h[1] | j->h[2] | j->h[3]) || n == 0) return ODD_ARGUMENT(j);
    const uint8_t* const l = list_at(j, list, 4 * n);
    if (!rig_of(j, address(j, 1), &r)) return 0;
    if (!l) return NOT_THERE(j, list);
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t e = be_u32(l + 4 * i), from = e & 0xFFFCu, to = out + (e >> 16 & ~3u);
        const uint8_t* const base = e & 1u ? r.pose : r.values;
        bytes_out o;
        if (!(e & 1u) && (e & 12u)) return ODD_ARGUMENT(j);     /* what stands behind a value's first word is not kept */
        INSIDE(from & ~15u, e & 1u ? r.pose_room : r.values_room);
        if (!bytes_to(j, to, 4, &o)) return NOT_THERE(j, to);
        uint32_t v;
        memcpy(&v, base + from, 4);
        if (!in_work(j, to, 4)) v = __builtin_bswap32(v);
        memcpy(o.p, &v, 4);
    }
    return 1;
}
/* 2B: loose floats become values. 2E: values become loose floats. */
static int cmd_floats_to_values(job* j)
{
    const uint32_t n = (j->h[0] + 3) & ~3u, from = address(j, 1), to = address(j, 2);
    if (!aligned(j->h[1] | j->h[2]) || n == 0) return ODD_ARGUMENT(j);
    bytes_in s;
    if (!bytes_at(j, from, 4 * n, &s) || !in_work(j, to, 16 * n)) return NOT_THERE(j, from);
    touch(j, to, 16 * n);
    uint8_t* const d = work_ptr(j, to);
    if (from < to + 16 * n && to < from + 4 * n) return ODD_ARGUMENT(j);
    for (uint32_t i = 0; i < n; i += 4) {
        const __m128 v = quad_in(&s, 4 * i);
        v4_store(d + 16 * i, v);
        v4_store(d + 16 * i + 16, _mm_shuffle_ps(v, v, _MM_SHUFFLE(0, 3, 2, 1)));
        v4_store(d + 16 * i + 32, _mm_shuffle_ps(v, v, _MM_SHUFFLE(1, 0, 3, 2)));
        v4_store(d + 16 * i + 48, _mm_shuffle_ps(v, v, _MM_SHUFFLE(2, 1, 0, 3)));
    }
    return 1;
}
static int cmd_values_to_floats(job* j)
{
    const uint32_t n = (j->h[0] + 3) & ~3u, to = address(j, 1), from = address(j, 2);
    if (!aligned(j->h[1] | j->h[2]) || n == 0) return ODD_ARGUMENT(j);
    bytes_out d;
    if (!in_work(j, from, 16 * n) || !bytes_to(j, to, 4 * n, &d)) return NOT_THERE(j, from);
    touch(j, from, 16 * n);
    for (uint32_t i = 0; i < n; i += 4) {
        __m128 v[4];
        for (uint32_t k = 0; k < 4; k++) v[k] = v4_load(work_ptr(j, from) + 16 * (i + k));
        q4_turn(v);
        quad_out(&d, 4 * i, v[0]);
    }
    return 1;
}

/* ---- joints -> values ----------------------------------------------------------------------------------------------- */
/* 29: the rotations of joints, seen between two fixed ones, as three angles about the axes. Which axis is turned first is one of six
 * ways; a control byte tells how many of the three angles are kept. */
static int cmd_angles(job* j)
{
    const uint32_t n = j->h[0], list = address(j, 2), outs = (4 * n + 15) & ~15u, fixed = outs + ((2 * n + 14) & ~15u);
    rig r;
    if (!aligned(j->h[1] | j->h[2]) || n == 0 || (n & 3u)) return ODD_ARGUMENT(j);
    const uint8_t* const l = list_at(j, list, fixed + 32 * n);
    if (!rig_of(j, address(j, 1), &r)) return 0;
    if (!l) return NOT_THERE(j, list);
#define S 0x80000000u
    static const uint32_t ways[8][4] = {                    /* signs of three products; which way the angles are read */
        { S, 0, 0, 1 }, { S, 0, S, 0 }, { 0, S, S, 1 }, { 0, 0, S, 2 }, { 0, S, 0, 0 }, { S, S, 0, 2 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 }
    };
#undef S
    for (uint32_t i = 0; i < n; i += 4) {
        __m128 s[4], p[4], q[4], sign[4], d[4], t[4];
        uint32_t entry[4];
        for (uint32_t k = 0; k < 4; k++) {
            const uint32_t e = entry[k] = be_u32(l + 4 * (i + k)), at = (e & 0xFFF0u) + 0;
            if ((e >> 24) >= 0x60u || (e & 0x0F0F0000u)) return ODD_ARGUMENT(j);
            INSIDE(at, r.pose_room);
            s[k] = v4_load(r.pose + at);
            p[k] = v4_load_be(l + fixed + 16 * (i + k));
            q[k] = v4_load_be(l + fixed + 16 * (n + i + k));
            sign[k] = v4_load((const uint8_t*)ways[e >> 28]);
        }
        q4_turn(s); q4_turn(p); q4_turn(q);
        const __m128i way = _mm_setr_epi32((int)ways[entry[0] >> 28][3], (int)ways[entry[1] >> 28][3], (int)ways[entry[2] >> 28][3], (int)ways[entry[3] >> 28][3]);
        q4_turn(sign);
        for (int c = 0; c < 3; c++) { p[c] = _mm_xor_ps(p[c], v4_sign()); q[c] = _mm_xor_ps(q[c], v4_sign()); }
        q4_mul(p, s, t);
        q4_mul(t, q, d);
        const __m128 one = _mm_castsi128_ps(_mm_slli_epi32(way, 31)), two = _mm_castsi128_ps(_mm_slli_epi32(way, 30));   /* the way is 1; it is 2 */
        const __m128 x = d[0], y = d[1], z = d[2], w = d[3], twice = v4_all(2.0f);
        const __m128 a = _mm_mul_ps(twice, v4_madd(_mm_xor_ps(sign[1], z), x, _mm_mul_ps(y, w)));
        const __m128 b = _mm_mul_ps(twice, v4_madd(_mm_xor_ps(sign[2], x), y, _mm_mul_ps(z, w)));
        const __m128 c = _mm_mul_ps(twice, v4_madd(_mm_xor_ps(sign[0], y), z, _mm_mul_ps(w, x)));
        const __m128 xx = _mm_mul_ps(x, x), yy = _mm_mul_ps(y, y), zz = _mm_mul_ps(z, z), ww = _mm_mul_ps(w, w);
        const __m128 dz = _mm_sub_ps(_mm_add_ps(zz, ww), _mm_add_ps(xx, yy)), dy = _mm_sub_ps(_mm_add_ps(yy, ww), _mm_add_ps(xx, zz));
        const __m128 dx = _mm_sub_ps(_mm_add_ps(xx, ww), _mm_add_ps(yy, zz));
        const __m128 side = v4_arc_sine(_mm_blendv_ps(_mm_blendv_ps(a, c, one), b, two));
        const __m128 turn = v4_angle(_mm_blendv_ps(c, a, one), _mm_blendv_ps(dz, dy, two));
        const __m128 last = v4_angle(_mm_blendv_ps(b, a, two), _mm_blendv_ps(dx, dy, one));
        /* Only the angles an entry keeps have a place, one behind the other; the next entry's begins right behind them */
        float by[3][4];
        _mm_storeu_ps(by[0], _mm_blendv_ps(turn, side, one));
        _mm_storeu_ps(by[1], _mm_blendv_ps(_mm_blendv_ps(side, turn, one), last, two));
        _mm_storeu_ps(by[2], _mm_blendv_ps(last, side, two));
        for (uint32_t k = 0; k < 4; k++) {
            uint32_t to = be_u16(l + outs + 2 * (i + k)) & ~15u;
            const uint32_t keep = entry[k] >> 20 & 7u;
            INSIDE(to + 32, r.values_room);
            touch(j, r.values_at + to, 48);
            for (uint32_t c = 0; c < 3; c++) if (keep & 4u >> c) { v4_store(r.values + to, v4_all(by[c][k])); to += 16; }
        }
    }
    return 1;
}

/* ---- values -> joints ----------------------------------------------------------------------------------------------- */
/* Three values in a row, or fewer: which of a quadword's numbers are values, and which come from the defaults. Bit 2: x is one, bit
 * 1: y, bit 0: z, but counted the other way (0 = all three are values). */
ANIM_INLINE __m128 values_or(const uint8_t* values, __m128 normal, uint32_t which)
{
    static const uint8_t from[8][3] = { { 0, 1, 2 }, { 0, 1, 6 }, { 0, 5, 1 }, { 0, 5, 6 }, { 4, 0, 1 }, { 4, 0, 6 }, { 4, 5, 0 }, { 4, 5, 6 } };
    float f[8];
    for (int i = 0; i < 3; i++) memcpy(&f[i], values + 16 * i, 4);
    _mm_storeu_ps(&f[4], normal);
    return _mm_setr_ps(f[from[which][0]], f[from[which][1]], f[from[which][2]], f[7]);
}
/* 2D: positions and scales of joints. */
static int cmd_values_to_places(job* j)
{
    const uint32_t n = (j->h[0] + 1) & ~1u, list = address(j, 2);
    rig r;
    if (!aligned(j->h[1] | j->h[2]) || n == 0) return ODD_ARGUMENT(j);
    const uint32_t defaults = list + 8 * n;
    const uint8_t* const l = list_at(j, list, 8 * n);
    if (!rig_of(j, address(j, 1), &r)) return 0;
    if (!l) return NOT_THERE(j, list);
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t a = be_u32(l + 8 * i), b = be_u32(l + 8 * i + 4), from = a & 0xFFF0u, to = b >> 14 & 0x3FFF0u, which = a >> 20;
        const uint8_t* const normal = list_at(j, defaults + (b & 0xFFF0u), 16);
        if (which > 7) return ODD_ARGUMENT(j);
        INSIDE(from + 32, r.values_room);
        INSIDE(to, r.pose_room);
        if (!normal) return NOT_THERE(j, defaults);
        v4_store(r.pose + to, values_or(r.values + from, v4_load_be(normal), which));
    }
    return 1;
}

/* 2C: rotations of joints from three angles, between two fixed rotations; the one of the two with w >= 0. */
static int cmd_values_to_turns(job* j)
{
    const uint32_t n = j->h[0], list = address(j, 2);
    rig r;
    if (!aligned(j->h[1] | j->h[2]) || n == 0 || (n & 3u)) return ODD_ARGUMENT(j);
    const uint8_t* const l = list_at(j, list, 40 * n);
    if (!rig_of(j, address(j, 1), &r)) return 0;
    if (!l) return NOT_THERE(j, list);
#define S 0x80000000u
    static const uint32_t ways[8][4] = { { 0, S, S, 0 }, { 0, S, 0, S }, { S, 0, 0, S }, { S, S, 0, 0 }, { S, 0, S, 0 }, { 0, 0, S, S } };
#undef S
    for (uint32_t i = 0; i < n; i += 4) {
        __m128 v[4], p[4], q[4], sign[4], s[3], c[3], t[4], o[4];
        for (uint32_t k = 0; k < 4; k++) {
            const uint32_t a = be_u32(l + 4 * (i + k)), b = be_u32(l + 4 * (n + i + k)), from = a & 0xFFF0u;
            const uint8_t* const normal = list_at(j, list + 40 * n + (b & 0xFFF0u), 16);
            if (a >> 28 > 5 || (a >> 16 & 0xFFu) > 0x7Fu) return ODD_ARGUMENT(j);
            INSIDE(from + 32, r.values_room);
            INSIDE(b >> 16 & ~15u, r.pose_room);
            if (!normal) return NOT_THERE(j, list);
            v[k] = values_or(r.values + from, v4_load_be(normal), a >> 20 & 7u);
            sign[k] = v4_load((const uint8_t*)ways[a >> 28]);
            p[k] = v4_load_be(l + 8 * n + 16 * (i + k));
            q[k] = v4_load_be(l + 24 * n + 16 * (i + k));
        }
        q4_turn(v); q4_turn(sign); q4_turn(p); q4_turn(q);
        for (int a = 0; a < 3; a++) {                       /* sine and cosine of half the angle, brought to -pi/2 .. pi/2 */
            const __m128 half = _mm_mul_ps(v[a], v4_all(0.5f)), turns = _mm_round_ps(_mm_mul_ps(v[a], v4_all(0.159154937f)), _MM_FROUND_TO_NEAREST_INT | _MM_FROUND_NO_EXC);
            const __m128 h = v4_nmadd(turns, v4_all(3.14159274f), half);
            s[a] = v4_sine(h);
            c[a] = v4_sine(_mm_sub_ps(v4_all(1.57079637f), v4_abs(h)));
        }
        const __m128 cc = _mm_mul_ps(c[1], c[0]), ss = _mm_mul_ps(s[1], s[0]), sc = _mm_mul_ps(s[1], c[0]), cs = _mm_mul_ps(c[1], s[0]);
        const __m128 turn[4] = {
            v4_madd(c[2], cs, _mm_xor_ps(sign[0], _mm_mul_ps(sc, s[2]))),
            v4_madd(c[2], sc, _mm_xor_ps(sign[1], _mm_mul_ps(cs, s[2]))),
            v4_madd(cc, s[2], _mm_xor_ps(sign[2], _mm_mul_ps(ss, c[2]))),
            v4_madd(c[2], cc, _mm_xor_ps(sign[3], _mm_mul_ps(s[2], ss)))
        };
        q4_mul(p, turn, t);
        q4_mul(t, q, o);
        const __m128 flip = _mm_and_ps(o[3], v4_sign());
        for (int k = 0; k < 4; k++) o[k] = _mm_xor_ps(o[k], flip);
        q4_turn(o);
        for (uint32_t k = 0; k < 4; k++) v4_store(r.pose + (be_u16(l + 4 * (n + i + k)) & ~15u), o[k]);
    }
    return 1;
}

/* ---- joints that follow others -------------------------------------------------------------------------------------- */
typedef struct { __m128 row[3], scale; } matrix;
ANIM_INLINE matrix matrix_at(const uint8_t* m) { return (matrix){ { v4_load(m), v4_load(m + 16), v4_load(m + 32) }, v4_load(m + 48) }; }
/* p (its w counts as 1) through the matrix, scaled in the joint's own axes; w = 1 */
ANIM_INLINE __m128 matrix_point(const matrix* m, __m128 p)
{
    const __m128 one = v4_all(1.0f), v = v4_w(_mm_mul_ps(p, m->scale), one);
    __m128 r[4] = { _mm_mul_ps(m->row[0], v), _mm_mul_ps(m->row[1], v), _mm_mul_ps(m->row[2], v), _mm_setr_ps(0.0f, 0.0f, 0.0f, 1.0f) };
    q4_turn(r);
    return _mm_add_ps(_mm_add_ps(r[0], r[1]), _mm_add_ps(r[2], r[3]));
}
ANIM_INLINE __m128 cross(__m128 a, __m128 b)
{
    const __m128 ay = _mm_shuffle_ps(a, a, _MM_SHUFFLE(3, 0, 2, 1)), by = _mm_shuffle_ps(b, b, _MM_SHUFFLE(3, 0, 2, 1));
    const __m128 c = v4_msub(a, by, _mm_mul_ps(ay, b));
    return _mm_shuffle_ps(c, c, _MM_SHUFFLE(3, 0, 2, 1));
}
ANIM_INLINE __m128 dot3(__m128 a, __m128 b) { return _mm_dp_ps(a, b, 0x7F); }
/* The columns of the matrix with its scale: v = their crosses, so that dot(v[i], p) / det is the inverse */
ANIM_INLINE void matrix_columns(const matrix* m, __m128 c[3])
{
    const __m128 s = v4_w(m->scale, _mm_setzero_ps());
    __m128 r[4] = { _mm_mul_ps(m->row[0], s), _mm_mul_ps(m->row[1], s), _mm_mul_ps(m->row[2], s), _mm_setzero_ps() };
    q4_turn(r);
    for (int i = 0; i < 3; i++) c[i] = r[i];
}

/* 33: positions of joints: sums of points that are fixed to other joints, by weight. Then two more steps: the sums are divided by
 * their weights, and go into the space of the joint's parent. */
static int cmd_follow_places(job* j)
{
    const uint32_t n = (j->h[0] + 3) & ~3u, list = address(j, 2);
    rig r;
    if (!aligned(j->h[1] | j->h[2]) || n == 0) return ODD_ARGUMENT(j);
    const uint8_t *const l = list_at(j, list, 20 * n + 16);
    if (!rig_of(j, address(j, 1), &r)) return 0;
    if (!l) return NOT_THERE(j, list);
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t e = be_u32(l + 4 * i), from = e >> 16 & ~15u, to = e & 0xFFF0u;
        INSIDE(from + 48, r.matrices_room);
        INSIDE(to, r.pose_room);
        const __m128 p = v4_load_be(l + 4 * n + 16 * i);
        const matrix m = matrix_at(r.matrices + from);
        const __m128 before = e & 1u ? _mm_setzero_ps() : v4_load(r.pose + to);
        v4_store(r.pose + to, v4_madd(matrix_point(&m, p), V4_LANE(p, 3), before));
    }
    const uint32_t means = be_u32(l + 20 * n), second = be_u32(l + 20 * n + 4), inward = be_u32(l + 20 * n + 8);
    if (means > 0x8000u || inward > 0x4000u) return ODD_ARGUMENT(j);
    if (means) {
        const uint8_t* const o = list_at(j, list + 20 * n + 16, 2 * means);
        if (!o) return NOT_THERE(j, list);
        for (uint32_t i = 0; i < means; i++) {
            const uint32_t at = be_u16(o + 2 * i) & ~15u;
            INSIDE(at, r.pose_room);
            const __m128 p = v4_load(r.pose + at);
            v4_store(r.pose + at, _mm_mul_ps(p, v4_inverse(V4_LANE(p, 3))));
        }
    }
    if (inward) {
        const uint8_t* const o = list_at(j, list + 20 * n + second, 4 * inward);
        if (!o) return NOT_THERE(j, list);
        for (uint32_t i = 0; i < inward; i += 4) {          /* fours again: the copies at the end must not go inward once more */
            const uint32_t some = inward - i < 4 ? inward - i : 4;
            __m128 out[4];
            for (uint32_t k = 0; k < some; k++) {
                const uint32_t from = be_u16(o + 4 * (i + k)) & ~15u, at = be_u16(o + 4 * (i + k) + 2) & ~15u;
                INSIDE(from + 48, r.matrices_room);
                INSIDE(at, r.pose_room);
                const matrix m = matrix_at(r.matrices + from);
                const __m128 p = v4_load(r.pose + at), place = _mm_mul_ps(p, v4_inverse(V4_LANE(p, 3)));
                const __m128 origin = _mm_shuffle_ps(_mm_unpackhi_ps(m.row[0], m.row[1]), m.row[2], _MM_SHUFFLE(3, 3, 3, 2));
                __m128 c[3];
                matrix_columns(&m, c);
                const __m128 d = _mm_sub_ps(place, origin), yz = cross(c[1], c[2]), g = v4_inverse(dot3(c[0], yz));
                const __m128 x = dot3(d, yz), y = dot3(d, cross(c[2], c[0])), z = dot3(d, cross(c[0], c[1]));
                out[k] = v4_w(_mm_mul_ps(_mm_movelh_ps(_mm_unpacklo_ps(x, y), z), g), v4_all(1.0f));
            }
            for (uint32_t k = 0; k < some; k++) v4_store(r.pose + (be_u16(o + 4 * (i + k) + 2) & ~15u), out[k]);
        }
    }
    return 1;
}

/* The rotation of the matrix with these three columns (each of length 1, at right angles) */
static __m128 turn_of(const __m128 c[3])
{
    float m[3][4], q[4];
    for (int i = 0; i < 3; i++) _mm_storeu_ps(m[i], c[i]);      /* m[column][row] */
    const float trace = m[0][0] + m[1][1] + m[2][2];
    if (trace >= 0.0f) {
        q[0] = m[1][2] - m[2][1]; q[1] = m[2][0] - m[0][2]; q[2] = m[0][1] - m[1][0]; q[3] = 1.0f + trace;
    } else {
        const int x = m[0][0] > m[1][1] && m[0][0] > m[2][2] ? 0 : m[1][1] > m[2][2] ? 1 : 2, y = (x + 1) % 3, z = (x + 2) % 3;
        q[x] = 1.0f + m[x][x] - m[y][y] - m[z][z];
        q[y] = m[x][y] + m[y][x];
        q[z] = m[z][x] + m[x][z];
        q[3] = m[y][z] - m[z][y];
    }
    const __m128 v = _mm_loadu_ps(q);
    return _mm_mul_ps(v, v4_inverse_root(_mm_dp_ps(v, v, 0xFF)));
}
/* 34: rotations of joints: sums of other joints' rotations, seen from the joint's parent, by weight; then brought to length 1 and
 * turned by a fixed one. */
static int cmd_follow_turns(job* j)
{
    const uint32_t n = (j->h[0] + 3) & ~3u, list = address(j, 2);
    rig r;
    if (!aligned(j->h[1] | j->h[2]) || n == 0) return ODD_ARGUMENT(j);
    const uint8_t *const l = list_at(j, list, 28 * n + 16);
    if (!rig_of(j, address(j, 1), &r)) return 0;
    if (!l) return NOT_THERE(j, list);
    for (uint32_t g = 0; g < n; g += 4) {
        __m128 q[4], s[4], e[4], had[4], a[4], t[4];
        uint8_t* to[4];
        for (uint32_t k = 0; k < 4; k++) {
            const uint8_t* const p = l + 8 * (g + k);
            const uint32_t from = be_u16(p) & ~15u, parent = be_u16(p + 2) & ~15u, own = be_u16(p + 4) & ~15u, target = be_u16(p + 6);
            INSIDE(from + 48, r.matrices_room);
            INSIDE(parent + 48, r.matrices_room);
            INSIDE(own, r.pose_room);
            INSIDE(target & ~15u, r.pose_room);
            const matrix m = matrix_at(r.matrices + parent), o = matrix_at(r.matrices + from);
            /* the first two axes of the joint in the parent's space (as long as it comes), a third at right angles to both */
            __m128 c[3], axis[3], in[4] = { o.row[0], o.row[1], o.row[2], _mm_setzero_ps() };
            matrix_columns(&m, c);
            q4_turn(in);
            const __m128 yz = cross(c[1], c[2]), zx = cross(c[2], c[0]), xy = cross(c[0], c[1]);
            for (int i = 0; i < 2; i++) axis[i] = _mm_movelh_ps(_mm_unpacklo_ps(dot3(in[i], yz), dot3(in[i], zx)), _mm_move_ss(_mm_setzero_ps(), dot3(in[i], xy)));
            axis[2] = cross(axis[0], axis[1]);
            axis[1] = cross(axis[2], axis[0]);
            for (int i = 0; i < 3; i++) axis[i] = _mm_mul_ps(axis[i], v4_inverse_root(dot3(axis[i], axis[i])));
            q[k] = turn_of(axis);
            s[k] = v4_load(r.pose + own);
            to[k] = r.pose + (target & ~15u);
            had[k] = target & 1u ? _mm_setzero_ps() : v4_load(to[k]);
            e[k] = v4_load_be(l + 8 * n + 16 * (g + k));    /* x of the four, y, z, w */
        }
        q4_turn(q); q4_turn(s); q4_turn(had);
        q4_mul(s, e, a);
        q4_mul(q, a, t);
        const __m128 w = _mm_xor_ps(v4_load_be(l + 24 * n + 4 * g), _mm_and_ps(q4_dot(had, t), v4_sign()));
        for (int k = 0; k < 4; k++) t[k] = v4_madd(t[k], w, had[k]);
        q4_turn(t);
        for (int k = 0; k < 4; k++) v4_store(to[k], t[k]);
    }
    const uint32_t groups = be_u32(l + 28 * n) & 0xFFFFu, more = list + 28 * n + 16, turns = ((groups + 1) & ~1u) * 8;
    if (!groups) return 1;
    const uint8_t* const o = list_at(j, more, turns + 64 * groups);
    if (!o) return NOT_THERE(j, more);
    for (uint32_t g = 0; g < groups; g++) {
        __m128 p[4], f[4], t[4];
        uint8_t* at[4];
        for (uint32_t k = 0; k < 4; k++) {
            const uint32_t to = be_u16(o + 8 * g + 2 * k) & ~15u;
            INSIDE(to, r.pose_room);
            at[k] = r.pose + to;
            p[k] = v4_load(at[k]);
            f[k] = v4_load_be(o + turns + 64 * g + 16 * k);
        }
        q4_turn(p);
        q4_unit(p);
        q4_mul(p, f, t);
        q4_turn(t);
        for (int k = 0; k < 4; k++) v4_store(at[k], t[k]);
    }
    return 1;
}

/* ---- matrices ------------------------------------------------------------------------------------------------------- */
/* The joints of a chain whose matrix is not made of ordinary numbers, once more, one at a time. It happens: characters have joints that a
 * job works out but nobody has written, and nobody reads (what hangs as a chain, props that are not there). Whatever was in the memory
 * before goes in then. On the PS3 that gave some number, here it may be infinite or none at all, and that must not get into
 * the game's memory. A joint like that is where its parent is, not turned, not scaled. */
ANIM_INLINE int all_usable(__m128 v, int lanes) { return (_mm_movemask_ps(_mm_cmplt_ps(v4_abs(v), v4_all(1e15f))) & lanes) == lanes; }
ANIM_COLD void mend_chain(const uint8_t* l, uint32_t groups, const uint8_t* pose, uint8_t* mats)
{
    static int told;
    for (uint32_t i = 0; i < 4 * groups; i++) {
        const uint32_t entry = be_u32(l + 4 * i), own = entry >> 20, above = entry >> 4 & 0xFFFu;
        uint8_t *const to = mats + 64 * own, *const parent = mats + 64 * above;
        if (own == 0) continue;
        if (!all_usable(v4_load(to + 48), 7)) v4_store(to + 48, v4_all(1.0f));
        if (all_usable(v4_load(to), 15) && all_usable(v4_load(to + 16), 15) && all_usable(v4_load(to + 32), 15)) continue;
        const uint8_t* const at = pose + JOINT * own;
        __m128 q[4], t[4], s[3], ps[3], p[3][4], o[3][4];
        int good = all_usable(v4_load(at + 16), 15) && all_usable(v4_load(at + 32), 7);
        for (int k = 0; k < 4; k++) { q[k] = _mm_load1_ps((const float*)(const void*)(at + 16) + k); t[k] = _mm_load1_ps((const float*)(const void*)(at + 32) + k); }
        for (int k = 0; k < 3; k++) {
            ps[k] = _mm_load1_ps((const float*)(const void*)(parent + 48) + k);
            s[k] = entry & 1u ? v4_all(1.0f) : ps[k];
            for (int e = 0; e < 4; e++) p[k][e] = _mm_load1_ps((const float*)(const void*)(parent + 16 * k) + e);
        }
        if (good) {
            pc_under_parent(q, t, s, ps, (const __m128 (*)[4])p, o, 0, 0);
            for (int k = 0; k < 3; k++) {
                _MM_TRANSPOSE4_PS(o[k][0], o[k][1], o[k][2], o[k][3]);
                good &= all_usable(o[k][0], 15);
            }
        }
        for (int k = 0; k < 3; k++) v4_store(to + 16 * k, good ? o[k][0] : v4_load(parent + 16 * k));
        if (!good && !__atomic_exchange_n(&told, 1, __ATOMIC_RELAXED))
            fprintf(stderr, "[animation] joint %u has no usable numbers in its pose (as a rule nobody wrote it and nobody reads it): it stays where joint %u is; told once\n",
                    own, above);
    }
}

/* 28: the joint chain. Groups of four joints that do not depend on each other; a word names the joint, its parent, and whether the
 * parent's scale stays out of the joint's axes. Matrix 0 is the character itself. A matrix = three rows and the joint's scale.
 * l = the command's list, or what is left of it (anim_ahead.h). */
static int chain_of(job* j, const uint8_t* l, uint32_t groups)
{
    const uint32_t block = address(j, 1);
    rig r;
    if (!rig_of(j, block, &r)) return 0;
    if (r.pose_room < JOINT || r.matrices_room < 64) return NOT_THERE(j, block);
    const uint8_t* const pose = r.pose - JOINT;             /* entry 0 = the character itself, in front of the first joint */
    uint8_t* const mats = r.matrices;
    /* the largest number a joint may have here */
    const uint32_t most = r.pose_room / JOINT < r.matrices_room / 64 - 1 ? r.pose_room / JOINT : r.matrices_room / 64 - 1;
    const __m128i limit = _mm_set1_epi32((int)(most < 0xFFFu ? most : 0xFFFu));
    __m128i highest = _mm_setzero_si128();
    if (j->lates) {
        for (uint32_t g = 0; g < groups; g++) highest = _mm_max_epi32(highest, _mm_srli_epi32(v4_words_be(l + 16 * g), 20));
        highest = _mm_max_epi32(highest, _mm_shuffle_epi32(highest, _MM_SHUFFLE(1, 0, 3, 2)));
        highest = _mm_max_epi32(highest, _mm_shuffle_epi32(highest, _MM_SHUFFLE(2, 3, 0, 1)));
        touch(j, work_u32(j, block + 0x10), 64u * ((uint32_t)_mm_cvtsi128_si32(highest) + 1));
    }
    const __m128 one = v4_all(1.0f), size = _mm_castsi128_ps(_mm_setr_epi32(0x7FFFFFFF, 0x7FFFFFFF, 0x7FFFFFFF, 0));
    v4_store(mats, _mm_setr_ps(1.0f, 0.0f, 0.0f, 0.0f));
    v4_store(mats + 0x10, _mm_setr_ps(0.0f, 1.0f, 0.0f, 0.0f));
    v4_store(mats + 0x20, _mm_setr_ps(0.0f, 0.0f, 1.0f, 0.0f));
    v4_store(mats + 0x30, one);
    __m128 sum = _mm_setzero_ps();
    for (uint32_t g = 0; g < groups; g++, l += 16) {
        const __m128i entry = v4_words_be(l), joint = _mm_srli_epi32(entry, 20), above = _mm_and_si128(_mm_srli_epi32(entry, 4), _mm_set1_epi32(0xFFF));
        const __m128i over = _mm_or_si128(_mm_cmpgt_epi32(joint, limit), _mm_cmpgt_epi32(above, limit));
        if (__builtin_expect(!_mm_testz_si128(over, over), 0)) return NOT_THERE(j, g);
        uint32_t own[4], up[4];
        _mm_storeu_si128((__m128i*)(void*)own, joint);
        _mm_storeu_si128((__m128i*)(void*)up, above);
        __m128 scale[4], q[4], t[4], p[4][4], o[3][4];
        for (int i = 0; i < 4; i++) {
            const uint8_t *const at = pose + JOINT * own[i], *const parent = mats + 64 * up[i];
            scale[i] = v4_load(at);
            q[i] = v4_load(at + 16);
            t[i] = v4_load(at + 32);
            for (int k = 0; k < 4; k++) p[k][i] = v4_load(parent + 16 * k);
        }
        q4_turn(q);
        q4_turn(t);
        for (int k = 0; k < 4; k++) q4_turn(p[k]);
        const __m128 out = _mm_castsi128_ps(_mm_slli_epi32(entry, 31));
        const __m128 s[3] = { _mm_blendv_ps(p[3][0], one, out), _mm_blendv_ps(p[3][1], one, out), _mm_blendv_ps(p[3][2], one, out) };
        pc_under_parent(q, t, s, p[3], (const __m128 (*)[4])p, o, 0, 0);
        for (int k = 0; k < 3; k++) {
            sum = _mm_add_ps(sum, _mm_add_ps(_mm_add_ps(v4_abs(o[k][0]), v4_abs(o[k][1])), _mm_add_ps(v4_abs(o[k][2]), v4_abs(o[k][3]))));
            q4_turn(o[k]);
        }
        for (int i = 0; i < 4; i++) {
            uint8_t* const to = mats + 64 * own[i];
            v4_store(to, o[0][i]);
            v4_store(to + 16, o[1][i]);
            v4_store(to + 32, o[2][i]);
            v4_store(to + 48, scale[i]);
            sum = _mm_add_ps(sum, _mm_and_ps(scale[i], size));
        }
    }
    /* A number that is none stays one in every sum, and one that is too large makes the sum too large. So whether a joint is mended does not
     * depend on which others are worked out with it. */
    if (__builtin_expect(!all_usable(sum, 15), 0)) mend_chain(l - 16 * groups, groups, pose, mats);
    return 1;
}
static int cmd_chain(job* j)
{
    const uint32_t groups = j->h[0], list = address(j, 2);
    if (!aligned(j->h[1] | j->h[2]) || groups == 0) return ODD_ARGUMENT(j);
    const uint8_t* const l = list_at(j, list, 16 * groups);
    return l ? chain_of(j, l, groups) : NOT_THERE(j, list);
}

/* 37, 38, 39: the matrices of `count` joints with their scale, for 38 and 39 times the matrix that takes a vertex into the joint's
 * space, seen through the view: as four columns, 39 as three rows. */
enum { PLACE_JOINT, PLACE_BOUND, PLACE_ROWS };
ANIM_INLINE int place_all(job* j, const int kind)
{
    const uint32_t count = j->h[0], next = kind == PLACE_JOINT ? 2 : 3, bind_at = address(j, 2), size = kind == PLACE_ROWS ? 48 : 64;
    if (count == 0 || count > 0x1000u || !aligned(j->h[1] | j->h[2] | j->h[3] | (kind == PLACE_JOINT ? 0 : j->h[4]))) return ODD_ARGUMENT(j);
    const uint32_t mats = address(j, 1), view_at = address(j, next), out = address(j, next + 1);
    bytes_in view, bind = { 0, _mm_setzero_si128() };
    bytes_out to;
    if (!in_work(j, mats, 64 * count)) return NOT_THERE(j, mats);
    touch(j, mats, 64 * count);
    if (!bytes_at(j, view_at, 48, &view) || (kind != PLACE_JOINT && !bytes_at(j, bind_at, 48 * count, &bind))) return NOT_THERE(j, view_at);
    if (!bytes_to(j, out, size * count, &to) || (out < mats + 64 * count && mats < out + size * count)) return NOT_THERE(j, out);
    const __m128 rows[3] = { quad_in(&view, 0), quad_in(&view, 16), quad_in(&view, 32) };
    __m128 column[4];
    pc_columns(rows, column, 0, 0);
    const uint8_t* m = work_ptr(j, mats);
    for (uint32_t i = 0; i < count; i++, m += 64) {
        const __m128 mat[4] = { v4_load(m), v4_load(m + 16), v4_load(m + 32), v4_load(m + 48) };
        __m128 b[3], r[4];
        if (kind != PLACE_JOINT) for (uint32_t k = 0; k < 3; k++) b[k] = quad_in(&bind, 48 * i + 16 * k);
        pc_place(mat, kind == PLACE_JOINT ? 0 : b, column, r, 0, 0);
        if (kind == PLACE_ROWS) q4_turn(r);
        for (uint32_t k = 0; k < size / 16; k++) quad_out(&to, size * i + 16 * k, r[k]);
    }
    return 1;
}
static int cmd_place(job* j) { return place_all(j, PLACE_JOINT); }
static int cmd_place_bound(job* j) { return place_all(j, PLACE_BOUND); }
static int cmd_place_rows(job* j) { return place_all(j, PLACE_ROWS); }

/* 3B: joints of a pose, each by itself, as four columns. */
static int cmd_joint_columns(job* j)
{
    const uint32_t count = j->h[0], list = address(j, 1), pose = address(j, 2), out = address(j, 3);
    const int all = j->h[1] == 0xFFFFu;
    bytes_out to;
    if (count == 0 || count > 0x1000u || !aligned((all ? 0 : j->h[1]) | j->h[2] | j->h[3])) return ODD_ARGUMENT(j);
    const uint8_t* const l = all ? 0 : list_at(j, list, 2 * count);
    if (!all && !l) return NOT_THERE(j, list);
    if (!bytes_to(j, out, 64 * count, &to)) return NOT_THERE(j, out);
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t at = pose + JOINT * (all ? i : be_u16(l + 2 * i));
        if (!in_work(j, at, JOINT)) return NOT_THERE(j, at);
        touch(j, at, JOINT);
        const uint8_t* const p = work_ptr(j, at);
        const __m128 one = v4_all(1.0f), zero = _mm_setzero_ps(), s = v4_load(p), q = v4_load(p + 16), t = v4_load(p + 32), q2 = _mm_add_ps(q, q);
        /* yzx and zxy of the products */
        const __m128 a = _mm_mul_ps(q, q2), b = _mm_mul_ps(q, _mm_shuffle_ps(q2, q2, _MM_SHUFFLE(3, 0, 2, 1))), c = _mm_mul_ps(V4_LANE(q, 3), q2);
        float aa[4], bb[4], cc[4];                          /* xx yy zz; xy yz zx; wx wy wz, all twice */
        _mm_storeu_ps(aa, a); _mm_storeu_ps(bb, b); _mm_storeu_ps(cc, c);
        const __m128 x = _mm_setr_ps(1.0f - (aa[1] + aa[2]), bb[0] + cc[2], bb[2] - cc[1], 0.0f);
        const __m128 y = _mm_setr_ps(bb[0] - cc[2], 1.0f - (aa[0] + aa[2]), bb[1] + cc[0], 0.0f);
        const __m128 z = _mm_setr_ps(bb[2] + cc[1], bb[1] - cc[0], 1.0f - (aa[0] + aa[1]), 0.0f);
        quad_out(&to, 64 * i, v4_w(_mm_mul_ps(x, V4_LANE(s, 0)), zero));
        quad_out(&to, 64 * i + 16, v4_w(_mm_mul_ps(y, V4_LANE(s, 1)), zero));
        quad_out(&to, 64 * i + 32, v4_w(_mm_mul_ps(z, V4_LANE(s, 2)), zero));
        quad_out(&to, 64 * i + 48, v4_w(t, one));
    }
    return 1;
}

#endif
