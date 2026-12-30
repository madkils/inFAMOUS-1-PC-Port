/* The animation job on the game's memory (../anim_job.c) and the hanging chains (../anim_chain.c), on commands and a skeleton made up
 * here: no game, no recording.
 *   clang -std=gnu17 -O2 -march=haswell -D_CRT_SECURE_NO_WARNINGS natives/spu/tests/test_anim_job.c -o t.exe && t.exe
 * and once more with -march=x86-64-v2, the build for processors without AVX2. */
#define NATIVES_SPU_NATIVE_H            /* in place of ../native.h */
#include <immintrin.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <process.h>
__declspec(dllimport) unsigned long __stdcall WaitForSingleObject(void*, unsigned long);
__declspec(dllimport) int __stdcall CloseHandle(void*);
typedef union { uint32_t _u32[4]; __m128i v; } u128;
typedef struct spu_context { u128 gpr[128]; uint8_t ls[0x40000]; } spu_context;
static inline void ls_put_quad(spu_context* c, uint32_t a, __m128i v) { memcpy(c->ls + (a & 0x3FFF0u), &v, 16); }
static inline void spu_native_dead_ls(uint32_t lo, uint32_t hi) { (void)lo; (void)hi; }
#define NATIVE_CAT_(a, b) a##b
#define NATIVE_CAT(a, b) NATIVE_CAT_(a, b)
#define SPU_NATIVE(module, addr, fn) __attribute__((unused)) static int (*const NATIVE_CAT(s_native_, __COUNTER__))(spu_context*) = (fn);
static int g_spu_jobrec_mode;          /* 0: no job is recorded */
#include "../njob.h"
#undef SPU_NJOB
#define SPU_NJOB(module_, name_, run_, list_sets_, flags_, ...) static int (*const g_run)(wws_njob*) = (run_);
#include "../anim_module_table.c"
#include "../anim_job.c"
#define cross chain_cross              /* both files have one */
#include "../anim_chain.c"
int rsx_wt_same(rsx_wt_seen* w, const void* p, const void* kept, size_t n) { (void)w; return !memcmp(kept, p, n); }     /* nothing is watched here */
#undef cross
#define STACK scale_stack
#include "../anim_mod_scale.c"
#undef STACK
#define STACK  follow_stack
#define SOURCE follow_source
#include "../anim_mod_follow.c"
#undef STACK
#undef SOURCE

static int s_fails, s_checks;
#define CHECK(c, ...) do { s_checks++; if (!(c)) { printf("  [FAIL] "); printf(__VA_ARGS__); printf("\n"); s_fails++; } } while (0)

/* ---- the game's memory: 16 MB from 0; a thread may have one of its own ---- */
enum { MEMORY = 0x1000000 };
static uint8_t g_memory[MEMORY];
static _Thread_local uint8_t* g_mem = g_memory;
static _Thread_local uint32_t g_top = 0x100000, g_puts;
static uint32_t take_ea(uint32_t size) { const uint32_t ea = g_top; g_top += (size + 31) & ~15u; return ea; }     /* never side by side */
static void P32(uint32_t ea, uint32_t v) { v = __builtin_bswap32(v); memcpy(g_mem + ea, &v, 4); }
static void PF(uint32_t ea, float f) { uint32_t v; memcpy(&v, &f, 4); P32(ea, v); }
static void P4(uint32_t ea, float a, float b, float c, float d) { PF(ea, a); PF(ea + 4, b); PF(ea + 8, c); PF(ea + 12, d); }
static float GF(uint32_t ea) { uint32_t v; float f; memcpy(&v, g_mem + ea, 4); v = __builtin_bswap32(v); memcpy(&f, &v, 4); return f; }
static const uint8_t* fake_read(wws_njob* nj, uint32_t ea, uint32_t size) { (void)nj; return ea && ea < MEMORY && size <= MEMORY - ea ? g_mem + ea : NULL; }
static void fake_put(wws_njob* nj, uint32_t ea, const uint8_t* src, uint32_t size, const uint8_t* dc) { (void)nj; (void)dc; memcpy(g_mem + ea, src, size); g_puts++; }

/* ---- one batch: its head and commands, then pieces ---- */
typedef struct { uint32_t head, list, n, size, code; } batch_t;
#define WORK(x)   ((x) | 4)             /* the second base: work memory */
#define RESULT(x) ((x) | 8)             /* the third: the result named last */
static void batch_begin(batch_t* b)
{
    b->head = take_ea(0x400);
    b->list = take_ea(8 * 64);
    memset(g_mem + b->head, 0, 0x400);
    P32(b->head, 16);
    b->code = b->head + 16;
    P32(b->list, 0x400); P32(b->list + 4, b->head);
    b->n = 1;
    b->size = 0x400;
}
/* returns where the piece lies in the batch */
static uint32_t piece_of(batch_t* b, uint32_t ea, uint32_t size)
{
    const uint32_t at = b->size;
    size = (size + 15) & ~15u;
    P32(b->list + 8 * b->n, size); P32(b->list + 8 * b->n + 4, ea);
    b->n++;
    b->size += size;
    return at;
}
static void command_(batch_t* b, uint32_t op, uint32_t n, const uint32_t* a)
{
    g_mem[b->code++] = (uint8_t)n; g_mem[b->code++] = (uint8_t)op;
    for (uint32_t i = 0; i < n; i++) { g_mem[b->code++] = (uint8_t)(a[i] >> 8); g_mem[b->code++] = (uint8_t)a[i]; }
}
#define DO(b, op, ...) do { const uint32_t a_[] = { __VA_ARGS__ }; command_((b), (op), sizeof a_ / 4, a_); } while (0)
static void result_to(batch_t* b, uint32_t ea, uint32_t size) { DO(b, 0x03, size, ea >> 16, ea & 0xFFFF); }
static _Thread_local uint32_t g_reasons;
static int run_list_at(uint32_t list, uint32_t size)
{
    /* what the game's descriptors have: set 0 = the list, one of two buffers of 32 KB; set 3 = the code; no others */
    wws_njob nj;
    memset(&nj, 0, sizeof nj);
    nj.read = fake_read; nj.put = fake_put;
    nj.buf[0] = (wws_nbuf){ .ea = list, .size = size, .used = 1, .load = 1, .list = 1, .pages = 32, .nbufs = 2 };
    nj.buf[3] = (wws_nbuf){ .ea = 0x61D000, .size = 0xAA40, .used = 1, .load = 1, .pages = 43, .nbufs = 1 };
    g_puts = 0;
    const uint32_t was = _mm_getcsr();
    _mm_setcsr((was & ~0x6000u) | 0x8040u);
    const int done = g_run(&nj);
    _mm_setcsr(was);
    g_reasons = nj.fallback;
    return done;
}
static int run_batch(batch_t* b) { return run_list_at(b->list, 8 * b->n); }

/* a job that is given back says so, whatever the reason */
static void test_given_back(void)
{
    batch_t b;
    CHECK(!run_list_at(0, 0x20) && g_reasons && !g_puts, "a job without a list");
    CHECK(!run_list_at(take_ea(32), 0) && g_reasons && !g_puts, "a job with an empty list");
    CHECK(!run_list_at(0xF0000000u, 0x20) && g_reasons && !g_puts, "a list that cannot be read");
    batch_begin(&b);
    DO(&b, 0x3D, 0);
    CHECK(!run_batch(&b) && g_reasons && !g_puts, "a command that is not there");
}

/* ---- a skeleton: joints in a row, each `step` from the one above it ---- */
enum { JOINTS = 8, POSE = 0, POINTERS_AT = 0x400, MATS = 0x800, BLOCK = 0x1000, SOURCE = 0x3F0, SPARE = 0x600 };
static uint32_t g_rest, g_order, g_none;
static void make_skeleton(float x, float y, float z)
{
    g_rest = take_ea(48 * JOINTS); g_order = take_ea(16 * JOINTS); g_none = take_ea(32);
    memset(g_mem + g_none, 0, 32);
    for (uint32_t i = 0; i < JOINTS; i++) {
        P4(g_rest + 48 * i, 1, 1, 1, 0);
        P4(g_rest + 48 * i + 16, 0, 0, 0, 1);
        P4(g_rest + 48 * i + 32, x, y, z, 1);
        for (uint32_t k = 0; k < 4; k++) P32(g_order + 16 * i + 4 * k, (i + 1) << 20 | i << 4);     /* one after the other: each four times */
    }
}
static void pose_and_matrices(batch_t* b)
{
    const uint32_t rest = piece_of(b, g_rest, 48 * JOINTS), order = piece_of(b, g_order, 16 * JOINTS), none = piece_of(b, g_none, 32);
    DO(b, 0x1F, JOINTS << 8, none, WORK(POSE), WORK(SPARE), 0, WORK(SOURCE), WORK(BLOCK));
    DO(b, 0x24, JOINTS, rest, WORK(POSE), WORK(SPARE));
    DO(b, 0x26, WORK(POSE), WORK(MATS), WORK(SPARE), WORK(POINTERS_AT));
    DO(b, 0x28, JOINTS, WORK(POINTERS_AT), order);
}
/* a module's code: its first 48 bytes are made for the batch, the rest lies in the game's program */
static uint32_t module_piece(batch_t* b, uint32_t module)
{
    const uint32_t at = piece_of(b, take_ea(MODULE_HEAD), MODULE_HEAD);
    piece_of(b, module + MODULE_HEAD, 0x100);
    return at;
}

/* ---- a module made up here: it looks at the entry in front of the first joint, and writes a quarter of its result ---- */
static float s_seen[8];
static int made_up(const anim_call* c)
{
    const uint8_t* const lists = anim_read(c, anim_arg_address(c, 0), 0x20);
    uint8_t* const out = lists ? anim_write(c, anim_arg_address(c, 1), 16) : 0;
    const uint8_t* const front = lists ? anim_read(c, anim_work_u32(c, lists) - 48, 48) : 0;
    if (!out || !front || !c->mem->host_order) return 0;
    memcpy(s_seen, front, 16);
    memcpy(s_seen + 4, front + 32, 16);
    memset(out, 0x55, 16);
    return 1;
}
ANIM_MODULE(0x00671230, "made up", made_up)

static void test_job(void)
{
    batch_t b;
    make_skeleton(1.0f, 2.0f, -3.0f);
    const uint32_t view = take_ea(48), placed = take_ea(64 * JOINTS), partly = take_ea(64), args = take_ea(16);
    P4(view, 1, 0, 0, 100); P4(view + 16, 0, 1, 0, 200); P4(view + 32, 0, 0, 1, 300);
    memset(g_mem + partly, 0xAA, 64);
    g_mem[args] = POINTERS_AT >> 8; g_mem[args + 1] = 4; g_mem[args + 2] = 0; g_mem[args + 3] = 8;
    batch_begin(&b);
    pose_and_matrices(&b);
    result_to(&b, placed, 64 * JOINTS);
    DO(&b, 0x37, JOINTS, WORK(MATS + 64), piece_of(&b, view, 48), RESULT(0));
    result_to(&b, partly, 64);
    const uint32_t module = module_piece(&b, 0x00671230);
    DO(&b, 0x05, module);
    DO(&b, 0x06, module, piece_of(&b, args, 16));
    DO(&b, 0x07, module);
    CHECK(run_batch(&b), "a job of known commands was given back");
    for (uint32_t i = 0; i < JOINTS; i++) {
        const float n = (float)(i + 1), x = GF(placed + 64 * i + 48), y = GF(placed + 64 * i + 52), z = GF(placed + 64 * i + 56);
        CHECK(fabsf(x - 100 - n) < 1e-4f && fabsf(y - 200 - 2 * n) < 1e-4f && fabsf(z - 300 + 3 * n) < 1e-4f, "joint %u is at %g %g %g", i, x, y, z);
        CHECK(GF(placed + 64 * i) == 1.0f && GF(placed + 64 * i + 4) == 0.0f, "joint %u is turned", i);
    }
    CHECK(s_seen[0] == 1.0f && s_seen[1] == 1.0f && s_seen[2] == 1.0f, "the character's scale is %g %g %g", s_seen[0], s_seen[1], s_seen[2]);
    CHECK(s_seen[4] == 0.0f && s_seen[5] == 0.0f && s_seen[6] == 0.0f, "the character is not at its own place");
    int kept = 1;
    for (uint32_t i = 0; i < 64; i++) kept &= g_mem[partly + i] == (i < 16 ? 0x55 : 0xAA);
    CHECK(kept, "a result a module wrote only in part did not keep the rest");

    /* what it does not know it gives back, and has written nothing */
    memset(g_mem + placed, 0, 64 * JOINTS);
    static const uint32_t unknown[] = { 0x04, 0x0D, 0x1A, 0x35, 0x3D, 0x7F };
    for (uint32_t i = 0; i < sizeof unknown / sizeof *unknown; i++) {
        batch_begin(&b);
        pose_and_matrices(&b);
        result_to(&b, placed, 64 * JOINTS);
        DO(&b, 0x37, JOINTS, WORK(MATS + 64), piece_of(&b, view, 48), RESULT(0));
        DO(&b, unknown[i], 0, 0);
        CHECK(!run_batch(&b) && g_puts == 0, "command %02X was not given back", unknown[i]);
    }
    batch_begin(&b);
    pose_and_matrices(&b);
    const uint32_t stranger = module_piece(&b, 0x00671240);
    DO(&b, 0x05, stranger);
    DO(&b, 0x06, stranger, piece_of(&b, args, 16));
    CHECK(!run_batch(&b) && g_puts == 0, "a module without PC code was not given back");

    /* a joint without numbers stays where its parent is, and what hangs on it is worked out from there */
    static const uint32_t broken[] = { 0, 1, 5 };
    for (uint32_t i = 0; i < sizeof broken / sizeof *broken; i++)
        for (int kind = 0; kind < 3; kind++) {
            const uint32_t at = g_rest + JOINT * broken[i] + 16 * (uint32_t)kind + 4;
            const float was = GF(at);
            PF(at, kind == 1 ? INFINITY : NAN);
            batch_begin(&b);
            pose_and_matrices(&b);
            result_to(&b, placed, 64 * JOINTS);
            DO(&b, 0x37, JOINTS, WORK(MATS + 64), piece_of(&b, view, 48), RESULT(0));
            CHECK(run_batch(&b), "a pose with a number that is none was given back");
            int all = 1;
            for (uint32_t k = 0; k < 16 * JOINTS; k++) all &= fabsf(GF(placed + 4 * k)) < 1e6f;
            CHECK(all, "joint %u, part %d is not a number: neither is something in the matrices", broken[i], kind);
            for (uint32_t k = 0; k < JOINTS; k++) {
                const float n = (float)(k + 1) - (k >= broken[i] && kind ? 1.0f : 0.0f);
                CHECK(fabsf(GF(placed + 64 * k + 48) - 100 - n) < 1e-4f, "joint %u without part %d of %u is at %g", k, kind, broken[i], GF(placed + 64 * k + 48));
            }
            PF(at, was);
        }
}

/* ---- what the game's batches have and made-up ones easily do not ---- */
static uint32_t numbers(uint32_t count, const float* f) { const uint32_t ea = take_ea(4 * count); for (uint32_t i = 0; i < count; i++) PF(ea + 4 * i, f[i]); return ea; }
#define NUMBERS(...) numbers(sizeof (float[]){ __VA_ARGS__ } / 4, (float[]){ __VA_ARGS__ })
static void test_real_batches(void)
{
    const uint32_t keep = g_top, out = take_ea(64);
    batch_t b;
    make_skeleton(1.0f, 0.0f, 0.0f);

    /* a piece of 8 bytes has a quadword of its own */
    batch_begin(&b);
    const uint32_t two = NUMBERS(7, 8, 9, 9), four = NUMBERS(1, 2, 3, 4);
    P32(b.list + 8, 8); P32(b.list + 12, two);
    b.n++; b.size += 16;
    const uint32_t behind = piece_of(&b, four, 16);
    result_to(&b, out, 32);
    DO(&b, 0x08, 32, behind - 16, RESULT(0));
    CHECK(run_batch(&b), "a job with a piece of 8 bytes was given back");
    CHECK(GF(out) == 7 && GF(out + 4) == 8 && GF(out + 8) == 0 && GF(out + 16) == 1 && GF(out + 28) == 4, "8 bytes and 16: %g %g %g, %g %g", GF(out), GF(out + 4), GF(out + 8), GF(out + 16), GF(out + 28));

    /* a module's piece may run over the start of the next module, one that is not PC code */
    batch_begin(&b);
    piece_of(&b, take_ea(MODULE_HEAD), MODULE_HEAD);
    piece_of(&b, 0x00680500 + MODULE_HEAD, 0xA00);
    result_to(&b, out, 16);
    DO(&b, 0x08, 16, piece_of(&b, four, 16), RESULT(0));
    CHECK(run_batch(&b), "a job was given back for a module it does not bring along");

    /* 2F: a list is filled up with copies of its last entry; what that adds counts once */
    const uint32_t entries = take_ea(16);
    for (uint32_t i = 0; i < 4; i++) P32(entries + 4 * i, 0u << 16 | 16 | 1);
    batch_begin(&b);
    pose_and_matrices(&b);
    DO(&b, 0x08, 32, piece_of(&b, NUMBERS(1, 2, 3, 4, 10, 20, 30, 40), 32), WORK(SPARE));
    DO(&b, 0x2F, 4, WORK(POINTERS_AT), piece_of(&b, entries, 16));
    result_to(&b, out, 16);
    DO(&b, 0x08, 16, WORK(SPARE), RESULT(0));
    CHECK(run_batch(&b) && GF(out) == 11 && GF(out + 12) == 44, "a value that is added once: %g %g", GF(out), GF(out + 12));

    /* 29: an angle that is not kept has no place; the next entry's begins right behind the kept ones */
    const uint32_t angles = take_ea(16 + 16 + 128);
    memset(g_mem + angles, 0, 32);
    for (uint32_t i = 0; i < 4; i++) {
        P32(angles + 4 * i, 4u << 20 | 16);                 /* the first angle only, of joint 0 */
        g_mem[angles + 16 + 2 * i + 1] = (uint8_t)(16 * (3 - i));   /* from the last place to the first */
        P4(angles + 32 + 16 * i, 0, 0, 0, 1);
        P4(angles + 96 + 16 * i, sinf(0.05f * (float)(i + 1)), 0, 0, cosf(0.05f * (float)(i + 1)));
    }
    batch_begin(&b);
    pose_and_matrices(&b);
    DO(&b, 0x29, 4, WORK(POINTERS_AT), piece_of(&b, angles, 160));
    result_to(&b, out, 64);
    DO(&b, 0x08, 64, WORK(SPARE), RESULT(0));
    CHECK(run_batch(&b), "angles were given back");
    for (uint32_t i = 0; i < 4; i++) CHECK(fabsf(fabsf(GF(out + 16 * (3 - i))) - 0.1f * (float)(i + 1)) < 1e-4f, "angle %u is %g", i, GF(out + 16 * (3 - i)));

    /* the module that scales: the game leaves a NaN in the fourth factor */
    const uint32_t scales = take_ea(32), args = take_ea(16);
    P4(scales, 0, 0, 0, 0); P4(scales + 16, 2, 3, 4, NAN);
    batch_begin(&b);
    pose_and_matrices(&b);
    const uint32_t module = module_piece(&b, 0x0067CF80), its = piece_of(&b, scales, 32);
    const uint32_t a[4] = { 1, its, WORK(POSE), WORK(SPARE) };
    memset(g_mem + args, 0, 16);
    for (uint32_t i = 0; i < 4; i++) { g_mem[args + 2 * i] = (uint8_t)(a[i] >> 8); g_mem[args + 2 * i + 1] = (uint8_t)a[i]; }
    DO(&b, 0x06, module, piece_of(&b, args, 16));
    result_to(&b, out, 16);
    DO(&b, 0x08, 16, WORK(POSE), RESULT(0));
    CHECK(run_batch(&b), "a scale was given back");
    CHECK(GF(out) == 2 && GF(out + 4) == 3 && GF(out + 8) == 4 && GF(out + 12) == 0, "a scale is %g %g %g and %g", GF(out), GF(out + 4), GF(out + 8), GF(out + 12));
    g_top = keep;
}

/* ---- a chain of three bones that hangs from joint 0, 60 frames a second ---- */
enum { HANGING = 3 };
typedef struct { uint32_t chain, bones, hits, state[2], turns; int now; } hanging;
static hanging make_chain(int with_plane)
{
    hanging h = { take_ea(0x80), take_ea(0x80 * HANGING), take_ea(0x20), { take_ea(16 + 32 * HANGING), take_ea(16 + 32 * HANGING) }, take_ea(16), 0 };
    memset(g_mem + h.chain, 0, 0x80);
    memset(g_mem + h.bones, 0, 0x80 * HANGING);
    for (uint32_t i = 0; i < 4; i++) P4(h.chain + 16 * i, i == 0, i == 1, i == 2, i == 3);
    PF(h.chain + 0x30, 20000.0f);                           /* far from the world's origin */
    for (uint32_t i = 0; i < 3; i++) PF(h.chain + 16 * i + 12, 7.0f + (float)i);      /* means nothing, and must not get out */
    P4(h.chain + 0x40, 0, 0, -1000, 0);
    P4(h.chain + 0x60, 0, 0, 3, 3);                         /* no spring, so that it hangs */
    P32(h.chain + 0x60, 2);
    P4(h.chain + 0x70, 6.28f, 1.0f / 60.0f, 0, 0);
    P32(h.chain + 0x78, HANGING);
    for (uint32_t i = 0; i < HANGING; i++) {
        const uint32_t b = h.bones + 0x80 * i;
        P4(b, 1, 0, 0, 0); P4(b + 16, 0, 1, 0, 0); P4(b + 32, 0, 0, 1, 0);
        P4(b + 0x40, 5, 0, 0, 0);
        P4(b + 0x50, -6.28f, -6.28f, -6.28f, 0); P4(b + 0x60, 6.28f, 6.28f, 6.28f, 0);
        P32(b + 0x70, i + 1); P32(b + 0x74, i); P32(b + 0x78, with_plane ? 0 : 0xFFFFFFFFu);
    }
    P4(h.hits, 0, 0, 1, -8);                                /* the floor, 8 under joint 0 */
    P32(h.hits + 0x10, 0); P32(h.hits + 0x14, 0); P32(h.hits + 0x18, 0);
    for (uint32_t i = 0; i <= HANGING; i++) P4(h.state[0] + (i ? 32 * i - 16 : 0), 20005.0f + 5.0f * (float)(i + 1), 0, 0, 1);      /* straight out: joint 1 is at 10 */
    for (uint32_t i = 0; i < HANGING; i++) P4(h.state[0] + 32 + 32 * i, 0, 0, 0, 0);
    return h;
}
static int swing_frame(hanging* h)
{
    batch_t b;
    batch_begin(&b);
    pose_and_matrices(&b);
    const uint32_t module = module_piece(&b, 0x00678A80), args = take_ea(16);
    const uint32_t a[7] = { piece_of(&b, h->chain, 0x80), piece_of(&b, h->bones, 0x80 * HANGING), 1, piece_of(&b, h->hits, 0x20),
                            piece_of(&b, h->state[h->now], 16 + 32 * HANGING), RESULT(0), WORK(POINTERS_AT) };
    for (uint32_t i = 0; i < 8; i++) { g_mem[args + 2 * i] = i < 7 ? (uint8_t)(a[i] >> 8) : 0; g_mem[args + 2 * i + 1] = i < 7 ? (uint8_t)a[i] : 0; }
    result_to(&b, h->state[h->now ^ 1], 16 + 32 * HANGING);
    DO(&b, 0x06, module, piece_of(&b, args, 16));
    result_to(&b, h->turns, 16);
    DO(&b, 0x08, 16, WORK(POSE + 48 + 16), RESULT(0));      /* joint 1's new rotation */
    h->now ^= 1;
    return run_batch(&b);
}
static float at_(const hanging* h, uint32_t point, uint32_t axis) { return GF(h->state[h->now] + (point ? 32 * point - 16 : 0) + 4 * axis); }
static void test_chain(void)
{
    const uint32_t keep = g_top;
    make_skeleton(5.0f, 0.0f, 0.0f);
    for (int with_plane = 0; with_plane < 2; with_plane++) {
        hanging h = make_chain(with_plane);
        const uint32_t from = g_top;
        int ok = 1;
        float longest = 0.0f, shortest = 100.0f, lowest = 0.0f;
        for (int i = 0; i < 1200 && ok; i++) {
            g_top = from;
            ok = swing_frame(&h);
            for (uint32_t p = 0; p < HANGING; p++) {
                float d = 0.0f;
                for (uint32_t x = 0; x < 3; x++) { const float s = at_(&h, p + 1, x) - at_(&h, p, x); d += s * s; }
                d = sqrtf(d);
                if (d > longest) longest = d;
                if (d < shortest) shortest = d;
                if (at_(&h, p + 1, 2) < lowest) lowest = at_(&h, p + 1, 2);
            }
        }
        CHECK(ok, "the chain was given back");
        CHECK(shortest > 4.99f && longest < 5.01f, "a bone of 5 was %g to %g long", shortest, longest);
        for (uint32_t p = 1; p <= HANGING; p++) CHECK(at_(&h, p, 3) == 1.0f, "the fourth number behind end %u is %g", p, at_(&h, p, 3));
        CHECK(fabsf(at_(&h, 0, 0) - 20010.0f) < 0.01f, "the chain hangs from %g", at_(&h, 0, 0));
        if (!with_plane) {
            for (uint32_t p = 1; p <= HANGING; p++)
                CHECK(fabsf(at_(&h, p, 2) + 5.0f * (float)p) < 0.05f && fabsf(at_(&h, p, 0) - 20010.0f) < 0.3f, "end %u hangs at %g %g", p, at_(&h, p, 0), at_(&h, p, 2));
            /* joint 1 has turned a quarter about y: its x axis points down */
            CHECK(fabsf(fabsf(GF(h.turns + 4)) - 0.7071f) < 0.03f && fabsf(fabsf(GF(h.turns + 12)) - 0.7071f) < 0.03f && fabsf(GF(h.turns)) < 0.03f,
                  "joint 1 is turned by %g %g %g %g", GF(h.turns), GF(h.turns + 4), GF(h.turns + 8), GF(h.turns + 12));
        } else CHECK(lowest > -8.02f, "it went through the floor at -8: %g", lowest);
    }
    g_top = keep;
}

/* ---- the decoded animations that are kept ---- */
/* a clip of `count` loose floats that stay the same: number i goes to float to[i] */
static void put_clip(uint32_t ea, uint32_t count, const uint32_t* to, const float* value)
{
    batch_t c = { .code = ea };
    memset(g_mem + ea, 0, 16);
    DO(&c, 0x19, count, WORK(BLOCK), 16);
    for (uint32_t i = 0; i < count; i++) {
        g_mem[ea + 16 + 2 * i] = (uint8_t)(4 * to[i] >> 8);
        g_mem[ea + 17 + 2 * i] = (uint8_t)(4 * to[i]);
        PF(ea + 16 + 2 * count + 4 * i, value[i]);
    }
}
/* a job that has the clip's floats 0 to 7 written to `out` */
static void clip_batch(batch_t* b, uint32_t clip_ea, uint32_t none, uint32_t out)
{
    batch_begin(b);
    const uint32_t mask = piece_of(b, none, 32), at = piece_of(b, clip_ea, 64);
    DO(b, 0x1F, 32, mask, WORK(POSE), WORK(SPARE), 0, WORK(SOURCE), WORK(BLOCK));
    DO(b, 0x02, at, 0);
    result_to(b, out, 32);
    DO(b, 0x08, 32, WORK(SPARE), RESULT(0));
}
static void test_clips(void)
{
    const uint32_t keep = g_top, ea = take_ea(64), none = take_ea(32), out = take_ea(32);
    const uint32_t to[8] = { 0, 1, 2, 3, 4, 32, 32, 32 }, last[8] = { 0, 1, 2, 3, 4, 5, 5, 5 };
    batch_t b;
    clip_batch(&b, ea, none, out);

    /* what the list is filled up with changes in every frame: that is no other clip. A number that counts is one */
    float v[8] = { 1, 2, 3, 4, 5, 1e30f, -7, 0 };
    put_clip(ea, 8, to, v);
    CHECK(run_batch(&b) && GF(out) == 1 && GF(out + 16) == 5, "a clip of floats: %g %g", GF(out), GF(out + 16));
    const uint32_t reads = s_clips_read;
    for (uint32_t i = 0; i < 10; i++) {
        v[5] = (float)i; v[6] = -(float)i; v[7] = 3e-20f * (float)i;
        put_clip(ea, 8, to, v);
        CHECK(run_batch(&b) && GF(out) == 1 && GF(out + 16) == 5, "a clip with another filling: %g %g", GF(out), GF(out + 16));
    }
    CHECK(s_clips_read == reads, "read again %u times for what lies behind it", s_clips_read - reads);
    v[4] = 55;
    put_clip(ea, 8, to, v);
    CHECK(run_batch(&b) && GF(out + 16) == 55 && s_clips_read == reads + 1, "a new number in an old clip: %g", GF(out + 16));

    /* the last float three times is no filling as long as all three agree */
    for (uint32_t i = 0; i < 4; i++) {
        v[5] = v[6] = v[7] = 100 + (float)i;
        put_clip(ea, 8, last, v);
        CHECK(run_batch(&b) && GF(out + 20) == v[5], "the last one, three times %g, is %g", v[5], GF(out + 20));
    }
    g_top = keep;
}

/* Threads with a memory of their own: other animations at the same addresses, so they put each other's out of the table all the
 * time, and each must only ever get its own. */
enum { THREADS = 8, CLIPS = 24, ROUNDS = 3000 };
static unsigned __stdcall clips_thread(void* wrong_)
{
    uint32_t* const wrong = (uint32_t*)wrong_;
    const uint32_t to[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };
    static uint32_t s_number;
    const float mine = 1000.0f * (float)__atomic_add_fetch(&s_number, 1, __ATOMIC_RELAXED);
    batch_t b[CLIPS];
    uint32_t ea[CLIPS];
    if (!(g_mem = (uint8_t*)calloc(MEMORY, 1))) { *wrong = 1; return 0; }
    const uint32_t none = take_ea(32), out = take_ea(32);
    for (uint32_t k = 0; k < CLIPS; k++) { ea[k] = take_ea(64); clip_batch(&b[k], ea[k], none, out); }
    for (uint32_t r = 0; r < ROUNDS; r++)
        for (uint32_t k = 0; k < CLIPS; k++) {
            if (r % 16 == 0) {
                float v[8];
                for (uint32_t i = 0; i < 8; i++) v[i] = mine + (float)(r / 16 * 8 + i) + 0.01f * (float)k;
                put_clip(ea[k], 8, to, v);
            }
            const float first = mine + (float)(r / 16 * 8) + 0.01f * (float)k;
            if (!run_batch(&b[k]) || GF(out) != first || GF(out + 28) != mine + (float)(r / 16 * 8 + 7) + 0.01f * (float)k) ++*wrong;
        }
    free(g_mem);
    return 0;
}
static void test_clips_of_threads(void)
{
    void* t[THREADS];
    uint32_t wrong[THREADS] = { 0 }, all = 0, bytes = 0, waiting = 0;
    for (uint32_t i = 0; i < THREADS; i++) t[i] = (void*)_beginthreadex(0, 0, clips_thread, &wrong[i], 0, 0);
    for (uint32_t i = 0; i < THREADS; i++) { WaitForSingleObject(t[i], 0xFFFFFFFFu); CloseHandle(t[i]); all += wrong[i]; }
    CHECK(!all, "%u of %u jobs got something else than their animation", all, THREADS * CLIPS * ROUNDS);
    CHECK(s_clip_time > THREADS * CLIPS, "only %llu clips were replaced: this tests nothing", (unsigned long long)s_clip_time);
    clips_free();                                           /* nobody is at work: all that was replaced goes */
    for (const clip* c = s_gone; c; c = c->next) waiting++;
    for (uint32_t i = 0; i < CLIP_ROWS; i++) for (uint32_t k = 0; k < 2; k++) if (s_clips[i][k]) bytes += s_clips[i][k]->bytes;
    CHECK(!waiting && !s_gone_count && bytes == s_clip_bytes, "%u clips (%u) are left over, %u bytes of %u", waiting, s_gone_count, bytes, s_clip_bytes);
    printf("%u jobs in %u threads, %u animations read, %llu replaced\n", THREADS * CLIPS * ROUNDS, THREADS, s_clips_read, (unsigned long long)s_clip_time - 1);
}

/* ---- what a rig's first round makes and nobody reads (../anim_ahead.h) ----
 * Rigs of random rules, worked out twice with "follow" in between. PS3_PC_ANIM_AHEAD=2 works each job out both ways and compares; what is
 * left out leaves the numbers of the job before in its place, so an entry that somebody does read shows. */
enum { RIG_VALUES = 32, RIG_QUADS = 3 * JOINTS, RIG_OUT = 48 * JOINTS + 16 * RIG_VALUES + 64 * (JOINTS + 1) };
static uint32_t s_seed = 1;
static uint32_t below(uint32_t n) { s_seed ^= s_seed << 13; s_seed ^= s_seed >> 17; s_seed ^= s_seed << 5; return (s_seed >> 7) % n; }
static float some_float(void) { const float f = (float)(below(2000) + 100) * 0.0005f; return below(2) ? f : -f; }
static void P16(uint32_t ea, uint32_t v) { g_mem[ea] = (uint8_t)(v >> 8); g_mem[ea + 1] = (uint8_t)v; }
static uint32_t some_floats(uint32_t size) { const uint32_t ea = take_ea(size); for (uint32_t i = 0; i < size; i += 4) PF(ea + i, some_float()); return ea; }

/* all of the rig, as it is behind the second round: for the look ahead a module it does not know */
static int all_of_it(const anim_call* c)
{
    const uint8_t* const lists = anim_read(c, anim_arg_address(c, 0), 0x30);
    uint8_t* const out = lists ? anim_write(c, anim_arg_address(c, 1), RIG_OUT) : 0;
    if (!out) return 0;
    const uint8_t* const pose = anim_read(c, anim_work_u32(c, lists), 48 * JOINTS), * const mats = anim_read(c, anim_work_u32(c, lists + 0x10), 64 * (JOINTS + 1));
    const uint8_t* const values = anim_read(c, anim_work_u32(c, lists + 0x20), 16 * RIG_VALUES);
    if (!pose || !mats || !values) return 0;
    memcpy(out, pose, 48 * JOINTS);
    memcpy(out + 48 * JOINTS, values, 16 * RIG_VALUES);
    memcpy(out + 48 * JOINTS + 16 * RIG_VALUES, mats, 64 * (JOINTS + 1));
    return 1;
}
ANIM_MODULE(0x00671260, "all of a rig", all_of_it)

typedef struct { uint32_t op, n, at, more; } rule;
static rule some_rule(batch_t* b, uint32_t op)
{
#define QUAD   (16 * below(RIG_QUADS))
#define VALUE  (16 * below(RIG_VALUES))
#define VALUE3 (16 * below(RIG_VALUES - 2))
#define MATRIX (64 * below(JOINTS + 1))
    const uint32_t whole = 4 + 4 * below(2), n = op == 0x29 || op == 0x2F || op == 0x2C ? whole : 1 + below(8), all = (n + 3) & ~3u;
    uint32_t ea = 0, size = 0, more = 0;
    switch (op) {
    case 0x28: {                                            /* joints in groups that do not depend on each other; the last one fills up */
        uint32_t groups = 0, joint = 1;
        ea = take_ea(size = 16 * JOINTS);
        while (joint <= JOINTS) {
            const uint32_t first = joint, most = 1 + below(4);
            uint32_t e[4], k = 0;
            for (; k < most && joint <= JOINTS; k++, joint++) e[k] = joint << 20 | below(first) << 4 | below(2);
            for (uint32_t i = 0; i < 4; i++) P32(ea + 16 * groups + 4 * i, e[i < k ? i : k - 1]);
            groups++;
        }
        return (rule){ op, groups, piece_of(b, ea, 16 * groups), 0 };
    }
    case 0x29: {
        const uint32_t outs = 4 * n, fixed = outs + ((2 * n + 14) & ~15u);
        ea = some_floats(size = fixed + 32 * n);
        for (uint32_t i = 0; i < n; i++) { P32(ea + 4 * i, below(6) << 28 | below(8) << 20 | QUAD); P16(ea + outs + 2 * i, VALUE3); }
        break;
    }
    case 0x2F:
        ea = take_ea(size = 4 * n);
        for (uint32_t i = 0; i < n; i++) P32(ea + 4 * i, VALUE << 16 | VALUE | below(2));
        break;
    case 0x31:
        more = 1 + below(3);
        ea = some_floats(size = 4 * all + (2 + more) * 4 * all + 16 * more * all);
        for (uint32_t i = 0; i < all; i++) P32(ea + 4 * i, VALUE << 16 | VALUE | below(4));
        break;
    case 0x2C:
        ea = some_floats(size = 40 * n + 16);
        for (uint32_t i = 0; i < n; i++) { P32(ea + 4 * i, below(6) << 28 | below(8) << 20 | VALUE3); P32(ea + 4 * (n + i), QUAD << 16); }
        break;
    case 0x2D: {
        const uint32_t two = (n + 1) & ~1u;
        ea = some_floats(size = 8 * two + 16);
        for (uint32_t i = 0; i < two; i++) { P32(ea + 8 * i, below(8) << 20 | VALUE3); P32(ea + 8 * i + 4, QUAD << 14); }
        break;
    }
    case 0x33: {
        const uint32_t means = below(4), second = 16 + ((2 * means + 15) & ~15u), inward = below(7), head = 20 * all;
        ea = some_floats(size = head + second + 32);
        for (uint32_t i = 0; i < all; i++) P32(ea + 4 * i, MATRIX << 16 | QUAD | below(2));
        P32(ea + head, means); P32(ea + head + 4, second); P32(ea + head + 8, inward); P32(ea + head + 12, 0);
        for (uint32_t i = 0; i < means; i++) P16(ea + head + 16 + 2 * i, QUAD);
        for (uint32_t i = 0; i < 8; i++) { P16(ea + head + second + 4 * i, MATRIX); P16(ea + head + second + 4 * i + 2, QUAD); }
        break;
    }
    default: {                                              /* 34 */
        const uint32_t groups = below(3), head = 28 * all;
        ea = some_floats(size = head + 16 + 16 + 64 * groups);
        for (uint32_t i = 0; i < all; i++) { P16(ea + 8 * i, MATRIX); P16(ea + 8 * i + 2, MATRIX); P16(ea + 8 * i + 4, QUAD); P16(ea + 8 * i + 6, QUAD | below(2)); }
        P32(ea + head, groups); P32(ea + head + 4, 0); P32(ea + head + 8, 0); P32(ea + head + 12, 0);
        for (uint32_t i = 0; i < 8; i++) P16(ea + head + 16 + 2 * i, QUAD);
        break;
    }
    }
    return (rule){ op, n, piece_of(b, ea, size), more };
#undef QUAD
#undef VALUE
#undef VALUE3
#undef MATRIX
}
/* the rules, on the main list or on one that it calls */
static uint32_t s_sub_ea;
static void a_round(batch_t* b, const rule* r, uint32_t n, uint32_t sub)
{
    const uint32_t code = b->code;
    if (sub) b->code = s_sub_ea;
    for (uint32_t i = 0; i < n; i++) {
        if (r[i].op == 0x31) DO(b, 0x31, r[i].n, WORK(POINTERS_AT), r[i].at - sub, r[i].more);
        else DO(b, r[i].op, r[i].n, WORK(POINTERS_AT), r[i].at - sub);
    }
    if (sub) { DO(b, 0x00, 0); b->code = code; DO(b, 0x02, sub, sub); }
}
static void test_look_ahead(void)
{
    enum { JOBS = 4000 };
    static const uint32_t ops[] = { 0x29, 0x31, 0x2F, 0x2C, 0x2D, 0x33, 0x34, 0x28 };
    const uint32_t top = g_top, was = s_ahead_mode;
    uint32_t done = 0;
    s_ahead_mode = 2;
    make_skeleton(0.5f, 1.0f, -0.25f);
    const uint32_t kept = g_top;
    for (uint32_t job_ = 0; job_ < JOBS; job_++) {
        batch_t b;
        rule r[16];
        uint32_t n = 0;
        g_top = kept;
        batch_begin(&b);
        pose_and_matrices(&b);
        const uint32_t numbers_at = some_floats(4 * RIG_VALUES), out = take_ea(RIG_OUT);
        DO(&b, 0x2B, RIG_VALUES, piece_of(&b, numbers_at, 4 * RIG_VALUES), WORK(SPARE));
        const uint32_t called = below(2) ? piece_of(&b, s_sub_ea = take_ea(0x200), 0x200) : 0;
        r[n++] = some_rule(&b, 0x29);
        for (uint32_t more = 2 + below(8); more > 0; more--) r[n++] = some_rule(&b, ops[1 + below(7)]);
        r[n++] = some_rule(&b, 0x28);
        a_round(&b, r, n, called);
        const uint32_t follow = module_piece(&b, 0x0067D380);
        DO(&b, 0x05, follow);
        for (uint32_t calls = below(4); calls > 0; calls--) {
            const uint32_t params = take_ea(16), args = take_ea(16);
            for (uint32_t i = 0; i < 4; i++) P16(params + 2 * i, below(JOINTS));
            P16(args, piece_of(&b, params, 16)); P16(args + 2, WORK(POINTERS_AT));
            DO(&b, 0x06, follow, piece_of(&b, args, 16));
        }
        DO(&b, 0x07, follow);
        if (below(2)) { const rule hangs = some_rule(&b, 0x28); a_round(&b, &hangs, 1, 0); }
        if (called) DO(&b, 0x02, called, called); else a_round(&b, r, n, 0);
        result_to(&b, out, RIG_OUT);
        const uint32_t last = module_piece(&b, 0x00671260), args = take_ea(16);
        P16(args, WORK(POINTERS_AT)); P16(args + 2, RESULT(0));
        DO(&b, 0x05, last);
        DO(&b, 0x06, last, piece_of(&b, args, 16));
        DO(&b, 0x07, last);
        done += (uint32_t)run_batch(&b);
        for (uint32_t i = 0; i < RIG_VALUES; i++) PF(numbers_at + 4 * i, some_float());     /* the same lists: what was found is kept */
        done += (uint32_t)run_batch(&b);
    }
    CHECK(done == 2 * JOBS && s_ahead_checked == 2 * JOBS, "%u of %u jobs were done, %u of them both ways", done, 2 * JOBS, s_ahead_checked);
    CHECK(s_ahead_shorter > JOBS, "only %u jobs had something to leave out", s_ahead_shorter);
    CHECK(!s_ahead_wrong, "%u jobs came out different", s_ahead_wrong);
    printf("look ahead: %u jobs both ways, %u with something left out, %u different\n", s_ahead_checked, s_ahead_shorter, s_ahead_wrong);
    s_ahead_mode = (int)was;
    g_top = top;
}

int main(void)
{
    test_given_back();
    test_job();
    test_real_batches();
    test_chain();
    test_clips();
    test_clips_of_threads();
    test_look_ahead();
    printf("animation job: %d checks, %d failed\n", s_checks, s_fails);
    return s_fails != 0;
}
