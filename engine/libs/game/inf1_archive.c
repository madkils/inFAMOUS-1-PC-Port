/*
 * inf1_archive.c -- PS3_PC_ARCHIVE: the first inFAMOUS' archives are read and unpacked the PC way.
 *
 * The game's files lie in PSARC archives, cut into blocks of 64 KB, each packed by itself (zlib). The game's file layer has one
 * function that reads a part of such a file, func_0042BE38. For every block it reads a piece of 64 KB through a RAM cache of its
 * own, kicks a SPURS job, waits for it, goes on to the next: one block at a time, about half a millisecond each, most of it four
 * threads waking each other. A start reads about 3,000 blocks that way.
 *
 * Here the same function reads all the blocks of a request in one go from the host's file (which Windows keeps in memory) and
 * unpacks them straight to where the game wants them (pc_inflate.c). While the game waits for its files (a loading screen, a
 * stopped clock) up to three helpers unpack with it; in play the calling thread does it alone, so nothing else loses its core.
 *
 * An archive is only touched when its whole table of contents in the game's memory is the one of a file on the disk, and each
 * request compares its own lines of the table again, so a table that was changed (a language's or a mod's) stays with the game's code. Whatever
 * is odd or fails goes to the game's own code too, from the start of the request.
 *
 *   PS3_PC_ARCHIVE=0      the game's code
 *   PS3_PC_ARCHIVE=2      check: unpacks into memory of its own, lets the game's code run, compares bytes and result
 *   PS3_PC_ARCHIVE_LOG=1  a line for each request
 *
 * What the game's structures hold (all big-endian, found by reading the function):
 *   the request (op+0x24): +0x04 error, 1 = under way; +0x30 where in the file, +0x38 how much, +0x40 how much is done (64 bits
 *   each); +0x48 where to. op+8 -> +0x28 bit 9: called off. op+0x34 -> blocks unpacked, one number for each kind of packing.
 *   the archive: +0x18 bytes of an entry, +0x1C entries, +0x20 bytes of a block, +0x28 bytes of a block's size (2), +0x2C the
 *   kind of packing, +0x60 the table: the file's bytes from 32 on, the entries sorted by their first 16 bytes.
 *   an entry: 16 bytes checksum of the name, u32 its first block, 5 bytes its length, 5 bytes where its first block lies. After the
 *   entries the packed size of every block, 0 = 65,536 (not packed). A file's blocks lie one behind the other.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../runtime/ppu/ppu_context.h"
#include "ps3emu/ppu_hooks.h"
#include "ps3emu/ps3_edition.h"
#include "ps3emu/inf1_archive.h"
#include "ps3emu/ps3_problems.h"

#ifndef _WIN32
void inf1_archive_install(int (*waits)(void)) { (void)waits; }
#else
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "ps3emu/pc_inflate.h"
#include "ps3emu/pc_stats.h"

extern uint8_t* vm_base;
extern uint32_t ppu_vm_size;                        /* 0 = all 4 GB */
void ppu_lean_st32(uint32_t ea, uint32_t v);        /* a store of the game's */

#define READ_PART    EA(0x0042BE38)         /* r3 the unpacker, r4 op, r5 archive, r6 the file's number in it */
enum {
    BLOCK = 65536, HEAD = 32, ENTRY = 30,
    ARCHIVES = 16, HELPERS = 3, KEPT = 8, SPACES = 4,
    PIECE_BLOCKS = 64, PIECE = 1 << 20,     /* the most that is read before it is unpacked */
    ALONE_BLOCKS = 8,               /* the same without helpers: stays in the processor's cache */
    BUFFER = PIECE + BLOCK,
    UNDER_WAY = 1, CALLED_OFF = -132, TOO_SHORT = -133
};

/* ---- the archives ---- */
typedef struct {
    uint32_t game, table;           /* the game's object and its table */
    int state;                      /* 0 not looked at, 1 known, -1 not one of ours */
    HANDLE file;
    uint8_t* bytes;                 /* the table, its entries in the game's order */
    uint32_t files, blocks, size;
    uint32_t* packed;               /* each block's size in the file */
} archive;
static archive s_archive[ARCHIVES];
static SRWLOCK s_names = SRWLOCK_INIT;
static int s_mode = 1, s_log;
static int (*s_waits)(void);
static uint64_t *s_requests, *s_blocks, *s_bytes, *s_us, *s_shared, *s_left, *s_odd;

static inline uint32_t be32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
static inline uint64_t be40(const uint8_t* p) { return (uint64_t)p[0] << 32 | be32(p + 1); }
static inline uint32_t g32(uint32_t ea) { return be32(vm_base + ea); }
static inline uint64_t g64(uint32_t ea) { uint64_t v; memcpy(&v, vm_base + ea, 8); return __builtin_bswap64(v); }
static int fits(uint32_t ea, uint64_t n) { return ea >= 0x10000u && ea + n <= (ppu_vm_size ? ppu_vm_size : 0xFFFFF000ull); }
static double now_us(void)
{
    static double f;
    LARGE_INTEGER c;
    if (f == 0.0) { QueryPerformanceFrequency(&c); f = 1e6 / (double)c.QuadPart; }
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * f;
}

static int read_at(HANDLE h, uint64_t at, void* to, uint32_t n)
{
    while (n) {
        OVERLAPPED o = { 0 };
        o.Offset = (DWORD)at; o.OffsetHigh = (DWORD)(at >> 32);
        DWORD got = 0;
        if (!ReadFile(h, to, n, &got, &o) || !got) return 0;
        at += got; to = (uint8_t*)to + got; n -= got;
    }
    return 1;
}

static int entry_order(const void* a, const void* b) { return memcmp(a, b, ENTRY); }

/* Is this file the archive whose table lies at `table`? The game has sorted the entries by their names' checksums since it read
 * them (it looks for a name by halves), so the two are compared sorted; its order is the one that counts. */
static int same_table(archive* a, const char* path, uint32_t files)
{
    wchar_t wide[1200];
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, 1200) && !MultiByteToWideChar(CP_ACP, 0, path, -1, wide, 1200)) return 0;
    HANDLE h = CreateFileW(wide, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    uint8_t head[HEAD];
    uint8_t *t = NULL, *own = NULL;
    uint32_t* packed = NULL;
    if (!read_at(h, 0, head, HEAD) || memcmp(head, "PSAR", 4) || memcmp(head + 8, "zlib", 4)) goto no;
    const uint32_t whole = be32(head + 12), n = be32(head + 20);
    if (be32(head + 16) != ENTRY || be32(head + 24) != BLOCK || n != files || whole <= HEAD || whole > (64u << 20)) goto no;
    const uint32_t size = whole - HEAD;
    if ((uint64_t)n * ENTRY > size || !fits(a->table, size)) goto no;
    t = (uint8_t*)malloc(size);
    own = (uint8_t*)malloc(size);
    if (!t || !own || !read_at(h, HEAD, t, size) || memcmp(t + n * ENTRY, vm_base + a->table + n * ENTRY, size - n * ENTRY)) goto no;
    memcpy(own, vm_base + a->table, size);
    qsort(t, n, ENTRY, entry_order);
    qsort(own, n, ENTRY, entry_order);
    if (memcmp(t, own, (size_t)n * ENTRY)) goto no;
    memcpy(own, vm_base + a->table, size);
    const uint32_t blocks = (size - n * ENTRY) / 2;
    packed = (uint32_t*)malloc(((size_t)blocks + 1) * 4);
    if (!packed) goto no;
    for (uint32_t i = 0; i < blocks; i++) {
        const uint8_t* p = t + n * ENTRY + 2 * i;
        const uint32_t v = (uint32_t)p[0] << 8 | p[1];
        packed[i] = v ? v : BLOCK;
    }
    free(t);
    a->file = h; a->bytes = own; a->files = n; a->blocks = blocks; a->size = size; a->packed = packed;
    return 1;
no:
    free(t);
    free(own);
    CloseHandle(h);
    return 0;
}

/* The archive at `game`, or NULL: the game's code reads it. */
static archive* find(uint32_t game)
{
    const uint32_t table = g32(game + 0x60), files = g32(game + 0x1C);
    archive* a = NULL;
    AcquireSRWLockShared(&s_names);
    for (int i = 0; i < ARCHIVES; i++) if (s_archive[i].game == game && s_archive[i].table == table && s_archive[i].state) { a = &s_archive[i]; break; }
    ReleaseSRWLockShared(&s_names);
    if (a) return a->state > 0 && a->files == files ? a : NULL;

    if (!table || g32(game + 0x18) != ENTRY || g32(game + 0x20) != BLOCK || vm_base[game + 0x28] != 2) return NULL;
    if (!fits(table, (uint64_t)files * ENTRY)) return NULL;
    for (uint32_t i = 1; i < files; i++) if (memcmp(vm_base + table + (i - 1) * ENTRY, vm_base + table + i * ENTRY, 16) > 0) return NULL;  /* not sorted yet: next time */
    AcquireSRWLockExclusive(&s_names);
    archive* free_one = NULL;
    for (int i = 0; i < ARCHIVES; i++) {
        archive* k = &s_archive[i];
        if (k->state && k->game == game && k->table == table) { a = k; break; }
        if (!k->state && !free_one) free_one = k;
    }
    if (!a && free_one) {
        a = free_one;
        a->game = game; a->table = table;
        char path[1100];
        int state = -1;
        for (int i = 0; state < 0 && ps3_fs_archive_path(i, path, sizeof path); i++)
            if (same_table(a, path, files)) state = 1;
        if (state > 0) fprintf(stderr, "[archive] %s: %u files in %u blocks, read the PC way (PS3_PC_ARCHIVE)\n", path, a->files, a->blocks);
        else fprintf(stderr, "[archive] the table of the archive at %08X (%u files) is no file's: the game's own code reads it\n", game, files);
        MemoryBarrier();
        a->state = state;
    }
    ReleaseSRWLockExclusive(&s_names);
    return a && a->state > 0 && a->files == files ? a : NULL;
}

/* ---- unpacking, alone or with helpers ---- */
typedef struct { const uint8_t* in; uint8_t* out; uint32_t n_in, n_out; } one;
typedef struct { one t[PIECE_BLOCKS]; LONG n; volatile LONG next, bad; int inside; } batch;     /* inside: helpers in it (under the lock) */
static SRWLOCK s_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE s_come = CONDITION_VARIABLE_INIT, s_gone = CONDITION_VARIABLE_INIT;
static batch* s_batch;              /* the one the helpers may take from (under the lock) */
static int s_helpers = -1;          /* threads there are; -1 = not started yet */
static volatile LONG s_taken;       /* a request has the helpers */

static void unpack(batch* b)
{
    LONG i;
    while ((i = InterlockedIncrement(&b->next) - 1) < b->n) {
        const one* t = &b->t[i];
        if (t->n_in == t->n_out) memcpy(t->out, t->in, t->n_out);
        else if (!pc_inflate_zlib(t->in, t->n_in, t->out, t->n_out, 0)) InterlockedExchange(&b->bad, 1);
    }
}
static DWORD WINAPI helper(LPVOID unused)
{
    (void)unused;
    AcquireSRWLockExclusive(&s_lock);
    for (;;) {
        batch* b = s_batch;
        if (!b || b->next >= b->n) { SleepConditionVariableSRW(&s_come, &s_lock, INFINITE, 0); continue; }
        b->inside++;
        ReleaseSRWLockExclusive(&s_lock);
        unpack(b);
        AcquireSRWLockExclusive(&s_lock);
        if (!--b->inside) WakeAllConditionVariable(&s_gone);
    }
}
static int helpers_start(void)
{
    if (s_helpers < 0) {            /* (the caller has s_taken: only one gets here) */
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        int want = (int)si.dwNumberOfProcessors / 2 - 1, have = 0;
        if (want > HELPERS) want = HELPERS;
        while (have < want) {
            HANDLE h = CreateThread(NULL, 256 << 10, helper, NULL, 0, NULL);
            if (!h) break;
            SetThreadDescription(h, L"archive helper");
            CloseHandle(h);
            have++;
        }
        s_helpers = have;
    }
    return s_helpers;
}
static void share(batch* b)
{
    AcquireSRWLockExclusive(&s_lock);
    s_batch = b;
    ReleaseSRWLockExclusive(&s_lock);
    WakeAllConditionVariable(&s_come);
}
static void finish(batch* b, int shared)
{
    unpack(b);
    if (!shared) return;
    AcquireSRWLockExclusive(&s_lock);
    if (s_batch == b) s_batch = NULL;
    while (b->inside) SleepConditionVariableSRW(&s_gone, &s_lock, INFINITE, 0);
    ReleaseSRWLockExclusive(&s_lock);
}

/* ---- blocks of which only a part was wanted: the rest is often wanted next ---- */
static struct { const archive* a; uint32_t block; uint64_t used; uint8_t* bytes; } s_kept[KEPT];
static uint64_t s_turn;
static SRWLOCK s_keep = SRWLOCK_INIT;
static int kept(const archive* a, uint32_t block, uint32_t from, uint8_t* to, uint32_t n)
{
    int found = 0;
    AcquireSRWLockExclusive(&s_keep);
    for (int i = 0; i < KEPT; i++) if (s_kept[i].a == a && s_kept[i].block == block) {
        memcpy(to, s_kept[i].bytes + from, n);
        s_kept[i].used = ++s_turn;
        found = 1;
        break;
    }
    ReleaseSRWLockExclusive(&s_keep);
    return found;
}
static void keep(const archive* a, uint32_t block, const uint8_t* bytes)
{
    AcquireSRWLockExclusive(&s_keep);
    int k = 0;
    for (int i = 1; i < KEPT; i++) if (s_kept[i].used < s_kept[k].used) k = i;
    if (!s_kept[k].bytes) s_kept[k].bytes = (uint8_t*)malloc(BLOCK);
    if (s_kept[k].bytes) {
        memcpy(s_kept[k].bytes, bytes, BLOCK);
        s_kept[k].a = a; s_kept[k].block = block; s_kept[k].used = ++s_turn;
    }
    ReleaseSRWLockExclusive(&s_keep);
}

/* ---- a request ---- */
typedef struct { uint8_t in[2][BUFFER]; uint8_t part[2][BLOCK]; batch b[2]; } space;
static space* s_space[SPACES];
static volatile LONG s_space_used;
static SRWLOCK s_space_lock = SRWLOCK_INIT;
static space* space_get(void)
{
    space* p = NULL;
    AcquireSRWLockExclusive(&s_space_lock);
    for (int i = 0; i < SPACES && !p; i++) if (!(s_space_used >> i & 1)) {
        if (!s_space[i]) s_space[i] = (space*)malloc(sizeof(space));
        p = s_space[i];
        if (p) s_space_used |= 1 << i;
        break;
    }
    ReleaseSRWLockExclusive(&s_space_lock);
    return p;
}
static void space_put(space* p)
{
    AcquireSRWLockExclusive(&s_space_lock);
    for (int i = 0; i < SPACES; i++) if (s_space[i] == p) s_space_used &= ~(1 << i);
    ReleaseSRWLockExclusive(&s_space_lock);
}

static int called_off(uint32_t op) { const uint32_t r = g32(op + 8); return r && (g32(r + 0x28) >> 9 & 1); }

/* Bytes [from, to) of file `f` to `out`. The bytes done (fewer when called off), -1 = failed. */
static int64_t fetch(const archive* a, uint32_t f, uint64_t from, uint64_t to, uint8_t* out, uint32_t op, int shared, uint32_t* n_blocks, int* last_packed)
{
    const uint8_t* e = a->bytes + (size_t)f * ENTRY;
    const uint64_t length = be40(e + 20);
    const uint32_t first = be32(e + 16), b0 = first + (uint32_t)(from / BLOCK), b1 = first + (uint32_t)((to - 1) / BLOCK);
    const uint64_t in_file = (length + BLOCK - 1) / BLOCK;
    if (first >= a->blocks || in_file > a->blocks - first || b1 - first >= in_file) return -1;
    uint64_t at = be40(e + 25);
    int packed = 0;
    for (uint32_t b = first; b < b0; b++) at += a->packed[b];
#define PLAIN(b) ((uint32_t)((b) - first == in_file - 1 ? length - (uint64_t)((b) - first) * BLOCK : BLOCK))
    for (uint32_t b = b0; b <= b1; b++) packed |= a->packed[b] != PLAIN(b);
    *n_blocks = b1 - b0 + 1;
    *last_packed = a->packed[b1] != PLAIN(b1);
    if (!packed) {                  /* nothing to unpack (the voices): straight from the file */
        return to - from <= 0x7FFFFFFFu && read_at(a->file, at + from % BLOCK, out, (uint32_t)(to - from)) ? (int64_t)(to - from) : -1;
    }

    space* s = space_get();
    if (!s) return -1;
    int64_t done = 0;
    int ok = 1, which = 0;
    struct { uint32_t block, skip, n; uint8_t* to; int part; } half[2][2];      /* the request's first and last block, when only a part is wanted */
    int halves[2] = { 0, 0 };
    uint32_t piece_end[2] = { b0, b0 };
    uint32_t b = b0;
    /* fills buffer w with the next blocks */
#define FILL(w) do { \
        batch* t = &s->b[w]; \
        t->n = 0; t->next = t->bad = 0; t->inside = 0; halves[w] = 0; \
        uint32_t n = 0, c = b; \
        while (c <= b1 && c - b < (uint32_t)(shared ? PIECE_BLOCKS : ALONE_BLOCKS) && n + a->packed[c] <= PIECE) n += a->packed[c++]; \
        if (!read_at(a->file, at, s->in[w], n)) { ok = 0; break; } \
        at += n; \
        const uint8_t* in = s->in[w]; \
        for (uint32_t k = b; k < c; k++) { \
            const uint64_t lies = (uint64_t)(k - first) * BLOCK; \
            const uint32_t plain = PLAIN(k), skip = lies < from ? (uint32_t)(from - lies) : 0, end = lies + plain > to ? (uint32_t)(to - lies) : plain; \
            one* j = &t->t[t->n]; \
            j->in = in; j->n_in = a->packed[k]; j->n_out = plain; j->out = out + (lies + skip - from); \
            in += a->packed[k]; \
            if (a->packed[k] > plain) { ok = 0; break; } \
            if (skip || end < plain) { \
                if (kept(a, k, skip, j->out, end - skip)) continue; \
                const int h = halves[w]++; \
                half[w][h].block = k; half[w][h].skip = skip; half[w][h].n = end - skip; half[w][h].to = j->out; half[w][h].part = k != b0; \
                j->out = s->part[k != b0]; \
            } \
            t->n++; \
        } \
        b = c; piece_end[w] = c; \
    } while (0)

    FILL(0);
    while (ok) {
        const int w = which, more = b <= b1;
        batch* t = &s->b[w];
        if (shared && t->n > 1) share(t);
        if (more && shared) FILL(w ^ 1);        /* the next piece is read while the helpers unpack this one */
        finish(t, shared && t->n > 1);
        if (t->bad) ok = 0;
        if (!ok) break;
        for (int h = 0; h < halves[w]; h++) {
            memcpy(half[w][h].to, s->part[half[w][h].part] + half[w][h].skip, half[w][h].n);
            keep(a, half[w][h].block, s->part[half[w][h].part]);
        }
        const uint64_t upto = (uint64_t)(piece_end[w] - first) * BLOCK;
        done = (int64_t)((upto < to ? upto : to) - from);
        if (!more || called_off(op)) break;
        if (shared) which ^= 1;
        else FILL(w);
    }
#undef FILL
#undef PLAIN
    space_put(s);
    return ok ? done : -1;
}

static void check(ppu_context* ctx, ppu_hook_body body, const archive* a, uint32_t f, uint64_t from, uint64_t to, uint32_t ea, uint32_t op, uint32_t req)
{
    static volatile LONG same, different;
    uint8_t* mine = (uint8_t*)malloc((size_t)(to - from));
    uint32_t blocks = 0;
    int last = 0;
    const int shared = !InterlockedExchange(&s_taken, 1);
    const int64_t n = mine ? fetch(a, f, from, to, mine, op, shared && helpers_start() > 0, &blocks, &last) : -1;
    if (shared) InterlockedExchange(&s_taken, 0);
    const uint64_t before = g64(req + 0x40);
    ppu_hook_call(ctx, body);
    const int64_t theirs = (int64_t)(g64(req + 0x40) - before);
    const int good = n == theirs && n == (int64_t)(to - from) && !memcmp(mine, vm_base + ea, (size_t)n);
    const LONG k = InterlockedIncrement(good ? &same : &different);
    if (!good || !(k & (k - 1)) || !(k % 500)) fprintf(stderr, "[archive] check: %ld the same, %ld different%s (file %u, %llu bytes at %llu: mine %lld, the game's %lld, error %d)\n",
        same, different, good ? "" : "  <= THIS ONE", f, (unsigned long long)(to - from), (unsigned long long)from, (long long)n, (long long)theirs, (int)g32(req + 4));
    free(mine);
}

static void read_part(ppu_context* ctx, ppu_hook_body body)
{
    const uint32_t op = (uint32_t)ctx->gpr[4], game = (uint32_t)ctx->gpr[5], f = (uint32_t)ctx->gpr[6];
    const uint32_t req = g32(op + 0x24), ea = g32(req + 0x48);
    const int64_t at = (int64_t)g64(req + 0x30), want = (int64_t)g64(req + 0x38);
    const archive* a = at >= 0 && want > 0 && !called_off(op) ? find(game) : NULL;
    if (!a || f >= a->files) { pc_stat_add(s_left, 1); ppu_hook_call(ctx, body); return; }
    const uint8_t* e = a->bytes + (size_t)f * ENTRY;
    const uint64_t length = be40(e + 20), from = (uint64_t)at, to = (uint64_t)want > length - (from < length ? from : length) ? length : from + (uint64_t)want;
    if (from >= to || to - from > (256u << 20) || !fits(ea, to - from) || memcmp(e, vm_base + a->table + (size_t)f * ENTRY, ENTRY)) {
        pc_stat_add(s_left, 1); ppu_hook_call(ctx, body); return;
    }
    {   /* the sizes of the blocks up to the last wanted one */
        const uint32_t first = be32(e + 16), n = (uint32_t)((to - 1) / BLOCK) + 1;
        const size_t sizes = (size_t)a->files * ENTRY + 2 * (size_t)first;
        if (sizes + 2 * (size_t)n > a->size || memcmp(a->bytes + sizes, vm_base + a->table + sizes, 2 * (size_t)n)) { pc_stat_add(s_odd, 1); ppu_hook_call(ctx, body); return; }
    }
    if (s_mode == 2) { check(ctx, body, a, f, from, to, ea, op, req); return; }

    const double t0 = now_us();
    uint32_t blocks = 0;
    int last = 0;
    const int waits = s_waits && s_waits();
    int shared = waits && to - from > BLOCK && !InterlockedExchange(&s_taken, 1);
    const int mine = shared;
    if (shared && helpers_start() < 1) shared = 0;
    ps3_fs_host_write(ea, (uint32_t)(to - from), 0);
    const int64_t n = fetch(a, f, from, to, vm_base + ea, op, shared, &blocks, &last);
    ps3_fs_host_write(ea, (uint32_t)(to - from), 1);
    if (mine) InterlockedExchange(&s_taken, 0);
    if (n < 0) {
        ps3_problem("game file", "part of an archive (%08X, file %u, %llu bytes at %llu) cannot be read or unpacked: the game's own code tries",
                    game, f, (unsigned long long)(to - from), (unsigned long long)from);
        pc_stat_add(s_odd, 1);
        ppu_hook_call(ctx, body);
        return;
    }
    const uint64_t sum = g64(req + 0x40) + (uint64_t)n;
    ppu_lean_st32(req + 0x40, (uint32_t)(sum >> 32));
    ppu_lean_st32(req + 0x44, (uint32_t)sum);
    if (n < (int64_t)(to - from)) ppu_lean_st32(req + 4, (uint32_t)CALLED_OFF);
    else if (last) { const uint32_t counts = g32(op + 0x34); if (counts) { const uint32_t c = counts + 4 * g32(game + 0x2C); ppu_lean_st32(c, g32(c) + 1); } }
    if (g32(req + 4) == UNDER_WAY) ppu_lean_st32(req + 4, sum == (uint64_t)want ? 0u : (uint32_t)TOO_SHORT);
    ps3_fs_host_done((uint64_t)n);
    const double us = now_us() - t0;
    pc_stat_add(s_requests, 1); pc_stat_add(s_blocks, blocks); pc_stat_add(s_bytes, (uint64_t)n); pc_stat_add(s_us, (uint64_t)us);
    if (shared) pc_stat_add(s_shared, 1);
    if (s_log) {
        static double end;
        fprintf(stderr, "[archive] at %.3f ms file %u of %08X: %llu bytes at %llu, %u blocks, %.0f us%s, %.0f us after the last\n", t0 / 1e3, f, game, (unsigned long long)n,
                (unsigned long long)from, blocks, us, shared ? " with helpers" : "", end > 0.0 ? t0 - end : 0.0);
        end = now_us();
    }
}

void inf1_archive_install(int (*waits)(void))
{
    const char* e = getenv("PS3_PC_ARCHIVE");
    if (e && *e) s_mode = atoi(e);
    e = getenv("PS3_PC_ARCHIVE_LOG");
    s_log = e && *e && *e != '0';
    if (!s_mode) return;
    s_waits = waits;
    s_requests = pc_stat_slot("Loading", "archive requests", "parts of files read from the archives by the PC's code", PC_STAT_COUNT);
    s_blocks = pc_stat_slot("Loading", "archive blocks", "blocks of 64 KB in them", PC_STAT_COUNT);
    s_bytes = pc_stat_slot("Loading", "archive bytes", "their bytes, unpacked", PC_STAT_COUNT);
    s_us = pc_stat_slot("Loading", "archive time (us)", "how long reading and unpacking took", PC_STAT_COUNT);
    s_shared = pc_stat_slot("Loading", "archive helped", "requests the helper threads unpacked too", PC_STAT_COUNT);
    s_left = pc_stat_slot("Loading", "archive left to the game", "requests the game's own code did", PC_STAT_COUNT);
    s_odd = pc_stat_slot("Loading", "archive changed or failed", "requests whose table was changed, or that failed: the game's own code did them", PC_STAT_COUNT);
    ppu_hook_set(READ_PART, read_part);
}
#endif
