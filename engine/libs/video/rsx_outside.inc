/* rsx_outside.inc -- draws that lie outside of their target are left out (included by rsx_draw_engine.c).
 *
 * The game draws the small map as a part of the whole city's map, piece by piece, every picture; most pieces miss the target. Each one
 * went through the engine and to the graphics card for no pixel. Here a mesh's box is kept from a draw that went through, and a later
 * draw of the same mesh whose box lies beside the target ends before any work. It is asked only where it is cheap to be sure:
 *   - the target is small, and the last draw went into it with the same surface and viewport;
 *   - the mesh is an indexed one of the caches, whose bytes write tracking knows to be unchanged;
 *   - the vertex program is one that moves a box to a box (rsx_outside.h).
 * PS3_PC_DRAWS_OUTSIDE: 1 (default); 0 = everything is drawn, as before; 2 = everything is drawn, and each "outside" is compared with
 * the vertices read again and put through the program one by one ("[outside] CHECK" lines). */
#include "rsx_outside.h"

#define OUT_MOST_PX  512u                       /* targets up to this many pixels a side */
#define OUT_APART_PX 2.0f                       /* a jittered picture moves by less than one */
#define OUT_KEYS     13u
#define OUT_SETS     256u                       /* of four places each */
typedef struct {
    u32 ok, n, used, key[OUT_KEYS];             /* n: 0 = empty; ok: 0 = nothing to be said about these bytes; used: the last frame */
    eng_batch idx[4];
    const u8* runs[4];
    u32 esz, ic, vc;                            /* index sizes; places in s_ic, s_vc */
    u64 ic_key, ic_content, vc_key, vc_content, psig;
    rsx_vertex_layout_plan layout;
    float box[6];
} out_mesh;
static struct {
    int on;                                     /* -1: not looked up */
    out_prog prog[64];
    u64 n_look, n_out, n_in, n_mesh, n_prog, n_check, n_wrong;
} s_out = { .on = -1 };
static out_mesh s_out_mesh[OUT_SETS][4];

static int out_on(void)
{
    if (__builtin_expect(s_out.on < 0, 0)) { const char* e = getenv("PS3_PC_DRAWS_OUTSIDE"); s_out.on = e && *e ? atoi(e) : 1; }
    return s_out.on;
}
/* the registers that say which indexes and which places a draw reads; 0 = a kind that is not looked at */
static int out_key(u32 prim, u32* k)
{
    const u32* R = g.rsx.regs;
    const u32 fmt = R[0x1740u >> 2];
    if (prim < RSX_PRIMITIVE_TRIANGLES || !dc.n_idx || dc.n_idx > 4u || dc.n_arr || dc.inl || dc.idx_mixed || !(fmt >> 4 & 15u) || fmt >> 16) return 0;
    k[0] = prim; k[1] = fmt; k[2] = R[0x1680u >> 2]; k[3] = R[0x1738u >> 2]; k[4] = R[0x173Cu >> 2]; k[5] = R[0x1FC0u >> 2];
    k[6] = R[0x181Cu >> 2]; k[7] = R[0x1820u >> 2]; k[8] = R[0x1DACu >> 2]; k[9] = R[0x1DB0u >> 2]; k[10] = eng_idx_base();
    k[11] = dc.idx[0].first; k[12] = dc.idx[0].count;
    return 1;
}
/* the mesh of these registers and packets; NULL = not kept, *room = where it may go */
static out_mesh* out_find(const u32* k, const eng_batch* idx, u32 n, out_mesh** room)
{
    u64 h = 0x9E3779B97F4A7C15ull;
    for (u32 i = 0; i < OUT_KEYS; i += 2) h = eng_vc_mix(h, (u64)k[i] << 32 | (i + 1u < OUT_KEYS ? k[i + 1u] : 0u));
    out_mesh* set = s_out_mesh[(h ^ h >> 32) % OUT_SETS];
    out_mesh* old = set;
    for (u32 i = 0; i < 4u; i++) {
        out_mesh* q = &set[i];
        if (q->n == n && !memcmp(q->key, k, OUT_KEYS * 4u) && !memcmp(q->idx, idx, (size_t)n * sizeof *idx)) { q->used = g.frames; return q; }
        if (!q->n || (old->n && (s32)(q->used - old->used) < 0)) old = q;
    }
    if (room) *room = old;
    return NULL;
}
/* its cached index and vertex buffers are still there and still what the guest's memory holds (as dl_consts_ok) */
static int out_mesh_same(const out_mesh* q)
{
    if (q->ic >= s_ic_n || q->vc >= s_vc_n || !eng_pair_on() || !eng_ic_on() || !eng_vc_on()) return 0;
    const eng_ic_entry* e = &s_ic[q->ic];
    if (e->key != q->ic_key || !e->ibuf || !e->wt_ok || e->unhashed || !e->seen || e->skip_until > g.frames || e->content != e->wt_content || e->content != q->ic_content) return 0;
    u64 st = 0;
    for (u32 b = 0; b < q->n; b++) if (!rsx_wt_query(q->runs[b], (size_t)q->idx[b].count * q->esz, &st)) return 0;
    if (st != e->wt_stamp) return 0;
    const eng_vc_entry* v = eng_pair_try(e, q->psig, &q->layout);
    return v == &s_vc[q->vc] && v->key == q->vc_key && v->content == q->vc_content;
}
/* the places of the vertices lo .. lo + n read from the guest's memory; NULL = not all, or one has a fourth number of its own */
static const float* out_places(u32 lo, u32 n, u32 base)
{
    static rsx_vertex_fetch_plan plan;
    static rsx_vertex_ref* refs;
    static float* at;
    static u32 cap;
    if (!n || n > 65536u) return NULL;
    if (n > cap) {
        const u32 c = (n + 1023u) & ~1023u;
        rsx_vertex_ref* a = realloc(refs, (size_t)c * sizeof *refs);
        if (a) refs = a;
        float* b = realloc(at, (size_t)c * 16u);
        if (b) at = b;
        if (!a || !b) return NULL;
        cap = c;
    }
    for (u32 i = 0; i < n; i++) { refs[i].vertex_id = lo + i; refs[i].base_index = base; }
    rsx_vertex_layout_plan one;
    rsx_vertex_layout_plan_init(&one, 1u);
    rsx_vertex_fetch_plan_init_layout(&plan, &g.rsx, &one, eng_guest_ptr, NULL);
    rsx_vertex_fetch_plan_set_inline(&plan, &g.rsx, NULL, 0);
    rsx_vertex_fetch_plan_prepare_ex(&plan, refs, n, 1);
    if (one.stride != 16u || !rsx_vertex_fetch_all_ex(&plan, refs, n, (u8*)at, 1)) return NULL;
    for (u32 i = 0; i < n; i++) if (at[i * 4u + 3u] != 1.0f) return NULL;
    return at;
}
static int out_box_of(const float* at, u32 n, float* b)
{
    b[0] = b[2] = b[4] = 1e30f; b[1] = b[3] = b[5] = -1e30f;
    for (u32 i = 0; i < n; i++, at += 4) for (int c = 0; c < 3; c++) {
        if (!(at[c] > -1e30f && at[c] < 1e30f)) return 0;
        if (at[c] < b[2 * c]) b[2 * c] = at[c];
        if (at[c] > b[2 * c + 1]) b[2 * c + 1] = at[c];
    }
    return 1;
}
static const out_prog* out_program(const eng_vp_memo* vm)
{
    if (!vm || !vm->hash) return NULL;
    out_prog* p = NULL;
    for (u32 i = 0; i < 8u; i++) {
        p = &s_out.prog[(vm->hash + i) % 64u];
        if (p->hash == vm->hash) return p->ok ? p : NULL;
        if (!p->hash) break;
    }
    out_prog_make(vm->bytes, vm->instrs, p);
    p->hash = vm->hash;
    return p->ok ? p : NULL;
}
static int out_small(const rsx_dsp_surface* sf) { return sf->clip_w && sf->clip_h && sf->clip_w <= OUT_MOST_PX && sf->clip_h <= OUT_MOST_PX; }

/* sink_end_body, when a draw's geometry came from the caches (dl_consts_note): its box, once */
static void out_note(u32 prim)
{
    const dl_dcs* d = &s_dl.dcs;
    u32 k[OUT_KEYS];
    rsx_dsp_surface sf;
    if (!out_on() || !d->ok || !out_key(prim, k) || (g.rsx.regs[0x0200u >> 2] >> 16) > OUT_MOST_PX) return;
    rsx_dsp_get_surface(&g.rsx, &sf);
    if (!out_small(&sf)) return;
    out_mesh* room = NULL;
    out_mesh* q = out_find(k, d->idx, d->n_idx, &room);
    if (q && q->ic == (u32)(d->ic - s_ic) && q->ic_key == d->ic->key && q->ic_content == d->ic->content && q->vc == (u32)(d->pv - s_vc) &&
        q->vc_key == d->pv->key && q->vc_content == d->pv->content && q->psig == d->psig) return;             /* the same bytes: looked at once */
    if (!out_program(eng_vp_current())) return;
    if (!q) q = room;
    memset(q, 0, sizeof *q);
    q->n = d->n_idx; q->used = g.frames; q->esz = d->esz; q->psig = d->psig; q->layout = dc.layout;
    memcpy(q->key, k, sizeof k);
    memcpy(q->idx, d->idx, (size_t)q->n * sizeof q->idx[0]);
    memcpy(q->runs, d->runs, (size_t)q->n * sizeof q->runs[0]);
    q->ic = (u32)(d->ic - s_ic); q->ic_key = d->ic->key; q->ic_content = d->ic->content;
    q->vc = (u32)(d->pv - s_vc); q->vc_key = d->pv->key; q->vc_content = d->pv->content;
    const float* at = out_places(d->lo, d->span, eng_idx_base());
    const u32 way = s_pair_way;
    q->ok = at && out_box_of(at, d->span, q->box) && out_mesh_same(q);      /* (asked after the reading: nobody wrote meanwhile) */
    s_pair_way = way;
}
/* PS3_PC_DRAWS_OUTSIDE=2: "outside" again, from the guest's memory as it is now and vertex by vertex */
static void out_check(const out_mesh* q, const eng_vp_memo* vm, const float* scale, const float* move, float w, float h)
{
    const eng_ic_entry* e = &s_ic[q->ic];
    const float* at = out_places(e->lo, e->span, eng_idx_base());
    float b[6] = { 0 }, lo[2] = { 1e30f, 1e30f }, hi[2] = { -1e30f, -1e30f };
    int bad = !at || !out_box_of(at, e->span, b) || memcmp(b, q->box, sizeof b);
    for (u32 i = 0; !bad && i < e->span; i++) {
        float p[4];
        out_vertex(vm->bytes, vm->instrs, (const uint32_t (*)[4])g.rsx.constants, at + i * 4u, p);
        if (!(p[3] > 0.0f)) bad = 1;
        for (int a = 0; a < 2; a++) {
            const float x = p[a] / p[3] * scale[a] + move[a];
            if (!(x > -1e30f && x < 1e30f)) bad = 1;
            if (x < lo[a]) lo[a] = x;
            if (x > hi[a]) hi[a] = x;
        }
    }
    s_out.n_check++;
    if (!bad && (hi[0] < 0.0f || hi[1] < 0.0f || lo[0] > w || lo[1] > h)) return;
    if (s_out.n_wrong++ < 32u)
        fprintf(stderr, "[outside] CHECK: frame %u, program %016llX, %u vertices: %s, x %.2f to %.2f, y %.2f to %.2f of %.0f x %.0f\n", g.frames, (unsigned long long)vm->hash,
                e->span, bad ? "other vertices or not to be told" : "not outside", lo[0], hi[0], lo[1], hi[1], w, h);
}
/* sink_end_body, before any work for the draw: 1 = nothing of it is inside its target */
static int out_pre(u32 prim)
{
    if (!out_on() || !s_dl.valid || s_dl_on <= 0 || !out_small(&s_dl.sf) || g_pcr_skin || g_pcr_mesh_idx || s_fxdraw.on || eng_arc_id()) return 0;
    if (s_dl.frame != g.frames || s_dl.ev != s_dl_ev || s_dl.surf_gen != s_surf_gen || s_dl.zgen != s_dl_zgen || !s_dl.surf_ok) return 0;
    u32 other = s_dl.acc;                       /* what changed since the last draw: a draw left out leaves it standing for the next one */
    if (g_rsx_split_wend) { if (!s_dl_wm) return 0; other |= g_rsx_split_wmask; }
    else { if (s_dl_wm) return 0; other = s_dl.acc |= dl_scan(); }
    if (other & (DLG_ALL | DLG_SURF)) return 0;
    u32 k[OUT_KEYS];
    if (!out_key(prim, k)) return 0;
    s_out.n_look++;
    const eng_vp_memo* vm = eng_vp_current();
    const out_prog* p = out_program(vm);
    if (!p) { s_out.n_prog++; return 0; }
    const out_mesh* q = out_find(k, dc.idx, dc.n_idx, NULL);
    if (!q || !q->ok) { s_out.n_mesh++; return 0; }
    float x0 = 0.0f, y0 = 0.0f, x1 = (float)s_dl.sf.clip_w, y1 = (float)s_dl.sf.clip_h;
    const u32 sh = g.rsx.regs[M_SCISSOR_HORIZONTAL >> 2], sv = g.rsx.regs[M_SCISSOR_VERTICAL >> 2];
    if (sh >> 16 && sv >> 16) {                 /* (as the tail reads it) */
        const float a = (float)(sh & 0xFFFFu), b = (float)(sv & 0xFFFFu), c = a + (float)(sh >> 16), d = b + (float)(sv >> 16);
        if (a > x0) x0 = a;
        if (b > y0) y0 = b;
        if (c < x1) x1 = c;
        if (d < y1) y1 = d;
    }
    const float scale[2] = { s_dl.vpt.scale[0], s_dl.vpt.scale[1] }, move[2] = { s_dl.vpt.translate[0] - x0, s_dl.vpt.translate[1] - y0 };
    __m128 clip[4];
    if (scale[0] == 0.0f || scale[1] == 0.0f || !(x1 > x0) || !(y1 > y0)) return 0;
    out_prog_run(p, (const uint32_t (*)[4])g.rsx.constants, clip);
    if (!out_box_outside(clip, q->box, scale, move, x1 - x0, y1 - y0, OUT_APART_PX)) { s_out.n_in++; return 0; }
    if (!out_mesh_same(q)) { s_out.n_mesh++; return 0; }
    if (s_out.on == 2) { out_check(q, vm, scale, move, x1 - x0, y1 - y0); return 0; }
    s_ic[q->ic].last_frame = s_vc[q->vc].last_frame = g.frames;             /* in use: the caches keep them */
    s_out.n_out++;
    return 1;
}
static void out_report(void)
{
    if (s_out.on <= 0 || !g.frames || g.frames % 600u || !s_out.n_look) return;
    fprintf(stderr, "[outside] frame %u: draws into small targets (PS3_PC_DRAWS_OUTSIDE), a frame: %.1f looked at, %.1f left out, %.1f inside, %.1f of a mesh not kept, "
            "%.1f of another kind of program; checked since the start %llu, wrong %llu\n", g.frames, (double)s_out.n_look / 600.0, (double)s_out.n_out / 600.0,
            (double)s_out.n_in / 600.0, (double)s_out.n_mesh / 600.0, (double)s_out.n_prog / 600.0, (unsigned long long)s_out.n_check, (unsigned long long)s_out.n_wrong);
    s_out.n_look = s_out.n_out = s_out.n_in = s_out.n_mesh = s_out.n_prog = 0;
}
