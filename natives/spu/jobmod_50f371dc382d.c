/* The scene walk: which parts of the world are drawn (entry 0x7D90, module base 0x4000).
 *
 * WHAT THE JOB DOES
 * One job for each part of the scene and each camera: it walks the tree of that part (draw_walk.h) and writes the items to be
 * drawn, sorted by their key byte (stable), 12 bytes each, and a 256-byte header with the end index of every key. Both go to
 * memory taken with two atomic counters; the draw list jobs read them there.
 *
 * THE TWO WAYS IN
 *   walk_job     the whole job as PC code on the game's memory (njob.h). Parameters, planes, tree and objects are read where they
 *                are, the lists go straight to where the draw list jobs read them. PS3_PC_WALK=0 turns it off.
 *   0x4A90, 0x7D90   the older way, inside the imitated SPU: the same walk, with its input, its output and the counters by way of the
 *                local store. It runs when walk_job is off or declines, and while jobs are recorded or replayed (there the
 *                original's DMA commands go out one by one and in the same order, and the walk reads each node from the local store).
 *
 * WHAT walk_job NO LONGER DOES
 * The gathering of parameters, planes and first list (3 DMAs, up to 16 KB), a DMA for each node (500 a job, up to 2500), the output
 * twice (unsorted in one buffer, sorted in another, then a DMA list), the job manager's buffers and their tags, the module's own
 * start-up code. The output still goes out every 1792 items: a reader takes a header's items as one piece.
 *
 * SWITCHES
 *   PS3_PC_WALK_ATONCE=0   box by box, as before (default 1: planes_for_many and node.clear in draw_walk.h)
 *   PS3_PC_WALK_GAPS=0     only instances side by side are looked at together, as before (default 1: over the gaps in the lists, too)
 *   PS3_PC_WALK_CITY=0     the static city is asked about each item by itself, twice for those that are not its (default 1: 64 at a time, once)
 *   PS3_PC_WALK_KEPT=1     the boxes of the scene's own lists are kept between pictures (kept_boxes.h). Not set: off
 *   PS3_PC_WALK_CHECK=1    each job walks box by box (and asks the city one by one) as well and counts the differences: a line in the log for the first 8, a sum every
 *                          20,000 jobs. An item missing is a fault. (The city's counts of visible items are too high then.)
 *
 *   PS3_PC_JOBS_VERIFY=205 (wws_njob.c) compares with the original job. That one knows nothing of the static city (PS3_PC_CITY=3), whose items
 *                          the walk leaves out: they are listed there, and counted: one line every 20,000 jobs.
 *
 * walk_job declines (nothing is written) when its input is not the three pieces the game describes. */
#include "native.h"
#include "draw_job.h"
#include "draw_walk.h"

extern uint8_t* vm_base;

/* ---- the job on the game's memory ------------------------------------------------------------------------------------------ */

static void ask_direct(walk* w, slot* s, uint32_t ea, uint32_t size)    /* a node that is not in ordinary memory (or a replay) */
{
    wws_njob* const nj = (wws_njob*)w->user;
    s->p = size ? nj->read(nj, ea, size) : NULL;
    if (UNLIKELY(!s->p && size)) odd("a node that cannot be read", ea);
}
static void arrive_direct(walk* w, slot* s) { (void)w; (void)s; }

static __attribute__((noinline)) void write_direct(walk* w)
{
    wws_njob* const nj = (wws_njob*)w->user;
    uint8_t *const header = w->room->header, *const sorted = w->room->sorted;
    const uint32_t bytes = sort_items(w, header + HEADER_ENDS, sorted) * ITEM_SIZE, size = (bytes + 127u) & ~127u;
    /* Zeros where the PS3 sent what its buffer held: behind the last item, and in the three bytes behind the header's single one. The
     * draw lists read that byte alone, and items up to the last key's end. */
    uint8_t* const marks = draw_as_ps3(nj) ? w->room->marks : NULL;

    const uint32_t header_ea = draw_add(nj, w->head_counter, HEADER_SIZE);
    if (header_ea + HEADER_SIZE > w->head_limit || !header_ea) return;          /* no room: these items are not drawn */
    uint32_t items_ea = draw_add(nj, w->item_counter, size);
    if (items_ea + size > w->item_limit || !items_ea) {                         /* no room: a header without items */
        memset(header + HEADER_ENDS, 0, 2 * KEYS);
        items_ea = 0;
    } else {
        memset(sorted + bytes, 0, size - bytes);
        for (uint32_t done = 0; done < size; done += INPUT_MAX) {
            const uint32_t n = size - done < INPUT_MAX ? size - done : INPUT_MAX, used = bytes - done < n ? bytes - done : n;
            if (marks) { memset(marks, 0, used); memset(marks + used, 1, n - used); }
            nj->put(nj, items_ea + done, sorted + done, n, marks);
        }
    }
    const uint32_t v = __builtin_bswap32(items_ea);
    memcpy(header + HEADER_ITEMS, &v, 4);
    static const uint8_t between[HEADER_SIZE] = { [HEADER_BYTE + 1] = 1, 1, 1 };
    nj->put(nj, header_ea, header, HEADER_SIZE, between);
}

/* ---- PS3_PC_WALK_CHECK=1: the same walk box by box beside the one with the planes for many at once ---- */
typedef struct kept { uint32_t (*it)[3]; uint32_t n, room; } kept;
static SPU_THREAD_LOCAL kept t_kept[2];                 /* 0: box by box, 1: the job's own */
static void keep_items(walk* w, kept* k)
{
    if (k->n + w->count > k->room) {
        const uint32_t room = 2 * (k->n + w->count);
        void* const more = realloc(k->it, (size_t)room * ITEM_SIZE);
        if (!more) return;
        k->it = more; k->room = room;
    }
    for (uint32_t i = 0; i < w->count; i++) memcpy(k->it[k->n++], w->room->items[i].w, ITEM_SIZE);
}
static void write_kept(walk* w) { keep_items(w, &t_kept[0]); w->count = 0; memset(w->per_key, 0, sizeof w->per_key); }
static void write_both(walk* w) { keep_items(w, &t_kept[1]); write_direct(w); }
/* how many items the two have in common, in any order (an item too many moves those behind it) */
static uint32_t in_both(const kept* a, const kept* b)
{
    uint8_t* const taken = calloc(b->n + 1, 1);
    uint32_t both = 0, at = 0;
    for (uint32_t i = 0; taken && i < a->n; i++)
        for (uint32_t t = 0; t < b->n; t++) {
            const uint32_t k = at + t < b->n ? at + t : at + t - b->n;
            if (taken[k] || memcmp(a->it[i], b->it[k], ITEM_SIZE)) continue;
            taken[k] = 1;
            both++;
            at = k + 1 < b->n ? k + 1 : 0;
            break;
        }
    free(taken);
    return both;
}
static void check_kept(int changed)
{
    static uint32_t walks, wrong, moved, missing, more;
    kept *const a = &t_kept[0], *const b = &t_kept[1];
    const uint32_t n = __atomic_add_fetch(&walks, 1, __ATOMIC_RELAXED);
    if (changed) __atomic_fetch_add(&moved, 1, __ATOMIC_RELAXED);
    else if (a->n != b->n || memcmp(a->it, b->it, (size_t)a->n * ITEM_SIZE)) {
        const uint32_t both = in_both(a, b);
        __atomic_fetch_add(&missing, a->n - both, __ATOMIC_RELAXED);
        __atomic_fetch_add(&more, b->n - both, __ATOMIC_RELAXED);
        if (__atomic_fetch_add(&wrong, 1, __ATOMIC_RELAXED) < 8)
            fprintf(stderr, "[scene walk] check: %u items instead of %u, %u missing, %u too many%s\n", b->n, a->n, a->n - both, b->n - both, a->n == both && b->n == both ? ", another order" : "");
    }
    if (n % 20000 == 0 && g_kept_on)
        fprintf(stderr, "[scene walk] kept boxes: %u lists walked by them, %u without, %u walks not begun because nothing in the tree is for their pass; renewed %u whole lists and %u lines; %u looks whether they still hold, %u did not and nobody had told (must be 0)\n",
                __atomic_load_n(&s_kept_walks, __ATOMIC_RELAXED), __atomic_load_n(&s_kept_old, __ATOMIC_RELAXED), __atomic_load_n(&s_kept_empty, __ATOMIC_RELAXED), __atomic_load_n(&s_kept_renewed, __ATOMIC_RELAXED),
                __atomic_load_n(&s_kept_lines, __ATOMIC_RELAXED), __atomic_load_n(&s_kept_looks, __ATOMIC_RELAXED), __atomic_load_n(&s_kept_found, __ATOMIC_RELAXED));
    if (n % 20000 == 0)
        fprintf(stderr, "[scene walk] check: %u walks, %u differ: %u items missing (must be 0), %u too many; %u more walks not compared, the scene changed meanwhile\n", n,
                __atomic_load_n(&wrong, __ATOMIC_RELAXED), __atomic_load_n(&missing, __ATOMIC_RELAXED), __atomic_load_n(&more, __ATOMIC_RELAXED), __atomic_load_n(&moved, __ATOMIC_RELAXED));
}
/* The walk box by box, its items into t_kept[0]. */
static void walk_kept(const walk* from, const uint8_t* par, const uint8_t* planes, const uint8_t* list, uint32_t list_size)
{
    walk w = *from;
    slot s[2];
    t_kept[0].n = 0;
    w.write = write_kept;
    w.at_once = w.gaps = w.kept = w.city_many = 0;
    if (walk_begin(&w, par, planes, from->city && from->city_listed ? CITY_LISTED : CITY_LEFT_OUT)) walk_all(&w, s, list, list_size);
}

/* ---- compared with the original job: how much of it the static city takes, by kind of view ---- */
static __attribute__((noinline)) void count_city(const walk* w, const uint8_t* par)
{
    static struct { uint32_t walks, some, items; } n[4];        /* the picture, shadow maps; + 2: the things that can move */
    static uint32_t jobs;
    const uint32_t kind = !(w->draw_mask & 1u) + 2u * (par[P_HEADER_BYTE] == 1), left = w->city ? w->city_n[PC_CITY1_OWNED] : 0;
    __atomic_fetch_add(&n[kind].walks, 1, __ATOMIC_RELAXED);
    if (left) { __atomic_fetch_add(&n[kind].some, 1, __ATOMIC_RELAXED); __atomic_fetch_add(&n[kind].items, left, __ATOMIC_RELAXED); }
    if (__atomic_add_fetch(&jobs, 1, __ATOMIC_RELAXED) % 20000) return;
#define N(k) __atomic_load_n(&n[k].some, __ATOMIC_RELAXED), __atomic_load_n(&n[k].walks, __ATOMIC_RELAXED), __atomic_load_n(&n[k].items, __ATOMIC_RELAXED)
    fprintf(stderr, "[scene walk] against the original: the static city's items are left out in play, on purpose; listed here, so they do not count as wrong. "
            "Walks with some: picture %u of %u (%u items), picture, what can move %u of %u (%u), shadow maps %u of %u (%u), shadow maps, what can move %u of %u (%u)\n", N(0), N(2), N(1), N(3));
#undef N
}

static int walk_job(wws_njob* nj)
{
    static draw_switch on = { "PS3_PC_WALK", "the walk through the scene as PC code on the game's memory", 0 };
    static draw_switch at_once = { "PS3_PC_WALK_ATONCE", "the scene walk: the view's planes for many boxes at once, nothing asked inside a box that is all in view", 0 };
    static int check, mixed;                            /* 0 not asked yet, 1 off, 2 on */
    static draw_switch gaps = { "PS3_PC_WALK_GAPS", "the scene walk: many instances at once also where a list has gaps", 0 };
    static draw_switch many = { "PS3_PC_WALK_CITY", "the scene walk: the static city is asked about many items at once, one look at its table each", 0 };
    static int kept_said;
    if (!draw_job_on(&on)) return 0;
    if (UNLIKELY(!kept_said) && !__atomic_exchange_n(&kept_said, 1, __ATOMIC_RELAXED))
        pc_switch_add("PS3_PC_WALK_KEPT", "Scene", "the scene walk: the boxes of the scene's lists are kept between pictures", g_kept_on != 0, NULL);
    if (UNLIKELY(!check)) { const char* const e = getenv("PS3_PC_WALK_CHECK"); check = e && e[0] == '1' ? 2 : 1; }
    if (UNLIKELY(!mixed)) { const char* const e = getenv("PS3_PC_JOBS_AGAINST"); mixed = e && !strcmp(e, "mixed") ? 2 : 1; }    /* (scene_walk below leaves them out, too) */

    /* the parameters, the planes, the first list */
    draw_piece in[3];
    if (draw_pieces(nj, 0, in, 3) != 3 || in[0].size != P_FIRST_PLANE) return 0;
    const uint8_t* const par = in[0].p;
    const uint32_t list_size = be32(par + P_LIST_SIZE);
    if (in[1].size != be32(par + P_PLANES) * PLANE_SIZE || in[2].size != ((list_size + 15u) & ~15u)) return 0;

    walk w;
    w.room = walk_room_get();
    if (!w.room) return 0;
    w.user = nj;
    w.mem = nj->job ? vm_base : NULL;                   /* (a replay: what the recording has, by nj->read) */
    w.fetch = ask_direct;
    w.arrive = arrive_direct;
    w.write = write_direct;
    w.at_once = draw_job_on(&at_once);
    w.gaps = draw_job_on(&gaps);
    w.city_many = draw_job_on(&many);
    w.kept = g_kept_on && w.mem && w.at_once;
    w.first = w.kept ? in[2].ea : 0;
    memset(w.room->header, 0, HEADER_ENDS);
    memcpy(w.room->header, par + P_HEADER, 8);
    w.room->header[HEADER_BYTE] = par[P_HEADER_BYTE];

    const unsigned was = draw_float_begin();
    const int compared = nj->job && nj->capture && mixed == 1;       /* (PS3_PC_JOBS_VERIFY) */
    const int ok = walk_begin(&w, par, in[1].p, compared ? CITY_LISTED : nj->job ? CITY_LEFT_OUT : CITY_NONE);
    if (ok) {
        slot s[2];
        const int checked = UNLIKELY(check == 2) && w.at_once && nj->job;
        if (checked) {
            t_kept[1].n = 0;
            w.write = write_both;
        }
        walk_all(&w, s, in[2].p, list_size);
        if (checked) {
            walk_kept(&w, par, in[1].p, in[2].p, list_size);
            kept first = t_kept[0];
            if (first.n != t_kept[1].n || memcmp(first.it, t_kept[1].it, (size_t)first.n * ITEM_SIZE)) {     /* once more: is it the scene that changed? */
                t_kept[0] = (kept){ 0 };
                walk_kept(&w, par, in[1].p, in[2].p, list_size);
                const int changed = t_kept[0].n != first.n || memcmp(t_kept[0].it, first.it, (size_t)first.n * ITEM_SIZE);
                free(first.it);
                check_kept(changed);
            } else check_kept(0);
        }
    }
    draw_float_end(was);
    if (UNLIKELY(compared) && ok) count_city(&w, par);
    return ok;
}

/* ---- the older way: inside the imitated SPU -------------------------------------------------------------------------------- */
enum {
    /* the input: parameters, planes and first list, then two buffers for nodes */
    P_NODE_BUFFERS = 0x4000, NODE_BUFFER = 0x4000,
    /* the output buffer */
    O_DMA_LIST = 0x60, O_HEADER = 0x100, O_ITEMS = 0x200,
    /* the job's variables in local store: the original's stack of nodes and everything it clears at the start. Nobody else reads them */
    V_MANAGER = 0x8240, V_STARTED = 0x8250, V_FIRST = 0x8260, V_END = 0x10880,
};
typedef struct spu_side { spu_context* ctx; uint32_t out, tag; } spu_side;

/* ---- commands to the DMA engine: interrupts off around each, as the original has it ---- */
static void dma(spu_context* ctx, uint32_t lsa, uint32_t ea, uint32_t size, uint32_t tag, uint32_t cmd)
{
    ctx->int_enable = 0;
    spu_wrch(ctx, MFC_LSA, spu_make_preferred_u32(lsa));
    spu_wrch(ctx, MFC_EAL, spu_make_preferred_u32(ea));
    spu_wrch(ctx, MFC_Size, spu_make_preferred_u32(size));
    spu_wrch(ctx, MFC_TagID, spu_make_preferred_u32(tag));
    spu_wrch(ctx, MFC_Cmd, spu_make_preferred_u32(cmd));
    ctx->int_enable = 1;
}
static void dma_wait(spu_context* ctx, uint32_t tag)
{
    const uint32_t mask = 1u << (tag & 31u);
    uint32_t done;
    do {
        ctx->int_enable = 0;
        spu_wrch(ctx, MFC_WrTagMask, spu_make_preferred_u32(mask));
        spu_wrch(ctx, MFC_WrTagUpdate, spu_make_preferred_u32(1));
        done = spu_rdch(ctx, MFC_RdTagStat)._u32[0];
        ctx->int_enable = 1;
    } while (done != mask);
}
/* the word at ea += v; the old value (the line goes through local store 0x80, as in the original) */
static uint32_t counter_add(spu_context* ctx, uint32_t ea, uint32_t v)
{
    const uint32_t line = ea & ~127u, at = 128u + (ea & 124u);
    uint32_t old, lost;
    ctx->int_enable = 0;
    do {
        spu_wrch(ctx, MFC_LSA, spu_make_preferred_u32(128));
        spu_wrch(ctx, MFC_EAL, spu_make_preferred_u32(line));
        spu_wrch(ctx, MFC_Cmd, spu_make_preferred_u32(MFC_GETLLAR_CMD));
        (void)spu_rdch(ctx, MFC_RdAtomicStat);
        old = ls_u32(ctx, at);
        ls_put32(ctx, at, old + v);
        spu_wrch(ctx, MFC_LSA, spu_make_preferred_u32(128));
        spu_wrch(ctx, MFC_EAL, spu_make_preferred_u32(line));
        spu_wrch(ctx, MFC_Cmd, spu_make_preferred_u32(MFC_PUTLLC_CMD));
        lost = spu_rdch(ctx, MFC_RdAtomicStat)._u32[0];
    } while (lost);
    ctx->int_enable = 1;
    return old;
}

static void ask_spu(walk* w, slot* s, uint32_t ea, uint32_t size)
{
    spu_context* const ctx = ((spu_side*)w->user)->ctx;
    s->p = ctx->ls + s->lsa;
    s->wait = 1;
    dma(ctx, s->lsa, ea, size, s->tag, MFC_GET_CMD);
}
static void arrive_spu(walk* w, slot* s) { dma_wait(((spu_side*)w->user)->ctx, s->tag); }

static __attribute__((noinline)) void write_spu(walk* w)
{
    const spu_side* const to = (const spu_side*)w->user;
    spu_context* const ctx = to->ctx;
    const uint32_t header = to->out + O_HEADER;
    dma_wait(ctx, to->tag);                             /* the last output has left the buffer */
    const uint32_t n = sort_items(w, ctx->ls + header + HEADER_ENDS, ctx->ls + to->out + O_ITEMS);

    const uint32_t header_ea = counter_add(ctx, w->head_counter, HEADER_SIZE);
    if (header_ea + HEADER_SIZE > w->head_limit || !header_ea) return;          /* no room: these items are not drawn */

    const uint32_t size = (n * ITEM_SIZE + 127u) & ~127u;
    const uint32_t items_ea = counter_add(ctx, w->item_counter, size);
    if (items_ea + size > w->item_limit || !items_ea) {                         /* no room: a header without items */
        memset(ctx->ls + header + HEADER_ENDS, 0, 2 * KEYS);
        ls_put32(ctx, header + HEADER_ITEMS, 0);
        dma(ctx, header, header_ea, HEADER_SIZE, to->tag, MFC_PUT_CMD);
        return;
    }
    ls_put32(ctx, header + HEADER_ITEMS, items_ea);
    dma(ctx, header, header_ea, HEADER_SIZE, to->tag, MFC_PUT_CMD);

    const uint32_t list = to->out + O_DMA_LIST;
    uint32_t pieces = 0;
    for (uint32_t done = 0; done < size; pieces++) {
        const uint32_t part = size - done < 0x4000u ? size - done : 0x4000u;
        ls_put32(ctx, list + 8 * pieces, part);
        ls_put32(ctx, list + 8 * pieces + 4, items_ea + done);
        done += part;
    }
    dma(ctx, to->out + O_ITEMS, list, 8 * pieces, to->tag, MFC_PUTL_CMD);
}

/* 0x4A90 (r3 = the parameters, r4 = the planes, r5 = the first list, r6 = the buffers: {tag, address} x 3) */
static int scene_walk(spu_context* ctx)
{
    const uint32_t par = ctx->gpr[3]._u32[0], bufs = ctx->gpr[6]._u32[0], sp = ctx->gpr[1]._u32[0];
    const uint32_t out = ls_u32(ctx, bufs + 12), unsorted = ls_u32(ctx, bufs + 20);
    if ((par | out | unsorted | bufs) & 15u) return 0;
    if (par > SPU_LS_SIZE - P_NODE_BUFFERS - 2 * NODE_BUFFER || out > SPU_LS_SIZE - O_ITEMS - 0x5400u ||
        unsorted > SPU_LS_SIZE - 0x7000u || bufs > SPU_LS_SIZE - 32) return 0;
    const uint32_t n_planes = ls_u32(ctx, par + P_PLANES), list_size = ls_u32(ctx, par + P_LIST_SIZE);
    if (n_planes > PLANES_MAX || list_size > P_NODE_BUFFERS) return 0;
    const uint32_t first = P_FIRST_PLANE + PLANE_SIZE * n_planes;
    if (first + list_size > P_NODE_BUFFERS) return 0;
    if (ctx->gpr[4]._u32[0] != par + P_FIRST_PLANE || ctx->gpr[5]._u32[0] != par + first) return 0;

    spu_side to = { ctx, out, ls_u32(ctx, bufs + 8) };
    walk w;
    w.room = walk_room_get();
    if (!w.room) return 0;
    w.user = &to;
    w.mem = g_spu_jobrec_mode & (SPU_JOBREC_RECORD | SPU_JOBREC_REPLAY) ? NULL : vm_base;
    w.fetch = ask_spu;
    w.arrive = arrive_spu;
    w.write = write_spu;
    w.at_once = w.gaps = w.kept = w.city_many = 0;      /* (what walk_job is compared with) */
    w.first = 0;
    if (!walk_begin(&w, ctx->ls + par, ctx->ls + par + P_FIRST_PLANE, w.mem != NULL)) return 0;

    ls_put_quad(ctx, sp + 16, spu__xl(ctx->gpr[0]));    /* the link goes into the caller's frame */
    memset(ctx->ls + out, 0, O_HEADER);
    ls_put32(ctx, out + O_HEADER, ls_u32(ctx, par + P_HEADER));
    ls_put32(ctx, out + O_HEADER + 4, ls_u32(ctx, par + P_HEADER + 4));
    ctx->ls[out + O_HEADER + 8] = ls_u8(ctx, par + P_HEADER_BYTE);

    slot s[2];
    for (int i = 0; i < 2; i++) {
        s[i].lsa = par + P_NODE_BUFFERS + NODE_BUFFER * (uint32_t)i;
        s[i].tag = ls_u32(ctx, bufs + 16u * (uint32_t)i);
    }
    walk_all(&w, s, ctx->ls + par + first, list_size);

    /* scratch: the original's node stack and unsorted items (not written here), the stack frames below the caller's */
    spu_native_dead_ls(V_FIRST, V_END);
    spu_native_dead_ls(unsorted, unsorted + 0x7000u);
    spu_native_dead_ls(sp > 0x1000u ? sp - 0x1000u : 0, sp & ~15u);
    return 1;
}

/* 0x7D90: r1 = stack, r3 = the job manager's table, r4 = 0. Returns the time around main in r3. */
static int scene_job(spu_context* ctx)
{
    enum { MAIN = 0x6EE0, BACK = 0x7E3C };
    if (ctx->gpr[4]._u32[0]) return 0;                  /* the original stops the SPU then */
    const uint32_t sp = ctx->gpr[1]._u32[0];
    const u128 r0 = ctx->gpr[0], r1 = ctx->gpr[1], r80 = ctx->gpr[80], r81 = ctx->gpr[81], r82 = ctx->gpr[82], r126 = ctx->gpr[126];
    ls_put_quad(ctx, sp + 16, spu__xl(r0));

    const u128 t0 = spu_rdch(ctx, SPU_RdDec);
    ls_put_quad(ctx, V_MANAGER, spu__xl(ctx->gpr[3]));
    ls_put_quad(ctx, V_STARTED, _mm_setzero_si128());
    const u128 before = spu_sf(spu_rdch(ctx, SPU_RdDec), t0);

    /* main, as the translated code makes a call */
    ctx->gpr[1] = spu_ai(r1, -96);
    ls_put_quad(ctx, sp - 96, spu__xl(r1));             /* the back chain */
    ctx->gpr[126] = spu_link(0);                        /* the module is where it was linked */
    spu_native_call(ctx, MAIN, BACK);

    const u128 t1 = spu_rdch(ctx, SPU_RdDec);
    const u128 after = spu_sf(spu_rdch(ctx, SPU_RdDec), t1);
    ctx->gpr[3] = spu_a(before, after);
    ctx->gpr[0] = r0; ctx->gpr[1] = r1;
    ctx->gpr[80] = r80; ctx->gpr[81] = r81; ctx->gpr[82] = r82; ctx->gpr[126] = r126;
    ctx->int_enable = 0;
    spu_native_dead_ls(V_FIRST, V_END);
    spu_native_dead_ls(sp > 0x1000u ? sp - 0x1000u : 0, sp & ~15u);
    return 1;
}

SPU_NATIVE(jobmod_50f371dc382d_e3d90, 0x4A90, scene_walk)
SPU_NATIVE(jobmod_50f371dc382d_e3d90, 0x7D90, scene_job)
SPU_NJOB(jobmod_50f371dc382d_e3d90, "scene walk", walk_job, 1, WWS_NMOD_ANY_ORDER | WWS_NMOD_MARKED)
