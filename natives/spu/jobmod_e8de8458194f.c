/* jobmod_e8de8458194f.c -- the draw list job inside the translated job: the older way, with the SPU's local store. What the job does and
 * what is worked out is in draw_list.h; draw_lists.c is the same job on the game's memory, and is the one that runs in the game.
 * This one has what that one hands back, and everything with PS3_PC_DRAW_JOB=0.
 *
 * What is replaced: the whole job at its entry, 0x11F40: the C start-up code (it clears 2 KB and runs eight constructors
 * that fill in constants), main (0x10820, 0x105A0: three buffers from the job manager, the header's PUT) and the
 * function at 0xF358, steps 1 to 6, with everything it calls. The job manager's functions are called through its table.
 * A job with something that is not known here (known(): no recorded job has any of it) is not taken over: once the buffers
 * are there, the start-up code's work is made up for and the translated 0xF358 runs.
 *
 * Two ways through it. While jobs are recorded or replayed (g_spu_jobrec_mode) every DMA command, tag wait and atomic
 * goes out as the SPU code issues it, in its order. In the game:
 *   - directory, item lists, objects, instances, geometry headers and matrices are read where they are in main memory
 *     (nobody writes them while the job runs: the SPU code reads them at any time during the job too). Materials are
 *     still copied: the copy of the material before stands for what the GPU has.
 *   - the commands are written straight to their place in main memory. Nobody looks there before the header with the
 *     first block's address goes out, at the very end (the object records name places in the blocks, but the SPU code
 *     sends those before the commands too). What a PUT does besides copying (SPU reservations on the
 *     lines, the news to the GPU side) is done when a block is full. The rest of the last block, behind its RETURN, stays
 *     as it was; the SPU code sends what its local store held there.
 *   - no tag waits, and no second DMA tag from the manager (taken and given back within the job).
 *   - lamps are taken sixteen at a time (draw_lamps): everything they need is asked for, then their matrices and colours
 *     are worked out, then they are written; the memory for their programs comes from one atomic instead of one each.
 * PS3_DRAW_LIST_LIVE=1 (2: with the blocks in local store, then sent) makes a replay go the game's way and compares what
 * it leaves in main memory.
 */
#if defined(__AVX__) && !defined(__FMA__)
#define SPU_XFMA_AVX1 1         /* the fused multiply-add as one 256-bit double operation (same bits) */
#endif
#define LIST_PC 0
#include "draw_list.h"

extern unsigned char* g_spu_coh_bitmap;                     /* a bit per 128-byte line: some thread reserves it (or did) */
extern void (*g_spu_put_hook)(uint32_t ea, uint32_t size);  /* the GPU side wants to hear of every PUT */
void spu_halt(spu_context* ctx);

_Alignas(64) uint64_t draw_moved[MOVED_LINES][8];           /* what moved (draw_list.h); both ways share it */
uint64_t draw_picture[4];

/* ------------------------------------------------------------------------------------------------------------------ */
/* Local store: fixed places of the module, the scratch buffer                                                        */
/* ------------------------------------------------------------------------------------------------------------------ */
enum {
    LS_MAIN         = 0x12480,   /* the address of main's inner function, and what it holds */
    INNER           = 0x105A0,
    LS_CTORS        = 0x12680,   /* the constructors' addresses, from here down to a -1 */
    LS_MANAGER      = 0x12690,   /* -> the job manager's table of functions (the job's argument) */
    LS_STARTED      = 0x126A0,
    LS_CLEARED      = 0x126B0,   /* the module's variables: cleared at the start, filled in by the constructors */
    LS_CLEARED_END  = 0x12FB0,
    LS_LOCAL_4X4    = 0x127D0,   /* the object's three matrices / headers, loaded for each draw */
    LS_OBJECT_3X4   = 0x12810,
    LS_GEOM         = 0x12840,
    LS_LOADING      = 0x12A0,    /* the manager's: how far it is with loading the next job; 2: the last transfers run */
    LS_BI_R0        = 0x12124,   /* a lone `bi r0` of the module (the end of its atomic add) */

    /* the manager's table */
    M_JOB           = 0x20,      /* -> the job's arguments; word 2 = where its 32-byte header goes */
    M_BUFFER        = 0x34,      /* a buffer of the job: {tag, address} */
    M_TAG           = 0x3C,      /* a DMA tag, and back */
    M_FREE_TAG      = 0x40,
    M_READY         = 0x44,      /* the buffers are taken, the next job may load */

    CORE            = 0xF358,    /* the translated steps 1 to 6 */
    FRAMES          = 0x150,     /* the stack frames of start-up, main and its inner function */
    FRAME           = 0x780,     /* the frame of steps 1 to 6, and what it keeps there */
    FRAME_ENTRY     = 0x9F,
    FRAME_LIST_END  = 0x1A0,
    FRAME_DMA_LIST  = 0x200,
    LS_SIZE         = 0x40000,
};

/* The scratch buffer (offsets): the item lists from 0 on, and */
enum {
    SC_RECORD       = 0x5400,
    SC_OBJECT       = 0x5500,    /* 2 x 32 bytes */
    SC_MATERIAL     = 0x5580,    /* 3 x 512 */
    SC_INSTANCE     = 0x5B80,    /* 2 x 32 */
    SC_END          = 0x5BC0,
};

/* ------------------------------------------------------------------------------------------------------------------ */
/* DMA, atomics, interrupts                                                                                           */
/* ------------------------------------------------------------------------------------------------------------------ */
#define WRCH(c, ch, v) spu_wrch((c), (ch), spu_make_preferred_u32(v))

/* The job manager's interrupt (its DMA lists for the next job stall and notify). The SPU code opens a window for it
 * after every channel sequence; pc = where that window is. The handler runs from a call of a lone `bi r0`, with the
 * registers it saves and gives back being ours to lose; srr0 is then left as the SPU code's own window leaves it. */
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

enum { DMA_PUT = 0x20, DMA_GET = 0x40, DMA_GET_LIST = 0x44, DMA_GETLLAR = 0xD0, DMA_PUTLLC = 0xB4 };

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

/* Can the job read [ea, ea + size) where it is? (The DMA engine's rules: it leaves out what is not there.) */
INLINE int readable(uint32_t ea, uint32_t size) { return likely(!(ea & 15) && spu_native_ea_ok(ea, size)); }

/* The engine keeps a note of which module lies where in local store, and branches go by it; a GET over a module ends its
 * note (spu_overlay_note_get). The skinning jobs leave such modules in what is this job's scratch buffer now. The copies
 * made here do not pass the engine, so they end the notes themselves, by the same rule: a note that stayed would say that
 * the module is still there, and only the one word at a branch's target is compared before it is believed.
 * A GET that is left out because its data is read in main memory counts as well: the notes are then those that the SPU
 * code leaves, and an ended note is never wrong (the module is looked for again, or interpreted). */
static void watch_code(job_t* j)
{
    const spu_context* const c = j->c;
    j->code_lo = LS_SIZE;
    j->code_hi = 0;
    for (uint32_t i = 0; i < SPU_RESIDENT_CODE_SLOTS; i++) {
        const uint32_t from = c->resident_code[i].lsa, to = from + c->resident_code[i].size;
        if (!c->resident_code[i].image_id) continue;
        /* where this job loads to: the scratch buffer, the module's variables, the stack */
        if (!(from < j->scratch + SC_END && to > j->scratch) && !(from < LS_CLEARED_END && to > LS_LOCAL_4X4) && to <= j->sp) continue;
        if (from < j->code_lo) j->code_lo = from;
        if (to > j->code_hi) j->code_hi = to;
    }
}

COLD void end_code_notes(job_t* j, uint32_t lsa, uint32_t ea, uint32_t size)
{
    spu_context* const c = j->c;
    for (uint32_t i = 0; i < SPU_RESIDENT_CODE_SLOTS; i++) {
        const uint32_t from = c->resident_code[i].lsa, to = from + c->resident_code[i].size, image = c->resident_code[i].source_ea;
        if (!c->resident_code[i].image_id || lsa >= to || lsa + size <= from) continue;
        if (lsa >= from && ea == image + (lsa - from)) continue;                /* the module's own bytes */
        const uint32_t lo = lsa > from ? lsa : from, hi = lsa + size < to ? lsa + size : to;
        const uint8_t* const code = vm_base + image + (lo - from);
        uint32_t k = 0;
        while (k < hi - lo && !code[k]) k++;
        if (k == hi - lo || !memcmp(vm_base + ea + (lo - lsa), code, hi - lo)) continue;    /* a buffer of the module; the same bytes */
        c->resident_code[i].image_id = 0;
        c->ib_gen++;
        c->slot_gen++;
    }
    watch_code(j);
}

/* [ea, ea + size) was to be loaded to lsa by a GET. */
INLINE void loaded(job_t* j, uint32_t lsa, uint32_t ea, uint32_t size)
{
    if (unlikely(lsa < j->code_hi && lsa + size > j->code_lo)) end_code_notes(j, lsa, ea, size);
}

/* [ea, ea + size) of main memory: where it is, or its copy at lsa. While commands are recorded it is always the copy, and
 * there only when the caller has waited for the tag. */
INLINE const uint8_t* fetch(job_t* j, uint32_t lsa, uint32_t ea, uint32_t size, uint32_t tag)
{
    if (likely(!j->exact)) {
        if (readable(ea, size)) { loaded(j, lsa, ea, size); return vm_base + ea; }
        spu_native_get(j->c, lsa, ea, size);
    } else dma(j, DMA_GET, lsa, ea, size, tag);
    return j->ls + lsa;
}

/* The same, always as a copy. */
INLINE void get(job_t* j, uint32_t lsa, uint32_t ea, uint32_t size, uint32_t tag)
{
    if (likely(!j->exact)) {
        lsa &= 0x3FFFFu;
        /* (128 bytes: the DMA engine looks at such a GET's contents; malformed sizes are its business too) */
        if (likely(!((lsa ^ ea) & 15) && size != 128 && size <= 0x4000 && (size < 16 || !(size & 15)) &&
                   lsa + size <= LS_SIZE && spu_native_ea_ok(ea, size))) {
            loaded(j, lsa, ea, size);
            memcpy(j->ls + lsa, vm_base + ea, size);
        } else
            spu_native_get(j->c, lsa, ea, size);
        return;
    }
    dma(j, DMA_GET, lsa, ea, size, tag);
}

/* Does [ea, ea + size) touch a line that somebody reserves? (Rounded up to 1 KB: the caller only takes the long way then.) */
INLINE int reserved(uint32_t ea, uint32_t size)
{
    uint32_t any = 0;
    for (uint32_t b = ea >> 10; b <= (ea + size - 1) >> 10; b++) any |= __atomic_load_n(&g_spu_coh_bitmap[b], __ATOMIC_RELAXED);
    return any != 0;
}

/* A line was reserved while the job wrote to it: whoever did it loses the reservation, as with a PUT. */
COLD void break_reservations(job_t* j, uint32_t ea, uint32_t size)
{
    for (uint32_t a = ea & ~127u; a < ea + size; a += 128) {
        if (!spu_coh_is_reserved(a)) continue;
        const uint64_t lock = spu_lockline_mask_ea(a);
        spu_lockline_lock_mask(lock);
        spu_coh_notify_write_except(a, j->c);
        spu_lockline_unlock_mask(lock);
    }
}

/* The rest of what a PUT does, when the bytes are in their place. */
static void written(job_t* j, uint32_t ea, uint32_t size)
{
    if (unlikely(reserved(ea, size))) break_reservations(j, ea, size);
    if (g_spu_put_hook) g_spu_put_hook(ea, size);
}

INLINE int writable(uint32_t ea, uint32_t size) { return likely(!(ea & 15) && spu_native_ea_ok(ea, size) && !reserved(ea, size)); }

/* Local store -> main memory. size is a multiple of 16; the first 16 bytes land last (a header's reader starts there). */
static void send(job_t* j, uint32_t lsa, uint32_t ea, uint32_t size, uint32_t tag)
{
    if (likely(!j->exact) && writable(ea, size)) {
        for (uint32_t n = size; n; n -= 16) {
            _mm_storeu_si128((__m128i*)(vm_base + ea + n - 16), _mm_loadu_si128((const __m128i*)(j->ls + lsa + n - 16)));
            __atomic_signal_fence(__ATOMIC_SEQ_CST);
        }
        written(j, ea, size);
    } else dma(j, DMA_PUT, lsa, ea, size, tag);
}

/* [ea, ea + size) into local store as one list command of up to 16 KB elements. */
static void get_long(job_t* j, uint32_t lsa, uint32_t ea, uint32_t size, uint32_t tag)
{
    const uint32_t list = j->sp + FRAME_DMA_LIST;
    uint32_t n = 0;
    for (uint32_t at = 0; at < size; at += 0x4000, n++) {
        const uint32_t part = size - at > 0x4000 ? 0x4000 : size - at;
        if (likely(!j->exact)) get(j, lsa + at, ea + at, part, tag);
        else { wr32(j, list + n * 8, part); wr32(j, list + n * 8 + 4, ea + at); }
    }
    if (unlikely(j->exact)) dma(j, DMA_GET_LIST, lsa, list, n * 8, tag);
}

static void tag_wait(job_t* j, uint32_t tag, uint32_t pc)
{
    if (unlikely(j->exact)) {
        spu_context* const c = j->c;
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
    if (unlikely(j->test)) j->waited = 1u << (tag & 31);
    window(j, pc);          /* the copies and the PUTs are done when the command is */
}

/* *ea += v, atomically; the value before. The line goes through local store 0x80, also in spu_native_atomic_add32. */
static uint32_t atomic_add(job_t* j, uint32_t ea, uint32_t v)
{
    spu_context* const c = j->c;
    uint32_t old;
    c->int_enable = 0;
    if (likely(!j->exact)) {
        old = spu_native_atomic_add32(c, ea & ~3u, v);          /* (GETLLAR and PUTLLC of the whole line, again if it was lost) */
        if (unlikely(j->test)) {
            /* A replay's add writes its own word only. The counter of command memory shares its line with the number of
             * jobs in the mesh job list (+0x40), which the main thread raises while the first of them run: the PUTLLC
             * stored the line as it was reserved, with that number of the moment, and the check compares all of it. */
            const uint32_t sum = __builtin_bswap32(old + v);
            uint8_t* const line = vm_base + (ea & ~127u);
            memcpy(line, c->resv_line, 128);
            memcpy(line + (ea & 124), &sum, 4);
        }
    } else {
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
    window(j, 0x12120);
    return old;
}

/* A call of the function at fn that returns to `link` (drain_ret_pc tells the interpreter so, if fn has no translation). */
static void call(job_t* j, uint32_t fn, uint32_t link)
{
    spu_context* const ctx = j->c;
    const int32_t img = (int32_t)ctx->image_id;
    ctx->gpr[0] = spu_link(link);
    ctx->pc = fn;
    ctx->drain_ret_pc = link & 0x3FFFCu;
    ctx->host_depth++;
    spu_indirect_branch(ctx);
    spu_drain_call(ctx, link);
    ctx->host_depth--;
    spu_img_restore(ctx, img);
}

/* A function of the job manager's table; its r3 stays in the context. The manager must not be interrupted in it. */
static void manager_call(job_t* j, uint32_t entry, uint32_t link)
{
    j->c->int_enable = 0;
    call(j, rd32(j, rd32(j, LS_MANAGER) + entry), link);
}

typedef struct { uint32_t tag, lsa; } buffer_t;
static buffer_t job_buffer(job_t* j, uint32_t which, uint32_t link)
{
    spu_context* const ctx = j->c;
    ctx->gpr[3] = spu_il(0);
    ctx->gpr[4] = spu_il((int32_t)which);
    ctx->gpr[5] = spu_il(0);
    ctx->gpr[6] = spu_il(1);
    manager_call(j, M_BUFFER, link);
    const buffer_t b = { ctx->gpr[3]._u32[0] & 0xFFFF, ctx->gpr[3]._u32[1] >> 16 << 2 };
    window(j, link + 0x10);
    return b;
}

COLD void halt(job_t* j)
{
    j->c->status = SPU_STATUS_STOPPED_BY_HALT;
    spu_halt(j->c);
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* Commands, records and programs on their way out                                                                    */
/* ------------------------------------------------------------------------------------------------------------------ */
/* The block is complete: out with it. */
static void send_block(job_t* j)
{
    if (likely(j->mem != j->ls)) written(j, j->block_ea, BLOCK);
    else send(j, j->block[j->which], j->block_ea, BLOCK, j->block_tag);
}

static void block_out(job_t* j)
{
    tag_wait(j, j->block_tag, 0x4770);
    send_block(j);
    j->which ^= 1;
}
static void block_open(job_t* j, uint32_t ea, int full)
{
    j->cur = j->block[j->which];
    j->end = j->cur + BLOCK - 4;
    j->mem = likely(j->in_place) && !full && writable(ea, BLOCK) ? (uint8_t*)((uintptr_t)vm_base + ea - j->cur) : j->ls;
}

/* n words of local store as they are */
INLINE void put_words(job_t* j, uint8_t* p, uint32_t i, at_t a, uint32_t n)
{
    a &= 0x3FFFCu;
    if (likely(a + n * 4 <= 0x40000u)) memcpy(p + i * 4, j->ls + a, n * 4);
    else for (uint32_t k = 0; k < n; k++) put(p, i + k, rd32(j, a + k * 4));
}

/* (the SPU code sends what its stack holds along) */
static void leftover(job_t* j, uint8_t* p, uint32_t i, uint32_t n) { put_words(j, p, i, j->sp - 0x350 + 0x94, n); }

static uint8_t* record_room(job_t* j) { return j->ls + ((j->scratch + SC_RECORD) & 0x3FFF0u); }
static void send_record(job_t* j, uint32_t ea)
{
    send(j, j->scratch + SC_RECORD, ea, 112, j->record_tag);
    tag_wait(j, j->record_tag, 0x9828);
}

static uint8_t* program_table(job_t* j) { return j->ls + j->in + IN_FP_TABLE; }
static int program_out(job_t* j, uint32_t ea, uint32_t bytes)
{
    const uint32_t from = j->in + IN_FP_TABLE;
    if (likely(!j->exact) && writable(ea, bytes)) {
        memcpy(vm_base + ea, j->ls + from, bytes);          /* (asking for its lines ahead cost more than it saved) */
        return 1;
    }
    dma(j, DMA_PUT, from, ea, bytes, j->record_tag);
    return 0;
}
static void program_sent(job_t* j) { tag_wait(j, j->record_tag, 0xE4D8); }

/* The geometry may be in its one place in local store, where the next lamp's goes. */
static void keep_geometry(job_t* j, lamp_t* l)
{
    if (likely(l->geom != j->ls + LS_GEOM)) return;
    memcpy(l->geom_copy, l->geom, 112);
    l->geom = l->geom_copy;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The list                                                                                                           */
/* ------------------------------------------------------------------------------------------------------------------ */
INLINE void ahead(const job_t* j, uint32_t ea, uint32_t bytes)
{
    if (likely(!j->exact) && ea >= 0x10000u)
        for (uint32_t a = ea & ~63u; a < ea + bytes; a += 64) _mm_prefetch((const char*)(vm_base + a), _MM_HINT_T0);
}

/* Step 1: the directory's entries of this pass and bucket -> item ranges, in drawing order; their number. */
static uint32_t read_directory(job_t* j, uint32_t dir, uint32_t dir_end, uint32_t tag, range_t* out)
{
    const uint32_t copy = (j->sp + FRAME_ENTRY) & ~127u;
    const uint32_t end_at = in32(j, IN_DIR_END), n = directory_length(dir, dir_end, !j->exact && !j->test && readable(end_at, 12) ? vm_base + end_at : 0);
    const uint8_t* const wanted = host(j, in_at(j, IN_PASS));
    const uint8_t* const there = n && !j->exact && readable(dir, n * 256) ? vm_base + dir : 0;
    range_t late[MAX_ENTRIES];
    uint32_t early_n = 0, late_n = 0;
    if (likely(there != 0)) loaded(j, copy, dir, 256);
    for (uint32_t i = 0; i < n && i < 4; i++) ahead(j, dir + i * 256, 1);
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t* entry = there + i * 256;
        if (likely(there != 0)) {
            if (i + 4 < n) _mm_prefetch((const char*)(entry + 1024), _MM_HINT_T0);
        } else {
            entry = fetch(j, copy, dir + i * 256, 256, tag);
            tag_wait(j, tag, 0xF5A0);
        }
        if (memcmp(entry, wanted, 8)) continue;             /* another pass's or bucket's */
        range_t r;
        if (!entry_range(j, entry, &r)) continue;
        if (entry[8]) late[late_n++] = r; else out[early_n++] = r;
    }
    while (late_n) out[early_n++] = late[--late_n];         /* the SPU code fills them in from the end */
    return early_n;
}

/* The items of a range: where they are, or a copy at the start of the scratch buffer. */
static const uint8_t* read_items(job_t* j, range_t r, uint32_t tag)
{
    const uint32_t first = r.from & ~15u;
    const uint32_t size = ((r.to + 15) & ~15u) - first;
    if (likely(!j->exact) && spu_native_ea_ok(r.from, r.to - r.from)) {
        loaded(j, j->scratch, first, size);
        return vm_base + r.from;
    }
    get_long(j, j->scratch, first, size, tag);
    return j->ls + j->scratch + (r.from & 15);
}

/* What a draw reads: geometry, the object's 3x4, its local 4x4. */
INLINE void object_ahead(const job_t* j, const uint8_t* object)
{
    if (unlikely(j->exact)) return;
    ahead(j, be32(object + 4) & ~15u, 112);
    ahead(j, be32(object + 8), 48);
    ahead(j, be32(object + 12), 64);
}

/* Step 2: every item of the ranges; steps 3 to 5 for each. */
static void draw_items(job_t* j, const range_t* ranges, uint32_t n_ranges, const uint32_t* tags)
{
    const uint32_t sc = j->scratch, mat_size = (in32(j, IN_MAT_SIZE) + 15) & ~15u, part = in32(j, IN_PART);
    const int plain = in8(j, IN_KIND_A) != 0, split = in8(j, IN_SPLIT) != 0;
    const int animated = in_reg(j, IN_ANIM_N) > 0;
    uint32_t slot = 0, mat = 0, inst = 0;                   /* the slots of the current item */
    uint32_t set_ea = 0, set_ls = 0;                        /* the material the GPU has */
    lamp_t lamp[4];                                         /* one, and three that are nothing: fade() takes four */
    if (j->lamps) memset(lamp, 0, sizeof lamp);

    for (uint32_t k = 0; k < n_ranges; k++) {
        const uint8_t* item = read_items(j, ranges[k], tags[0]);
        tag_wait(j, tags[0], 0xFA10);
        const int32_t n = (int32_t)(ranges[k].to - ranges[k].from) / 12;
        if (k + 1 < n_ranges) ahead(j, ranges[k + 1].from, 1);

        const uint8_t* object = fetch(j, sc + SC_OBJECT + slot * 32, be32(item + 4), 32, tags[slot]);
        if (be32(item) != set_ea) {
            mat = mat == 2 ? 0 : mat + 1;
            get(j, sc + SC_MATERIAL + mat * 512, be32(item), mat_size, tags[slot]);
        }
        const uint8_t* instance = fetch(j, sc + SC_INSTANCE + inst * 32, be32(item + 8), 32, tags[slot]);
        object_ahead(j, object);

        for (int32_t i = 0; i < n; i++, item += 12) {
            const uint32_t slot2 = slot ^ 1, mat_ea = be32(item);
            const uint8_t *object2 = object, *instance2 = instance;
            uint32_t mat2 = mat;
            if (i + 1 < n) {                                /* the next item's */
                const uint32_t ea = be32(item + 12);
                object2 = fetch(j, sc + SC_OBJECT + slot2 * 32, be32(item + 16), 32, tags[slot2]);
                if (ea != mat_ea) {
                    mat2 = mat == 2 ? 0 : mat + 1;
                    get(j, sc + SC_MATERIAL + mat2 * 512, ea, mat_size, tags[slot2]);
                }
                if (be32(item + 20) != be32(item + 8)) {
                    inst ^= 1;
                    instance2 = fetch(j, sc + SC_INSTANCE + inst * 32, be32(item + 20), 32, tags[slot2]);
                }
                object_ahead(j, object2);
                if (i + 2 < n) {
                    ahead(j, be32(item + 28), 32);
                    ahead(j, be32(item + 32), 32);
                    if (be32(item + 24) != ea) ahead(j, be32(item + 24), mat_size);
                }
            }
            tag_wait(j, tags[slot], 0xFBF0);

            if (!split || object[3] >> 5 == part) {
                const int visible = !(object[0] & 64) && !instance[0];
                j->object = object;
                j->instance = instance;
                if (visible || j->exact) {
                    j->geom = fetch(j, LS_GEOM, be32(object + 4) & ~15u, 112, tags[slot]);
                    j->placed = fetch(j, LS_OBJECT_3X4, be32(object + 8), 48, tags[slot]);
                    j->local = fetch(j, LS_LOCAL_4X4, be32(object + 12), 64, tags[slot]);
                }
                const uint32_t material = sc + SC_MATERIAL + mat * 512;
                int patched = 0;
                if (mat_ea != set_ea) {
                    set_textures(j, material);
                    if (unlikely(j->waves)) j->waves = has_waves(j, material);
                    patched = set_constants(j, material, set_ls);
                    if (!split) { set_ls = material; set_ea = mat_ea; }
                }
                if (animated) set_animations(j, material);
                tag_wait(j, tags[slot], 0xFFD0);
                if (visible) {
                    if (unlikely(j->city != NULL)) name_material(j, be32(item + 4));
                    if (plain) draw_plain(j);
                    else if (!j->lamps) draw_full(j);
                    else {                                  /* (recorded or replayed: draw_lamps() in the game) */
                        memcpy(lamp->object, object, 32);
                        memcpy(lamp->instance, instance, 48);
                        place_lamp(j, lamp);
                        fade(j->lamps, lamp);
                        if (lamp_shines(lamp)) draw_lamp(j, lamp, patched);
                    }
                    if (unlikely(j->movers)) tell_moved(j, be32(item + 4));
                }
            }
            slot = slot2; mat = mat2; object = object2; instance = instance2;
        }
    }
}

/* The same for a pass of lamps, in the game's way: LAMPS_AHEAD items at a time are loaded, looked at, and written. */
static void draw_lamps(job_t* j, const range_t* ranges, uint32_t n_ranges, const uint32_t* tags)
{
    const uint32_t sc = j->scratch, mat_size = (in32(j, IN_MAT_SIZE) + 15) & ~15u, part = in32(j, IN_PART);
    const uint32_t program = (in32(j, IN_FP_USES) + 127) & ~127u;
    const int split = in8(j, IN_SPLIT) != 0, animated = in_reg(j, IN_ANIM_N) > 0;
    uint32_t slot = 0, mat = 0, inst = 0, set_ea = 0, set_ls = 0;
    uint32_t material_ea[3] = { 0, 0, 0 };                  /* what the three slots for materials hold */
    lamp_t lamps[LAMPS_AHEAD];

    for (uint32_t k = 0; k < n_ranges; k++) {
        const uint8_t* item = read_items(j, ranges[k], tags[0]);
        tag_wait(j, tags[0], 0xFA10);
        const uint32_t n = (ranges[k].to - ranges[k].from) / 12;
        if (k + 1 < n_ranges) ahead(j, ranges[k + 1].from, 1);
        get(j, sc + SC_INSTANCE + inst * 32, be32(item + 8), 32, tags[slot]);

        /* (Which slot a material goes to can be seen: behind a material that ends inside its last vector lies what the slot
         * held before. So they change as in draw_items(), at the lamps of other jobs too.) */
        uint32_t mat_ea = set_ea;
        for (uint32_t at = 0, m; at < n; at += m, item += m * 12) {
            m = n - at < LAMPS_AHEAD ? n - at : LAMPS_AHEAD;
            for (uint32_t i = 0, last = mat_ea; i < m; i++) {
                const uint32_t ea = be32(item + i * 12);
                ahead(j, be32(item + i * 12 + 4), 32);
                ahead(j, be32(item + i * 12 + 8), 32);
                if (ea != last) ahead(j, ea, mat_size);
                last = ea;
            }
            for (uint32_t i = 0; i < m; i++) {
                memcpy(lamps[i].object, fetch(j, sc + SC_OBJECT + (slot ^ (i & 1)) * 32, be32(item + i * 12 + 4), 32, tags[0]), 32);
                object_ahead(j, lamps[i].object);
            }
            for (uint32_t i = 0; i < m; i++) {
                lamp_t* const l = &lamps[i];
                const uint8_t* const it = item + i * 12;
                const uint32_t slot_ls = sc + SC_INSTANCE + inst * 32;
                if (at + i + 1 < n && be32(it + 20) != be32(it + 8)) {      /* the next one's, into the other slot */
                    inst ^= 1;
                    get(j, sc + SC_INSTANCE + inst * 32, be32(it + 20), 32, tags[slot]);
                }
                memcpy(l->instance, j->ls + slot_ls, 48);
                l->mine = !split || l->object[3] >> 5 == part;
                l->visible = l->mine && !(l->object[0] & 64) && !l->instance[0];
                if (!l->visible) { l->world[3] = _mm_setzero_si128(); continue; }
                j->geom = fetch(j, LS_GEOM, be32(l->object + 4) & ~15u, 112, tags[slot]);
                j->placed = fetch(j, LS_OBJECT_3X4, be32(l->object + 8), 48, tags[slot]);
                j->local = fetch(j, LS_LOCAL_4X4, be32(l->object + 12), 64, tags[slot]);
                place_lamp(j, l);
            }
            for (uint32_t i = m; i & 3; i++) memset(&lamps[i], 0, sizeof lamps[i]);
            uint32_t seen = 0;
            for (uint32_t i = 0; i < m; i++) {
                if (!(i & 3)) fade(j->lamps, &lamps[i]);
                lamps[i].visible &= lamp_shines(&lamps[i]);
                seen += (uint32_t)lamps[i].visible;
            }
            if (j->lamps->always && seen && likely(!j->test)) {             /* (a replay has the atomics one by one) */
                j->program_ea = atomic_add(j, in32(j, IN_FP_COUNTER), seen * program);
                j->programs_got = seen;
            }
            for (uint32_t i = 0; i < m; i++, slot ^= 1) {
                const lamp_t* const l = &lamps[i];
                const uint32_t ea = be32(item + i * 12);
                tag_wait(j, tags[slot], 0xFBF0);
                if (ea != mat_ea) { mat = mat == 2 ? 0 : mat + 1; mat_ea = ea; }
                if (!l->mine) continue;
                const uint32_t material = sc + SC_MATERIAL + mat * 512;
                if (ea != material_ea[mat]) { get(j, material, ea, mat_size, tags[slot]); material_ea[mat] = ea; }
                int patched = 0;
                j->object = l->object;
                j->instance = l->instance;
                if (ea != set_ea) {
                    set_textures(j, material);
                    patched = set_constants(j, material, set_ls);
                    if (!split) { set_ls = material; set_ea = ea; }
                }
                if (animated) set_animations(j, material);
                tag_wait(j, tags[slot], 0xFFD0);
                if (l->visible) draw_lamp(j, l, patched);
            }
        }
    }
    programs_written(j);
}

/* Steps 1 to 6. Leaves the header in local store. The manager's functions and its interrupt handler run below the frame
 * at j->sp; nothing of it is read afterwards (put_single's three words are read from below it, and nothing here writes
 * them). */
static void draw_list(job_t* j, uint32_t header, uint32_t tag0)
{
    spu_context* const c = j->c;
    const u128 stack = c->gpr[1];
    j->which = 0;
    j->mem = j->ls;
    list_begin(j);
    if (likely(!j->exact)) watch_code(j);

    c->gpr[1] = spu_ai(stack, -FRAME);
    const uint8_t* const dir_end = fetch(j, j->sp + FRAME_LIST_END, in32(j, IN_DIR_END), 4, tag0);
    uint32_t tags[2] = { tag0, tag0 };
    u128 tag_answer = stack;
    if (unlikely(j->exact || j->test)) {                    /* a second DMA tag, for loading one item ahead */
        manager_call(j, M_TAG, 0xF4C8);
        tag_answer = c->gpr[3];
        tags[1] = tag_answer._u32[0];
        window(j, 0xF4D8);
    }
    tag_wait(j, tag0, 0xF520);

    range_t ranges[MAX_ENTRIES];
    const uint32_t n_ranges = read_directory(j, in32(j, IN_DIR), be32(dir_end), tag0, ranges);
    lamps_t lamps;
    if (is_lamps(j) && n_ranges) lamps_begin(j, &lamps);
    if (j->lamps && !j->exact) draw_lamps(j, ranges, n_ranges, tags);
    else draw_items(j, ranges, n_ranges, tags);

    /* the header and the last block */
    __m128i h[2];
    list_header(j, h);
    wrq(j, header, h[0]);
    wrq(j, header + 16, h[1]);
    if (j->first) {
        put(j->mem + j->cur, 0, 0x20000);                   /* RETURN */
        send_block(j);
    }
    if (unlikely(j->exact)) {
        c->gpr[3] = tag_answer;
        manager_call(j, M_FREE_TAG, 0x10248);               /* (it looks after the next job's loading too: the manager does
                                                             * that again when this job has ended) */
        window(j, 0x10250);
    }
    c->gpr[1] = stack;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The job                                                                                                            */
/* ------------------------------------------------------------------------------------------------------------------ */
/* Is it a job of which every step is known here (draw_list.h), with buffers where they belong? */
static int known(const job_t* j, uint32_t header)
{
    int patches;
    if (((header | j->in | j->block[0] | j->scratch) & 15) || j->in > LS_SIZE - IN_END || header > LS_SIZE - HEADER ||
        j->block[0] > LS_SIZE - 2 * BLOCK || j->scratch > LS_SIZE - SC_END)
        return 0;
    if (is_lamps(j)) {
        const uint32_t bytes = in32(j, IN_FP_USES);
        if (!known_class(j, &patches)) return 0;
        /* (without a constant in it nothing is copied, and its size is whatever was there) */
        if (patches && (!bytes || bytes > IN_END - IN_FP_TABLE || (bytes & 15))) return 0;
        return j->scratch <= LS_SIZE - SC_END - 16;             /* read behind the second instance */
    }
    return known_class(j, &patches);
}

/* The rest of the start-up code, then the translated steps 1 to 6. */
COLD void translated_draw_list(job_t* j, uint32_t header, uint32_t tag0)
{
    spu_context* const c = j->c;
    const u128 stack = c->gpr[1];
    memset(j->ls + LS_CLEARED, 0, LS_CLEARED_END - LS_CLEARED);
    for (uint32_t at = LS_CTORS, fn; (fn = rd32(j, at)) != 0xFFFFFFFFu; at -= 4) call(j, fn, 0x12054);
    c->gpr[1] = stack;
    c->gpr[3] = spu_il((int32_t)j->in);
    c->gpr[4] = spu_il((int32_t)tag0);
    c->gpr[5] = spu_il((int32_t)j->block[0]);
    c->gpr[6] = spu_il((int32_t)j->scratch);
    c->gpr[7] = spu_il((int32_t)j->record_tag);
    c->gpr[8] = spu_il((int32_t)j->block_tag);
    c->gpr[9] = spu_il((int32_t)header);
    call(j, CORE, 0x10660);
    c->gpr[1] = stack;
}

/* PS3_DRAW_LIST_LIVE: a replay goes the way of the game (1), or that with the blocks in local store (2). */
COLD int replay_live(void)
{
    static int mode = -1;
    if (mode < 0) {
        const char* const e = getenv("PS3_DRAW_LIST_LIVE");
        mode = e && (*e == '1' || *e == '2') ? *e - '0' : 0;
    }
    return mode;
}

static int draw_list_job(spu_context* c)
{
    if (c->gpr[4]._u32[0] || ls_u32(c, LS_MAIN) != INNER) return 0;     /* (the original stops the SPU for the first) */
    if (unlikely(s_count < 0)) count_start();
    const uint64_t began = unlikely(s_count > 0) ? __rdtsc() : 0;
    job_t job, *const j = &job;
    const u128 r0 = c->gpr[0], r1 = c->gpr[1], manager = c->gpr[3];
    const uint32_t sp = r1._u32[0];
    j->c = c;
    j->ls = c->ls;
    j->exact = (g_spu_jobrec_mode & (SPU_JOBREC_RECORD | SPU_JOBREC_REPLAY)) != 0;
    j->in_place = !j->exact;
    j->city = NULL;
    j->city_depth = 0;
    j->sp = sp - FRAMES - FRAME;

    /* the start-up code; it takes its own time for the manager, which does not look at it */
    u128 before = spu_il(0), after = before;
    if (unlikely(j->exact)) {
        const u128 t = spu_rdch(c, SPU_RdDec);
        before = spu_sf(spu_rdch(c, SPU_RdDec), t);
    }
    wrq(j, sp + 16, spu__xl(r0));
    wrq(j, LS_MANAGER, spu__xl(manager));

    /* main */
    const uint32_t result_ea = rd32(j, rd32(j, manager._u32[0] + M_JOB) + 8);
    c->gpr[1] = spu_ai(r1, -0x100);
    const buffer_t in = job_buffer(j, 0, 0x10888), out = job_buffer(j, 1, 0x108C8), work = job_buffer(j, 2, 0x10908);
    wrq(j, LS_STARTED, _mm_set1_epi32(1));
    c->gpr[3] = spu_ai(manager, M_READY);
    manager_call(j, M_READY, 0x10940);
    window(j, 0x10948);
    c->gpr[1] = spu_ai(r1, -FRAMES);

    const uint32_t header = out.lsa;
    j->in = in.lsa;
    j->scratch = work.lsa;
    j->record_tag = work.tag;
    j->block_tag = out.tag;
    j->block[0] = header + 128;
    j->block[1] = header + 128 + BLOCK;
    j->test = 0;
    const int old = !known(j, header);
    if (unlikely(old)) translated_draw_list(j, header, in.tag);
    else {
        if (unlikely(j->exact)) {
            j->test = (g_spu_jobrec_mode & SPU_JOBREC_REPLAY) && replay_live() && spu_native_replay_begin(c) ? replay_live() : 0;
            if (j->test) { j->exact = 0; j->in_place = j->test == 1; }
        }
        j->movers = j->slides = j->waves = 0;
        if (likely(!j->exact && !j->test) && !is_lamps(j)) { ask_city(j); ask_movers(j); }
        draw_list(j, header, in.tag);
        if (unlikely(j->test)) {
            /* The recorded commands up to the header's are taken as given. The last of them are those of M_FREE_TAG if the
             * manager is waiting for the next job's transfers (tag 3), and else the job's own last wait. */
            spu_native_replay_end(c, 1);
            c->mfc_tag_mask = c->mfc_tag_status = rd32(j, LS_LOADING) == 2 ? 8 : j->waited;
            spu_native_dead_ls(0, 0x4000);                                  /* the manager's part in them */
            spu_native_dead_ls(0x3F9C0, 0x3FEC0);                           /* take_interrupt's, which the start of the replay forgot */
            if (j->test == 1) spu_native_dead_ls(j->block[0], j->block[0] + 2 * BLOCK);
            j->exact = 1;
        }
        if (unlikely(j->exact)) {
            spu_native_dead_ls(LS_STARTED, LS_CLEARED_END);
            spu_native_dead_ls(j->scratch, j->scratch + SC_END);
        }
    }
    send(j, header, result_ea, HEADER, out.tag);
    if (unlikely(began)) count(j, rd32(j, header + 8), rd32(j, header + 16), old, began);

    /* the end of the start-up code */
    if (unlikely(j->exact)) {
        const u128 t = spu_rdch(c, SPU_RdDec);
        after = spu_sf(spu_rdch(c, SPU_RdDec), t);
        spu_native_dead_ls(sp > 0x1980u ? sp - 0x1980u : 0, sp & ~15u);
    }
    c->gpr[3] = spu_a(before, after);
    c->gpr[0] = r0;
    c->gpr[1] = r1;
    c->int_enable = 0;
    return 1;
}

SPU_NATIVE(jobmod_e8de8458194f_edf40, 0x11F40, draw_list_job)
