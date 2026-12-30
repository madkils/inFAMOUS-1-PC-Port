/* Character pieces for the graphics card (../j2e6aac_gpu.h), all three ways in: made-up pieces, once whole in local store, once as a
 * list of parts in main memory, once from the main thread. What the renderer gets has to be the same. No game.
 *   clang -std=gnu17 -O2 -march=x86-64-v2 -DPS3_GAME_MODULE -DSPU_FLOAT_RZ_ONLY=1 -DSPU_LS_FASTPATH=1 -D_CRT_SECURE_NO_WARNINGS
 *      -Iengine/include -Iengine/runtime/spu -Inatives/spu -I<the port's folder with native_images.h>
 *      natives/spu/tests/test_draw_skin.c -o t.exe && t.exe */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../jobmod_2e6aac472eee.c"

enum { MEM = 32 << 20, A_LIST = 0x20000, A_GAP = 0x40000, A_PARTS = 0x100000, A_BONES = 0x800000, A_RUNS = 0x810000, LS_IN = 0x17000, GAP = 256 };

/* ---- what the job asks the engine for ---- */
uint8_t* vm_base;
unsigned char* g_spu_coh_bitmap;
void (*g_spu_put_hook)(uint32_t, uint32_t);
unsigned char g_vm_page_bitmap[65536 / 8];
volatile int g_spu_jobrec_mode;
int (spu_native_ea_ok)(uint32_t ea, uint32_t size) { return ea >= 0x10000 && (uint64_t)ea + size <= MEM; }
uint64_t* pc_stat_slot(const char* a, const char* b, const char* c, int k) { static uint64_t x; (void)a; (void)b; (void)c; (void)k; return &x; }
void pc_switch_add(const char* e, const char* g, const char* w, int on, pc_switch_fn f) { (void)e; (void)g; (void)w; (void)on; (void)f; }
int spu_coh_is_reserved(uint32_t ea) { (void)ea; return 0; }
uint64_t spu_lockline_mask_ea(uint32_t ea) { (void)ea; return 0; }
void spu_lockline_lock_mask(uint64_t m) { (void)m; }
void spu_lockline_unlock_mask(uint64_t m) { (void)m; }
void spu_coh_notify_write_except(uint32_t ea, const void* self) { (void)ea; (void)self; }
void wws_njob_register(int i, const wws_nmod* m) { (void)i; (void)m; }
#undef spu_rdch
#undef spu_wrch
#undef spu_drain_call
static void never(void) { puts("the job asked for something the test does not have"); abort(); }
int spu_native_register(int i, uint32_t a, int (*f)(spu_context*)) { (void)i; (void)a; (void)f; return 0; }
u128 spu_rdch(spu_context* c, uint32_t ch) { (void)c; (void)ch; never(); return spu_il(0); }
void spu_wrch(spu_context* c, uint32_t ch, u128 v) { (void)c; (void)ch; (void)v; never(); }
void spu_wrch_cmd_fast(spu_context* c, uint32_t v) { (void)c; (void)v; never(); }
void spu_wrch_tagupd_fast(spu_context* c, uint32_t v) { (void)c; (void)v; never(); }
void spu_native_dead_ls(uint32_t a, uint32_t b) { (void)a; (void)b; }
void spu_native_replay_end(spu_context* c, int r) { (void)c; (void)r; }
int spu_native_replay_begin(spu_context* c) { (void)c; return 0; }
int spu_native_get(spu_context* c, uint32_t ls, uint32_t ea, uint32_t size) { (void)c; (void)ls; (void)ea; (void)size; never(); return 0; }
uint32_t spu_native_atomic_add32(spu_context* c, uint32_t ea, uint32_t v) { (void)c; (void)ea; (void)v; never(); return 0; }
void spu_indirect_branch(spu_context* c) { (void)c; never(); }
void spu_drain_call(spu_context* c, uint32_t p) { (void)c; (void)p; never(); }
void spu_halt(spu_context* c) { (void)c; never(); }
int g_spu_drain_inline, g_spu_wrch_inline, g_spu_fastch, g_spu_rdch_inline;
uint32_t g_spu_depth_max_pub;

/* ---- the renderer: keeps the last list, with its mesh written out in the place of the mesh's address ---- */
static uint8_t s_got[1 << 20];
static size_t s_got_n;
static const pcr_mesh* s_got_mesh;
static uint32_t s_allocated;
static void keep(const void* p, size_t n) { if (s_got_n + n > sizeof s_got) never(); memcpy(s_got + s_got_n, p, n); s_got_n += n; }
void* rsx_pcr_mesh_alloc(size_t bytes) { s_allocated++; return _mm_malloc(bytes, 64); }
void rsx_pcr_mesh_free(void* p) { _mm_free(p); }
uint64_t rsx_pcr_mesh_budget(uint64_t old) { (void)old; return 1ull << 30; }
int rsx_pcr_lists_on(void) { return 1; }
int rsx_pcr_raw_on(void) { return 1; }
uint32_t rsx_pcr_list_submit_fin(const uint32_t* w, uint32_t n, uint32_t draws, const uint32_t (*loc)[3], const uint32_t* final_, uint32_t at)
{
    (void)draws; (void)loc; (void)final_;
    pcr_mesh* const m = (pcr_mesh*)(uintptr_t)((uint64_t)w[at + 2] << 32 | w[at + 1]);
    s_got_n = 0;
    s_got_mesh = m;
    keep(w, 4 * (at + 1));
    keep(w + at + 3, 4 * (n - at - 3));
    keep(&m->numv, 4); keep(&m->nidx, 4); keep(&m->key, 4);
    keep(m->vtx, 64 * (size_t)m->numv); keep(m->idx, 2 * (size_t)m->nidx);
    __atomic_fetch_sub(&m->refs, 1u, __ATOMIC_RELAXED);
    return 7;
}

/* ---- a piece ---- */
static uint32_t s_seed = 1;
static uint32_t rnd(uint32_t n) { s_seed = s_seed * 1664525u + 1013904223u; return (uint32_t)((uint64_t)s_seed * n >> 32); }
static uint8_t s_in[0x10000];
static uint32_t s_n, s_cut[64], s_cuts;                     /* its size, and where its parts begin */
static void w16(uint32_t a, uint32_t v) { s_in[a] = (uint8_t)(v >> 8); s_in[a + 1] = (uint8_t)v; }
static void w32(uint32_t a, uint32_t v) { w16(a, v >> 16); w16(a + 2, v); }
static void wf(uint32_t a, float f) { uint32_t v; memcpy(&v, &f, 4); w32(a, v); }
static uint32_t room(uint32_t size, int noise)              /* the next part */
{
    const uint32_t at = s_n;
    s_cut[s_cuts++] = at;
    s_n += (size + 15u) & ~15u;
    for (uint32_t i = at; i < s_n; i++) s_in[i] = noise ? (uint8_t)rnd(256) : 0;
    return at;
}

/* where the arrays begin in the input, and their sizes: what the main thread is told */
static struct { uint32_t out, in, data[3], indices, triangles, vertices, kinds, groups, shared, ns, each, ne, weights, nw, mesh, model, bones, bone_count; int picture; } s_what;
/* what is not usual about a piece: seen from both sides (or a byte that says it is not), no bones, two attributes, one the vertex program
 * does not get */
static struct { int usual, both, rigid, unbound; uint32_t arrays; } s_form;

static void make_piece(int usual)
{
    const int picture = rnd(4) != 0, halves = (int)rnd(2);
    memset(&s_form, 0, sizeof s_form);
    s_form.usual = usual;
    s_form.arrays = picture ? 3 : 1;
    if (!usual) {
        s_form.both = (int)rnd(3);                          /* 0: no such command, 1: it says no, 2: it says yes */
        s_form.rigid = (int)rnd(2);
        if (picture && rnd(2)) s_form.arrays = 2;
        s_form.unbound = picture && !rnd(4);
        if (!s_form.both && !s_form.rigid && s_form.arrays != 2) s_form.usual = !s_form.unbound;
    }
    const int rigid = s_form.rigid, one_stream = s_form.arrays == 2 && rnd(2);
    const uint32_t vertices = 4 + rnd(600), triangles = 1 + rnd(900), bones = 1 + rnd(30), groups = (vertices + 3) >> 2, arrays = s_form.arrays;
    s_n = s_cuts = 0;
    memset(s_in, 0, sizeof s_in);
    const uint32_t stream = room(128, 0), mesh = room(48, 0), out = room(64, 0), in = room(128, 0);
    uint32_t data[3] = { 0 }, bits[3];
    for (uint32_t a = 0; a < arrays; a++) {                 /* the format of each: numbers of so many bits, a scale and an offset */
        const uint32_t r = in + 8 + 8 * a, comps = a == 2 && halves ? 4 : 3, numbers = 32 + 32 * a;
        s_in[r] = (uint8_t)(a + 1); s_in[r + 1] = (uint8_t)(0x40 | comps); w16(r + 2, numbers);
        bits[a] = 0;
        for (uint32_t k = 0; k < comps; k++) {
            const uint32_t b = k == 3 ? 2 : a ? 8 : 9 + rnd(5);
            s_in[r + 4 + k] = (uint8_t)b;
            bits[a] += b;
            wf(in + numbers + 4 * k, 1.0f + (float)rnd(100));
            wf(in + numbers + 4 * (comps + k), (float)rnd(100) - 50.0f);
        }
        data[a] = room((bits[a] * vertices + 7) >> 3, 1);
    }
    w16(in, 128);
    w16(out, 64); w16(out + 4, 16); w16(out + 6, 32);
    w32(out + 16, 0x0001000C); w32(out + 20, 0x01030000);
    w32(out + 32, halves ? 0x0002000E : 0x00020008); w32(out + 36, halves ? 0x02130000 : 0x02430000); w32(out + 40, halves ? 0x03140006 : 0x03430004);
    if (arrays == 2) w32(out + 32, halves ? 0x00010006 : 0x00010004);
    if (one_stream) { w32(out + 16, halves ? 0x00020012 : 0x00020010); w32(out + 24, halves ? 0x0213000C : 0x0243000C); }
    const uint32_t indices = room(6 * triangles, 0);
    for (uint32_t i = 0; i < 3 * triangles; i++) w16(indices + 2 * i, rnd(vertices));
    const uint32_t view = room(112, 1), kinds = room(groups, 0);
    static uint8_t shared[8192], each[16384], weights[8192];
    uint32_t ns = 0, ne = 0, nw = 0;
    for (uint32_t g = 0; g < groups; g++) {
        static const uint8_t kind_of[5] = { SKIN_ONE_BONE, SKIN_SAME, SKIN_BONE_EACH, SKIN_BLEND_SHARED, SKIN_BLEND };
        const uint32_t kind = kind_of[g ? rnd(5) : 0], influences = kind == SKIN_BLEND_SHARED || kind == SKIN_BLEND ? 2 + rnd(3) : kind != SKIN_SAME;
        s_in[kinds + g] = (uint8_t)kind;
        for (uint32_t i = 0; i < influences; i++) {
            const uint32_t more = i && i + 1 < influences ? SKIN_MORE : 0;
            if (kind == SKIN_ONE_BONE || kind == SKIN_BLEND_SHARED) {
                const uint32_t b = rnd(bones) * 48 | more;
                shared[ns++] = (uint8_t)(b >> 8); shared[ns++] = (uint8_t)b;
            } else for (int v = 0; v < 4; v++) {
                const uint32_t b = rnd(bones) * 48 | more;
                each[ne++] = (uint8_t)(b >> 8); each[ne++] = (uint8_t)b;
            }
            if (influences > 1) for (int v = 0; v < 4; v++) weights[nw++] = (uint8_t)rnd(256);
        }
    }
    const uint32_t a_shared = room(ns, 0), a_each = room(ne, 0), a_weights = room(nw, 0);
    memcpy(s_in + a_shared, shared, ns); memcpy(s_in + a_each, each, ne); memcpy(s_in + a_weights, weights, nw);
    uint32_t a_bones = 0;
    for (uint32_t b = 0, left = 0; b < bones; b++, left--) {        /* one to four matrices to a part */
        if (!left) left = 1 + rnd(4);
        const uint32_t at = s_n;
        if (!b || left == 1 || s_cuts > 50) { const uint32_t c = room(64, 1); if (!b) a_bones = c; }
        else { s_n += 64; for (uint32_t i = at; i < s_n; i++) s_in[i] = (uint8_t)rnd(256); }
        if (left == 1) left = 2;
        for (uint32_t i = 0; i < 64; i += 4) wf(at + i, (float)rnd(2000) - 1000.0f);
    }

    s_what.out = out; s_what.in = in; s_what.indices = indices; s_what.triangles = triangles; s_what.vertices = vertices; s_what.kinds = kinds; s_what.groups = groups;
    s_what.shared = a_shared; s_what.ns = ns; s_what.each = a_each; s_what.ne = ne; s_what.weights = a_weights; s_what.nw = nw;
    s_what.mesh = mesh; s_what.bones = a_bones; s_what.bone_count = bones; s_what.picture = picture;
    memcpy(s_what.data, data, sizeof data);

    /* the mesh's record: attributes 0 (position), 2 and 14, one of the main thread's, the gap */
    s_in[mesh] = 1; s_in[mesh + 5] = 0xF1;
    if (picture) { s_in[mesh + 2] = 2; if (arrays == 3) s_in[mesh + 14] = 3; }
    if (s_form.unbound) s_in[mesh + (arrays == 3 ? 14 : 2)] = 0;
    const uint32_t sides = s_form.both ? room(16, 0) : 0, model = rigid ? room(64, 1) : 0;
    if (s_form.both == 2) s_in[sides] = 1;
    s_what.model = model;
    for (uint32_t i = 0; model && i < 48; i += 4) wf(model + i, (float)rnd(200000) - 100000.0f);
    w32(mesh + 0x20, A_GAP); w32(mesh + 0x24, GAP);
    /* the commands */
    uint32_t at = stream + 2;
#define COMMAND(code, operand, bytes) (s_in[at] = (code), s_in[at + 1] = (uint8_t)(operand), at += (bytes), at - (bytes))
    uint32_t c = COMMAND(0x04, 0, 4); w16(c + 2, mesh);
    if (s_form.both) { c = COMMAND(0x05, 0, 4); w16(c + 2, sides); }
    c = COMMAND(0x06, 0, 8); w16(c + 2, vertices);
    c = COMMAND(0x08, 0, 6); w16(c + 2, out); w16(c + 4, in);
    for (uint32_t a = 0; a < arrays; a++) { c = COMMAND(0x0A, a << 4, 4); w16(c + 2, data[a]); }
    c = COMMAND(0x0C, 0, 8); w16(c + 2, indices); w16(c + 4, triangles);
    c = COMMAND(0x0E, 0, 4); w16(c + 2, view);
    if (rigid) { c = COMMAND(0x0F, 0, 4); w16(c + 2, model); }
    else {
    c = COMMAND(0x18, 0, 20); w16(c + 2, kinds); w16(c + 4, groups); w16(c + 6, a_shared); w16(c + 8, ns); w16(c + 10, a_each); w16(c + 12, ne); w16(c + 14, a_weights); w16(c + 18, nw);
    c = COMMAND(0x19, 0, 6); w16(c + 2, a_bones); w16(c + 4, bones);
    }
    (void)COMMAND(0x1F, 0, 2);
    if (!rigid) (void)COMMAND(0x21, (1 << arrays) - 1, 2);
    (void)COMMAND(0x25, 0, 2);
    if (!picture) (void)COMMAND(0x26, 0, 2);
    (void)COMMAND(0x27, 0, 2);
    (void)COMMAND(0x2A, 0x10, 2);
    if (picture && !one_stream) (void)COMMAND(0x2A, 0x20, 2);
    (void)COMMAND(0, 0, 2);
    w16(stream, at - stream);
    s_cut[s_cuts] = s_n;
}

/* Is the list what this piece asks for? The numbers of the mesh are unpacked here once more, bit by bit. */
static int as_asked(void)
{
    const uint32_t* const w = (const uint32_t*)(const void*)s_got;
    const uint32_t at = 1 + (w[0] & 0xFFFFFFu), key = w[at + 1], bones = w[at + 2], bound = s_form.arrays - (uint32_t)s_form.unbound;
    const float* const pal = (const float*)(const void*)&w[at + 3];
    int bad = (w[0] & 0xFFFFFFu) != 1 + 2 * (bound + 2);
    bad += !(key & PCR_SKIN_CULL) != (s_form.both == 2);
    bad += (key & 15u) != 0 || (key >> 4 & 15u) != (bound > 1 ? 2u : 15u) || (key >> 8 & 15u) != (bound > 2 ? 14u : 15u);
    bad += (key >> 12 & 7u) != (s_form.rigid || s_form.arrays == 1 ? 0u : 5u);
    bad += bones != (s_form.rigid ? 1u : s_what.bone_count);
    if (s_form.rigid) for (int k = 0; k < 12; k++) bad += pal[k] != (k % 5 ? 0.0f : 1.0f);
    const int placed = s_form.rigid && s_form.arrays > 1;    /* where it is, for the motion vectors: behind the palette, in the picture only */
    bad += (w[at] & 0xFFFFFFu) != 4 + 12 * bones + (placed ? 12 : 0);
    if (placed) for (uint32_t k = 0; k < 12; k++) {
        const uint8_t* const b = s_in + s_what.model + 4 * k;
        bad += w[at + 15 + k] != ((uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3]);
    }
    for (uint32_t a = 0; a < s_form.arrays; a++) {
        const uint32_t r = s_what.in + 8 + 8 * a, comps = s_in[r + 1] & 15u, numbers = s_what.in + ((uint32_t)s_in[r + 2] << 8 | s_in[r + 3]);
        uint32_t bit = 8 * s_what.data[a];
        for (uint32_t v = 0; v < s_what.vertices; v++)
            for (uint32_t k = 0; k < comps; k++) {
                uint32_t field = 0, scale = 0, offset = 0;
                for (uint32_t n = s_in[r + 4 + k]; n; n--, bit++) field = field << 1 | (s_in[bit >> 3] >> (7 - (bit & 7)) & 1u);
                for (uint32_t n = 0; n < 4; n++) { scale = scale << 8 | s_in[numbers + 4 * k + n]; offset = offset << 8 | s_in[numbers + 4 * (comps + k) + n]; }
                float x, m, o;
                field = 0x3F800000u + (field << 2);
                memcpy(&x, &field, 4); memcpy(&m, &scale, 4); memcpy(&o, &offset, 4);
                bad += !(fabsf(s_got_mesh->vtx[16 * v + 4 * a + k] - (x * m + o)) <= 0.0001f);
            }
    }
    if (s_form.rigid) for (uint32_t v = 0; v < s_what.vertices; v++) {
        uint32_t bone[2];
        memcpy(bone, &s_got_mesh->vtx[16 * v + 12], 8);
        bad += bone[0] != 0 || bone[1] != 255;
    }
    return !bad;
}

/* ---- the two ways ---- */
static uint32_t s_place[64];                                /* each part's place in main memory */
static void place_parts(uint32_t at)
{
    for (uint32_t k = 0; k < s_cuts; k++) {
        const uint32_t size = s_cut[k + 1] - s_cut[k];
        s_place[k] = at;
        memcpy(vm_base + at, s_in + s_cut[k], size);
        at += size + 16 * (1 + rnd(20));
    }
}
static const uint8_t* t_read(wws_njob* n, uint32_t ea, uint32_t size) { (void)n; return spu_native_ea_ok(ea, size) ? vm_base + ea : NULL; }
static int by_parts(void)
{
    static wws_njob n;
    static wws_job job;
    uint32_t* const list = (uint32_t*)(void*)(vm_base + A_LIST);
    for (uint32_t k = 0; k < s_cuts; k++) {
        list[2 * k] = __builtin_bswap32(s_cut[k + 1] - s_cut[k]);
        list[2 * k + 1] = __builtin_bswap32(s_place[k]);
    }
    memset(&n, 0, sizeof n);
    n.job = &job; n.read = t_read;
    n.buf[1].used = n.buf[1].load = n.buf[1].list = 1; n.buf[1].ea = A_LIST; n.buf[1].size = 8 * s_cuts;
    return skin_direct(&n);
}
/* the main thread's way: matrices in runs, here and there in one array */
static uint32_t at_place(uint32_t offset, uint32_t size)
{
    uint32_t k = 0;
    if (!size) return 0;
    while (k + 1 < s_cuts && s_cut[k + 1] <= offset) k++;
    return s_place[k] + (offset - s_cut[k]);
}
static void place_bones(skin_main_piece* p)
{
    uint32_t runs = 0, slot = 0;
    for (uint32_t b = 0; b < s_what.bone_count;) {
        uint32_t n = 1 + rnd(5);
        if (n > s_what.bone_count - b) n = s_what.bone_count - b;
        slot += rnd(3);
        const uint32_t first = slot;
        for (uint32_t k = 0; k < n; k++, b++, slot++) memcpy(vm_base + A_BONES + 64 * slot, s_in + s_what.bones + 64 * b, 64);
        uint8_t* const r = vm_base + A_RUNS + 4 * runs++;
        r[0] = (uint8_t)(first >> 8); r[1] = (uint8_t)first; r[2] = 0; r[3] = (uint8_t)n;
    }
    p->matrices = A_BONES; p->runs = A_RUNS; p->run_count = runs;
}
static int by_main(int* found, int note)
{
    skin_main_piece p = { .picture = s_what.picture, .vertices = s_what.vertices, .triangles = s_what.triangles };
    skin_main_draw d;
    p.layout_out = at_place(s_what.out, 1); p.layout_in = at_place(s_what.in, 1);
    p.kinds = at_place(s_what.kinds, 1); p.kinds_size = s_what.groups;
    p.shared = at_place(s_what.shared, s_what.ns); p.shared_size = s_what.ns;
    p.each = at_place(s_what.each, s_what.ne); p.each_size = s_what.ne;
    p.weights = at_place(s_what.weights, s_what.nw); p.weights_size = s_what.nw;
    p.indices = at_place(s_what.indices, 1);
    for (int a = 0; a < (s_what.picture ? 3 : 1); a++) p.packed[a] = at_place(s_what.data[a], 1);
    p.attributes = at_place(s_what.mesh, 1);
    place_bones(&p);
    if (note == 2) {                                        /* the matrices at the job's own place: they lie in one piece there */
        uint8_t* const r = vm_base + A_RUNS;
        r[0] = r[1] = r[2] = 0; r[3] = (uint8_t)s_what.bone_count;
        p.matrices = at_place(s_what.bones, 1); p.run_count = 1;
    }
    *found = skin_main_find(&p, &d);
    if (*found && note) { skin_main_note(&d); return 1; }
    return *found && skin_main_send(&d) == 7;
}
static int whole(spu_context* c)
{
    memcpy(c->ls + LS_IN, s_in, s_n);
    return gpu_draw(c, 0x30000, LS_IN) != 0;
}

int main(void)
{
    static uint8_t list[sizeof s_got], gap[GAP];
    spu_context* const c = _mm_malloc(sizeof *c + 65536, 4096);
    int bad = 0, drawn = 0, sent = 0, early = 0, changed = 0, wrong = 0, forms[4] = { 0 };
    memset(c, 0, sizeof *c);
    if (!c->ls) *(void**)&c->ls = calloc(1, 0x41000);
    vm_base = _mm_malloc(MEM, 65536);
    memset(vm_base, 0, MEM);
    g_spu_coh_bitmap = calloc(1, 1 << 22);
    memset(g_vm_page_bitmap, 0xFF, sizeof g_vm_page_bitmap);
    for (int r = 0; r < 3000; r++) {
        make_piece(r % 2 == 0 || r >= 2900);
        place_parts(A_PARTS);
        memset(vm_base + A_GAP, 0xAA, GAP);
        s_got_n = 0;
        int found;
        if (s_form.usual) { (void)by_main(&found, 0); early += found; }      /* nobody has made the mesh yet (the same one may have come before: not in this test) */
        const int a = whole(c);
        const size_t n = s_got_n;
        const pcr_mesh* const mesh = s_got_mesh;
        memcpy(list, s_got, n);
        memcpy(gap, vm_base + A_GAP, GAP);
        if (a && !as_asked()) { wrong++; bad++; }
        if (s_form.usual) forms[0]++;
        else { forms[1] += s_form.both == 2; forms[2] += s_form.rigid; forms[3] += s_form.arrays == 2; }
        for (int twice = 0; twice < 2; twice++) {           /* the first time all of it is read, then it is known */
            memset(vm_base + A_GAP, 0xAA, GAP);
            s_got_n = 0;
            const int b = by_parts();
            if (!a || !b || n != s_got_n || memcmp(list, s_got, n) || mesh != s_got_mesh || memcmp(gap, vm_base + A_GAP, GAP)) bad++;
        }
        for (int twice = 0; twice < 2 && s_form.usual; twice++) {
            s_got_n = 0;
            const int b = by_main(&found, 0);
            if (!b || n != s_got_n || memcmp(list, s_got, n) || mesh != s_got_mesh) bad++; else sent++;
        }
        if (r >= 2900) {                                    /* the check: the main thread notes, the job compares */
            const uint32_t first = at_place(s_what.bones, 1);
#define COUNTED(s, o, l, n) (s_note_same == was[0] + (s) && s_note_other == was[1] + (o) && s_note_left == was[2] + (l) && s_note_not == was[3] + (n))
            const uint64_t was[4] = { s_note_same, s_note_other, s_note_left, s_note_not };
            if (!by_main(&found, 1) || !by_parts() || !COUNTED(1, 0, 0, 0)) bad++;
            if (!by_parts() || !COUNTED(1, 0, 0, 1)) bad++;                      /* a note is for one job: nobody noted this one */
            if (!by_main(&found, 1) || !by_main(&found, 1) || !by_parts() || !by_parts() || !COUNTED(3, 0, 0, 1)) bad++;      /* one piece in two shadow maps */
            skin_main_left(SKIN_LEFT_MESH, first);
            if (!by_parts() || !COUNTED(3, 0, 1, 1)) bad++;                      /* left to its job, and that is known */
            skin_main_left(SKIN_LEFT_COMMANDS, first);
            if (!by_parts() || !COUNTED(3, 0, 1, 2)) bad++;                      /* (says nothing about a piece that can be drawn) */
            int whole_run = 1;                                                    /* a pose that is written after the main thread has looked */
            for (uint32_t b = 1; b < s_what.bone_count; b++) whole_run = whole_run && at_place(s_what.bones + 64 * b, 1) == first + 64 * b;
            if (whole_run) {
                changed++;
                if (!by_main(&found, 2)) bad++;
                vm_base[first + 1] ^= 1;
                if (!by_parts() || !COUNTED(3, 1, 1, 2)) bad++;
            }
        }
        if (s_got_mesh && s_got_mesh->refs) bad++;          /* every reference was given back */
        drawn += a;
    }
    const uint64_t read_in_full = s_known_not;
    /* other data at the same places: seen at once. One byte in the middle of the indices: seen after a while. */
    place_parts(A_PARTS);
    (void)by_parts();
    const uint32_t before = s_allocated, indices = s_cuts > 0 ? (uint32_t)(s_got_mesh->nidx * 2) : 0;
    uint32_t k = 0;
    while (s_cut[k + 1] - s_cut[k] != ((indices + 15) & ~15u)) k++;
    vm_base[s_place[k] + indices / 2 + 1] ^= 1;
    int waited = 0;
    while (s_allocated == before && waited < 1000) { (void)by_parts(); waited++; }
    if (indices > 200 && waited > KNOWN_AGAIN) bad++;
    if (early || !skin_main_able() || !changed) bad++;
    s_gpu_forms = 0;                                        /* the switch: only the usual ones are drawn */
    for (int r = 0; r < 300; r++) {
        make_piece(r % 3 == 0);
        place_parts(A_PARTS);
        if ((whole(c) != 0) != s_form.usual || by_parts() != s_form.usual) bad++;
    }
    s_gpu_forms = 1;
    printf("usual %d, seen from both sides %d, without bones %d, without tangents %d; %d lists not as asked\n", forms[0], forms[1], forms[2], forms[3], wrong);
    printf("the main thread sent %d, %d of them before their mesh was made; a pose changed after its note: %d times seen\n", sent, early, changed);
    printf("[%s] %d pieces, %d drawn; read in full %llu; a changed byte was seen after %d draws; %d wrong\n", bad || drawn < 3000 ? "FAIL" : "ok",
           3000, drawn, (unsigned long long)read_in_full, waited, bad);
    return bad || drawn < 3000;
}
