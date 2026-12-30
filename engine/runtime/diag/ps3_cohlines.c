/* ps3_cohlines.c -- PS3_COH_LINES=1: see ps3_cohlines.h.
 *
 * Two tables that are only added to, without a lock: a row for each {line, kind, main thread or not, place in the code}, and one for each line
 * (who reserves it, how often, when last). A place is a return address, kept as module + offset. */
#include "ps3emu/ps3_cohlines.h"
#include "ps3emu/pc_stats.h"
#include "../platform/win32_compat.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <intrin.h>

enum { ROWS = 4096, LINES = 1024, TIMES = 512, SHOWN = 30, SHOWN_TIMES = 16, EVERY_MS = 30000, TIME_STRIDE = 17 };
/* key: 1 + line << 33 | kind << 31 | main << 30 | module << 28 | offset (28 bits) */
typedef struct { uint64_t key, n, ticks, timed, held_spu, held_ppu, lost, woke, same, again; uint32_t words, pad; } row;
typedef struct { uint64_t key, by[3], written, last_ms[3], ra[3]; uint32_t place, pad; } line_row;       /* key: line | 1 */
typedef struct { uint64_t key, at[3], n; } time_row;
static row s_row[ROWS], s_was[ROWS];
static line_row s_line[LINES], s_line_was[LINES];
static time_row s_time[TIMES], s_time_was[TIMES];
static uint64_t s_no_room, s_next_ms, s_first_picture, s_last_picture, s_tsc0, s_qpc0, s_begin_ms;
static uint32_t s_saying;
static struct { uintptr_t lo, hi; } s_mod[2];                              /* the program, the game's module */

typedef struct { const void* ra; int kind, same, timed; uint64_t t0, own; row* r; uint32_t last_line; } mine;
static __declspec(thread) mine t_;
static __declspec(thread) int t_main;

extern uint32_t ppu_prof_resolve_host(void* ra);

/* ---- places ---- */
static uintptr_t image_end(uintptr_t base)
{
    const IMAGE_DOS_HEADER* const d = (const IMAGE_DOS_HEADER*)base;
    return base + ((const IMAGE_NT_HEADERS*)(base + (uintptr_t)d->e_lfanew))->OptionalHeader.SizeOfImage;
}
static uint64_t place_of(const void* ra)
{
    const uintptr_t a = (uintptr_t)ra;
    for (int i = 0; i < 2; i++) if (a >= s_mod[i].lo && a < s_mod[i].hi) return (uint64_t)i << 28 | ((a - s_mod[i].lo) & 0xFFFFFFFu);
    return 3ull << 28;
}
static void place_text(char* out, size_t room, uint64_t place)
{
    const unsigned m = (unsigned)(place >> 28) & 3u;
    const uint32_t off = (uint32_t)place & 0xFFFFFFFu;
    if (m == 3) snprintf(out, room, "elsewhere");
    else if (m == 0) snprintf(out, room, "exe+%07X", off);
    else snprintf(out, room, "game+%07X (at or behind %08X)", off, ppu_prof_resolve_host((void*)(s_mod[1].lo + off)));
}

/* ---- the report ---- */
typedef struct { double n; int i; } rank;
static int by_rank(const void* a, const void* b)
{
    const double x = ((const rank*)a)->n, y = ((const rank*)b)->n;
    return x < y ? 1 : x > y ? -1 : 0;
}
static int line_at(uint32_t line)
{
    uint32_t at = (line >> 7) * 0x9E3779B1u >> 22;
    for (int k = 0; k < LINES; k++, at = (at + 1) % LINES) {
        const uint64_t was = __atomic_load_n(&s_line[at].key, __ATOMIC_ACQUIRE);
        if (was == ((uint64_t)line | 1u)) return (int)at;
        if (!was) return -1;
    }
    return -1;
}
static void say(int end)
{
    static const row none; static const line_row no_line; static const time_row no_time;
    static rank order[ROWS];
    static const char* const kinds[4] = { "store", "swap ", "other", "?" };
    const uint64_t now = pc_stats_frames(), ms = GetTickCount64();
    const uint64_t from = end ? s_first_picture : s_last_picture;
    const double pictures = now > from ? (double)(now - from) : 1.0;
    LARGE_INTEGER q, f; QueryPerformanceCounter(&q); QueryPerformanceFrequency(&f);
    const double secs = (double)((uint64_t)q.QuadPart - s_qpc0) / (double)f.QuadPart, ns = secs > 0 ? secs * 1e9 / (double)(__rdtsc() - s_tsc0) : 0.0;
    double main_n[3] = { 0 }, main_us = 0, main_lost = 0, main_same = 0, main_again = 0, rest = 0;
    int rows = 0;
    for (int i = 0; i < ROWS; i++) {
        if (!__atomic_load_n(&s_row[i].key, __ATOMIC_ACQUIRE)) continue;
        const row *const r = &s_row[i], *const w = end ? &none : &s_was[i];
        const double n = (double)(r->n - w->n);
        if (r->key >> 30 & 1) {
            main_n[r->key >> 31 & 3] += n;
            if (r->timed - w->timed) main_us += (double)(r->ticks - w->ticks) / (double)(r->timed - w->timed) * n * ns / 1000.0;
            main_lost += (double)(r->lost - w->lost); main_same += (double)(r->same - w->same); main_again += (double)(r->again - w->again);
        } else rest += n;
        if (n > 0 && (r->key >> 30 & 1)) order[rows++] = (rank){ n, i };          /* the list is the main thread's */
    }
    qsort(order, (size_t)rows, sizeof order[0], by_rank);
    fprintf(stderr, "[coh-lines] ===== %s: %.0f pictures. Main thread, long ways a picture: %.1f stores, %.1f swaps (%.1f us by the clock, stores only); "
            "%.2f took a reservation away, %.1f stored what was there, %.1f went to the same line as the one before. Everybody else: %.1f. No room: %llu\n",
            end ? "the whole run" : "the last 30 s", pictures, main_n[0] / pictures, main_n[1] / pictures, main_us / pictures, main_lost / pictures,
            main_same / pictures, main_again / pictures, rest / pictures, (unsigned long long)s_no_room);
    fprintf(stderr, "[coh-lines] line     | a picture | kind  |  ns each | SPUs that held it, other threads, taken away, sleeper woken (a store) | same, again | words    | who\n");
    static int shown[SHOWN]; int lines = 0;
    for (int k = 0; k < rows && k < SHOWN; k++) {
        const row *const r = &s_row[order[k].i], *const w = end ? &none : &s_was[order[k].i];
        const double n = order[k].n;
        const uint32_t line = (uint32_t)((r->key - 1) >> 33) << 7;
        char who[80];
        place_text(who, sizeof who, (r->key - 1) & 0x3FFFFFFFu);
        fprintf(stderr, "[coh-lines] %08X | %9.2f | %s | %8.0f | %.4f, %.4f, %.4f, %.4f | %3.0f%%, %3.0f%% | %08X | %s\n", line, n / pictures, kinds[(r->key - 1) >> 31 & 3],
                r->timed - w->timed ? (double)(r->ticks - w->ticks) / (double)(r->timed - w->timed) * ns : 0.0, (double)(r->held_spu - w->held_spu) / n,
                (double)(r->held_ppu - w->held_ppu) / n, (double)(r->lost - w->lost) / n, (double)(r->woke - w->woke) / n, 100.0 * (double)(r->same - w->same) / n,
                100.0 * (double)(r->again - w->again) / n, r->words, who);
        const int at = line_at(line);
        int known = at < 0;
        for (int j = 0; j < lines; j++) known |= shown[j] == at;
        if (!known) shown[lines++] = at;
    }
    fprintf(stderr, "[coh-lines] who reserves these lines (a picture, and how many seconds ago for the last time)\n");
    for (int k = 0; k < lines; k++) {
        const line_row *const l = &s_line[shown[k]], *const w = end ? &no_line : &s_line_was[shown[k]];
        char part[3][120], who[80];
        for (int b = 0; b < 3; b++) {
            if (!l->by[b]) { snprintf(part[b], sizeof part[b], "never"); continue; }
            if (b == PS3_COH_BY_SPU) snprintf(who, sizeof who, "program %u at %05X", l->place >> 18, l->place & 0x3FFFFu);
            else place_text(who, sizeof who, l->ra[b]);
            snprintf(part[b], sizeof part[b], "%.3f (%.1f s, %s)", (double)(l->by[b] - w->by[b]) / pictures, (double)(ms - l->last_ms[b]) / 1000.0, who);
        }
        fprintf(stderr, "[coh-lines]   %08X: SPU %s; lwarx %s; marked by PC code %s; written by the SPU side %.3f\n", (uint32_t)l->key & ~127u, part[0], part[1], part[2],
                (double)(l->written - w->written) / pictures);
    }
    rows = 0;
    double all = 0;
    for (int i = 0; i < TIMES; i++) if (__atomic_load_n(&s_time[i].key, __ATOMIC_ACQUIRE)) {
        const double n = (double)(s_time[i].n - (end ? &no_time : &s_time_was[i])->n) * TIME_STRIDE;
        all += n;
        if (n > 0) order[rows++] = (rank){ n, i };
    }
    qsort(order, (size_t)rows, sizeof order[0], by_rank);
    fprintf(stderr, "[coh-lines] the main thread asked for the time about %.1f times a picture (one call in %d looked at; calls inside Windows and the driver are not seen)\n", all / pictures, TIME_STRIDE);
    for (int k = 0; k < rows && k < SHOWN_TIMES; k++) {
        const time_row* const t = &s_time[order[k].i];
        char a[3][80];
        for (int j = 0; j < 3; j++) place_text(a[j], sizeof a[j], t->at[j]);
        fprintf(stderr, "[coh-lines]   time %8.1f | %s < %s < %s\n", order[k].n / pictures, a[0], a[1], a[2]);
    }
    memcpy(s_was, s_row, sizeof s_was); memcpy(s_line_was, s_line, sizeof s_line_was); memcpy(s_time_was, s_time, sizeof s_time_was);
    s_last_picture = now;
}
static void say_end(void) { if (!__atomic_exchange_n(&s_saying, 1u, __ATOMIC_ACQ_REL)) say(1); }

/* ---- counting ---- */
#define ADD(what, by) ((void)__atomic_fetch_add(&(what), (uint64_t)(by), __ATOMIC_RELAXED))

static void lines_from(const void* ra, int kind) { if (!t_.ra) { t_.ra = ra; t_.kind = kind; } }
static void lines_open(const void* ra, int same)
{
    t_.ra = ra; t_.kind = PS3_COH_STORE; t_.same = same; t_.r = NULL; t_.own = 0; t_.timed = 1;
    t_.t0 = __rdtsc();
}
static void lines_close(void)
{
    const uint64_t d = __rdtsc() - t_.t0;
    if (t_.r) { ADD(t_.r->ticks, d > t_.own ? d - t_.own : 0); ADD(t_.r->timed, 1); }
    t_.ra = NULL; t_.r = NULL; t_.timed = 0; t_.same = 0;
}
static line_row* line_row_of(uint32_t line)
{
    const uint64_t key = (uint64_t)line | 1u;
    uint32_t at = (line >> 7) * 0x9E3779B1u >> 22;
    for (int k = 0; k < LINES; k++, at = (at + 1) % LINES) {
        uint64_t was = __atomic_load_n(&s_line[at].key, __ATOMIC_ACQUIRE);
        if (!was && __atomic_compare_exchange_n(&s_line[at].key, &was, key, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) was = key;
        if (was == key) return &s_line[at];
    }
    ADD(s_no_room, 1);
    return NULL;
}
static void lines_reserved(uint32_t ea, int by, uint32_t place, const void* ra)
{
    line_row* const l = line_row_of(ea & ~127u);
    if (by == PS3_COH_BY_LWARX && t_.ra) ra = t_.ra;
    t_.ra = NULL;
    if (!l) return;
    ADD(l->by[by], 1);
    __atomic_store_n(&l->last_ms[by], GetTickCount64(), __ATOMIC_RELAXED);
    __atomic_store_n(&l->ra[by], place_of(ra), __ATOMIC_RELAXED);
    if (by == PS3_COH_BY_SPU) __atomic_store_n(&l->place, place, __ATOMIC_RELAXED);
}
static void lines_note(uint32_t ea, int kind, const void* ra, unsigned held_spu, unsigned held_ppu, int woke)
{
    const uint64_t t0 = __rdtsc();
    const uint32_t line = ea & ~127u;
    if (kind != PS3_COH_OTHER && t_.ra) { ra = t_.ra; kind = t_.kind; }
    const uint64_t key = 1u + ((uint64_t)(line >> 7) << 33 | (uint64_t)kind << 31 | (uint64_t)t_main << 30 | place_of(ra));
    uint32_t at = (uint32_t)((key ^ key >> 31) * 0x9E3779B97F4A7C15ull >> 52);
    row* r = NULL;
    for (int k = 0; k < 64 && !r; k++, at = (at + 1) % ROWS) {
        uint64_t was = __atomic_load_n(&s_row[at].key, __ATOMIC_ACQUIRE);
        if (!was && __atomic_compare_exchange_n(&s_row[at].key, &was, key, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) was = key;
        if (was == key) r = &s_row[at];
    }
    if (!r) ADD(s_no_room, 1);
    else {
        ADD(r->n, 1);
        if (held_spu) ADD(r->held_spu, held_spu);
        if (held_ppu) ADD(r->held_ppu, held_ppu);
        if (held_spu + held_ppu) ADD(r->lost, 1);
        if (woke) ADD(r->woke, 1);
        if (t_.timed && t_.same) ADD(r->same, 1);
        if (line == t_.last_line) ADD(r->again, 1);
        const uint32_t bit = 1u << (ea >> 2 & 31u);
        if (!(__atomic_load_n(&r->words, __ATOMIC_RELAXED) & bit)) __atomic_fetch_or(&r->words, bit, __ATOMIC_RELAXED);
    }
    if (kind == PS3_COH_OTHER) { line_row* const l = line_row_of(line); if (l) ADD(l->written, 1); }
    t_.last_line = line;
    if (t_.timed) { t_.r = r; t_.own += __rdtsc() - t0; } else t_.ra = NULL;
}
/* Printed from here and never from the notes: those run with a line's lock held, and a report takes milliseconds. */
static void maybe_say(void)
{
    const uint64_t ms = GetTickCount64();
    if (ms < __atomic_load_n(&s_next_ms, __ATOMIC_RELAXED) || __atomic_exchange_n(&s_saying, 1u, __ATOMIC_ACQ_REL)) return;
    s_next_ms = ms + EVERY_MS;
    say(0);
    __atomic_store_n(&s_saying, 0u, __ATOMIC_RELEASE);
}

/* ---- who asks for the time: the program's and the module's import of the function is turned to this one ---- */
static BOOL (WINAPI* s_qpc)(LARGE_INTEGER*);
static BOOL WINAPI counted_qpc(LARGE_INTEGER* t)
{
    static __declspec(thread) uint32_t n;
    if (t_main && ++n % TIME_STRIDE == 0) {
        void* a[3] = { 0 };
        RtlCaptureStackBackTrace(1, 3, a, NULL);
        a[0] = __builtin_return_address(0);
        const uint64_t p[3] = { place_of(a[0]), place_of(a[1]), place_of(a[2]) };
        const uint64_t key = 1u | (p[0] * 0x9E3779B97F4A7C15ull ^ p[1] * 0xC2B2AE3D27D4EB4Full ^ p[2] * 0x165667B19E3779F9ull);
        uint32_t at = (uint32_t)(key >> 55);
        for (int k = 0; k < 32; k++, at = (at + 1) % TIMES) {              /* (the main thread alone writes here) */
            if (!s_time[at].key) { memcpy(s_time[at].at, p, sizeof p); __atomic_store_n(&s_time[at].key, key, __ATOMIC_RELEASE); }
            if (s_time[at].key == key) { s_time[at].n++; break; }
        }
    }
    return s_qpc(t);
}
static int turn_import(uintptr_t base, const void* was, const void* now)
{
    const IMAGE_NT_HEADERS* const nt = (const IMAGE_NT_HEADERS*)(base + (uintptr_t)((const IMAGE_DOS_HEADER*)base)->e_lfanew);
    const IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    int n = 0;
    if (!dir.VirtualAddress) return 0;
    for (const IMAGE_IMPORT_DESCRIPTOR* d = (const IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress); d->Name; d++)
        for (void** slot = (void**)(base + d->FirstThunk); *slot; slot++) {
            DWORD old;
            if (*slot != was || !VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &old)) continue;
            __atomic_store_n(slot, (void*)now, __ATOMIC_RELEASE);
            VirtualProtect(slot, sizeof *slot, old, &old);
            n++;
        }
    return n;
}

void ps3_coh_lines_begin(void)
{
    const char* const e = getenv("PS3_COH_LINES");
    if (!e || !*e || *e == '0') return;
    const HMODULE kernel = GetModuleHandleA("kernel32.dll");
    extern void* ps3_coh_lines_game_address(void);                         /* ppu_loader.cpp: any function of the game's */
    HMODULE game = NULL;
    s_mod[0].lo = (uintptr_t)GetModuleHandleA(NULL);
    s_mod[0].hi = image_end(s_mod[0].lo);
    void* const in_game = ps3_coh_lines_game_address();
    if (in_game && GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)in_game, &game) &&
        (uintptr_t)game != s_mod[0].lo) { s_mod[1].lo = (uintptr_t)game; s_mod[1].hi = image_end(s_mod[1].lo); }
    s_qpc = (BOOL (WINAPI*)(LARGE_INTEGER*))(void*)GetProcAddress(kernel, "QueryPerformanceCounter");
    int turned = 0;
    if (s_qpc) for (int i = 0; i < 2; i++) if (s_mod[i].lo) turned += turn_import(s_mod[i].lo, (const void*)s_qpc, (const void*)counted_qpc);
    LARGE_INTEGER q; QueryPerformanceCounter(&q);
    s_qpc0 = (uint64_t)q.QuadPart; s_tsc0 = __rdtsc();
    s_first_picture = s_last_picture = pc_stats_frames();
    s_begin_ms = GetTickCount64(); s_next_ms = s_begin_ms + EVERY_MS;
    t_main = 1;
    pc_stats_on_frame(maybe_say);
    atexit(say_end);
    fprintf(stderr, "[coh-lines] on: program at %p, game module at %p, %d import(s) of the clock counted\n", (void*)s_mod[0].lo, (void*)s_mod[1].lo, turned);
    static const ps3_coh_lines_calls calls = { lines_from, lines_open, lines_close, lines_note, lines_reserved };
    __atomic_store_n(&g_ps3_coh_lines, &calls, __ATOMIC_RELEASE);
}

#else   /* the places are Windows modules: nothing to count with elsewhere yet */
void ps3_coh_lines_begin(void) {}
#endif
