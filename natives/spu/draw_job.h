/* draw_job.h -- what the four jobs that list and draw the scene share as PC code on the game's memory (njob.h): the scene walk, the
 * draw lists, the hidden parts and the geometry.
 *
 *   draw_job_on      the switch of one job: its variable = 0 turns it off, and the older way runs
 *   draw_float_begin the PS3's rounding (toward zero, no denormals) while a job computes: the thread that calls has its own
 *   draw_float_nearest the PC's own rounding, without denormals
 *   draw_pieces      an input that the game describes as a list of pieces: where each piece is, without gathering them
 *   draw_result      where the job's results go: the parameters name it behind the counts of buffers and pages
 *   draw_as_ps3      a recording is replayed or the older way runs behind and is compared: write what the PS3 wrote, piece by piece
 *   DRAW_NJOB        SPU_NJOB with the limits for floats (.rel, .abs), where njob.h knows them; without them a replay is given its own
 *                    (PS3_JOBREPLAY_FTOL, _FABS_NANO)
 *   draw_add         a step of a shared counter that holds against the game's threads as well
 *   draw_written     bytes the job wrote straight to their place: what a PUT does besides copying
 */
#ifndef NATIVES_SPU_DRAW_JOB_H
#define NATIVES_SPU_DRAW_JOB_H

#include <stdlib.h>

#include "njob.h"
#include "ps3emu/pc_stats.h"
#include "spu_coherency.h"

extern void (*g_spu_put_hook)(uint32_t ea, uint32_t size);      /* the GPU side wants to hear of every write */

#ifdef WWS_NMOD_MARKED
#define DRAW_NJOB(module, name, run, lists, flags, ...) SPU_NJOB(module, name, run, lists, flags, __VA_ARGS__)
#else
#define DRAW_NJOB(module, name, run, lists, flags, ...) SPU_NJOB(module, name, run, lists, flags)
#endif

typedef struct draw_switch { const char *env, *what; volatile int state; } draw_switch;      /* state: 0 not asked yet, 1 off, 2 on */

static inline int draw_job_on(draw_switch* s)
{
    int v = __atomic_load_n(&s->state, __ATOMIC_ACQUIRE);
    if (__builtin_expect(!v, 0)) {
        const char* const e = getenv(s->env);
        int none = 0;
        v = e && e[0] == '0' && !e[1] ? 1 : 2;
        if (__atomic_compare_exchange_n(&s->state, &none, v, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            pc_switch_add(s->env, "Scene", s->what, v == 2, NULL);
    }
    return v == 2;
}

static inline unsigned draw_float_begin(void)
{
    const unsigned was = _mm_getcsr();
    _mm_setcsr(was | SPU_MXCSR_RZFZ);
    return was;
}
/* The PC's rounding (to nearest), and no time lost on denormals. */
static inline unsigned draw_float_nearest(void)
{
    const unsigned was = _mm_getcsr();
    _mm_setcsr((was & ~0x6000u) | 0x8040u);
    return was;
}
static inline void draw_float_end(unsigned was) { _mm_setcsr(was); }

typedef struct draw_piece { uint32_t ea, size; const uint8_t* p; } draw_piece;

/* The pieces of set `set`, those of size 0 left out. -1 = not a list, more than max of them, or one that cannot be read. */
static inline int draw_pieces(wws_njob* nj, uint32_t set, draw_piece* to, int max)
{
    const wws_nbuf* const b = &nj->buf[set];
    if (!b->used || !b->load || !b->list || !b->size || (b->size & 7u)) return -1;
    const uint8_t* const l = nj->read(nj, b->ea, b->size);
    if (!l) return -1;
    int n = 0;
    for (uint32_t o = 0; o < b->size; o += 8) {
        uint32_t size, ea;
        memcpy(&size, l + o, 4);
        memcpy(&ea, l + o + 4, 4);
        size = __builtin_bswap32(size) & 0x7FFFu;
        if (!size) continue;
        if (n == max) return -1;
        to[n].ea = __builtin_bswap32(ea);
        to[n].size = size;
        to[n].p = nj->read(nj, to[n].ea, size);
        if (!to[n].p) return -1;
        n++;
    }
    return n;
}

static inline uint32_t draw_result(const wws_njob* nj)
{
    uint32_t ea;
    if (!nj->params || nj->params_len < 12) return 0;
    memcpy(&ea, nj->params + 8, 4);
    return __builtin_bswap32(ea);
}

static inline int draw_as_ps3(const wws_njob* nj) { return !nj->job || nj->capture; }

/* *ea += v; the value before. The game's threads step some of these counters, too: its command writer takes its blocks from the one that
 * the draw lists take theirs from. Their compare-and-swap asks for the line's lock only where the line is marked, and only a translated job
 * marks one. So the step is one atomic for them, besides being under the lock for the translated jobs: a load and a store there
 * lost the game's step in between, and one block of commands was given out twice. */
typedef struct draw_step { uint32_t at, v, old; } draw_step;
static inline void draw_step_fn(uint8_t* line, void* arg)
{
    draw_step* const s = (draw_step*)arg;
    uint32_t* const p = (uint32_t*)(void*)(line + s->at);
    uint32_t was = __atomic_load_n(p, __ATOMIC_RELAXED);
    do s->old = __builtin_bswap32(was);
    while (!__atomic_compare_exchange_n(p, &was, __builtin_bswap32(s->old + s->v), 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED));
}
static inline uint32_t draw_add(wws_njob* nj, uint32_t ea, uint32_t v)
{
    if (draw_as_ps3(nj)) return nj->atomic_add(nj, ea & ~3u, v);
    draw_step s = { ea & 124u, v, 0 };
    nj->line_update(nj, ea & ~3u, draw_step_fn, &s);
    return s.old;
}

/* Whoever reserved a line of it loses the reservation, and the GPU side hears of it. */
static inline void draw_written(uint32_t ea, uint32_t size)
{
    if (!size) return;
    for (uint32_t a = ea & ~127u, last = (ea + size - 1) & ~127u;; a += 128) {
        if (__builtin_expect(spu_coh_is_reserved(a), 0)) {
            const uint64_t lock = spu_lockline_mask_ea(a);
            spu_lockline_lock_mask(lock);
            spu_coh_notify_write_except(a, NULL);
            spu_lockline_unlock_mask(lock);
        }
        if (a == last) break;
    }
    if (g_spu_put_hook) g_spu_put_hook(ea, size);
}

#endif
