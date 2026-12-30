/* Command blocks: several draw list jobs at once (../draw_lists.c), the game's thread, which takes blocks for its own commands from the
 * same counter, and a reader that follows each finished list while the others are being written. No game.
 *   F="-std=gnu17 -O2 -march=x86-64-v2 -DPS3_GAME_MODULE -DSPU_FLOAT_RZ_ONLY=1 -DSPU_LS_FASTPATH=1 -D_CRT_SECURE_NO_WARNINGS
 *      -Iengine/include -Iengine/runtime/spu -Inatives/spu -I<the port's folder with native_images.h>"
 *   clang -std=gnu17 -O2 -march=x86-64-v2 "-DPS3_MV_DEF(t,n,d,i)=t n d i;" -Iengine/include -Iengine/runtime/spu -c engine/runtime/spu/spu_coherency.c -o c.o
 *   clang $F -c natives/spu/draw_lists_direct.c -o d.o
 *   clang $F natives/spu/tests/test_draw_blocks.c c.o d.o -o t.exe && t.exe [rounds]
 *
 * The lines, their locks and their marks are the engine's (spu_coherency.c). Two things are written here as the engine has them: a job's
 * change of a line (wws_line_update in wws_native.c), and the game's atomic, which takes the line's lock only when the line is marked
 * (vm_cas32_mm in engine/tools/ppu_fastpath.py). With a plain load and store for the job's step (nj->atomic_add) one round in four to
 * ten gave a block out twice; with the line marked, as a translated job leaves it, none did. */
#define REAL_LINES
#include "test_draw_list.c"
#include <windows.h>
#include "ps3emu/ps3_limits.h"

int spu_way(uint8_t* mem, int lamps) { (void)mem; (void)lamps; return 0; }
void spu_ch_wake(spu_context* c) { (void)c; }
void spu_ch_wake_sync(spu_context* c) { (void)c; }
uint64_t draw_moved[MOVED_LINES][8], draw_picture[4];
void ps3_lim_set(ps3_lim* l, long now) { (void)l; (void)now; }
void ps3_lim_full(ps3_lim* l, const char* what, ...) { (void)l; (void)what; }

enum { WRITERS = 4, JOBS = 48, GAME_BLOCKS = 500, A_RESULTS = 0x80000, A_ALL_PARAMS = 0x90000, BLOCKS = (A_RECORDS - A_COMMANDS) / BLOCK };

/* ---- the engine's services ---- */
static void e_line_update(wws_njob* n, uint32_t ea, void (*fn)(uint8_t*, void*), void* arg)
{
    (void)n;
    const uint32_t line = ea & ~127u;
    const uint64_t m = spu_lockline_mask_ea(line);
    spu_lockline_lock_mask(m);
    fn(vm_base + line, arg);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    spu_coh_notify_write(line);
    spu_lockline_unlock_mask(m);
}
static uint32_t game_add(uint32_t ea, uint32_t v)
{
    uint32_t* const p = (uint32_t*)(void*)(vm_base + ea);
    for (;;) {
        uint32_t was = __atomic_load_n(p, __ATOMIC_RELAXED);
        const uint32_t old = __builtin_bswap32(was), now = __builtin_bswap32(old + v);
        const int marked = spu_coh_is_reserved(ea);
        const uint64_t m = marked ? spu_lockline_mask_ea(ea) : 0;
        if (marked) spu_lockline_lock_mask(m);
        const int ok = __atomic_compare_exchange_n(p, &was, now, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
        if (marked) { if (ok) spu_coh_notify_write_from_ppu(ea); spu_lockline_unlock_mask(m); }
        if (ok) return old;
    }
}

/* ---- a round ---- */
static volatile LONG s_go, s_done[JOBS], s_next;
static uint32_t s_game[GAME_BLOCKS];
static uint32_t s_alone_n, s_alone[1 << 16];                /* the list's words when nobody else is there */

static int run_one(uint32_t k)
{
    static wws_job job;
    wws_njob n;
    memset(&n, 0, sizeof n);
    n.job = &job; n.read = t_read; n.put = t_put; n.line_update = n.line = e_line_update;
    n.buf[0].used = n.buf[0].load = n.buf[0].list = 1; n.buf[0].ea = A_LIST; n.buf[0].size = 48;
    n.params = vm_base + A_ALL_PARAMS + 32 * k; n.params_len = 32;
    return run_lists(&n);
}
static DWORD WINAPI writer(void* a)
{
    (void)a;
    while (!s_go) _mm_pause();
    for (LONG k; (k = InterlockedIncrement(&s_next) - 1) < JOBS;) InterlockedExchange(&s_done[k], run_one((uint32_t)k) ? 1 : 2);
    return 0;
}
static DWORD WINAPI game(void* a)
{
    (void)a;
    while (!s_go) _mm_pause();
    for (uint32_t i = 0; i < GAME_BLOCKS; i++) {
        s_game[i] = game_add(A_COUNTER, BLOCK);
        memset(vm_base + s_game[i], 0xFF, 256);             /* its own commands: none of a list's */
    }
    return 0;
}
/* The list's words without its links and the places of its programs; -1: this is no list any more. owner: who has each block. */
static int follow(uint32_t at, uint32_t* to, int max, uint8_t* owner, uint8_t me, uint32_t* twice)
{
    int n = 0;
    for (uint32_t block = ~0u, links = 0;;) {
        if (at < A_COMMANDS || at >= A_RECORDS || (at & 3)) return -1;
        if ((at - A_COMMANDS) / BLOCK != block) {
            block = (at - A_COMMANDS) / BLOCK;
            if (owner && owner[block]) (*twice)++;
            if (owner) owner[block] = me;
            if (++links > BLOCKS) return -1;
        }
        const uint32_t v = be32(vm_base + at), count = v >> 18 & 0x7FF;
        if (v == 0x20000) return n;
        if (!v) { at += 4; continue; }
        if (v >> 29 == 1) { at = (v & 0x1FFFFFFF) + A_COMMANDS; continue; }
        if (v >> 29 > 2 || !count || (at & (BLOCK - 1)) + 4 + 4 * count > BLOCK || n + (int)count + 1 > max) return -1;
        to[n++] = v;
        for (uint32_t i = 0; i < count; i++) to[n++] = (v & 0x3FFFC) == 0x8E4 ? 0 : be32(vm_base + at + 4 + 4 * i);
        at += 4 + 4 * count;
    }
}

int main(int argc, char** argv)
{
    const uint32_t rounds = argc > 1 ? (uint32_t)atoi(argv[1]) : 400;
    static uint32_t got[1 << 16];
    static uint8_t owner[BLOCKS];
    uint32_t lists = 0, torn = 0, twice = 0, lost = 0, bad_rounds = 0;
    vm_base = _mm_malloc(MEM, 65536);
    memset(vm_base, 0, MEM);
    memset(g_vm_page_bitmap, 0xFF, sizeof g_vm_page_bitmap);
    for (uint32_t r = 0, w = 0; r < rounds; r++) {
        do {                                                /* a world with a list, and not too long a one */
            (void)make_world(vm_base, ++w);
            put(vm_base + A_VIEW + IN_IO_DELTA, 0, 0u - A_COMMANDS);        /* as the game's: the GPU's addresses begin at 0 */
            for (uint32_t k = 0; k < JOBS; k++) {
                memcpy(vm_base + A_ALL_PARAMS + 32 * k, vm_base + A_PARAMS, 32);
                put(vm_base + A_ALL_PARAMS + 32 * k, 2, A_RESULTS + 128 * k);
            }
            (void)run_one(0);
            const uint32_t first = be32(vm_base + A_RESULTS);
            const int n = first ? follow(first, s_alone, 1 << 16, NULL, 0, NULL) : 0;
            s_alone_n = n > 0 && n < 20000 ? (uint32_t)n : 0;
        } while (!s_alone_n);
        const uint32_t begin = be32(vm_base + A_COUNTER);
        const uint32_t base = begin - A_COMMANDS > 64 * BLOCK ? A_COMMANDS : begin;
        put(vm_base + A_COUNTER, 0, base);
        put(vm_base + A_FP_COUNTER, 0, A_PROGRAMS);
        memset(vm_base + A_COMMANDS, 0xEE, A_RECORDS - A_COMMANDS);
        memset(owner, 0, sizeof owner);
        memset((void*)(uintptr_t)s_done, 0, sizeof s_done);
        s_next = 0; s_go = 0;
        HANDLE t[WRITERS + 1];
        for (int i = 0; i < WRITERS; i++) t[i] = CreateThread(NULL, 0, writer, NULL, 0, NULL);
        t[WRITERS] = CreateThread(NULL, 0, game, NULL, 0, NULL);
        const uint32_t before = torn + twice + lost;
        InterlockedExchange(&s_go, 1);
        uint32_t used = GAME_BLOCKS;
        for (uint32_t k = 0; k < JOBS; k++) {               /* the reader: each list as soon as its job is done */
            while (!s_done[k]) _mm_pause();
            const int n = follow(be32(vm_base + A_RESULTS + 128 * k), got, 1 << 16, owner, 1, &twice);
            lists++;
            if (n != (int)s_alone_n || memcmp(got, s_alone, 4 * s_alone_n)) torn++;
        }
        WaitForMultipleObjects(WRITERS + 1, t, TRUE, INFINITE);
        for (int i = 0; i <= WRITERS; i++) CloseHandle(t[i]);
        for (uint32_t i = 0; i < GAME_BLOCKS; i++) {
            const uint32_t b = (s_game[i] - A_COMMANDS) / BLOCK;
            if (b >= BLOCKS || owner[b]) twice++; else owner[b] = 2;
        }
        for (uint32_t i = 0; i < BLOCKS; i++) used += owner[i] == 1;
        if (be32(vm_base + A_COUNTER) - base < used * BLOCK) lost++;
        bad_rounds += torn + twice + lost != before;
    }
    const uint32_t bad = torn + twice + lost;
    printf("[%s] %u lists by %d threads beside the game's thread: %u blocks given out twice, %u lists not whole, %u of %u rounds wrong\n",
           bad ? "FAIL" : "ok", lists, WRITERS, twice, torn, bad_rounds, rounds);
    return bad != 0;
}
