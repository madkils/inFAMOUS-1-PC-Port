/* What a test against the translated functions stands on (against_translated.py): 4 GB of address space as the game's memory with the
 * image in it, the engine's symbols, a stub for every function that is not under test, and a comparison of two runs. */
#pragma once
#include <stdio.h>
#include <stdlib.h>
#include <initializer_list>
#include <windows.h>
#undef near
#undef far
#undef small
#include "game_functions.h"

extern "C" {
uint8_t* vm_base;
unsigned char g_ppu_st_pmap[1u << 20];
static int s_armed;
static unsigned char s_bitmap[1u << 22];
int* const g_spu_coh_armed = &s_armed;
unsigned char* const g_spu_coh_bitmap = s_bitmap;
uint64_t g_ppu_icall_tbl[8192];
constinit PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*) = 0;
int vm_inline_ok = 1;
uint32_t ppu_vm_size, ppu_hle_inject_base;
void ppu_store_coh_notify(uint32_t, uint32_t) {}
void ppu_store_pm_recheck(uint32_t, uint32_t) {}
void ppu_lean_st8(uint32_t a, uint8_t v) { vm_base[a] = v; }
void ppu_lean_st16(uint32_t a, uint16_t v) { v = __builtin_bswap16(v); memcpy(vm_base + a, &v, 2); }
void ppu_lean_st32(uint32_t a, uint32_t v) { v = __builtin_bswap32(v); memcpy(vm_base + a, &v, 4); }
void ppu_lean_st64(uint32_t a, uint64_t v) { v = __builtin_bswap64(v); memcpy(vm_base + a, &v, 8); }
uint64_t spu_lockline_mask_ea(uint32_t) { return 0; }
void spu_lockline_lock_mask(uint64_t) {}
void spu_lockline_unlock_mask(uint64_t) {}
void spu_coh_notify_write_except(uint32_t, const void*) {}
int ppu_stwcx32(uint64_t a, uint32_t, uint32_t v) { ppu_lean_st32((uint32_t)a, v); return 1; }
int ppu_stdcx64(uint64_t a, uint64_t, uint64_t v) { ppu_lean_st64((uint32_t)a, v); return 1; }
void ppu_resv_line_note(uint64_t) {}
void ps3_hle_call(unsigned, ppu_context*) { abort(); }
void lv2_syscall(ppu_context*) { abort(); }
#ifndef HARNESS_OWN_CLOCK
uint64_t ppu_timebase_now(void) { return 1; }                 /* (the game waits until it is not 0) */
#endif
}
static const ppu_context* harness_running;                       /* whose return addresses a fault shows */
static uint64_t harness_word64(uint32_t a) { uint64_t v; memcpy(&v, vm_base + a, 8); return __builtin_bswap64(v); }
static LONG WINAPI harness_fault(EXCEPTION_POINTERS* e)
{
    fprintf(stderr, "FAULT %08lX at exe+%llX, game address %llX\n", e->ExceptionRecord->ExceptionCode, (unsigned long long)((char*)e->ExceptionRecord->ExceptionAddress - (char*)GetModuleHandleA(0)),
            e->ExceptionRecord->NumberParameters > 1 ? (unsigned long long)(e->ExceptionRecord->ExceptionInformation[1] - (ULONG_PTR)vm_base) : 0ull);
    if (harness_running) {
        uint64_t frame = harness_running->gpr[1];
        fprintf(stderr, "  called from");
        for (int k = 0; k < 12 && frame >= 0xD0000000u && frame < 0xD0100000u; k++) {
            frame = harness_word64((uint32_t)frame);
            if (frame >= 0xD0000000u && frame < 0xD0100000u) fprintf(stderr, " %06X", (uint32_t)harness_word64((uint32_t)frame + 16));
        }
        fprintf(stderr, "\n");
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

namespace harness {
using game::Addr;

/* ---- random numbers (the same every time) ---- */
static uint64_t s_seed = 0x9E3779B97F4A7C15ull;
static uint32_t rnd() { s_seed ^= s_seed << 13; s_seed ^= s_seed >> 7; s_seed ^= s_seed << 17; return (uint32_t)(s_seed >> 32); }
static uint32_t rnd(uint32_t n) { return n ? rnd() % n : 0; }
static float rndf(float lo, float hi) { return lo + (hi - lo) * (float)(rnd() >> 8) * (1.0f / 16777216.0f); }

/* ---- the game's memory ---- */
enum : uint32_t { kArena = 0x30000000, kArenaBytes = 0x200000, kStack = 0xD0000000, kStackBytes = 0x100000 };
static uint32_t s_next;
static uint8_t r8(Addr a) { return vm_base[a]; }
static uint16_t r16(Addr a) { return game::load16(a); }
static uint32_t r32(Addr a) { return game::load32(a); }
static float rf(Addr a) { return game::loadFloat(a); }
static void w8(Addr a, uint8_t v) { vm_base[a] = v; }
static void w16(Addr a, uint16_t v) { ppu_lean_st16(a, v); }
static void w32(Addr a, uint32_t v) { ppu_lean_st32(a, v); }
static void wf(Addr a, float f) { uint32_t v; memcpy(&v, &f, 4); w32(a, v); }
static void w3(Addr a, float x, float y, float z, float w = 0) { wf(a, x); wf(a + 4, y); wf(a + 8, z); wf(a + 12, w); }
static Addr room(uint32_t bytes, uint32_t alignment = 16) { s_next = (s_next + alignment - 1) & (0u - alignment); const Addr a = s_next; s_next += bytes; if (s_next > kArena + kArenaBytes) abort(); return a; }
static void clearArena() { memset(vm_base + kArena, 0, kArenaBytes); s_next = kArena + 0x1000; }

static void start(const char* image)
{
    SetUnhandledExceptionFilter(harness_fault);
    vm_base = (uint8_t*)VirtualAlloc(0, 1ull << 32, MEM_RESERVE, PAGE_NOACCESS);
    memset(g_ppu_st_pmap, 1, sizeof g_ppu_st_pmap);
    VirtualAlloc(vm_base + kArena, kArenaBytes, MEM_COMMIT, PAGE_READWRITE);
    VirtualAlloc(vm_base + kStack, kStackBytes, MEM_COMMIT, PAGE_READWRITE);
    FILE* f = image && *image ? fopen(image, "rb") : 0;
    if (!f) { fprintf(stderr, "no image (--image): the constants of the game are missing\n"); exit(2); }
    uint8_t h[64], p[56];
    const auto be = [](const uint8_t* b, int n) { uint64_t v = 0; while (n--) v = v << 8 | *b++; return v; };
    fread(h, 1, 64, f);
    for (uint64_t i = 0, at = be(h + 32, 8), n = be(h + 56, 2); i < n; i++) {
        fseek(f, (long)(at + 56 * i), SEEK_SET);
        fread(p, 1, 56, f);
        const uint32_t va = (uint32_t)be(p + 16, 8), file = (uint32_t)be(p + 32, 8), mem = (uint32_t)be(p + 40, 8);
        if (be(p, 4) != 1 || !mem) continue;
        VirtualAlloc(vm_base + va, mem, MEM_COMMIT, PAGE_READWRITE);
        fseek(f, (long)be(p + 8, 8), SEEK_SET);
        fread(vm_base + va, 1, file, f);
    }
    fclose(f);
}

/* ---- calls of what is not under test ---- */
struct Call { uint32_t address; uint32_t r[6]; };
struct Log { int n; Call call[4096]; };
static Log *s_log, s_logs[2];
/* what a stub does and gives back: set by the test; the number of the call, so that both runs get the same */
typedef uint64_t (*Answer)(ppu_context*, uint32_t address, int number);
static Answer s_answer;
static int s_arguments = 2;                                      /* how many registers from r3 are noted */
/* registers a function does not read: the translation may leave anything in them */
typedef bool (*Unread)(uint32_t address, int argument);
static Unread s_unread;
/* methods that only work something out: how often they are asked is not compared (their answer must not go by the call's number) */
static bool (*s_silent)(uint32_t address);

static void stub(ppu_context* c, uint32_t address)
{
    if (address == 0x00448368 || address == 0x00447DAC) { memmove(vm_base + (uint32_t)c->gpr[3], vm_base + (uint32_t)c->gpr[4], (uint32_t)c->gpr[5]); return; }
    if (s_silent && s_silent(address)) { c->gpr[3] = s_answer ? s_answer(c, address, 0) : 0; return; }
    const int k = s_log ? s_log->n++ : 0;
    if (s_log && k < 4096) {
        s_log->call[k].address = address;
        for (int i = 0; i < 6; i++) s_log->call[k].r[i] = i >= s_arguments || (s_unread && s_unread(address, i)) ? 0 : (uint32_t)c->gpr[3 + i] - kStack < kStackBytes ? kStack : (uint32_t)c->gpr[3 + i];      /* (a place on the stack: anywhere) */
    }
    c->gpr[3] = s_answer ? s_answer(c, address, k) : 0;
}

/* ---- two runs of the same input ---- */
static ppu_context s_before, s_after[2];
static void cleanContext(ppu_context* c) { memset(c, 0, sizeof *c); c->gpr[1] = kStack + kStackBytes - 0x4000; c->gpr[2] = 0x0078BFC0; c->thread_id = 1; }

/* what is compared: the arena, and what else the test names (watch) */
struct Memory { uint8_t *was, *pc; uint32_t lo, bytes; };
static Memory s_memory[8] = {{0, 0, kArena, kArenaBytes}};
static int s_memories = 1;
static void watch(Addr lo, uint32_t bytes) { s_memory[s_memories++] = Memory{0, 0, lo, bytes}; }
static int s_failed, s_run, s_declined;

/* What may differ: a word at a game address, the two values. -> true: allowed */
typedef bool (*Allowed)(Addr at, uint32_t game, uint32_t pc);

/* runs pc, then the translated function, on the same memory and registers; the state after is the translated one's */
static bool compare(const char* name, bool (*pc)(ppu_context*), void (*game)(ppu_context*), const ppu_context& in, bool returnsInt, bool returnsVec, Allowed allowed = 0)
{
    for (int i = 0; i < s_memories; i++) {
        Memory& m = s_memory[i];
        if (!m.was) { m.was = (uint8_t*)malloc(m.bytes); m.pc = (uint8_t*)malloc(m.bytes); }
        memcpy(m.was, vm_base + m.lo, m.bytes);
    }
    s_run++;
    ppu_context c = in;
    harness_running = &c;
    s_log = &s_logs[0]; s_log->n = 0;
    const bool taken = pc(&c);
    s_after[0] = c;
    bool good = true;
    /* declined: the game's version goes on with the same registers, nobody puts the arguments back (hookPc in main_thread.cpp) */
    if (!taken && (memcmp(&c.gpr[1], &in.gpr[1], 10 * sizeof in.gpr[0]) || memcmp(&c.fpr[1], &in.fpr[1], 13 * sizeof in.fpr[0]))) {
        good = false;
        fprintf(stderr, "%s run %d: declined, but the arguments are others\n", name, s_run);
    }
    for (int i = 0; i < s_memories; i++) {
        const Memory& m = s_memory[i];
        memcpy(m.pc, vm_base + m.lo, m.bytes);
        if (!taken && memcmp(m.pc, m.was, m.bytes)) { good = false; fprintf(stderr, "%s run %d: declined, but wrote something\n", name, s_run); }
        memcpy(vm_base + m.lo, m.was, m.bytes);
    }
    c = in;
    s_log = &s_logs[1]; s_log->n = 0;
    game(&c);
    s_after[1] = c;
    s_log = 0;
    harness_running = 0;
    if (!taken) { s_declined++; if (!good) s_failed++; return good; }
    int shown = 0;
    const int calls = s_logs[0].n < s_logs[1].n ? s_logs[0].n : s_logs[1].n;
    for (int k = 0; k < calls && k < 4096; k++)
        if (memcmp(&s_logs[0].call[k], &s_logs[1].call[k], sizeof(Call))) {
            const Call &p = s_logs[0].call[k], &g = s_logs[1].call[k];
            if (shown++ < 4) fprintf(stderr, "%s run %d: call %d: game %08X(%X, %X, %X), pc %08X(%X, %X, %X)\n", name, s_run, k, g.address, g.r[0], g.r[1], g.r[2], p.address, p.r[0], p.r[1], p.r[2]);
            break;
        }
    if (s_logs[0].n != s_logs[1].n && shown++ < 4) fprintf(stderr, "%s run %d: the game makes %d calls, the PC version %d\n", name, s_run, s_logs[1].n, s_logs[0].n);
    if (returnsInt && (uint32_t)s_after[0].gpr[3] != (uint32_t)s_after[1].gpr[3]) { shown++; fprintf(stderr, "%s run %d: r3 game %llX, pc %llX\n", name, s_run, (unsigned long long)s_after[1].gpr[3], (unsigned long long)s_after[0].gpr[3]); }
    if (returnsVec && memcmp(&s_after[0].vr[2], &s_after[1].vr[2], 16)) {
        shown++;
        fprintf(stderr, "%s run %d: v2", name, s_run);
        for (int k = 0; k < 4; k++) fprintf(stderr, " %08X/%08X", __builtin_bswap32(s_after[1].vr[2].w[k]), __builtin_bswap32(s_after[0].vr[2].w[k]));
        fprintf(stderr, " (game/pc)\n");
    }
    for (int i = 0; i < s_memories; i++) {
        const Memory& m = s_memory[i];
        if (!memcmp(m.pc, vm_base + m.lo, m.bytes)) continue;
        for (uint32_t k = 0; k < m.bytes; k += 4) {
            uint32_t g, p;
            memcpy(&g, vm_base + m.lo + k, 4); memcpy(&p, m.pc + k, 4);
            if (g == p) continue;
            g = __builtin_bswap32(g); p = __builtin_bswap32(p);
            if (allowed && allowed(m.lo + k, g, p)) continue;
            if (shown++ < 8) fprintf(stderr, "%s run %d: %08X game %08X, pc %08X\n", name, s_run, m.lo + k, g, p);
        }
    }
    if (shown) s_failed++;
    return !shown;
}
static int finish(const char* name)
{
    printf("%s: %d runs, %d declined, %d different\n", name, s_run, s_declined, s_failed);
    return s_failed != 0;
}

}   /* namespace harness */

extern "C" void harness_stub(ppu_context* c, uint32_t address) { harness::stub(c, address); }
extern "C" void ps3_indirect_call_to(ppu_context* c, uint32_t target)
{
    for (const func_entry* e = function_table; e->func; e++)
        if (e->addr == target) { e->func(c); return; }
    harness::stub(c, target);
}
extern "C" void ps3_indirect_call(ppu_context* c) { ps3_indirect_call_to(c, (uint32_t)c->ctr); }

namespace game {
__thread Rehearsal* g_rehearsal = 0;
bool g_checking = false;
void call(ppu_context* c, Method m, uint32_t returnAddress)
{
    const uint64_t toc = c->gpr[2];
    c->gpr[2] = m.toc;
    c->ctr = m.code;
    c->lr = returnAddress;
    ps3_indirect_call(c);
    finishJumps(c);
    c->gpr[2] = toc;
}
}
