/* fake_job.h -- enough of the engine to run one job file of this folder alone, on memory of our own: include it, then the job's .c.
 * No game, no recording: the numbers are made up here.
 *   clang -std=gnu17 -O2 -march=haswell -D_CRT_SECURE_NO_WARNINGS natives/spu/tests/test_fx_arcs.c -o t.exe && t.exe
 * and once more with -march=x86-64-v2, the build for processors without AVX2.
 * -DFAKE_DAMAGE=20 -fsanitize=bounds -fsanitize-trap=all (Windows): before each job of the test, 20 times the same job with bad words in its
 * input. It may do anything to the game's memory, but it has to end, and to touch nothing outside of that memory and of its own. And if it hands
 * the job back, it must have sent nothing: the translated job would then start from what is half done. */
#ifndef NATIVES_SPU_TESTS_FAKE_JOB_H
#define NATIVES_SPU_TESTS_FAKE_JOB_H

#define NATIVES_SPU_NATIVE_H            /* in place of ../native.h */
#ifdef FAKE_DAMAGE
#include <stdint.h>
#include "damaged.h"
#endif
#include <immintrin.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef FAKE_DAMAGE
#undef _mm_malloc
#undef _mm_free
#define _mm_malloc(size, align) d_room((size), (align))
#define _mm_free(p) d_room_back(p)
#endif

typedef union { uint32_t _u32[4]; float _f32[4]; __m128i v; } u128;
typedef struct spu_context { u128 gpr[128]; uint32_t int_enable, event_mask, irq_saved, srr0, pc, image_id, host_depth; uint8_t ls[0x40000]; } spu_context;
static int g_spu_jobrec_mode;
enum { SPU_JOBREC_RECORD = 1, SPU_JOBREC_REPLAY = 2 };
#define NATIVE_BSWAP _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12)
#define NATIVE_CAT_(a, b) a##b
#define NATIVE_CAT(a, b) NATIVE_CAT_(a, b)
#define SPU_NATIVE(module, addr, fn) __attribute__((unused)) static int (*const NATIVE_CAT(s_native_, __COUNTER__))(spu_context*) = (fn);
#ifdef FAKE_JOB_SPU_CALLS                /* what the start-up functions name; none of it is called here */
enum { SPU_RdDec = 8 };
static inline u128 fake_u(__m128i v) { u128 r; r.v = v; return r; }
static inline __m128i spu__xl(u128 v) { return v.v; }
static inline u128 spu_rdch(spu_context* c, int ch) { (void)c; (void)ch; return fake_u(_mm_setzero_si128()); }
static inline u128 spu_sf(u128 a, u128 b) { return fake_u(_mm_sub_epi32(b.v, a.v)); }
static inline u128 spu_a(u128 a, u128 b) { return fake_u(_mm_add_epi32(a.v, b.v)); }
static inline u128 spu_ai(u128 a, int b) { return fake_u(_mm_add_epi32(a.v, _mm_set1_epi32(b))); }
static inline u128 spu_link(uint32_t a) { return fake_u(_mm_set_epi32(0, 0, 0, (int)a)); }
static inline void spu_native_call(spu_context* c, uint32_t to, uint32_t back) { (void)c; (void)to; (void)back; }
static inline void ls_put_quad(spu_context* c, uint32_t a, __m128i v) { memcpy(c->ls + (a & 0x3FFF0u), &v, 16); }
static inline uint32_t ls_u32(spu_context* c, uint32_t a) { uint32_t v; memcpy(&v, c->ls + (a & 0x3FFFCu), 4); return __builtin_bswap32(v); }
#endif
#ifdef FAKE_JOB_CHANNELS                 /* the same for a job that sends its results itself */
enum { MFC_LSA = 16, MFC_EAL = 18, MFC_Size = 19, MFC_TagID = 20, MFC_Cmd = 21, MFC_WrTagMask = 22, MFC_WrTagUpdate = 23, MFC_RdTagStat = 24 };
static void (*g_spu_trampoline_fn)(spu_context*);
static inline u128 spu_make_preferred_u32(uint32_t v) { return fake_u(_mm_set_epi32(0, 0, 0, (int)v)); }
static inline u128 spu_il(int v) { return fake_u(_mm_set1_epi32(v)); }
static inline void spu_wrch(spu_context* c, uint32_t ch, u128 v) { (void)c; (void)ch; (void)v; }
static inline uint32_t spu_ev_get(spu_context* c) { (void)c; return 0; }
static inline void spu_drain_call(spu_context* c, uint32_t back) { (void)c; (void)back; }
static inline void spu_img_restore(spu_context* c, int32_t image) { (void)c; (void)image; }
void spu_indirect_branch(spu_context* c) { (void)c; }
#endif
static inline void spu_native_dead_ls(uint32_t lo, uint32_t hi) { (void)lo; (void)hi; }

#include "../njob.h"
#undef SPU_NJOB
#define SPU_NJOB(module_, name_, run_, list_sets_, flags_, ...) \
    static const wws_nmod g_job = { .module = 1, .name = (name_), .run = (run_), .list_sets = (list_sets_), .flags = (flags_), __VA_ARGS__ };

/* engine/libs/spurs/wws_njob.c has the real one. Here: the first word that differs by more than its first mark and the limits allow */
uint32_t wws_njob_differ(const wws_nmod* m, const uint8_t* mine, const uint8_t* theirs, uint32_t size, const uint8_t* dc, wws_ndiff* d)
{
    (void)d;
    for (uint32_t i = 0; i < size; i++) {
        const uint32_t mark = dc ? dc[i] : 0;
        if (mine[i] == theirs[i] || mark == 1) continue;
        if (mark == WWS_DC_NEAR && abs((int)mine[i] - (int)theirs[i]) <= 1) continue;
        if (mark == WWS_DC_HALF) {
            const uint32_t h = i & ~1u;
            if (abs((int16_t)(mine[h] << 8 | mine[h + 1]) - (int16_t)(theirs[h] << 8 | theirs[h + 1])) > 1) return i;
        } else if (mark == WWS_DC_FLOAT) {
            uint32_t a, b;
            float x, y;
            memcpy(&a, mine + (i & ~3u), 4); memcpy(&b, theirs + (i & ~3u), 4);
            a = __builtin_bswap32(a); b = __builtin_bswap32(b);
            memcpy(&x, &a, 4); memcpy(&y, &b, 4);
            if (!(fabsf(x - y) <= m->abs || fabsf(x - y) <= m->rel * fabsf(x))) return i;
        } else return i;
    }
    return size;
}

/* ---- the game's memory: 0x10000 .. 0x10000 + GUEST ---- */
enum { GUEST = 0x1000000, BASE = 0x10000 };
#ifdef FAKE_DAMAGE
static uint8_t* fake_memory(void)
{
    if (!d_base) { d_memory(); VirtualAlloc(d_base + BASE, GUEST, MEM_COMMIT, PAGE_READWRITE); }
    return d_base + BASE;
}
#define g_mem fake_memory()
#else
static uint8_t g_mem[GUEST];
#endif
static uint32_t g_top = BASE;
static uint32_t g_puts, g_put_bytes, g_adds;
static int g_wrong;
/* what the job sent when it ran as the check in the game runs it (fake_job_run) */
static uint8_t g_sent[0x100000];
static int g_is_extra;           /* set by a test: this run does something that the PS3 did not (short_frames.h), and is not compared */
static uint32_t g_sent_bytes, g_unlike, g_checked, g_not_compared;
static int g_damaged;            /* a job with damaged input runs: what it sends is looked at, and goes nowhere */
static uint32_t g_damaged_sent;
static uint8_t* at_ea(uint32_t ea) { return g_mem + (ea - BASE); }
static uint32_t take_ea(uint32_t size) { const uint32_t ea = g_top; g_top = (g_top + size + 127u) & ~127u; return ea; }
static const uint8_t* fake_read(wws_njob* nj, uint32_t ea, uint32_t size)
{
    (void)nj;
    return size && ea >= BASE && ea - BASE + (uint64_t)size <= GUEST ? at_ea(ea) : NULL;
}
static void fake_put(wws_njob* nj, uint32_t ea, const uint8_t* src, uint32_t size, const uint8_t* dontcare)
{
    if (g_damaged) { g_damaged_sent++; for (uint32_t i = 0; i < size; i++) g_sent[i & 0xFFFF] ^= src[i] ^ (dontcare ? dontcare[i] : 0); return; }
    if (!size || size > 0x4000 || (size >= 16 && (size & 15)) || (ea & 15) || !fake_read(nj, ea, size)) { g_wrong++; return; }
    if (nj->capture) {
        if (g_sent_bytes + size > sizeof g_sent) { g_wrong++; return; }
        memcpy(g_sent + g_sent_bytes, src, size);
        g_sent_bytes += size;
        for (uint32_t i = 0; dontcare && i < size; i++) g_unlike += dontcare[i] > WWS_DC_NEAR;
        return;
    }
    g_unlike += dontcare != NULL;                               /* (marks cost time: only for the check) */
    if (g_sent_bytes) g_unlike += g_put_bytes + size > g_sent_bytes || memcmp(g_sent + g_put_bytes, src, size) != 0;
    memcpy(at_ea(ea), src, size);
    g_puts++;
    g_put_bytes += size;
}
static void P32(uint32_t ea, uint32_t v) { v = __builtin_bswap32(v); memcpy(at_ea(ea), &v, 4); }
static void P16(uint32_t ea, uint32_t v) { const uint16_t h = __builtin_bswap16((uint16_t)v); memcpy(at_ea(ea), &h, 2); }
static void PF(uint32_t ea, float f) { uint32_t v; memcpy(&v, &f, 4); P32(ea, v); }
static uint32_t G32(uint32_t ea) { uint32_t v; memcpy(&v, at_ea(ea), 4); return __builtin_bswap32(v); }
static uint32_t G16(uint32_t ea) { uint16_t v; memcpy(&v, at_ea(ea), 2); return __builtin_bswap16(v); }
static float GF(uint32_t ea) { const uint32_t v = G32(ea); float f; memcpy(&f, &v, 4); return f; }
static uint32_t fake_add(wws_njob* nj, uint32_t ea, uint32_t v) 
{
    const uint32_t old = G32(ea);
    g_damaged_sent++;
    if (nj->capture || g_damaged) return old;
    P32(ea, old + v);
    g_adds++;
    return old;
}

/* a job whose buffer set 0 is a list of pieces, and which has two parameters: where its state and its records go */
typedef struct { wws_njob nj; wws_job entry; uint8_t params[32]; uint32_t list, pieces; } fake_job;
static void fake_begin(fake_job* f, uint32_t outs, uint32_t to0, uint32_t to1)
{
    memset(f, 0, sizeof *f);
    f->nj.job = &f->entry;
    f->nj.read = fake_read; f->nj.put = fake_put; f->nj.atomic_add = fake_add;
    const uint32_t w[4] = { outs, 0, to0, to1 };
    for (int i = 0; i < 4; i++) { const uint32_t v = __builtin_bswap32(w[i]); memcpy(f->params + 4 * i, &v, 4); }
    f->nj.params = f->params;
    f->nj.params_len = sizeof f->params;
    f->list = take_ea(8 * 64);
}
static void fake_piece(fake_job* f, uint32_t ea, uint32_t size)
{
    while (size) {
        const uint32_t n = size < 0x4000 ? size : 0x4000;
        P32(f->list + 8 * f->pieces, n);
        P32(f->list + 8 * f->pieces + 4, ea);
        f->pieces++;
        ea += n;
        size -= n;
    }
}
#ifdef FAKE_DAMAGE
static uint32_t s_damaged, s_damaged_done, s_damaged_half;
/* The job with bad words in its settings (the first piece: most of the numbers that decide something), its other pieces, its list and its
 * parameters. */
static void fake_damage(const fake_job* f, const wws_nmod* job)
{
    uint32_t size = g_top - BASE;
    for (uint32_t i = 0, n = f->nj.buf[0].list ? f->nj.buf[0].size / 8 : 0; i < n; i++) {     /* (a test may have its input anywhere) */
        const uint32_t end = G32(f->nj.buf[0].ea + 8 * i + 4) + G32(f->nj.buf[0].ea + 8 * i) - BASE;
        if (end > size && end <= GUEST) size = end;
    }
    uint8_t* const was = malloc(size);
    memcpy(was, at_ea(BASE), size);
    for (uint32_t round = 0; round < FAKE_DAMAGE; round++) {
        fake_job g = *f;
        wws_nbuf* const b = &g.nj.buf[0];
        d_seed = ++d_round * 7919u + 13u;
        g.nj.job = &g.entry; g.nj.params = g.params; g.nj.capture = !d_rnd(8);
        for (uint32_t n = 1 + d_rnd(5); n--;) {
            const uint32_t pieces = b->list ? b->size / 8 : 1, k = d_rnd(4) ? 0 : d_rnd(pieces);
            const uint32_t ea = b->list ? G32(b->ea + 8 * k + 4) : b->ea, bytes = b->list ? G32(b->ea + 8 * k) & 0x7FFF : b->size;
            if (d_rnd(3) == 0 && pieces > 1) {             /* the first settings again, more closely: small numbers there are counts */
                const uint32_t a = ea + d_rnd(bytes);
                if (fake_read(NULL, a, 1)) *at_ea(a) = (uint8_t)(d_rnd(2) ? 0xFF - d_rnd(3) : d_rnd(256));
            } else if (b->list && !d_rnd(25)) d_damage(b->ea, b->size);
            else if (!d_rnd(40)) g.params[d_rnd(16)] = (uint8_t)d_rnd(256);
            else if (bytes >= 4 && fake_read(NULL, ea, bytes)) d_damage(ea, bytes);
        }
        g_damaged = 1;
        s_damaged++;
        g_damaged_sent = 0;
        if (job->run(&g.nj)) s_damaged_done++;
        else if (g_damaged_sent && !s_damaged_half++) printf("  round %u: handed back (0x%X) after it had sent something\n", d_round, g.nj.fallback);
        g_damaged = 0;
        memcpy(at_ea(BASE), was, size);
    }
    free(was);
}
#endif

/* The job runs twice: first as the check in the game runs it, which changes nothing. It may say that the result cannot be compared; else it
 * sends the same as the real run after it. */
static int fake_job_run(fake_job* f, const wws_nmod* job)
{
#ifdef FAKE_DAMAGE
    fake_damage(f, job);
#endif
    g_sent_bytes = 0;
    f->nj.capture = 1;
    const int same = job->run(&f->nj);
    f->nj.capture = 0;
    if (!same || g_is_extra) g_sent_bytes = 0;
    f->nj.fallback = 0;
    g_puts = g_put_bytes = g_adds = 0;
    const int done = job->run(&f->nj);
    if (same) { g_checked++; g_unlike += !done || (!g_is_extra && g_put_bytes != g_sent_bytes); }
    else if (done) g_not_compared++;
    return done;
}
static int fake_run(fake_job* f, const wws_nmod* job)
{
    wws_nbuf* const b = &f->nj.buf[0];
    b->used = b->load = b->list = 1;
    b->ea = f->list;
    b->size = f->pieces * 8;
    return fake_job_run(f, job);
}
static float half_at(uint32_t ea)
{
    const uint32_t h = G16(ea), m = (h & 0x7FFFu) << 13, v = (h & 0x8000u) << 16 | (m ? m + 0x38000000u : 0);
    float f;
    memcpy(&f, &v, 4);
    return f;
}
static uint32_t to_half_bits(float f)
{
    uint32_t v;
    memcpy(&v, &f, 4);
    return (v & 0x7FFFFFFFu) < 0x38800000u ? 0 : (v >> 16 & 0x8000u) | ((v & 0x7FFFFFFFu) - 0x38000000u) >> 13;
}

static int s_fails;
#define CHECK(c, ...) do { const int c_ = (c) != 0; if (!c_) { printf("  [FAIL] "); printf(__VA_ARGS__); printf("\n"); s_fails++; } else s_passed++; } while (0)
static int s_passed;
static int fake_end(const char* name)
{
#ifdef FAKE_DAMAGE
    printf("%s: %u jobs with damaged input, %u done, the others handed back\n", name, s_damaged, s_damaged_done);
    CHECK(!s_damaged_half, "%u jobs handed back after they had sent something", s_damaged_half);
#endif
    CHECK(!g_wrong, "%d transfers that the game's memory would not take", g_wrong);
    CHECK(!g_unlike, "%u times something else was sent when the job was compared, or marks without need", g_unlike);
    CHECK(g_checked, "no job could be compared");
    printf("%s: %d checks, %d failed; %u jobs can be compared with the PS3's, %u not\n", name, s_passed + s_fails, s_fails, g_checked, g_not_compared);
    return s_fails != 0;
}

/* the view block that effects' settings begin with: an eye at the origin that sees `wide` to each side of x > 0 */
static void fake_view(uint32_t e, uint32_t now, float dt, float wide, uint32_t points, uint32_t points_end, uint32_t records, uint32_t records_end)
{
    PF(e + 0x00, 1.0f);
    static const float n[4][3] = { { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
    for (uint32_t i = 0; i < 4; i++) {
        for (uint32_t k = 0; k < 3; k++) PF(e + 0xA0 + 16 * i + 4 * k, n[i][k]);
        PF(e + 0xA0 + 16 * i + 12, -wide);
    }
    P32(e + 0x120, now);
    PF(e + 0x124, dt);
    P32(e + 0x128, points); P32(e + 0x12C, points_end);
    P32(e + 0x130, records); P32(e + 0x134, records_end);
}
#endif
