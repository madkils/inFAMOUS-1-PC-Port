/* jobmod_8be4e1baa334.c -- the hidden parts job: takes the triangles of switched-off object parts out of finished draws.
 *
 * WHAT THE JOB DOES
 * The draw list job (jobmod_e8de8458194f.c) has written the frame's GPU commands. For every object that may have hidden
 * parts it has also left a 112-byte record: which parts are visible (64 bits), where the draw's index list is, a list
 * with the part number of each triangle, and where the draw's commands are. Six of these jobs then share the records of a
 * pass, each taking the next one with an atomic add. For a record of the job's own pass and bucket:
 *
 *   1. keep the triangles whose part is visible, in their order;
 *   2. nothing left out: the draw stays as it is. Else: write the shorter list into memory from an atomic counter (128
 *      bytes at a time), and write over the draw's commands: the new list's address, the draw in batches of 256 indices,
 *      and NOPs for the batches that are no longer needed.
 *
 * A record can also ask for a test of each triangle against the view (bit 0 of its flags). No recorded job had one: such
 * a record is handed to the translated function (0x5FD0), which does all of it.
 * At the end 16 bytes of counts go back to main memory: records, lists written, and two of the view test. Nobody reads them.
 *
 * TWO WAYS IN
 *   hidden_job      on the game's memory (njob.h), the way of the game. Of 60 recorded jobs 52 had no record: such a job ends
 *                   after a look at the counter. In the others nine draws in ten need no list at all: their batches name the
 *                   visible runs of the object's own list (draw_hidden.h), and only these words of the draw are written. The
 *                   rest get the shorter list, written once, where the GPU reads it.
 *                   PS3_PC_HIDDEN=0 turns it off. PS3_PC_HIDDEN_RUNS=0: always the shorter list.
 *                   With the direct draw lists even that is rare: they write such a draw with its runs from the start and leave
 *                   no record.
 *   hidden_parts_job  inside the translated job, at its entry 0x67D0: the C start-up code (it cleared 512 bytes and ran two
 *                   constructors whose results nobody reads), main (0x5408, 0x6388: three buffers from the job manager, the
 *                   counts' PUT) and the loop (0x6180). While jobs are recorded or replayed (g_spu_jobrec_mode) every DMA
 *                   command, tag wait and atomic goes out as the SPU code issues it, in its order.
 *
 * LIMITS: none. The same triangles in the same order; only where their numbers stand differs. Less memory is taken from the
 * counter than on the PS3.
 */
#include <stdio.h>
#include "draw_job.h"
#include "draw_hidden.h"

extern uint8_t* vm_base;
void spu_indirect_branch(spu_context* ctx);

#define likely(x)   __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)
#define INLINE      static inline __attribute__((always_inline))
#define COLD        static __attribute__((noinline, cold))

/* ------------------------------------------------------------------------------------------------------------------ */
/* Layouts                                                                                                             */
/* ------------------------------------------------------------------------------------------------------------------ */
enum {
    /* the module's own data */
    LS_MAIN         = 0x6D00,    /* the address of main's inner function */
    LS_MANAGER      = 0x6E20,    /* the job manager's table (the job's argument) */
    LS_STARTED      = 0x6E30,
    LS_CLEARED      = 0x6E40,    /* variables of the start-up code, never read */
    LS_CLEARED_END  = 0x7040,
    LS_BI_R0        = 0x69F4,    /* a lone `bi r0` of the module (the end of its atomic add) */
    INNER           = 0x6388,    /* what LS_MAIN holds */
    PROCESS         = 0x5FD0,    /* the translated function for one record, and where it returns to */
    PROCESS_BACK    = 0x6330,

    /* the manager's table */
    M_JOB           = 0x20,      /* -> the job's 32 bytes of arguments */
    M_BUFFER        = 0x34,      /* a buffer of the job: {tag, address} */
    M_READY         = 0x44,      /* the buffers are taken, the next job may load */

    /* the parameters (buffer 0) */
    P_RECORDS       = 0x00,      /* -> the counter: the next record's address */
    P_RECORDS_END   = 0x04,      /* -> the word that holds their end */
    P_MEMORY        = 0x08,      /* -> the counter: the next free address for an index list; the limit */
    P_MEMORY_END    = 0x0C,
    P_IO_BASE       = 0x10,      /* main memory address of GPU offset 0 */
    P_PASS          = 0x14,
    P_BUCKET        = 0x18,

    /* the counts (buffer 1) */
    C_RECORDS       = 0x00,
    C_LISTS         = 0x04,

    /* a record */
    RECORD          = 112,
    R_VISIBLE       = 0x40,      /* 64 bits: part n is visible if bit n is set */
    R_PASS          = 0x48,
    R_BUCKET        = 0x4C,
    R_INDICES       = 0x50,
    R_PARTS         = 0x58,
    R_COMMANDS      = 0x5C,
    R_COUNT         = 0x60,      /* u16 */
    R_FLAGS         = 0x67,
    FLAG_VIEW_TEST  = 1,
    FLAG_PARTS      = 2,

    /* the work area (buffer 2) */
    W_INDICES       = 0x18000,
    W_PARTS         = 0x20000,
    W_COMMANDS      = 0x21000,
    W_RECORD        = 0x21140,
    W_END           = 0x211C0,

    COUNT_MAX       = HIDDEN_INDICES_MAX,       /* indices of a draw; more: left alone */
    RECORDS_MAX     = 1 << 16,   /* more cannot be a list of records: it would be gone through to the end of memory */

    /* GPU commands: {header, value ...}; header = count << 18 | method */
    CMD_INDEX_ARRAY = 0x0008181C,   /* {offset, type 16 bit | memory} */
    CMD_BEGIN_END   = 0x00041808,
    CMD_DRAW_INDEX  = 0x40001824,   /* + batches << 18; {(n - 1) << 24 | first} each */
    TRIANGLES       = 5,
};

typedef struct {
    spu_context* c;
    uint8_t* ls;
    int exact;                                  /* recorder on: every command as the SPU issues it */
    uint32_t sp;                                /* the stack pointer the job came with */
    uint32_t par, counts, work;                 /* the three buffers */
    uint32_t tag, list_tag;                     /* DMA tags: everything, the new index lists */
} job_t;

INLINE uint32_t be32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
INLINE uint32_t be16(const uint8_t* p) { uint16_t v; memcpy(&v, p, 2); return __builtin_bswap16(v); }
INLINE void put_be32(uint8_t* p, uint32_t v) { v = __builtin_bswap32(v); memcpy(p, &v, 4); }
INLINE uint32_t rd32(const job_t* j, uint32_t a) { return be32(j->ls + (a & 0x3FFFCu)); }
INLINE void wr32(job_t* j, uint32_t a, uint32_t v) { put_be32(j->ls + (a & 0x3FFFCu), v); }

/* ------------------------------------------------------------------------------------------------------------------ */
/* DMA, atomics, interrupts, the job manager                                                                           */
/* ------------------------------------------------------------------------------------------------------------------ */
#define WRCH(c, ch, v) spu_wrch((c), (ch), spu_make_preferred_u32(v))

/* The job manager's interrupt (its DMA lists for the next job stall and notify). The SPU code opens a window for it
 * after every channel sequence; pc = where that window is. The handler runs from a call of a lone `bi r0`; srr0 is then
 * left as the SPU code's own window leaves it. */
COLD void take_interrupt(job_t* j, uint32_t pc)
{
    spu_context* const ctx = j->c;
    const u128 link = ctx->gpr[0];
    const uint32_t srr0 = ctx->srr0;
    const int32_t img = (int32_t)ctx->image_id;
    ctx->srr0 = 0xFFFFFFFFu;
    ctx->gpr[0] = spu_link(LS_BI_R0 - 4);
    ctx->pc = LS_BI_R0;
    g_spu_trampoline_fn = spu_indirect_branch;
    ctx->host_depth++;
    spu_drain_call(ctx, LS_BI_R0 - 4);
    ctx->host_depth--;
    spu_img_restore(ctx, img);
    ctx->gpr[0] = link;
    ctx->srr0 = ctx->srr0 == 0xFFFFFFFFu ? srr0 : pc;       /* (it may have been put off: nothing happened then) */
    if (j->exact) spu_native_dead_ls(0x3F9C0, 0x3FEC0);     /* the handler's save area, 16 bytes for each of r0..r79 of the code it interrupted */
}

INLINE void window(job_t* j, uint32_t pc)
{
    spu_context* const c = j->c;
    c->int_enable = 1;
    if (unlikely(spu_ev_get(c) & c->event_mask) && !c->irq_saved) take_interrupt(j, pc);
}

enum { DMA_PUT = 0x20, DMA_GET = 0x40, DMA_GETLLAR = 0xD0, DMA_PUTLLC = 0xB4 };

static void dma(job_t* j, uint32_t cmd, uint32_t lsa, uint32_t ea, uint32_t size, uint32_t tag)
{
    spu_context* const c = j->c;
    c->int_enable = 0;
    WRCH(c, MFC_LSA, lsa);
    WRCH(c, MFC_EAL, ea);
    WRCH(c, MFC_Size, size);
    WRCH(c, MFC_TagID, tag);
    WRCH(c, MFC_Cmd, cmd);
    c->int_enable = 1;
}

/* Nothing to wait for unless each command is issued: the copies and the PUTs are done when the command is. */
static void tag_wait(job_t* j, uint32_t tag, uint32_t pc)
{
    spu_context* const c = j->c;
    if (likely(!j->exact)) return;
    const uint32_t mask = 1u << (tag & 31);
    for (;;) {
        c->int_enable = 0;
        WRCH(c, MFC_WrTagMask, mask);
        WRCH(c, MFC_WrTagUpdate, 1);
        const u128 stat = spu_rdch(c, MFC_RdTagStat);
        window(j, pc);
        if (stat._u32[0] == mask) return;
    }
}

/* *ea += v, atomically; the value before. The line goes through local store 0x80, also in spu_native_atomic_add32. */
static uint32_t atomic_add(job_t* j, uint32_t ea, uint32_t v)
{
    spu_context* const c = j->c;
    uint32_t old;
    c->int_enable = 0;
    if (likely(!j->exact)) old = spu_native_atomic_add32(c, ea & ~3u, v);
    else {
        const uint32_t line = ea & ~127u, at = 0x80 + (ea & 124);
        do {
            WRCH(c, MFC_LSA, 0x80);
            WRCH(c, MFC_EAL, line);
            WRCH(c, MFC_Cmd, DMA_GETLLAR);
            (void)spu_rdch(c, MFC_RdAtomicStat);
            old = rd32(j, at);
            wr32(j, at, old + v);
            WRCH(c, MFC_LSA, 0x80);
            WRCH(c, MFC_EAL, line);
            WRCH(c, MFC_Cmd, DMA_PUTLLC);
        } while (spu_rdch(c, MFC_RdAtomicStat)._u32[0]);
    }
    window(j, 0x69F0);
    return old;
}

/* [ea, ea + size) of main memory for reading. Where it is, if that may be read (and up to 16 bytes behind it); else, and
 * always while jobs are recorded, its copy at lsa: the DMA command is issued then, and the caller waits for its tag. */
INLINE const uint8_t* fetch(job_t* j, uint32_t lsa, uint32_t ea, uint32_t size)
{
    if (likely(!j->exact)) {
        if (likely(!(ea & 15) && spu_native_ea_ok(ea, size + 16))) return vm_base + ea;
        spu_native_get(j->c, lsa, ea, size);
    } else dma(j, DMA_GET, lsa, ea, size, j->tag);
    return j->ls + (lsa & 0x3FFFFu);
}

/* A call of the function at fn that returns to `link`. */
static void call(job_t* j, uint32_t fn, uint32_t link)
{
    spu_context* const ctx = j->c;
    spu_native_call(ctx, fn, link);
}

typedef struct { uint32_t tag, lsa; } buffer_t;
static buffer_t job_buffer(job_t* j, uint32_t which, uint32_t link)
{
    spu_context* const ctx = j->c;
    ctx->int_enable = 0;                                    /* the manager must not be interrupted in its functions */
    ctx->gpr[3] = spu_il(0);
    ctx->gpr[4] = spu_il((int32_t)which);
    ctx->gpr[5] = spu_il(0);
    ctx->gpr[6] = spu_il(1);
    call(j, rd32(j, rd32(j, LS_MANAGER) + M_BUFFER), link);
    const buffer_t b = { ctx->gpr[3]._u32[0] & 0xFFFF, ctx->gpr[3]._u32[1] >> 16 << 2 };
    window(j, link + 0x10);
    return b;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* One record                                                                                                          */
/* ------------------------------------------------------------------------------------------------------------------ */
/* The visible triangles' indices moved together in place, leaving the bytes behind the list as the SPU code leaves them (they are sent along, up to the next
 * multiple of 128): it moves triangle by triangle, a hidden one too, and the next one goes over it. */
COLD uint32_t copy_visible_in_place(uint8_t* list, const uint64_t* keep, uint32_t triangles)
{
    uint8_t before[COUNT_MAX * 2 + 256];
    const uint32_t size = triangles * 6;
    memcpy(before, list, size + 144);
    const uint32_t n = hidden_copy(list, before, keep, triangles);
    memcpy(list + n * 2, before + n * 2, size + 144 - n * 2);
    if (n * 2 < size && !(keep[(triangles - 1) >> 6] >> ((triangles - 1) & 63) & 1)) memcpy(list + n * 2, before + size - 6, 6);
    return n;
}

/* The draw's commands for n indices of the list at `offset`, in the room of the ones for `count`: how many words. */
static uint32_t make_commands(uint8_t* p, uint32_t offset, uint32_t n, uint32_t count)
{
    const uint32_t full = n >> 8, rest = n & 255, batches = (n + 255) >> 8, words = ((count + 255) >> 8) + 8;
    put_be32(p, CMD_INDEX_ARRAY);
    put_be32(p + 4, offset & 0x7FFFFFFF);
    put_be32(p + 8, 16 | offset >> 31);
    put_be32(p + 12, CMD_BEGIN_END);
    put_be32(p + 16, TRIANGLES);
    put_be32(p + 20, CMD_DRAW_INDEX | batches << 18);
    for (uint32_t i = 0; i < full; i++) put_be32(p + 24 + i * 4, 0xFF000000u + (i << 8));
    if (rest) put_be32(p + 24 + full * 4, (rest - 1) << 24 | full << 8);
    put_be32(p + 24 + batches * 4, CMD_BEGIN_END);
    put_be32(p + 28 + batches * 4, 0);
    for (uint32_t i = batches + 8; i < words; i++) put_be32(p + i * 4, 0);
    return words;
}

/* The same words into main memory at ea, over the ones that are there. */
static void write_commands(job_t* j, uint32_t ea, uint32_t list, uint32_t n, uint32_t count)
{
    uint32_t lsa = j->work + W_COMMANDS + (ea & 15);
    const uint32_t words = make_commands(j->ls + (lsa & 0x3FFFCu), list - rd32(j, j->par + P_IO_BASE), n, count);

    /* Out in pieces a DMA command can have. The SPU code leaves the first word alone if it is the second of a quadword;
     * that word is the same in every draw. */
    uint32_t size = words * 4;
    const uint32_t word = ea >> 2 & 3;
    if (word == 1) { lsa += 4; ea += 4; size -= 4; }
    if (word == 1 || word == 2) { dma(j, DMA_PUT, lsa, ea, 8, j->tag); lsa += 8; ea += 8; size -= 8; }
    if (word == 3) { dma(j, DMA_PUT, lsa, ea, 4, j->tag); lsa += 4; ea += 4; size -= 4; }
    const uint32_t quads = size & ~15u;
    dma(j, DMA_PUT, lsa, ea, quads, j->tag);
    size -= quads;
    if (size) dma(j, DMA_PUT, lsa + quads, ea + quads, size == 4 ? 4 : 8, j->tag);
}

static void hide_parts(job_t* j, const uint8_t* record)
{
    const uint32_t count = be16(record + R_COUNT), flags = record[R_FLAGS], triangles = count / 3;
    if (count > COUNT_MAX) return;
    if (!(flags & FLAG_PARTS) && likely(!j->exact)) return;     /* all are kept: the draw stays */

    const uint32_t index_ea = be32(record + R_INDICES), index_size = (count * 2 + 15) & ~15u;
    const uint8_t* indices = NULL;
    if (unlikely(j->exact)) indices = fetch(j, j->work + W_INDICES, index_ea, index_size);
    else for (uint32_t i = 0; i < 256; i += 64) _mm_prefetch((const char*)vm_base + index_ea + i, _MM_HINT_T0);
    if (!(flags & FLAG_PARTS)) { tag_wait(j, j->tag, 0x5270); return; }
    const uint8_t* const parts = fetch(j, j->work + W_PARTS, be32(record + R_PARTS), (triangles + 15) & ~15u);
    tag_wait(j, j->tag, 0x5270);

    uint64_t keep[HIDDEN_KEEP_WORDS];
    const uint64_t visible = (uint64_t)be32(record + R_VISIBLE) << 32 | be32(record + R_VISIBLE + 4);
    if (hidden_visible(keep, parts, triangles, visible) && triangles * 3 == count) return;

    const uint32_t list = j->work + W_INDICES;
    uint8_t* const to = j->ls + (list & 0x3FFFFu);
    uint32_t n;
    if (unlikely(j->exact)) n = copy_visible_in_place(to, keep, triangles);
    else {
        indices = fetch(j, list, index_ea, index_size);
        n = likely(indices != to) ? hidden_copy(to, indices, keep, triangles) : copy_visible_in_place(to, keep, triangles);
    }

    wr32(j, j->counts + C_LISTS, rd32(j, j->counts + C_LISTS) + 1);
    const uint32_t size = (n * 2 + 127) & ~127u;
    const uint32_t ea = atomic_add(j, rd32(j, j->par + P_MEMORY), size);
    if (ea + size > rd32(j, j->par + P_MEMORY_END)) return;     /* full: the draw stays as it is */
    dma(j, DMA_PUT, list, ea, size, j->list_tag);
    write_commands(j, be32(record + R_COMMANDS), ea, n, count);
    tag_wait(j, j->tag, 0x4F68);
    tag_wait(j, j->list_tag, 0x4FA0);
}

/* The translated function for one record; it takes it from the work area. */
COLD void process_translated(job_t* j, const uint8_t* record)
{
    spu_context* const ctx = j->c;
    const u128 r1 = ctx->gpr[1];
    if (!j->exact) memcpy(j->ls + ((j->work + W_RECORD) & 0x3FFFFu), record, RECORD);
    ctx->gpr[1] = spu_ai(r1, -80 - 240);                        /* the frames of 0x6388 and 0x6180 */
    ctx->gpr[3] = spu_make_preferred_u32(j->par);
    ctx->gpr[4] = spu_make_preferred_u32(j->counts);
    ctx->gpr[5] = spu_make_preferred_u32(j->work);
    ctx->gpr[6] = spu_make_preferred_u32(j->tag);
    ctx->gpr[7] = spu_make_preferred_u32(j->list_tag);
    call(j, PROCESS, PROCESS_BACK);
    ctx->gpr[1] = r1;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The job                                                                                                             */
/* ------------------------------------------------------------------------------------------------------------------ */
/* The word that holds the records' end; with exact, into the SPU function's stack frame, as its one DMA with the wait
 * right behind it. */
static uint32_t records_end(job_t* j)
{
    spu_context* const c = j->c;
    const uint32_t ea = rd32(j, j->par + P_RECORDS_END), lsa = j->sp - (96 + 160 + 80 + 240) + 32 + (ea & 15);
    if (likely(!j->exact)) {
        if (likely(!(ea & 3) && spu_native_ea_ok(ea, 4))) return be32(vm_base + ea);
        spu_native_get(c, lsa, ea, 4);
    } else {
        dma(j, DMA_GET, lsa, ea, 4, j->tag);
        c->int_enable = 0;
        WRCH(c, MFC_WrTagMask, 1u << (j->tag & 31));
        WRCH(c, MFC_WrTagUpdate, 2);
        (void)spu_rdch(c, MFC_RdTagStat);
        c->int_enable = 1;
    }
    return be32(j->ls + (lsa & 0x3FFFFu));
}

static void all_records(job_t* j)
{
    _mm_storeu_si128((__m128i*)(j->ls + (j->counts & 0x3FFF0u)), _mm_setzero_si128());
    const uint32_t end = records_end(j);
    const uint32_t pass = rd32(j, j->par + P_PASS), bucket = rd32(j, j->par + P_BUCKET);
    for (;;) {
        const uint32_t ea = atomic_add(j, rd32(j, j->par + P_RECORDS), RECORD);
        if (ea + RECORD > end || !ea) return;
        uint8_t copy[RECORD + 16];
        const uint8_t* record = fetch(j, j->work + W_RECORD, ea, RECORD);
        if (likely(!j->exact)) {
            _mm_prefetch((const char*)record + 128, _MM_HINT_T0);               /* the next one */
            _mm_prefetch((const char*)record + 192, _MM_HINT_T0);
            record = memcpy(copy, record, RECORD);
        }
        tag_wait(j, j->tag, 0x62C0);
        if (be32(record + R_PASS) != pass || be32(record + R_BUCKET) != bucket) continue;
        wr32(j, j->counts + C_RECORDS, rd32(j, j->counts + C_RECORDS) + 1);
        if (unlikely(record[R_FLAGS] & FLAG_VIEW_TEST)) process_translated(j, record);
        else hide_parts(j, record);
    }
}

static int hidden_parts_job(spu_context* ctx)
{
    if (ctx->gpr[4]._u32[0]) return 0;                          /* the original stops the SPU then */
    if (ls_u32(ctx, LS_MAIN) != INNER) return 0;
    job_t job = { .c = ctx, .ls = ctx->ls, .exact = (g_spu_jobrec_mode & (SPU_JOBREC_RECORD | SPU_JOBREC_REPLAY)) != 0,
                  .sp = ctx->gpr[1]._u32[0] }, *const j = &job;
    const uint32_t sp = j->sp;
    const u128 r0 = ctx->gpr[0], r1 = ctx->gpr[1];

    /* the start-up code */
    ls_put_quad(ctx, sp + 16, spu__xl(r0));
    const u128 t0 = spu_rdch(ctx, SPU_RdDec);
    const u128 manager = ctx->gpr[3];
    ls_put_quad(ctx, LS_MANAGER, spu__xl(manager));
    const u128 before = spu_sf(spu_rdch(ctx, SPU_RdDec), t0);

    /* main */
    ls_put_quad(ctx, sp - 96, spu__xl(r1));                     /* the back chain */
    ls_put_quad(ctx, sp - 96 - 160, spu__xl(spu_ai(r1, -96)));
    ctx->gpr[1] = spu_ai(r1, -96 - 160);
    const uint32_t result_ea = rd32(j, rd32(j, manager._u32[0] + M_JOB) + 8);
    const buffer_t parameters = job_buffer(j, 0, 0x5470), counts = job_buffer(j, 1, 0x54B0), work = job_buffer(j, 2, 0x54F0);
    ls_put_quad(ctx, LS_STARTED, _mm_set1_epi32(1));
    ctx->int_enable = 0;
    ctx->gpr[3] = spu_ai(manager, M_READY);
    call(j, rd32(j, manager._u32[0] + M_READY), 0x5528);
    window(j, 0x5530);

    j->par = parameters.lsa; j->counts = counts.lsa; j->work = work.lsa;
    j->tag = work.tag; j->list_tag = counts.tag;
    all_records(j);
    dma(j, DMA_PUT, j->counts, result_ea, 16, j->list_tag);

    /* the end of the start-up code: the time it took itself */
    const u128 t1 = spu_rdch(ctx, SPU_RdDec);
    const u128 after = spu_sf(spu_rdch(ctx, SPU_RdDec), t1);
    ctx->gpr[3] = spu_a(before, after);
    ctx->gpr[0] = r0;
    ctx->gpr[1] = r1;
    ctx->int_enable = 0;
    spu_native_dead_ls(LS_CLEARED, LS_CLEARED_END);
    spu_native_dead_ls(j->work, j->work + W_END);
    spu_native_dead_ls(sp > 0x1000u ? sp - 0x1000u : 0, sp & ~15u);
    return 1;
}

SPU_NATIVE(jobmod_8be4e1baa334_e27d0, 0x67D0, hidden_parts_job)

/* ------------------------------------------------------------------------------------------------------------------ */
/* The job on the game's memory                                                                                        */
/* ------------------------------------------------------------------------------------------------------------------ */
typedef struct {
    wws_njob* nj;
    uint32_t memory, memory_end, io_base;
    int as_ps3, runs;
    uint32_t lists;
} hidden;

/* (a replay, a comparison) The list and the draw's words in the pieces the SPU code sends. */
COLD void put_as_ps3(hidden* h, uint32_t draw, uint32_t ea, const uint8_t* list, uint32_t n, uint32_t count)
{
    uint8_t stale[COUNT_MAX * 2 + 128];
    uint8_t words[(COUNT_MAX / 256 + 9) * 4] __attribute__((aligned(16)));
    const uint32_t bytes = (n * 2 + 127) & ~127u;
    memset(stale, 0, n * 2);
    memset(stale + n * 2, 1, bytes - n * 2);                                /* what its local store held behind the list */
    if (bytes) h->nj->put(h->nj, ea, list, bytes, stale);
    const uint8_t* p = words;
    uint32_t size = make_commands(words, ea - h->io_base, n, count) * 4;
    const uint32_t word = draw >> 2 & 3;
    if (word == 1) { p += 4; draw += 4; size -= 4; }
    if (word == 1 || word == 2) { h->nj->put(h->nj, draw, p, 8, NULL); p += 8; draw += 8; size -= 8; }
    if (word == 3) { h->nj->put(h->nj, draw, p, 4, NULL); p += 4; draw += 4; size -= 4; }
    const uint32_t quads = size & ~15u;
    if (quads) h->nj->put(h->nj, draw, p, quads, NULL);
    size -= quads;
    if (size) h->nj->put(h->nj, draw + quads, p + quads, size == 4 ? 4 : 8, NULL);
}

static void hide(hidden* h, const uint8_t* record)
{
    wws_njob* const nj = h->nj;
    const uint32_t count = be16(record + R_COUNT), triangles = count / 3, draw = be32(record + R_COMMANDS);
    if (count > COUNT_MAX || !triangles || !(record[R_FLAGS] & FLAG_PARTS)) return;
    const uint8_t* const parts = nj->read(nj, be32(record + R_PARTS), (triangles + 15) & ~15u);
    if (!parts) return;
    uint64_t keep[HIDDEN_KEEP_WORDS];
    const uint64_t visible = (uint64_t)be32(record + R_VISIBLE) << 32 | be32(record + R_VISIBLE + 4);
    if (hidden_visible(keep, parts, triangles, visible) && triangles * 3 == count) return;
    h->lists++;

    const uint32_t room = (count + 255) >> 8, words = room + 8;
    uint8_t* const to = h->as_ps3 ? NULL : (uint8_t*)(uintptr_t)nj->read(nj, draw, words * 4);
    if (!h->as_ps3 && (!to || (draw & 3))) return;
    if (h->runs) {
        uint32_t batch[COUNT_MAX / 256 + 1];
        const int n = hidden_batches(keep, triangles, batch, (int)room);
        if (n >= 0) {                                       /* the index array and its type stay */
            uint8_t* p = to + 20;
            if (n) {
                put_be32(p, CMD_DRAW_INDEX | (uint32_t)n << 18);
                for (int i = 0; i < n; i++) put_be32(p + 4 + i * 4, batch[i]);
                put_be32(p + 4 + n * 4, CMD_BEGIN_END);
                put_be32(p + 8 + n * 4, 0);
                memset(p + 12 + n * 4, 0, (room - (uint32_t)n) * 4);
            } else memset(to + 12, 0, words * 4 - 12);      /* none of it is seen: no draw */
            draw_written(draw + 12, words * 4 - 12);
            return;
        }
    }
    const uint32_t n = hidden_count(keep, triangles) * 3, size = (n * 2 + 127) & ~127u;
    const uint8_t* const indices = nj->read(nj, be32(record + R_INDICES), (count * 2 + 15) & ~15u);
    if (!indices) return;
    const uint32_t ea = draw_add(nj, h->memory, size);
    if (ea + size > h->memory_end) return;                  /* full: the draw stays as it is */
    uint8_t list[COUNT_MAX * 2 + 256];
    hidden_copy(list, indices, keep, triangles);
    memset(list + n * 2, 0, size - n * 2);
    if (unlikely(h->as_ps3)) { put_as_ps3(h, draw, ea, list, n, count); return; }
    if (size) nj->put(nj, ea, list, size, NULL);
    make_commands(to, ea - h->io_base, n, count);
    draw_written(draw, words * 4);
}

static int hidden_job(wws_njob* nj)
{
    static draw_switch on = { "PS3_PC_HIDDEN", "hidden parts of objects as PC code on the game's memory", 0 };
    static draw_switch runs = { "PS3_PC_HIDDEN_RUNS", "hidden parts: runs of the object's own index list, no shorter copies", 0 };
    draw_piece in;
    const uint32_t result = draw_result(nj);
    if (!draw_job_on(&on) || !result || (result & 15) || draw_pieces(nj, 0, &in, 1) != 1 || in.size < P_BUCKET + 4) return 0;
    const uint8_t* const p = in.p;
    const uint32_t counter = be32(p + P_RECORDS), pass = be32(p + P_PASS), bucket = be32(p + P_BUCKET);
    const uint8_t* const at = nj->read(nj, counter, 4);
    const uint8_t* const last = nj->read(nj, be32(p + P_RECORDS_END), 4);
    if (!last || (counter & 3)) return 0;
    const uint32_t end = be32(last);
    hidden h = { .nj = nj, .memory = be32(p + P_MEMORY), .memory_end = be32(p + P_MEMORY_END), .io_base = be32(p + P_IO_BASE),
                 .as_ps3 = draw_as_ps3(nj) };
    h.runs = !h.as_ps3 && draw_job_on(&runs);
    uint32_t took = 0;

    if (likely(!h.as_ps3)) {
        if (!at) return 0;
        /* A view test is nothing this code does: seen before a record is taken, the older way has them all. (Records are only
         * added behind `end`, and the counter only goes up.) */
        const uint32_t from = be32(at);
        if (from && from + RECORD <= end) {
            if (unlikely(end - from > (uint32_t)RECORDS_MAX * RECORD || end > 0xFFFF0000u)) {   /* the parts stay in the picture */
                static int said;
                if (!__atomic_exchange_n(&said, 1, __ATOMIC_RELAXED)) fprintf(stderr, "[hidden] records from %08X to %08X: left alone\n", from, end);
                goto done;
            }
            const uint8_t* const r = nj->read(nj, from, end - from);
            if (!r) return 0;
            for (uint32_t o = 0; o + RECORD <= end - from; o += RECORD)
                if (r[o + R_FLAGS] & FLAG_VIEW_TEST && be32(r + o + R_PASS) == pass && be32(r + o + R_BUCKET) == bucket) return 0;
        } else goto done;                                   /* nothing left, for most of these jobs */
    }
    for (;;) {
        /* The other five take records at the same time: a few at once, one near the end. */
        const uint32_t ahead = h.as_ps3 ? 1 : 4;
        const uint32_t ea = draw_add(nj, counter, ahead * RECORD);
        if (ea + RECORD > end || !ea) break;
        for (uint32_t i = 0; i < ahead && ea + (i + 1) * RECORD <= end; i++) {
            const uint8_t* const record = nj->read(nj, ea + i * RECORD, RECORD);
            if (!record) continue;
            if (be32(record + R_PASS) != pass || be32(record + R_BUCKET) != bucket) continue;
            took++;
            hide(&h, record);
        }
    }
done:;
    uint8_t counts[16] __attribute__((aligned(16))) = { 0 };
    put_be32(counts + C_RECORDS, took);
    put_be32(counts + C_LISTS, h.lists);
    nj->put(nj, result, counts, sizeof counts, NULL);
    return 1;
}

SPU_NJOB(jobmod_8be4e1baa334_e27d0, "hidden parts", hidden_job, 1u, 0)
