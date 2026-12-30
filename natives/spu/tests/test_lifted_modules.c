/* Job modules that no recording exists for: every function of the translated code against the interpreter, on made-up input. No engine, no
 * window, one thread. Written for the four kinds of jobs that no run of the game had started (212 surround music, 216 fog volumes, 217 marks
 * that particles leave, 219 occlusion boxes); works for any module.
 *
 *   F="-std=gnu17 -O1 -DPS3_GAME_MODULE=1 -DSPU_FLOAT_RZ_ONLY=1 -DSPU_LS_FASTPATH=1 -D_CRT_SECURE_NO_WARNINGS -fno-strict-aliasing -fwrapv
 *      -ffp-contract=off -w -Iengine/include -Iengine/runtime/spu -Iengine/include/ps3emu"
 *   P=<work/port/spu>; M=jobmod_dd9ad41fb76a_ebe0
 *   clang $F -march=x86-64-v3 -fsanitize-coverage=trace-pc-guard -DMOD=$M -DCODE="\"$P/$M/spu_recomp.c\"" natives/spu/tests/test_lifted_modules.c -o t.exe
 *   t.exe $P/jobmods/$M.bin [rounds] [seed]                       and once more with -march=x86-64-v2
 *
 * One round: the module in a local store of numbers and small addresses, registers alike, a function of the module, a return address outside.
 * The interpreter runs it first, with an end to its patience; when it comes back, the translated code gets the same store and has to leave the
 * same registers, the same store and the same transfers. The transfers go to a made-up main memory: a read gives numbers made from its address.
 * Counted besides: which instructions of the module the interpreter has met, and where the translated code goes that has no translation (the port
 * would interpret from there; it is right but slow) or meets a word that is no instruction (the port would go on with wrong numbers).
 * Exit code 0 = nothing differs. */
#include <stdint.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "spu_context.h"

#ifndef PATIENT
#define PATIENT 60000               /* instructions the interpreter may take for one run */
#endif
#pragma clang attribute push(__attribute__((no_sanitize("coverage"))), apply_to = function)     /* only the module is counted */
/* ---- what the port's runtime gives to translated code, as little of it as is needed ---- */
volatile int g_spu_direct = 1, g_spu_const_bi = 1, g_spu_group_entry = 0, g_spu_bi_targets = 1;
uint8_t g_spu_stack_reset_hint[SPU_HINT_SLOTS];
int g_spu_ls_dbg, g_spu_ls_watch_n;
uint8_t* vm_base;
int (*g_spu_lv2_stop_hook)(spu_context*);

typedef void (*lifted)(spu_context*);
static lifted g_table[SPU_LS_SIZE / 4];
static uint32_t g_starts[8192], g_start_count;
void spu_register_function(uint32_t at, lifted fn) { if (!g_table[at / 4]) g_starts[g_start_count++] = at; g_table[at / 4] = fn; }

enum { BACK = 0x3F000, STOPPED = 1, PATIENCE, LOST, NO_WORD };
static jmp_buf g_out;
static long g_patience;             /* parts of the translated code that may still run */
static int g_lifted_runs;
static uint32_t g_lost_at;
static uint64_t g_mark;             /* a sum over all transfers, in their order */
static uint32_t g_transfers;

void __sanitizer_cov_trace_pc_guard_init(uint32_t* a, uint32_t* b) { for (uint32_t n = 1; a < b; a++) *a = n++; }
void __sanitizer_cov_trace_pc_guard(uint32_t* g) { if (g_lifted_runs && --g_patience < 0) { g_lifted_runs = 0; longjmp(g_out, PATIENCE); } }

static uint32_t mix(uint32_t a) { a ^= a >> 16; a *= 0x7FEB352Du; a ^= a >> 15; a *= 0x846CA68Bu; return a ^ a >> 16; }
static void note(uint32_t w) { g_mark = (g_mark ^ w) * 0x100000001B3ull; }
/* what main memory holds: a mixture of small numbers, floats and zeros, the same for the same address */
static uint32_t held(uint32_t ea)
{
    const uint32_t r = mix(ea / 4 * 2654435761u);
    switch (r >> 29) { case 0: case 1: return 0; case 2: return r & 0xFF; case 3: return (r & 0xFFF) << 4;
    case 4: case 5: return 0x3F000000u | (r & 0x00FFFFFFu); case 6: return 0xC2000000u | (r & 0x00FFFFFFu); default: return r; }
}
static void transfer(spu_context* c, uint32_t lsa, uint32_t ea, uint32_t size, uint32_t cmd)
{
    note(cmd); note(lsa & SPU_LS_MASK); note(ea); note(size); g_transfers++;
    size &= 0x7FFF; if (size > 16384) size = 16384;
    for (uint32_t i = 0; i + 4 <= size; i += 4) {
        if (cmd & 0x40) spu_ls_write32(c, (lsa + i) & (SPU_LS_MASK & ~3u), held(ea + i));
        else note(spu_ls_read32(c, (lsa + i) & (SPU_LS_MASK & ~3u)));
    }
}
void spu_wrch(spu_context* c, uint32_t ch, u128 v)
{
    const uint32_t w = v._u32[0];
    switch (ch) {
    case MFC_LSA: c->mfc_lsa = w; break;
    case MFC_EAH: c->mfc_eah = w; break;
    case MFC_EAL: c->mfc_eal = w; break;
    case MFC_Size: c->mfc_size = w; break;
    case MFC_TagID: c->mfc_tag = w; break;
    case MFC_WrTagMask: c->mfc_tag_mask = w; break;
    case MFC_WrTagUpdate: break;
    case MFC_Cmd: {
        const uint32_t cmd = w & 0xFF;
        if (cmd == MFC_GETLLAR_CMD) { for (uint32_t i = 0; i < 128; i += 4) spu_ls_write32(c, ((c->mfc_lsa & ~127u) + i) & SPU_LS_MASK, held((c->mfc_eal & ~127u) + i)); c->atomic_stat = 4; note(c->mfc_eal); }
        else if (cmd == MFC_PUTLLC_CMD || cmd == MFC_PUTLLUC_CMD || cmd == MFC_PUTQLLUC_CMD) { note(c->mfc_eal); for (uint32_t i = 0; i < 128; i += 4) note(spu_ls_read32(c, ((c->mfc_lsa & ~127u) + i) & SPU_LS_MASK)); c->atomic_stat = cmd == MFC_PUTLLUC_CMD ? 2 : 0; }
        else if ((cmd & 0x04) && (cmd & 0x60) && cmd < 0x80) {                    /* a list of transfers */
            uint32_t at = c->mfc_lsa, n = c->mfc_size / 8;
            for (uint32_t i = 0; i < n && i < 2048; i++) {
                const uint32_t e = (c->mfc_eal + 8 * i) & (SPU_LS_MASK & ~7u), s = spu_ls_read32(c, e) & 0x7FFF, ea = spu_ls_read32(c, e + 4);
                transfer(c, at, ea, s, cmd & ~4u); at += (s + 15) & ~15u;
            }
        }
        else if (cmd & 0x60) transfer(c, c->mfc_lsa, c->mfc_eal, c->mfc_size, cmd);
        break; }
    default: note(ch); note(w);
    }
}
u128 spu_rdch(spu_context* c, uint32_t ch)
{
    uint32_t w = 0;
    if (ch == MFC_RdTagStat) w = c->mfc_tag_mask;
    else if (ch == MFC_RdAtomicStat) w = c->atomic_stat;
    else if (ch == MFC_RdTagMask) w = c->mfc_tag_mask;
    u128 r; memset(&r, 0, sizeof r); r._u32[0] = w;
    return r;
}
uint32_t spu_rchcnt(spu_context* c, uint32_t ch) { (void)c; (void)ch; return 1; }
void spu_stop(spu_context* c) { note(c->stop_code); g_lifted_runs = 0; longjmp(g_out, STOPPED); }
void spu_halt(spu_context* c) { (void)c; g_lifted_runs = 0; longjmp(g_out, STOPPED); }
void spu_ls_watch_slow(const spu_context* c, uint32_t a, int w, const uint8_t* p, uint32_t pc, uint32_t lr) { }
void spu_ls_watch_dump(const char* why) { }
void spu_irq_ring_note(spu_context* c, char a, uint32_t b, uint32_t d) { }
void spu_spurs_taskset_syscall(spu_context* c) { }
void spu_trace_pc(spu_context* c, uint32_t pc) { }
void spu_trace_rt(spu_context* c, uint32_t rt) { }
int spu_native_entry(spu_context* c, uint32_t at) { return 0; }

/* the job manager lies below the module: a call there gives a place in the store, now and then nothing, and comes back */
static uint32_t g_asked;
static void manager(spu_context* c)
{
    const uint32_t r = mix(++g_asked * 77u + c->pc);
    note(c->pc); note(c->gpr[3]._u32[0]);
    for (int k = 0; k < 4; k++) c->gpr[3]._u32[k] = r % 11 ? 0x12000u + (r & 0x1FF80u) : 0;
    c->pc = c->gpr[0]._u32[0] & (SPU_LS_MASK & ~3u);
}
/* where a computed branch of the translated code goes */
void spu_indirect_branch(spu_context* c)
{
    const uint32_t pc = c->pc & (SPU_LS_MASK & ~3u);
    if (pc == BACK) { g_lifted_runs = 0; longjmp(g_out, STOPPED); }
    c->pc = pc;
    if (pc < 0x4000) { manager(c); if (!c->host_depth) c->tramp_fn = spu_indirect_branch; return; }
    if (g_table[pc / 4]) { g_table[pc / 4](c); return; }
    g_lost_at = pc; g_lifted_runs = 0; longjmp(g_out, LOST);
}
void spu_indirect_branch_mt(spu_context* c) { spu_indirect_branch(c); }
static void drain(spu_context* c) { while (c->tramp_fn) { void (*f)(spu_context*) = c->tramp_fn; c->tramp_fn = 0; f(c); } }
void spu_drain_call(spu_context* c, uint32_t back)
{
    drain(c);
    while ((c->pc & (SPU_LS_MASK & ~3u)) != (back & (SPU_LS_MASK & ~3u))) { spu_indirect_branch(c); drain(c); }
}
void spu_img_restore(spu_context* c, int32_t image) { c->image_id = image; }
void spu_check_stack_reset(spu_context* c, void (*f)(spu_context*)) { }

int g_spu_wrch_inline, g_spu_rdch_inline, g_spu_drain_inline;
uint32_t g_spu_depth_max_pub = 1u << 20;
volatile int g_spu_jobrec_mode;
#include "spu_helpers.h"
#undef spu_rdch                     /* every channel access through the functions above */
#undef spu_wrch
#include "spu_interp.c"             /* the interpreter: it never goes back to translated code here (image -1) */
spu_lifted_fn spu_lifted_lookup(const spu_context* c, uint32_t at) { return 0; }

#undef spu_unsupported
static void no_word(uint32_t pc) { if (g_lifted_runs) { g_lost_at = pc; g_lifted_runs = 0; longjmp(g_out, NO_WORD); } }
#define spu_unsupported(pc, name) no_word(pc)
#pragma clang attribute pop
#include CODE
#pragma clang attribute push(__attribute__((no_sanitize("coverage"))), apply_to = function)

/* ---- made-up input ---- */
static uint32_t g_seed = 1;
static uint32_t rnd(void) { g_seed ^= g_seed << 13; g_seed ^= g_seed >> 17; g_seed ^= g_seed << 5; return g_seed; }
static uint32_t word(uint32_t kind)
{
    const uint32_t r = rnd();
    switch (kind) {
    case 0: return 0x10000u + (r & 0x1FFF0u);                                     /* an address in the store, behind the module */
    case 1: return r & 7;
    case 2: return r & 0x3F;
    case 3: return 0x3F800000u + (r & 0x007FFFFFu) - ((r >> 23 & 3) << 23);       /* about 1 */
    case 4: return 0xC1000000u + (r & 0x01FFFFFFu);
    case 5: return 0;
    case 6: return 0x40000000u + (r & 0x03FFFFFFu);
    default: return r;
    }
}
static uint8_t g_module[SPU_LS_SIZE], g_store[SPU_LS_SIZE];
static uint32_t g_module_size;
static spu_context g_a, g_b;
static uint8_t g_met[SPU_LS_SIZE / 4], g_whole[SPU_LS_SIZE / 4];     /* 1 met, 2 in a run that was compared */
static uint32_t g_run[SPU_LS_SIZE / 4], g_runs;

/* two words that are the same number for the game: the same bits, or floats a few units apart (the translated code may round a sum another way) */
static int same(uint32_t a, uint32_t b)
{
    if (a == b) return 1;
    const uint32_t ea = a >> 23 & 255, eb = b >> 23 & 255;
    if (!ea && !eb && !((a | b) & 0x007FFFFFu)) return 1;                         /* +0, -0 */
    if ((a ^ b) >> 31 || ea < 64 || ea > 190) return 0;
    const int32_t d = (int32_t)(a - b);
    return d >= -4 && d <= 4;
}

int main(int argc, char** argv)
{
    const char* const name = argc > 1 ? argv[1] : "";
    const long rounds = argc > 2 ? atol(argv[2]) : 200;
    if (argc > 3) g_seed = (uint32_t)atol(argv[3]) * 2654435761u | 1;
    FILE* f = fopen(name, "rb");
    if (!f) { printf("no module %s\n", name); return 2; }
    g_module_size = (uint32_t)fread(g_module, 1, 0x30000, f); fclose(f);
#define PASTE2(a, b) a##_##b
#define PASTE(a, b) PASTE2(a, b)
    PASTE(MOD, spu_recomp_register)();
    long ran = 0, back = 0, patience = 0, halted = 0, wrong = 0, lost = 0, no_words = 0, exact = 0;
    _mm_setcsr(_mm_getcsr() | SPU_MXCSR_RZFZ);                                    /* as on every SPU thread of the port */
    static uint32_t lost_list[256]; static long lost_n[256]; int losts = 0;
    for (uint32_t s = 0; s < g_start_count; s++) {
        int came = 0, shown = 0;
        for (long r = 0; r < rounds; r++) {
            const uint32_t style = rnd() % 6;                                     /* what a store is full of */
            for (uint32_t i = 0; i < SPU_LS_SIZE; i += 4) {
                const uint32_t w = style == 0 ? 0 : style == 1 ? word(rnd() & 7) : word((i >> 4) * 2654435761u >> 29);
                g_store[i] = (uint8_t)(w >> 24); g_store[i + 1] = (uint8_t)(w >> 16); g_store[i + 2] = (uint8_t)(w >> 8); g_store[i + 3] = (uint8_t)w;
            }
            memcpy(g_store + 0x4000, g_module, g_module_size);
            memset(g_store + BACK, 0, 16);                                        /* "stop" */
            spu_context_init(&g_a, 0); g_a.image_id = -1;
            memcpy(g_a.ls_store, g_store, SPU_LS_SIZE);
            for (int i = 0; i < 128; i++) {
                const uint32_t kind = rnd() & 7; const int one = rnd() & 1;
                for (int k = 0; k < 4; k++) g_a.gpr[i]._u32[k] = one && k ? g_a.gpr[i]._u32[0] : word(kind);
            }
            memset(&g_a.gpr[0], 0, 16); g_a.gpr[0]._u32[0] = BACK;
            g_a.gpr[1]._u32[0] = 0x3E000; g_a.gpr[1]._u32[1] = 0x2000; g_a.gpr[1]._u32[2] = g_a.gpr[1]._u32[3] = 0;
            memset(&g_a.gpr[126], 0, 16); g_a.gpr[126]._u32[0] = 0x4000;         /* where the module lies */
            spu_context_init(&g_b, 0); memcpy(g_b.gpr, g_a.gpr, sizeof g_a.gpr); memcpy(g_b.ls_store, g_store, SPU_LS_SIZE);
            ran++; g_runs++;
            /* the interpreter */
            g_mark = 1469598103934665603ull; g_transfers = g_asked = 0;
            g_a.status = SPU_STATUS_RUNNING; g_a.pc = g_starts[s];
            int end = 0;
            if (!setjmp(g_out)) {
                for (long n = 0; n < PATIENT; n++) {
                    const uint32_t pc = g_a.pc & (SPU_LS_MASK & ~3u);
                    if (pc == BACK) { end = 1; break; }
                    if (pc < 0x4000) { g_a.pc = pc; manager(&g_a); continue; }
                    if (pc >= 0x4000 + g_module_size) { end = 2; break; }   /* a call through a made-up address */
                    if (memcmp(g_a.ls_store + pc, g_module + pc - 0x4000, 4)) { end = 2; break; }   /* it wrote over itself */
                    spu_ins d; spu_decode1(spu_ls_read32(&g_a, pc), pc, &d);
                    if (d.op == SPU_word || !spu_ls_read32(&g_a, pc)) { end = 3; break; }  /* data, not code */
                    g_met[pc / 4] |= 1; g_run[pc / 4] = g_runs;
                    if (spu_step(&g_a)) { end = 3; break; }
                }
            } else end = 3;
            if (end != 1) { if (!end) patience++; else halted++; continue; }
            back++; came++;
            const uint64_t mark = g_mark; const uint32_t transfers = g_transfers;
            /* the translated code */
            g_mark = 1469598103934665603ull; g_transfers = g_asked = 0;
            g_b.status = SPU_STATUS_RUNNING; g_b.pc = g_starts[s]; g_b.image_id = 1;
            g_patience = 3000000; g_lost_at = 0;
            const int how = setjmp(g_out);
            if (!how) { g_lifted_runs = 1; g_table[g_starts[s] / 4](&g_b); for (;;) { if (!g_b.tramp_fn) g_b.tramp_fn = spu_indirect_branch; drain(&g_b); } }
            g_lifted_runs = 0;
            if (how == LOST || how == NO_WORD) {
                int i = 0; while (i < losts && lost_list[i] != g_lost_at) i++;
                if (i == losts && losts < 256) lost_list[losts++] = g_lost_at;
                if (i < 256) lost_n[i]++;
                if (how == LOST) lost++; else { no_words++; printf("0x%05X: no instruction at 0x%05X\n", g_starts[s], g_lost_at); }
                continue;
            }
            int off = 0, close = 0; char what[200] = "";
            if (how == PATIENCE) { off = 1; snprintf(what, sizeof what, "does not come back"); }
            for (int i = 0; i < 128 && !off; i++) for (int k = 0; k < 4; k++) if (g_a.gpr[i]._u32[k] != g_b.gpr[i]._u32[k]) {
                /* registers a function may leave as it likes: 2 to 79. The lift keeps some of them in locals. Only the result counts */
                if (i >= 2 && i < 80 && i != 3) continue;
                if (same(g_a.gpr[i]._u32[k], g_b.gpr[i]._u32[k])) { close = 1; continue; }
                off = 1; snprintf(what, sizeof what, "r%d.%d %08X, translated %08X", i, k, g_a.gpr[i]._u32[k], g_b.gpr[i]._u32[k]); break;
            }
            for (uint32_t i = 0; i < SPU_LS_SIZE && !off; i += 4) if (memcmp(g_a.ls_store + i, g_b.ls_store + i, 4)) {
                const uint32_t a = spu_ls_read32(&g_a, i), b = spu_ls_read32(&g_b, i);
                if (same(a, b)) { close = 1; continue; }
                off = 1; snprintf(what, sizeof what, "store 0x%05X %08X, translated %08X", i, a, b);
            }
            if (!off && (transfers != g_transfers || (mark != g_mark && !close))) { off = 1; snprintf(what, sizeof what, "transfers %u, translated %u, or their data", transfers, g_transfers); }
            if (off) { wrong++; if (shown++ < 2) printf("0x%05X round %ld: %s\n", g_starts[s], r, what); }
            else {
                if (!close) exact++;
                for (uint32_t i = 0; i < SPU_LS_SIZE / 4; i++) if (g_run[i] == g_runs) g_met[i] |= 2;
            }
        }
        g_whole[g_starts[s] / 4] = came > 0;
    }
    uint32_t met = 0, came = 0, compared = 0;
    for (uint32_t i = 0; i < SPU_LS_SIZE / 4; i++) { met += g_met[i] & 1; compared += g_met[i] >> 1; }
    for (uint32_t s = 0; s < g_start_count; s++) came += g_whole[g_starts[s] / 4];
    printf("%u functions, %u came back at least once; %ld rounds, %ld came back (%ld the same to the bit), %ld without an end, %ld stopped by the made-up input\n",
           g_start_count, came, ran, back, exact, patience, halted);
    printf("words met as instructions: %u, in runs that were compared: %u, of %u (the rest of a module is data)\n", met, compared, g_module_size / 4);
    for (int i = 0; i < losts; i++) printf("no translation at 0x%05X (%ld times)\n", lost_list[i], lost_n[i]);
    if (argc > 4) { FILE* o = fopen(argv[4], "w"); for (uint32_t i = 0; o && i < SPU_LS_SIZE / 4; i++) if (g_met[i]) fprintf(o, "%05X %d\n", i * 4, g_met[i]); if (o) fclose(o); }
    printf("%ld differ, %ld go where nothing is translated, %ld meet a word that is no instruction\n", wrong, lost, no_words);
    return wrong || no_words ? 1 : 0;
}
#pragma clang attribute pop
