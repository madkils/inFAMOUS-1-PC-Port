/* The hidden parts job with damaged input (../jobmod_8be4e1baa334.c, hidden_job): it must end, and touch nothing outside the game's memory. No game.
 *   F as in test_draw_list.c, with -Inatives/spu and the port's folder with native_images.h
 *   clang $F natives/spu/tests/test_draw_hidden_damaged.c -o t.exe && t.exe [rounds]      and once more with -fsanitize=bounds -fsanitize-trap=all */
#include <stdint.h>
#include "damaged.h"
#include <stdlib.h>
#include "../draw_job.h"
#undef SPU_NATIVE
#define SPU_NATIVE(...)                         /* only the job on the game's memory */
#include "../jobmod_8be4e1baa334.c"

static const wws_nmod* g_module;
void wws_njob_register(int image, const wws_nmod* m) { (void)image; g_module = m; }
void pc_switch_add(const char* e, const char* g, const char* w, int on, pc_switch_fn f) { (void)e; (void)g; (void)w; (void)on; (void)f; }
int spu_coh_is_reserved(uint32_t ea) { (void)ea; return 0; }
void spu_coh_notify_write_except(uint32_t ea, const void* self) { (void)ea; (void)self; }
void (*g_spu_put_hook)(uint32_t ea, uint32_t size);
uint8_t* vm_base;

/* the services as in the game: the first and the last page are looked at */
static const uint8_t* job_read(wws_njob* nj, uint32_t ea, uint32_t size)
{
    (void)nj;
    return size && ea >= 0x10000u && (uint64_t)ea + size <= 1ull << 32 ? d_base + ea : NULL;
}
static uint32_t g_sent;                         /* (a job that is handed back must have changed nothing) */
static void job_put(wws_njob* nj, uint32_t ea, const uint8_t* src, uint32_t size, const uint8_t* dontcare)
{
    g_sent++;
    (void)nj; (void)dontcare;
    if ((uint64_t)ea + size <= 1ull << 32) memcpy(d_base + ea, src, size);
}
static uint32_t job_add(wws_njob* nj, uint32_t ea, uint32_t v) { (void)nj; g_sent++; const uint32_t old = d_get(ea & ~3u); d_set(ea & ~3u, old + v); return old; }
static void job_line(wws_njob* nj, uint32_t ea, void (*fn)(uint8_t*, void*), void* arg) { (void)nj; g_sent++; fn(d_base + (ea & ~127u), arg); }

enum { SETTINGS = 0x100000, LIST = 0x101000, COUNTER = 0x102000, LAST = 0x102080, MEMORY = 0x102100, RESULT = 0x102180, RECORDS = 0x110000,
       INDICES = 0x200000, PARTS = 0x300000, DRAWS = 0x400000, SPARE = 0x500000, RECORDS_N = 24 };

static void make(void)
{
    const uint32_t n = d_rnd(RECORDS_N + 1);
    d_set(SETTINGS + P_RECORDS, COUNTER); d_set(SETTINGS + P_RECORDS_END, LAST);
    d_set(SETTINGS + P_MEMORY, MEMORY); d_set(SETTINGS + P_MEMORY_END, SPARE + 0x40000); d_set(SETTINGS + P_IO_BASE, 0);
    d_set(SETTINGS + P_PASS, 1); d_set(SETTINGS + P_BUCKET, 2);
    d_set(LIST, 32); d_set(LIST + 4, SETTINGS); d_set(LIST + 8, 0); d_set(LIST + 12, 0);
    d_set(COUNTER, RECORDS); d_set(LAST, RECORDS + n * RECORD); d_set(MEMORY, SPARE);
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t at = RECORDS + i * RECORD, triangles = 1 + d_rnd(COUNT_MAX / 3);
        d_set(at + R_VISIBLE, d_rnd(~0u)); d_set(at + R_VISIBLE + 4, d_rnd(~0u));
        d_set(at + R_PASS, 1); d_set(at + R_BUCKET, 2 + !d_rnd(4));
        d_set(at + R_INDICES, INDICES + 0x8000 * i); d_set(at + R_PARTS, PARTS + 0x1000 * i); d_set(at + R_COMMANDS, DRAWS + 0x400 * i);
        d_set(at + R_COUNT, triangles * 3 << 16); d_set(at + (R_FLAGS & ~3), FLAG_PARTS);
        for (uint32_t k = 0, part = 0; k < triangles; k++) { if (!d_rnd(30)) part = d_rnd(66); d_base[PARTS + 0x1000 * i + k] = (uint8_t)part; }
    }
}

int main(int argc, char** argv)
{
    static const struct { uint32_t at, size; } part[] = { { SETTINGS, 32 }, { SETTINGS, 32 }, { LIST, 16 }, { COUNTER, 4 }, { LAST, 4 }, { MEMORY, 4 },
                                                          { RECORDS, RECORD * 4 }, { RECORDS, RECORD * RECORDS_N }, { PARTS, 0x1000 } };
    const uint32_t rounds = argc > 1 ? (uint32_t)atoi(argv[1]) : 20000;
    uint32_t done = 0;
    static uint8_t params[32];
    static wws_job entry;
    vm_base = d_memory();
    params[8] = RESULT >> 24; params[9] = RESULT >> 16 & 255; params[10] = RESULT >> 8 & 255; params[11] = RESULT & 255;
    for (d_round = 0; d_round < rounds; d_round++) {
        d_seed = d_round * 7919u + 13u;
        make();
        for (uint32_t n = 1 + d_rnd(4); n--;) { const uint32_t p = d_rnd(sizeof part / sizeof part[0]); d_damage(part[p].at, part[p].size); }
        wws_njob nj = { .job = &entry, .params = params, .params_len = sizeof params, .read = job_read, .put = job_put, .atomic_add = job_add, .line_update = job_line };
        nj.buf[0] = (wws_nbuf){ .ea = LIST, .size = 16, .used = 1, .load = 1, .list = 1 };
        g_sent = 0;
        if (g_module->run(&nj)) done++;
        else if (g_sent) { printf("[FAIL] round %u: handed back after it had changed something\n", d_round); return 1; }
    }
    printf("[ok] %u damaged jobs: %u done, %u handed back; %u pages touched for the first time\n", rounds, done, rounds - done, d_pages);
    return 0;
}
