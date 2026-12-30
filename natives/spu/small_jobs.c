/* small_jobs.c -- small_jobs.h says what for. Here: the description of a job's inputs as its code wants them, and the few things it asks
 * the engine for, for a thread of the game instead of a job thread. */
#include <stdlib.h>

#include "njob.h"
#include "ps3emu/pc_stats.h"
#include "small_jobs.h"
#include "spu_coherency.h"

extern uint8_t* vm_base;
extern void (*g_spu_put_hook)(uint32_t ea, uint32_t size);      /* the GPU side wants to hear of every write */

enum {
    PIECES = 120,               /* a job of more pieces is handed over (fx_pc.h takes 128) */
    PIECE_MOST = 0x4000,
    LIST_EA = 16,               /* stands for the list below, where a job's list has an address: nothing of the game is there */
};
static const small_job* const s_jobs[SMALL_JOB_KINDS] = {
    [SMALL_JOB_PARTICLES] = &small_job_particles, [SMALL_JOB_SPARKS] = &small_job_sparks, [SMALL_JOB_ARCS] = &small_job_arcs,
};
static uint32_t s_limit;                    /* 0 = off */
static uint64_t *s_done, *s_rescued;

static int is_set(const char* name) { const char* const v = getenv(name); return v && *v; }
__attribute__((constructor)) static void read_switch(void)
{
    const char* const v = getenv("PS3_PC_SMALL_JOBS");
    const char* const jobs = getenv("PS3_PC_JOBS");
    const int n = v && *v ? atoi(v) : 1;
    s_limit = n <= 0 ? 0 : n == 1 ? SMALL_JOB_LIMIT : (uint32_t)n;
    /* somebody wants to see the jobs themselves: translated, compared, or only some of them */
    if ((jobs && *jobs && (jobs[0] != '1' || jobs[1])) || is_set("PS3_PC_JOBS_OFF") || is_set("PS3_PC_JOBS_VERIFY")) s_limit = 0;
    pc_switch_add("PS3_PC_SMALL_JOBS", "SPU jobs", "small jobs of the effects are done at once, not handed over", s_limit != 0, NULL);
    s_done = pc_stat_slot("SPU jobs", "small jobs done at once", "blocks of particles, sparks and arcs, by the thread that has them", PC_STAT_COUNT);
    s_rescued = pc_stat_slot("SPU jobs", "jobs done at once: queue full", "the game threw such a block away, with all its particles", PC_STAT_COUNT);
}

typedef struct call_t {
    wws_njob nj;
    uint32_t pieces;
    uint32_t list[2 * PIECES];
} call_t;

static const uint8_t* own_read(wws_njob* nj, uint32_t ea, uint32_t size)
{
    call_t* const c = (call_t*)nj->svc;
    if (__builtin_expect(ea == LIST_EA, 0)) return size <= sizeof c->list ? (const uint8_t*)c->list : NULL;
    return size && spu_native_ea_ok(ea, size) ? vm_base + ea : NULL;
}
/* A line of it that a translated job has reserved: that job has to begin its step anew. */
static void tell(uint32_t ea, uint32_t size)
{
    for (uint32_t a = ea & ~127u, last = (ea + size - 1) & ~127u;; a += 128) {
        if (__builtin_expect(spu_coh_is_reserved(a), 0)) {
            const uint64_t lock = spu_lockline_mask_ea(a);
            spu_lockline_lock_mask(lock);
            spu_coh_notify_write_except(a, NULL);
            spu_lockline_unlock_mask(lock);
        }
        if (a == last) break;
    }
}
static void own_put(wws_njob* nj, uint32_t ea, const uint8_t* src, uint32_t size, const uint8_t* marks)
{
    (void)nj; (void)marks;
    if (!size || (ea & 15u) || !spu_native_ea_ok(ea, size)) return;             /* as the engine does with a transfer that cannot be */
    memcpy(vm_base + ea, src, size);
    tell(ea, size);
    if (g_spu_put_hook) g_spu_put_hook(ea, size);
}
/* The cursors of the frame's memory: job threads and the game's threads step them, too, each in its own way (draw_job.h, draw_add). */
static uint32_t own_add(wws_njob* nj, uint32_t ea, uint32_t v)
{
    (void)nj;
    uint32_t* const p = (uint32_t*)(void*)(vm_base + (ea & ~3u));
    const uint64_t lock = spu_lockline_mask_ea(ea);
    spu_lockline_lock_mask(lock);
    uint32_t was = __atomic_load_n(p, __ATOMIC_RELAXED), old;
    do old = __builtin_bswap32(was);
    while (!__atomic_compare_exchange_n(p, &was, __builtin_bswap32(old + v), 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED));
    if (__builtin_expect(spu_coh_is_reserved(ea & ~127u), 0)) spu_coh_notify_write_except(ea & ~127u, NULL);
    spu_lockline_unlock_mask(lock);
    return old;
}

int small_job_wanted(uint32_t kind) { return s_limit && kind < SMALL_JOB_KINDS && s_jobs[kind] && !g_spu_jobrec_mode; }

int small_job_do(uint32_t kind, const uint8_t* entries, uint32_t count, const uint8_t params[32], int always)
{
    static const wws_job in_no_queue;       /* (a job without an entry is one that is only compared) */
    if (!small_job_wanted(kind)) return 0;
    const small_job* const job = s_jobs[kind];
    call_t c;
    uint32_t bytes = 0;
    c.pieces = 0;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t size, ea, way;
        memcpy(&size, entries + 12 * i, 4); memcpy(&ea, entries + 12 * i + 4, 4); memcpy(&way, entries + 12 * i + 8, 4);
        size = __builtin_bswap32(size);
        if (!(way & __builtin_bswap32(1)) || !size) continue;
        if (bytes < job->settings) {
            if (bytes == job->state) {
                const uint32_t at = __builtin_bswap32(ea);
                if (size != job->settings - job->state || (at & 3u) || !spu_native_ea_ok(at, size)) return 0;
                if (!always && job->work(vm_base + at) > s_limit) return 0;
            } else if (size > job->settings - bytes || (bytes < job->state && size > job->state - bytes)) return 0;
        }
        bytes += size;
        for (uint32_t from = 0; from < size; from += PIECE_MOST) {
            if (c.pieces == PIECES) return 0;
            c.list[2 * c.pieces] = __builtin_bswap32(size - from < PIECE_MOST ? size - from : PIECE_MOST);
            c.list[2 * c.pieces + 1] = __builtin_bswap32(__builtin_bswap32(ea) + from);
            c.pieces++;
        }
    }
    if (bytes < job->settings) return 0;

    memset(&c.nj, 0, sizeof c.nj);
    c.nj.module = -1;
    c.nj.job = &in_no_queue;
    c.nj.buf[0].used = c.nj.buf[0].load = c.nj.buf[0].list = 1;
    c.nj.buf[0].ea = LIST_EA;
    c.nj.buf[0].size = 8 * c.pieces;
    c.nj.params = params;
    c.nj.params_len = 32;
    c.nj.spu = ~0u;
    c.nj.read = own_read; c.nj.put = own_put; c.nj.atomic_add = own_add;
    c.nj.svc = &c;
    if (!job->run(&c.nj)) return 0;
    pc_stat_add(always ? s_rescued : s_done, 1);
    return 1;
}
