/* Handing in a job next to the translated function: random lists, programs and counters, a full queue, too much input. Then the
 * counter of the queue alone, while a second thread counts it down as the job threads do (cell_dec in wws_dispatch.c): no step may be
 * lost. The translated function loads, adds and stores, so it does lose some there: that shows the test can see it. */
// pc: job_submit.cpp
// translated: 002CF5C8 00362480 0041C640 0041C688 00420118 0041C6B0 0041C978 0041C800 0041C728 0041C858 0041C6F8 0041C8E0 0041C928 0041C888 0041F4D0
#include "translated_harness.h"

using namespace harness;

extern "C" uint64_t* pc_stat_slot(const char*, const char*, const char*, int) { static uint64_t slot; return &slot; }
extern "C" void (vm_write64)(uint64_t a, uint64_t v) { ppu_lean_st64((uint32_t)a, v); }
extern "C" int small_job_wanted(uint32_t) { return 0; }
extern "C" int small_job_do(uint32_t, const uint8_t*, uint32_t, const uint8_t*, int) { return 0; }

enum : uint32_t { kArea = 0x00915C28, kKinds = 0x0078F300, kKind = 7, kJobMemory = kArena + 0x100000 };
static Addr s_queue, s_ring, s_out, s_list;

/* the area's method: the n-th request of a job gets the n-th place; nothing for a wrong one */
static uint64_t answer(ppu_context* c, uint32_t address, int number)
{
    if (address != 0x00361A30) return 0;
    const Addr ask = (uint32_t)c->gpr[4];
    if (r32(ask) > 0x8000 || r32(ask + 4) != 128) { fprintf(stderr, "asked for %X bytes at %X\n", r32(ask), r32(ask + 4)); s_failed++; }
    return kJobMemory + (uint32_t)(number & 7) * 0x8000;
}

static void makeQueue(uint32_t entries, uint32_t used)
{
    clearArena();
    s_queue = room(0x100, 128); s_ring = room(entries * 8 + 64, 128); s_out = room(16); s_list = room(12 * 16);
    const Addr methods = room(0x20), code = room(16);
    w32(kArea, methods); w32(methods, code); w32(methods + 0xC, code); w32(code, 0x00361A30); w32(code + 4, 0x0078BFC0);
    w32(s_queue + 0x44, s_ring); w32(s_queue + 0x48, entries); w32(s_queue + 0x4C, used); w32(s_queue + 0x5C, rnd());
    for (uint32_t k = 0; k < 4; k++) w32(s_queue + 0x60 + 4 * k, rnd() & 0x7FFFFFFF);
}
static void makeKind(uint32_t programs)
{
    const Addr about = room(16), list = room(12 * 8), image = room(32);
    w32(kKinds + 4 * kKind, about); w32(about, programs); w32(about + 4, list); w32(about + 8, image); w32(about + 12, rnd(0x20000) & ~15u);
    for (uint32_t i = 0; i < programs; i++) { w32(list + 12 * i, 1 + rnd(3)); w32(list + 12 * i + 4, 1 + rnd(4)); w32(list + 12 * i + 8, (1 + rnd(8)) << 10); }
    w32(image + 0x14, rnd(0x10000)); w32(image + 0x18, rnd(0x4000));
}
static ppu_context call(int32_t count, int32_t counter)
{
    ppu_context c;
    cleanContext(&c);
    c.gpr[3] = s_out; c.gpr[4] = s_queue; c.gpr[5] = kKind; c.gpr[6] = (uint32_t)count; c.gpr[7] = s_list; c.gpr[8] = (uint64_t)(int64_t)counter;
    return c;
}

static volatile LONG s_waiting, s_stop;
static Addr s_counter;
static DWORD WINAPI countsDown(void*)
{
    uint32_t* const word = (uint32_t*)(void*)(vm_base + s_counter);
    for (;;) {
        if (!s_waiting) { if (s_stop) return 0; _mm_pause(); continue; }
        uint32_t was = __atomic_load_n(word, __ATOMIC_RELAXED);
        while (!__atomic_compare_exchange_n(word, &was, __builtin_bswap32(__builtin_bswap32(was) - 0x10000u), false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {}
        InterlockedDecrement(&s_waiting);
    }
}
/* -> steps lost. A job counts as handed in when the function is back, as many may be out as the queue would hold */
static int race(int rounds, bool pc)
{
    makeQueue(64, 0);
    makeKind(1);
    w32(s_list, 64); w32(s_list + 4, kArena); w32(s_list + 8, 1);
    s_counter = s_queue + 0x60;
    const uint32_t before = 1000u << 16 | 0x1234;
    w32(s_counter, before);
    s_stop = 0;
    HANDLE t = CreateThread(0, 0, countsDown, 0, 0, 0);
    for (int i = 0; i < rounds; i++) {
        w32(s_queue + 0x4C, (uint32_t)i & 31);
        ppu_context c = call(1, 0);
        if (pc) game::job_submit(&c); else func_002CF5C8(&c);
        InterlockedIncrement(&s_waiting);
        while (s_waiting > 16) _mm_pause();
    }
    s_stop = 1;
    WaitForSingleObject(t, INFINITE);
    CloseHandle(t);
    return abs((int)(r32(s_counter) >> 16) - (int)(before >> 16));
}

int main(int argc, char** argv)
{
    start(argc > 1 ? argv[1] : 0);
    s_answer = answer;
    s_arguments = 1;
    for (int round = 0; round < 40000; round++) {
        const uint32_t entries = 8 + rnd(24);
        makeQueue(entries, rnd(6) ? rnd(entries - 1) : entries - 1 + rnd(2));
        makeKind(1 + rnd(4));
        const int32_t count = (int32_t)rnd(8);
        for (int32_t i = 0; i < count; i++) {
            w32(s_list + 12 * i, rnd(5) ? 16 * rnd(200) : rnd(rnd(4) ? 0x9000 : 0x30000));
            w32(s_list + 12 * i + 4, rnd(9) ? kArena + 16 * rnd(0x1000) : 0);
            w32(s_list + 12 * i + 8, rnd(3) ? 1 : rnd(4));
        }
        compare("job_submit", game::job_submit, func_002CF5C8, call(count, (int32_t)rnd(5) - 1), true, false);
    }
    const int rounds = argc > 2 ? atoi(argv[2]) : 1000000;
    const int pc = race(rounds, true), game = race(rounds, false);
    printf("counter against a second thread, %d jobs: %d steps lost, by the translated function %d\n", rounds, pc, game);
    if (pc) s_failed++;
    return finish("job_submit");
}
