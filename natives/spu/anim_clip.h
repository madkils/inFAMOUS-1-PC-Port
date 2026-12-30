/* anim_clip.h -- the frames of an animation: decoded once, kept, and worked out for a time between two frames.
 *
 * A clip is a list of commands with its data behind it, the same every frame: joints that never move (half floats, packed
 * rotations), and for those that move where their bits lie in a frame, and how bits become numbers. The PS3 read all of that again
 * for every character in every frame. Here the first use makes the clip's own form of it:
 *   still     finished quadwords and where in the pose each goes; if two commands write the same one, only the last is there
 *   fields    64 bytes for each moving entry: which bytes, which bits, scale, base. One load for the three numbers of a frame
 *   turns     four rotations at a time with their two fixed quaternions as floats; moves: scales and positions
 * It is found again by the address of the commands, and good as long as the bytes there are the ones it was made of, so a clip that is
 * unloaded and whose memory is used again does no harm. Comparing them at every use was 6 to 9 KB a job; now the memory is watched for
 * a write (rsx_wt_same), and they are compared only until it is, and after one.
 * Poses the game puts together itself, new ones in every frame, end with entries that mean nothing (filling()); those are left out.
 *
 * Between two frames a * exp(v) * b goes along the arc from one v to the other; a and b, the same in both, are put on afterwards,
 * which is the same rotation for half the work. a and b are used as they are stored: 16 bits a number, so their length, and with it
 * the bone's size, is off by up to 3e-5, as on the PS3. */
#ifndef NATIVES_SPU_ANIM_CLIP_H
#define NATIVES_SPU_ANIM_CLIP_H

#include <stdlib.h>
#include "anim_job.h"
#include "../../engine/libs/video/rsx_wtrack.h"

typedef struct { __m128i pick, keep; __m128 scale, base; } clip_fields;
typedef struct { __m128 a[4], b[4]; uint16_t entry[4], to[4]; uint32_t used, pad[3]; } clip_turns;
typedef struct { uint16_t entry, to; } clip_move;

typedef struct clip {
    struct clip* next;                          /* once it is replaced: the next one of those, .. */
    uint64_t gone_at;                           /* .. and when that was */
    uint32_t ea, size, sure;                    /* what it was made of: size bytes from ea on; the first `sure` of them count */
    uint32_t begin, commands;                   /* its commands: from ea + begin, this many bytes */
    uint32_t stamp;                             /* when it was used last, counted in decoded clips */
    uint32_t bytes;
    uint32_t end, floats_end;                   /* one past the last byte written: of the pose, of the loose floats */
    uint32_t reach;                             /* bytes read from a frame's beginning on */
    int32_t  step, floats_step;                 /* from a frame to the one after it */
    uint32_t entries, turns, moves, stills, still_floats, moving_floats;
    int      sums;                              /* some fields are stored as the difference to the entry before */
    joints   whole, touched;                    /* joints it gives completely; joints it writes anything of */
    const uint8_t* source;                      /* the copy of the bytes at ea */
    const uint32_t* from;                       /* entry -> its first byte in a frame */
    const uint8_t (*before)[16];                /* sums: which numbers of the entry before are added */
    const clip_fields* fields;
    const clip_turns* turn;
    const clip_move* move;
    const __m128* still;
    const uint16_t* still_to;
    const uint32_t (*still_float)[2];           /* {where, value} */
    const uint32_t (*moving_float)[2];          /* {where, its first byte in a frame} */
    rsx_wt_seen seen;                           /* are the bytes at ea still those of `source`? Written by all threads */
} clip;

/* ---- reading the commands ------------------------------------------------------------------------------------------- */
ANIM_INLINE int is_clip_command(uint32_t op)
{
    return op < 64 && ((1ull << 0x0B | 1ull << 0x0C | 1ull << 0x0F | 1ull << 0x10 | 1ull << 0x11 | 1ull << 0x16 | 1ull << 0x18 | 1ull << 0x19 |
                        1ull << 0x1B | 1ull << 0x1E) >> op & 1);
}
/* a half float without infinities: exponent 31 is a number like the others. Below 2^-14 it is 0 */
ANIM_INLINE uint32_t half_bits(uint32_t h) { return h & 0x7C00u ? (h & 0x8000u) << 16 | (((h & 0x7FFFu) << 13) + (112u << 23)) : 0; }

/* two packed triples, 22 + 21 + 21 bits: the upper bits of three floats. The first triple is the scale, one bit lower */
ANIM_INLINE __m128 triple(const uint8_t* p, uint32_t lower)
{
    const uint64_t v = (uint64_t)be_u32(p) << 32 | be_u32(p + 4);
    const uint32_t x = (uint32_t)(v >> 42) << 10, y = (uint32_t)(v >> 21) << 11, z = (uint32_t)v << 11;
    return _mm_castsi128_ps(_mm_setr_epi32((int)(x >> lower), (int)(y >> lower), (int)(z >> lower), 0));
}
ANIM_INLINE float power_of_two(int e) { const uint32_t b = (uint32_t)(e + 127) << 23; float f; memcpy(&f, &b, 4); return f; }

/* Commands with a mode in the upper three bits of their count (0: one width or layout for all entries, 4: each has its own). */
ANIM_INLINE int has_mode(uint32_t op) { return op == 0x0B || op == 0x0C || op == 0x1B || op == 0x1E || op == 0x10 || op == 0x11; }

/* The original's buffer, 32 bytes a place: which entry lies in each, and what has become of it. */
typedef struct {
    uint16_t entry[MAX_ENTRIES];
    uint8_t  state[MAX_ENTRIES];                /* 1: bits, 2: numbers, 3: a rotation */
    uint32_t bit[MAX_ENTRIES], fixed[MAX_ENTRIES];     /* by entry: its first bit; where its fixed quaternions are */
    uint16_t still_at[4096];                    /* quadword of the pose -> number in still, 0xFFFF = none */
} clip_reading;

/* Lists of things that stay the same are filled up to a multiple of eight: the entries too many all go to one place behind the last
 * joint, and where the game wrote the list itself their numbers are what happens to lie in memory there, another one every frame.
 * How many of the last `count` entries are such: they have one target and do not agree what belongs there. (Do they agree, it may
 * be the last joint several times: 0.) */
ANIM_COLD uint32_t filling(const uint8_t* list, uint32_t count, uint32_t each)
{
    const uint8_t* const v = list + 2 * count;
    uint32_t n = 1;
    while (n < 8 && n < count && be_u16(list + 2 * (count - n - 1)) == be_u16(list + 2 * (count - 1))) n++;
    return n > 1 && memcmp(v + each * (count - n), v + each * (count - n + 1), each * (n - 1)) ? n : 0;
}

/* The clip whose commands begin `begin` bytes from p, where its data is counted from; room = how many bytes there are.
 * 0 = one that is not understood. */
ANIM_COLD int clip_read(job* j, const uint8_t* p, uint32_t room, uint32_t begin, uint32_t ea, clip** made)
{
    clip* c = 0;
    clip_reading* r = 0;
#define BAD(what_) do { free(c); free(r); return gives_up(j, "an animation of another form", (what_)); } while (0)
    /* how much of everything there is at most, and how far the data goes */
    uint32_t entries = 0, turns = 0, moves = 0, stills = 0, floats = 0, moving = 0, size = begin, at = begin, block = 0;
    uint32_t end_list = 0, end_count = 0, end_each = 0;     /* the list whose numbers are the last thing of the clip */
    for (;;) {
        if (at + 2 > room) BAD(1);
        const uint32_t n = p[at], op = p[at + 1];
        if (!is_clip_command(op)) break;
        if (at + 2 + 2 * n > room || n < 3 || n > 8) BAD(op);
        const uint8_t* a = p + at + 2;
        const uint32_t h0 = be_u16(a), count = has_mode(op) ? h0 & 0x7FFu : h0, own = h0 >> 15, list = be_u16(a + 4);
        if (count == 0 || count > MAX_ENTRIES || (list & 15u) || (be_u16(a + 2) & 3u) || (block && block != be_u16(a + 2))) BAD(op);
        if (has_mode(op) && (h0 & 0x7800u)) BAD(op);
        block = be_u16(a + 2);
        uint32_t used = 0;
        switch (op) {
        case 0x16: case 0x18: if (count & 7u) BAD(op); used = 8 * count; stills += count; break;
        case 0x19: if (count & 7u) BAD(op); used = 6 * count; floats += count; break;
        case 0x0B: case 0x0C: if (n < 6) BAD(op); used = own ? count : 1; if (op == 0x0B) entries += count; break;
        case 0x1B: used = 16 * count + (own ? 4 * count : 4); break;
        case 0x1E: used = 16 * count; break;
        case 0x0F: used = 2 * count; moves += count; break;
        case 0x10: used = 2 * count; turns += (count + 3) / 4; break;
        case 0x11: used = 2 * count; moving += count; break;
        }
        if (op != 0x16 && op != 0x18 && op != 0x19 && n < 4) BAD(op);
        if (list + used > size) {
            size = list + used;
            end_each = op == 0x19 ? 4 : op == 0x16 || op == 0x18 ? 6 : 0;
            end_list = list;
            end_count = count;
        }
        at += 2 + 2 * n;
    }
    const uint32_t commands = at - begin;
    if (at + 2 > size) { size = at + 2; end_each = 0; }     /* with the command that ends it */
    if (size > room || entries > MAX_ENTRIES || moves > MAX_ENTRIES || stills > 4096) BAD(2);
    const uint32_t filled = end_each ? filling(p + end_list, end_count, end_each) : 0, sure = size - filled * end_each;

    const uint32_t bytes = 128 + (uint32_t)sizeof(clip) + 64 * entries + (uint32_t)sizeof(clip_turns) * turns + 18 * stills + 20 * entries +
                           4 * moves + 8 * floats + 8 * moving + size;
    c = (clip*)malloc(bytes);
    r = (clip_reading*)malloc(sizeof *r);
    if (!c || !r) BAD(3);
    memset(c, 0, sizeof *c);
    memset(r->state, 0, sizeof r->state);
    memset(r->still_at, 0xFF, sizeof r->still_at);
    uint8_t* free_at = (uint8_t*)(((uintptr_t)(c + 1) + 63) & ~(uintptr_t)63);
#define PART(size_) (void*)free_at; free_at += (size_)
    clip_fields* const fields = PART(64 * entries);
    clip_turns* const turn = PART(sizeof(clip_turns) * turns);
    __m128* const still = PART(16 * stills);
    uint8_t (*const before)[16] = PART(16 * entries);
    uint32_t* const from = PART(4 * entries);
    clip_move* const move = PART(4 * moves);
    uint32_t (*const still_float)[2] = PART(8 * floats);
    uint32_t (*const moving_float)[2] = PART(8 * moving);
    uint16_t* const still_to = PART(2 * stills);
#undef PART
    memcpy(free_at, p, size);
    c->source = free_at;
    c->fields = fields; c->turn = turn; c->still = still; c->from = from; c->move = move; c->still_to = still_to;
    c->before = (const uint8_t (*)[16])before;
    c->still_float = (const uint32_t (*)[2])still_float; c->moving_float = (const uint32_t (*)[2])moving_float;
    c->ea = ea; c->size = size; c->sure = sure; c->begin = begin; c->commands = commands; c->bytes = bytes;
    joints part[3] = { { { 0, 0 } }, { { 0, 0 } }, { { 0, 0 } } };          /* scale, rotation, position: which joints get it */
    uint32_t cuts = 0, float_cuts = 0, known = 0, channels_at = 0, channels = 0, first_channel = 0;

#define WRITES(to_) do {                                                                                              \
        const uint32_t o_ = (to_);                                                                                    \
        if (o_ & 15u) BAD(4);                                                                                         \
        if (o_ + 16 > c->end) c->end = o_ + 16;                                                                       \
        if (o_ / JOINT < 128) part[o_ % JOINT / 16] = joints_or(part[o_ % JOINT / 16], joints_bit(o_ / JOINT));       \
    } while (0)
    for (at = begin; at < begin + commands; ) {
        const uint32_t n = p[at], op = p[at + 1];
        const uint8_t* a = p + at + 2;
        at += 2 + 2 * n;
        const uint32_t h0 = be_u16(a), count = has_mode(op) ? h0 & 0x7FFu : h0, own = h0 >> 15;
        const uint8_t* list = p + be_u16(a + 4);
        const uint32_t place = n > 3 ? be_u16(a + 6) : 0, slot = place / 32;        /* where in the original's buffer */
        if ((place & 31u) || slot + count > MAX_ENTRIES + 7) BAD(op);
        if (op != 0x16 && op != 0x18 && op != 0x19 && slot + count > MAX_ENTRIES) BAD(op);
        switch (op) {
        case 0x16:                                                          /* three half floats: a scale or a position */
        case 0x18:                                                          /* a rotation without its largest part: 16, 15 and 15 bits */
            for (uint32_t k = 0; k < count; k++) {
                static const uint8_t order[8] = { 0, 3, 2, 1, 4, 5, 6, 7 }; /* the last one to write a joint stays */
                static const uint8_t part_of[4][4] = { { 3, 1, 2, 0 }, { 0, 3, 2, 1 }, { 0, 1, 3, 2 }, { 0, 1, 2, 3 } };
                const uint32_t e = op == 0x16 ? (k & ~7u) + order[k & 7u] : k, to = be_u16(list + 2 * e);
                const uint8_t* s = list + 2 * count + 6 * e;
                __m128 v;
                if (s >= p + sure) v = _mm_setzero_ps();
                else if (op == 0x16)
                    v = _mm_castsi128_ps(_mm_setr_epi32((int)half_bits(be_u16(s)), (int)half_bits(be_u16(s + 2)), (int)half_bits(be_u16(s + 4)), 0));
                else {
                    const uint32_t w = be_u32(s + 2);
                    __m128 q[4];
                    float f[4], g[4];
                    pc_largest(_mm_set1_epi32((int)be_u16(s)), _mm_set1_epi32((int)(w >> 17)), _mm_set1_epi32((int)(w >> 2 & 0x7FFFu)), q, 0, 0);
                    q4_turn(q);
                    _mm_storeu_ps(f, q[0]);
                    for (int l = 0; l < 4; l++) g[l] = f[part_of[w & 3u][l]];
                    v = _mm_loadu_ps(g);
                }
                WRITES(to);
                uint16_t* const have = &r->still_at[to >> 4];
                if (*have == 0xFFFF) { *have = (uint16_t)c->stills; still_to[c->stills++] = (uint16_t)to; }
                still[*have] = v;
            }
            break;
        case 0x19:                                                          /* loose floats that stay the same */
            for (uint32_t e = 0; e < count; e++) {
                const uint32_t to = be_u16(list + 2 * e);
                if (to & 3u) BAD(op);
                if (to + 4 > c->floats_end) c->floats_end = to + 4;
                still_float[c->still_floats][0] = to;
                still_float[c->still_floats++][1] = list + 2 * count + 4 * e >= p + sure ? 0 : be_u32(list + 2 * count + 4 * e);
            }
            break;
        case 0x0B: {                                                        /* where the entries' bits lie: one behind the other */
            const int32_t step = (int16_t)be_u16(a + 10);
            if ((cuts++ && c->step != step) || be_u16(a + 8) >= 0x8000u) BAD(op);
            c->step = step;
            uint32_t bit = 8 * be_u16(a + 8);
            for (uint32_t i = 0; i < count; i++) {
                r->entry[slot + i] = (uint16_t)c->entries;
                r->state[slot + i] = 1;
                r->bit[c->entries++] = bit;
                bit += list[own ? i : 0];
            }
            break;
        }
        case 0x1B:                                                          /* what they mean: three fields, each a number * scale + base */
            for (uint32_t i = 0; i < count; i++) {
                if (r->state[slot + i] != 1) BAD(op);
                const uint8_t* l = list + 16 * count + (own ? 4 * i : 0);
                const uint32_t e = r->entry[slot + i];
                const uint32_t w[3] = { l[0] & 63u, l[1] & 63u, l[3] & 63u }, s[3] = { 0, l[0] & 63u, l[2] & 63u }, add[3] = { l[0] >> 6, l[1] >> 6, l[3] >> 6 };
                const uint32_t bit = r->bit[e], inside = bit & 7u;
                uint32_t pick[4] = { 0, 0, 0, 0x80808080u }, keep[4] = { 0, 0, 0, 0 };
                float to_one[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
                memset(before[e], 0x80, 16);
                for (uint32_t f = 0; f < 3; f++) {
                    const uint32_t first = inside + s[f], b = first & 7u;
                    if (w[f] > 24) BAD(op);
                    pick[f] = 0x00010203u + 0x01010101u * (first >> 3);     /* the four bytes from the field's first one on */
                    keep[f] = (uint32_t)(0xFFFFFFFF00000000ull >> w[f]) >> b >> 1;
                    to_one[f] = power_of_two(-(int)(31 - b - w[f]));
                    if (add[f]) {
                        if (i == 0 || r->entry[slot + i - 1] + 1u != e) BAD(op);
                        c->sums = 1;
                        for (uint32_t q = 0; q < 4; q++) before[e][4 * f + q] = (uint8_t)(4 * (add[f] - 1) + q);
                    }
                }
                fields[e].pick = _mm_loadu_si128((const __m128i*)(const void*)pick);
                fields[e].keep = _mm_loadu_si128((const __m128i*)(const void*)keep);
                fields[e].scale = _mm_mul_ps(triple(list + 16 * i, 1), _mm_loadu_ps(to_one));
                fields[e].base = triple(list + 16 * i + 8, 0);
                from[e] = bit >> 3;
                if ((bit >> 3) + 16 > c->reach) c->reach = (bit >> 3) + 16;
                r->state[slot + i] = 2;
                known++;
            }
            break;
        case 0x1E:                                                          /* they are rotations between two fixed ones */
            for (uint32_t i = 0; i < count; i++) {
                if (r->state[slot + i] != 2) BAD(op);
                r->state[slot + i] = 3;
                r->fixed[r->entry[slot + i]] = (uint32_t)(list - p) + 16 * i;
            }
            break;
        case 0x10:                                                          /* where the rotations go */
            for (uint32_t i = 0; i < count; i += 4) {
                clip_turns* const t = &turn[c->turns++];
                float fa[4][4], fb[4][4];
                t->used = count - i < 4 ? count - i : 4;
                for (uint32_t l = 0; l < 4; l++) {
                    const uint32_t k = i + (l < t->used ? l : 0);
                    if (r->state[slot + k] != 3) BAD(op);
                    const uint32_t e = r->entry[slot + k];
                    const uint8_t* s = p + r->fixed[e];
                    for (int q = 0; q < 4; q++) {
                        fa[l][q] = (float)(int16_t)be_u16(s + 4 * q) * 0x1p-15f;
                        fb[l][q] = (float)(int16_t)be_u16(s + 4 * q + 2) * 0x1p-15f;
                    }
                    t->entry[l] = (uint16_t)e;
                    t->to[l] = (uint16_t)be_u16(list + 2 * k);
                    WRITES(t->to[l]);
                }
                for (int q = 0; q < 4; q++) { t->a[q] = _mm_loadu_ps(fa[q]); t->b[q] = _mm_loadu_ps(fb[q]); }
                q4_turn(t->a);
                q4_turn(t->b);
            }
            break;
        case 0x0F:                                                          /* where the scales and positions go */
            for (uint32_t i = 0; i < count; i++) {
                if (r->state[slot + i] != 2) BAD(op);
                move[c->moves].entry = r->entry[slot + i];
                move[c->moves++].to = (uint16_t)be_u16(list + 2 * i);
                WRITES(be_u16(list + 2 * i));
            }
            break;
        case 0x0C: {                                                        /* loose floats that move: whole ones, no bit fields */
            const int32_t step = (int16_t)be_u16(a + 10);
            if ((float_cuts++ && c->floats_step != step) || be_u16(a + 8) >= 0x8000u) BAD(op);
            c->floats_step = step;
            for (uint32_t i = 0; i < (own ? count : 1); i++) if (list[i] != 32) BAD(op);
            channels_at = place;
            channels = count;
            first_channel = be_u16(a + 8);
            break;
        }
        case 0x11:
            if (channels_at != place || count > channels) BAD(op);
            for (uint32_t i = 0; i < count; i++) {
                const uint32_t to = be_u16(list + 2 * i), where = first_channel + 4 * i;
                if (to & 3u) BAD(op);
                if (to + 4 > c->floats_end) c->floats_end = to + 4;
                if (where + 4 > c->reach) c->reach = where + 4;
                moving_float[c->moving_floats][0] = to;
                moving_float[c->moving_floats++][1] = where;
            }
            break;
        }
    }
    if (known != c->entries || (cuts && float_cuts && c->step != c->floats_step)) BAD(5);
    if (!cuts) c->step = c->floats_step;
#undef WRITES
#undef BAD
    free(r);
    c->whole = joints_and(part[0], joints_and(part[1], part[2]));
    c->touched = joints_or(part[0], joints_or(part[1], part[2]));
    *made = c;
    return 1;
}

/* ---- the table of clips --------------------------------------------------------------------------------------------- */
/* Two places for each value of the hash. All threads look into it many thousand times a second, so looking takes no lock and writes
 * nothing the others read: a clip never changes, and one that is replaced is freed only when every job that may have seen it is over.
 * For that each job notes at its beginning how many clips had been replaced by then (clips_open). */
enum { CLIP_ROWS = 4096, CLIP_BYTES = 64 << 20, GONE_AT_ONCE = 32 };
static clip* s_clips[CLIP_ROWS][2];
static uint32_t s_clip_bytes, s_clips_read, s_clip_hand;
static uint64_t s_clip_time = 1;                /* counts the clips that were replaced */
static clip* s_gone;                            /* replaced, not freed yet */
static uint32_t s_gone_count;
static job* s_threads;                          /* the job memory of every thread that ever ran one: never freed */

ANIM_COLD void clips_new_thread(job* j)
{
    j->in_since = 0;
    j->next_thread = __atomic_load_n(&s_threads, __ATOMIC_RELAXED);
    while (!__atomic_compare_exchange_n(&s_threads, &j->next_thread, j, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED)) { }
}
/* From here to clips_close the clips this job finds stay where they are. The store is a full barrier: nothing below is read before it. */
ANIM_INLINE void clips_open(job* j) { __atomic_store_n(&j->in_since, __atomic_load_n(&s_clip_time, __ATOMIC_SEQ_CST), __ATOMIC_SEQ_CST); }

ANIM_COLD void gone_push(clip* c)
{
    c->next = __atomic_load_n(&s_gone, __ATOMIC_RELAXED);
    while (!__atomic_compare_exchange_n(&s_gone, &c->next, c, 0, __ATOMIC_RELEASE, __ATOMIC_RELAXED)) { }
    __atomic_add_fetch(&s_gone_count, 1, __ATOMIC_RELAXED);
}
/* Frees what no job can have any more: a job that began after a clip was taken out of the table cannot have found it there. */
ANIM_COLD void clips_free(void)
{
    clip* c = __atomic_exchange_n(&s_gone, 0, __ATOMIC_SEQ_CST);
    uint64_t oldest = ~0ull;
    for (const job* t = __atomic_load_n(&s_threads, __ATOMIC_SEQ_CST); t; t = t->next_thread) {
        const uint64_t since = __atomic_load_n(&t->in_since, __ATOMIC_SEQ_CST);
        if (since && since < oldest) oldest = since;
    }
    while (c) {
        clip* const next = c->next;
        __atomic_sub_fetch(&s_gone_count, 1, __ATOMIC_RELAXED);
        if (c->gone_at <= oldest) {
            __atomic_sub_fetch(&s_clip_bytes, c->bytes, __ATOMIC_RELAXED);
            free(c);
        } else gone_push(c);
        c = next;
    }
}
/* the job is over and has no clip any more */
ANIM_INLINE void clips_close(job* j)
{
    __atomic_store_n(&j->in_since, 0, __ATOMIC_RELEASE);
    if (__builtin_expect(__atomic_load_n(&s_gone_count, __ATOMIC_RELAXED) >= GONE_AT_ONCE, 0)) clips_free();
}
/* c has just been taken out of the table */
ANIM_COLD void clip_gone(clip* c)
{
    c->gone_at = __atomic_add_fetch(&s_clip_time, 1, __ATOMIC_SEQ_CST);
    gone_push(c);
}
/* over the limit: clips not used for long go, an eighth of the table at a time */
ANIM_COLD void clips_thin_out(uint32_t now)
{
    for (int i = 0; i < CLIP_ROWS / 8; i++) {
        clip** const r = s_clips[__atomic_fetch_add(&s_clip_hand, 1, __ATOMIC_RELAXED) % CLIP_ROWS];
        for (int k = 0; k < 2; k++) {
            clip* c = __atomic_load_n(&r[k], __ATOMIC_ACQUIRE);
            if (c && now - __atomic_load_n(&c->stamp, __ATOMIC_RELAXED) > 1024 && __atomic_compare_exchange_n(&r[k], &c, 0, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED)) clip_gone(c);
        }
    }
}
ANIM_COLD int clip_new(job* j, const uint8_t* p, uint32_t room, uint32_t from, uint32_t begin, uint32_t ea, clip** r, clip** got)
{
    clip* c;
    const uint32_t left = j->batch_of[(from - BATCH_AT) / BATCH_SPAN].size - (from - BATCH_AT) % BATCH_SPAN, most = left < 0x18000 ? left : 0x18000;
    if (room < most) {                                      /* its lists may lie in the batch's next piece */
        const uint32_t used = j->spare_used;
        const uint8_t* const all = j->mem.find(&j->mem, from, most, 0, &room);
        j->spare_used = used;                               /* the clip has a copy of its own */
        if (!all) return NOT_THERE(j, from);
        p = all;
    }
    if (!clip_read(j, p, room, begin, ea, &c)) return 0;
    const uint32_t now = __atomic_add_fetch(&s_clips_read, 1, __ATOMIC_RELAXED);
    if (__atomic_add_fetch(&s_clip_bytes, c->bytes, __ATOMIC_RELAXED) > CLIP_BYTES) clips_thin_out(now);
    c->stamp = now;
    clip* const in[2] = { __atomic_load_n(&r[0], __ATOMIC_ACQUIRE), __atomic_load_n(&r[1], __ATOMIC_ACQUIRE) };
    int k = 0;                                              /* its own old place, else a free one, else the one not used for longer */
    for (int i = 1; i >= 0; i--) if (!in[i]) k = i;
    if (in[0] && in[1]) k = now - __atomic_load_n(&in[1]->stamp, __ATOMIC_RELAXED) > now - __atomic_load_n(&in[0]->stamp, __ATOMIC_RELAXED);
    for (int i = 0; i < 2; i++) if (in[i] && in[i]->ea == ea && in[i]->begin == begin) k = i;
    clip* const old = __atomic_exchange_n(&r[k], c, __ATOMIC_SEQ_CST);     /* whoever else put one there meanwhile: it goes */
    if (old) clip_gone(old);
    *got = c;
    return 1;
}

/* The clip whose commands begin at the job's address ip, its data counted from `from`. 0 = not understood. It is there until the job ends. */
ANIM_INLINE int clip_get(job* j, uint32_t from, uint32_t ip, clip** got)
{
    uint32_t room;
    const uint8_t* const p = j->mem.find(&j->mem, from, 1, 0, &room);
    const uint32_t begin = ip - from;
    if (__builtin_expect(from < BATCH_AT || !p || begin >= room, 0)) return NOT_THERE(j, from);
    const uint32_t ea = ea_of_last(j, from);
    clip** const r = s_clips[(ea >> 4) * 0x9E3779B1u >> 20];
    for (int k = 0; k < 2; k++) {
        clip* const c = __atomic_load_n(&r[k], __ATOMIC_ACQUIRE);
        if (!c || c->ea != ea || c->begin != begin) continue;
        const uint8_t* const now_there = c->size <= room ? p : j->mem.find(&j->mem, from, c->size, 0, &room);
        if (__builtin_expect(now_there && rsx_wt_same(&c->seen, now_there, c->source, c->sure), 1)) {
            const uint32_t now = __atomic_load_n(&s_clips_read, __ATOMIC_RELAXED);
            if (__atomic_load_n(&c->stamp, __ATOMIC_RELAXED) != now) __atomic_store_n(&c->stamp, now, __ATOMIC_RELAXED);
            *got = c;
            return 1;
        }
        break;                                              /* another one lies there now */
    }
    return clip_new(j, p, room, from, begin, ea, r, got);
}

/* ---- working it out ------------------------------------------------------------------------------------------------- */
/* The joints at `rest` between the frames a and b (NULL if none of them moves), into a pose in work memory. */
static void clip_pose(job* j, const clip* c, const uint8_t* a, const uint8_t* b, __m128 rest, int unit, uint8_t* pose)
{
    for (uint32_t i = 0; i < c->stills; i++) v4_store(pose + c->still_to[i], c->still[i]);
    __m128 (*const v)[2] = j->entry;
    const clip_fields* f = c->fields;
    for (uint32_t i = 0; i < c->entries; i++, f++) {
#if defined(__AVX2__)
        const __m256i both = _mm256_inserti128_si256(_mm256_castsi128_si256(v4_raw(a + c->from[i])), v4_raw(b + c->from[i]), 1);
        const __m256i bits = _mm256_srli_epi32(_mm256_shuffle_epi8(both, _mm256_broadcastsi128_si256(f->pick)), 1);
        const __m256 whole = _mm256_cvtepi32_ps(_mm256_and_si256(bits, _mm256_broadcastsi128_si256(f->keep)));
        _mm256_storeu_ps((float*)v[i], _mm256_fmadd_ps(whole, _mm256_broadcast_ps(&f->scale), _mm256_broadcast_ps(&f->base)));
#else
        for (int s = 0; s < 2; s++) {
            const __m128i bits = _mm_and_si128(_mm_srli_epi32(_mm_shuffle_epi8(v4_raw((s ? b : a) + c->from[i]), f->pick), 1), f->keep);
            v[i][s] = v4_madd(_mm_cvtepi32_ps(bits), f->scale, f->base);
        }
#endif
    }
    if (__builtin_expect(c->sums, 0))
        for (uint32_t i = 1; i < c->entries; i++)
            for (int s = 0; s < 2; s++)
                v[i][s] = _mm_add_ps(v[i][s], pad_shuffle(_mm_castps_si128(v[i - 1][s]), v4_raw(c->before[i])));
    for (uint32_t i = 0; i < c->turns; i++) {
        const clip_turns* const t = &c->turn[i];
        __m128 x[4], y[4], e[4], g[4], q[4];
        for (int l = 0; l < 4; l++) { x[l] = v[t->entry[l]][0]; y[l] = v[t->entry[l]][1]; }
        q4_turn(x);
        q4_turn(y);
        pc_turn(x, e, 0, 0);
        pc_turn(y, g, 0, 0);
        pc_slerp(e, g, rest, CLIP_COSINE, q, 0, 0);
        pc_between(t->a, q, t->b, q, 0, 0);
        if (unit) q4_unit(q);
        q4_turn(q);
        for (uint32_t l = 0; l < t->used; l++) v4_store(pose + t->to[l], q[l]);
    }
    for (uint32_t i = 0; i < c->moves; i++) {
        const __m128* const m = v[c->move[i].entry];
        v4_store(pose + c->move[i].to, pc_lerp(m[0], m[1], rest, 0, 0));
    }
}
/* The same for its loose floats. */
static void clip_floats(const clip* c, const uint8_t* a, const uint8_t* b, __m128 rest, uint8_t* floats)
{
    for (uint32_t i = 0; i < c->still_floats; i++) memcpy(floats + c->still_float[i][0], &c->still_float[i][1], 4);
    const float w = _mm_cvtss_f32(rest);
    for (uint32_t i = 0; i < c->moving_floats; i++) {
        const uint32_t from = c->moving_float[i][1], x = be_u32(a + from), y = be_u32(b + from);
        float f, g;
        memcpy(&f, &x, 4);
        memcpy(&g, &y, 4);
        f += (g - f) * w;
        memcpy(floats + c->moving_float[i][0], &f, 4);
    }
}

#endif
