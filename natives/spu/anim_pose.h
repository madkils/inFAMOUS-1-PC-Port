/* anim_pose.h -- the animation job's commands that make a pose: the time in an animation, its joints, blends, mirrored poses.
 *
 * A pose from an animation is not worked out when the command says so but when somebody needs it (late_clip): a blend that takes
 * it at its full weight has it written straight into the other pose, one at weight 0 never happens, nor does a pose that is
 * covered completely by the next one. So every command says first which bytes of the work memory it reads or writes: touch(). */
#ifndef NATIVES_SPU_ANIM_POSE_H
#define NATIVES_SPU_ANIM_POSE_H

#include "anim_clip.h"

/* ---- poses nobody has needed yet ------------------------------------------------------------------------------------ */
ANIM_INLINE void late_drop(job* j, uint32_t i)
{
    j->lates--;
    for (; i < j->lates; i++) j->late[i] = j->late[i + 1];
}
static void late_make(job* j, uint32_t i)
{
    const late_clip* const l = &j->late[i];
    clip_pose(j, l->c, l->a, l->b, l->rest, l->unit, work_ptr(j, l->pose));
    late_drop(j, i);
}
ANIM_INLINE int late_of(const job* j, uint32_t pose)
{
    for (uint32_t i = 0; i < j->lates; i++) if (j->late[i].pose == pose) return (int)i;
    return -1;
}
/* [at, at + size) is going to be read or written; `but` = a pose that may stay as it is */
ANIM_INLINE void touch_but(job* j, uint32_t at, uint32_t size, uint32_t but)
{
    for (uint32_t i = 0; i < j->lates; )
        if (at < j->late[i].pose + j->late[i].c->end && j->late[i].pose < at + size && j->late[i].pose != but) late_make(j, i);
        else i++;
}
static inline void touch(job* j, uint32_t at, uint32_t size) { if (__builtin_expect(j->lates != 0, 0)) touch_but(j, at, size, 0); }
ANIM_INLINE void late_add(job* j, uint32_t pose, clip* c, const uint8_t* a, const uint8_t* b, __m128 rest, joints wanted, int unit)
{
    if (j->lates == MAX_LATE) late_make(j, 0);
    j->late[j->lates++] = (late_clip){ pose, c, a, b, rest, wanted, unit };
}
/* The poses a rig, a module or the joint chain works on: `at` is one of them, or a block of addresses that leads to them. */
static void touch_through(job* j, uint32_t at)
{
    if (!j->lates || !in_work(j, at, 4)) return;
    touch(j, at, JOINT * 2);
    for (uint32_t k = 0; k < 3 && j->lates && in_work(j, at + 16 * k, 4); k++) touch(j, work_u32(j, at + 16 * k), JOINT * 2);
}

/* ---- set-up --------------------------------------------------------------------------------------------------------- */
ANIM_INLINE void put_address(job* j, uint32_t at, uint32_t a) { v4_store(work_ptr(j, at), _mm_castsi128_ps(_mm_set1_epi32((int)a))); }

/* 1F: the work memory of a pose: a block of addresses (+0 the original's buffer, +10 the two frames, +20 the joints, +30 the loose
 * floats) and how far it is between the frames (+40), and which joints and floats it has. */
static int cmd_new_pose(job* j)
{
    if (!aligned(j->h[1] | j->h[2] | j->h[3] | j->h[4] | j->h[5] | j->h[6])) return ODD_ARGUMENT(j);
    const uint32_t count = j->h[0] >> 8, loose = j->h[0] & 0xFFu, masks = address(j, 1), pose = address(j, 2), floats = address(j, 3);
    const uint32_t source = address(j, 5), block = address(j, 6), pose_mask = pose + mask_of_pose(count), loose_mask = floats + ((4 * ((loose + 15) & 255u)) & ~15u);
    touch(j, block, 0x60);
    if (count) touch(j, pose_mask, 16);
    if (loose) touch(j, loose_mask, 16);
    bytes_in m, s;
    if (!in_work(j, block, 0x60) || !bytes_at(j, source, 16, &s) || (count && !in_work(j, pose_mask, 16)) || (loose && !in_work(j, loose_mask, 16)))
        return NOT_THERE(j, block);
    const uint32_t weight = word_in(&s, 0), stream = address(j, 4) + word_in(&s, 4);
    put_address(j, block, block + 0x60);
    put_address(j, block + 0x10, stream);
    put_address(j, block + 0x20, pose);
    put_address(j, block + 0x30, floats);
    put_address(j, block + 0x40, weight);
    put_address(j, block + 0x50, block + 0x60 + 0x1100);
    if (count | loose) {                                    /* the mask of the joints comes first; without joints the floats' does */
        if (!bytes_at(j, masks, count && loose ? 32 : 16, &m)) return NOT_THERE(j, masks);
        const __m128 first = quad_in(&m, 0), second = count && loose ? quad_in(&m, 16) : first;
        if (loose) v4_store(work_ptr(j, loose_mask), second);
        if (count) v4_store(work_ptr(j, pose_mask), first);
    }
    const int old = late_of(j, pose);                       /* a new pose begins: what is needed of the one that was there */
    if (old >= 0) j->late[old].wanted = joints_and(j->late[old].wanted, count ? joints_load(work_ptr(j, pose_mask)) : joints_first(0));
    return 1;
}

/* 26: the block of addresses the matrix commands take: +0 a pose, +10 its matrices, +20 the values of the rig. */
static int cmd_new_matrices(job* j)
{
    if (!aligned(j->h[0] | j->h[1] | j->h[2] | j->h[3])) return ODD_ARGUMENT(j);
    const uint32_t to = address(j, 3);
    touch(j, to, 0x30);
    if (!in_work(j, to, 0x30)) return NOT_THERE(j, to);
    for (uint32_t i = 0; i < 3; i++) put_address(j, to + 16 * i, address(j, i));
    return 1;
}

ANIM_INLINE float float_of(uint32_t b) { float f; memcpy(&f, &b, 4); return f; }
ANIM_INLINE uint32_t bits_of(float f) { uint32_t b; memcpy(&b, &f, 4); return b; }

/* An animation that stores only some of its frames: which of them are there is told by a bit for each frame, and by a word for each
 * 128 of them { how many are stored before, how far back the last one is, how far on the next one }. */
static int stored_frame(job* j, uint32_t clip_at, uint32_t frames, uint32_t frame, int sizes, uint32_t* number, uint32_t* before, uint32_t* after, uint32_t* behind)
{
    const uint32_t index = clip_at + (sizes ? 16 : 32), rows = index + ((frames + 31) & ~31u) / 8, row = frame & ~127u;
    const uint8_t *bits = list_at(j, (index + (row >> 3)) & ~15u, 16), *w = list_at(j, rows + (row >> 5), 4);
    if (!bits || !w) return NOT_THERE(j, index);
    joints here = { { (uint64_t)be_u32(bits) << 32 | be_u32(bits + 4), (uint64_t)be_u32(bits + 8) << 32 | be_u32(bits + 12) } };
    const joints upto = joints_first((frame & 127u) + 1), done = joints_and(here, upto), later = joints_without(here, upto);
    *number = be_u16(w) - 1 + (uint32_t)__builtin_popcountll(done.m[0]) + (uint32_t)__builtin_popcountll(done.m[1]);
    *before = row + (joints_none(done) ? w[2] - 256u : done.m[1] ? 127u - (uint32_t)__builtin_ctzll(done.m[1]) : 63u - (uint32_t)__builtin_ctzll(done.m[0]));
    *after = row + (joints_none(later) ? w[3] + 128u : later.m[0] ? (uint32_t)__builtin_clzll(later.m[0]) : 64u + (uint32_t)__builtin_clzll(later.m[1]));
    *behind = rows + ((frames + 127) & ~127u) / 32;
    return 1;
}

/* 3C: a time -> the frame before it, how far it is to the one after it, and where the two lie in the game's memory: that goes into
 * the list the next batch is gathered by. */
static int cmd_key_frame(job* j)
{
    if (!aligned(j->h[1] | j->h[6])) return ODD_ARGUMENT(j);
    const uint32_t clip_at = address(j, 6), to = address(j, 1);
    const uint8_t* const head = list_at(j, clip_at, 0x20);
    if (!head) return NOT_THERE(j, clip_at);
    const uint32_t flags = be_u16(head), frames = be_u16(head + 2);
    const float t = float_of(word_arg(j, 2)), rate = float_of(be_u32(head + 4)), length = float_of(be_u32(head + 8));
    float at;
    if (flags & 1u) {                                       /* it repeats: rate = 1 / length */
        const float rounds = __builtin_fabsf(t * rate), part = rounds < 8388608.0f ? rounds - (float)(int32_t)rounds : 0.0f;
        at = word_arg(j, 2) >> 31 ? length - part * length : part * length;
    } else at = t > length ? length : word_arg(j, 2) >> 31 ? 0.0f : t;
    const uint32_t last = frames > 1 ? frames - 2 : 0, whole = at >= 1.0f ? at < 65536.0f ? (uint32_t)(int32_t)at : 65536u : 0;
    uint32_t frame = whole < last ? whole : last, ea, size, skip = 0;
    float rest = at - (float)frame;
    if (flags & 0x30u) {
        uint32_t number, before, after, sizes;
        if (!stored_frame(j, clip_at, frames, frame, (flags & 0x20u) != 0, &number, &before, &after, &sizes)) return 0;
        rest = at - (float)(int32_t)before;
        if (flags & 0x20u) {                                /* each has its own size */
            const uint8_t* const o = list_at(j, sizes + 4 * number, 8);
            if (!o) return NOT_THERE(j, sizes);
            ea = word_arg(j, 4) + be_u32(o);                /* its header has no address of its own */
            size = be_u32(o + 4) - be_u32(o);
        } else rest /= (float)(int32_t)(after - before);
        frame = number;
    }
    if (!(flags & 0x20u)) {
        const uint32_t stride = be_u16(head + 0x1C), from = frame * stride;
        if (stride >= 0x8000u || frame >= 0x8000u) return gives_up(j, "an animation too large", stride);
        skip = from & 15u;
        ea = be_u32(head + 0x18) + word_arg(j, 4) + (from & ~15u);
        size = ((from + 2 * stride + 15) & ~15u) - (from & ~15u);
    }
    touch(j, to, 16);
    if (!in_work(j, to, 16)) return NOT_THERE(j, to);
    if (j->patches == MAX_PATCHES) return gives_up(j, "too many animations", j->patches);
    j->patch[j->patches].at = j->base[3] + j->h[0];
    j->patch[j->patches++].value = ea;
    v4_store(work_ptr(j, to), _mm_castsi128_ps(_mm_setr_epi32((int)bits_of(rest), (int)skip, (int)size, 0)));
    return 1;
}

/* ---- the animations ------------------------------------------------------------------------------------------------- */
/* The commands from `ip` on that read an animation, all of them at once (anim_clip.h). *next = the command behind them. */
static int run_clip(job* j, uint32_t ip, uint32_t block_arg, uint32_t* next)
{
    clip* c;
    if (!clip_get(j, j->base[0], ip, &c)) return 0;
    *next = ip + c->commands;
    const uint32_t block = j->base[(block_arg >> 2) & 3] + (block_arg & 0xFFF0u);
    const char* why = 0;
    if (!in_work(j, block, 0x60)) why = "no block of a pose";
    const uint8_t *a = 0, *b = 0;
    __m128 rest = _mm_setzero_ps();
    if (!why && c->reach) {
        const uint32_t from = work_u32(j, block + 0x10), first = c->step < 0 ? from + (uint32_t)c->step : from;
        const uint32_t apart = (uint32_t)(c->step < 0 ? -c->step : c->step), need = c->reach + apart;
        uint32_t room = 0;
        rest = v4_load(work_ptr(j, block + 0x40));
        const uint8_t* p = first >= BATCH_AT ? j->mem.find(&j->mem, first, 1, 0, &room) : 0;
        if (p && room < need) {                             /* it ends with the frame, or lies in two pieces */
            const batch* const in = &j->batch_of[(first - BATCH_AT) / BATCH_SPAN];
            const uint32_t left = in->size - (first - BATCH_AT) % BATCH_SPAN, have = left < need ? left : need;
            p = 0;
            if (need > have + 15) why = "frames that are not there";        /* 15: what a load of 16 bytes reads too much */
            else if (j->spare_used + need + 16 > SPARE_ROOM) why = "frames that are too large";
            else {
                uint8_t* const copy = (uint8_t*)j->spare + j->spare_used;
                j->spare_used += (need + 31) & ~15u;
                memset(copy, 0, need);
                for (uint32_t done = 0; done < have; ) {
                    const uint8_t* const s = j->mem.find(&j->mem, first + done, 1, 0, &room);
                    if (!s) { why = "frames that are not there"; break; }
                    const uint32_t some = room < have - done ? room : have - done;
                    memcpy(copy + done, s, some);
                    done += some;
                }
                p = copy;
            }
        } else if (!p) why = "frames that are not there";
        a = p + (from - first);
        b = a + c->step;
    }
    if (!why && c->floats_end) {
        const uint32_t floats = work_u32(j, block + 0x30);
        if (!in_work(j, floats, c->floats_end)) why = "loose floats outside of the work memory";
        else {
            touch(j, floats, c->floats_end);
            clip_floats(c, a, b, rest, work_ptr(j, floats));
        }
    }
    if (!why && c->end) {
        const uint32_t pose = work_u32(j, block + 0x20);
        if ((pose & 15u) || !in_work(j, pose, c->end)) why = "a pose outside of the work memory";
        else {
            touch_but(j, pose, c->end, pose);
            const int old = late_of(j, pose);
            if (old >= 0) {                                 /* covered by the new one, or is some of it still wanted? */
                if (joints_within(joints_and(j->late[old].c->touched, j->late[old].wanted), c->whole)) late_drop(j, (uint32_t)old);
                else late_make(j, (uint32_t)old);
            }
            late_add(j, pose, c, a, b, rest, joints_first(128), 0);
            return 1;
        }
    }
    return why ? gives_up(j, why, ip) : 1;
}

/* ---- blending ------------------------------------------------------------------------------------------------------- */
/* How two poses become one: between them on the straight way or along the arc, b added to a, b's rotation after a's. */
enum { BLEND_STRAIGHT, BLEND_ARC, BLEND_ADD, BLEND_AFTER };

/* Four joints; w = a weight for each. */
ANIM_INLINE void blend4(const uint8_t* A, const uint8_t* B, uint8_t* to, const uint32_t at[4], uint32_t used, __m128 w, const int how)
{
    const __m128 one = v4_all(1.0f), weight[4] = { V4_LANE(w, 0), V4_LANE(w, 1), V4_LANE(w, 2), V4_LANE(w, 3) };
    __m128 a[4], b[4], q[4], s[4], t[4];
    for (int i = 0; i < 4; i++) {
        const __m128 sa = v4_load(A + at[i]), sb = v4_load(B + at[i]), ta = v4_load(A + at[i] + 32), tb = v4_load(B + at[i] + 32);
        a[i] = v4_load(A + at[i] + 16);
        b[i] = v4_load(B + at[i] + 16);
        if (how == BLEND_ADD) {
            s[i] = _mm_mul_ps(sa, v4_madd(weight[i], sb, _mm_sub_ps(one, weight[i])));
            t[i] = _mm_mul_ps(tb, sa);                      /* turned into a's axes below */
        } else {
            s[i] = pc_lerp(sa, sb, weight[i], 0, 0);
            t[i] = pc_lerp(ta, tb, weight[i], 0, 0);
        }
    }
    q4_turn(a);
    q4_turn(b);
    if (how == BLEND_STRAIGHT) pc_nlerp(a, b, w, q, 0, 0);
    if (how == BLEND_ARC) pc_slerp(a, b, w, CLIP_SQUARE, q, 0, 0);
    if (how == BLEND_AFTER) q4_mul(a, b, q);
    if (how == BLEND_ADD) {
        const __m128 zero = _mm_setzero_ps(), still[4] = { zero, zero, zero, one };
        __m128 part[4], p[4] = { t[0], t[1], t[2], t[3] };
        pc_slerp(still, b, w, CLIP_COSINE, part, 0, 0);
        q4_mul(a, part, q);
        q4_turn(p);
        const __m128 cx = v4_madd(p[0], a[3], v4_nmadd(a[2], p[1], _mm_mul_ps(a[1], p[2])));
        const __m128 cy = v4_madd(p[1], a[3], v4_nmadd(a[0], p[2], _mm_mul_ps(a[2], p[0])));
        const __m128 cz = v4_madd(p[2], a[3], v4_nmadd(a[1], p[0], _mm_mul_ps(a[0], p[1])));
        __m128 x = v4_nmadd(a[2], cy, _mm_mul_ps(a[1], cz)), y = v4_nmadd(a[0], cz, _mm_mul_ps(a[2], cx)), z = v4_nmadd(a[1], cx, _mm_mul_ps(a[0], cy));
        x = v4_madd(x, v4_all(2.0f), p[0]);
        y = v4_madd(y, v4_all(2.0f), p[1]);
        z = v4_madd(z, v4_all(2.0f), p[2]);
        __m128 r[4] = { x, y, z, zero };
        q4_turn(r);
        for (int i = 0; i < 4; i++) t[i] = v4_w(v4_madd(r[i], weight[i], v4_load(A + at[i] + 32)), one);
    }
    q4_turn(q);
    for (uint32_t i = 0; i < used; i++) {
        v4_store(to + at[i], s[i]);
        v4_store(to + at[i] + 16, q[i]);
        v4_store(to + at[i] + 32, t[i]);
    }
}
static void blend_all(const uint8_t* A, const uint8_t* B, uint8_t* to, const uint8_t* list, uint32_t n, __m128 w, const float* own, int how)
{
    for (uint32_t i = 0; i < n; i += 4) {
        const uint32_t used = n - i < 4 ? n - i : 4;
        uint32_t at[4];
        float each[4];
        for (uint32_t l = 0; l < 4; l++) {
            const uint32_t k = list[i + (l < used ? l : 0)];
            at[l] = JOINT * k;
            /* as in the original: by the place in the list, not by the joint; BLEND_AFTER gives the third of four the fourth's */
            if (own) each[l] = own[i + (l == 2 && how == BLEND_AFTER ? 3 : l)];
        }
        if (own) w = _mm_loadu_ps(each);
        switch (how) {
        case BLEND_STRAIGHT: blend4(A, B, to, at, used, w, BLEND_STRAIGHT); break;
        case BLEND_ARC: blend4(A, B, to, at, used, w, BLEND_ARC); break;
        case BLEND_ADD: blend4(A, B, to, at, used, w, BLEND_ADD); break;
        default: blend4(A, B, to, at, used, w, BLEND_AFTER); break;
        }
    }
}
ANIM_INLINE void copy_joints(uint8_t* to, const uint8_t* from, const uint8_t* list, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t at = JOINT * list[i];
        const __m128 s = v4_load(from + at), q = v4_load(from + at + 16), t = v4_load(from + at + 32);
        v4_store(to + at, s);
        v4_store(to + at + 16, q);
        v4_store(to + at + 32, t);
    }
}

/* A list of {number, weight} takes the place of the one weight for the joints (or floats) it names. */
static int own_weights(job* j, uint32_t count, float* own, float all)
{
    const uint32_t n = j->h[6], list = address(j, 7);
    if (!aligned(j->h[7])) return ODD_ARGUMENT(j);
    for (uint32_t i = 0; i < count; i++) own[i] = all;
    const uint8_t* const p = n ? list_at(j, list, 8 * n) : 0;
    if (n && !p) return NOT_THERE(j, list);
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t k = be_u32(p + 8 * i);
        if (k < count) own[k] = float_of(be_u32(p + 8 * i + 4));
    }
    return 1;
}

/* 22: two poses into one of them. Joints that both have are blended, those only one has are taken as they are. */
static int cmd_blend_poses(job* j)
{
    const uint32_t count = j->h[0] >> 8, flags = j->h[0] & 0xFFu, mode = (flags >> 2) & 7u, a = address(j, 1), b = address(j, 2);
    if (!aligned(j->h[1] | j->h[2]) || count == 0 || count > 128 || (flags & 0xE0u) || mode == 4 || mode == 5 || mode == 7) return ODD_ARGUMENT(j);
    const uint32_t mask_at = mask_of_pose(count), size = mask_at + 16;
    if (!in_work(j, a, size) || !in_work(j, b, size) || (a < b ? b - a : a - b) < size) return NOT_THERE(j, a);
    uint8_t *const A = work_ptr(j, a), *const B = work_ptr(j, b), *const to = flags & 1u ? B : A;
    const joints all = joints_first(count), in_a = joints_load(A + mask_at), in_b = joints_load(B + mask_at);
    const joints ma = joints_and(in_a, all), mb = joints_and(in_b, all);
    const float weight = float_of(word_arg(j, 3));

    if (!(flags & 3u) && mode <= BLEND_ARC) {               /* one weight for all, into a: the ends need no arithmetic */
        if (weight == 0.0f && joints_within(mb, ma)) {
            const int ia = late_of(j, a);
            if (ia >= 0 && mode == BLEND_STRAIGHT) j->late[ia].unit = 1;
            return 1;
        }
        const int ib = late_of(j, b);
        if (ib >= 0 && weight == 1.0f) {
            const late_clip l = j->late[ib];
            if (joints_within(mb, l.c->whole) && joints_within(joints_and(l.c->touched, all), mb) && l.c->end <= mask_at) {
                touch_but(j, a, size, a);                   /* others that lie here in part */
                const int ia = late_of(j, a);
                joints_store(A + mask_at, joints_or(in_a, in_b));
                if (joints_within(ma, mb)) {                /* it is all of the pose, and can wait on */
                    if (ia >= 0) late_drop(j, (uint32_t)ia);
                    late_add(j, a, l.c, l.a, l.b, l.rest, joints_first(128), l.unit | (mode == BLEND_STRAIGHT));
                } else {
                    if (ia >= 0) late_make(j, (uint32_t)ia);
                    clip_pose(j, l.c, l.a, l.b, l.rest, l.unit | (mode == BLEND_STRAIGHT), A);
                }
                return 1;
            }
        }
    }
    touch(j, a, size);
    touch(j, b, size);

    float own[128 + 4];
    if ((flags & 2u) && !own_weights(j, 128 + 4, own, weight)) return 0;
    const joints both = joints_and(ma, mb), with = mode == BLEND_ADD ? both : mb;       /* what is only in b is not added */
    joints blended = mode == 6 ? with : both, copied = joints_without(flags & 1u ? ma : with, blended);
    joints_store(to + mask_at, joints_or(in_a, mode == BLEND_ADD ? both : in_b));
    uint8_t list[128];
    if (mode == 6) {                                        /* joints a has not got: b is added to nothing */
        const uint32_t n = joints_list(joints_without(with, ma), list);
        for (uint32_t i = 0; i < n; i++) {
            v4_store(A + JOINT * list[i], v4_all(1.0f));
            v4_store(A + JOINT * list[i] + 16, _mm_setr_ps(0.0f, 0.0f, 0.0f, 1.0f));
            v4_store(A + JOINT * list[i] + 32, _mm_setr_ps(0.0f, 0.0f, 0.0f, 1.0f));
        }
    }
    if (!(flags & 2u) && mode == BLEND_ARC && (weight == 1.0f || weight == 0.0f)) {
        if ((weight == 1.0f) == !(flags & 1u)) copied = joints_or(copied, blended);     /* the other pose's joints as they are */
        blended = (joints){ { 0, 0 } };
    }
    copy_joints(to, flags & 1u ? A : B, list, joints_list(copied, list));
    blend_all(A, B, to, list, joints_list(blended, list), v4_all(weight), flags & 2u ? own : 0, mode == 6 ? BLEND_ADD : (int)mode);
    return 1;
}

/* 23: the same for loose floats. */
static int cmd_blend_floats(job* j)
{
    const uint32_t count = j->h[0] >> 8, flags = j->h[0] & 0xFFu, mode = (flags >> 2) & 7u, a = address(j, 1), b = address(j, 2);
    if (!aligned(j->h[1] | j->h[2]) || count == 0 || (flags & 0xE0u) || mode == 4 || mode == 5 || mode == 7) return ODD_ARGUMENT(j);
    const uint32_t mask_at = mask_of_floats(count), quads = (count + 3) / 4, size = mask_at + 16;
    if (!in_work(j, a, size) || !in_work(j, b, size) || (a < b ? b - a : a - b) < size) return NOT_THERE(j, a);
    touch(j, a, size);
    touch(j, b, size);
    uint8_t *const A = work_ptr(j, a), *const B = work_ptr(j, b), *const to = flags & 1u ? B : A;
    const joints ma = joints_load(A + mask_at), mb = joints_load(B + mask_at);
    const int add = (mode & 3u) == BLEND_ADD;
    const float weight = float_of(word_arg(j, 3));
    float own[256 + 8];
    if ((flags & 2u) && !own_weights(j, 256, own, weight)) return 0;
    joints_store(to + mask_at, joints_or(ma, mode == BLEND_ADD ? joints_and(ma, mb) : mb));

    const __m128i bit = _mm_setr_epi32(8, 4, 2, 1);
    const __m128 one = v4_all(1.0f);
    __m128 w = v4_all(weight), v = w;
    for (uint32_t i = 0; i < quads; i++) {
        const uint32_t shift = 60 - 4 * (i & 15u);
        const int na = i < 32 ? (int)(ma.m[i >> 4] >> shift & 15u) : 0, nb = i < 32 ? (int)(mb.m[i >> 4] >> shift & 15u) : 0;   /* 128 bits */
        const __m128 in_a = _mm_castsi128_ps(_mm_cmpeq_epi32(_mm_and_si128(_mm_set1_epi32(na), bit), bit));
        const __m128 in_b = _mm_castsi128_ps(_mm_cmpeq_epi32(_mm_and_si128(_mm_set1_epi32(nb), bit), bit));
        /* as in the original: its own weights run half as fast as its floats, and a's share follows the first of two quadwords */
        if (flags & 2u) { v = _mm_loadu_ps(own + 4 * (i / 2)); w = _mm_loadu_ps(own + 4 * (i / 2 + (i & 1u))); }
        const __m128 wa = add ? one : _mm_blendv_ps(one, _mm_sub_ps(one, v), in_b), wb = add ? w : _mm_blendv_ps(one, w, in_a);
        const __m128 va = _mm_mul_ps(_mm_and_ps(v4_load(A + 16 * i), in_a), wa);      /* one it has not got may be anything */
        v4_store(to + 16 * i, v4_madd(_mm_and_ps(v4_load(B + 16 * i), in_b), wb, va));
    }
    return 1;
}

/* ---- joints a pose has not got -------------------------------------------------------------------------------------- */
/* 24: they are taken from a list of defaults that begins with joint h0 >> 8. Which ones the pose has stays as it was. */
static int cmd_fill_joints(job* j)
{
    const uint32_t first = j->h[0] >> 8, count = j->h[0] & 0xFFu, defaults = address(j, 1) - JOINT * first, pose = address(j, 2);
    if (!aligned(j->h[1] | j->h[2]) || count > 128) return ODD_ARGUMENT(j);
    if (!in_work(j, pose, mask_of_pose(count) + 16)) return NOT_THERE(j, pose);
    uint8_t* const P = work_ptr(j, pose);
    uint8_t list[128];
    const uint32_t n = joints_list(joints_without(joints_first(count), joints_load(P + mask_of_pose(count))), list);
    if (!n) return 1;
    touch(j, pose, JOINT * count);
    const uint32_t from = defaults + JOINT * list[0];
    bytes_in d;
    if (!bytes_at(j, from, JOINT * (list[n - 1] - list[0] + 1u), &d)) return NOT_THERE(j, from);
    for (uint32_t i = 0; i < n; i++)
        for (uint32_t q = 0; q < JOINT; q += 16) v4_store(P + JOINT * list[i] + q, quad_in(&d, JOINT * (uint32_t)(list[i] - list[0]) + q));
    return 1;
}
/* 25: the same for loose floats. */
static int cmd_fill_floats(job* j)
{
    const uint32_t first = j->h[0] >> 8, count = j->h[0] & 0xFFu, defaults = address(j, 1) - 4 * first, floats = address(j, 2);
    if (!aligned(j->h[1] | j->h[2]) || count > 128) return ODD_ARGUMENT(j);
    if (!in_work(j, floats, mask_of_floats(count) + 16)) return NOT_THERE(j, floats);
    touch(j, floats, 4 * count);
    uint8_t* const P = work_ptr(j, floats);
    uint8_t list[128];
    const uint32_t n = joints_list(joints_without(joints_first(count), joints_load(P + mask_of_floats(count))), list);
    if (!n) return 1;
    const uint32_t from = defaults + 4u * list[0];
    bytes_in d;
    if (!bytes_at(j, from, 4 * (list[n - 1] - list[0] + 1u), &d)) return NOT_THERE(j, from);
    for (uint32_t i = 0; i < n; i++) { const uint32_t v = word_in(&d, 4 * (uint32_t)(list[i] - list[0])); memcpy(P + 4 * list[i], &v, 4); }
    return 1;
}
/* 0A: single numbers of a pose. Each quadword of the data has a place, whose low four bits tell which of its numbers count. */
static int cmd_set_parts(job* j)
{
    const uint32_t size = j->h[0], list = address(j, 1), data = address(j, 2), pose = address(j, 3), n = (size + 15) / 16;
    if (!aligned(j->h[1] | j->h[2] | j->h[3]) || n == 0) return ODD_ARGUMENT(j);
    const uint8_t* const l = list_at(j, list, 2 * n);
    bytes_in d;
    if (!l || !bytes_at(j, data, 16 * n, &d)) return NOT_THERE(j, data);
    const __m128i bit = _mm_setr_epi32(8, 4, 2, 1);
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t h = be_u16(l + 2 * i), to = pose + (h & 0xFFF0u);
        if (!in_work(j, to, 16)) return NOT_THERE(j, to);
        touch(j, to, 16);
        const __m128 which = _mm_castsi128_ps(_mm_cmpeq_epi32(_mm_and_si128(_mm_set1_epi32((int)h), bit), bit));
        uint8_t* const p = work_ptr(j, to);
        v4_store(p, _mm_blendv_ps(v4_load(p), quad_in(&d, 16 * i), which));
    }
    return 1;
}

/* ---- the other side ------------------------------------------------------------------------------------------------- */
/* How a joint is mirrored: for number l the control byte 3 - l tells which axis it comes from (bits 4 and 5 for scale and position, 0
 * and 1 for the rotation) and whether its sign changes (bit 7 for the position, 3 for the rotation). */
typedef struct { __m128i from_place, from_turn; __m128 sign_place, sign_turn; } mirror;
ANIM_INLINE mirror mirror_of(const uint8_t* control)
{
    uint32_t p[4], t[4], sp[4], st[4];
    for (int l = 0; l < 4; l++) {
        const uint32_t c = control[3 - l];
        p[l] = 0x03020100u + 0x04040404u * (c >> 4 & 3u);
        t[l] = 0x03020100u + 0x04040404u * (c & 3u);
        sp[l] = (c & 0x80u) << 24;
        st[l] = (c & 0x08u) << 28;
    }
    return (mirror){ v4_raw((const uint8_t*)p), v4_raw((const uint8_t*)t), v4_load((const uint8_t*)sp), v4_load((const uint8_t*)st) };
}
ANIM_INLINE void mirror_joint(const mirror* m, const __m128 in[3], uint8_t* to)
{
    v4_store(to, pad_shuffle(_mm_castps_si128(in[0]), m->from_place));
    v4_store(to + 16, _mm_xor_ps(pad_shuffle(_mm_castps_si128(in[1]), m->from_turn), m->sign_turn));
    v4_store(to + 32, _mm_xor_ps(pad_shuffle(_mm_castps_si128(in[2]), m->from_place), m->sign_place));
}
/* 20: a pose mirrored: joints of the middle in themselves, the others with their partner. */
static int cmd_mirror_pose(job* j)
{
    const uint32_t numbers = address(j, 1), controls = address(j, 2), pose = address(j, 3), mask = address(j, 4);
    if (!aligned(j->h[1] | j->h[2] | j->h[3] | j->h[4])) return ODD_ARGUMENT(j);
    const uint32_t even = (j->h[0] >> 8) & ~1u, pairs = j->h[0] & 0xFFu;
    const uint32_t middle = even == 2 ? 4 : even;           /* the original's loop does not stop after one round */
    const uint8_t *const n = list_at(j, numbers, middle > even + 2 * pairs ? middle : even + 2 * pairs + !(even + pairs));
    const uint8_t *const c = list_at(j, controls, 4 * (middle > even + pairs ? middle : even + pairs + !(even + pairs)));
    if (!n || !c) return NOT_THERE(j, numbers);
    if (!in_work(j, pose, JOINT)) return NOT_THERE(j, pose);
    const uint32_t room = j->mem.work_at + j->mem.work_size - pose;
    uint8_t* const P = work_ptr(j, pose);
    for (uint32_t i = 0; i < middle; i++) {
        uint8_t* const p = P + JOINT * n[i];
        if (JOINT * (n[i] + 1u) > room) return NOT_THERE(j, pose);
        touch(j, pose + JOINT * n[i], JOINT);
        const __m128 in[3] = { v4_load(p), v4_load(p + 16), v4_load(p + 32) };
        const mirror m = mirror_of(c + 4 * i);
        mirror_joint(&m, in, p);
    }
    if (!pairs) return 1;
    if (!in_work(j, mask, 16)) return NOT_THERE(j, mask);
    touch(j, mask, 16);
    joints has = joints_load(work_ptr(j, mask));
    for (uint32_t i = 0; i < pairs; i++) {
        const uint32_t x = n[even + 2 * i], y = n[even + 2 * i + 1];
        uint8_t *const p = P + JOINT * x, *const q = P + JOINT * y;
        if (JOINT * ((x > y ? x : y) + 1u) > room) return NOT_THERE(j, pose);
        touch(j, pose + JOINT * x, JOINT);
        touch(j, pose + JOINT * y, JOINT);
        const __m128 a[3] = { v4_load(p), v4_load(p + 16), v4_load(p + 32) }, b[3] = { v4_load(q), v4_load(q + 16), v4_load(q + 32) };
        const mirror m = mirror_of(c + 4 * (even + i));
        mirror_joint(&m, a, q);
        mirror_joint(&m, b, p);
        if (x < 128 && y < 128 && joints_has(has, x) != joints_has(has, y)) {
            const joints two = joints_or(joints_bit(x), joints_bit(y));
            has.m[0] ^= two.m[0];
            has.m[1] ^= two.m[1];
        }
    }
    joints_store(work_ptr(j, mask), has);
    return 1;
}
/* 21: loose floats change places in pairs, and change sign unless the second is behind the first. */
static int cmd_mirror_floats(job* j)
{
    const uint32_t n = j->h[0], numbers = address(j, 1), floats = address(j, 2), mask = address(j, 3);
    if (!aligned(j->h[1] | j->h[2] | j->h[3]) || n == 0) return ODD_ARGUMENT(j);
    const uint8_t* const l = list_at(j, numbers, 2 * n);
    if (!l || !in_work(j, floats, 4) || !in_work(j, mask, 16)) return NOT_THERE(j, numbers);
    const uint32_t room = j->mem.work_at + j->mem.work_size - floats;
    touch(j, floats, 4 * 256);
    touch(j, mask, 16);
    uint8_t* const F = work_ptr(j, floats);
    joints has = joints_load(work_ptr(j, mask));
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t x = l[2 * i], y = l[2 * i + 1], flip = y > x ? 0 : 0x80000000u;
        uint32_t a, b;
        if (4 * ((x > y ? x : y) + 1u) > room) return NOT_THERE(j, floats);
        memcpy(&a, F + 4 * x, 4);
        memcpy(&b, F + 4 * y, 4);
        a ^= flip;
        b ^= flip;
        memcpy(F + 4 * x, &b, 4);
        memcpy(F + 4 * y, &a, 4);
        if (x < 128 && y < 128 && joints_has(has, x) != joints_has(has, y)) {
            const joints two = joints_or(joints_bit(x), joints_bit(y));
            has.m[0] ^= two.m[0];
            has.m[1] ^= two.m[1];
        }
    }
    joints_store(work_ptr(j, mask), has);
    return 1;
}

#endif
