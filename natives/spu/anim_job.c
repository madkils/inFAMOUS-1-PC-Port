/* anim_job.c -- the animation job on the game's memory: poses of characters and objects, and the matrices that draw them.
 *
 * The job is an interpreter of byte-coded commands (what they are for: jobmod_6cbbde2f1bfc.c). Its input is a chain of batches,
 * each gathered from 25 to 45 places of the game's memory. The PS3 copied a batch into the SPU's local store while it worked on the
 * one before, kept room for both, and sent the results back through a third buffer. Here nothing is copied: a batch is a table of
 * where its pieces lie (anim_job.h), lists, frames and bind matrices are read there, and only poses and matrices on their way have
 * memory of their own, in the PC's byte order.
 *
 * What else is not done any more:
 *   anim_clip.h   an animation's commands and lists are decoded once, not every frame; the decoded form is kept as long as the bytes
 *                 stay the same
 *   anim_pose.h   a pose nobody asks for is not worked out: one at weight 0, one covered by the next; at weight 1 it is written
 *                 straight into the pose it goes to
 *   anim_rig.h    the joint chain and the matrices for the renderer, without estimates and their refinement
 *   anim_ahead.h  a person's rig is worked out twice in a job; of the first time only what somebody reads is left
 * Modules the game loads with a batch (springs, limbs, looking at things) are C functions (anim_module.h), all 13 of them.
 *
 * All commands seen in the game are here, and those of the original that were not seen, except 04 (the original's cannot return from
 * it), 0D, 0E, 12 to 15, 17, 1A, 1C, 1D, 27, 2A, 30, 32, 35, 3A and 3D. The job is given back (nothing is written then, and the
 * older way does all of it) for: such a command, a module without a C function, an address outside of the job's memory, an animation
 * of a form that was never seen. The first time for each reason there is a line in the log. A joint whose numbers are none stays where
 * its parent is (anim_rig.h, mend_chain): nothing that is not finite gets into a matrix.
 *
 * Limits. Whole numbers, addresses, masks and the places of frames are the same. How far a time is between two frames: within 0.0001
 * of a frame. Scales, positions and loose floats of an animation: 1 part in 10^6; the original cuts where this rounds. Parts of a
 * joint's quaternion: 0.00001 as a rule, 0.0001 at most, because the original blends with estimated roots and sines; the sign of all
 * four may be the other one (the same rotation).
 * Measured with 328 recorded jobs of the game, 23000 joints of characters 25000 to 70000 units (about centimetres) from the world's
 * origin, where a float has steps of 0.002 to 0.008: a joint's place 0.0014 off as a rule and 0.016 at most, parts of its rotation
 * 0.0005 at most. A matrix that is bound to a joint has the way to the joint's place in the model in it, up to 250 units, so its
 * last row is off by up to 0.09, and that much of it is not seen: at the joint itself it is 0.02 at most. Hanging chains, and what
 * hangs on them, are off by more, up to 0.9: there the original's own last bits decide (anim_chain.c).
 * Nothing else is taken over from the frame before but what the game hands in, so nothing can drift. The limits at the end of this
 * file are for the replay: a small number in a position is off by as much as a large one, which is what .abs is for. One recorded job
 * in six goes beyond them: by a hanging chain, by the last row of a bound matrix, or by a limb that is stretched out straight, where
 * the original leaves 0.0003 of a turn and this way none.
 *
 * PS3_PC_ANIM=0 turns this way off. PS3_PC_ANIM_AHEAD=0: nothing of a rig is left out; =2: every job both ways, and compared. */
#include <stdio.h>
#include <stdlib.h>
#include "njob.h"
#include "anim_rig.h"
#include "anim_ahead.h"

enum { MODULE_HEAD = 0x30 };        /* a module's first bytes are made anew for each batch; from here on they lie in the game's program */

/* ---- memory --------------------------------------------------------------------------------------------------------- */
/* Bytes of a result nobody writes stay what they are in the game's memory. */
static void result_fill(job* j, result* r)
{
    r->filled = 1;
    uint8_t* const to = (uint8_t*)j->results_room + (r->at - RESULTS_AT);
    const uint8_t* const old = j->nj->read(j->nj, r->ea, r->size);
    if (old) memcpy(to, old, r->size); else memset(to, 0, r->size);
}
static uint8_t* find_result(job* j, uint32_t at, uint32_t size, int write, uint32_t* room)
{
    for (uint32_t i = j->results; i-- > 0; ) {
        result* const r = &j->result_of[i];
        const uint32_t into = at - r->at;
        if (into >= r->size) continue;
        if (size > r->size - into) return 0;
        if (!r->filled) {
            if (write && !j->in_module && into == 0 && size == r->size) r->filled = 1;
            else result_fill(j, r);
        }
        *room = r->size - into;
        return (uint8_t*)j->results_room + (at - RESULTS_AT);
    }
    return 0;
}
static uint8_t* job_find(anim_mem* m, uint32_t at, uint32_t size, int write, uint32_t* room)
{
    job* const j = (job*)(void*)m;
    *room = 0;
    if (at < BATCH_AT) {
        if (!in_work(j, at, size)) return find_result(j, at, size, write, room);
        *room = m->work_at + m->work_size - at;
        return work_ptr(j, at);
    }
    const uint32_t which = (at - BATCH_AT) / BATCH_SPAN, into = (at - BATCH_AT) % BATCH_SPAN;
    if (write || which >= j->batches) return 0;
    const batch* const b = &j->batch_of[which];
    if (into >= b->size || size > b->size - into) return 0;
    uint32_t i = j->piece_hint;                             /* the same piece as last time, or the one it is in */
    if (i - b->first >= b->count || into - j->pieces[i].at >= j->pieces[i].size) {
        uint32_t low = b->first, high = b->first + b->count;
        while (high - low > 1) {
            const uint32_t mid = (low + high) / 2;
            if (j->pieces[mid].at <= into) low = mid; else high = mid;
        }
        j->piece_hint = i = low;
    }
    const piece* p = &j->pieces[i];
    *room = p->size - (into - p->at);
    if (__builtin_expect(size <= *room, 1)) return (uint8_t*)(uintptr_t)(p->p + (into - p->at));
    /* it runs over the end of a piece: put together */
    if (j->spare_used + size + 16 > SPARE_ROOM) return 0;
    uint8_t* const copy = (uint8_t*)j->spare + j->spare_used;
    j->spare_used += (size + 31) & ~15u;
    for (uint32_t done = 0; done < size; p++) {
        const uint32_t from = into + done - p->at, some = p->size - from < size - done ? p->size - from : size - done;
        memcpy(copy + done, p->p + from, some);
        done += some;
    }
    *room = size;
    return copy;
}

/* The pieces of a batch: a list of { size, address }, 8 bytes each, that lies at `list` and may have been completed by the job
 * itself (patch). Neighbours that are neighbours in the game's memory too become one. A piece begins at a quadword; one of less than
 * 16 bytes (there are some of 8) has a quadword of its own, whose rest nobody reads: here it is 0. */
static int read_batch(job* j, const uint8_t* l, uint32_t list, uint32_t size)
{
    if (j->batches == MAX_BATCHES || (size & 7u) || size == 0 || j->pieces_used + size / 8 > MAX_PIECES) return gives_up(j, "a batch too large", size);
    piece* const p = &j->pieces[j->pieces_used];
    uint32_t n = 0, at = 0, patched = 0;
    for (uint32_t i = 0; i < size; i += 8) {
        const uint32_t bytes = be_u16(l + i + 2) & 0x7FFFu;
        uint32_t ea = be_u32(l + i + 4);
        for (uint32_t k = 0; k < j->patches; k++) if (j->patch[k].at == list + i + 4) { ea = j->patch[k].value; patched++; }
        if ((ea & 15u) || ((bytes & 15u) && bytes > 16) || l[i]) return gives_up(j, "a batch's list of another kind", ea);
        if (!bytes) continue;
        if (bytes < 16) {
            const uint8_t* const few = j->nj->read(j->nj, ea, bytes);
            if (!few || j->spare_used + 16 > SPARE_ROOM) return gives_up(j, "memory that cannot be read", ea);
            uint8_t* const copy = (uint8_t*)j->spare + j->spare_used;
            j->spare_used += 16;
            memset(copy, 0, 16);
            memcpy(copy, few, bytes);
            p[n++] = (piece){ at, 16, ea, copy };
            at += 16;
            continue;
        }
        p[n++] = (piece){ at, bytes, ea, 0 };
        at += bytes;
    }
    if (patched != j->patches) return gives_up(j, "a frame's address for another place", j->patches);
    if (n == 0 || at > BATCH_SPAN) return gives_up(j, "a batch too large", at);
    j->patches = 0;
    uint32_t made = 0;
    for (uint32_t i = 0, end; i < n; i = end) {
        uint32_t bytes = p[i].size;
        end = i + 1;
        if (p[i].p) { p[made++] = p[i]; continue; }
        for (; end < n && !p[end].p && p[end].ea == p[i].ea + bytes; end++) bytes += p[end].size;
        const uint8_t* const whole = j->nj->read(j->nj, p[i].ea, bytes);
        if (whole) { p[made++] = (piece){ p[i].at, bytes, p[i].ea, whole }; continue; }
        for (; i < end; i++) {
            const uint8_t* const one = end - i > 1 || bytes != p[i].size ? j->nj->read(j->nj, p[i].ea, p[i].size) : 0;
            if (!one) return gives_up(j, "memory that cannot be read", p[i].ea);
            p[made++] = (piece){ p[i].at, p[i].size, p[i].ea, one };
        }
    }
    /* The batch before this one is worked on first: time for the beginnings of the pieces to come from memory */
    for (uint32_t i = 0; i < made; i++) for (uint32_t o = 0; o < p[i].size && o < 256; o += 64) _mm_prefetch((const char*)p[i].p + o, _MM_HINT_T0);
    j->batch_of[j->batches++] = (batch){ j->pieces_used, made, at };
    j->pieces_used += made;
    return 1;
}

/* ---- results, copies, modules --------------------------------------------------------------------------------------- */
/* 03: room for a result, which the third base address points to from now on, and where it goes. */
static int cmd_result(job* j)
{
    const uint32_t size = j->h[0], ea = word_arg(j, 1);
    if (size == 0 || (size & 15u) || j->results == MAX_RESULTS || j->results_used + size > RESULTS_ROOM) return gives_up(j, "a result too large", size);
    if ((ea & 15u) || ea == 0) return gives_up(j, "a result for an odd place", ea);
    j->base[2] = RESULTS_AT + j->results_used;
    j->result_of[j->results++] = (result){ j->base[2], size, ea, 0 };
    j->results_used += size;
    return 1;
}

/* 08: a copy of whole quadwords. A module that would be copied is only remembered: its code is not needed. */
static int cmd_copy(job* j)
{
    const uint32_t size = (j->h[0] + 15u) & ~15u, from = address(j, 1), to = address(j, 2);
    if (!aligned(j->h[1] | j->h[2])) return ODD_ARGUMENT(j);
    if (size == 0) return 1;
    bytes_in s;
    if (from >= BATCH_AT && size > MODULE_HEAD && list_at(j, from + MODULE_HEAD, 1)) {
        const uint32_t module = ea_of_last(j, from + MODULE_HEAD) - MODULE_HEAD;
        if (module >> 16 == 0x67 || module >> 16 == 0x68) {
            if (!anim_module_find(module)) return gives_up(j, "a module without PC code", module);
            if (j->copies == MAX_COPIES) return gives_up(j, "too many modules", module);
            j->copy[j->copies].at = to;
            j->copy[j->copies].size = size;
            j->copy[j->copies++].module = module;
            return 1;
        }
    }
    if (!bytes_at(j, from, size, &s)) return NOT_THERE(j, from);
    bytes_out d;
    if (!bytes_to(j, to, size, &d)) return NOT_THERE(j, to);
    if (in_work(j, from, size) == in_work(j, to, size)) { memmove(d.p, s.p, size); return 1; }
    for (uint32_t i = 0; i < size; i += 16) _mm_storeu_si128((__m128i*)(void*)(d.p + i), _mm_shuffle_epi8(v4_raw(s.p + i), V4_SWAP));
    return 1;
}
/* 09: a copy of bytes; the last argument has the lower four bits of both addresses. */
static int cmd_copy_bytes(job* j)
{
    const uint32_t size = j->h[0], s_in = j->h[3] >> 8 & 15u, d_in = j->h[3] & 15u, from = address(j, 1), to = address(j, 2);
    if (!aligned(j->h[1] | j->h[2]) || s_in < d_in) return ODD_ARGUMENT(j);
    if (size == 0) return 1;
    bytes_in s;
    bytes_out d;
    if (!bytes_at(j, from, s_in + size, &s)) return NOT_THERE(j, from);
    if (!bytes_to(j, to, d_in + size, &d)) return NOT_THERE(j, to);
    const uint32_t sx = in_work(j, from, 1) ? 3 : 0, dx = in_work(j, to, 1) ? 3 : 0;     /* a word's bytes the other way round */
    if (!sx && !dx) { memmove(d.p + d_in, s.p + s_in, size); return 1; }
    if (sx && dx && from < to + d_in + size && to < from + s_in + size) return ODD_ARGUMENT(j);
    for (uint32_t i = 0; i < size; i++) d.p[(d_in + i) ^ dx] = s.p[(s_in + i) ^ sx];
    return 1;
}

/* 06: a module, with 16 bytes of arguments. */
static int cmd_module(job* j)
{
    const uint32_t at = address(j, 0), args = address(j, 1);
    if (!aligned(j->h[0] | j->h[1])) return ODD_ARGUMENT(j);
    uint32_t module = 0;
    if (at >= BATCH_AT) {
        if (list_at(j, at + MODULE_HEAD, 1)) module = ea_of_last(j, at + MODULE_HEAD) - MODULE_HEAD;
    } else for (uint32_t i = j->copies; i-- > 0 && !module; ) if (at - j->copy[i].at < j->copy[i].size) module = j->copy[i].module + (at - j->copy[i].at);
    const anim_module_fn fn = module ? anim_module_find(module) : 0;
    if (!fn) return gives_up(j, "a module without PC code", module);
    const uint8_t* const a = list_at(j, args, 16);
    if (!a || in_work(j, args, 16)) return NOT_THERE(j, args);
    const anim_call c = { &j->mem, { j->base[0], j->base[1], j->base[2], j->base[3] }, a };
    if (j->lates) for (uint32_t i = 0; i < 8; i++) touch_through(j, anim_arg_address(&c, i));
    j->in_module = 1;
    const int done = fn(&c);
    j->in_module = 0;
    return done ? 1 : gives_up(j, "a module's own reasons", module);
}

/* ---- the interpreter ------------------------------------------------------------------------------------------------ */
enum { LIST_MAIN, LIST_PROLOGUE, LIST_SUB };
static int run_list(job* j, uint32_t ip, int kind);

/* Command 1: on to the batch that is there already; the one after it is read, whose list lies in this one. A batch may have a
 * prologue: commands that complete that list first (which frame of an animation is needed, and where it lies). */
static int next_batch(job* j, uint32_t* ip)
{
    if (j->now == j->batches) return gives_up(j, "a batch behind the last one", j->now);
    const uint32_t slot = BATCH_AT + BATCH_SPAN * j->now++, more = j->head[1], prologue = j->head[2];
    *ip = slot + j->head[0];
    j->base[0] = j->base[3] = slot;
    if (!more) return 1;
    const uint8_t* const h = list_at(j, slot + more, 16);
    if (!h) return NOT_THERE(j, slot + more);
    for (uint32_t i = 0; i < 4; i++) j->head[i] = be_u32(h + 4 * i);
    const uint32_t list = slot + more + 16;
    if (prologue) {
        uint32_t base[4];
        memcpy(base, j->base, sizeof base);
        j->base[3] = list;
        if (!run_list(j, slot + prologue, LIST_PROLOGUE)) return 0;
        memcpy(j->base, base, sizeof base);
    }
    const uint8_t* const l = list_at(j, list, j->head[3]);
    return l ? read_batch(j, l, list, j->head[3]) : NOT_THERE(j, list);
}

static int command(job* j, uint32_t op)
{
    switch (op) {
    case 0x03: return cmd_result(j);
    case 0x05: case 0x07: return 1;                         /* a module begins, and ends: it keeps nothing between its calls */
    case 0x06: return cmd_module(j);
    case 0x08: return cmd_copy(j);
    case 0x09: return cmd_copy_bytes(j);
    case 0x0A: return cmd_set_parts(j);
    case 0x1F: return cmd_new_pose(j);
    case 0x20: return cmd_mirror_pose(j);
    case 0x21: return cmd_mirror_floats(j);
    case 0x22: return cmd_blend_poses(j);
    case 0x23: return cmd_blend_floats(j);
    case 0x24: return cmd_fill_joints(j);
    case 0x25: return cmd_fill_floats(j);
    case 0x26: return cmd_new_matrices(j);
    case 0x28: return cmd_chain(j);
    case 0x29: return cmd_angles(j);
    case 0x2B: return cmd_floats_to_values(j);
    case 0x2C: return cmd_values_to_turns(j);
    case 0x2D: return cmd_values_to_places(j);
    case 0x2E: return cmd_values_to_floats(j);
    case 0x2F: return cmd_copy_values(j);
    case 0x31: return cmd_curves(j);
    case 0x33: return cmd_follow_places(j);
    case 0x34: return cmd_follow_turns(j);
    case 0x36: return cmd_pick_words(j);
    case 0x37: return cmd_place(j);
    case 0x38: return cmd_place_bound(j);
    case 0x39: return cmd_place_rows(j);
    case 0x3B: return cmd_joint_columns(j);
    case 0x3C: return cmd_key_frame(j);
    default:   return gives_up(j, "a command that is not PC code", op);
    }
}

/* The bytes of the commands from ip on, at least 18 of them or up to the end of the batch. */
ANIM_INLINE const uint8_t* code_at(job* j, uint32_t ip)
{
    if (__builtin_expect(ip - j->code_at < j->code_room, 1)) return j->code + (ip - j->code_at);
    uint32_t room;
    const uint8_t* p = j->mem.find(&j->mem, ip, 1, 0, &room);
    if (!p || ip < BATCH_AT) return 0;
    if (room >= 18) { j->code = p; j->code_at = ip; j->code_room = room - 17; return p; }
    for (uint32_t n = 18; n >= 2; n -= 2) if ((p = j->mem.find(&j->mem, ip, n, 0, &room)) != 0) {
        uint8_t* const copy = (uint8_t*)j->spare + j->spare_used;       /* with zeros behind it */
        if (j->spare_used + 32 > SPARE_ROOM) return 0;
        j->spare_used += 32;
        memset(copy, 0, 32);
        memcpy(copy, p, n);
        return copy;
    }
    return 0;
}

static int run_list(job* j, uint32_t ip, int kind)
{
    const __m128i swap = _mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14);
    if (++j->depth > 8) return gives_up(j, "lists in lists", j->depth);
    if (kind == LIST_MAIN && !next_batch(j, &ip)) return 0;
    for (;;) {
        const uint8_t* const p = code_at(j, ip);
        if (!p || (ip & 1u) || ++j->steps > 100000) return NOT_THERE(j, ip);
        const uint32_t n = p[0], op = p[1];
        const __m128i h = _mm_shuffle_epi8(v4_raw(p + 2), swap);
        _mm_storeu_si128((__m128i*)(void*)&j->h[0], _mm_cvtepu16_epi32(h));
        _mm_storeu_si128((__m128i*)(void*)&j->h[4], _mm_cvtepu16_epi32(_mm_srli_si128(h, 8)));
        j->op = op;
        if (n > 8) return gives_up(j, "a command that is not PC code", op);
        const uint32_t next = ip + 2 + 2 * n;
        if (op == 0) break;
        if (op == 1) {
            if (kind == LIST_PROLOGUE) break;
            if (kind == LIST_SUB) return gives_up(j, "a new batch in a list", ip);
            if (!next_batch(j, &ip)) return 0;
            continue;
        }
        if (op == 2) {
            const uint32_t first = j->base[0], last = j->base[3], frame = address(j, 1);
            if (!aligned(j->h[0] | j->h[1])) return ODD_ARGUMENT(j);
            j->base[0] = address(j, 0);
            j->base[3] = frame;
            j->back_ip = next; j->back_base0 = first; j->back_base3 = last;
            if (!run_list(j, j->base[0], LIST_SUB)) return 0;
            j->base[0] = first;
            j->base[3] = last;
            ip = next;
            continue;
        }
        if (is_clip_command(op)) {
            if (!run_clip(j, ip, j->h[1], &ip)) return 0;
            continue;
        }
        if (op == 0x29 && !j->ahead) {                      /* the first rule of a rig: what of all that comes does somebody read? */
            j->ahead = 1;
            if (j->depth == 1 ? kind == LIST_MAIN : j->depth == 2 && kind == LIST_SUB) {
                look_ahead(j, ip, kind == LIST_SUB);
                j->shorter = j->plans != 0;
            }
        }
        if (j->plans && j->plan[j->plans - 1].ip == ip) {
            const plan* const p_ = &j->plan[--j->plans];
            if (p_->list && !chain_of(j, p_->list, p_->groups)) return 0;
        } else if (!command(j, op)) return 0;
        ip = next;
    }
    j->depth--;
    return 1;
}

/* ---- the job -------------------------------------------------------------------------------------------------------- */
static uint32_t s_jobs, s_given_back, s_done;
static struct { const char* why; uint32_t what; } s_told[32];
static uint32_t s_told_count;

/* Every way out of here without a result comes through this: a job that never runs must not look like one that is always right. */
ANIM_COLD int given_back(wws_njob* nj, const char* why, uint32_t what, uint32_t op)
{
    nj->fallback |= 1;                                      /* the job manager counts and names it, too */
    nj->bad_op = op;
    const uint32_t back = __atomic_add_fetch(&s_given_back, 1, __ATOMIC_RELAXED), all = __atomic_load_n(&s_jobs, __ATOMIC_RELAXED);
    const int module = op == 6 || op == 8 || what >> 16 == 0x67 || what >> 16 == 0x68;       /* each module has its own line */
    const uint32_t n = __atomic_load_n(&s_told_count, __ATOMIC_ACQUIRE);
    for (uint32_t i = 0; i < n && i < 32; i++) if (s_told[i].why == why && (!module || s_told[i].what == what)) return 0;
    const uint32_t k = __atomic_fetch_add(&s_told_count, 1, __ATOMIC_ACQ_REL);
    if (k >= 32) return 0;
    s_told[k].why = why;
    s_told[k].what = what;
    fprintf(stderr, "[animation] a job goes the older way: %s (0x%X, command %02X); %u of %u so far\n", why, what, op, back, all);
    return 0;
}
static int switched_on(void)
{
    static int s_on = -1;
    int on = __atomic_load_n(&s_on, __ATOMIC_RELAXED);
    if (on >= 0) return on;
    const char* const p = getenv("PS3_PC_ANIM");
    on = !(p && p[0] == '0');
    __atomic_store_n(&s_on, on, __ATOMIC_RELAXED);
    return on;
}

/* PS3_PC_ANIM_AHEAD: 0 = all of a rig is worked out, read or not, 2 = every job both ways, and the results compared */
static int s_ahead_mode = -1;
static uint32_t s_ahead_checked, s_ahead_shorter, s_ahead_wrong;
static int ahead_mode(void)
{
    int mode = __atomic_load_n(&s_ahead_mode, __ATOMIC_RELAXED);
    if (mode >= 0) return mode;
    const char* const p = getenv("PS3_PC_ANIM_AHEAD");
    mode = p && p[0] == '0' ? 0 : p && p[0] == '2' ? 2 : 1;
    __atomic_store_n(&s_ahead_mode, mode, __ATOMIC_RELAXED);
    return mode;
}

/* The whole job up to its results, which lie in results_room then. ahead = 0: nothing is left out. 0 = given back, why is in j */
static int work_out(job* j, wws_njob* nj, int ahead)
{
    const uint32_t size = nj->buf[0].size;                  /* set 0: the list of the first batch. The rest is the job's own business */
    j->nj = nj;
    j->mem = (anim_mem){ (uint8_t*)j->work_room, WORK_AT - WORK_FRONT, WORK_FRONT + WORK_ROOM, 0xFFFFFFFFu, 1, job_find };
    j->why = "";
    j->what = j->op = 0;
    j->batches = j->now = j->pieces_used = j->piece_hint = j->results_used = j->results = j->spare_used = 0;
    j->patches = j->copies = j->lates = j->steps = j->depth = j->code_at = j->code_room = 0;
    j->in_module = 0;
    j->ahead = !ahead;
    j->plans = 0;
    j->shorter = 0;
    j->base[0] = j->base[2] = j->base[3] = 0;               /* 2: until there is a result nothing lies there */
    j->base[1] = WORK_AT;

    /* The character itself, as an entry in front of the first joint: scale 1, not turned, at its own place. A module whose joint
     * hangs on it reads the scale; it is the one the joint chain gives matrix 0 */
    uint8_t* const self = work_ptr(j, WORK_AT - JOINT);
    v4_store(self, v4_all(1.0f));
    v4_store(self + 16, _mm_setr_ps(0.0f, 0.0f, 0.0f, 1.0f));
    v4_store(self + 32, _mm_setr_ps(0.0f, 0.0f, 0.0f, 1.0f));

    clips_open(j);
    const uint8_t* const list = nj->read(nj, nj->buf[0].ea, size);
    int done = list ? read_batch(j, list, 0, size) : NOT_THERE(j, nj->buf[0].ea);
    if (done) {
        const uint8_t* const head = list_at(j, BATCH_AT, 16);
        if (!head) done = NOT_THERE(j, BATCH_AT);
        else {
            for (uint32_t i = 0; i < 4; i++) j->head[i] = be_u32(head + 4 * i);
            done = run_list(j, 0, LIST_MAIN);
        }
    }
    j->lates = 0;                                           /* nobody asked for these */
    clips_close(j);
    return done;
}
/* Both ways, for the check: the results of the complete one stay. */
ANIM_COLD int work_out_both(job* j, wws_njob* nj)
{
    if (!work_out(j, nj, 1)) return work_out(j, nj, 0);
    const int shorter = j->shorter;
    const uint32_t size = j->results_used, results = j->results;
    uint8_t* const first = (uint8_t*)malloc(size + 1);
    if (first) memcpy(first, j->results_room, size);
    const int done = work_out(j, nj, 0);
    if (first) {
        uint32_t off = 0, at = 0;
        for (uint32_t i = 0; done && i < results; i++) {
            const result* const r = &j->result_of[i];
            if (r->filled && memcmp(first + (r->at - RESULTS_AT), (const uint8_t*)j->results_room + (r->at - RESULTS_AT), r->size)) { off++; at = r->ea; }
        }
        const int other = !done || size != j->results_used || results != j->results || off;
        const uint32_t n = __atomic_add_fetch(&s_ahead_checked, 1, __ATOMIC_RELAXED), some = __atomic_add_fetch(&s_ahead_shorter, (uint32_t)shorter, __ATOMIC_RELAXED);
        const uint32_t wrong = __atomic_add_fetch(&s_ahead_wrong, (uint32_t)other, __ATOMIC_RELAXED);
        if ((other && wrong <= 20) || n % 20000 == 0)
            fprintf(stderr, "[animation] look ahead: %u jobs worked out both ways, %u with something left out, %u different%s (%08X)\n", n, some, wrong, other ? ", this one too" : "", at);
    }
    free(first);
    return done;
}

static int animation(wws_njob* nj)
{
    static _Thread_local job* t_job;                        /* 1 MB for each thread that runs jobs */
    __atomic_add_fetch(&s_jobs, 1, __ATOMIC_RELAXED);
    if (!switched_on()) return given_back(nj, "PS3_PC_ANIM=0", 0, 0);
    if (!t_job) {
        if (!(t_job = (job*)malloc(sizeof(job)))) return given_back(nj, "no memory for a thread's job", (uint32_t)sizeof(job), 0);
        t_job->kept_next = 0;
        memset(t_job->kept, 0, sizeof t_job->kept);
        clips_new_thread(t_job);
    }
    job* const j = t_job;
    if (!nj->buf[0].ea || !nj->buf[0].size) return given_back(nj, "a job without a list", nj->buf[0].ea, 0);
    const int mode = ahead_mode(), done = mode == 2 ? work_out_both(j, nj) : work_out(j, nj, mode);
    if (done)
        for (uint32_t i = 0; i < j->results; i++) {         /* neighbours in the game's memory go together */
            const result* const r = &j->result_of[i];
            uint32_t bytes = r->size;
            if (!r->filled) continue;
            while (i + 1 < j->results && j->result_of[i + 1].filled && j->result_of[i + 1].ea == r->ea + bytes) bytes += j->result_of[++i].size;
            nj->put(nj, r->ea, (const uint8_t*)j->results_room + (r->at - RESULTS_AT), bytes, 0);
        }
    if (!done) return given_back(nj, j->why, j->what, j->op);
    if (!__atomic_load_n(&s_done, __ATOMIC_RELAXED) && !__atomic_exchange_n(&s_done, 1, __ATOMIC_RELAXED))
        fprintf(stderr, "[animation] the first job is done on the game's memory (PS3_PC_ANIM=0: the older way)\n");
    return 1;
}

static const char* const s_reasons[] = { "what the [animation] line says", 0 };
SPU_NJOB(jobmod_6cbbde2f1bfc_e9d68, "animation", animation, 1, WWS_NMOD_ANY_ORDER | WWS_NMOD_ANY_SPLIT | WWS_NMOD_WITH_PARTS, .rel = 2e-4f, .abs = 5e-3f,
         .reasons = s_reasons)
