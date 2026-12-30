/* The draw list job, both ways (../draw_list.h): made-up lists of objects, and what the GPU has at each draw. No game.
 *   F="-std=gnu17 -O2 -march=x86-64-v2 -DPS3_GAME_MODULE -DSPU_FLOAT_RZ_ONLY=1 -DSPU_LS_FASTPATH=1 -D_CRT_SECURE_NO_WARNINGS
 *      -Iengine/include -Iengine/runtime/spu -Inatives/spu -I<the port's folder with native_images.h>"
 *   sed -n '/^static inline int float_like/,/^}/p' engine/libs/spurs/wws_njob.c > <a folder>/differ.inc     (add -I<the folder>)
 *   clang $F -DSPU_WAY -c natives/spu/tests/test_draw_list.c -o a.o
 *   clang $F -c natives/spu/draw_lists_direct.c -o d.o
 *   clang $F natives/spu/tests/test_draw_list.c a.o d.o -o t.exe && t.exe [worlds] */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef SPU_WAY
#include "../jobmod_e8de8458194f.c"
#else
#include "../draw_lists.c"
#include "ps3emu/pc_material.h"
#endif

enum {                                          /* the made-up memory */
    MEM = 48 << 20,
    A_VIEW = 0x20000, A_CLASS = 0x20400, A_SHARE = 0x20800, A_SHEET = 0x21000, A_USES = 0x24000, A_TABLE = 0x24200, A_LIST = 0x25000,
    A_PARAMS = 0x25100, A_RESULT = 0x25200, A_COUNTER = 0x25400, A_REC_COUNTER = 0x25480, A_FP_COUNTER = 0x25500, A_DIR_END = 0x25580,
    A_CAMERA = 0x26000, A_DIR = 0x30000, A_ITEMS = 0x40000, A_OBJECT = 0x100000, A_INSTANCE = 0x200000, A_GEOM = 0x300000,
    A_PLACED = 0x400000, A_LOCAL = 0x500000, A_MATERIAL = 0x600000, A_PARTS = 0x700000,
    A_COMMANDS = 0x1000000, A_RECORDS = 0x1800000, A_PROGRAMS = 0x1900000, A_END = 0x2900000,
    IO_COMMANDS = (int)0xF0000000, IO_PROGRAMS = (int)0xE0000000, PROGRAM = 1024
};
int spu_way(uint8_t* mem, int lamps);

#ifdef SPU_WAY
/* ------------------------------------------------------------------------------------------------------------------ */
/* The SPU's way: its local store, and the few things it asks the engine for                                          */
/* ------------------------------------------------------------------------------------------------------------------ */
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
void spu_indirect_branch(spu_context* c) { (void)c; never(); }
void spu_drain_call(spu_context* c, uint32_t p) { (void)c; (void)p; never(); }
void spu_halt(spu_context* c) { (void)c; never(); }
uint64_t spu_lockline_mask_ea(uint32_t ea) { (void)ea; return 0; }
void spu_lockline_lock_mask(uint64_t m) { (void)m; }
void spu_lockline_unlock_mask(uint64_t m) { (void)m; }
void spu_coh_notify_write_except(uint32_t ea, const void* self) { (void)ea; (void)self; }
int g_spu_drain_inline, g_spu_wrch_inline, g_spu_fastch, g_spu_rdch_inline;
uint32_t g_spu_depth_max_pub;
int spu_native_get(spu_context* c, uint32_t ls, uint32_t ea, uint32_t size) { memcpy(c->ls + ls, vm_base + ea, size); return 0; }
uint32_t spu_native_atomic_add32(spu_context* c, uint32_t ea, uint32_t v)
{
    (void)c;
    const uint32_t old = be32(vm_base + ea);
    put(vm_base + ea, 0, old + v);
    return old;
}

int spu_way(uint8_t* mem, int lamps)
{
    enum { AT = 0x20000, RESULT = 0x2C000 };
    static spu_context* c;
    static job_t job;
    job_t* const j = &job;
    if (!c) c = _mm_malloc(sizeof *c + 65536, 4096), memset(c, 0, sizeof *c);
    if (!c->ls) *(void**)&c->ls = _mm_malloc(0x41000, 4096);
    vm_base = mem;
    memset(c->ls, 0, 0x40000);
    memset(j, 0, sizeof *j);
    j->c = c; j->ls = c->ls; j->in_place = 1;
    j->sp = 0x3F000; j->in = AT; j->scratch = 0x26000; j->block[0] = RESULT + 128; j->block[1] = j->block[0] + BLOCK;
    c->gpr[1] = spu_il(0x3F780);
    memcpy(j->ls + AT, mem + A_VIEW, 768);
    memcpy(j->ls + AT + 0x300, mem + A_CLASS, 640);
    memcpy(j->ls + AT + 0x580, mem + A_SHARE, 16);
    memcpy(j->ls + AT + 0x590, mem + A_SHEET, 9216);
    if (lamps) { memcpy(j->ls + AT + 0x2990, mem + A_USES, 256); memcpy(j->ls + AT + 0x2A90, mem + A_TABLE, 3072); }
    if (!known(j, RESULT)) return 0;
    const unsigned was = _mm_getcsr();
    _mm_setcsr(0xFFC0);                                     /* towards zero, no denormals */
    draw_list(j, RESULT, 0);
    _mm_setcsr(was);
    memcpy(mem + A_RESULT, j->ls + RESULT, HEADER);
    return 1;
}

#else
/* ------------------------------------------------------------------------------------------------------------------ */
/* A world                                                                                                            */
/* ------------------------------------------------------------------------------------------------------------------ */
uint8_t* vm_base;
void (*g_spu_put_hook)(uint32_t, uint32_t);
unsigned char g_vm_page_bitmap[65536 / 8];
volatile int g_spu_jobrec_mode;
int (spu_native_ea_ok)(uint32_t ea, uint32_t size) { return ea >= 0x10000 && (uint64_t)ea + size <= MEM; }
#ifndef REAL_LINES                              /* (test_draw_blocks.c has the engine's) */
unsigned char* g_spu_coh_bitmap;
int spu_coh_is_reserved(uint32_t ea) { (void)ea; return 0; }
#endif
/* (a temporal method is on: only slides_right asks for that) */
static const volatile uint32_t s_movers = 16;
static const pc_city_host s_host = { .size = sizeof(pc_city_host), .movers = &s_movers };
static int s_host_on;
const pc_city_host* pc_city_host_table(void) { return s_host_on ? &s_host : NULL; }
static uint64_t s_blocks_on;                    /* the engine takes a lamp's constants for its program (ps3emu/pc_material.h) */
uint64_t* pc_stat_slot(const char* a, const char* b, const char* c, int k) { static uint64_t x; (void)a; (void)c; (void)k; return strcmp(b, PC_MATERIAL_READY) ? &x : &s_blocks_on; }
void pc_switch_add(const char* e, const char* g, const char* w, int on, pc_switch_fn f) { (void)e; (void)g; (void)w; (void)on; (void)f; }
/* The draw engine, as far as a list goes to it: the last list and what it says it leaves behind. (test_draw_blocks.c takes none.) */
static int s_lists_on;
static uint32_t *s_ops, s_ops_n, s_ops_draws, s_left_n, s_lists, s_draws_wrong;
static uint32_t s_left[PCR_FIN_MAX];
int rsx_pcr_lists_on(void) { return s_lists_on; }
uint32_t rsx_pcr_list_submit_fin(const uint32_t* ops, uint32_t n, uint32_t draws, const uint32_t (*loc)[3], const uint32_t* left, uint32_t left_n)
{
    s_ops = realloc(s_ops, (size_t)n * 4);
    if (!s_ops || left_n > PCR_FIN_MAX) return 0;
    memcpy(s_ops, ops, (size_t)n * 4);
    memcpy(s_left, left, (size_t)left_n * 4);
    s_ops_n = n; s_ops_draws = draws; s_left_n = left_n;
    uint32_t k = 0;
    for (uint32_t i = 0; i < n; i += 1 + (ops[i] & 0xFFFFFF))
        if (ops[i] >> 24 == PCR_OP_DRAW) { s_draws_wrong += k >= draws || memcmp(&ops[i + 1], loc[k], 12); k++; }
    s_draws_wrong += k != draws;
    return ++s_lists;
}
static const wws_nmod* s_module;
void wws_njob_register(int i, const wws_nmod* m) { (void)i; s_module = m; }

static uint32_t s_seed;
static uint8_t* s_m;
static uint32_t rnd(uint32_t n) { s_seed = s_seed * 1664525u + 1013904223u; return (uint32_t)((uint64_t)s_seed * n >> 32); }
static int one_in(uint32_t n) { return rnd(n) == 0; }
static float between(float a, float b) { return a + (b - a) * (float)rnd(1u << 24) / (float)(1u << 24); }
static void w8(uint32_t a, uint32_t v) { s_m[a] = (uint8_t)v; }
static void w16(uint32_t a, uint32_t v) { w8(a, v >> 8); w8(a + 1, v); }
static void w32(uint32_t a, uint32_t v) { put(s_m + a, 0, v); }
static void wf(uint32_t a, float f) { uint32_t v; memcpy(&v, &f, 4); w32(a, v); }
static void wv(uint32_t a, float x, float y, float z, float w) { wf(a, x); wf(a + 4, y); wf(a + 8, z); wf(a + 12, w); }
static void whalf(uint32_t a, float f)
{
    uint32_t v;
    memcpy(&v, &f, 4);
    w16(a, f == 0 ? 0 : (v >> 13) - (112u << 10));
}
static void noise(uint32_t a, uint32_t size) { for (uint32_t i = 0; i < size; i += 4) w32(a + i, rnd(~0u)); }
static void turned(float* m, float size)                    /* a rotation, three columns */
{
    const float a = between(0, 6.28f), b = between(-1, 1), ca = cosf(a) * size, sa = sinf(a) * size, cb = cosf(b), sb = sinf(b);
    const float r[9] = { ca, sa, 0, -sa * cb, ca * cb, sb * size, sa * sb, -ca * sb, cb * size };
    memcpy(m, r, sizeof r);
}

enum { PLAIN, FULL, LAMPS };
static const uint8_t s_anim_bytes[10] = { 0x18, 0x20, 0xC, 0x18, 4, 8, 0xC, 0x10, 4, 0x20 };

static void make_view(const float* camera)
{
    enum { V = A_VIEW };
    const float near = 0.3f, far = 5000;
    const float p[16] = { 1.3f, 0, 0, 0, 0, 2.1f, 0, 0, 0, 0, -far / (far - near), -1, 0, 0, -far * near / (far - near), 0 };
    float m[9];
    for (uint32_t i = 0; i < 768; i += 4) wf(V + i, between(-1, 1));
    const uint32_t head[12] = { A_DIR, A_DIR_END, A_COUNTER, (uint32_t)IO_COMMANDS, A_RECORDS, A_REC_COUNTER, A_PROGRAMS, A_FP_COUNTER,
                                (uint32_t)IO_PROGRAMS, A_END, A_CAMERA, 1234 };
    for (uint32_t i = 0; i < 12; i++) w32(V + i * 4, head[i]);
    turned(m, 1);
    for (uint32_t i = 0; i < 16; i++) wf(V + IN_PROJ + 4 * i, p[i]);
    for (uint32_t c = 0; c < 4; c++)
        for (uint32_t r = 0; r < 4; r++) {
            float s = c == 3 ? p[12 + r] : 0;
            for (uint32_t k = 0; c < 3 && k < 3; k++) s += p[k * 4 + r] * m[c + 3 * k];
            wf(V + IN_VIEWPROJ + 16 * c + 4 * r, s);
        }
    wv(V + IN_CAMERA, camera[0], camera[1], camera[2], 0);
    wv(V + IN_POINT, 0, 0, 0, 1);
    wv(V + IN_EYE, 0, 0, 0, 1);
    wf(V + IN_NEAR, near); wf(V + IN_FAR, far); wf(V + IN_EYE_SIZE, 0.5f);
    wf(V + IN_TIME, between(0, 500)); wf(V + IN_BLEND, between(0, 100)); w32(V + IN_COLOUR, rnd(~0u)); wf(V + IN_FADE, between(0, 1));
    w8(V + IN_FOG_SHEET_ON, rnd(2)); w8(V + IN_FOG_PLANE_ON, rnd(2));
    w32(V + 0x1D0, 4); w32(V + 0x1D4, 8); w32(V + 0x1D8, 77);
    noise(V + 0x1DC, 44 * 4);
    wf(V + IN_LAMP_NEAR, 200); wf(V + IN_LAMP_FAR, 2500);
}

/* The class (addresses as in the job's buffer: 0x300 on), and the kinds of its animations. Their number. */
static uint32_t make_class(int kind, uint32_t* anim)
{
    enum { C = A_CLASS - 0x300 };
    for (uint32_t i = 0x300; i < 0x580; i += 4) w32(C + i, ~0u);
    w32(C + 0x300, 1 + rnd(20));                            /* level of detail */
    w8(C + 0x304, kind == PLAIN); w8(C + 0x305, kind == LAMPS); w8(C + 0x306, one_in(4)); w8(C + 0x307, one_in(3));
    w32(C + 0x308, one_in(4) ? 1u << 24 : 0);
    const uint32_t textures = kind == PLAIN && rnd(2) ? 0 : rnd(6), constants_n = kind == PLAIN && !textures ? 0 : rnd(8);
    for (uint32_t i = 0; i < textures; i++) { w32(C + IN_TEX + 8 * i, i * 2 + rnd(2)); w32(C + IN_TEX + 4 + 8 * i, rnd(6)); }
    w32(C + IN_TEX_N, textures); w32(C + IN_CONST_N, constants_n);
    for (uint32_t i = 0, in_program = 0; i < constants_n; i++) {
        uint32_t type = rnd(6), to = 200 + 4 * i;
        if (kind == LAMPS && in_program < 6 && one_in(3)) { type = rnd(2) ? 11 : 6 + rnd(4); to = in_program; in_program += 3; }
        w32(C + IN_CONST + 12 * i, type); w32(C + IN_CONST + 4 + 12 * i, to); w32(C + IN_CONST + 8 + 12 * i, rnd(type == 5 || type == 11 ? 14 : 22));
    }
    static const uint32_t regs[5] = { 12, 11, 308, 312, 316 };
    for (uint32_t i = 0; i < 5; i++) if (rnd(4)) w32(C + 0x448 + 4 * i, regs[i]);
    const uint32_t anims = rnd(2) ? 0 : 1 + rnd(2);
    uint32_t size = 4 + 9 * 44 + 24 * 4;
    w32(C + 0x45C, 9); w32(C + 0x460, 24); w32(C + IN_ANIM_N, anims);
    for (uint32_t i = 0; i < anims; i++) {
        anim[i] = rnd(10);
        if (size + s_anim_bytes[anim[i]] > 510) anim[i] = 4;
        size += s_anim_bytes[anim[i]];
        w32(C + IN_ANIM + 4 * i, anim[i]);
    }
    w32(C + IN_MAT_SIZE, size);
    w8(C + 0x480, 1 + rnd(6));                              /* the vertex layout */
    for (uint32_t i = 0; i < 6; i++) { w8(C + 0x481 + i, i); w8(C + 0x487 + i, rnd(3)); w8(C + 0x48D + i, rnd(16) * 4); }
    w32(C + 0x494, rnd(2) ? 0x27 : 0x20);
    w32(C + 0x49C, 0); if (rnd(2)) w32(C + 0x498, 4); if (rnd(2)) w32(C + 0x4A0, 8);
    static const uint16_t numbers[8] = { 0x4A8, 0x4AC, 0x4B0, 0x4B4, 0x4B8, 0x4BC, 0x4C0, 0x4CC };
    for (uint32_t i = 0; i < 8; i++) if (rnd(3)) w32(C + numbers[i], 20 + 4 * i);
    if (kind == LAMPS) {                                    /* the lamps' values: registers, or places in the program */
        static const uint16_t asked[5] = { IN_LAMP_COLOUR, IN_LAMP_PLACE, IN_LAMP_BOX, IN_LAMP_CONE, IN_LAMP_SHADOW };
        static const uint16_t with[6] = { IN_LAMP_REACH, IN_LAMP_EXTRA, IN_LAMP_DIR, IN_LAMP_UP, IN_LAMP_TO_BOX, IN_LAMP_FROM_BOX };
        static const uint8_t place[6] = { 14, 15, 16, 17, 18, 21 };
        const int program = (int)rnd(2);
        for (uint32_t i = 0; i < 5; i++) if (rnd(3)) w32(C + asked[i] + (program ? 4 : 0), program ? 6 + i : 60 + 12 * i);
        for (uint32_t i = 0; i < 6; i++) { w32(C + with[i], 140 + 4 * i); w32(C + with[i] + 4, place[i]); }
        if (!program && one_in(3)) for (uint32_t i = 0; i < 5; i++) w32(C + 0x520 + 4 * i, 180 + 4 * i);     /* a beam */
        if (!program) w32(C + IN_LAMP_COLOUR, 60);
    }
    wf(C + 0x538, rnd(4) ? 0.8f : 0); w32(C + 0x53C, 0x00240000);
    w32(A_SHARE, 1 + rnd(3)); w32(A_SHARE + 4, rnd(2));
    return anims;
}

/* 24 constants in a program of PROGRAM bytes, the first eight in two places each: every instruction has one behind it. In some worlds
 * one of them has its (only) place where an instruction stands: s_odd its number, s_odd_place where. One world in five has a branch. */
static uint32_t s_odd, s_odd_place;
static void make_program(void)
{
    s_odd = one_in(6) ? 8 + rnd(16) : 24;
    s_odd_place = 2 * (s_odd + 8);
    w32(A_USES, PROGRAM);
    for (uint32_t i = 0, at = 0x78, place = 1; i < 24; i++) {
        w32(A_USES + 0x18 + 4 * i, at);
        w16(A_USES + at, i < 8 ? 2 : 1);
        w16(A_USES + at + 2, i == s_odd ? place - 1 : place); place += 2;
        if (i < 8) { w16(A_USES + at + 4, place); place += 2; }
        at += i < 8 ? 8 : 4;
    }
    for (uint32_t i = 0; i < 3072; i += 4) w32(A_TABLE + i, rnd(~0u) & 0x7F7FFFFF);
    const uint32_t kinds = rnd(4), branch = one_in(5) ? rnd(PROGRAM / 32) : ~0u;          /* (a few programs, each in many worlds) */
    for (uint32_t i = 0; i < PROGRAM / 32; i++) {
        const uint32_t w[4] = { i * 0x01234560u + kinds * 0x10u + (i == PROGRAM / 32 - 1), (i & 3) == 1 ? 0x1C9C802 : 0x1C9C801,
                                i == branch ? 0x80000002 : (i & 3) == 2 ? 2 : 0, (i & 3) % 3 ? 1 : 2 };
        for (uint32_t k = 0; k < 4; k++) pc_program_put(s_m + A_TABLE + 32 * i + 4 * k, w[k]);
    }
}

static void make_materials(uint32_t n, const uint32_t* anim, uint32_t anims)
{
    for (uint32_t k = 0; k < n; k++) {
        const uint32_t a = A_MATERIAL + 512 * k, numbers = a + 4 + 9 * 44;
        noise(a, 4 + 9 * 44);
        for (uint32_t i = 0; i < 24; i++) wf(numbers + 4 * i, rnd(3) ? (float)rnd(3) : between(-4, 4));
        for (uint32_t i = 0, at = numbers + 96; i < anims; at += s_anim_bytes[anim[i++]])
            switch (anim[i]) {
            case 0: case 1:
                wf(at, between(-1, 1)); wf(at + 4, rnd(3) ? between(-1, 1) : 0); w32(at + 8, rnd(2)); wf(at + 12, rnd(2) ? 0 : between(0.1f, 2));
                wf(at + 16, 0.25f); wf(at + 20, 0.5f);
                if (anim[i]) { wf(at + 24, 4); wf(at + 28, 8); }
                break;
            case 2: wf(at, between(-1, 1)); wf(at + 4, between(-1, 1)); w32(at + 8, rnd(2)); break;
            case 3: for (uint32_t q = 0; q < 6; q++) wf(at + 4 * q, between(0, 0.5f)); break;
            case 4: w32(at, rnd(4)); break;
            case 5: w32(at, 4); w32(at + 4, 8); break;
            case 6: for (uint32_t q = 0; q < 3; q++) wf(at + 4 * q, between(0, 1)); break;
            case 7: wv(at, 1, 3, 4, 4); break;
            case 8: w32(at, rnd(3)); break;
            case 9: for (uint32_t q = 0; q < 8; q++) w32(at + 4 * q, 4 + 4 * rnd(3)); break;
            }
    }
}

static void make_objects(int kind, const float* camera, uint32_t objects, uint32_t geoms)
{
    for (uint32_t k = 0; k < geoms; k++) {
        const uint32_t a = A_GEOM + 128 * k, triangles = 1 + rnd(rnd(3) ? 900 : 60), parts = 1 + rnd(9);
        w16(a + 4, triangles);
        for (uint32_t i = 0; i < 12; i += 4) { wf(a + 0x10 + i, between(-8, 0)); wf(a + 0x1C + i, between(0.1f, 8)); wf(a + 0x28 + i, rnd(2) ? 0 : between(-4, 4)); }
        for (uint32_t i = 0x34; i < 0x70; i += 4) w32(a + i, 0x10000 + rnd(0x7000000) * 16);
        w32(a + 0x58, A_PARTS + 1024 * k); w32(a + 0x60, 0); w32(a + 0x64, (1u << parts) - 1);
        for (uint32_t i = 0; i < triangles; i++) w8(A_PARTS + 1024 * k + i, i * parts / triangles);
    }
    for (uint32_t k = 0; k < objects; k++) {
        const uint32_t o = A_OBJECT + 32 * k, in = A_INSTANCE + 32 * k, pl = A_PLACED + 48 * k, lo = A_LOCAL + 64 * k;
        const uint32_t same = k && one_in(3) ? k - 1 : k;   /* now and then the matrices of the object before */
        float a[9], b[9];
        turned(a, between(0.5f, 2)); turned(b, 1);
        w8(o, rnd(8) | (one_in(4) ? 16 : 0) | (one_in(9) ? 8 : 0) | (one_in(6) ? 32 : 0) | (one_in(12) ? 64 : 0));
        w8(o + 1, rnd(256)); w8(o + 2, rnd(64)); w8(o + 3, rnd(3) << 5 | rnd(32));
        w32(o + 4, (A_GEOM + 128 * rnd(geoms)) | 1u << rnd(4)); w32(o + 8, A_PLACED + 48 * same); w32(o + 12, A_LOCAL + 64 * same);
        noise(o + 0x14, 12);
        for (uint32_t r = 0; r < 3; r++) wv(pl + 16 * r, a[3 * r], a[3 * r + 1], a[3 * r + 2], between(-3, 3));
        for (uint32_t c = 0; c < 3; c++) wv(lo + 16 * c, b[3 * c], b[3 * c + 1], b[3 * c + 2], 0);
        const float x = camera[0] + between(-900, 900), y = camera[1] + between(-900, 900), z = camera[2] + between(-60, 60);
        wv(lo + 48, x, y, z, 1);
        noise(in, 32);
        w8(in, one_in(12));                                 /* switched off */
        if (kind == LAMPS) {
            w8(in + 1, rnd(3));
            for (uint32_t i = 2; i < 8; i += 2) whalf(in + i, between(0, 4));
            whalf(in + 8, between(0.5f, 2)); w16(in + 10, 0);
            wf(in + 0xC, between(0.5f, 5)); wf(in + 0x10, between(6, 40)); wf(in + 0x14, between(0, 1)); wf(in + 0x18, between(0.3f, 0.95f)); wf(in + 0x1C, between(0.1f, 2));
        } else { w32(in + 0x18, 0); w32(in + 0x1C, rnd(3) ? ~0u : rnd(1024)); }      /* the parts that are visible */
    }
}

static int make_world(uint8_t* mem, uint32_t seed)
{
    const int kind = (int)(seed % 3);
    s_m = mem;
    s_seed = seed * 7919u + 1u;
    memset(mem, 0, A_COMMANDS);
    memset(mem + A_RECORDS, 0, A_PROGRAMS - A_RECORDS);
    const float camera[3] = { between(-3000, 3000), between(-3000, 3000), between(-50, 300) };
    uint32_t anim[2] = { 0, 0 };
    make_view(camera);
    const uint32_t anims = make_class(kind, anim), materials = 1 + rnd(12), geoms = 1 + rnd(30), objects = 1 + rnd(300), entries = 1 + rnd(20);
    noise(A_SHEET, 9216);
    make_program();
    make_materials(materials, anim, anims);
    make_objects(kind, camera, objects, geoms);
    for (uint32_t k = 0, to = A_ITEMS; k < entries; k++, to = (to + 15) & ~15u) {
        const uint32_t e = A_DIR + 256 * k;
        uint32_t n = 0, material = rnd(materials);
        w32(e, A_CAMERA); w32(e + 4, rnd(3) ? 1234 : 1233); w8(e + 8, one_in(3)); w32(e + 12, to);
        for (uint32_t i = 0; i < 100; i++) { n += rnd(3) ? 0 : rnd(50); w16(e + 0x10 + 2 * i, n); }
        for (uint32_t i = 0; i < n; i++, to += 12) {
            const uint32_t o = rnd(objects);
            if (rnd(2)) material = rnd(materials);
            w32(to, A_MATERIAL + 512 * material); w32(to + 4, A_OBJECT + 32 * o); w32(to + 8, A_INSTANCE + 32 * o);
        }
    }
    w32(A_DIR_END, A_DIR + 256 * entries);
    w32(A_COUNTER, A_COMMANDS); w32(A_REC_COUNTER, A_RECORDS); w32(A_FP_COUNTER, A_PROGRAMS);
    const uint32_t piece[12] = { 768, A_VIEW, 640, A_CLASS, 16, A_SHARE, 9216, A_SHEET, 256, A_USES, 3072, A_TABLE };
    for (uint32_t i = 0; i < 12; i++) w32(A_LIST + 4 * i, kind != LAMPS && i >= 8 ? 0 : piece[i]);
    w32(A_PARAMS + 8, A_RESULT);
    return kind;
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The PC's way, and the comparison                                                                                   */
/* ------------------------------------------------------------------------------------------------------------------ */
static const uint8_t* t_read(wws_njob* n, uint32_t ea, uint32_t size) { (void)n; return spu_native_ea_ok(ea, size) ? vm_base + ea : NULL; }
/* What the job writes when it is checked, with its marks */
enum { KEPT = 16384, KEPT_BYTES = 32 << 20 };
static struct { uint32_t ea, size, at; int marked; } s_kept[KEPT];
static uint32_t s_kept_n, s_kept_bytes;
static uint8_t *s_kept_data, *s_kept_marks;
static uint32_t s_sent;             /* PUTs */
static void t_put(wws_njob* n, uint32_t ea, const uint8_t* p, uint32_t size, const uint8_t* marks)
{
    s_sent++;
    if (s_kept_data && (!n->job || n->capture) && s_kept_n < KEPT && s_kept_bytes + size <= KEPT_BYTES) {
        s_kept[s_kept_n].ea = ea; s_kept[s_kept_n].size = size; s_kept[s_kept_n].marked = marks != NULL; s_kept[s_kept_n++].at = s_kept_bytes;
        memcpy(s_kept_data + s_kept_bytes, p, size);
        if (marks) memcpy(s_kept_marks + s_kept_bytes, marks, size);
        s_kept_bytes += size;
    }
    if (spu_native_ea_ok(ea, size) && !(ea & 15)) memcpy(vm_base + ea, p, size);
}
static uint32_t t_add(wws_njob* n, uint32_t ea, uint32_t v)
{
    (void)n;
    const uint32_t old = be32(vm_base + ea);
    put(vm_base + ea, 0, old + v);
    return old;
}
static void t_line(wws_njob* n, uint32_t ea, void (*fn)(uint8_t*, void*), void* arg) { (void)n; fn(vm_base + (ea & ~127u), arg); }
enum { REPLAY, GAME, CHECK, DIRECT };
static int pc_way(uint8_t* mem, int how)
{
    static wws_job job;
    static wws_njob n;
    vm_base = mem;
    memset(&n, 0, sizeof n);
    s_lists_on = how == DIRECT;
    n.job = how != REPLAY ? &job : NULL; n.capture = how == CHECK; n.read = t_read; n.put = t_put; n.atomic_add = t_add; n.line_update = t_line;
    n.buf[0].used = n.buf[0].load = n.buf[0].list = 1; n.buf[0].ea = A_LIST; n.buf[0].size = 48;
    n.params = mem + A_PARAMS; n.params_len = 32;
    return run_lists(&n);
}

/* What the GPU knows, read from the commands up to the next draw */
typedef struct { const uint8_t* mem; uint32_t at, end, runs, regs[2048], value[512][4], run[600][2]; uint8_t has[512]; } gpu_t;
static int next_draw(gpu_t* g)
{
    enum { CONSTANTS = 0x1EFC, BEGIN = 0x1808, INDICES = 0x1824 };
    for (;;) {
        const uint32_t v = be32(g->mem + g->at), n = v >> 18 & 0x7FF, method = v & 0x3FFFC, a = g->at + 4;
        if (v == 0x20000) return 0;
        if (v >> 29 == 1) { g->at = (v & 0x1FFFFFFF) - ((uint32_t)IO_COMMANDS & 0x1FFFFFFF); g->at = (g->at & 0xFFFFFFF); continue; }
        g->at = a + n * 4;
        for (uint32_t i = 0; i < n; i++) {
            const uint32_t w = be32(g->mem + a + i * 4);
            if (method == CONSTANTS) {
                const uint32_t to = be32(g->mem + a) + (i - 1) / 4;
                if (i) { g->value[to & 511][(i - 1) & 3] = w; g->has[to & 511] = 1; }
            } else if (method == INDICES) {                 /* neighbours are one run */
                const uint32_t first = w & 0xFFFFFF, end = first + (w >> 24) + 1;
                if (g->runs && g->run[g->runs - 1][1] == first) g->run[g->runs - 1][1] = end;
                else { g->run[g->runs][0] = first; g->run[g->runs++][1] = end; }
            } else if (method == BEGIN) {
                if (w) g->runs = 0; else { g->end = g->at; return 1; }
            } else g->regs[(v & 0x40000000 ? method : method + i * 4) >> 2 & 2047] = w;
        }
    }
}

/* The same from the words of a list, up to the draw that has `runs` runs; -1: something in it is wrong. */
static int next_draw_op(gpu_t* g, const uint32_t* w, uint32_t words, uint32_t runs)
{
    g->runs = 0;
    while (g->at < words) {
        const uint32_t* const p = w + g->at + 1;
        const uint32_t op = p[-1] >> 24, n = p[-1] & 0xFFFFFF;
        g->at += 1 + n;
        if (g->at > words) return -1;
        if (op == PCR_OP_REGS) {
            if (n != 1 + 2 * p[0]) return -1;
            for (uint32_t i = 0; i < p[0]; i++) { if (p[1 + 2 * i] >= 0x2000 || (p[1 + 2 * i] & 3)) return -1; g->regs[p[1 + 2 * i] >> 2] = p[2 + 2 * i]; }
        } else if (op == PCR_OP_CONST) {
            if (n != 2 + 4 * p[1] || p[0] + p[1] > 512) return -1;
            memcpy(g->value[p[0]], p + 2, p[1] * 16);
            memset(g->has + p[0], 1, p[1]);
        } else if (op == PCR_OP_DRAW) {
            if (n != 4) return -1;
            if (!g->runs) { g->regs[0x181C / 4] = p[0]; g->regs[0x1820 / 4] = p[1]; }
            g->run[g->runs][0] = (p[0] - g->regs[0x181C / 4]) / 2;
            g->run[g->runs][1] = g->run[g->runs][0] + p[2];
            if (++g->runs == runs) return 1;
        } else return -1;
    }
    return 0;
}

static double s_worst;
static int near_enough(uint32_t a, uint32_t b, double largest)
{
    float x, y;
    if (a == b) return 1;
    memcpy(&x, &a, 4); memcpy(&y, &b, 4);
    if (!(fabs(x) < 1e30 && fabs(y) < 1e30)) return 0;
    const double off = fabs((double)x - y) / largest;
    if (off >= 2e-3) return 0;
    if (off > s_worst) s_worst = off;
    return 1;
}

static int same_numbers(const uint32_t* a, const uint32_t* b, int n)
{
    double largest = 1e-9;
    for (int k = 0; k < n; k++) { float f; memcpy(&f, &a[k], 4); if (fabsf(f) > largest && fabsf(f) < 1e30f) largest = fabsf(f); }
    for (int k = 0; k < n; k++) if (!near_enough(a[k], b[k], largest)) return 0;
    return 1;
}

/* How many numbers of a register (or of a program constant, 512 on) mean anything: the rest is what lay behind them. */
static void meant(const uint8_t* mem, uint8_t* numbers)
{
    const uint8_t* const c = mem + A_CLASS - 0x300;
    static const uint16_t part[3][2] = { { IN_LAMP_EXTRA, 1 }, { IN_LAMP_BOX, 3 }, { IN_LAMP_CONE, 3 } };
    memset(numbers, 4, 768);
    for (uint32_t i = 0; i < be32(c + IN_CONST_N); i++) {
        const uint32_t type = be32(c + IN_CONST + 12 * i), to = be32(c + IN_CONST + 4 + 12 * i);
        if (type < 4) numbers[to] = (uint8_t)(type + 1); else if (type >= 6 && type < 10) numbers[512 + to] = (uint8_t)(type - 5);
    }
    for (int i = 0; i < 3; i++) {
        const uint32_t reg = be32(c + part[i][0]), place = be32(c + part[i][0] + 4);
        if (reg < 512) numbers[reg] = (uint8_t)part[i][1];
        if (place < 256) numbers[512 + place] = (uint8_t)part[i][1];
    }
}

static int same_state(const gpu_t* a, const gpu_t* b, const uint8_t* numbers)
{
    enum { PROGRAM_AT = 0x8E4 / 4, DEPTH_NEAR = 0x384 / 4 };
    for (uint32_t i = 0; i < 2048; i++) {
        if (a->regs[i] == b->regs[i] || i == PROGRAM_AT || i == 0x1FD8 / 4) continue;
        if (i - DEPTH_NEAR > 1 || !near_enough(a->regs[i], b->regs[i], 1)) return 0;
    }
    for (uint32_t i = 0; i < 512; i++) {
        if (a->has[i] != b->has[i] || !same_numbers(a->value[i], b->value[i], numbers[i])) return 0;
    }
    return 1;
}
/* The program a draw has: where it stands, or put together from its constants. s_blocks: how many of those; s_blocks_bad: the copy behind
 * one (PS3_PC_MATERIALS=2) says something else, or two blocks have one number. */
static uint32_t s_blocks, s_blocks_bad, s_block_last;
static const uint8_t* program_of(const gpu_t* g, uint8_t* room)
{
    const uint8_t* const at = g->mem + (g->regs[0x8E4 / 4] & ~3u) - (uint32_t)IO_PROGRAMS;
    const pc_constant_block* const b = pc_block_at(at);
    if (!b) return at;
    const pc_fragment_program* const p = b->program;
    s_blocks++;
    if (b->count != p->count || p->bytes != PROGRAM || p->id < PC_PROGRAM_JOBS) { s_blocks_bad++; return at; }
    memcpy(room, p->code, PROGRAM);
    for (uint32_t r = 0; r < p->count; r++) for (uint32_t k = 0; k < 4; k++) pc_program_put(room + 16 * p->place[r] + 4 * k, b->rows[r][k]);
    s_blocks_bad += b->full && memcmp(room, at + b->full, PROGRAM);
    s_block_last = b->serial;
    return room;
}
static int same_program(const gpu_t* a, const gpu_t* b, const uint8_t* numbers)
{
    static uint8_t room[2][PROGRAM];
    const uint32_t p = a->regs[0x8E4 / 4], q = b->regs[0x8E4 / 4];
    if (!p || !q) return p == q;
    const uint8_t *const of_a = program_of(a, room[0]), *const of_b = program_of(b, room[1]);
    for (uint32_t place = 0; place < PROGRAM / 16; place++) {
        const uint32_t row = place / 2, which = s_odd < 24 && place == s_odd_place ? s_odd : !(place & 1) ? 24 : row < 16 ? row / 2 : row - 8;
        uint32_t x[4], y[4];
        for (uint32_t i = 0; i < 4; i++) {
            x[i] = be32(of_a + place * 16 + i * 4);
            y[i] = be32(of_b + place * 16 + i * 4);
            x[i] = x[i] << 16 | x[i] >> 16; y[i] = y[i] << 16 | y[i] >> 16;
        }
        if (!same_numbers(x, y, numbers[512 + which])) return 0;
    }
    return 1;
}

/* The runs of a draw whose record (the SPU's way) names the parts that are visible */
static uint32_t visible_runs(const uint8_t* mem, const uint8_t* record, uint32_t run[][2])
{
    uint32_t n = 0;
    const uint32_t triangles = be16(record + 96) / 3;
    const uint8_t* const parts = mem + be32(record + 88);
    for (uint32_t i = 0; i < triangles; i++) {
        if (!(be32(record + (parts[i] < 32 ? 68 : 64)) >> (parts[i] & 31) & 1)) continue;
        if (n && run[n - 1][1] == i * 3) run[n - 1][1] += 3;
        else { run[n][0] = i * 3; run[n++][1] = i * 3 + 3; }
    }
    return n;
}

#ifndef REAL_LINES
/* The engine's check: every PUT with its marks against what the SPU's way left there. By how much its floats are off, and which word is
 * more than that: a whole one, or a float beyond the module's limits. */
#define NB32(p) be32(p)
#include "differ.inc"
static uint32_t s_words, s_floats, s_nobodys, s_beyond;
static wws_ndiff s_off;
static int same_puts(const uint8_t* spu, uint32_t world)
{
    int bad = 0;
    for (uint32_t k = 0; k < s_kept_n; k++) {
        const uint32_t ea = s_kept[k].ea, size = s_kept[k].size;
        uint8_t *const mine = s_kept_data + s_kept[k].at, *const marks = s_kept[k].marked ? s_kept_marks + s_kept[k].at : NULL;
        if (!spu_native_ea_ok(ea, size)) continue;
        for (uint32_t i = 0; i < size; i += 4) {
            const uint32_t m = marks ? marks[i + 2] : 0;     /* (a program's constant: the half with the exponent) */
            s_words++; s_floats += m == WWS_DC_FLOAT || m == WWS_DC_HALF; s_nobodys += m == 1;
        }
        for (uint32_t from = 0; from < size;) {
            const uint32_t at = from + wws_njob_differ(s_module, mine + from, spu + ea + from, size - from, marks ? marks + from : NULL, &s_off);
            if (at >= size) break;
            const uint32_t w = at & ~3u;
            if (marks && marks[at]) s_beyond++;
            else if (bad++ < 3) printf("world %u: PUT %u of %u, %08X size 0x%X +0x%X: %08X, the SPU's way %08X\n", world, k + 1, s_kept_n, ea, size, w, be32(mine + w), be32(spu + ea + w));
            from = w + 4;
        }
    }
    return bad;
}

/* The stencil value of every draw, front and back, and whether a texture like the water's is bound, from the commands or from the list.
 * How many draws, -1: more than there is room for */
enum { STENCILS = 1 << 16, WAVES_FORMAT = 0x00079529, WAVES_SIZE = 0x00400040 };
static uint32_t waves_bound(const gpu_t* g)
{
    uint32_t on = 0;
    for (uint32_t u = 0; u < 16; u++) on |= g->regs[(0x1A04 + 32 * u) / 4] == WAVES_FORMAT && g->regs[(0x1A18 + 32 * u) / 4] == WAVES_SIZE;
    return on;
}
static int stencils(const uint8_t* mem, int direct, uint32_t (*out)[3])
{
    static gpu_t g;
    int n = 0;
    memset(&g, 0, sizeof g);
    if (!direct) {
        g.mem = mem; g.at = be32(mem + A_RESULT);
        while (g.at && next_draw(&g)) { if (n == STENCILS) return -1; out[n][2] = waves_bound(&g); out[n][0] = g.regs[0x334 / 4]; out[n++][1] = g.regs[0x354 / 4]; }
        return n;
    }
    for (uint32_t i = 0; i < s_ops_n; i += 1 + (s_ops[i] & 0xFFFFFF)) {
        const uint32_t* const p = s_ops + i + 1;
        if (p[-1] >> 24 == PCR_OP_REGS) for (uint32_t k = 0; k < p[0]; k++) g.regs[p[1 + 2 * k] >> 2 & 2047] = p[2 + 2 * k];
        if (p[-1] >> 24 != PCR_OP_DRAW) continue;
        if (n == STENCILS) return -1;
        out[n][2] = waves_bound(&g); out[n][0] = g.regs[0x334 / 4]; out[n++][1] = g.regs[0x354 / 4];
    }
    return n;
}
/* PS3_PC_MOVING_TEX: with a temporal method on, the things of a class that moves a texture have the bit in their stencil value, wherever
 * they write one, and so have those whose material has the water's waves, its own or as one of the game's four; nothing else has it, and
 * the game's own three bits are what they were. */
static uint32_t s_with_bit, s_without_bit, s_with_waves;
static int slides_right(uint8_t* mem, uint32_t world)
{
    static uint32_t was[STENCILS][3], is[STENCILS][3];
    int bad = 0;
    for (int how = GAME; how <= DIRECT; how += DIRECT - GAME) {
        int n[2];
        uint32_t lists = 0;
        const uint8_t* const c = mem + A_CLASS - 0x300;
        for (int on = 0; on < 2; on++) {
            (void)make_world(mem, world);
            static const uint8_t kinds[7] = { 0, 1, 2, 3, 6, 8, 4 };
            s_m = mem;
            w32(A_CAMERA + 0x284, 1); w8(A_CAMERA + 0x2C2, 1);
            if (world & 2) w32(A_CLASS - 0x300 + IN_FLAGS, 0x27);       /* (made-up classes seldom have all of it) */
            if (world & 4) { w32(A_CLASS - 0x300 + IN_ANIM_N, 1); w32(A_CLASS - 0x300 + IN_ANIM, kinds[world / 8 % 7]); }
            if (world & 32) {                                           /* every other material, and one of the game's four textures */
                for (uint32_t k = 0; k < 64; k++) {
                    if (k & 1) { const uint32_t t = A_MATERIAL + 512 * k + 4 + 44 * (k / 2 % 6); w32(t + 4, WAVES_FORMAT); w32(t + 0x18, WAVES_SIZE); }
                    if (world & 4 && world / 8 % 7 == 6) w32(A_MATERIAL + 512 * k + 4 + 9 * 44 + 96, k / 2 % 4);
                }
                w32(A_VIEW + 0x1DC + 44 * 2 + 4, WAVES_FORMAT); w32(A_VIEW + 0x1DC + 44 * 2 + 0x18, WAVES_SIZE);
            }
            s_host_on = on; lists = s_lists;
            if (!pc_way(mem, how)) { s_host_on = 0; return 1; }
            s_host_on = 0;
            n[on] = stencils(mem, s_lists != lists, on ? is : was);
        }
        int moves = 0;
        for (uint32_t i = 0; i < be32(c + IN_ANIM_N); i++) { const uint32_t k = be32(c + IN_ANIM + 4 * i); moves |= k <= 3 || k == 7; }
        const int writes = !c[IN_KIND_A] && !c[IN_KIND_A + 1] && (be32(c + IN_FLAGS) & 7), by_class = moves && (int32_t)be32(c + IN_REG_A) >= 0;
        bad += n[0] != n[1] || n[0] < 0;
        for (int i = 0; i < n[0] && i < n[1]; i++) {
            const uint32_t bit = writes && (by_class || is[i][2]) ? TITLE_STENCIL_SLIDES : 0;
            s_with_waves += writes && is[i][2] && !by_class;
            bad += is[i][0] != (was[i][0] | bit) || is[i][1] != (was[i][1] | bit) || (was[i][0] | was[i][1]) & TITLE_STENCIL_SLIDES;
            if (bit) s_with_bit++; else s_without_bit++;
        }
    }
    if (bad) printf("world %u: %d stencil values of things with a moving texture\n", world, bad);
    return bad;
}

int main(int argc, char** argv)
{
    const uint32_t worlds = argc > 1 ? (uint32_t)atoi(argv[1]) : 1000;
    uint8_t* const spu = _mm_malloc(MEM, 65536), *const pc = _mm_malloc(MEM, 65536);
    static gpu_t a, b;
    uint32_t draws = 0, by_runs = 0, gone = 0, lamps_apart = 0, bad = 0, by_lists = 0, kept = 0, index_places = 0;
    g_spu_coh_bitmap = calloc(1, 1 << 22);
    memset(g_vm_page_bitmap, 0xFF, sizeof g_vm_page_bitmap);
    s_kept_data = malloc(KEPT_BYTES); s_kept_marks = malloc(KEPT_BYTES);
    for (uint32_t w = 0; w < worlds * 4; w++) {
        const int how = (int)(w % 4), live = how == GAME || how == DIRECT, kind = make_world(spu, w / 4 + 1);
        (void)make_world(pc, w / 4 + 1);
        const uint32_t lists = s_lists;
        s_blocks_on = w / 4 % 5 != 4;
        s_kept_n = s_kept_bytes = 0;
        if (!spu_way(spu, kind == LAMPS) || !pc_way(pc, how)) { printf("world %u: not taken\n", w / 4 + 1); bad++; continue; }
        bad += same_puts(spu, w / 4 + 1) != 0;
        const uint8_t *const p = spu + A_RESULT, *const q = pc + A_RESULT;
        if (be32(p + 8) != be32(q + 8) || memcmp(p + 20, q + 20, 12) || (be32(p + 8) && !be32(q)) || (!live && memcmp(p, q, 32))) {
            printf("world %u: another result\n", w / 4 + 1); bad++; continue;
        }
        const int direct = s_lists != lists;                /* no commands, a list; else the job kept to the commands */
        if (how == DIRECT && be32(p + 8)) { by_lists += direct; kept += !direct; }
        if (!be32(q)) continue;                             /* nothing to draw (and in the game then no list) */
        uint8_t numbers[768];
        const uint8_t* record = spu + A_RECORDS;
        meant(spu, numbers);
        memset(&a, 0, sizeof a); memset(&b, 0, sizeof b);
        a.mem = spu; a.at = be32(p); b.mem = pc; b.at = direct ? 0 : be32(q);
        if (direct && (be32(pc + be32(q)) != 0x80100 || be32(pc + be32(q) + 4) != PCR_TOKEN_MAGIC || be32(pc + be32(q) + 8) != s_lists ||
                       be32(pc + be32(q) + 12) != 0x20000 || be32(q + 4) != 12 || be32(pc + A_COUNTER) - be32(q) != BLOCK)) {
            printf("world %u: the list's place\n", w / 4 + 1); bad++; continue;
        }
        int as_the_spu = 1;
        while (next_draw(&a)) {
            draws++;
            const uint32_t of = be32(record + 92), why = of && of < a.end && of + 0x1000 > a.end ? record[103] : 0;
            if (why) record += 112;
            if (live && (why == 2 || (direct && why == 3))) {       /* parts of it are hidden, and nothing else is asked */
                by_runs++;
                a.runs = visible_runs(spu, record - 112, a.run);
                if (!a.runs) { gone++; continue; }
            }
            const int got = direct ? next_draw_op(&b, s_ops, s_ops_n, a.runs) == 1 : next_draw(&b);
            if (direct && got) {                            /* the runs count from the first one here */
                const uint32_t first = a.run[0][0];
                for (uint32_t i = 0; i < b.runs; i++) { b.run[i][0] += first; b.run[i][1] += first; }
                index_places += b.regs[0x181C / 4] - first * 2 != a.regs[0x181C / 4];
                b.regs[0x181C / 4] = a.regs[0x181C / 4];
            }
            const int same = got && a.runs == b.runs && !memcmp(a.run, b.run, a.runs * sizeof a.run[0]);
            if (same && same_state(&a, &b, numbers)) {
                if (same_program(&a, &b, numbers)) continue;
                if (live && kind == LAMPS) { lamps_apart++; continue; }         /* draw_lists.c, LIMITS: programs */
            }
            printf("world %u (%s): draw %u differs\n", w / 4 + 1, direct ? "list" : live ? "game" : how == CHECK ? "check" : "replay", draws); bad++;
            as_the_spu = 0;
            break;
        }
        if (direct && as_the_spu) {                         /* behind the last draw nothing, and what the list leaves is what it says */
            static gpu_t all, left;
            memset(&all, 0, sizeof all); memset(&left, 0, sizeof left);
            for (int got; (got = next_draw_op(&all, s_ops, s_ops_n, 1)) != 0;) if (got < 0) { bad++; break; }
            if (next_draw_op(&b, s_ops, s_ops_n, 1) || next_draw_op(&left, s_left, s_left_n, 1) || memcmp(all.regs, left.regs, sizeof all.regs) ||
                memcmp(all.value, left.value, sizeof all.value) || memcmp(all.has, left.has, sizeof all.has)) {
                printf("world %u (list): its end\n", w / 4 + 1); bad++;
            }
        }
    }
    _putenv("PS3_PC_MOVING_TEX=0.5");
    for (uint32_t w = 1; w <= worlds; w++) if (w % 3 != LAMPS) bad += slides_right(pc, w) != 0;
    printf("[%s] %u draws, %u by the runs of their visible parts (%u with none); worst number off by %.2g of its register's largest; "
           "%u lamps with a program of their own; %u wrong\n", bad ? "FAIL" : "ok", draws, by_runs, gone, s_worst, lamps_apart, bad);
    printf("     checked: %u words, %u of them floats, %u nobody's; %u floats differ, by up to %.2g relative or %.2g; %u by more than the limits\n",
           s_words, s_floats, s_nobodys, s_off.words, s_off.rel, s_off.abs, s_beyond);
    printf("     as lists: %u, %u kept to the commands; %u index lists elsewhere, %u draws told wrong\n", by_lists, kept, index_places, s_draws_wrong);
    printf("     PS3_PC_MOVING_TEX: %u draws with the bit, %u of them for the water's waves alone, %u without\n", s_with_bit, s_with_waves, s_without_bit);
    printf("     lamps' programs as their constants alone: %u, %u of them wrong\n", s_blocks, s_blocks_bad);
    return bad || index_places || s_draws_wrong || s_blocks_bad || (worlds >= 100 && (!s_blocks || !s_with_bit || !s_with_waves));
}
#endif
#endif
