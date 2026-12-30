/* anim_ahead.h -- a person's rig without what nobody reads.
 *
 * WHAT IS LEFT OUT
 * A person's job works out the rig twice: the rules for the joints that only follow (29, 31, 2F, 2C, 2D, 33, 34) and the chain of
 * matrices, then hands and feet are moved (modules, each with a chain for what hangs on the moved joints), then the same rules and
 * the same chain once more. The modules read a few matrices of the first round; nearly all the rest of it is written over before
 * anybody has seen it. All 58 recorded jobs of people are like that.
 *
 * HOW IT IS KNOWN
 * At the first rule the commands to come are looked through, as far as they are there (the batch at work and the one after it) and
 * nothing comes that is not known here. At the last of them everything counts as wanted: each matrix, each quadword of the pose, each
 * value of the rig. From there backward, entry by entry (ahead_back): what an entry writes is no longer wanted before it, and if it was,
 * what the entry reads is. Modules always run, and want what they read (ahead_module). A rule of which nothing is wanted is left out,
 * of a chain the joints that nobody wants. A rule of which something is wanted runs as a whole: what its other entries make of numbers that are
 * not there goes to places that nobody reads.
 *
 * Which entries these are depends on the lists alone, and a character has the same ones in every frame. So each thread keeps what it has found
 * by a hash of the lists (128 bits), and going backward happens once for each kind of character.
 *
 * The results are the same, bit for bit (tests/test_anim_job.c: random rigs, both ways). A joint without usable numbers is mended by the chain
 * that has it in its list (mend_chain); that depends on the joint and its parents alone, not on what else is worked out.
 * Costs about 3000 cycles a person's job and saves about 10000 of 67000. PS3_PC_ANIM_AHEAD=0: everything is worked out. =2: both ways, compared
 * (anim_job.c). */
#ifndef NATIVES_SPU_ANIM_AHEAD_H
#define NATIVES_SPU_ANIM_AHEAD_H

#include "anim_rig.h"

enum { AHEAD_COMMANDS = 64, AHEAD_JOINTS = 256, AHEAD_QUADS = 3 * AHEAD_JOINTS, AHEAD_VALUES = 768, AHEAD_READS = 48 };
typedef struct {
    uint32_t ip, op, base0, base3, h[8];
    const uint8_t* list;            /* the part that names places: `size` bytes, and `size2` more at list2 */
    const uint8_t* list2;
    uint32_t size, size2;
} ahead_command;
/* what a module reads: a matrix, all of a joint's place in the pose, a quadword of it, a value */
enum { READS_MATRIX = 0x0000, READS_JOINT = 0x1000, READS_QUAD = 0x2000, READS_VALUE = 0x3000, READS_WHAT = 0x0FFF };
typedef struct { uint32_t block, pose_at, mats_at, values_at, quads, mats, values; } ahead_rig;     /* where they lie, and how many there can be */
/* 1 = wanted. The pose: three quadwords a joint, entry 0 = the character itself, in front of the first */
typedef struct { uint8_t pose[AHEAD_QUADS + 32], mats[AHEAD_JOINTS], values[AHEAD_VALUES]; } ahead_wanted;

ANIM_INLINE uint32_t ahead_address(const job* j, const ahead_command* c, uint32_t i)
{
    const uint32_t which = (c->h[i] >> 2) & 3;              /* 2, a result, is no place for a rig */
    return (which == 0 ? c->base0 : which == 1 ? j->base[1] : which == 3 ? c->base3 : 0) + (c->h[i] & 0xFFF0u);
}
/* the part of a command's list that says which places it reads and writes. 0 = not there, or of another kind */
static int ahead_list(job* j, ahead_command* c)
{
    const uint32_t n = c->h[0], all = (n + 3) & ~3u, at = ahead_address(j, c, 2);
    if (!aligned(c->h[1] | c->h[2]) || n == 0 || at < BATCH_AT) return 0;
    c->list2 = 0;
    c->size2 = 0;
    switch (c->op) {
    case 0x28: if (n > PLAN_GROUPS) return 0; c->size = 16 * n; break;
    case 0x29: if (n & 3u) return 0; c->size = ((4 * n + 15) & ~15u) + 2 * n; break;
    case 0x2F: if (n & 3u) return 0; c->size = 4 * n; break;
    case 0x31: c->size = 4 * all; break;
    case 0x2C: if (n & 3u) return 0; c->size = 8 * n; break;
    case 0x2D: c->size = 8 * ((n + 1) & ~1u); break;
    case 0x33: {                                            /* { how many means, where the others are, how many } and the two lists */
        c->size = 4 * all;
        const uint8_t* const l = list_at(j, at + 20 * all, 16);
        if (!l) return 0;
        const uint32_t means = be_u32(l), second = be_u32(l + 4), inward = be_u32(l + 8), a = 16 + 2 * means, b = inward ? second + 4 * inward : 0;
        if (means > 256 || inward > 256 || second > 0x4000u) return 0;
        c->size2 = a > b ? a : b;
        if (!(c->list2 = list_at(j, at + 20 * all, c->size2))) return 0;
        break;
    }
    case 0x34: {
        c->size = 8 * all;
        const uint8_t* const l = list_at(j, at + 28 * all, 16);
        const uint32_t groups = l ? be_u32(l) & 0xFFFFu : ~0u;
        if (groups > 64) return 0;
        c->size2 = 16 + 8 * groups;
        if (!(c->list2 = list_at(j, at + 28 * all, c->size2))) return 0;
        break;
    }
    default: return 0;
    }
    return (c->list = list_at(j, at, c->size)) != 0;
}

/* ---- what the modules read ------------------------------------------------------------------------------------------- */
static int is_rig(const job* j, const ahead_rig* r, uint32_t at)
{
    return !(at & 15u) && in_work(j, at, 0x20) && work_u32(j, at) == r->pose_at && work_u32(j, at + 0x10) == r->mats_at;
}
/* -> how many reads are in `to`, or -1: not known. The numbers are checked in ahead_back */
static int ahead_module(job* j, const ahead_command* c, uint32_t module, const ahead_rig* r, uint16_t to[AHEAD_READS])
{
    const uint32_t args = ahead_address(j, c, 1);
    const uint8_t* const a = args >= BATCH_AT ? list_at(j, args, 16) : 0;
    if (!a) return -1;
    const anim_call call = { &j->mem, { c->base0, j->base[1], 0, c->base3 }, a };
#define ARG(i) anim_arg_address(&call, (i))
#define READS(what, i) (to[n++] = (uint16_t)((what) | ((i) < READS_WHAT ? (i) : READS_WHAT)))
    int n = 0;
    if (ARG(0) < BATCH_AT) return -1;
    switch (module) {
    case 0x0067D380: {                                        /* follow */
        const uint8_t* const p = list_at(j, ARG(0), 8);
        if (!p || !is_rig(j, r, ARG(1))) return -1;
        READS(READS_QUAD, 3 + 3 * be_u16(p + 4) + 1);
        READS(READS_MATRIX, 1u + be_u16(p + 2));
        READS(READS_MATRIX, 1u + be_u16(p + 6));
        return n;
    }
    case 0x00671880: {                                        /* limb */
        const uint8_t* const p = list_at(j, ARG(0), 0x130);
        if (!p || ARG(1) != r->pose_at || ARG(2) != r->mats_at) return -1;
        for (uint32_t i = 0; i < 6; i++) { const uint32_t joint = be_u16(p + 2 * i); READS(READS_JOINT, joint); READS(READS_MATRIX, joint); }
        for (uint32_t i = 0x124; i <= 0x128; i += 4) {      /* two loose floats: they may lie among the values */
            const uint32_t at = ARG(3) + 16 * be_u16(p + i) + 4 * p[i + 2];
            if (at >= r->values_at && at < r->values_at + 16 * r->values) READS(READS_VALUE, (at - r->values_at) >> 4);
        }
        return n;
    }
    case 0x0067FB80: {                                        /* plant: moves the matrix itself, too */
        const uint8_t* const p = list_at(j, ARG(0), 0x50);
        if (!p || !is_rig(j, r, ARG(3))) return -1;
        READS(READS_MATRIX, 1u + be_u16(p + 0x40));
        READS(READS_MATRIX, 1u + be_u16(p + 0x48));
        return n;
    }
    case 0x00675580: {                                        /* aim */
        const uint8_t* const p = list_at(j, ARG(0), 0x210);
        const uint32_t count = p ? be_u32(p + 0x200) : ~0u;
        if (count > 4 || !is_rig(j, r, ARG(2))) return -1;
        for (uint32_t i = 0; i < 2 * count; i++) {
            const uint32_t joint = 1u + be_u16(p + 0x60 * (i >> 1) + 0x4C + 2 * (i & 1u));
            READS(READS_JOINT, joint);
            READS(READS_MATRIX, joint);
        }
        return n;
    }
    case 0x00682F00: {                                        /* carry: writes a joint's matrix and its place, both out of the matrix */
        const uint8_t* const head = ARG(1) >= BATCH_AT ? list_at(j, ARG(1), 4) : 0;
        const uint32_t count = head ? be_u32(head) : ~0u;
        if (count > 16 || ARG(2) != r->pose_at || ARG(3) != r->mats_at) return -1;
        const uint8_t* const p = count ? list_at(j, ARG(1) + 0x10, 0x90 * count) : head;
        if (!p) return -1;
        for (uint32_t i = 0; i < count; i++) {              /* a parent of -1: the character itself */
            READS(READS_MATRIX, (1u + be_u16(p + 0x90 * i + 4)) & 0xFFFFu);
            READS(READS_MATRIX, (1u + be_u16(p + 0x90 * i + 6)) & 0xFFFFu);
        }
        return n;
    }
    default: return -1;
    }
#undef READS
#undef ARG
}

/* ---- backward -------------------------------------------------------------------------------------------------------- */
/* a place by its offset; a number that is too large ends the whole look */
#define PLACE(name, set, number, limit) const uint32_t name##_ = (number); if (name##_ >= (limit)) return -1; uint8_t* const name = &w->set[name##_]
#define POSE_PLACE(name, offset)  PLACE(name, pose, 3 + ((uint32_t)(offset) >> 4), r->quads)
#define VALUE_PLACE(name, offset) PLACE(name, values, (uint32_t)(offset) >> 4, r->values)
#define MATRIX_PLACE(name, offset) if ((offset) & 48u) return -1; PLACE(name, mats, (uint32_t)(offset) >> 6, r->mats)
/* is what an entry writes wanted? Before the entry it is not */
ANIM_INLINE uint32_t taken(uint8_t* place) { const uint32_t was = *place; *place = 0; return was; }
/* three values in a row, or fewer: how many (values_or in anim_rig.h) */
static const uint8_t k_values_used[8] = { 3, 2, 2, 1, 2, 1, 1, 0 };

/* One command, from its last entry to its first; w = what is wanted behind it, then: before it. Entries go in fours, all four are read before
 * one is written. lanes: of a chain, the wanted joints of each group. 1 = something of it is wanted, 0 = nothing, -1 = not known */
static int ahead_back(const ahead_command* c, const ahead_rig* r, ahead_wanted* w, uint8_t* lanes)
{
    const uint32_t n = c->h[0], all = (n + 3) & ~3u;
    const uint8_t* const l = c->list;
    uint32_t any = 0;
    switch (c->op) {
    case 0x28:
        for (uint32_t g = n; g-- > 0; ) {
            uint32_t some = 0;
            for (uint32_t k = 4; k-- > 0; ) {
                const uint32_t own = be_u32(l + 16 * g + 4 * k) >> 20;
                if (own == 0 || own >= r->mats || 3 * own + 3 > r->quads) return -1;
                some |= taken(&w->mats[own]) << k;
            }
            for (uint32_t k = 0; k < 4; k++) {
                const uint32_t e = be_u32(l + 16 * g + 4 * k), above = e >> 4 & 0xFFFu;
                if (above >= r->mats) return -1;
                if (some >> k & 1u) { w->mats[above] = 1; memset(&w->pose[3 * (e >> 20)], 1, 3); }
            }
            lanes[g] = (uint8_t)some;
            any |= some;
        }
        return any != 0;
    case 0x29: {
        const uint8_t* const outs = l + ((4 * n + 15) & ~15u);
        for (uint32_t i = n; i > 0; i -= 4) {
            uint32_t some = 0;
            for (uint32_t k = 4; k-- > 0; ) {
                const uint32_t to = be_u16(outs + 2 * (i - 4 + k)) & ~15u, kept = (uint32_t)__builtin_popcount(be_u32(l + 4 * (i - 4 + k)) >> 20 & 7u);
                for (uint32_t m = 0; m < kept; m++) { VALUE_PLACE(v, to + 16 * m); some |= taken(v) << k; }
            }
            for (uint32_t k = 0; k < 4; k++) { POSE_PLACE(p, be_u32(l + 4 * (i - 4 + k)) & 0xFFF0u); if (some >> k & 1u) *p = 1; }
            any |= some;
        }
        return any != 0;
    }
    case 0x2F:
        for (uint32_t i = n; i > 0; i -= 4) {
            uint32_t some = 0;
            for (uint32_t k = 4; k-- > 0; ) { VALUE_PLACE(to, be_u32(l + 4 * (i - 4 + k)) >> 16); some |= taken(to) << k; }
            for (uint32_t k = 0; k < 4; k++) {
                const uint32_t e = be_u32(l + 4 * (i - 4 + k));
                VALUE_PLACE(from, e & 0xFFF0u);
                VALUE_PLACE(to, e >> 16);
                if (some >> k & 1u) { *from = 1; if (e & 1u) *to = 1; }
            }
            any |= some;
        }
        return any != 0;
    case 0x31: {                                            /* four are read before the four before them are written */
        uint32_t made = 0, more = 0;                        /* of the four behind: are they worked out, and which add what the four before them gave */
        for (uint32_t i = all; ; i -= 4) {
            uint32_t some = 0, adds = 0;
            if (i) {
                for (uint32_t k = 4; k-- > 0; ) { VALUE_PLACE(to, be_u32(l + 4 * (i - 4 + k)) & 0xFFF0u); some |= taken(to) << k; }
                if (some || (made & more)) some = 15;       /* behind a value's own number lie those of the other three */
                for (uint32_t k = 0; k < 4; k++) {
                    const uint32_t e = be_u32(l + 4 * (i - 4 + k));
                    if (some && (e & 1u)) w->values[(e & 0xFFF0u) >> 4] = 1;
                    adds |= (e >> 1 & 1u) << k;
                }
            }
            for (uint32_t k = 0; k < 4 && i < all; k++) { VALUE_PLACE(x, be_u32(l + 4 * (i + k)) >> 16); if (made) *x = 1; }
            if (!i) break;
            any |= some;
            made = some;
            more = adds;
        }
        return any != 0;
    }
    case 0x2C:
        for (uint32_t i = n; i > 0; i -= 4) {
            uint32_t some = 0;
            for (uint32_t k = 4; k-- > 0; ) { POSE_PLACE(to, be_u16(l + 4 * (n + i - 4 + k))); some |= taken(to) << k; }
            for (uint32_t k = 0; k < 4; k++) {
                const uint32_t e = be_u32(l + 4 * (i - 4 + k));
                for (uint32_t m = 0; m < k_values_used[e >> 20 & 7u]; m++) { VALUE_PLACE(v, (e & 0xFFF0u) + 16 * m); if (some >> k & 1u) *v = 1; }
            }
            any |= some;
        }
        return any != 0;
    case 0x2D:
        for (uint32_t i = (n + 1) & ~1u; i-- > 0; ) {
            const uint32_t e = be_u32(l + 8 * i);
            POSE_PLACE(to, be_u32(l + 8 * i + 4) >> 14 & 0x3FFF0u);
            const uint32_t some = taken(to);
            if (e >> 20 > 7) return -1;
            for (uint32_t m = 0; m < k_values_used[e >> 20]; m++) { VALUE_PLACE(v, (e & 0xFFF0u) + 16 * m); if (some) *v = 1; }
            any |= some;
        }
        return any != 0;
    case 0x33: {
        const uint8_t* const heads = c->list2, * const o = heads + be_u32(heads + 4);
        const uint32_t means = be_u32(heads), inward = be_u32(heads + 8);
        for (uint32_t i = (inward + 3) & ~3u; i > 0; i -= 4) {
            const uint32_t first = i - 4, last = inward < i ? inward : i;
            uint32_t some = 0;
            for (uint32_t k = last; k-- > first; ) { POSE_PLACE(at, be_u16(o + 4 * k + 2)); some |= taken(at) << (k - first); }
            for (uint32_t k = first; k < last; k++) {
                MATRIX_PLACE(from, be_u16(o + 4 * k));
                POSE_PLACE(at, be_u16(o + 4 * k + 2));
                if (some >> (k - first) & 1u) *from = *at = 1;
            }
            any |= some;
        }
        for (uint32_t i = 0; i < means; i++) { POSE_PLACE(at, be_u16(heads + 16 + 2 * i)); any |= *at; }     /* read and written: as wanted as before */
        for (uint32_t i = all; i-- > 0; ) {
            const uint32_t e = be_u32(l + 4 * i);
            MATRIX_PLACE(from, e >> 16);
            POSE_PLACE(to, e & 0xFFF0u);
            const uint32_t some = taken(to);
            if (some) { *from = 1; if (!(e & 1u)) *to = 1; }
            any |= some;
        }
        return any != 0;
    }
    case 0x34: {
        const uint32_t groups = be_u32(c->list2) & 0xFFFFu;
        for (uint32_t i = 0; i < 4 * groups; i++) { POSE_PLACE(at, be_u16(c->list2 + 16 + 2 * i)); any |= *at; }
        for (uint32_t i = all; i > 0; i -= 4) {
            uint32_t some = 0;
            for (uint32_t k = 4; k-- > 0; ) { POSE_PLACE(to, be_u16(l + 8 * (i - 4 + k) + 6)); some |= taken(to) << k; }
            for (uint32_t k = 0; k < 4; k++) {
                const uint8_t* const p = l + 8 * (i - 4 + k);
                MATRIX_PLACE(from, be_u16(p));
                MATRIX_PLACE(parent, be_u16(p + 2));
                POSE_PLACE(own, be_u16(p + 4));
                POSE_PLACE(to, be_u16(p + 6));
                if (some >> k & 1u) { *from = *parent = *own = 1; if (!(be_u16(p + 6) & 1u)) *to = 1; }
            }
            any |= some;
        }
        return any != 0;
    }
    default: return -1;
    }
}

/* A chain's wanted joints, close together: groups of four that do not depend on each other. -> the entries, 0 for none, -1 = the list is
 * of another kind, or there is no room */
static int ahead_pack(const uint8_t* l, uint32_t groups, const uint8_t* lanes, uint32_t* to, uint32_t room)
{
    uint32_t n = 0, own[4];
    for (uint32_t g = 0; g < groups; g++) {
        uint32_t e[4];
        for (uint32_t k = 0; k < 4; k++) e[k] = be_u32(l + 16 * g + 4 * k);
        for (uint32_t k = 0; k < 4; k++) {
            if (!(lanes[g] >> k & 1u)) continue;
            const uint32_t above = e[k] >> 4 & 0xFFFu;
            for (uint32_t m = 0; m < 4; m++) if ((lanes[g] >> m & 1u) && e[m] >> 20 == above) return -1;      /* wants its parent as it was before */
            int apart = 1;
            for (uint32_t m = 0; m < (n & 3u); m++) apart &= own[m] != above && own[m] != e[k] >> 20;
            if (!apart) for (; n & 3u; n++) { if (n == room) return -1; to[n] = to[n - 1]; }
            if (n == room) return -1;
            own[n & 3u] = e[k] >> 20;
            memcpy(&to[n++], l + 16 * g + 4 * k, 4);
        }
    }
    for (; n & 3u; n++) { if (n == room) return -1; to[n] = to[n - 1]; }
    return (int)n;
}

/* ---- the look ahead -------------------------------------------------------------------------------------------------- */
/* lists of quadwords, or nearly: the rest of the last one goes in with zeros */
typedef struct { uint64_t a[4]; } ahead_hash;
ANIM_INLINE void hash_four(ahead_hash* h, const uint64_t v[4])
{
    static const uint64_t by[4] = { 0x9E3779B185EBCA87ull, 0xC2B2AE3D27D4EB4Full, 0x165667B19E3779F9ull, 0xD6E8FEB86659FD93ull };
    for (int i = 0; i < 4; i++) { const uint64_t x = (h->a[i] ^ v[i]) * by[i]; h->a[i] = x ^ x >> 29; }
}
static void hash_bytes(ahead_hash* h, const uint8_t* p, uint32_t size)
{
    uint64_t v[4];
    for (; size >= 32; p += 32, size -= 32) { memcpy(v, p, 32); hash_four(h, v); }
    if (!size) return;
    memset(v, 0, 32);
    memcpy(v, p, size);
    hash_four(h, v);
}
static void hash_end(const ahead_hash* h, uint64_t out[2])
{
    uint64_t x = h->a[0], y = h->a[2];
    for (int i = 0; i < 4; i++) {
        x = (x ^ h->a[(i + 1) & 3]) * 0x9FB21C651E98DF25ull; x ^= x >> 32;
        y = (y ^ h->a[(i + 3) & 3]) * 0xA0761D6478BD642Full; y ^= y >> 31;
    }
    out[0] = x; out[1] = y;
}

static const uint8_t* code_at(job* j, uint32_t ip);
ANIM_INLINE int is_rule(uint32_t op) { return op == 0x29 || op == 0x31 || op == 0x2F || op == 0x2C || op == 0x2D || op == 0x33 || op == 0x34; }
/* how far it is from one of the rig's places to the next one above it */
ANIM_INLINE uint32_t ahead_room(uint32_t at, uint32_t a, uint32_t b, uint32_t end)
{
    if (a > at && a < end) end = a;
    if (b > at && b < end) end = b;
    return end - at;
}
/* ip = the first rule; sub = it is in a list that the main one calls (a round is several of those). What can be left out is in j->plan then */
static void look_ahead(job* j, uint32_t ip, int sub)
{
    const __m128i swap = _mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14);
    ahead_rig r;
    r.block = address(j, 1);
    if ((r.block & 15u) || !in_work(j, r.block, 0x30)) return;
    touch_through(j, r.block);
    if (j->lates) return;                                   /* poses that are not there yet: a rare case */
    r.pose_at = work_u32(j, r.block); r.mats_at = work_u32(j, r.block + 0x10); r.values_at = work_u32(j, r.block + 0x20);
    if (((r.pose_at | r.mats_at | r.values_at) & 15u) || !in_work(j, r.pose_at, 16) || !in_work(j, r.mats_at, 16) || !in_work(j, r.values_at, 16)) return;
    const uint32_t end = j->mem.work_at + j->mem.work_size;
    r.quads = 3 + (ahead_room(r.pose_at, r.mats_at, r.values_at, end) >> 4);
    r.mats = ahead_room(r.mats_at, r.pose_at, r.values_at, end) >> 6;
    r.values = ahead_room(r.values_at, r.pose_at, r.mats_at, end) >> 4;
    if (r.quads > AHEAD_QUADS) r.quads = AHEAD_QUADS;
    if (r.mats > AHEAD_JOINTS) r.mats = AHEAD_JOINTS;
    if (r.values > AHEAD_VALUES) r.values = AHEAD_VALUES;

    /* the commands, up to the first one that is not known here */
    ahead_command c[AHEAD_COMMANDS];
    uint16_t reads[AHEAD_COMMANDS / 2][AHEAD_READS];
    struct { uint32_t at, size, module; } copy[4];
    uint32_t n = 0, rounds = 0, modules = 0, copies = 0;
    uint32_t base0 = j->base[0], base3 = j->base[3], back = j->back_ip, back0 = j->back_base0, back3 = j->back_base3;
    int moved_on = 0;
    ahead_hash hash = { { r.quads, r.mats, r.values, 1 } };
    while (n < AHEAD_COMMANDS) {
        const uint8_t* const p = code_at(j, ip);
        if (!p || (ip & 1u) || p[0] > 8) break;
        const uint32_t op = p[1], next = ip + 2 + 2 * p[0];
        if (op == 0) {                                      /* back to the main list */
            if (!sub) break;
            sub = 0;
            ip = back; base0 = back0; base3 = back3;
            continue;
        }
        if (op == 1) {                                      /* only one batch more is there, and only if its commands do not complete the next one's list */
            if (sub || moved_on || j->now == j->batches || (j->head[1] && j->head[2])) break;
            moved_on = 1;
            base0 = base3 = BATCH_AT + BATCH_SPAN * j->now;
            ip = base0 + j->head[0];
            continue;
        }
        ahead_command* const now = &c[n];
        const __m128i h = _mm_shuffle_epi8(v4_raw(p + 2), swap);
        _mm_storeu_si128((__m128i*)(void*)&now->h[0], _mm_cvtepu16_epi32(h));
        _mm_storeu_si128((__m128i*)(void*)&now->h[4], _mm_cvtepu16_epi32(_mm_srli_si128(h, 8)));
        now->ip = ip; now->op = op; now->base0 = base0; now->base3 = base3;
        if (op == 2) {
            if (sub || !aligned(now->h[0] | now->h[1])) break;
            sub = 1;
            back = next; back0 = base0; back3 = base3;
            ip = ahead_address(j, now, 0);
            base3 = ahead_address(j, now, 1);
            base0 = ip;
            continue;
        }
        ip = next;
        if (op == 0x03 || op == 0x05 || op == 0x07) continue;
        if (op == 0x08) {                                   /* only a module that is laid ready */
            const uint32_t size = (now->h[0] + 15u) & ~15u, from = ahead_address(j, now, 1);
            if (from < BATCH_AT || size <= 0x30 || copies == 4 || !list_at(j, from + 0x30, 1)) break;
            const uint32_t module = ea_of_last(j, from + 0x30) - 0x30;
            if (module >> 16 != 0x67 && module >> 16 != 0x68) break;
            copy[copies].at = ahead_address(j, now, 2);
            copy[copies].size = size;
            copy[copies++].module = module;
            continue;
        }
        if (op == 0x06) {
            const uint32_t at = ahead_address(j, now, 0);
            uint32_t module = 0;
            if (at >= BATCH_AT) { if (list_at(j, at + 0x30, 1)) module = ea_of_last(j, at + 0x30) - 0x30; }
            else {
                for (uint32_t i = copies; i-- > 0 && !module; ) if (at - copy[i].at < copy[i].size) module = copy[i].module + (at - copy[i].at);
                for (uint32_t i = j->copies; i-- > 0 && !module; ) if (at - j->copy[i].at < j->copy[i].size) module = j->copy[i].module + (at - j->copy[i].at);
            }
            if (modules == AHEAD_COMMANDS / 2) break;
            const int some = ahead_module(j, now, module, &r, reads[modules]);
            if (some < 0) break;
            now->list = (const uint8_t*)reads[modules++];
            now->list2 = 0;
            now->size = 2 * (uint32_t)some;
            now->size2 = 0;
        } else {
            if ((!is_rule(op) && op != 0x28) || ahead_address(j, now, 1) != r.block || !ahead_list(j, now)) break;
            rounds += op == 0x29;
        }
        uint32_t twin = 0;                                  /* the second round has the lists of the first: once is enough */
        while (twin < n && (c[twin].list != now->list || c[twin].op != op)) twin++;
        const int again = twin < n && c[twin].size == now->size && c[twin].list2 == now->list2 && c[twin].size2 == now->size2;
        const uint64_t what[4] = { op, now->h[0], (uint64_t)now->size2 << 32 | now->size, again ? twin : ~0ull };
        hash_four(&hash, what);
        if (!again) {
            hash_bytes(&hash, now->list, now->size);
            if (now->size2) hash_bytes(&hash, now->list2, now->size2);
        }
        n++;
    }
    if (rounds < 2) return;                                 /* one round: all of it is read */

    uint64_t key[2];
    hash_end(&hash, key);
    kept_plan* k = 0;
    for (uint32_t i = 0; i < KEPT_PLANS && !k; i++) if (j->kept[i].key[0] == key[0] && j->kept[i].key[1] == key[1]) k = &j->kept[i];
    if (!k) {
        k = &j->kept[j->kept_next++ % KEPT_PLANS];
        k->key[0] = k->key[1] = 0;
        k->count = 0;
        ahead_wanted w;
        memset(&w, 1, sizeof w);
        uint8_t lanes[PLAN_GROUPS];
        uint32_t entries = 0, i = n;
        while (i-- > 0) {
            const ahead_command* const a = &c[i];
            if (a->op == 0x06) {
                const uint16_t* const read = (const uint16_t*)(const void*)a->list;
                for (uint32_t m = 0; m < a->size / 2; m++) {
                    const uint32_t which = read[m] & READS_WHAT, what = read[m] & ~(uint32_t)READS_WHAT;
                    if (which >= (what == READS_MATRIX ? r.mats : what == READS_JOINT ? r.quads / 3 : what == READS_QUAD ? r.quads : r.values)) goto unknown;
                    if (what == READS_MATRIX) w.mats[which] = 1;
                    else if (what == READS_JOINT) memset(&w.pose[3 * which], 1, 3);
                    else if (what == READS_QUAD) w.pose[which] = 1;
                    else w.values[which] = 1;
                }
                continue;
            }
            if (k->count == MAX_PLANS) goto unknown;
            const int some = ahead_back(a, &r, &w, lanes);
            if (some < 0) goto unknown;
            if (some && a->op != 0x28) continue;
            k->plan[k->count].command = (uint8_t)i;
            k->plan[k->count].first = -1;
            if (a->op == 0x28) {                            /* it runs in any case: matrix 0 is its work, too */
                const int packed = ahead_pack(a->list, a->h[0], lanes, k->entry + entries, PLAN_ENTRIES - entries);
                if (packed < 0) goto unknown;
                k->plan[k->count].first = (int16_t)entries;
                k->plan[k->count].groups = (uint8_t)(packed / 4);
                entries += (uint32_t)packed;
            }
            k->count++;
        }
        if (0) {
unknown:    k->count = 0;                                   /* everything is worked out; and remembered, too */
        }
        k->key[0] = key[0]; k->key[1] = key[1];
    }
    for (uint32_t i = 0; i < k->count; i++)
        j->plan[i] = (plan){ c[k->plan[i].command].ip, k->plan[i].groups, k->plan[i].first < 0 ? 0 : (const uint8_t*)&k->entry[k->plan[i].first] };
    j->plans = k->count;                                    /* the last one is the first command to come */
}

#endif
