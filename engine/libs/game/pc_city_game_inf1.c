/* pc_city_game_inf1.c -- the static city in the first game (PS3_TITLE_INF2 = 0): the game's own calls that put a static thing into
 * the scene, take it out, hide or show it (PS3_PC_CITY; docs/CITY.md; the registry is libs/video/pc_city*.c, its source side
 * pc_city_src_inf1.c), and what the native jobs ask about an item (ps3emu/pc_city_inf1.h).
 *
 * A cell of the scene keeps the things that never move in a list of their own (cell +116: {array, count}); each has its item
 * stream copied into the cell's when that is made again. What goes on the list is handed to the registry when streaming links it,
 * long before the walk can meet it; it is taken back before it comes off. None of this runs once a frame.
 *
 *   0x250340  cell_add_static (r3 cell, r4 thing)       0x250230  cell_remove_static (r3 cell, r4 thing)
 *   0x250740  cell_clear (r3 cell): with what is still on its lists
 *   0x112188 / 0x112178  a thing hidden / shown (r3 thing; its byte +112)
 *   0x251DE0 / 0x251398  a thing that can move joins / leaves the scene's node for those (r3 scene, r4 thing)
 *   0x2527A8  such a thing's matrix is put into the node (r3 scene, r4 thing): only when the game's own 0x114250 runs
 *   0x112148  one object of a thing hidden (r3 + 20: the object; bit 0x40 of its first byte)
 *   0x112058  the end of everyone else who hides or shows pieces of a thing (r3 thing): what breaks, what a script switches, lamps that
 *             go on and off (0x112898, 0x1128F8, 0x112928, 0x112980, 0x1129B0, 0x112D48). A build without this hook: the guard finds it
 *   0x16C838  a lamp is as bright as its number says (r3 lamp: +33 it still fades, +40 -> +0x18 its entity, there +284 the thing): the
 *             light, the lit or the dark form (0x112058), how much its glass shines (0x112B98, object +2). May be missing, too
 *   0x0BA628  the main picture opens: its surface is bound and cleared
 *   0x0B8310  the picture's own classes are drawn (what follows reads or blends with them): the city's place (level 2 up)
 *   0x0B1470  the classes with nothing in them are taken out: not those the city draws, they still have to be begun (level 3)
 *   0x25E418 / 0x260C10  a class is begun / its objects are drawn (r3 class): in between it sends its own vertex constants
 *   0x251490  a camera's walk is kicked (r4 camera, r5 slot): one job a cell. Level 3 decides here what they leave out
 * Any other writer (an object's colours, its fade) is found by the registry's own guard, which compares every item about once in
 * two seconds. */
#include "../../include/ps3emu/ps3_edition.h"
#include "../../include/ps3emu/ps3_title.h"
#if !PS3_TITLE_INF2
#include "../../runtime/ppu/ppu_context.h"
#include "../../include/ps3emu/ppu_hooks.h"
#include "../../include/ps3emu/pc_city_inf1.h"
#include "../../include/ps3emu/title_camera.h"
#include "../../include/ps3emu/pc_stats.h"
#include "../video/pc_city.h"
#include "../video/pc_city_cull.h"
#include "../video/pc_backing.h"
#include "../video/rsx_fp_decompiler.h"
#include "../../include/ps3emu/pc_material.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern uint8_t* vm_base;
void* ps3_module_ppu_fn(uint32_t guest_addr);
uint32_t city_frame_now(void);          /* pc_city.c: the presents so far */

static inline int gok(uint32_t ea) { return ea >= 0x10000u && ea < 0xC0000000u; }
static inline uint32_t g32(uint32_t ea) { uint32_t v; memcpy(&v, vm_base + ea, 4); return __builtin_bswap32(v); }
static int is_picture(uint32_t camera) { return gok(camera) && (g32(camera + 0x284u) & 1u); }

enum { H_ADD, H_REMOVE, H_CLEAR, H_HIDE, H_SHOW, H_HIDE_ONE, H_PICTURE, H_PLACE, H_EMPTY, H_WALK, H_BEGIN, H_DRAW, H_JOIN, H_LEAVE, H_MOVE, H_COUNT };
static ppu_hook_fn s_was[H_COUNT];
static void go_on(int h, ppu_context* c, ppu_hook_body body) { if (s_was[h]) s_was[h](c, body); else ppu_hook_call(c, body); }

static void hook_add(ppu_context* c, ppu_hook_body body)
{
    const uint32_t thing = (uint32_t)c->gpr[4];
    go_on(H_ADD, c, body);
    if (gok(thing)) pc_city_src_attach(thing);
}
static void hook_remove(ppu_context* c, ppu_hook_body body) { pc_city_src_detach((uint32_t)c->gpr[4]); go_on(H_REMOVE, c, body); }
static void hook_clear(ppu_context* c, ppu_hook_body body)
{
    const uint32_t cell = (uint32_t)c->gpr[3];
    if (gok(cell)) {
        const uint32_t a = g32(cell + 116u), n = g32(cell + 120u);
        if (gok(a) && n <= 65536u && gok(a + 4u * n)) for (uint32_t i = 0; i < n; i++) pc_city_src_detach(g32(a + 4u * i));
    }
    go_on(H_CLEAR, c, body);
}
/* ---- things that can move but stand still ----------------------------------------------------------------------------------------- *
 * Most of what the game keeps with the cars and the people are props nobody ever pushes. Such a thing joins the city when its
 * matrix has been the same for a while, and goes back to the old path when it changes. The work is that of the things that move
 * (one look in a table each) and a glance at some of the waiting ones a picture. PS3_PC_CITY_STILL=0: they stay with the old path */
#define MOVERS 16384u
#define MOVER_HASH 4096u
#define HOLD 120u                                       /* pictures it has to stand still; twice as long each time it moved again */
static struct {
    volatile int lock;
    struct mover { uint32_t thing, next, since; uint8_t in, restless; } m[MOVERS];
    uint32_t head[MOVER_HASH], free, top, at, picture;
    uint64_t *joined, *left, *joints;
} V;
static void v_take(void) { while (__atomic_exchange_n(&V.lock, 1, __ATOMIC_ACQUIRE)) while (V.lock) __builtin_ia32_pause(); }
static void v_give(void) { __atomic_store_n(&V.lock, 0, __ATOMIC_RELEASE); }
static uint32_t* v_head(uint32_t thing) { return &V.head[(thing >> 4) * 0x9E3779B1u >> 20]; }
static uint32_t v_find(uint32_t thing) { for (uint32_t i = *v_head(thing); i; i = V.m[i - 1u].next) if (V.m[i - 1u].thing == thing) return i; return 0; }
static void v_join(uint32_t thing)
{
    v_take();
    uint32_t i = v_find(thing);
    if (!i && (V.free || V.top < MOVERS)) {
        if (V.free) { i = V.free; V.free = V.m[i - 1u].next; } else i = ++V.top;
        V.m[i - 1u] = (struct mover){ thing, *v_head(thing), V.picture, 0, 0 };
        *v_head(thing) = i;
    }
    v_give();
}
static void v_leave(uint32_t thing)
{
    v_take();
    uint32_t* q = v_head(thing);
    while (*q && V.m[*q - 1u].thing != thing) q = &V.m[*q - 1u].next;
    const uint32_t i = *q;
    const int in = i && V.m[i - 1u].in;
    if (i) { *q = V.m[i - 1u].next; V.m[i - 1u] = (struct mover){ 0, V.free, 0, 0, 0 }; V.free = i; }
    v_give();
    if (in) pc_city_src_detach(thing);
}
static void v_moved(uint32_t thing)
{
    v_take();
    const uint32_t i = v_find(thing);
    int in = 0;
    if (i) {
        struct mover* const m = &V.m[i - 1u];
        in = m->in; m->in = 0; m->since = V.picture;
        if (in && m->restless < 6u) m->restless++;
    }
    v_give();
    if (in) { pc_city_src_moves_off(thing); pc_stat_add(V.left, 1); }
}
/* A joint moved while its thing stood still (a fan, a door): the thing is read again soon, that joint's parts stay out then */
static void v_joints(void)
{
    uint32_t thing[256], watched = 0;
    const uint32_t n = pc_city_src_joints(thing, 256u, &watched);
    for (uint32_t k = 0; k < n; k++) {
        v_take();
        const uint32_t i = v_find(thing[k]);
        const int in = i && V.m[i - 1u].in;
        if (in) { V.m[i - 1u].in = 0; V.m[i - 1u].since = V.picture; }
        v_give();
        if (in) { pc_city_src_moves_off(thing[k]); pc_stat_add(V.left, 1); }
    }
    pc_stat_add(V.joints, watched);
}
/* Who are the visible things the registry has no answer for? With PS3_STATS_LOG, one picture in 2,400 is asked: its items' objects
 * point at their joint's matrix, and that belongs to a thing of the list */
static int s_asks;
/* the state a class is drawn with: read from the commands of one picture */
static const struct { uint16_t reg; const char* name; } y_reg[] = {
    { 0x304, "alpha test" }, { 0x308, "func" }, { 0x310, "blend" }, { 0x314, "by" }, { 0x318, "and" }, { 0x320, "eq" }, { 0x324, "colours" }, { 0xA6C, "depth func" },
    { 0xA70, "depth write" }, { 0xA74, "depth test" }, { 0x328, "stencil" }, { 0x330, "sfunc" }, { 0x334, "sref" }, { 0x344, "spass" }, { 0x183C, "cull" }, { 0xA78, "offset" } };
#define Y_REGS (sizeof y_reg / sizeof *y_reg)
static struct { uint32_t on, at, cls; struct state { uint32_t known, v[Y_REGS]; } now, of[128]; } Y;
static void y_read(uint32_t at, uint32_t end)
{
    for (uint32_t k = 0; k < 4096u && at != end && gok(at); k++) {
        const uint32_t w = g32(at), n = w >> 18 & 0x7FFu;
        if ((w & 0xE0000003u) == 0x20000000u) { at = cellGcmResolveLocated(0, w & 0x1FFFFFFCu); continue; }
        if (w & 0xE0030003u) return;
        for (uint32_t i = 0; i < n; i++) {
            const uint32_t reg = (w & 0xFFFCu) + (w & 0x40000000u ? 0u : 4u * i);
            for (uint32_t r = 0; r < Y_REGS; r++) if (y_reg[r].reg == reg) { Y.now.known |= 1u << r; Y.now.v[r] = g32(at + 4u + 4u * i); }
        }
        at += 4u + 4u * n;
    }
}
#define WHYS (PC_CITY1_CODES - PC_CITY1_WHY)
static struct { uint32_t on, n, every, item[4096], refused[128][WHYS], nout, out[4096];     /* (class, reason); out: the refused items */ struct joints { uint32_t at, i; } j[MOVERS]; } Q;
static int by_joints(const void* a, const void* b) { const uint32_t x = ((const struct joints*)a)->at, y = ((const struct joints*)b)->at; return (x > y) - (x < y); }
/* how many different shapes do the refused items of a class have? (one shape: they could be one draw) */
static void shapes_of(uint32_t bucket)
{
    uint32_t shape[256], times[256], n = 0, all = 0;
    const uint32_t N = Q.nout < 4096u ? Q.nout : 4096u;
    for (uint32_t k = 0; k < N; k++) {
        if ((pc_city1_bucket(Q.out[k]) & 127u) != bucket) continue;
        const uint32_t obj = (Q.out[k] & 0x7FFFFFFFu) ^ (bucket & 31u), g = gok(obj) ? g32(obj + 4u) & ~15u : 0u;
        if (!gok(g)) continue;
        const uint32_t v = g32(g + 0x38u);
        uint32_t i = 0;
        while (i < n && shape[i] != v) i++;
        if (i == n) { if (n == 256u) continue; shape[n] = v; times[n++] = 0; }
        times[i]++; all++;
    }
    uint32_t most = 0;
    for (uint32_t i = 0; i < n; i++) if (times[i] > most) most = times[i];
    if (all) fprintf(stderr, " | %u shapes in %u parts, the most frequent one %u times", n, all, most);
}
static void who_are_they(void)
{
    enum { Q_NOBODY, Q_JOINT, Q_FLAG, Q_CITY, Q_NOW, Q_LATELY, Q_WAITS, Q_KINDS };
    static const char* const text[Q_KINDS] = { "of nobody in the list", "on another joint of a thing", "of a kind the city does not take (+0x97)", "of a thing in the city",
                                               "of a thing that moved in the last 2 pictures", "in the last 120", "of one that has to wait longer" };
    uint32_t items[Q_KINDS] = { 0 }, things[Q_KINDS] = { 0 }, nj = 0;
    static uint8_t seen[MOVERS];
    memset(seen, 0, sizeof seen);
    v_take();
    for (uint32_t i = 0; i < V.top; i++) {
        const uint32_t e = V.m[i].thing ? g32(V.m[i].thing + 4u) : 0u, at = gok(e) ? g32(e + 0xF8u) : 0u;
        if (gok(at)) Q.j[nj++] = (struct joints){ at, i };
    }
    qsort(Q.j, nj, sizeof *Q.j, by_joints);
    const uint32_t n = Q.n < 4096u ? Q.n : 4096u;
    for (uint32_t k = 0; k < n; k++) {
        uint32_t kind = Q_NOBODY, i = 0;
        for (uint32_t half = 0; half < 32u && kind == Q_NOBODY; half += 16u) {      /* the name has the bucket in bit 4: which half? */
            const uint32_t obj = (Q.item[k] & 0x7FFFFFE0u) + half, at = gok(obj) ? g32(obj + 12u) : 0u;
            uint32_t lo = 0, hi = nj;
            while (lo < hi) { const uint32_t m = (lo + hi) / 2u; if (Q.j[m].at <= at) lo = m + 1u; else hi = m; }
            if (!lo || at - Q.j[lo - 1u].at >= 64u * 256u) continue;
            for (const uint32_t first = Q.j[lo - 1u].at; lo && Q.j[lo - 1u].at == first && kind < Q_FLAG; lo--) {
                i = Q.j[lo - 1u].i;
                const struct mover* const m = &V.m[i];
                const uint8_t* const I = vm_base + m->thing;
                const uint32_t own = first + 64u * (uint32_t)((int16_t)(I[0x94] << 8 | I[0x95]) + 1), age = V.picture - m->since;
                kind = own != at ? Q_JOINT : !(I[0x97] & 1u) ? Q_FLAG : m->in ? Q_CITY : age < 3u ? Q_NOW : age < HOLD ? Q_LATELY : Q_WAITS;
            }
        }
        items[kind]++;
        if (kind != Q_NOBODY && !(seen[i] >> kind & 1u)) { seen[i] |= (uint8_t)(1u << kind); things[kind]++; }
    }
    uint32_t in = 0, all = 0;
    for (uint32_t i = 0; i < V.top; i++) if (V.m[i].thing) { all++; in += V.m[i].in; }
    v_give();
    fprintf(stderr, "[city] %u things can move, %u of them are in the city. %u visible items the registry has no answer for:", all, in, Q.n);
    for (int k = 0; k < Q_KINDS; k++) if (items[k]) fprintf(stderr, " %u %s (%u things);", items[k], text[k], things[k]);
    fprintf(stderr, "\n[city] visible items it refuses, by class and reason:\n");
    for (uint32_t b = 0; b < 128u; b++) for (uint32_t why = 1; why < WHYS; why++) {
        const uint32_t C = Q.refused[b][why] ? g32(PC_CITY1_CLASSES + 0x3Cu + 4u * b) : 0u;
        const char* const what = pc_city1_why_text(why);
        if (!gok(C) || !what) continue;
        fprintf(stderr, "[city]   %4u visible, %s, bucket %u, group %u/%d, methods %06X %06X |", Q.refused[b][why], what, b, g32(C + 0x324u), (int32_t)g32(C + 0x328u), g32(g32(g32(C) + 0x14u)), g32(g32(g32(C) + 0x10u)));
        for (uint32_t k = 0; k < Y_REGS; k++) if (Y.of[b].known >> k & 1u) fprintf(stderr, " %s %X", y_reg[k].name, Y.of[b].v[k]);
        if (vm_base[C + 0x85u]) {                       /* what of the material goes into its pixel program: type@where<word */
            const uint32_t nc = g32(C + 0x1C4u);
            fprintf(stderr, " | patched:");
            for (uint32_t i = 0; i < nc && i < 19u; i++) fprintf(stderr, " %u@%X<%u", g32(C + 0xE0u + 12u * i), g32(C + 0xE4u + 12u * i), g32(C + 0xE8u + 12u * i));
        }
        shapes_of(b);
        fprintf(stderr, "\n");
    }
    memset(Q.refused, 0, sizeof Q.refused);
    Q.n = Q.nout = 0;
}
static void who_look(void)
{
    if (Q.on == 1u) { Q.on = 2u; return; }                /* the picture being walked now is the one that is asked .. */
    if (Q.on == 2u) { Q.on = 0; who_are_they(); return; }
    if (++Q.every % 2400u == 0) Q.on = 1u;
}
/* once a picture, a part of the list */
static void v_look(void)
{
    uint32_t go[64], n = 0;
    v_take();
    V.picture++;
    for (uint32_t k = V.top / 32u + 1u; V.top && k && n < 64u; k--) {
        struct mover* const m = &V.m[V.at++ % V.top];
        if (!m->thing || m->in || V.picture - m->since < HOLD << m->restless) continue;
        m->in = 1; go[n++] = m->thing;
    }
    v_give();
    for (uint32_t i = 0; i < n; i++) pc_city_src_attach(go[i]);
    if (n) pc_stat_add(V.joined, n);
}
static void hook_join(ppu_context* c, ppu_hook_body body) { const uint32_t t = (uint32_t)c->gpr[4]; go_on(H_JOIN, c, body); if (gok(t)) v_join(t); }
static void hook_leave(ppu_context* c, ppu_hook_body body) { v_leave((uint32_t)c->gpr[4]); go_on(H_LEAVE, c, body); }
/* its line in the node's table (0x24FFA0): blocks of 128 lines of 72 bytes, the matrix 24 bytes in */
static void hook_move(ppu_context* c, ppu_hook_body body)
{
    const uint32_t scene = (uint32_t)c->gpr[3], thing = (uint32_t)c->gpr[4];
    const uint32_t blocks = gok(scene) ? g32(scene + 12u) : 0u, line = gok(thing) ? g32(thing + 0x44u) : ~0u;
    const uint32_t block = gok(blocks) && line < 0x100000u ? g32(blocks + line / 128u * 4u) : 0u, at = block + line % 128u * 72u + 24u;
    uint8_t was[48];
    if (gok(block)) memcpy(was, vm_base + at, 48);
    go_on(H_MOVE, c, body);
    if (gok(block) && memcmp(was, vm_base + at, 48)) v_moved(thing);
}

static inline void changed(uint32_t thing) { if (gok(thing) && (uint8_t)(vm_base[thing + 0x96u] - 1u) < 2u) pc_city_src_touch(thing); }
static void hook_hide(ppu_context* c, ppu_hook_body body) { const uint32_t t = (uint32_t)c->gpr[3]; go_on(H_HIDE, c, body); changed(t); }
static void hook_show(ppu_context* c, ppu_hook_body body) { const uint32_t t = (uint32_t)c->gpr[3]; go_on(H_SHOW, c, body); changed(t); }

static void hook_hide_one(ppu_context* c, ppu_hook_body body)
{
    const uint32_t at = (uint32_t)c->gpr[3];
    go_on(H_HIDE_ONE, c, body);
    if (gok(at)) pc_city1_object_changed(g32(at + 20u));
}

/* (a thing being made, 0x1139D8 to 0x11424C, ends there, too: nobody knows it yet) */
#define PIECES       EA(0x00112058)
#define MAKES        EA(0x001139D8)
#define MAKES_END    EA(0x0011424C)
static ppu_hook_fn s_pieces_was;
static void hook_pieces(ppu_context* c, ppu_hook_body body)
{
    const uint32_t t = (uint32_t)c->gpr[3], from = (uint32_t)c->lr;
    if (s_pieces_was) s_pieces_was(c, body); else ppu_hook_call(c, body);
    if (from - MAKES >= MAKES_END - MAKES) changed(t);
}

/* Once, when the fade is over: told at each step, a lamp would soon count as something that keeps changing and be the old path's for good */
#define LAMP         EA(0x0016C838)
static ppu_hook_fn s_lamp_was;
static void hook_lamp(ppu_context* c, ppu_hook_body body)
{
    const uint32_t lamp = (uint32_t)c->gpr[3];
    if (s_lamp_was) s_lamp_was(c, body); else ppu_hook_call(c, body);
    if (!gok(lamp) || vm_base[lamp + 33u]) return;
    const uint32_t of = g32(lamp + 40u), entity = gok(of) ? g32(of + 0x18u) : 0u;
    if (gok(entity)) changed(g32(entity + 284u));
}

/* ---- the city's place in the picture ---------------------------------------------------------------------------------------------- *
 * The picture's classes are drawn in groups (0x0B1730; their set-up functions at 0x0078EF98): 1 = a pass of depths only, 2 = the
 * picture. The set-up of group 2 (0x0BA628) binds and clears the surface, its classes come next, and right behind the last one
 * always the set-up of group 3 (0x0B8310), whether that has classes or not. What the city draws is of group 2 only
 * (pc_city_src_inf1.c). It is drawn behind group 2's classes, because only then the constants of this picture are known: each class
 * works out its own when it is begun.
 *
 * camera +0x284 its kind (bit 0 the picture)  +0x2E0 the camera distances are measured from (+0x2A8 their factor, +0x9B0 its place)
 *        +0x400 what every draw list job of it gets: +0x70 the matrix of a camera-relative place, +0xB0 the camera's place */
#define CAMERA   EA(0x007CD080)            /* the camera whose classes are being drawn (0x0B1730 sets it) */
#define COMMANDS EA(0x009689A4)            /* -> {begin, end, next} of the command buffer: always 0x008E40D4 */
#define MARKS    64u
extern void rsx_draw_engine_city_mark(const struct city_cull_view* v);
/* rows: the classes' fragment constants for this picture, one after the other {the class's shader, how many rows, 0, 0} rows.. */
typedef struct { uint32_t id; struct city_cull_view v; uint32_t (*rows)[4]; uint32_t n, room; } mark_t;
static mark_t s_mark[MARKS];
static uint32_t s_mark_id, s_sent, s_met, s_lost, s_noroom;

static float gf(uint32_t ea) { const uint32_t v = g32(ea); float f; memcpy(&f, &v, 4); return f; }
static int finite(const float* f, uint32_t n) { for (uint32_t i = 0; i < n; i++) if (!(f[i] >= -1e30f && f[i] <= 1e30f)) return 0; return 1; }
/* PS3_PC_MOVING_TEX (ps3emu/title_camera.h), while a temporal method is on */
static uint32_t slides(void)
{
    static int s_on = -1;
    if (s_on < 0) { const char* const e = getenv("PS3_PC_MOVING_TEX"); s_on = e && strtod(e, NULL) > 0; }
    return s_on && g_title_movers ? CITY_VIEW_SLIDES : 0u;
}
static int view_make(struct city_cull_view* v, uint32_t camera, uint32_t pass)
{
    memset(v, 0, sizeof *v);
    const uint32_t from = g32(camera + 0x2E0u), job = camera + 0x400u;
    if (!gok(from)) return 0;
    for (uint32_t i = 0; i < 16u; i++) v->vp[i] = gf(job + 0x70u + 4u * i);
    for (uint32_t i = 0; i < 3u; i++) { v->cam[i] = gf(job + 0xB0u + 4u * i); v->eye[i] = gf(from + 0x9B0u + 4u * i); }
    v->fade_scale = gf(from + 0x2A8u);
    v->hscale = 0.6f;                                   /* heights count 0.6 in a distance (0x00786C30, sent with each walk) */
    v->pass = pass;
    v->flags = pass == CITY_PASS_MAIN ? CITY_VIEW_OCCLUSION | CITY_VIEW_STENCIL | slides() : CITY_VIEW_NODEPTHCUT;
    return finite(v->vp, 16) && finite(v->cam, 3) && finite(v->eye, 3) && v->fade_scale > 0.0f && v->fade_scale < 1e6f;
}
/* the game's own way to go on when the buffer has no room (r3 = the buffer; 0 = there is room now). It is called with the caller's
 * own registers, as every function of the game that writes a command does; what a call may change is the caller's to lose */
static int more_room(ppu_context* c, uint32_t buffer)
{
    static ppu_hook_body next;
    if (!next && !(next = (ppu_hook_body)ps3_module_ppu_fn(EA(0x003AA4C0)))) return 0;
    const uint64_t r2 = c->gpr[2], r3 = c->gpr[3];
    c->gpr[2] = EA(0x0078BFC0); c->gpr[3] = buffer;
    ppu_hook_call(c, next);
    const int ok = (uint32_t)c->gpr[3] == 0;
    c->gpr[2] = r2; c->gpr[3] = r3;
    return ok;
}
static int words(ppu_context* c, const uint32_t* w, uint32_t n)         /* into the game's command buffer; 0 = no room */
{
    const uint32_t b = g32(COMMANDS);
    if (!gok(b)) return 0;
    uint32_t end = 0, at = 0;
    for (int tries = 0; ; tries++) {
        end = g32(b + 4u); at = g32(b + 8u);
        if (gok(at) && end >= at && end - at >= 4u * n) break;
        if (tries || !more_room(c, b)) return 0;
    }
    for (uint32_t i = 0; i < n; i++) { const uint32_t v = __builtin_bswap32(w[i]); memcpy(vm_base + at + 4u * i, &v, 4); }
    const uint32_t next = __builtin_bswap32(at + 4u * n);
    memcpy(vm_base + b + 8u, &next, 4);
    return 1;
}

/* ---- the constants of the picture's classes ---- *
 * class +0x1C its fragment program {bytes, .., +0x10 where the code is}, +0x24 the copy with constants written into it (or the block that
 * stands for it, pc_material.h), 0 = none were: 0x25E418 sets that. The copies of a frame are taken from one buffer front to back,
 * so a copy behind what was used when the picture opened is this picture's, any other an older one's. */
#define COPIES EA(0x0091A140)              /* +0 all copies' memory, +8 .. this frame's half: begin, +0xC used up to */
static uint32_t s_copies_from;
static uint64_t* s_const_row[2];
static int rows_room(mark_t* m, uint32_t more)
{
    if (m->n + more <= m->room) return 1;
    const uint32_t room = m->room ? 2u * m->room + more : 1024u + more;
    void* q = realloc(m->rows, 16u * (size_t)room);
    if (!q) return 0;
    m->rows = (uint32_t (*)[4])q; m->room = room;
    return 1;
}
/* The vertex constants a class sends when it is begun (its method +0x14, one of two dozen): read from the commands between its begin
 * and its draw. Only the classes that have some and only while the picture's are drawn */
static uint32_t s_open;                 /* the camera whose picture is open and has no city yet */
#define SHADERS 1024u
struct place { uint32_t camera, cls, times; struct city_cull_view v; };
static struct place s_glow, s_late;     /* the picture's further marks are still to come: behind group 3 (its last class, drawn so many times yet), behind class 57 */
static int s_glow_on;
static void place_mark(ppu_context* c, struct place* p);
static struct {
    uint32_t known, picture, shader, cls, at, bad, glows;       /* glows: some class is drawn behind group 3 */
    uint16_t of[2 * SHADERS];                           /* class -> its number + 1 */
    uint32_t when[SHADERS], row[SHADERS][CITY_CLASS_VROWS][4];
    uint8_t told[SHADERS];
    uint16_t same[SHADERS];                             /* the class's next one + 1: the same class with another vertex layout */
    struct city_vrows vr[SHADERS];
} K;
static uint32_t k_find(uint32_t cls)
{
    for (uint32_t h = cls * 0x9E3779B1u >> 21; K.of[h]; h = (h + 1u) % (2u * SHADERS)) if (pc_city_shader(K.of[h] - 1u)->class_ea == cls) return K.of[h] - 1u;
    return ~0u;
}
static void k_picture(void)
{
    K.picture++; K.shader = ~0u;
    for (const struct city_shader* S; K.known < SHADERS && (S = pc_city_shader(K.known)) != NULL; K.known++) {
        if (city_place_of(S) == CITY_PLACE_GLOW) K.glows = 1;
        if (!S->nclass) continue;
        K.vr[K.known] = city_vrows_of(S);
        uint32_t i = k_find(S->class_ea);
        if (i != ~0u) { while (K.same[i]) i = K.same[i] - 1u; K.same[i] = (uint16_t)(K.known + 1u); continue; }
        uint32_t h = S->class_ea * 0x9E3779B1u >> 21;
        while (K.of[h]) h = (h + 1u) % (2u * SHADERS);
        K.of[h] = (uint16_t)(K.known + 1u);
    }
}
static uint32_t commands_at(void) { const uint32_t b = g32(COMMANDS); return gok(b) ? g32(b + 8u) : 0u; }
static void hook_begin(ppu_context* c, ppu_hook_body body)
{
    if (s_open || s_late.camera) { K.cls = (uint32_t)c->gpr[3]; K.shader = k_find(K.cls); K.at = commands_at(); }
    if (Y.on) { const uint32_t now = commands_at(); y_read(Y.at, now); Y.at = now; }
    go_on(H_BEGIN, c, body);
}
static uint32_t w_of(float f) { uint32_t v; memcpy(&v, &f, 4); return v; }
static float gf(uint32_t ea);
/* Behind a class's own rows: what its program makes constants from (city_vrows_of), as the draw list jobs get it with the camera's
 * block (+0x400): the three light directions at +0xC0, the clocks at +0x11C, the colour and the fade behind them */
static uint32_t class_made(const struct city_shader* S, const struct city_vrows* r, uint32_t (*row)[4])
{
    const uint32_t camera = g32(CAMERA);
    uint32_t have = 0;
    if (r->all == r->own || !gok(camera)) return 0;
    if (r->clock > r->lights) {
        for (uint32_t k = 0; k < 3u; k++) {
            for (uint32_t i = 0; i < 3u; i++) row[r->lights + k][i] = g32(camera + 0x4C0u + 16u * k + 4u * i);
            row[r->lights + k][3] = k ? 0u : g32(S->class_ea + 0x2B8u);
        }
        have |= 7u << r->lights;
    }
    if (r->all > r->clock) {
        const uint32_t rgba = g32(camera + 0x524u);
        const float fade = gf(camera + 0x528u) * 255.0f + 0.5f;
        row[r->clock][0] = g32(camera + 0x51Cu); row[r->clock][1] = g32(camera + 0x520u);
        row[r->clock][2] = w_of((float)((fade > 0.0f && fade < 1e9f ? (uint32_t)fade : 0u) & 255u) / 255.0f); row[r->clock][3] = 0;
        for (uint32_t i = 0; i < 4u; i++) row[r->clock + 1u][i] = w_of((float)(rgba >> (24u - 8u * i) & 255u) / 255.0f);
        have |= 3u << r->clock;
    }
    return have;
}
static void class_sent(uint32_t shader, uint32_t at, uint32_t end)
{
    const struct city_shader* S = pc_city_shader(shader);
    const struct city_vrows* const vr = &K.vr[shader];
    uint32_t have = class_made(S, vr, K.row[shader]);
    for (uint32_t k = 0; vr->own && k < 2048u && at != end && gok(at); k++) {
        const uint32_t w = g32(at), n = w >> 18 & 0x7FFu;
        if ((w & 0xE0000003u) == 0x20000000u) { at = cellGcmResolveLocated(0, w & 0x1FFFFFFCu); continue; }     /* on in the next piece of the buffer */
        if (w & 0xE0030003u) break;                     /* a call: draws */
        if ((w & 0xFFFCu) == 0x1EFCu && n > 4u) {
            const uint32_t reg = g32(at + 4u);
            for (uint32_t i = 0; i < S->ncon; i++) {
                const uint32_t r = S->slot[i] - reg, to = S->con[i].row;
                if (S->con[i].kind != CITY_C_CLASS || r >= (n - 1u) / 4u) continue;
                for (uint32_t j = 0; j < 4u; j++) K.row[shader][to][j] = g32(at + 8u + 16u * r + 4u * j);
                have |= 1u << to;
            }
        }
        at += 4u + 4u * n;
    }
    if (have == (1u << S->nclass) - 1u) {
        K.when[shader] = K.picture;
        for (uint32_t i = K.same[shader]; i; i = K.same[i - 1u]) {
            const struct city_shader* T = pc_city_shader(i - 1u);
            if (T->nclass != S->nclass || T->ncon != S->ncon || memcmp(T->slot, S->slot, S->ncon * sizeof S->slot[0]) || memcmp(T->con, S->con, S->ncon * sizeof S->con[0])) continue;
            memcpy(K.row[i - 1u], K.row[shader], 16u * S->nclass); K.when[i - 1u] = K.picture;
        }
        return;
    }
    if (K.bad++ < 12u) {
        fprintf(stderr, "[city] class %08X (its method %08X) begins without vertex constants it reads:", S->class_ea, g32(g32(g32(S->class_ea) + 0x14u)));
        for (uint32_t i = 0; i < S->ncon; i++) if (S->con[i].kind == CITY_C_CLASS && !(have >> S->con[i].row & 1u)) fprintf(stderr, " c[%u]", S->slot[i]);
        fprintf(stderr, "\n");
    }
}
static void hook_draw(ppu_context* c, ppu_hook_body body)
{
    if ((s_open || s_late.camera) && K.shader != ~0u && (uint32_t)c->gpr[3] == K.cls) class_sent(K.shader, K.at, commands_at());
    K.shader = ~0u;
    const uint32_t cls = (uint32_t)c->gpr[3];
    go_on(H_DRAW, c, body);
    if (s_glow.camera && cls == s_glow.cls && !--s_glow.times) place_mark(c, &s_glow);
    if (s_late.camera && g32(cls + 0x324u) == CITY1_LATE_GROUP) place_mark(c, &s_late);         /* behind the game's own draws of class 57 */
    if (Y.on) {
        const uint32_t now = commands_at();
        y_read(Y.at, now); Y.at = now;                  /* (as far as its first list) */
        for (uint32_t b = 0; b < 122u; b++) if (g32(PC_CITY1_CLASSES + 0x3Cu + 4u * b) == cls) Y.of[b] = Y.now;
    }
}
/* into a mark: a head {class, rows, 1 = vertex constants} and the rows. In front of the picture only those that never went */
static void vertex_constants(mark_t* m, int opens, uint32_t place, uint32_t* old)      /* place: city_place_of */
{
    for (uint32_t i = 0; i < K.known; i++) {
        const struct city_shader* S = pc_city_shader(i);
        if (!S->nclass || !K.when[i] || (opens && K.told[i]) || !rows_room(m, S->nclass + 1u)) continue;
        if (!opens && city_place_of(S) != place) continue;
        if (!opens && K.when[i] != K.picture) { ++*old; continue; }
        uint32_t* head = m->rows[m->n];
        head[0] = i; head[1] = S->nclass; head[2] = 1; head[3] = 0;
        memcpy(m->rows[m->n + 1u], K.row[i], 16u * S->nclass);
        m->n += S->nclass + 1u; K.told[i] = 1;
    }
}
static void frame_constants(mark_t* m, uint32_t place)
{
    static rsx_fp_constant_block k;     /* (main thread) */
    const uint32_t all = g32(COPIES), used = g32(COPIES + 0xCu);
    uint32_t old = 0, sent = 0;
    m->n = 0;
    for (uint32_t i = 0; ; i++) {
        const struct city_shader* S = pc_city_shader(i);
        if (!S) break;
        if (!(S->flags & CITY_SHADER_CLASS_ROWS) || !gok(S->class_ea) || city_place_of(S) != place) continue;
        const uint32_t program = g32(S->class_ea + 0x1Cu), copy = g32(S->class_ea + 0x24u);
        if (!gok(program)) continue;
        const uint32_t bytes = g32(program), at = copy ? copy : program + g32(program + 0x10u);
        if (!gok(at) || !bytes || bytes > 0x4000u) continue;
        if (copy >= all && copy - all < 0x690000u && (copy < s_copies_from || copy >= used)) { old++; continue; }        /* it was not begun for this picture */
        const pc_constant_block* b = copy ? pc_block_at(vm_base + copy) : NULL;
        const uint32_t size = b ? 0u : rsx_fp_program_size(vm_base + at, bytes);
        if (!b && (!size || rsx_fp_collect_constants_lean(vm_base + at, size, &k) < 0)) continue;
        const uint32_t n = b ? b->count : k.count;
        if (!n || n > 256u || !rows_room(m, n + 1u)) continue;
        uint32_t* head = m->rows[m->n];
        head[0] = i; head[1] = n; head[2] = head[3] = 0;
        if (!b) memcpy(m->rows[m->n + 1u], k.values, 16u * n);
        else for (uint32_t r = 0; r < n; r++) for (uint32_t w = 0; w < 4u; w++) m->rows[m->n + 1u + r][w] = rsx_fp_sanitize_constant_word(b->rows[r][w]);
        m->n += n + 1u; sent++;
    }
    vertex_constants(m, 0, place, &old);
    if (!s_const_row[0]) {
        s_const_row[0] = pc_stat_slot("City", "classes' constants sent", "classes whose fragment constants went to the card with the picture", PC_STAT_COUNT);
        s_const_row[1] = pc_stat_slot("City", "classes not begun", "classes the city knows that the game did not begin for the picture: they keep their last constants", PC_STAT_COUNT);
    }
    pc_stat_add(s_const_row[0], sent); pc_stat_add(s_const_row[1], old);
}
static int mark_send(ppu_context* c, const struct city_cull_view* v)
{
    if (!++s_mark_id) s_mark_id = 1;
    mark_t* m = &s_mark[s_mark_id % MARKS];
    __atomic_store_n(&m->id, 0u, __ATOMIC_RELEASE);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    m->v = *v;
    m->n = 0;
    uint32_t none = 0;
    if (v->flags & CITY_VIEW_OPENS) vertex_constants(m, 1, 0, &none); else frame_constants(m, city_view_place(v));
    __atomic_store_n(&m->id, s_mark_id, __ATOMIC_RELEASE);
    const uint32_t w[3] = { 0x00080100u, 0x43495459u, s_mark_id };      /* NO_OPERATION with two words: 'CITY', which (cellGcmSys.c) */
    if (words(c, w, 3)) { s_sent++; return 1; }
    if (s_noroom++ < 4u) fprintf(stderr, "[city] no room for the city's place in the commands: this frame's picture has no city\n");
    return 0;
}

/* ---- which generation a frame leaves out (level 3) ---- *
 * 0x252538 kicks a camera's walk (0x251490) and its draw list jobs, 0x24B2B0 draws all cameras after that, in the same call. The
 * walk's jobs know their camera and the walk's number (0x00906220 + 1, kept at camera +0x8B8): under these two stands what
 * was decided for them, and the city's place in that camera's picture takes the same. */
#define WALKS    16u
#define WALK_NOW EA(0x00906220)
typedef struct { uint64_t of; uint32_t generation, placed; } walk_t;
static walk_t s_walk[WALKS];
static uint32_t s_walks, s_unplaced;
static uint64_t* s_row[3];

static walk_t* walk_find(uint32_t camera, uint32_t walk)
{
    const uint64_t of = (uint64_t)camera << 32 | walk;
    for (uint32_t i = 0; i < WALKS; i++) if (__atomic_load_n(&s_walk[i].of, __ATOMIC_ACQUIRE) == of) return &s_walk[i];
    return NULL;
}
/* any SPU thread; the jobs of a walk are over long before sixteen others are kicked */
static uint32_t leaves_out(uint32_t camera, uint32_t walk)
{
    const walk_t* w = pc_city_level() >= 3 ? walk_find(camera, walk) : NULL;
    const uint32_t g = w ? w->generation : 0u;
    return g == CITY_GENERATION_TRIAL ? 0u : g;
}
/* the 128 bits every walk job gets (its IN + 0x10): one vector of the game's, by its table of contents */
static void look_at_switches(ppu_context* c)
{
    const uint32_t t = g32((uint32_t)c->gpr[2] - (EA(0x0078BFC0) - EA(0x00784388))), at = gok(t) ? g32(t - (EA(0x00770D74) - EA(0x00768DB0))) & ~15u : 0u;
    if (!gok(at)) return;
    const uint32_t now[4] = { g32(at + 12u), g32(at + 8u), g32(at + 4u), g32(at) };
    pc_city_src_switches(now);
}
/* ---- textures of the game's own (animation 4 of a material) ---- *
 * Four of them (0x0BD3D8): each picture's camera block gets their records, the draw list jobs take the texture from there. A material
 * of the city is learned with the one of that time. When one of them is another texture, the
 * city leaves nothing out until every picture from before is through and the materials that name one are forgotten. They are learned
 * again from the game's own draws of these pictures. If it goes on changing, those materials stay with the old path for good */
#define SWAP_AT 0x1B98u
static uint32_t s_mark_done;            /* the last mark the draw engine's thread has met */
static struct { uint32_t was[4][11], know, step, id, frame, walks, times, first; int off; } s_swap;
static uint64_t* s_swap_row;
static int s_swap_on;
static int swap_look(uint32_t toc)      /* 1 = this walk leaves nothing out */
{
    if (s_swap.off && !s_swap.step) return 0;
    uint32_t now[4][11];
    const uint32_t t = g32(toc - (EA(0x0078BFC0) - EA(0x0078413C))), base = gok(t) ? g32(t - (EA(0x0076A5A0) - EA(0x007625A0))) : 0u;
    memset(now, 0, sizeof now);
    for (uint32_t i = 0; gok(base) && i < 4u; i++) {
        const uint32_t o = g32(base + SWAP_AT + 4u * i), r = gok(o) ? g32(o + 12u) : 0u;
        if (gok(r)) memcpy(now[i], vm_base + r, 44);
    }
    s_swap.walks++;
    if (s_swap.know && !s_swap.off && memcmp(now, s_swap.was, sizeof now)) {
        if (!s_swap.times || s_swap.walks - s_swap.first > 7200u) { s_swap.times = 0; s_swap.first = s_swap.walks; }
        if (++s_swap.times >= 8u) {
            s_swap.off = 1;
            fprintf(stderr, "[city] the game's own textures keep changing: the materials that name one stay with the old path\n");
        } else if (s_swap.times <= 2u) fprintf(stderr, "[city] one of the game's own textures is another one now: the materials that name one are learned again\n");
        s_swap.step = 1; s_swap.id = s_mark_id;
    }
    memcpy(s_swap.was, now, sizeof now); s_swap.know = 1;
    if (!s_swap.step) return 0;
    const uint32_t f = city_frame_now();
    if (s_swap.step == 1u && (int32_t)(__atomic_load_n(&s_mark_done, __ATOMIC_ACQUIRE) - s_swap.id) > 0) { s_swap.step = 2; s_swap.frame = f; }      /* a picture begun since then is being drawn */
    else if (s_swap.step == 2u && f - s_swap.frame >= 2u) { pc_city_unlearn_kinds(CITY_SHADER_SWAPS); s_swap.step = 3; s_swap.frame = f; }        /* (what was learned on the way is there now) */
    else if (s_swap.step == 3u && f - s_swap.frame >= 3u) { s_swap.step = 0; return 0; }                                                       /* (its lives are over in the newest generation) */
    if (!s_swap_row) s_swap_row = pc_stat_slot("City", "pictures without the city, a texture was swapped", "one of the game's own textures changed: the old path draws everything until the materials that name one are learned again", PC_STAT_COUNT);
    pc_stat_add(s_swap_row, 1);
    return 1;
}
static void hook_walk(ppu_context* c, ppu_hook_body body)
{
    const uint32_t camera = (uint32_t)c->gpr[4];
    look_at_switches(c);
    const int swapped = s_swap_on && is_picture(camera) && swap_look((uint32_t)c->gpr[2]);
    if (V.joined && is_picture(camera)) { v_joints(); v_look(); if (s_asks) who_look(); }
    if (pc_city_level() >= 3 && gok(camera) && (g32(camera + 0x284u) & 1u)) {
        walk_t* w = &s_walk[s_walks++ % WALKS];
        /* left out sixteen walks ago and never drawn: a hole in that picture. It must not happen; three times, and the walks
         * leave nothing out any more */
        if (w->of && w->generation && w->generation != CITY_GENERATION_TRIAL && !w->placed && s_unplaced < 3u)
            fprintf(stderr, "[city] a walk of camera 0x%08X left the city out, but its picture had no place for it%s\n", (uint32_t)(w->of >> 32),
                    ++s_unplaced == 3u ? ": from now on nothing is left out" : "");
        const uint32_t g = s_unplaced < 3u && !swapped ? pc_city_cull_take(CITY_PASS_MAIN) : 0u;
        __atomic_store_n(&w->of, 0u, __ATOMIC_RELEASE);
        w->generation = g; w->placed = 0;
        __atomic_store_n(&w->of, (uint64_t)camera << 32 | (g32(WALK_NOW) + 1u), __ATOMIC_RELEASE);
    }
    go_on(H_WALK, c, body);
}
void pc_city1_mark_run(uint32_t id)
{
    const mark_t* m = &s_mark[id % MARKS];
    __atomic_store_n(&s_mark_done, id, __ATOMIC_RELEASE);
    if (id && __atomic_load_n(&m->id, __ATOMIC_ACQUIRE) == id) {
        const struct city_cull_view v = m->v;
        for (uint32_t i = 0; i + 1u < m->n; i += 1u + m->rows[i][1]) (m->rows[i][2] ? pc_city_class_vertex_rows : pc_city_class_rows)(m->rows[i][0], (const uint32_t (*)[4])&m->rows[i + 1u], m->rows[i][1]);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(&m->id, __ATOMIC_RELAXED) == id) { s_met++; rsx_draw_engine_city_mark(&v); return; }
    }
    if (s_lost++ < 4u) fprintf(stderr, "[city] a place in the commands came %u places late: nothing was drawn for it\n", MARKS);
}
/* has the city anything to draw at this mark? */
static int place_any(uint32_t place)
{
    for (uint32_t i = 0; ; i++) {
        const struct city_shader* S = pc_city_shader(i);
        if (!S) return 0;
        if (city_place_of(S) == place && pc_city_class_drawn(i)) return 1;
    }
}
/* the picture before had no such mark: a hole, if the city has something for it. After three no walk leaves anything out any more */
static void place_missing(struct place* p, uint32_t place)
{
    p->camera = 0;
    if (pc_city_level() < 3 || s_unplaced >= 3u || !place_any(place)) return;
    fprintf(stderr, "[city] a picture went by without the city's place %s%s\n", place == CITY_PLACE_GLOW ? "behind group 3" : "behind class 57", ++s_unplaced == 3u ? ": from now on nothing is left out" : "");
}
static void hook_picture(ppu_context* c, ppu_hook_body body)
{
    if (s_glow.camera) place_missing(&s_glow, CITY_PLACE_GLOW);
    if (s_late.camera) place_missing(&s_late, CITY_PLACE_LATE);
    Y.on = Q.on != 0u;
    if (Y.on) { Y.at = commands_at(); Y.now.known = 0; }
    go_on(H_PICTURE, c, body);
    if (pc_city_level() < 2) return;
    const uint32_t camera = g32(CAMERA);
    if (!is_picture(camera)) return;
    /* what the main thread still does for the picture: a set-up for each class with something in it, a job or more for each class */
    for (int i = 0; i < 2; i++) {
        static const char* const k[2][2] = { { "picture, classes the game draws", "classes with something left in them: the main thread sets each up" },
                                             { "picture, draw list jobs", "jobs the main thread kicked for the picture's classes" } };
        if (!s_row[i]) s_row[i] = pc_stat_slot("City", k[i][0], k[i][1], PC_STAT_COUNT);
        pc_stat_add(s_row[i], g32(camera + (i ? 0x704u : 0x388u)));
    }
    s_open = camera;
    k_picture();
    s_copies_from = g32(COPIES + 0xCu);
    struct city_cull_view v;
    memset(&v, 0, sizeof v);
    v.pass = CITY_PASS_MAIN; v.flags = CITY_VIEW_OPENS;
    (void)mark_send(c, &v);
}
/* A further mark: with the view and the generation of the picture's first. Its classes are begun in every picture the city draws in once it
 * has something of them (hook_empty) */
static void place_mark(ppu_context* c, struct place* p)
{
    const uint32_t camera = p->camera;
    p->camera = 0;
    if (camera != g32(CAMERA)) return;
    const uint64_t r3 = c->gpr[3], r4 = c->gpr[4];
    if (!mark_send(c, &p->v) && s_unplaced < 3u) s_unplaced = 3u;           /* (a hole in this picture; no walk leaves anything out from now on) */
    c->gpr[3] = r3; c->gpr[4] = r4;
}
/* Group 3 draws into the picture and its depths like group 2, with a third target (0x0B8310 sets all three up). What its classes write
 * there the city's pipelines write too: they are the game's own. Nothing of the game's comes between groups 3 and 4, so the city's mark is
 * behind the draws of group 3's last class. Its name is in the sorted list that 0x0B1730 works through (camera + 0x384: {class, ..}) */
static uint32_t class_at(uint32_t list, uint32_t i) { const uint32_t record = g32(list + 4u * i); return gok(record) && gok(g32(record)) ? g32(record) : 0u; }
static int glow_from(uint32_t camera)   /* 1 = there will be such a mark */
{
    const uint32_t list = g32(camera + 0x384u), count = g32(camera + 0x388u), n = !gok(list) ? 0u : count < 512u ? count : 512u;
    s_glow.camera = camera; s_glow.cls = s_glow.times = 0;
    for (uint32_t i = 0; i < n; i++) { const uint32_t cls = class_at(list, i); if (cls && g32(cls + 0x324u) == CITY1_GLOW_GROUP && !g32(cls + 0x328u)) s_glow.cls = cls; }
    if (!s_glow.cls) { place_missing(&s_glow, CITY_PLACE_GLOW); return 0; }
    for (uint32_t i = 0; i < n; i++) s_glow.times += class_at(list, i) == s_glow.cls;
    return 1;
}
/* (the same function also begins group 7: then the picture has its city already) */
static void hook_place(ppu_context* c, ppu_hook_body body)
{
    const uint32_t camera = s_open;
    int placed = 0;
    s_open = 0;
    if (camera && camera == g32(CAMERA)) {
        const uint64_t r3 = c->gpr[3], r4 = c->gpr[4];
        struct city_cull_view v;
        walk_t* w = pc_city_level() >= 3 && s_unplaced < 3u ? walk_find(camera, g32(camera + 0x8B8u)) : NULL;
        const uint32_t g = w ? w->generation : pc_city_level() >= 3 && s_unplaced < 3u ? 0u : s_swap.step ? 0u : pc_city_cull_take(CITY_PASS_MAIN);
        if (g && view_make(&v, camera, CITY_PASS_MAIN)) {
            v.generation = g;
            if (mark_send(c, &v)) {
                if (w) w->placed = 1;
                s_late.v = s_glow.v = v; s_late.camera = camera; placed = 1;
                s_late.v.flags |= CITY_VIEW_LATE;
                s_glow.v.flags = (v.flags & ~(uint32_t)CITY_VIEW_OCCLUSION) | CITY_VIEW_GLOW;       /* (a pyramid more than these few are worth) */
            }
        }
        c->gpr[3] = r3; c->gpr[4] = r4;
    }
    go_on(H_PLACE, c, body);
    if (placed && s_glow_on && K.glows && glow_from(camera)) {      /* the surface with the third target is set up now: its own state, as at the picture's start */
        const uint64_t r3 = c->gpr[3], r4 = c->gpr[4];
        struct city_cull_view v;
        memset(&v, 0, sizeof v);
        v.pass = CITY_PASS_MAIN; v.flags = CITY_VIEW_OPENS;
        (void)mark_send(c, &v);
        c->gpr[3] = r3; c->gpr[4] = r4;
    }
}
/* 0x0B1470 (r3 = camera + 0x380: +4 its classes' records, +8 how many) takes empty groups out of each record {class, .., +8 the first group}
 * up to the first with something in it (group +0x14), and records without any. A class the city draws has to be begun all the same,
 * or its constants would be the last picture's: one group looks full while that runs. 0x260C10 then finds it empty and draws nothing.
 *   Only the city's own classes, and never a record with a lamp (+4: {light, index}): that is a pass of the game's own for one lamp, and
 * beginning it draws the lamp's shadow map. The lamp may be gone since: that ended the game when the opening's scene changed. */
static void hook_empty(ppu_context* c, ppu_hook_body body)
{
    enum { MOST = 128, SLOTS = 512 };
    uint32_t held[MOST], n = 0;
    const uint32_t at = (uint32_t)c->gpr[3];
    if (pc_city_level() >= 3 && gok(at) && is_picture(at - 0x380u)) {
        uint32_t mine[SLOTS] = { 0 }, classes = 0;      /* of the city, by address (the game has 122 a pass) */
        for (uint32_t i = 0; ; i++) {
            const struct city_shader* S = pc_city_shader(i);
            if (!S) break;
            if ((S->flags & (CITY_SHADER_CLASS_ROWS | CITY_SHADER_LATE)) && pc_city_class_drawn(i) && classes < SLOTS / 2) {
                uint32_t h = S->class_ea * 0x9E3779B1u >> 23;
                while (mine[h] && mine[h] != S->class_ea) h = (h + 1u) % SLOTS;
                if (!mine[h]) { mine[h] = S->class_ea; classes++; }
            }
        }
        const uint32_t list = g32(at + 4u), count = g32(at + 8u);
        for (uint32_t i = 0; gok(list) && i < count && i < MOST; i++) {
            const uint32_t record = g32(list + 4u * i), group = gok(record) ? g32(record + 8u) : 0u;
            if (!gok(group) || g32(record + 4u) || g32(group + 0x14u)) continue;
            const uint32_t cls = g32(record);
            uint32_t h = cls * 0x9E3779B1u >> 23;
            while (mine[h] && mine[h] != cls) h = (h + 1u) % SLOTS;
            if (!mine[h] || !cls) continue;
            const uint32_t one = __builtin_bswap32(1u);
            memcpy(vm_base + group + 0x14u, &one, 4);
            held[n++] = group;
        }
    }
    go_on(H_EMPTY, c, body);
    const uint32_t none = 0;
    for (uint32_t i = 0; i < n; i++) memcpy(vm_base + held[i] + 0x14u, &none, 4);
}

/* ---- what the native jobs ask (any SPU thread) --------------------------------------------------------------------------------- */
/* (PS3_STATS_LOG) the visible items the city has by another way than the plain one, a row for each way */
static void by_way(uint32_t by)
{
    static uint64_t* row[PC_CITY1_WAYS];
    static char name[PC_CITY1_WAYS][72];
    for (uint32_t k = 0; by && k < PC_CITY1_WAYS; k++, by >>= 1) {
        if (!(by & 1u)) continue;
        uint64_t* r = __atomic_load_n(&row[k], __ATOMIC_ACQUIRE);
        if (!r) {
            snprintf(name[k], sizeof name[k], "picture, the city's: %s", pc_city1_by_text(k));            /* (two threads at once write the same) */
            r = pc_stat_slot("City", name[k], "visible items left out of the walk that the old path had before (one item can be in more than one row)", PC_STAT_COUNT);
            __atomic_store_n(&row[k], r, __ATOMIC_RELEASE);
        }
        pc_stat_add(r, 1);
    }
}
static uint32_t look(uint32_t item, uint32_t pass, uint32_t generation)
{
    if (generation && pc_city_owns_at(item, pass, generation)) {
        if (s_asks && pass == CITY_PASS_MAIN) by_way(pc_city1_by(item));
        return PC_CITY1_OWNED;
    }
    const int s = pc_city_state(item, pass);
    if (s) return s > 1 ? PC_CITY1_READY : PC_CITY1_LEARNING;
    const uint32_t why = s_asks ? pc_city1_why(item) : 0u;
    if (Q.on == 2u && pass == CITY_PASS_MAIN) {
        if (!why) { const uint32_t k = __atomic_fetch_add(&Q.n, 1, __ATOMIC_RELAXED); if (k < 4096u) Q.item[k] = item; }
        else {
            __atomic_fetch_add(&Q.refused[pc_city1_bucket(item) & 127u][why % WHYS], 1, __ATOMIC_RELAXED);
            const uint32_t k = __atomic_fetch_add(&Q.nout, 1, __ATOMIC_RELAXED); if (k < 4096u) Q.out[k] = item;
        }
    }
    return why ? PC_CITY1_WHY + why : PC_CITY1_UNKNOWN;
}
_Static_assert(PC_CITY1_UNKNOWN == 0 && PC_CITY1_LEARNING == 1 && PC_CITY1_READY == 2 && PC_CITY1_OWNED == 3 && PC_CITY1_CODES < 256, "what pc_city_ask_many says");
static void look_many(const uint32_t* items, uint32_t n, uint32_t pass, uint32_t generation, uint8_t* says)
{
    pc_city_ask_many(items, n, pass, generation, says);
    if (!s_asks && Q.on != 2u) return;
    for (uint32_t i = 0; i < n; i++)                     /* what is only told, not needed: the older way */
        if (says[i] == PC_CITY1_OWNED ? s_asks && pass == CITY_PASS_MAIN : !says[i]) says[i] = (uint8_t)look(items[i], pass, generation);
}
/* a row for each answer in each pass, made when there is something to put in it (pc_stats.h). n = the visible items of the walk */
static void walked(uint32_t pass, const uint32_t n[PC_CITY1_CODES])
{
    static uint64_t *row[CITY_PASS_COUNT][PC_CITY1_CODES], *all[CITY_PASS_COUNT];
    static char name[CITY_PASS_COUNT][PC_CITY1_CODES][56];
    static const char* const p_name[CITY_PASS_COUNT] = { "picture", "shadows" };
    static const char* const k_name[PC_CITY1_WHY] = { "not registered (moves)", "waiting for a first draw", "ready for the city", "left out: the city's" };
    if (pass >= CITY_PASS_COUNT) return;
    uint32_t sum = 0;
    for (uint32_t k = 0; k < PC_CITY1_CODES; k++) {
        if (!n[k]) continue;
        sum += n[k];
        uint64_t* r = __atomic_load_n(&row[pass][k], __ATOMIC_ACQUIRE);
        if (!r) {
            const char* what = k < PC_CITY1_WHY ? k_name[k] : pc_city1_why_text(k - PC_CITY1_WHY);
            snprintf(name[pass][k], sizeof name[pass][k], "%s, %s", p_name[pass], what ? what : "?");     /* (two threads at once write the same) */
            r = pc_stat_slot("City", name[pass][k], k < PC_CITY1_WHY ? "items the scene walk met that it can draw" : "items it met that stay with the old path, and why", PC_STAT_COUNT);
            __atomic_store_n(&row[pass][k], r, __ATOMIC_RELEASE);
        }
        pc_stat_add(r, n[k]);
    }
    uint64_t* a = __atomic_load_n(&all[pass], __ATOMIC_ACQUIRE);
    if (!a) {
        a = pc_stat_slot("City", pass ? "shadows, items visible" : "picture, items visible", "items the scene walk met in the frame, over all its cameras of this kind", PC_STAT_COUNT);
        __atomic_store_n(&all[pass], a, __ATOMIC_RELEASE);
    }
    if (sum) pc_stat_add(a, sum);
}
/* only where the city has a place: a material is learned behind a mark of its pass */
static uint32_t wants(uint32_t item, uint32_t pass, uint32_t class_name)
{
    const uint32_t m = pass == CITY_PASS_MAIN ? pc_city_wants(item, pass, class_name) : 0u;
    return m && __atomic_load_n(&s_swap.off, __ATOMIC_RELAXED) && pc_city_mat_is(m - 1u, pass, CITY_SHADER_SWAPS) ? 0u : m;
}
static void moved(uint32_t thing) { if (V.joined) v_moved(thing); }
extern struct mover_lines g_mover_lines;               /* inf1_shadowstill.c */
static pc_city_host s_host = { sizeof(pc_city_host), 0, look, walked, wants, leaves_out, moved, &g_title_movers, look_many, &g_mover_lines };
const pc_city_host* pc_city_host_table(void) { return &s_host; }

void pc_city_game_install(void)
{
    static int done;
    if (done || !pc_city_on()) return;
    done = 1;
    const struct { uint32_t at; ppu_hook_fn fn; } H[H_COUNT] = {
        [H_ADD] = { EA(0x00250340), hook_add },   [H_REMOVE] = { EA(0x00250230), hook_remove }, [H_CLEAR] = { EA(0x00250740), hook_clear },
        [H_HIDE] = { EA(0x00112188), hook_hide }, [H_SHOW] = { EA(0x00112178), hook_show },
        [H_HIDE_ONE] = { EA(0x00112148), hook_hide_one }, [H_PICTURE] = { EA(0x000BA628), hook_picture },
        [H_PLACE] = { EA(0x000B8310), hook_place }, [H_EMPTY] = { EA(0x000B1470), hook_empty },
        [H_WALK] = { EA(0x00251490), hook_walk }, [H_BEGIN] = { EA(0x0025E418), hook_begin }, [H_DRAW] = { EA(0x00260C10), hook_draw },
        [H_JOIN] = { EA(0x00251DE0), hook_join },
        [H_LEAVE] = { EA(0x00251398), hook_leave }, [H_MOVE] = { EA(0x002527A8), hook_move },
    };
    for (int i = 0; i < H_COUNT; i++)
        if (!ppu_hook_exists(H[i].at)) {
            fprintf(stderr, "[city] this lift has no hook slot 0x%08X: the city stays with the old path\n", H[i].at);
            return;
        }
    const char* const still = getenv("PS3_PC_CITY_STILL");
    const int last = still && *still == '0' ? H_JOIN : H_COUNT;
    s_asks = getenv("PS3_STATS_LOG") != NULL;
    if (last == H_COUNT) {
        V.left = pc_stat_slot("City", "movable things that started to move", "left the city in the frame", PC_STAT_COUNT);
        V.joints = pc_stat_slot("City", "joints watched", "joints with parts in the city that could move alone, compared once a picture", PC_STAT_COUNT);
        V.joined = pc_stat_slot("City", "movable things that stand still now", "joined the city in the frame", PC_STAT_COUNT);
    }
    s_swap_on = pc_city_level() >= 2 && pc_city_part('a');
    s_glow_on = pc_city_part('g');
    if (s_glow_on) pc_city1_glow_place();
    for (int i = 0; i < last; i++) { s_was[i] = ppu_hook_get(H[i].at); ppu_hook_set(H[i].at, H[i].fn); }
    if (ppu_hook_exists(PIECES)) { s_pieces_was = ppu_hook_get(PIECES); ppu_hook_set(PIECES, hook_pieces); }
    if (ppu_hook_exists(LAMP)) { s_lamp_was = ppu_hook_get(LAMP); ppu_hook_set(LAMP, hook_lamp); }
    static const char* const what[4] = { "", "registering only: the picture is the game's", "drawn on top of the game's own draws", "drawn instead of the game's own draws" };
    fprintf(stderr, "[city] PS3_PC_CITY=%d: %s\n", pc_city_level(), what[pc_city_level() & 3]);
    fprintf(stderr, "[city] parts: moving and swapped textures %s, the place behind group 3 %s, lights in the object's own space %s\n", pc_city_part('a') ? "on" : "off",
            s_glow_on ? "on" : "off", pc_city_part('l') ? "on" : "off");
    __atomic_store_n(&s_host.level, (uint32_t)pc_city_level(), __ATOMIC_RELEASE);
}
#endif /* !PS3_TITLE_INF2 */
