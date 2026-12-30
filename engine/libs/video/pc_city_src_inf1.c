/* pc_city_src_inf1.c -- the city registry's source side (pc_city.h) for the first game (PS3_TITLE_INF2 = 0): reads a static
 * thing of the game ONCE, on a worker, and turns it into registry records and PC geometry. No guest calls, no ppu_context;
 * guest memory is read only. pc_city_src.c is the same for the second game; what the two hold differs (docs/CITY.md).
 *
 * WHAT IS READ (big-endian; made by the loader and constant afterwards, but for the bytes that hide or recolour something)
 *   thing     +0x00 model  +0x04 entity (+0xF8 joint matrices, 64 bytes each)  +0x20 its objects, 32 bytes each
 *             +0x28 the member of its group that draws for it (0 = itself)  +0x30 + 4 slot: a stream of its own {.., +0x20 size,
 *             +0x24 address}  +0x70 the instance block (32 bytes)  +0x94 s16 joint  +0x96 mobility (1 = never moves)
 *   model     +0x38 + 8 slot: {stream, bytes}; slot 0 = the picture, 2 = the shadow maps
 *   stream    the scene walk's (job 205) byte code: boxes, distance switches, items {7, bucket, u16 passes << 13 | object, material}
 *   object    +0 flags (bits 0-2 stencil value, 3 and 4 wants a record of its draw, 5 pushed back in shadow maps, 6 hidden), +1
 *             variation, +2 gloss, +3 fade (low 5 bits), +4 geometry, +8 its 3x4 rows, +0xC the 4x4 columns they are in, +0x14 three
 *             colours
 *   block     (instance) byte 0 hidden, +0x18 / +0x1C the parts that are on
 *   geometry  u16 triangles +4, box +0x10 / +0x1C, origin +0x28, three streams {address, GPU offset} from +0x34, the indices' GPU
 *             offset +0x50, the parts it has +0x60 / +0x64
 *   material  {word, a 44-byte descriptor per texture, constants, animations}
 *   class     one per slot and bucket: the vertex and fragment program, the registers its constants go to, the vertex layout: what
 *             the draw list job (220) works from
 *
 * ONE ENTRY = ONE ITEM of a stream: an object drawn with one class and one material in one pass. It QUALIFIES when every constant
 * its programs read is made of its matrix, the view, its material or numbers of the object that stand still, when all textures
 * are the material's own, and when its distance conditions are one range round one centre. The object's own numbers (colours,
 * gloss, fade, variation) are rows of the registry's material. Whatever does not qualify stays with the old path, item by
 * item, and is counted by reason. */
#include "../../include/ps3emu/ps3_title.h"
#if !PS3_TITLE_INF2
#include "pc_city_core.h"
#include "../../include/ps3emu/pc_city_inf1.h"
#include "../../include/ps3emu/pc_stats.h"
#include "pc_city_cull.h"
#include "pc_city_rest.h"
#include "rsx_fp_decompiler.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <smmintrin.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#include "../../runtime/platform/win32_compat.h"        /* VirtualQuery */
#endif

extern uint8_t* vm_base;
extern uint8_t  g_vm_page_bitmap[65536 / 8];
extern uint32_t cellGcmResolveLocated(int local, uint32_t offset);

/* ---- guest memory: the page bitmap is a cache; a page nobody asked about yet is asked for once (as in pc_city_src.c) ---------- */
static int page_ask(uint32_t p)
{
    MEMORY_BASIC_INFORMATION mi;
    if (!vm_base || !VirtualQuery(vm_base + ((size_t)p << 16), &mi, sizeof mi) || mi.State != MEM_COMMIT || (mi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return 0;
    __atomic_fetch_or(&g_vm_page_bitmap[p >> 3], (uint8_t)(1u << (p & 7u)), __ATOMIC_RELEASE);
    return 1;
}
static int pages_ok(uint32_t ea, uint32_t n)
{
    if (ea < 0x10000u || !n || ea + (n - 1u) < ea) return 0;
    for (uint32_t p = ea >> 16, e = (ea + n - 1u) >> 16; p <= e; p++)
        if (!(__atomic_load_n(&g_vm_page_bitmap[p >> 3], __ATOMIC_RELAXED) >> (p & 7u) & 1u) && !page_ask(p)) return 0;
    return 1;
}
static const uint8_t* G(uint32_t ea, uint32_t n) { return pages_ok(ea, n) ? vm_base + ea : NULL; }
static inline uint32_t R32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
static inline uint16_t R16(const uint8_t* p) { uint16_t v; memcpy(&v, p, 2); return __builtin_bswap16(v); }
static inline int16_t  S16(const uint8_t* p) { return (int16_t)R16(p); }
static inline int32_t  S32(const uint8_t* p) { return (int32_t)R32(p); }
static inline float    RF(const uint8_t* p) { const uint32_t v = R32(p); float f; memcpy(&f, &v, 4); return f; }
static uint32_t g32(uint32_t ea) { const uint8_t* p = G(ea, 4); return p ? R32(p) : 0u; }
static inline int fin(float f) { return f >= -1e30f && f <= 1e30f; }    /* false for a NaN */
static uint64_t mix(uint64_t h, const void* d, size_t n)
{
    const uint8_t* p = (const uint8_t*)d;
    while (n >= 8) { uint64_t v; memcpy(&v, p, 8); h = (h ^ v) * 0x9E3779B97F4A7C15ull; h ^= h >> 32; p += 8; n -= 8; }
    if (n) { uint64_t v = 0; memcpy(&v, p, n); h = (h ^ v ^ (uint64_t)n << 56) * 0x9E3779B97F4A7C15ull; h ^= h >> 32; }
    return h;
}
static uint64_t now_us(void)
{
#ifdef _WIN32
    static LARGE_INTEGER f; LARGE_INTEGER t;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return (uint64_t)t.QuadPart / (uint64_t)f.QuadPart * 1000000ull + (uint64_t)t.QuadPart % (uint64_t)f.QuadPart * 1000000ull / (uint64_t)f.QuadPart;
#else
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000ull + (uint64_t)t.tv_nsec / 1000ull;
#endif
}
#define GROW(p, n, cap, first) ((n) < (cap) ? 1 : grow((void**)&(p), &(cap), sizeof *(p), first))
static int grow(void** p, uint32_t* cap, size_t each, uint32_t first)
{
    const uint32_t nc = *cap ? 2u * *cap : first;
    void* q = CITY_REALLOC(*p, nc * each);
    if (!q) return 0;
    *p = q; *cap = nc;
    return 1;
}

/* ---- why an item stays with the old path ------------------------------------------------------------------------------------ */
enum { R_NOTHING = 0, R_NOCLASS, R_PLACE, R_KIND, R_SPLIT, R_BARRIER, R_CAMERA, R_WALL, R_LIGHTS, R_EYE, R_SHEET, R_ANIM, R_CONST, R_TEXTURE, R_RECORD,
       R_PASSES, R_TWICE, R_MEMORYREAD, R_CHANGES, R_DISTANCE, R_LAYOUT, R_GEOMETRY, R_MATERIAL, R_ROOM, R_DEPTH, R_JOINT, R_COUNT };
static const char* const k_why[R_COUNT] = {
    "", "no class", "drawn at another place in the picture", "patched per object", "split", "barriers", "made anew for each camera", "a picture on a wall", "lights of its own",
    "the eye", "a sheet of the scene's", "moves its texture", "a constant without a source", "a texture of the frame's", "wants a record", "one shadow map only",
    "listed twice", "not readable", "keeps changing", "distances round several centres", "vertex layout", "geometry", "material block", "no room", "its depth is drawn apart, before it", "can move, on a joint of its own" };
static uint32_t s_why[CITY_PASS_COUNT][R_COUNT];        /* entries refused now, by pass and reason */
static uint32_t* sum_of(uint32_t why)                   /* the registry's five kinds */
{
    return why == R_DISTANCE ? &g_city_stats.refused_distance : why == R_LAYOUT || why == R_GEOMETRY ? &g_city_stats.refused_format :
           why == R_MATERIAL ? &g_city_stats.refused_material : why == R_ROOM ? &g_city_stats.refused_memory : &g_city_stats.refused_dynamic;
}

/* The reason by the item's name, for the walk's count of what stays with the old path (no lock: a word is one answer). One place
 * for each few names: the later one stays, so a few of thousands are not counted */
#define WHY_BITS 19
#define WHY_N (1u << WHY_BITS)                          /* eight times the parts of a district: few are lost to another one */
_Static_assert(R_COUNT <= PC_CITY1_CODES - PC_CITY1_WHY, "a code for every reason");
static uint64_t s_whyof[WHY_N];                          /* item << 32 | bucket << 8 | why. Asked for the statistics only */
static inline uint64_t* why_at(uint32_t item) { return &s_whyof[item * 0x9E3779B1u >> (32 - WHY_BITS)]; }
static void why_set(uint32_t item, uint32_t bucket, uint32_t why) { __atomic_store_n(why_at(item), (uint64_t)item << 32 | (bucket & 0xFFFFu) << 8 | why, __ATOMIC_RELAXED); }
static void why_clear(uint32_t item) { if (__atomic_load_n(why_at(item), __ATOMIC_RELAXED) >> 32 == item) __atomic_store_n(why_at(item), 0ull, __ATOMIC_RELAXED); }
uint32_t pc_city1_why(uint32_t item)
{
    const uint64_t v = __atomic_load_n(why_at(item), __ATOMIC_RELAXED);
    return v >> 32 == item && !(v & 0x80u) ? (uint32_t)v & 0xFFu : 0u;
}
uint32_t pc_city1_bucket(uint32_t item)
{
    const uint64_t v = __atomic_load_n(why_at(item), __ATOMIC_RELAXED);
    return v >> 32 == item ? (uint32_t)v >> 8 & 0xFFFFu : 0u;
}
const char* pc_city1_why_text(uint32_t why) { return why && why < R_COUNT ? k_why[why] : NULL; }
/* The classes the city has in another way than the plain one, for the counts. In the table above such an item stands with WAYS | its bits */
#define WAYS 0x80u
enum { BY_GLOW = 1, BY_STILL = 2, BY_CLOCK = 4, BY_SWAP = 8, BY_LIGHTS = 16 };
_Static_assert(R_COUNT < WAYS, "a reason is no way");
static const char* const k_by[PC_CITY1_WAYS] = { "behind group 3", "a texture or colour by the object's kind", "a texture that moves", "a texture the game swaps", "lights in its own space" };
const char* pc_city1_by_text(uint32_t way) { return way < PC_CITY1_WAYS ? k_by[way] : NULL; }
uint32_t pc_city1_by(uint32_t item)
{
    const uint64_t v = __atomic_load_n(why_at(item), __ATOMIC_RELAXED);
    return v >> 32 == item && (v & WAYS) ? (uint32_t)v & (WAYS - 1u) : 0u;
}
static uint32_t s_by[PC_CITY1_WAYS];                    /* items the city has by each of them now (the worker's) */
static int s_glow_place;
void pc_city1_glow_place(void) { s_glow_place = pc_city_part('g'); }

/* ---- a material class --------------------------------------------------------------------------------------------------------- */
#define MAXEL 6u
struct elem { uint8_t attr, stream, off, type, ncomp, fmt, dst; };
struct cls {
    uint32_t co, slot, bucket, why;
    uint32_t matsz, ntex, nrow, nel, stride[3], flags, group;       /* flags: +0x214; group: +0x324, when the picture draws it */
    struct { uint16_t at; uint8_t type, row; } mc[20]; uint32_t nmc;
    int32_t cell, fade, gloss, frame, colours;              /* the rows with the object's own numbers, -1 = none; cell: + its place in the block */
    uint32_t cellat;
    struct { uint8_t op, row; uint16_t at; } an[5]; uint32_t nan;       /* the other animations with rows here: which, the first row, its numbers' place in the block */
    uint32_t sized;                                         /* + 1: where the number of the first of three textures is that go by the object's size class; 0 = none */
    uint32_t swapat, by;                                    /* + 1: where it says which of the game's textures it takes; by: BY_* */
    float lit[8][4]; uint32_t nlit, litrow;                 /* the numbers written in the vertex program itself */
    struct elem el[MAXEL];
    struct city_shader s;
};
static const uint8_t k_fmtsize[9] = { 0, 8, 4, 8, 8, 12, 16, 4, 4 };
/* the material's animations by number: the bytes each takes in the block */
static const uint8_t k_animlen[11] = { 0x18, 0x20, 0xC, 0x18, 4, 8, 0xC, 0x10, 4, 0x20, 4 };

static int con_has(const struct city_shader* s, uint32_t slot) { for (uint32_t i = 0; i < s->ncon; i++) if (s->slot[i] == slot) return 1; return 0; }
static int con_add(struct city_shader* s, int slot, uint32_t kind, uint32_t row)
{
    if (slot < 0 || slot > 511) return 0;
    uint32_t i;
    for (i = 0; i < s->ncon; i++) if (s->slot[i] == slot) break;
    if (i == 64u) return 0;
    if (i == s->ncon) s->ncon++;
    s->slot[i] = (uint16_t)slot; s->con[i].kind = (uint8_t)kind; s->con[i].row = (uint8_t)row;
    return 1;
}
/* one more row of the material's, read from this register; -1 = no room */
static int32_t row_add(struct cls* c, int slot) { if (!con_add(&c->s, slot, CITY_C_MATERIAL, c->nrow)) return -1; return (int32_t)c->nrow++; }
static uint32_t fmt_of(uint32_t type, uint32_t n)
{
    switch (type) {
    case 1: return n >= 3 ? CITY_F_SNORM16X4 : 0;
    case 2: return n == 2 ? CITY_F_FLOAT32X2 : n == 3 ? CITY_F_FLOAT32X3 : n == 4 ? CITY_F_FLOAT32X4 : 0;
    case 3: return n == 2 ? CITY_F_FLOAT16X2 : n >= 3 ? CITY_F_FLOAT16X4 : 0;
    case 4: return n == 4 ? CITY_F_UNORM8X4 : 0;
    case 5: case 7: return n == 2 ? CITY_F_FLOAT32X2 : n == 3 ? CITY_F_FLOAT32X3 : n == 4 ? CITY_F_FLOAT32X4 : 0;     /* plain whole numbers */
    case 6: return CITY_F_CMP;
    }
    return 0;
}
static int s_vp[4];                                     /* what vp_covered stopped at: test, register, instruction, instructions */
/* The vertex program (header: +0 u16 instructions, +18 u16 where they start, +22 u16 its own numbers' count, +24 their registers, then
 * on the next 16 bytes their values). Its own numbers become rows of the material; 1 = every constant an instruction
 * reads has a source now (a constant taken by a computed index has none) */
static int vp_covered(struct cls* c, uint32_t ea)
{
    const uint8_t* h = G(ea, 64);
    if (!h) return s_vp[0] = 1, 0;
    const uint32_t n = R16(h), at = R16(h + 18), nl = R16(h + 22), va = (24u + 4u * nl + 15u) & ~15u;
    if (!n || n > 512u || nl > 8u || at < va + 16u * nl || at > 0x4000u || !(h = G(ea, at + 16u * n))) return s_vp[0] = 2, 0;
    c->nlit = nl; c->litrow = c->nrow;
    for (uint32_t i = 0; i < nl; i++) {
        const uint32_t reg = R32(h + 24 + 4 * i) & 0xFFFFu;
        for (int k = 0; k < 4; k++) c->lit[i][k] = RF(h + va + 16u * i + 4 * k);
        if (con_has(&c->s, reg) || row_add(c, (int)reg) < 0) return s_vp[0] = 3, 0;
    }
    for (uint32_t i = 0; i < n; i++) {
        s_vp[1] = (int)(R32(h + at + 16u * i + 4) >> 12 & 0x3FFu); s_vp[2] = (int)i; s_vp[3] = (int)n;
        const uint8_t* p = h + at + 16u * i;
        const uint32_t d1 = R32(p + 4), d2 = R32(p + 8), d3 = R32(p + 12);
        const int any = (d2 >> 23 & 3u) == 3u || (d2 >> 6 & 3u) == 3u || (d3 >> 21 & 3u) == 3u;       /* a source's kind: 3 = a constant */
        if (any && (d3 & 2u)) return s_vp[0] = 4, 0;
        if (any && !con_has(&c->s, d1 >> 12 & 0x3FFu)) {             /* nothing of the object's or the material's: its class sends it when it is begun (sun, eye, fog, ..) */
            struct city_shader* s = &c->s;
            if (s->pass != CITY_PASS_MAIN || s->nclass == CITY_CLASS_VROWS || !con_add(s, (int)(d1 >> 12 & 0x3FFu), CITY_C_CLASS, s->nclass)) return s_vp[0] = 5, 0;
            s->nclass++;
        }
        if (d3 & 1u) { s_vp[0] = 90; return i + 1u == n; }
    }
    return s_vp[0] = 6, 0;
}
/* once for each class whose animations write something: which they are, and whether the city has it (for the test's log) */
static void cls_say(const struct cls* c)
{
    static uint8_t said[CITY_PASS_COUNT][128];
    const uint8_t* C = G(c->co, 0x330);
    const uint32_t p = c->slot ? CITY_PASS_SHADOW : CITY_PASS_MAIN, na = C ? R32(C + 0x1E8) : 0u;
    if (!C || c->bucket >= 128u || said[p][c->bucket] || (!c->by && c->why != R_ANIM)) return;
    said[p][c->bucket] = 1;
    char b[64]; int at = 0; b[0] = 0;
    for (uint32_t i = 0; i < na && i < 5u; i++) at += snprintf(b + at, sizeof b - (size_t)at, " %u", R32(C + 0x1EC + 4 * i) & 255u);
    fprintf(stderr, "[city] %s class, bucket %u, group %u: animations%s; registers %d %d %d %d %d; %s%s", p ? "shadow maps'" : "picture's", c->bucket, R32(C + 0x324), na ? b : " none",
            S32(C + 0x1C8), S32(C + 0x1CC), S32(C + 0x1D0), S32(C + 0x1D4), S32(C + 0x1D8), c->why ? "refused: " : "taken by:", c->why ? k_why[c->why] : "");
    for (uint32_t k = 0; !c->why && k < PC_CITY1_WAYS; k++) if (c->by >> k & 1u) fprintf(stderr, " %s;", k_by[k]);
    fprintf(stderr, "\n");
}
static void why_const(const struct cls* c, const uint8_t* K, int test)
{
    static int said;
    if (said++ >= 40) return;
    fprintf(stderr, "[city] class %08X (slot %u, bucket %u, kind %08X) is refused, constant test %d; vertex program: test %d, register %d, instruction %d of %d; %u rows, %u registers, %u of the class\n",
            c->co, c->slot, c->bucket, (uint32_t)(K - vm_base), test, s_vp[0], s_vp[1], s_vp[2], s_vp[3], c->nrow, c->s.ncon, c->s.nclass);
}
/* Everything a class says (+0x80 .. is what the draw list job gets as its IN + 0x300 ..); why = the reason it stays with the old path */
static void cls_read(struct cls* c, uint32_t co_ea, uint32_t slot, uint32_t bucket)
{
    memset(c, 0, sizeof *c);
    c->co = co_ea; c->slot = slot; c->bucket = bucket; c->cell = c->fade = c->gloss = c->frame = c->colours = -1;
    c->why = R_NOCLASS;
    const uint8_t* C = G(co_ea, 0x330);
    const uint8_t* K = C ? G(R32(C + 8), 0x54) : NULL;
    if (!K) return;
    const uint32_t pass = slot ? CITY_PASS_SHADOW : CITY_PASS_MAIN;
    struct city_shader* s = &c->s;
    s->class_ea = co_ea; s->job_ea = pc_city1_class(slot, bucket); s->pass = pass; s->flags = 1u;     /* places are relative to the camera, in every pass */
#define NO(r) do { c->why = (r); return; } while (0)
#define NOC(k) do { why_const(c, K, k); NO(R_CONST); } while (0)      /* k: which of the tests below */
    c->group = R32(C + 0x324);
    /* The picture's classes are drawn in groups (+0x324, second number +0x328): group 1 is a depth pass before it, 2 the
     * picture itself, those behind it read or blend with what is there. Its second number 1 has a set-up of its own */
    /* class 57, the only one of group 11, is as solid as the picture's own and drawn behind them: the city's second mark is right there */
    const int late = pass == CITY_PASS_MAIN && R32(C + 0x324) == CITY1_LATE_GROUP && c->bucket == CITY1_LATE_CLASS;
    if (late) s->flags |= CITY_SHADER_LATE;
    /* group 3 is drawn right behind group 2 into the same picture and depths, with a third target for what glows: a mark of its own there */
    const int glow = pass == CITY_PASS_MAIN && s_glow_place && R32(C + 0x324) == CITY1_GLOW_GROUP && !R32(C + 0x328);
    if (glow) { s->flags |= CITY_SHADER_GLOW; c->by |= BY_GLOW; }
    const int elsewhere = pass == CITY_PASS_MAIN && !late && !glow && (R32(C + 0x324) != 2u || R32(C + 0x328) == 1u);     /* (said last: is it all that is in the way?) */
    if (C[0x85]) NO(R_KIND);
    if (C[0x88]) NO(R_SPLIT);
    if (C[0x87]) NO(R_BARRIER);
    if (C[0x1FC] || C[0x2C0]) NO(R_CAMERA);
    /* Its fragment constants are the class's, not the material's, and new for each camera: 0x25E418 empties +0x24 when the class is
     * begun, its method then puts a copy of the program with them there. They come with the city's place in the picture
     * (pc_city_game_inf1.c, frame_constants) */
    if (pass == CITY_PASS_MAIN) s->flags |= CITY_SHADER_CLASS_ROWS;
    if (R32(C + 0x30) << 1 | R32(C + 0x34) << 1 | R32(C + 0x38) << 1 | R32(C + 0x3C) << 1) NO(R_WALL);     /* its own shift of the depth */
    c->flags = R32(C + 0x214);
    c->ntex = R32(C + 0x1DC); c->matsz = (R32(C + 0x1E4) + 3u) & ~3u;
    if (c->ntex > 10u || c->matsz < 4u + 44u * c->ntex || c->matsz > 0x200u) NO(R_MATERIAL);
    /* its textures */
    const uint32_t ntu = R32(C + 0xDC);
    uint32_t units = 0;
    if (ntu > 10u) NO(R_TEXTURE);
    for (uint32_t i = 0; i < ntu; i++) {
        const uint32_t u = R32(C + 0x8C + 8 * i), t = R32(C + 0x90 + 8 * i);
        if (u > 15u || t >= c->ntex) NO(R_TEXTURE);
        units |= 1u << u;
    }
    /* what the job works out per object. The plain kind (+0x84) sends the matrix and the lights, nothing else */
    const int plain = C[0x84] != 0;
    static const struct { uint16_t at; uint8_t kind, rows, plain; } M[3] = {
        { 0x218, CITY_C_WORLD, 4, 0 }, { 0x21C, CITY_C_MVP, 4, 1 }, { 0x220, CITY_C_INVTRANS, 3, 0 } };
    for (int k = 0; k < 3; k++) {
        const int32_t reg = S32(C + M[k].at);
        if (reg < 0 || (plain && !M[k].plain)) continue;
        for (uint32_t r = 0; r < M[k].rows; r++) if (!con_add(s, reg + (int)r, M[k].kind, r)) NOC(1);
    }
    if (S32(C + 0x230) >= 0) {                              /* the picture's three light directions in the object's own space: by its matrix, in the program */
        if (pass != CITY_PASS_MAIN || !pc_city_part('l')) NO(R_LIGHTS);
        for (int r = 0; r < 3; r++) if (con_has(s, R32(C + 0x230) + (uint32_t)r) || !con_add(s, S32(C + 0x230) + r, CITY_C_LIGHT, (uint32_t)r)) NOC(12);
        c->by |= BY_LIGHTS;
    }
    if (!plain) {
        if (S32(C + 0x22C) >= 0) NO(R_EYE);
        if (S32(C + 0x23C) >= 0) NO(R_SHEET);
        if (S32(C + 0x228) >= 0 && (c->fade = row_add(c, S32(C + 0x228))) < 0) NOC(2);
        if (S32(C + 0x238) >= 0 && (c->gloss = row_add(c, S32(C + 0x238))) < 0) NOC(3);
        if (S32(C + 0x24C) >= 0 && (c->frame = row_add(c, S32(C + 0x24C))) < 0) NOC(4);
        if (S32(C + 0x234) >= 0) {
            c->colours = (int32_t)c->nrow;
            for (int r = 0; r < 3; r++) if (row_add(c, S32(C + 0x234) + r) < 0) NOC(5);
        }
    }
    /* the material's constants: {type, register, place in words}; types above 5 are the fragment program's, which only the
     * kind that is patched per object has */
    const uint32_t nc = R32(C + 0x1C4), base = 4u + 44u * c->ntex;
    if (nc > 19u) NOC(6);
    for (uint32_t i = 0; i < nc; i++) {
        const uint8_t* e = C + 0xE0 + 12 * i;
        const uint32_t type = R32(e), at = base + 4u * R32(e + 8);
        static const uint8_t len[6] = { 1, 2, 3, 4, 4, 9 };
        if (type > 5u) NO(R_KIND);
        if (R32(e + 8) > 256u || at + 4u * len[type] > c->matsz) NO(R_MATERIAL);
        c->mc[c->nmc].at = (uint16_t)at; c->mc[c->nmc].type = (uint8_t)type; c->mc[c->nmc++].row = (uint8_t)c->nrow;
        for (uint32_t r = 0; r < (type == 4u ? 2u : type == 5u ? 3u : 1u); r++) if (row_add(c, S32(e + 4) + (int)r) < 0) NOC(7);
    }
    /* the material's animations (job 220, set_animations); one that writes nothing is none. What goes by the object alone stands still: a
     * sheet's cell for its variation (5; 9 with the cell's size), the thing's colours weighted (6), textures for its size class (10).
     * What goes by the clock is worked out in the vertex program from the material's numbers (0 to 3, 7, 8). 4 is a texture of the game's: it
     * is learned with the material, and pc_city_game_inf1.c watches whether it is still the same one */
    const int moves = pass == CITY_PASS_MAIN && pc_city_part('a');
    const uint32_t na = R32(C + 0x1E8);
    uint32_t at = base + 4u * R32(C + 0x1E0);
    if ((int32_t)na > 5 || at > c->matsz) NO(R_ANIM);
    const int32_t A = S32(C + 0x1C8), B = S32(C + 0x1CC), F = S32(C + 0x1D0), L = S32(C + 0x1D4), D = S32(C + 0x1D8);
    for (uint32_t i = 0; (int32_t)i < (int32_t)na; i++) {
        const uint32_t op = R32(C + 0x1EC + 4 * i);
        if (op > 10u) NO(R_ANIM);
        if (at + k_animlen[op] > c->matsz) NO(R_MATERIAL);
        const int32_t to = op <= 3u || op == 7u || op == 10u ? A : op == 4u ? B : op == 5u || op == 9u ? F : op == 6u ? L : D;       /* where it writes */
        const uint32_t from = at;
        at += k_animlen[op];
        if (op <= 3u ? to == -1 : to < 0) continue;
        if (op == 5u) { if (c->cell >= 0 || (c->cell = row_add(c, F)) < 0) NOC(8); c->cellat = from; continue; }
        if (!moves || to < 0) NO(R_ANIM);
        if (op == 4u) {
            if (B > 15 || c->swapat || (units >> B & 1u)) NO(R_ANIM);
            units |= 1u << B; c->swapat = from + 1u; s->flags |= CITY_SHADER_SWAPS; c->by |= BY_SWAP;
            continue;
        }
        if (op == 10u) {
            if (A > 15 || B < 0 || B > 15 || D < 0 || D > 15 || c->sized) NO(R_ANIM);
            const uint32_t three = 1u << A | 1u << B | 1u << D;
            if (units & three) NO(R_ANIM);
            units |= three; c->sized = from + 1u; c->by |= BY_STILL;
            continue;
        }
        if (op <= 3u || op == 7u) s->flags |= CITY_SHADER_SLIDES;
        /* registers: nothing else may write them */
        const int two = op == 3u;
        if (con_has(s, (uint32_t)to) || (two && con_has(s, (uint32_t)to + 1u)) || (op == 9u && D >= 0 && (D == F || con_has(s, (uint32_t)D)))) NO(R_ANIM);
        const uint32_t row = c->nrow;
        int ok = 1;
        switch (op) {
        case 0: case 1: case 2: ok = con_add(s, to, CITY_C_SCROLL, row); c->nrow += 2u; break;
        case 3: ok = con_add(s, to, CITY_C_SWING, row) && con_add(s, to + 1, CITY_C_SWING2, row); c->nrow += 2u; break;
        case 6: ok = row_add(c, to) >= 0; break;
        case 7: ok = con_add(s, to, CITY_C_PLAY, row); c->nrow++; break;
        case 8: ok = con_add(s, to, CITY_C_TINT, row); c->nrow++; break;
        case 9: ok = row_add(c, to) >= 0 && (D < 0 || row_add(c, D) >= 0); if (D < 0) c->nrow++; break;       /* (the second row is there either way) */
        }
        if (!ok) NOC(8);
        c->an[c->nan].op = (uint8_t)op; c->an[c->nan].row = (uint8_t)row; c->an[c->nan++].at = (uint16_t)from;       /* (na <= 5) */
        c->by |= op == 6u || op == 9u ? BY_STILL : BY_CLOCK;
    }
    /* the view's matrix alone (material_begin sends it, for programs that place their vertices themselves) */
    if (S32(C + 0x304) >= 0 && R32(C + 0x2B4))
        for (uint32_t r = 0; r < 4; r++) if (!con_has(s, R32(C + 0x304) + r) && !con_add(s, S32(C + 0x304) + (int)r, CITY_C_VIEWPROJ, r)) NOC(9);
    /* nothing else may reach the programs: every constant and texture they read has its source here */
    const uint8_t* v = G(R32(C + 0x14), 0x14);          /* (a record; +0x10: how far behind it the program lies) */
    if (!v || !R32(v + 0x10) || !vp_covered(c, R32(C + 0x14) + R32(v + 0x10))) NOC(10);
    if (c->nrow > 60u) NOC(11);
    if ((s->nclass = city_vrows_of(s).all) > CITY_CLASS_VROWS) NOC(13);        /* (with the lights and the clock behind its own) */
    s->nconst_rows = c->nrow;
    const uint8_t* f = G(R32(C + 0x1C), 0x14);
    const uint32_t fat = f ? R32(f + 0x10) : 0u, fsz = f ? R32(f) : 0u;
    const uint8_t* fp = f && fsz >= 16u && fsz <= 0x4000u && fat < 0x10000u ? G(R32(C + 0x1C) + fat, fsz) : NULL;
    if (!fp || (rsx_fp_texture_units(fp, fsz) & ~units)) NO(R_TEXTURE);
    /* the vertex layout: {attributes, 6 numbers, 6 streams, 6 offsets}; how each is packed is with the class's kind:
     * {u16 attribute, u8 stride, u8 components << 4 | type} */
    c->why = R_LAYOUT;
    const uint8_t* L6 = C + 0x200; const uint32_t nk = R32(K + 0x50);
    const uint8_t* k = nk && nk <= 16u ? G(R32(K + 0x4C), 4u * nk) : NULL;
    if (!k || !L6[0] || L6[0] > MAXEL || nk != L6[0]) return;
    for (uint32_t i = 0; i < L6[0]; i++) {
        struct elem x; memset(&x, 0, sizeof x);
        x.attr = L6[1 + i]; x.stream = L6[7 + i]; x.off = L6[13 + i];
        uint32_t q;
        for (q = 0; q < nk; q++) if (R16(k + 4 * q) == x.attr) break;
        if (q == nk || x.attr > 15u || x.stream > 2u) return;
        const uint32_t st = k[4 * q + 2]; x.type = k[4 * q + 3] & 15u; x.ncomp = k[4 * q + 3] >> 4;
        if (!st || (c->stride[x.stream] && c->stride[x.stream] != st)) return;
        c->stride[x.stream] = st;
        if (!(x.fmt = (uint8_t)fmt_of(x.type, x.ncomp))) return;
        for (uint32_t w = 0; w < c->nel; w++) if (c->el[w].attr == x.attr) return;
        if (x.attr == 0) {                                  /* the position goes first; its w is 1 */
            if (x.ncomp != 3u || (x.type != 1u && x.type != 2u && x.type != 3u && x.type != 5u)) return;
            memmove(c->el + 1, c->el, c->nel * sizeof c->el[0]); c->el[0] = x; c->nel++;
        } else c->el[c->nel++] = x;
    }
    if (c->el[0].attr != 0) return;
    c->why = elsewhere ? R_PLACE : R_NOTHING;
#undef NO
}

/* ---- PC geometry ---------------------------------------------------------------------------------------------------------------- */
struct vfmt { struct elem el[MAXEL]; uint32_t n, stride, srcstride[3], layout; };
struct geom {
    uint64_t key, voff, ioff, ticket[2];
    uint32_t refs, next, vbytes, ibytes, nvert, nidx, posfmt;       /* posfmt: CITY_F_* the positions went up as */
    float mn[3], mx[3];
    uint8_t up;                                                     /* 1 = written, waiting for the ticket; 2 = drawable */
};
struct meshrec { uint64_t key; struct city_mesh m; uint32_t refs, next, id, geom; };

static float h2f(uint16_t h)
{
    const uint32_t s = (uint32_t)(h & 0x8000u) << 16, e = h >> 10 & 31u, m = h & 1023u;
    uint32_t v;
    if (e == 31u) v = s | 0x7F800000u | m << 13;
    else if (e) v = s | (e + 112u) << 23 | m << 13;
    else { const float f = (float)m * 5.9604644775390625e-8f; memcpy(&v, &f, 4); v |= s; }
    float f; memcpy(&f, &v, 4); return f;
}
/* one attribute of n vertices into its place in the PC vertex: the same values the old path decodes, host-endian */
static void conv(uint8_t* d, uint32_t ds, const uint8_t* s, uint32_t ss, uint32_t n, uint32_t type, uint32_t nc, uint32_t fmt)
{
    const __m128i sw16 = _mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, -1, -1, -1, -1, -1, -1, -1, -1);
    for (uint32_t i = 0; i < n; i++, d += ds, s += ss) switch (type) {
    case 1: case 3: {
        uint8_t t[8] = { 0 };
        memcpy(t, s, 2u * nc);
        const __m128i v = _mm_shuffle_epi8(_mm_loadl_epi64((const __m128i*)t), sw16);
        uint16_t h[4]; _mm_storel_epi64((__m128i*)h, v);
        if (nc < 4u) h[3] = type == 1 ? 32767u : 0x3C00u;       /* w = 1 */
        memcpy(d, h, fmt == CITY_F_FLOAT16X2 ? 4u : 8u);
        break; }
    case 2: for (uint32_t k = 0; k < nc; k++) { const uint32_t v = R32(s + 4 * k); memcpy(d + 4 * k, &v, 4); } break;
    case 4: memcpy(d, s, 4); break;
    case 5: for (uint32_t k = 0; k < nc; k++) { const float f = (float)S16(s + 2 * k); memcpy(d + 4 * k, &f, 4); } break;
    case 6: { const uint32_t v = R32(s); memcpy(d, &v, 4); break; }
    case 7: for (uint32_t k = 0; k < nc; k++) { const float f = (float)s[k]; memcpy(d + 4 * k, &f, 4); } break;
    }
}
static uint32_t elem_bytes(uint32_t type, uint32_t nc) { return type == 2u ? 4u * nc : type == 1u || type == 3u || type == 5u ? 2u * nc : type == 7u ? nc : 4u; }
static float pos_one(const uint8_t* s, uint32_t type, int k) { return type == 2u ? RF(s + 4 * k) : type == 3u ? h2f(R16(s + 2 * k)) : type == 5u ? (float)S16(s + 2 * k) : (float)S16(s + 2 * k) / 32767.0f; }
/* positions: the box, and whether one is outside what a 16-bit PC format decodes to (-32768: they go up as floats then) */
static int positions(const uint8_t* s, uint32_t st, uint32_t n, uint32_t type, float mn[3], float mx[3], int* wide)
{
    for (int k = 0; k < 3; k++) { mn[k] = 1e30f; mx[k] = -1e30f; }
    *wide = type == 5u;
    for (uint32_t i = 0; i < n; i++, s += st) for (int k = 0; k < 3; k++) {
        const float f = pos_one(s, type, k);
        if (!fin(f)) return 0;
        if (type == 1u && S16(s + 2 * k) == -32768) *wide = 1;
        if (f < mn[k]) mn[k] = f;
        if (f > mx[k]) mx[k] = f;
    }
    for (int k = 0; k < 3; k++) {                       /* outward: a decode or a multiply-add may round either way */
        const float e = 1e-6f * (fabsf(mn[k]) > fabsf(mx[k]) ? fabsf(mn[k]) : fabsf(mx[k])) + 1e-7f;
        mn[k] -= e; mx[k] += e;
    }
    return 1;
}

/* ---- sources --------------------------------------------------------------------------------------------------------------------- */
struct cond { uint32_t up; uint8_t far_, band, both; float c[3]; };     /* one distance condition; both: the switch has both sides */
struct span { float near_, far_, c[3]; uint8_t centre, never; };        /* centre: c holds one (else the box's own) */
/* the work made by streaming, not by what is seen: 0 in a frame in which nothing is loaded */
static uint64_t* st_of(int k)
{
    static uint64_t* s[3];
    if (!s[0]) {
        s[1] = pc_stat_slot("City", "items read", "items of the things below, read by the worker", PC_STAT_COUNT);
        s[2] = pc_stat_slot("City", "items read again", "the game changed something of them after they were read", PC_STAT_COUNT);
        s[0] = pc_stat_slot("City", "things read", "static things the game linked into the scene, read once each by the worker", PC_STAT_COUNT);
    }
    return s[k];
}
enum { E_NEW = 0, E_WAIT, E_LIVE, E_OUT };
struct ent {
    uint32_t key, obj, mat;                             /* the registry's name for it (pc_city1_item), the object, its material block */
    uint8_t  pass, bucket, state, why, strikes, first;  /* first: why it is refused whatever its memory says (0 = nothing) */
    uint8_t  by;                                        /* the ways (BY_*) it is counted under */
    struct span sp;
    uint64_t hash;                                      /* what the guard compares */
    uint32_t inst, mesh, rmat;                          /* registry ids (inst + 1); mesh: index in W.m */
    struct city_instance pend;
};
struct src {
    uint32_t ea, next, nent, block, wait_until, cursor, sweep;      /* block: the instance block */
    uint32_t sw[4];                                     /* the switches its streams ask */
    volatile int gone, touched;
    uint8_t joints;                                     /* 1: some of its joints are in J */
    uint8_t phase;                                      /* 0 = to be read, 1 = its entries are being registered, 2 = in place */
    struct ent* e;
};
#define SH_N 8192u
#define MAX_SRC 65536u
#define GH_N 16384u
#define BUCKETS 122u                                    /* classes of a slot (0x259D50: table + 0x3C + 4 * (122 slot + bucket)) */
static city_lock s_sl;                                  /* the table */
static int s_work;                                      /* something was attached, touched or detached */
static city_rest s_rest;                                /* the worker's sleep: woken by whoever hands something in */
static uint32_t s_sw[4];                                /* the scene's switches: bit k is bit k % 32 of word k / 32 */
static struct {
    struct src* s; uint32_t n, free, h[SH_N];
    uint32_t* zombie; uint32_t nz, capz;                /* detached: what they held is given back by the worker */
} T;
/* Joints that things of the city hang parts on besides their own: a parked car's doors and wheels. The main thread compares them
 * once a picture (pc_city_src_joints). One that moves while its thing stands still is remembered: its parts stay with the old path */
#define JOINTS_EACH 64u
struct joint { uint32_t ea, thing, own; uint8_t place[16], was[64]; };   /* own, place: the thing's own joint and where that was */
static struct { city_lock l; struct joint* j; uint32_t n, cap; } J;
static uint32_t s_alone[4096];                          /* joints that moved alone */
static inline uint32_t* alone_at(uint32_t ea) { return &s_alone[(ea >> 4) * 0x9E3779B1u >> 20]; }
static void joints_out(uint32_t thing)
{
    city_lock_take(&J.l);
    for (uint32_t i = J.n; i--;) if (J.j[i].thing == thing) J.j[i] = J.j[--J.n];
    city_lock_give(&J.l);
}
static int s_bytes, s_bytes_go;                         /* the game's memory was written over on purpose (pc_city_src_bytes) */
/* the worker's own */
static struct {
    struct pc_city_memory mem; int have_mem;
    struct city_alloc va, ia;
    struct geom* g; uint32_t ng, capg, gfree, gh[GH_N];
    struct meshrec* m; uint32_t nm, capm, mfree, mh[GH_N];
    struct { uint32_t geom, frame, dels; } *dead; uint32_t nd, capd;
    struct cls* cls[2][BUCKETS];
    uint8_t* tmp; uint32_t captmp;
    struct cond* cond; uint32_t ncond, capcond;
    struct { uint32_t ea, size, lod, cond; } *st; uint32_t nst, capst;
    uint32_t sw_now[4], sw_asked[4];
    struct ent* it; uint32_t nit, capit;                /* the items of the source being read */
    uint32_t* ord; uint32_t capord;
    struct src* at;                                     /* the source being read */
    float band[7]; int have_band;
    uint32_t cur, gsweep, pending; uint64_t backoff, guard_at;
} W;

void pc_city_set_memory(const struct pc_city_memory* m)
{
    if (!m || W.have_mem) return;
    if (!city_alloc_init(&W.va, m->vertex_bytes) || !city_alloc_init(&W.ia, m->index_bytes)) return;
    W.mem = *m;
    g_city_stats.budget_bytes = m->vertex_bytes + m->index_bytes;
    __atomic_store_n(&W.have_mem, 1, __ATOMIC_RELEASE);
}
/* the class of a bucket in a pass, read when it is first met and again when the game has another one there */
static struct cls* cls_get(uint32_t pass, uint32_t bucket)
{
    if (bucket >= BUCKETS) return NULL;
    const uint32_t slot = pass == CITY_PASS_SHADOW ? 2u : 0u, co = g32(PC_CITY1_CLASSES + 0x3Cu + 4u * (122u * slot + bucket));
    struct cls** p = &W.cls[pass][bucket];
    if (!co) return NULL;
    if (*p && (*p)->co == co && (*p)->why != R_NOCLASS) return *p;
    if (!*p && !(*p = (struct cls*)malloc(sizeof **p))) return NULL;
    cls_read(*p, co, slot, bucket);
    cls_say(*p);
    return *p;
}

static void geom_unlink(uint32_t i)
{
    struct geom* g = &W.g[i];
    for (uint32_t* q = &W.gh[g->key & (GH_N - 1)]; *q; q = &W.g[*q].next) if (*q == i) { *q = g->next; g->next = 0; break; }
}
static void geom_unref(uint32_t i)
{
    if (--W.g[i].refs) return;
    geom_unlink(i);
    if (GROW(W.dead, W.nd, W.capd, 1024)) { W.dead[W.nd].geom = i; W.dead[W.nd].dels = city_mesh_dels(); W.dead[W.nd++].frame = city_frame_now(); }
}
static int geom_ready(struct geom* g)
{
    if (g->up == 1 && W.mem.done(W.mem.user, g->ticket[0]) && W.mem.done(W.mem.user, g->ticket[1])) g->up = 2;
    return g->up == 2;
}
static void geoms_free(void)
{
    uint32_t w = 0; const uint32_t f = city_frame_now();
    for (uint32_t k = 0; k < W.nd; k++) {
        struct geom* g = &W.g[W.dead[k].geom];
        /* a frame may still draw it, or its copy is not made yet: another one to the same place would be in the same command */
        if (f - W.dead[k].frame < CITY_RETIRE || !city_mesh_free(W.dead[k].dels) || !geom_ready(g)) { W.dead[w++] = W.dead[k]; continue; }
        city_alloc_free(&W.va, g->voff, g->vbytes); city_alloc_free(&W.ia, g->ioff, g->ibytes);
        g->next = W.gfree; W.gfree = W.dead[k].geom;
    }
    W.nd = w;
    g_city_stats.vertex_bytes = W.va.used; g_city_stats.index_bytes = W.ia.used;
}
/* the source being read has left: its memory may be another's already, nothing read of it counts any more */
static int src_left(void) { return W.at && __atomic_load_n(&W.at->gone, __ATOMIC_SEQ_CST); }

/* The PC side of a geometry record in one vertex format: found, or converted and handed to the memory. 0 = *why says why;
 * *why 0 = later; 0x100 | format = ask again with the positions in this one */
static uint32_t geom_get(const uint8_t* rec, const struct vfmt* F, uint32_t* why)
{
    const uint32_t ni = 3u * R16(rec + 4), ix = R32(rec + 0x50);
    *why = R_GEOMETRY;
    if (!ni) return 0;
    uint32_t used = 0;
    for (uint32_t k = 0; k < F->n; k++) used |= 1u << F->el[k].stream;
    uint64_t key = mix(0x1234567u, F, sizeof *F);
    const uint32_t hk[6] = { used & 1u ? R32(rec + 0x38) : 0u, used & 2u ? R32(rec + 0x40) : 0u, used & 4u ? R32(rec + 0x48) : 0u, ix, ni, 0 };
    key = mix(key, hk, sizeof hk);
    for (uint32_t i = W.gh[key & (GH_N - 1)]; i; i = W.g[i].next) if (W.g[i].key == key) { W.g[i].refs++; return i; }

    struct geom g; memset(&g, 0, sizeof g);
    const uint8_t* is = G(cellGcmResolveLocated(!(ix >> 31), ix & 0x7FFFFFFFu), 2u * ni);
    if (!is) return 0;
    uint32_t top = 0;                                           /* the vertices' count is nowhere: the highest index has it */
    for (uint32_t i = 0; i < ni; i++) { const uint32_t v = R16(is + 2 * i); if (v > top) top = v; }
    const uint32_t nv = top + 1u;
    const uint8_t* src[3] = { NULL, NULL, NULL };
    for (uint32_t s = 0; s < 3; s++) if (used >> s & 1u) {
        const uint32_t o = R32(rec + 0x38 + 8 * s);
        uint32_t last = 0;                                      /* the last vertex ends with its last attribute */
        for (uint32_t k = 0; k < F->n; k++) if (F->el[k].stream == s) { const uint32_t e = F->el[k].off + elem_bytes(F->el[k].type, F->el[k].ncomp); if (e > last) last = e; }
        if (!o || !(src[s] = G(cellGcmResolveLocated(!(o >> 31), o & 0x7FFFFFFFu), top * F->srcstride[s] + last))) return 0;
    }
    const struct elem* P = &F->el[0];
    int wide;
    if (!positions(src[P->stream] + P->off, F->srcstride[P->stream], nv, P->type, g.mn, g.mx, &wide)) return 0;
    const uint32_t pfmt = P->type == 2u || wide ? CITY_F_FLOAT32X3 : P->type == 3u ? CITY_F_FLOAT16X4 : CITY_F_SNORM16X4;
    if (pfmt != P->fmt) { *why = 0x100u | pfmt; return 0; }
    g.key = key; g.refs = 1; g.nvert = nv; g.nidx = ni; g.posfmt = pfmt;
    g.vbytes = nv * F->stride; g.ibytes = (2u * ni + 3u) & ~3u;
    *why = R_ROOM;
    if (W.captmp < g.vbytes + g.ibytes) { free(W.tmp); W.captmp = 0; W.tmp = (uint8_t*)malloc(g.vbytes + g.ibytes + 65536u); if (!W.tmp) return 0; W.captmp = g.vbytes + g.ibytes + 65536u; }
    memset(W.tmp, 0, g.vbytes);
    for (uint32_t k = 0; k < F->n; k++) {
        const struct elem* e = &F->el[k];
        const uint8_t* s = src[e->stream] + e->off; const uint32_t st = F->srcstride[e->stream];
        if (k == 0 && wide) { for (uint32_t i = 0; i < nv; i++) for (int c = 0; c < 3; c++) { const float f = pos_one(s + i * st, e->type, c); memcpy(W.tmp + i * F->stride + 4 * c, &f, 4); } continue; }
        conv(W.tmp + e->dst, F->stride, s, st, nv, e->type, e->ncomp, e->fmt);
    }
    uint16_t* id = (uint16_t*)(W.tmp + g.vbytes);
    for (uint32_t i = 0; i < ni; i++) { id[i] = R16(is + 2 * i); if (id[i] > top) { *why = 0; return 0; } }      /* (written while it was read) */
    if (ni & 1u) id[ni] = 0;
    if (src_left()) { *why = 0; return 0; }                     /* (others would find it by its key) */
    if (!W.gfree && !GROW(W.g, W.ng + 1u, W.capg, 4096)) return 0;
    g.voff = city_alloc_take(&W.va, g.vbytes, F->stride);
    if (g.voff == ~0ull) return 0;
    g.ioff = city_alloc_take(&W.ia, g.ibytes, 4);
    if (g.ioff == ~0ull) { city_alloc_free(&W.va, g.voff, g.vbytes); return 0; }
    const int half = W.mem.write(W.mem.user, 0, g.voff, W.tmp, g.vbytes, &g.ticket[0]);
    const int up = half && W.mem.write(W.mem.user, 1, g.ioff, id, g.ibytes, &g.ticket[1]);
    if (!up) {
        city_alloc_free(&W.ia, g.ioff, g.ibytes);
        if (!half) city_alloc_free(&W.va, g.voff, g.vbytes);
        *why = 0; W.backoff = now_us() + 2000u;                 /* the upload is busy: this entry again in a moment */
        /* its vertices are on their way already: their place goes back with the dead (no memory for that: it is lost) */
        if (!half || !GROW(W.dead, W.nd, W.capd, 1024)) return 0;
        g.refs = 0; g.ibytes = 0; g.ticket[1] = g.ticket[0];
    }
    g.up = 1;
    uint32_t i = W.gfree;
    if (i) W.gfree = W.g[i].next; else { if (!W.ng) W.ng = 1; i = W.ng++; }
    if (!up) {
        W.g[i] = g; W.dead[W.nd].geom = i; W.dead[W.nd].dels = city_mesh_dels(); W.dead[W.nd++].frame = city_frame_now();
        return 0;
    }
    g_city_stats.geoms_new++;
    g.next = W.gh[key & (GH_N - 1)]; W.g[i] = g; W.gh[key & (GH_N - 1)] = i;
    g_city_stats.vertex_bytes = W.va.used; g_city_stats.index_bytes = W.ia.used;
    return i;
}
/* a mesh record; equal ones are one (takes over the caller's reference on the geometry) */
static uint32_t mesh_get(const struct city_mesh* m, uint32_t geom)
{
    const uint64_t key = mix(geom, m, sizeof *m);
    for (uint32_t i = W.mh[key & (GH_N - 1)]; i; i = W.m[i].next)
        if (W.m[i].key == key && !memcmp(&W.m[i].m, m, sizeof *m)) { W.m[i].refs++; geom_unref(geom); return i; }
    if (!W.mfree && !GROW(W.m, W.nm + 1u, W.capm, 8192)) return 0;
    const uint32_t id = city_mesh_add(m);
    if (id == PC_CITY_NONE) return 0;
    uint32_t i = W.mfree;
    if (i) W.mfree = W.m[i].next; else { if (!W.nm) W.nm = 1; i = W.nm++; }
    W.m[i] = (struct meshrec){ key, *m, 1, W.mh[key & (GH_N - 1)], id, geom };
    W.mh[key & (GH_N - 1)] = i;
    return i;
}
/* No memory to hand in a removal: nobody will know when the mesh's last frame is over. It keeps its place for good, and its
 * shape is not found any more by its address, where something else will stand */
static void mesh_lost(uint32_t i) { geom_unlink(W.m[i].geom); }
static void mesh_unref(uint32_t i)
{
    struct meshrec* r = &W.m[i];
    if (!i || --r->refs) return;
    for (uint32_t* q = &W.mh[r->key & (GH_N - 1)]; *q; q = &W.m[*q].next) if (*q == i) { *q = r->next; break; }
    if (!city_mesh_del(r->id)) { mesh_lost(i); return; }
    geom_unref(r->geom);
    r->next = W.mfree; W.mfree = i;
}
static void ent_drop(struct ent* e)                     /* what an entry holds (its instance first) */
{
    if (e->by) { for (int k = 0; k < PC_CITY1_WAYS; k++) s_by[k] -= e->by >> k & 1u; why_clear(e->key); e->by = 0; }
    if (e->state == E_OUT && e->why) { __atomic_fetch_sub(&s_why[e->pass][e->why], 1u, __ATOMIC_RELAXED); why_clear(e->key); e->why = 0; }
    const int ok = !e->inst || city_inst_del(e->inst - 1u);
    if (e->mesh) { if (ok) mesh_unref(e->mesh); else mesh_lost(e->mesh); }
    if (e->rmat && ok) city_mat_unref(e->rmat - 1u);
    e->inst = e->mesh = e->rmat = 0;
}
static void refuse(struct ent* e, uint32_t why)
{
    e->state = E_OUT; e->why = (uint8_t)why;
    city_count(sum_of(why), 1);
    __atomic_fetch_add(&s_why[e->pass][why], 1u, __ATOMIC_RELAXED);
    why_set(e->key, e->bucket, why);
}

/* ---- reading a thing: its streams into one distance range per item ---------------------------------------------------------------- */
static int bands(void)
{
    if (W.have_band) return 1;
    const uint8_t* t = G(PC_CITY1_RADII, 28);           /* {400, 750, 1500, 3500, 6000, 12000, 1000000}; 0x251490 scales them by the camera's factor */
    if (!t) return 0;
    for (int b = 0; b < 7; b++) { W.band[b] = RF(t + 4 * b); if (!(W.band[b] > 0.0f)) return 0; }
    W.have_band = 1;
    return 1;
}
static float dist3(const float* a, const float* b) { const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2]; return sqrtf(x * x + y * y + z * z); }
/* The chain of conditions above an item as one range round one centre (as pc_city_src.c): the centre is that of the outermost
 * switch with both sides, else the innermost condition's; when that leaves a condition over, any other centre of the chain
 * whose range implies the rest. A condition round another centre is either implied by the rest, near enough to be the same (the
 * game rounds inner centres to 4 units), or the item is refused. */
static int reduce_round(uint32_t ci, const struct cond* a, struct span* s)   /* 1: done, 0: a condition is left over */
{
    float n = 0.0f, f = 3.4e38f;
    int never = 0;
    for (int step = 0; step < 2; step++) for (uint32_t i = ci; i; i = W.cond[i].up) {
        const struct cond* k = &W.cond[i];
        const float r = W.band[k->band], d = dist3(k->c, a->c);
        const int same = d <= (r * 0.02f > 8.0f ? r * 0.02f : 8.0f);
        if (r > 9e5f) { if (k->far_) never = 1; continue; }     /* (the last band has no end: the world is not that large) */
        if (step == 0) { if (same) { if (k->far_) { if (r > n) n = r; } else if (r < f) f = r; } continue; }
        if (same) continue;
        if (k->far_ ? r >= f + d : n >= r + d) never = 1;       /* the two exclude each other */
        else if (!(k->far_ ? n >= r + d : r >= f + d)) return 0;
    }
    s->near_ = n; s->far_ = f;
    memcpy(s->c, a->c, sizeof s->c);
    s->never = never || !(n < f);
    return 1;
}
static int reduce(uint32_t ci, struct span* s)          /* 0 = not one range */
{
    memset(s, 0, sizeof *s);
    s->far_ = 3.4e38f;
    if (!ci) return 1;                                  /* none: always; the centre is the box's */
    const struct cond* a = &W.cond[ci];
    for (uint32_t i = ci; i; i = W.cond[i].up) if (W.cond[i].both) a = &W.cond[i];
    s->centre = 1;
    if (reduce_round(ci, a, s)) return 1;
    for (uint32_t i = ci; i; i = W.cond[i].up) if (reduce_round(ci, &W.cond[i], s)) return 1;
    return 0;
}
static uint32_t cond_new(uint32_t up, int far_, uint32_t band, int both, const float c[3], const float X[4][3])
{
    if (!W.ncond) W.ncond = 1;
    if (!GROW(W.cond, W.ncond, W.capcond, 4096)) return PC_CITY_NONE;
    struct cond* k = &W.cond[W.ncond];
    k->up = up; k->far_ = (uint8_t)far_; k->band = (uint8_t)band; k->both = (uint8_t)both;
    for (int i = 0; i < 3; i++) { k->c[i] = X[0][i] * c[0] + X[1][i] * c[1] + X[2][i] * c[2] + X[3][i]; if (!fin(k->c[i])) return PC_CITY_NONE; }
    return W.ncond++;
}
static int push(uint32_t ea, uint32_t size, uint32_t lod, uint32_t cond)
{
    if (!ea || !size) return 1;
    if (!GROW(W.st, W.nst, W.capst, 256)) return 0;
    W.st[W.nst].ea = ea; W.st[W.nst].size = size; W.st[W.nst].lod = lod; W.st[W.nst++].cond = cond;
    return 1;
}
static int item(uint32_t objs, uint32_t pass, const uint8_t* q, uint32_t cond)
{
    const uint32_t w = R16(q + 2);
    struct ent t; memset(&t, 0, sizeof t);
    if (!GROW(W.it, W.nit, W.capit, 1024)) return 0;
    t.pass = (uint8_t)pass; t.bucket = q[1]; t.obj = objs + 32u * (w & 0x1FFFu); t.mat = R32(q + 4);
    t.key = pc_city1_item(t.obj, t.bucket, pass);
    const uint32_t in = pass == CITY_PASS_MAIN ? w >> 13 & 1u : w >> 13 & 6u;       /* tested with the camera's kind: 1 the picture, 2 and 4 shadow maps */
    if (!in) return 1;                                  /* in none of these */
    if (pass == CITY_PASS_SHADOW && in != 6u) t.first = R_PASSES;
    if (!reduce(cond, &t.sp)) t.first = R_DISTANCE;
    if (t.sp.never) return 1;
    W.it[W.nit++] = t;
    return 1;
}
/* job 205's byte code (natives/spu/jobmod_50f371dc382d.c). 0 = give up.
 * Some near models hang on one of 128 switches (is that part of the town loaded in detail): off = always the far one. They are
 * read as they stand; a thing is read again when one it asked changes (pc_city_src_switches) */
static int walk(const struct src* s, uint32_t objs, uint32_t pass, uint32_t ea, uint32_t size, const float X[4][3])
{
    static const uint8_t len[15] = { 0, 12, 16, 12, 16, 24, 24, 8, 8, 8, 24, 72, 20, 28, 28 };
    uint32_t guard = 0;
    W.nst = 0; W.ncond = 1;
    if (!push(ea, size, 7, 0)) return 0;
    while (W.nst) {
        const uint32_t base = W.st[W.nst - 1].ea, n = W.st[W.nst - 1].size, lod = W.st[W.nst - 1].lod, cond0 = W.st[--W.nst].cond;
        const uint8_t* r = G(base, n);
        if (!r || ++guard > 200000u) return 0;
        struct { uint32_t end, cond; } skip[16]; uint32_t ns = 0, cond = cond0;
        for (uint32_t at = 0; at + 4u <= n; ) {
            while (ns && at >= skip[ns - 1].end) cond = skip[--ns].cond;
            const uint8_t* q = r + at; const uint32_t op = q[0], b = q[1];
            if (op > 14u) return 0;
            if (op == 0) { const uint32_t h = R16(q + 2); if (!h) return 0; at += h; continue; }
            if (at + len[op] > n) return 0;
            float c[3] = { 0 }; int have = 0;
            if (op >= 3 && op <= 6) { for (int i = 0; i < 3; i++) c[i] = 4.0f * (float)S16(q + 2 + 2 * i); have = 1; }
            else if (op >= 12) { for (int i = 0; i < 3; i++) c[i] = RF(q + 8 + 4 * i); have = 1; }
            if (have && b > 6u) return 0;
            const int on = have && lod > b;             /* else the condition always holds */
            const uint32_t in = lod > b ? b : lod;
            const int f32 = op >= 12, sw = op == 6 || op == 14;
            switch (op) {
            case 2: if (!push(R32(q + 12), R16(q + 2), lod, cond)) return 0; break;
            case 3: if (on) {
                if (ns == 16u) return 0;
                skip[ns].end = at + len[op] + R16(q + 8); skip[ns++].cond = cond;
                if ((cond = cond_new(cond, 0, b, 0, c, X)) == PC_CITY_NONE) return 0; } break;
            case 4: case 12: {
                const uint32_t k = on ? cond_new(cond, 0, b, 0, c, X) : cond;
                if (k == PC_CITY_NONE || !push(R32(q + (f32 ? 4 : 12)), R16(q + (f32 ? 2 : 8)), in, k)) return 0;
                break; }
            case 5: case 13: case 6: case 14: {
                const uint32_t ne = R32(q + (f32 ? 4 : 12)), nz = R16(q + (f32 ? 2 : 8)), fe = R32(q + (f32 ? 20 : 16)), fz = R16(q + (f32 ? 24 : 20));
                if (sw) {
                    const uint32_t w = q[f32 ? 26 : 22], m = 1u << (w & 31u);
                    W.sw_asked[w >> 5 & 3u] |= m;
                    if (!(W.sw_now[w >> 5 & 3u] & m)) { if (!push(fe, fz, lod, cond)) return 0; break; }
                }
                const int both = ne && nz && fe && fz;
                const uint32_t k = on ? cond_new(cond, 0, b, both, c, X) : cond;
                if (k == PC_CITY_NONE || !push(ne, nz, in, k)) return 0;
                if (on) { const uint32_t f = cond_new(cond, 1, b, both, c, X); if (f == PC_CITY_NONE || !push(fe, fz, lod, f)) return 0; }
                break; }
            case 7: if (!item(objs, pass, q, cond)) return 0; break;
            case 10: if (!push(R32(q + 4), R16(q + 2), lod, cond)) return 0; break;       /* (hides back faces only) */
            case 11: return 0;                          /* another thing inside this one: not seen */
            default: break;                             /* 1: a box in front of what follows; 8, 9: nothing */
            }
            at += len[op];
        }
        if (__atomic_load_n(&s->gone, __ATOMIC_ACQUIRE)) return 0;
    }
    return 1;
}
/* what became of the things handed in, for the log: without it an empty city says nothing about why */
enum { N_READ, N_GONE, N_MOVES, N_GROUP, N_LATE, N_BANDS, N_PLACE, N_STREAM, N_COUNT };
static uint32_t s_no[N_COUNT], s_attach, s_detach;
static int no(int k) { city_count(&s_no[k], 1); return 1; }
void city_src_say(void)
{
    uint32_t v[N_COUNT];
    for (int k = 0; k < N_COUNT; k++) v[k] = __atomic_load_n(&s_no[k], __ATOMIC_RELAXED);
    fprintf(stderr, "[city] nothing of the city is registered. The game handed in %u things (%u here now) | read %u; not readable %u, not static %u, drawn by its group's first %u, model not there yet %u, "
            "no distance table %u, no matrix %u, a stream of another form %u | items %u, left to the old path: class %u, distance %u, format %u, material %u, memory %u | video memory %s\n",
            __atomic_load_n(&s_attach, __ATOMIC_RELAXED), g_city_stats.sources, v[N_READ], v[N_GONE], v[N_MOVES], v[N_GROUP], v[N_LATE], v[N_BANDS], v[N_PLACE], v[N_STREAM], g_city_stats.entries,
            g_city_stats.refused_dynamic, g_city_stats.refused_distance, g_city_stats.refused_format, g_city_stats.refused_material, g_city_stats.refused_memory,
            __atomic_load_n(&W.have_mem, __ATOMIC_ACQUIRE) ? "ready" : "not there");
}
static int by_key(const void* a, const void* b)
{
    const uint32_t x = *(const uint32_t*)a, y = *(const uint32_t*)b, kx = W.it[x].key, ky = W.it[y].key;
    return kx != ky ? (kx > ky) - (kx < ky) : (x > y) - (x < y);
}
/* Group 1 of the picture draws depths only, before the picture itself. A shape that is in it and in the picture must have the
 * same depth in both to the last bit, so both stay with the old path (none was met in the recorded frames) */
static void depth_apart(void)
{
    for (uint32_t i = 0; i < W.nit; i++) {
        if (W.it[i].pass != CITY_PASS_MAIN) continue;
        const struct cls* c = cls_get(CITY_PASS_MAIN, W.it[i].bucket);
        const uint8_t* o = c && c->group == 1u ? G(W.it[i].obj, 32) : NULL;
        if (!o) continue;
        for (uint32_t k = 0; k < W.nit; k++) {
            const uint8_t* q = k != i && W.it[k].pass == CITY_PASS_MAIN ? G(W.it[k].obj, 32) : NULL;
            if (q && !((R32(q + 4) ^ R32(o + 4)) & ~15u)) W.it[k].first = R_DEPTH;
        }
    }
}
/* 1 = read (perhaps nothing in it for the city), 0 = not yet, try again later */
static int src_read(struct src* s)
{
    const uint8_t* I = G(s->ea, 0xA0);
    if (!I) return no(N_GONE);
    const uint32_t lead = R32(I + 0x28);
    const int can_move = I[0x96] == 2u && (I[0x97] & 1u);        /* one that stands still now (pc_city_game_inf1.c watches it) */
    if (I[0x96] != 1u && !can_move) return no(N_MOVES);
    if (lead && lead != s->ea) return no(N_GROUP);
    const uint8_t* M = G(R32(I), 0x50);
    const uint8_t* ent = G(R32(I + 4), 0x100);
    const uint32_t objs = R32(I + 0x20);
    if (!M || !ent || !G(objs, 32)) { no(N_LATE); return 0; }
    if (!bands()) { no(N_BANDS); return 0; }
    const uint32_t jm_ea = R32(ent + 0xF8) + (uint32_t)(((int32_t)S16(I + 0x94) + 1) * 64);
    const uint8_t* jm = G(jm_ea, 64);
    if (!jm) { no(N_PLACE); return 0; }
    float X[4][3];
    for (int r = 0; r < 4; r++) for (int c = 0; c < 3; c++) { X[r][c] = RF(jm + 16 * r + 4 * c); if (!fin(X[r][c])) return no(N_PLACE); }
    W.nit = 0;
    for (int i = 0; i < 4; i++) { W.sw_now[i] = __atomic_load_n(&s_sw[i], __ATOMIC_SEQ_CST); W.sw_asked[i] = 0; }
    for (uint32_t pass = 0; pass < CITY_PASS_COUNT; pass++) {
        const uint32_t slot = pass == CITY_PASS_SHADOW ? 2u : 0u, own = R32(I + 0x30 + 4 * slot), from = W.nit;
        uint32_t ea = R32(M + 0x38 + 8 * slot), n = R32(M + 0x3C + 8 * slot);
        if (own) { const uint8_t* o = G(own, 0x28); if (!o) { ea = 0; } else { ea = R32(o + 0x24); n = R32(o + 0x20); } }
        if (!ea || !n) continue;
        if (n > 0x100000u || !walk(s, objs, pass, ea, n, X)) { W.nit = from; no(N_STREAM); }      /* nothing of the pass */
    }
    s->block = s->ea + 0x70u; s->cursor = 0; s->nent = 0;
    /* told first, then asked: a change is seen here or by pc_city_src_switches */
    for (int i = 0; i < 4; i++) __atomic_store_n(&s->sw[i], W.sw_asked[i], __ATOMIC_SEQ_CST);
    for (int i = 0; i < 4; i++) if ((__atomic_load_n(&s_sw[i], __ATOMIC_SEQ_CST) ^ W.sw_now[i]) & W.sw_asked[i]) return 0;
    if (!W.nit) return no(N_READ);
    /* what hangs on another joint than the thing's own may move alone: that joint is watched (as it is now, in front of what is read below) */
    static struct joint hang[JOINTS_EACH];              /* (one worker) */
    uint32_t nj = 0;
    if (can_move) for (uint32_t i = 0; i < W.nit; i++) {
        const uint8_t* o = G(W.it[i].obj, 32);
        const uint32_t at = o ? R32(o + 12) : 0u;
        if (at == jm_ea) continue;
        uint32_t k = 0;
        while (k < nj && hang[k].ea != at) k++;
        if (k < nj) continue;
        const uint8_t* q = at ? G(at, 64) : NULL;
        if (!q || nj == JOINTS_EACH || __atomic_load_n(alone_at(at), __ATOMIC_RELAXED) == at) { W.it[i].first = R_JOINT; continue; }
        hang[nj].ea = at; hang[nj].thing = s->ea; hang[nj].own = jm_ea; memcpy(hang[nj].place, jm + 48, 16); memcpy(hang[nj++].was, q, 64);
    }
    /* the same name twice (one object in two branches, or two classes whose numbers differ by 32): nobody could say which is meant */
    if (W.capord < W.nit) { free(W.ord); W.ord = (uint32_t*)malloc(4u * (W.capord = W.nit + 1024u)); if (!W.ord) { W.capord = 0; return 1; } }
    for (uint32_t i = 0; i < W.nit; i++) W.ord[i] = i;
    qsort(W.ord, W.nit, sizeof *W.ord, by_key);
    for (uint32_t i = 1; i < W.nit; i++) if (W.it[W.ord[i]].key == W.it[W.ord[i - 1]].key) W.it[W.ord[i]].first = W.it[W.ord[i - 1]].first = R_TWICE;
    depth_apart();
    struct ent* e = (struct ent*)malloc(W.nit * sizeof *e);
    if (!e) return 1;
    memcpy(e, W.it, W.nit * sizeof *e);
    s->e = e; CITY_AT(3); __atomic_store_n(&s->nent, W.nit, __ATOMIC_RELEASE);
    if (nj) {
        city_lock_take(&J.l);
        const int room = GROW(J.j, J.n + nj, J.cap, 1024);
        if (room) { memcpy(J.j + J.n, hang, nj * sizeof *hang); J.n += nj; }
        city_lock_give(&J.l);
        if (!room) for (uint32_t i = 0; i < s->nent; i++) { const uint8_t* o = G(e[i].obj, 32); if (!o || R32(o + 12) != jm_ea) e[i].first = R_JOINT; }
        __atomic_store_n(&s->joints, 1, __ATOMIC_SEQ_CST);
        if (__atomic_load_n(&s->gone, __ATOMIC_SEQ_CST)) joints_out(s->ea);     /* it left meanwhile, and did not know of them */
    }
    return no(N_READ);
}

/* ---- one entry -------------------------------------------------------------------------------------------------------------------------- */
struct objdata { uint8_t o[32], b[32], P[48], L[64], g[112]; };
/* the object, its thing's block, its two matrices, its geometry's record: 0 = not there */
static int obj_read(const struct src* s, const struct ent* e, struct objdata* d)
{
    const uint8_t *o = G(e->obj, 32), *b = G(s->block, 32), *q;
    if (!o || !b) return 0;
    memcpy(d->o, o, 32); memcpy(d->b, b, 32);
    if (!(q = G(R32(d->o + 4) & ~15u, 112))) return 0;
    memcpy(d->g, q, 112);
    if (!(q = G(R32(d->o + 8), 48))) return 0;
    memcpy(d->P, q, 48);
    if (!(q = G(R32(d->o + 12), 64))) return 0;
    memcpy(d->L, q, 64);
    return 1;
}
/* everything an entry's records are made of, in one number */
static uint64_t ent_hash(const struct ent* e, const struct cls* c, const struct objdata* d)
{
    uint64_t h = mix(1, d, sizeof *d);
    const uint32_t k[3] = { e->mat, c ? c->co : 0u, c ? g32(c->co + 0x1Cu) : 0u };      /* (+0x24, the copy with the picture's constants, is a new one each time) */
    h = mix(h, k, sizeof k);
    const uint8_t* m = c && c->matsz ? G(e->mat, c->matsz) : NULL;
    if (m) h = mix(h, m, c->matsz);
    const uint32_t vo = R32(d->g + 0x38), io = R32(d->g + 0x50);          /* the geometry's first bytes: memory used again shows here */
    const uint8_t* v = G(cellGcmResolveLocated(!(vo >> 31), vo & 0x7FFFFFFFu), 16); const uint8_t* x = G(cellGcmResolveLocated(!(io >> 31), io & 0x7FFFFFFFu), 16);
    if (v) h = mix(h, v, 16);
    if (x) h = mix(h, x, 16);
    return h | 1u;
}
static uint64_t ent_hash_now(const struct src* s, const struct ent* e)
{
    struct objdata d;
    return obj_read(s, e, &d) ? ent_hash(e, cls_get(e->pass, e->bucket), &d) : 0;
}
/* the animations' rows (job 220, set_animations; what they mean in the vertex program: pc_city_hlsl.h, CITY_HLSL_ANIM). 0 = numbers the
 * program could not work with: the old path keeps the item. t: the thing's block */
static int size_step(const uint8_t* o) { const uint32_t s = R32(o + 4) & 15u; return s == 1u ? 0 : s == 2u ? 1 : s == 4u ? 2 : s == 8u ? 3 : -1; }
static int whole(float f) { return f >= 1.0f && f <= 256.0f && f == (float)(int)f; }
static int anims_make(const struct cls* c, const uint8_t* b, const uint8_t* o, const uint8_t* t, float (*row)[4])
{
    if (c->swapat && R32(b + c->swapat - 1u) > 3u) return 0;             /* (the game has four of them) */
    if (c->sized && R32(b + c->sized - 1u) + (size_step(o) == 3 ? 6u : size_step(o) == 2 ? 3u : 0u) + 3u > c->ntex) return 0;
    for (uint32_t i = 0; i < c->nan; i++) {
        const uint32_t op = c->an[i].op;
        const uint8_t* const q = b + c->an[i].at;
        float *r = row[c->an[i].row], p[8] = { 0 };
        for (uint32_t k = 0; k < k_animlen[op] / 4u; k++) p[k] = RF(q + 4 * k);
        switch (op) {
        case 0: case 1: case 2: {                       /* speeds, "each variation starts at its own time", rest, steps, a grid */
            const float rest = op == 2u ? 0.0f : p[3];
            const int apart = (int)(R32(q + 8) & 1u);
            for (int k = 0; k < 2; k++) {
                const float step = op == 2u ? 1.0f : p[4 + k], cells = op == 1u ? p[6 + k] : 0.0f;
                if (!(p[k] >= -1e5f && p[k] <= 1e5f) || !(rest >= 0.0f && rest <= 1e5f)) return 0;
                if (op == 1u && !(cells >= 1e-3f && cells <= 1e5f)) return 0;
                if (p[k] > -1e-12f && p[k] < 1e-12f) p[k] = 0.0f;
                if (p[k] != 0.0f && (rest > 0.0f || apart) && !(step >= 1e-6f && step <= 1e6f)) return 0;
                r[k] = p[k]; r[4 + k] = step >= 1e-6f && step <= 1e6f ? step : 1.0f; r[6 + k] = cells;
            }
            r[2] = rest > 1e-12f ? rest : 0.0f; r[3] = apart ? 1.0f : 0.0f;
            break;
        }
        case 3: for (int k = 0; k < 6; k++) { if (!(p[k] >= -1e5f && p[k] <= 1e5f)) return 0; r[k] = p[k]; } break;
        case 6: for (int k = 0; k < 3; k++) {           /* the thing's three colours, -2 to 2, weighted, within 0 to 1 */
                float v = 0.0f;
                for (int w = 0; w < 3; w++) v += p[w] * ((float)t[0xC + 4 * w + k] / 255.0f * 4.0f - 2.0f);
                r[k] = v > 1.0f ? 1.0f : v > 0.0f ? v : 0.0f;
            }
            break;
        case 7:                                         /* (one that stands still for some variations: which cell hangs on the last bit) */
            if (!(p[0] >= 0.0f && p[0] <= 1e5f && p[1] > 0.0f && p[1] <= 1e5f) || !whole(p[2]) || !whole(p[3])) return 0;
            memcpy(r, p, 16);
            break;
        case 8: { const uint32_t kind = R32(q); r[0] = kind == 1u || kind == 2u ? (float)kind : 0.0f; break; }
        case 9: {                                       /* {columns, rows, width, height, for each size class its height}, whole numbers */
            const int32_t cols = S32(q), rows = S32(q + 4), wide = S32(q + 8), k = size_step(o);
            if (cols <= 0 || rows <= 0 || cols > 256 || rows > 256 || wide <= 0) return 0;
            const int32_t at = (int32_t)o[1] % (cols * rows);
            r[0] = (float)(at % cols) / (float)cols; r[1] = r[2] = r[3] = (float)(at / cols) / (float)rows;
            const float w = 1.0f / (float)wide, h = (k < 0 ? 0.0f : (float)S32(q + 16 + 4 * k) * w) / (float)rows;
            const int same = R32(q + 8) == R32(q + 12);
            r[4] = w; r[5] = h; r[6] = same ? w : 1.0f; r[7] = same ? h : 0.0f;
            break;
        }
        }
    }
    return 1;
}
/* a class's constant rows: from the material block (job 220, set_constants), the object's own numbers (draw_full), the program's */
static int rows_make(const struct cls* c, const uint8_t* b, const uint8_t* o, const uint8_t* t, float (*row)[4])
{
    memset(row, 0, 16u * c->nrow);
    for (uint32_t i = 0; i < c->nmc; i++) {
        const uint8_t* q = b + c->mc[i].at; float* r = row[c->mc[i].row]; const uint32_t t = c->mc[i].type;
        if (t <= 3u) for (uint32_t k = 0; k < 4; k++) r[k] = c->mc[i].at + 4u * k + 4u <= c->matsz ? RF(q + 4 * k) : 0.0f;      /* four words from there, past the block 0 */
        else if (t == 4u) { r[0] = RF(q); r[1] = RF(q + 4); r[3] = 1.0f; r[4] = RF(q + 8); r[5] = RF(q + 12); r[7] = 1.0f; }
        else for (int k = 0; k < 3; k++) { r[4 * k] = RF(q + 12 * k); r[4 * k + 1] = RF(q + 12 * k + 4); r[4 * k + 2] = RF(q + 12 * k + 8); r[4 * k + 3] = 1.0f; }
    }
    if (c->fade >= 0) row[c->fade][0] = (float)(o[3] & 31u) / 31.0f;
    if (c->gloss >= 0) row[c->gloss][0] = (float)o[2] / 64.0f;
    if (c->frame >= 0) for (int k = 0; k < 4; k++) row[c->frame][k] = (float)o[1] / 256.0f;
    if (c->colours >= 0) for (int i = 0; i < 3; i++) for (int k = 0; k < 3; k++) row[c->colours + i][k] = (float)o[0x14 + 4 * i + k] / 255.0f * 4.0f - 2.0f;
    if (c->cell >= 0) {                                         /* the variation's cell of a sheet: its corner */
        const int32_t cols = S32(b + c->cellat), rows = S32(b + c->cellat + 4);
        if (cols > 0 && rows > 0 && cols <= 256 && rows <= 256) {
            const int32_t at = (int32_t)o[1] % (cols * rows);
            row[c->cell][0] = (float)(at % cols) / (float)cols;
            row[c->cell][1] = row[c->cell][2] = row[c->cell][3] = (float)(at / cols) / (float)rows;
        }
    }
    memcpy(row + c->litrow, c->lit, 16u * c->nlit);
    if ((c->nan || c->swapat || c->sized) && !anims_make(c, b, o, t, row)) return 0;
    for (uint32_t r = 0; r < c->nrow; r++) for (int k = 0; k < 4; k++) if (!fin(row[r][k])) row[r][k] = 0.0f;
    return 1;
}
/* one PC vertex: the class's attributes, the position first */
static int vfmt_make(struct vfmt* F, const struct cls* c, uint32_t posfmt)
{
    memset(F, 0, sizeof *F);
    struct city_layout L; memset(&L, 0, sizeof L);
    memcpy(F->srcstride, c->stride, sizeof F->srcstride);
    for (uint32_t k = 0; k < c->nel; k++) {
        struct elem* x = &F->el[F->n++];
        *x = c->el[k];
        if (!k) x->fmt = (uint8_t)posfmt;
        x->dst = (uint8_t)F->stride; F->stride += k_fmtsize[x->fmt];
        struct city_attr* a = &L.a[L.nattr++];
        a->attr = x->attr; a->fmt = x->fmt; a->offset = x->dst;
    }
    L.stride = F->stride;
    return (F->layout = city_layout_id(&L)) != PC_CITY_NONE;
}
static int inverse_point(const float w[3][4], const float p[3], float o[3])     /* the point the matrix takes to p */
{
    const double a = w[0][0], b = w[0][1], c = w[0][2], d = w[1][0], e = w[1][1], f = w[1][2], g = w[2][0], h = w[2][1], i = w[2][2];
    const double A = e * i - f * h, B = f * g - d * i, C = d * h - e * g, det = a * A + b * B + c * C;
    if (!(det > 1e-12 || det < -1e-12)) return 0;
    const double x = p[0] - w[0][3], y = p[1] - w[1][3], z = p[2] - w[2][3];
    o[0] = (float)((A * x + (c * h - b * i) * y + (b * f - c * e) * z) / det);
    o[1] = (float)((B * x + (a * i - c * g) * y + (c * d - a * f) * z) / det);
    o[2] = (float)((C * x + (b * g - a * h) * y + (a * e - b * d) * z) / det);
    return fin(o[0]) && fin(o[1]) && fin(o[2]);
}
static void ent_make(struct src* s, struct ent* e)
{
    static float R[64][4];                                      /* (the worker's) */
    /* the records as they are now: the object may leave while it is read (src_left), and an address is checked once */
    struct objdata d;
    struct cls* c = cls_get(e->pass, e->bucket);
    if (!obj_read(s, e, &d)) { e->hash = 0; if (src_left()) e->state = E_NEW; else refuse(e, R_MEMORYREAD); return; }
    e->hash = ent_hash(e, c, &d);
    if (src_left()) { e->state = E_NEW; return; }
    if (e->first) { refuse(e, e->first); return; }
    if (!c || c->why) { refuse(e, c ? c->why : R_NOCLASS); return; }
    if ((d.o[0] & 0x40u) || d.b[0] || !R16(d.g + 4)) { e->state = E_OUT; return; }          /* hidden now: the guard sees it come back */
    const uint32_t p0 = R32(d.g + 0x60), p1 = R32(d.g + 0x64);
    if ((d.o[0] & 8u) || ((d.o[0] & 16u) && ((R32(d.b + 0x18) & p0) != p0 || (R32(d.b + 0x1C) & p1) != p1))) { refuse(e, R_RECORD); return; }
    const uint8_t* mb = G(e->mat, c->matsz);
    if (!mb) { refuse(e, R_MATERIAL); return; }
    uint8_t block[0x200]; memcpy(block, mb, c->matsz);
    if (!rows_make(c, block, d.o, d.b, R)) { refuse(e, R_ANIM); return; }
    /* the place: job 220's matrix (axes_run, place_run), in world space */
    float A[4][3], w[3][4];
    for (int k = 0; k < 3; k++) {
        const float l0 = RF(d.L + 4 * k), l1 = RF(d.L + 16 + 4 * k), l2 = RF(d.L + 32 + 4 * k), l3 = RF(d.L + 48 + 4 * k);
        for (int q = 0; q < 4; q++) A[q][k] = l0 * RF(d.P + 4 * q) + l1 * RF(d.P + 16 + 4 * q) + l2 * RF(d.P + 32 + 4 * q);
        A[3][k] += l3;
        for (int q = 0; q < 3; q++) w[k][q] = A[q][k];
        w[k][3] = A[3][k] + (A[0][k] * RF(d.g + 0x28) + A[1][k] * RF(d.g + 0x2C) + A[2][k] * RF(d.g + 0x30));
        for (int q = 0; q < 4; q++) if (!fin(w[k][q])) { refuse(e, R_GEOMETRY); return; }
    }
    const float det = w[0][0] * (w[1][1] * w[2][2] - w[1][2] * w[2][1]) - w[0][1] * (w[1][0] * w[2][2] - w[1][2] * w[2][0]) + w[0][2] * (w[1][0] * w[2][1] - w[1][1] * w[2][0]);
    /* the vertex, then the geometry (once more when its positions want another format) */
    struct vfmt F; uint32_t pf = c->el[0].type == 1u ? CITY_F_SNORM16X4 : c->el[0].type == 3u ? CITY_F_FLOAT16X4 : CITY_F_FLOAT32X3, g = 0, why = R_NOTHING;
    for (int k = 0; k < 2 && !g; k++) {
        if (!vfmt_make(&F, c, pf)) { refuse(e, R_LAYOUT); return; }
        g = geom_get(d.g, &F, &why);
        if (g || !(why & 0x100u)) break;
        pf = why & 0xFFu;
    }
    if (!g) { if (why) refuse(e, why & 0x100u ? R_GEOMETRY : why); else e->state = E_NEW; return; }
    /* the material: its block's bytes and the object's numbers, with one drawing kind */
    struct city_mat_desc m; memset(&m, 0, sizeof m);
    m.content = mix(mix(77, block, c->matsz), R, 16u * c->nrow);
    if (c->sized) { const uint32_t size = R32(d.o + 4) & 15u; m.content = mix(m.content, &size, 4); }       /* (its textures go by it) */
    for (int p = 0; p < CITY_PASS_COUNT; p++) m.shader[p] = PC_CITY_NONE;
    struct city_shader sh = c->s;
    sh.layout = F.layout;
    m.shader[e->pass] = city_shader_id(&sh); m.nrow[e->pass] = c->nrow; m.row[e->pass] = (const float (*)[4])R;
    if (m.shader[e->pass] == PC_CITY_NONE) { geom_unref(g); refuse(e, R_ROOM); return; }
    if (src_left()) { geom_unref(g); e->state = E_NEW; return; }
    const uint32_t mat = city_mat_ref(&m);
    if (mat == PC_CITY_NONE) { geom_unref(g); refuse(e, R_ROOM); return; }
    e->rmat = mat + 1u;
    const struct geom* q = &W.g[g];
    struct city_mesh n; memset(&n, 0, sizeof n);
    n.first_index = (uint32_t)(q->ioff / 2u); n.index_count = q->nidx; n.vertex_offset = (int32_t)(q->voff / F.stride); n.material = mat;
    memcpy(n.box_min, q->mn, 12); memcpy(n.box_max, q->mx, 12);
    for (int k = 0; k < 3; k++) n.sphere[k] = 0.5f * (q->mn[k] + q->mx[k]);
    if (e->sp.centre && !inverse_point((const float (*)[4])w, e->sp.c, n.sphere)) { geom_unref(g); ent_drop(e); refuse(e, R_GEOMETRY); return; }
    float r2 = 0;
    for (int k = 0; k < 3; k++) { const float lo = n.sphere[k] - q->mn[k], hi = q->mx[k] - n.sphere[k], x = lo > hi ? lo : hi; r2 += x * x; }
    n.sphere[3] = sqrtf(r2) * 1.00001f;
    n.flags = CITY_MESH_LIVE | (e->pass == CITY_PASS_MAIN ? CITY_MESH_NOSHADOW : 0u) | (F.stride / 4u) << CITY_MESH_STRIDE_SHIFT |
              q->posfmt << CITY_MESH_POSFMT_SHIFT | CITY_MESH_RELATIVE;
    e->mesh = mesh_get(&n, g);
    if (!e->mesh) { geom_unref(g); ent_drop(e); refuse(e, R_ROOM); return; }
    struct city_instance* o = &e->pend;
    memset(o, 0, sizeof *o);
    memcpy(o->world, w, sizeof w);
    o->mesh = W.m[e->mesh].id; o->fade_near = e->sp.near_; o->fade_far = e->sp.far_;
    /* the stencil value (0 to 7) goes where the culling keeps the other game's (bits 5-7 of the byte): it brings it down again */
    o->flags = CITY_INST_LIVE | (det < 0.0f ? CITY_INST_MIRRORED : 0u) | (uint32_t)d.o[1] << CITY_INST_VARIANT_SHIFT | 1u << (CITY_INST_PASS_SHIFT + e->pass) |
               (e->pass == CITY_PASS_MAIN && (c->flags & 7u) ? (uint32_t)(d.o[0] & 7u) << 5 << CITY_INST_STENCIL_SHIFT : 0u) |
               (e->pass == CITY_PASS_SHADOW && (c->flags & d.o[0] & 0x20u) ? (uint32_t)CITY_INST_OFFSET : 0u);
    e->state = E_WAIT;
}
static int ent_step(struct src* s, uint32_t i)          /* 1 = settled */
{
    struct ent* e = &s->e[i];
    if (e->state == E_NEW) ent_make(s, e);
    if (e->state == E_WAIT) {
        if (!geom_ready(&W.g[W.m[e->mesh].geom])) return 0;
        e->state = E_LIVE;
        if (city_inst_add_of(&e->pend, e->key, e->rmat - 1u, &s->gone, &e->inst) == PC_CITY_NONE) { ent_drop(e); refuse(e, R_ROOM); }
        else {
            const struct cls* c = cls_get(e->pass, e->bucket);
            if (c && c->by) { e->by = (uint8_t)c->by; for (int k = 0; k < PC_CITY1_WAYS; k++) s_by[k] += e->by >> k & 1u; why_set(e->key, e->bucket, WAYS | e->by); }
        }
    }
    return e->state >= E_LIVE;
}

/* ---- the worker ---------------------------------------------------------------------------------------------------------------------------- */
/* Nobody waits for the worker: a source that leaves while it is being read is marked (gone), its entries are the old path's
 * from that moment, and what the worker still makes of it is dropped (src_left). Its record goes back in zombies(), here. */
/* Without the table's lock: the worker asks this for every source of the scene, some thousand times a round, and the lock costs
 * it two calls into the system each (its priority). The table stays where it is, only the worker clears a record, and a new
 * one gets its `ea` last (pc_city_src_attach). */
static struct src* src_take(uint32_t i)
{
    struct src* s = i < __atomic_load_n(&T.n, __ATOMIC_ACQUIRE) ? &T.s[i] : NULL;
    if (s && (!__atomic_load_n(&s->ea, __ATOMIC_ACQUIRE) || __atomic_load_n(&s->gone, __ATOMIC_SEQ_CST))) s = NULL;
    return W.at = s;
}
static void src_give(void) { W.at = NULL; }
static void zombies(void)
{
    for (;;) {
        city_lock_take(&s_sl);
        const uint32_t i = T.nz ? T.zombie[--T.nz] : PC_CITY_NONE;
        city_lock_give(&s_sl);
        if (i == PC_CITY_NONE) return;
        struct src* s = &T.s[i];
        for (uint32_t k = 0; k < s->nent; k++) ent_drop(&s->e[k]);
        g_city_stats.entries -= s->nent;
        free(s->e);
        city_lock_take(&s_sl);
        __atomic_store_n(&s->ea, 0, __ATOMIC_RELEASE); memset(s, 0, sizeof *s); s->next = T.free; T.free = i + 1u;
        city_lock_give(&s_sl);
    }
}
static void again(struct src* s, uint32_t i)
{
    ent_drop(&s->e[i]); s->e[i].hash = 0; s->e[i].state = E_NEW;
    if (s->phase == 2) { s->phase = 1; s->cursor = i; W.pending = 1; }
    city_urgent();
}
/* n entries of a source against what they were made of */
static void guard(struct src* s, uint32_t n)
{
    for (uint32_t k = 0; k < n && s->nent && !s->gone; k++) {
        const uint32_t i = s->sweep++ % s->nent;
        struct ent* e = &s->e[i];
        if (e->state < E_LIVE || (e->state == E_OUT && !e->hash)) continue;
        if (e->state == E_OUT && e->why == R_ROOM && W.va.used < W.va.size / 10u * 9u) { again(s, i); continue; }
        g_city_stats.guard_checked++;
        if (ent_hash_now(s, e) == e->hash) continue;
        g_city_stats.guard_changed++; pc_stat_add(st_of(2), 1);
        if (e->state == E_LIVE) g_city_stats.thrown_out++;
        if (++e->strikes > 8u) { ent_drop(e); e->hash = 0; refuse(e, R_CHANGES); continue; }    /* keeps changing: not static, whatever the game calls it */
        again(s, i);
    }
}
/* a mod put other bytes in the place of a loaded model's: no shape is found by its address any more, and everything is read again */
static void bytes_look(uint32_t n)
{
    memset(W.gh, 0, sizeof W.gh);
    for (uint32_t i = 1; i < W.ng; i++) { W.g[i].key = 0; }     /* (a free one's `next` is the free list's: only used ones are unlinked by it) */
    for (uint32_t i = 0; i < n; i++) {
        struct src* s = src_take(i);
        if (!s) continue;
        for (uint32_t k = 0; k < s->nent; k++) again(s, k);
        src_give();
    }
    fprintf(stderr, "[city] other bytes in the place of a model's: everything is read again\n");
}
/* The game hid one object of a thing (0x112148 sets bit 0x40 of its first byte; what is known there is the object only). It
 * happens now and then, so the entry is looked for among all of them, here */
#define HID_N 256u
static uint32_t s_hid[HID_N], s_hid_in, s_hid_out;       /* (s_sl) */
void pc_city1_object_changed(uint32_t object)
{
    if (!object || !__atomic_load_n(&T.n, __ATOMIC_ACQUIRE)) return;
    city_lock_take(&s_sl);
    if (s_hid_in - s_hid_out < HID_N) { s_hid[s_hid_in % HID_N] = object; __atomic_store_n(&s_hid_in, s_hid_in + 1u, __ATOMIC_RELEASE); }      /* (full: the guard finds it) */
    city_lock_give(&s_sl);
    city_rest_wake(&s_rest);
}
static void hidden_look(uint32_t n)
{
    uint32_t ob[HID_N], k = 0;
    if (__atomic_load_n(&s_hid_in, __ATOMIC_ACQUIRE) == s_hid_out) return;
    city_lock_take(&s_sl);
    while (s_hid_out != s_hid_in) ob[k++] = s_hid[s_hid_out++ % HID_N];
    city_lock_give(&s_sl);
    for (uint32_t i = 0; i < n; i++) {
        struct src* s = src_take(i);
        for (uint32_t j = 0; s && j < s->nent && !s->gone; j++)
            for (uint32_t q = 0; q < k; q++) if (s->e[j].obj == ob[q] && s->e[j].state >= E_LIVE) { again(s, j); break; }
        src_give();
    }
}
static void say(void)                                   /* PS3_PC_CITY: what is registered and why the rest is not, now and then */
{
    static time_t last; static uint32_t was;
    const time_t t = time(NULL);
    if (t - last < 10) return;
    last = t;
    const struct pc_city_stats* S = &g_city_stats;
    const uint32_t now = S->entries ^ S->instances << 7 ^ S->refused_dynamic << 13 ^ S->thrown_out << 3;
    if (!S->entries || now == was) return;
    was = now;
    uint32_t live[2] = { 0, 0 }, wait[2] = { 0, 0 }, n = __atomic_load_n(&T.n, __ATOMIC_ACQUIRE);
    for (uint32_t i = 0; i < n; i++) {
        struct src* s = src_take(i);
        for (uint32_t k = 0; s && k < s->nent; k++) { live[s->e[k].pass] += s->e[k].state == E_LIVE; wait[s->e[k].pass] += s->e[k].state < E_LIVE; }
        src_give();
    }
    for (int p = 0; p < CITY_PASS_COUNT; p++) {
        char b[900]; int at = 0;
        for (int k = 1; k < R_COUNT; k++) { const uint32_t v = __atomic_load_n(&s_why[p][k], __ATOMIC_RELAXED); if (v && at < 840) at += snprintf(b + at, sizeof b - (size_t)at, " %s %u;", k_why[k], v); }
        b[at] = 0;
        fprintf(stderr, "[city] %s: %u items registered, %u on their way | left to the old path:%s\n", p ? "shadow maps" : "picture", live[p], wait[p], at ? b : " none");
    }
    if (s_by[0] | s_by[1] | s_by[2] | s_by[3] | s_by[4]) {
        fprintf(stderr, "[city] picture, of the registered ones:");
        for (int k = 0; k < PC_CITY1_WAYS; k++) if (s_by[k]) fprintf(stderr, " %s %u;", k_by[k], s_by[k]);
        fprintf(stderr, "\n");
    }
    fprintf(stderr, "[city] %u things, %u shapes, %u materials, geometry %.1f + %.1f MB; the guard found %u changes in %u looks\n",
            S->sources, S->meshes, S->materials, (double)S->vertex_bytes / 1048576.0, (double)S->index_bytes / 1048576.0, S->guard_changed, S->guard_checked);
}

void pc_city_src_step(uint32_t max_us)
{
    if (!pc_city_on() || !__atomic_load_n(&W.have_mem, __ATOMIC_ACQUIRE)) return;
    const uint64_t t0 = now_us(), end = t0 + max_us;
    zombies(); geoms_free(); say();
    /* what is new or was touched */
    const uint32_t f = city_frame_now();
    uint32_t open_src = 0;
    const int work = __atomic_exchange_n(&s_work, 0, __ATOMIC_ACQ_REL);
    CITY_AT(4);
    const uint32_t n = __atomic_load_n(&T.n, __ATOMIC_ACQUIRE);        /* (behind the word: what it was set for is among them) */
    if (__atomic_exchange_n(&s_bytes_go, 0, __ATOMIC_ACQ_REL)) bytes_look(n);
    hidden_look(n);
    if (!work && !W.pending) goto idle;
    uint32_t q = 0;
    for (; q < n && now_us() < end; q++) {
        const uint32_t i = (W.cur + q) % n;
        struct src* s = src_take(i);
        if (s && s->phase == 0 && (int32_t)(f - s->wait_until) >= 0) {
            /* What stood at this address before is let go first. Nothing may be held then: this one may have left as well by
             * now, and its slot is cleared and another object's while it would be read */
            src_give(); CITY_AT(1);
            zombies(); CITY_AT(2);
            s = src_take(i);
        }
        if (!s) continue;
        if (s->phase == 0 && (int32_t)(f - s->wait_until) >= 0) {
            if (src_read(s)) { s->phase = s->nent ? 1 : 2; g_city_stats.entries += s->nent; pc_stat_add(st_of(0), 1); pc_stat_add(st_of(1), s->nent); }
            else s->wait_until = f + 30u;
        }
        if (__atomic_exchange_n(&s->touched, 0, __ATOMIC_ACQ_REL)) guard(s, s->nent);
        if (s->phase == 1 && now_us() >= W.backoff) {
            uint32_t open = 0, k = 0;
            for (; k < s->nent && !s->gone; k++) {
                if (s->cursor >= s->nent) s->cursor = 0;
                if (s->e[s->cursor].state < E_LIVE) { open += !ent_step(s, s->cursor); if ((k & 7u) == 0 && now_us() >= end) break; }
                if (now_us() < W.backoff) break;
                s->cursor++;
            }
            if (k == s->nent && !open) s->phase = 2; else W.cur = i;
        }
        open_src += s->phase != 2;
        src_give();
    }
    W.pending = open_src || q < n;
idle:;
    /* the guard: every entry about once in two seconds, however long the worker has slept */
    const double rounds = city_rest_rounds(t0 - W.guard_at);
    W.guard_at = t0;
    uint32_t quota = (uint32_t)((g_city_stats.entries / 400u + 4u) * rounds);
    for (uint32_t k = 0, most = (uint32_t)(8.0 * rounds); k < most && quota && n; k++) {
        struct src* s = src_take(W.gsweep % n);
        if (s) {
            uint32_t m = 0;
            if (s->phase == 2 && s->nent) { m = s->nent - s->sweep % s->nent; if (m > quota) m = quota; guard(s, m); quota -= m; }
            if (!s->nent || !(s->sweep % s->nent)) W.gsweep++;
            src_give();
        } else W.gsweep++;
    }
}

/* ---- the hooks' side ------------------------------------------------------------------------------------------------------------------------- */
static uint32_t src_hash(uint32_t ea) { return (ea >> 4) * 0x9E3779B1u >> 19; }
static uint32_t src_find(uint32_t ea) { for (uint32_t i = T.h[src_hash(ea)]; i; i = T.s[i - 1].next) if (T.s[i - 1].ea == ea) return i; return 0; }
void pc_city_src_moves(uint32_t n[2]) { n[0] = __atomic_load_n(&s_attach, __ATOMIC_RELAXED); n[1] = __atomic_load_n(&s_detach, __ATOMIC_RELAXED); }
void pc_city_src_attach(uint32_t ea)
{
    if (!pc_city_on() || !ea) return;
    city_count(&s_attach, 1);
    city_lock_take(&s_sl);
    if (!T.s) T.s = (struct src*)calloc(MAX_SRC, sizeof *T.s);
    uint32_t i = T.s ? src_find(ea) : 0;
    if (T.s && !i && (T.free || T.n < MAX_SRC)) {
        if (T.free) { i = T.free; T.free = T.s[i - 1].next; } else { i = T.n + 1u; }
        struct src* s = &T.s[i - 1];
        memset(s, 0, sizeof *s);
        s->wait_until = city_frame_now() + 2u;                  /* its maker is done with it by then */
        s->next = T.h[src_hash(ea)]; T.h[src_hash(ea)] = i;
        __atomic_store_n(&s->ea, ea, __ATOMIC_RELEASE);         /* last: src_take */
        if (i == T.n + 1u) __atomic_store_n(&T.n, i, __ATOMIC_RELEASE);
        g_city_stats.sources++;
        __atomic_store_n(&s_work, 1, __ATOMIC_RELEASE);
    }
    city_lock_give(&s_sl);
    city_rest_wake(&s_rest);
}
static void take_out(uint32_t ea, int stays)
{
    if (!__atomic_load_n(&T.n, __ATOMIC_ACQUIRE)) return;
    city_lock_take(&s_sl);
    const uint32_t i = src_find(ea);
    if (!i) { city_lock_give(&s_sl); return; }
    struct src* s = &T.s[i - 1];
    city_count(&s_detach, 1);
    __atomic_store_n(&s->gone, 1, __ATOMIC_SEQ_CST);
    if (__atomic_load_n(&s->joints, __ATOMIC_SEQ_CST)) joints_out(ea);
    for (uint32_t* q = &T.h[src_hash(ea)]; *q; q = &T.s[*q - 1].next) if (*q == i) { *q = s->next; break; }
    s->next = 0;
    if (stays) {                                        /* its memory stays: the worker lets it go, the old path has it from the next generation on */
        if (GROW(T.zombie, T.nz, T.capz, 1024)) T.zombie[T.nz++] = i - 1u;
        g_city_stats.sources--;
        __atomic_store_n(&s_work, 1, __ATOMIC_RELEASE);
        city_lock_give(&s_sl);
        city_urgent();
        city_rest_wake(&s_rest);
        return;
    }
    city_lock_give(&s_sl);
    /* the entries are the old path's again before the game reuses their memory; the rest is the worker's */
    city_added();                                       /* (what the worker adds from here on sees `gone`) */
    const uint32_t ne = __atomic_load_n(&s->nent, __ATOMIC_ACQUIRE);
    uint32_t id[256], n = 0;
    for (uint32_t k = 0; k < ne; k++) {
        const uint32_t i1 = __atomic_load_n(&s->e[k].inst, __ATOMIC_SEQ_CST);
        if (i1) id[n++] = i1 - 1u;
        if (n == 256u) { city_inst_gone(id, n); n = 0; }
    }
    if (n) city_inst_gone(id, n);
    for (uint32_t k = 0; k < ne; k++) city_entry_gone(s->e[k].key, 0, 1);
    if (ne) city_urgent();
    city_lock_take(&s_sl);
    if (GROW(T.zombie, T.nz, T.capz, 1024)) T.zombie[T.nz++] = i - 1u;
    g_city_stats.sources--;
    city_lock_give(&s_sl);
    city_rest_wake(&s_rest);
}
/* 64 bytes, without a call */
static inline int same64(const uint8_t* a, const uint8_t* b)
{
    uint64_t p[8], q[8], d = 0;
    memcpy(p, a, 64); memcpy(q, b, 64);
    for (int i = 0; i < 8; i++) d |= p[i] ^ q[i];
    return !d;
}
/* (main thread, once a picture) the things one of whose joints is another one than the city has: their number, each once or more.
 * The joints lie all over the game's memory, and nearly all of them stand still: nothing is done here but waiting for that memory, so it is asked for ahead */
uint32_t pc_city_src_joints(uint32_t* thing, uint32_t cap, uint32_t* watched)
{
    uint32_t n = 0;
    city_lock_take(&J.l);
    for (uint32_t i = 0; i < J.n; i++) {
        if (i + 16u < J.n) __builtin_prefetch(vm_base + J.j[i + 16u].ea);      /* (a line that is not there: nothing happens) */
        const uint8_t* q = G(J.j[i].ea, 64);
        if (q && same64(q, J.j[i].was)) continue;
        if (n == cap) break;
        thing[n++] = J.j[i].thing;
        const uint8_t* const own = G(J.j[i].own, 64);
        if (own && !memcmp(own + 48, J.j[i].place, 16)) __atomic_store_n(alone_at(J.j[i].ea), J.j[i].ea, __ATOMIC_RELAXED);
    }
    *watched = J.n;
    city_lock_give(&J.l);
    return n;
}
void pc_city_src_detach(uint32_t ea) { take_out(ea, 0); }
void pc_city_src_moves_off(uint32_t ea) { take_out(ea, 1); }
/* The scene's switches as they are now (main thread, in front of a walk). What hangs on one that changed leaves at once -- the
 * near model behind it may be unloaded next -- and is read again */
void pc_city_src_switches(const uint32_t now[4])
{
    uint32_t d[4], any = 0;
    for (int i = 0; i < 4; i++) { d[i] = now[i] ^ s_sw[i]; any |= d[i]; }
    if (!any) return;
    for (int i = 0; i < 4; i++) __atomic_store_n(&s_sw[i], now[i], __ATOMIC_SEQ_CST);
    uint32_t* ea = NULL; uint32_t n = 0, cap = 0;
    city_lock_take(&s_sl);
    for (uint32_t i = 0; i < T.n; i++) {
        const struct src* s = &T.s[i];
        uint32_t hit = 0;
        for (int k = 0; k < 4; k++) hit |= __atomic_load_n(&s->sw[k], __ATOMIC_SEQ_CST) & d[k];
        if (hit && s->ea && !s->gone && GROW(ea, n, cap, 1024)) ea[n++] = s->ea;
    }
    city_lock_give(&s_sl);
    for (uint32_t i = 0; i < n; i++) { take_out(ea[i], 0); pc_city_src_attach(ea[i]); }
    free(ea);
}
void pc_city_src_touch(uint32_t ea)
{
    if (!__atomic_load_n(&T.n, __ATOMIC_ACQUIRE)) return;
    city_lock_take(&s_sl);
    const uint32_t i = src_find(ea);
    if (i) { __atomic_store_n(&T.s[i - 1].touched, 1, __ATOMIC_RELEASE); __atomic_store_n(&s_work, 1, __ATOMIC_RELEASE); }
    city_lock_give(&s_sl);
    if (i) city_rest_wake(&s_rest);
}
void pc_city_src_bytes(uint32_t ea, uint32_t n)
{
    (void)ea;
    if (!__atomic_load_n(&T.n, __ATOMIC_ACQUIRE)) return;
    if (n) __atomic_store_n(&s_bytes, 1, __ATOMIC_RELEASE);
    else if (__atomic_exchange_n(&s_bytes, 0, __ATOMIC_ACQ_REL)) { __atomic_store_n(&s_bytes_go, 1, __ATOMIC_RELEASE); city_rest_wake(&s_rest); }
}
/* KEEPING and AHEAD (pc_city.h) are the second game's: nothing is kept here when its user leaves */
void pc_city_src_material(uint32_t ea) { (void)ea; }
void pc_city_src_textures(int all) { (void)all; }
const struct pc_city_ahead* pc_city_ahead_next(void) { return NULL; }
void pc_city_ahead_done(void) {}
void pc_city_ahead_allow(int on) { (void)on; }

/* handed in, and not looked at yet. (T.nz: the lock is not needed to see that it is not 0) */
static int news(void)
{
    return __atomic_load_n(&s_work, __ATOMIC_SEQ_CST) || __atomic_load_n(&s_bytes_go, __ATOMIC_SEQ_CST) || __atomic_load_n(&T.nz, __ATOMIC_SEQ_CST) ||
           __atomic_load_n(&s_hid_in, __ATOMIC_SEQ_CST) != s_hid_out;
}
/* PS3_PC_CITY_REST=<ms>: the worker's longest sleep while nothing is on its way (40; 5: always 5 ms, as before) */
static void work(void)
{
    const char* const e = getenv("PS3_PC_CITY_REST");
    int most = e && *e ? atoi(e) : 40;
    if (most > 100) most = 100;                         /* (the guard's round) */
    if (!city_rest_begin(&s_rest)) most = 0;
    uint64_t* const rounds = pc_stat_slot("City", "worker's rounds", "the registry's thread looked for something to do", PC_STAT_COUNT);
    uint64_t* const woken = pc_stat_slot("City", "worker woken", "it slept until something was handed in", PC_STAT_COUNT);
    fprintf(stderr, "[city] the registry's thread sleeps up to %d ms when there is nothing to do (PS3_PC_CITY_REST)\n", most > REST_SHORT ? most : REST_SHORT);
    uint64_t busy_at = 0;
    for (;;) {
        const int had = news();
        pc_city_src_step(2000);
        pc_stat_add(rounds, 1);
        /* (W.nd: shapes that wait until the card is done with them) */
        const uint32_t ms = city_rest_ms(&busy_at, now_us(), had || W.pending || W.nd, most > 0 ? (uint32_t)most : 0u);
        if (ms > REST_SHORT) { if (city_rest_wait(&s_rest, ms, news)) pc_stat_add(woken, 1); }
#ifdef _WIN32
        else Sleep(REST_SHORT);
#else
        else { struct timespec t = { 0, REST_SHORT * 1000000L }; nanosleep(&t, NULL); }
#endif
    }
}
#ifdef _WIN32
static DWORD WINAPI worker(LPVOID a)
{
    (void)a;
    city_thread_is_low();
    work();
    return 0;
}
int pc_city_src_start(void)
{
    static int st;
    if (!st && pc_city_on()) { HANDLE h = CreateThread(NULL, 0, worker, NULL, 0, NULL); st = h ? 1 : -1; if (h) CloseHandle(h); }
    return st > 0;
}
#else
static void* worker(void* a)
{
    (void)a;
    work();
    return NULL;
}
int pc_city_src_start(void)
{
    static int st;
    if (!st && pc_city_on()) { pthread_t t; st = pthread_create(&t, NULL, worker, NULL) == 0 ? 1 : -1; if (st > 0) pthread_detach(t); }
    return st > 0;
}
#endif
#endif /* !PS3_TITLE_INF2 */
