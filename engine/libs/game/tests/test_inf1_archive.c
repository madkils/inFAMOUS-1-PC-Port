/* Tests libs/game/inf1_archive.c without the game: its tables are put into a memory of our own, and random parts of the
 * archives' files are asked for from three threads at once, with and without helpers. Each is compared with a plain unpacking.
 *   test_inf1_archive <requests per thread> <archive> [<archive> ..]
 * Built from: this file, ../inf1_archive.c, ../../codec/pc_inflate.c */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../../runtime/ppu/ppu_context.h"
#include "ps3emu/ppu_hooks.h"
#include "ps3emu/pc_stats.h"
#include "ps3emu/pc_inflate.h"
#include "ps3emu/inf1_archive.h"

uint8_t* vm_base;
uint32_t ppu_vm_size;                           /* 0, as in the game: all 4 GB */
#define OURS 0x30000000u
static ppu_hook_fn s_fn;
static const char* s_path[8];
static int s_paths;
static volatile LONG s_waits = 1, s_original, s_begun, s_ended;
static uint64_t s_slots[32];
static int s_n;

void ppu_lean_st32(uint32_t ea, uint32_t v) { v = _byteswap_ulong(v); memcpy(vm_base + ea, &v, 4); }
static void st64(uint32_t ea, uint64_t v) { v = _byteswap_uint64(v); memcpy(vm_base + ea, &v, 8); }
static uint32_t ld32(uint32_t ea) { uint32_t v; memcpy(&v, vm_base + ea, 4); return _byteswap_ulong(v); }
static uint64_t ld64(uint32_t ea) { uint64_t v; memcpy(&v, vm_base + ea, 8); return _byteswap_uint64(v); }
int ppu_hook_set(uint32_t a, ppu_hook_fn f) { if (a == 0x42BE38) s_fn = f; return 1; }
void ppu_hook_call(ppu_context* c, ppu_hook_body b) { (void)c; (void)b; InterlockedIncrement(&s_original); }
uint64_t* pc_stat_slot(const char* g, const char* n, const char* w, int k) { (void)g; (void)n; (void)w; (void)k; return &s_slots[s_n++]; }
int ps3_fs_archive_path(int i, char* out, int size) { if (i >= s_paths) return 0; strcpy_s(out, size, s_path[i]); return 1; }
void ps3_fs_host_write(uint32_t ea, uint32_t n, int end) { (void)ea; (void)n; InterlockedIncrement(end ? &s_ended : &s_begun); }
void ps3_fs_host_done(uint64_t n) { (void)n; }
void ps3_problem(const char* kind, const char* fmt, ...) { (void)kind; (void)fmt; }
static int waits(void) { return s_waits; }

typedef struct { uint8_t *all, *entries; uint32_t files, blocks, toc; uint32_t game, table; } arch;
static arch s_a[8];
static uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static uint64_t be40(const uint8_t* p) { return (uint64_t)p[0] << 32 | be32(p + 1); }
static int by_name(const void* a, const void* b) { return memcmp(a, b, 16); }
static int s_requests;
static volatile LONG s_wrong, s_done, s_checked;
static volatile LONG64 s_bytes;

static DWORD WINAPI asks(LPVOID arg)
{
    const uint32_t t = (uint32_t)(uintptr_t)arg, op = 0x20000 + t * 0x1000, req = op + 0x100, dest = 0x08000000 + t * 0x08000000;
    uint32_t r = 12345 + t * 777;
    uint8_t* block = malloc(65536);
    static __declspec(align(16)) uint8_t room[3][sizeof(ppu_context) + 64];
    ppu_context* c = (ppu_context*)room[t];
#define RND(n) ((r = r * 1664525u + 1013904223u), (uint32_t)(((uint64_t)(r >> 1) * (uint64_t)(n)) >> 31))
    for (int i = 0; i < s_requests; i++) {
        const arch* a = &s_a[RND(s_paths)];
        const uint32_t f = RND(a->files);
        const uint8_t* e = a->entries + 30 * (size_t)f;
        const uint64_t len = be40(e + 20);
        if (!len) continue;
        const uint32_t kind = RND(4);
        uint64_t from = kind == 0 ? 0 : kind == 1 ? (uint64_t)RND(len / 65536 + 1) * 65536 : RND(len), want = kind == 0 ? len : kind == 1 ? (uint64_t)(1 + RND(20)) * 65536 : 1 + RND(kind == 2 ? 3000 : 700000);
        if (from >= len) from = 0;
        if (want > (96u << 20)) want = 96u << 20;
        const uint64_t to = from + want < len ? from + want : len;
        memset(vm_base + op, 0, 0x200);
        ppu_lean_st32(op + 0x24, req); ppu_lean_st32(req + 4, 1); st64(req + 0x30, from); st64(req + 0x38, want);
        const uint32_t ea = dest + 64 + RND(3) * 13;
        ppu_lean_st32(req + 0x48, ea);
        memset(vm_base + ea - 32, 0xA5, 32); memset(vm_base + ea + (to - from), 0xA5, 32);
        c->gpr[3] = 1; c->gpr[4] = op; c->gpr[5] = a->game; c->gpr[6] = f;
        if (RND(50) == 0) s_waits = !s_waits;
        s_fn(c, 0);
        InterlockedIncrement(&s_done);
        const int over = to == from + want;
        if (ld32(req + 4) != (over ? 0u : (uint32_t)-133) || ld64(req + 0x40) != to - from) {
            if (InterlockedIncrement(&s_wrong) < 9) printf("file %u %llu..%llu of %llu: error %d, %llu done\n", f, from, to, len, (int)ld32(req + 4), ld64(req + 0x40));
            continue;
        }
        for (int k = 0; k < 32; k++) if (vm_base[ea - 32 + k] != 0xA5 || vm_base[ea + (to - from) + k] != 0xA5) { InterlockedIncrement(&s_wrong); printf("wrote outside\n"); break; }
        const uint32_t first = be32(e + 16);
        const uint8_t* sizes = a->all + 32 + 30 * (size_t)a->files;
        uint64_t at = be40(e + 25);
        const uint64_t n_blocks = (len + 65535) / 65536;
        for (uint32_t b = 0; b < n_blocks && (uint64_t)b * 65536 < to; b++) {
            uint32_t p = (uint32_t)sizes[2 * (first + b)] << 8 | sizes[2 * (first + b) + 1];
            if (!p) p = 65536;
            const uint64_t lies = (uint64_t)b * 65536;
            const uint32_t plain = (uint32_t)(len - lies < 65536 ? len - lies : 65536);
            if (lies + plain > from) {
                const uint8_t* is = a->all + at;
                if (p != plain) { if (!pc_inflate_zlib(is, p, block, plain, 1)) { printf("the reference failed\n"); exit(1); } is = block; }
                const uint64_t x = lies > from ? lies : from, y = lies + plain < to ? lies + plain : to;
                if (memcmp(is + (x - lies), vm_base + ea + (x - from), (size_t)(y - x))) { if (InterlockedIncrement(&s_wrong) < 9) printf("file %u: bytes %llu..%llu differ\n", f, x, y); break; }
                InterlockedExchangeAdd64(&s_bytes, (LONG64)(y - x));
            }
            at += p;
        }
    }
    free(block);
    return 0;
}

int main(int argc, char** argv)
{
    if (argc < 3) return 2;
    s_requests = atoi(argv[1]);
    vm_base = VirtualAlloc(NULL, OURS, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!vm_base) return 2;
    uint32_t next = 0x01000000;
    for (int i = 2; i < argc && s_paths < 8; i++) {
        arch* a = &s_a[s_paths];
        HANDLE h = CreateFileA(argv[i], GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL), m = h == INVALID_HANDLE_VALUE ? NULL : CreateFileMappingA(h, NULL, PAGE_READONLY, 0, 0, NULL);
        a->all = m ? MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0) : NULL;
        if (!a->all) { printf("%s: cannot be read\n", argv[i]); return 2; }
        a->toc = be32(a->all + 12); a->files = be32(a->all + 20);
        a->game = 0x00100000 + s_paths * 0x1000; a->table = next;
        next += (a->toc + 0xFFFF) & ~0xFFFFu;
        memcpy(vm_base + a->table, a->all + 32, a->toc - 32);
        qsort(vm_base + a->table, a->files, 30, by_name);       /* as the game does */
        a->entries = malloc((size_t)a->files * 30);
        memcpy(a->entries, vm_base + a->table, (size_t)a->files * 30);
        ppu_lean_st32(a->game + 0x18, 30); ppu_lean_st32(a->game + 0x1C, a->files); ppu_lean_st32(a->game + 0x20, 65536);
        vm_base[a->game + 0x28] = 2; ppu_lean_st32(a->game + 0x60, a->table);
        s_path[s_paths++] = argv[i];
    }
    inf1_archive_install(waits);
    HANDLE th[3];
    const DWORD t0 = GetTickCount();
    for (int t = 0; t < 3; t++) th[t] = CreateThread(NULL, 0, asks, (LPVOID)(uintptr_t)t, 0, NULL);
    WaitForMultipleObjects(3, th, TRUE, INFINITE);
    printf("%ld requests, %.0f MB compared in %.1f s, %ld wrong, %ld left to the game's code; writes begun %ld, ended %ld; helped %llu, failed %llu\n",
           s_done, (double)s_bytes / 1e6, (GetTickCount() - t0) / 1e3, s_wrong, s_original, s_begun, s_ended, s_slots[4], s_slots[6]);
    /* a table that was changed: the game's code */
    const LONG before = s_original;
    const uint32_t op = 0x20000, req = op + 0x100;
    int bad = 0;
    for (int i = 0; i < s_paths; i++) {
        const arch* a = &s_a[i];
        memset(vm_base + op, 0, 0x200);
        ppu_lean_st32(op + 0x24, req); ppu_lean_st32(req + 4, 1); st64(req + 0x38, 100); ppu_lean_st32(req + 0x48, 0x08000000);
        vm_base[a->table + 30 * 5 + 24] ^= 1;
        static __declspec(align(16)) uint8_t room[sizeof(ppu_context) + 64];
        ppu_context* c = (ppu_context*)room;
        c->gpr[4] = op; c->gpr[5] = a->game; c->gpr[6] = 5;
        s_fn(c, 0);
        vm_base[a->table + 30 * 5 + 24] ^= 1;
    }
    bad = s_original - before != s_paths;
    printf("changed tables: %ld of %d left to the game's code\n", s_original - before, s_paths);
    return s_wrong || bad || s_begun != s_ended;
}
