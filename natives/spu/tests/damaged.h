/* Damaged input for the whole jobs, without the game: memory as the game has it (4 GB, a page is there from the first touch on), words of the
 * input replaced by bad ones, and a job that neither ends nor crashes counts as wrong. A fault outside the 4 GB ends the test with the round. */
#ifndef DAMAGED_H
#define DAMAGED_H
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define NOGDI
#define NOUSER
#define POINT WINDOWS_POINT                 /* (names the tests and jobs have, too) */
#define POINTS WINDOWS_POINTS
#include <windows.h>
#undef POINT
#undef POINTS
#undef NEAR
#undef FAR
#undef near
#undef far
#undef small
#include <stdio.h>

static uint8_t* d_base;
static volatile uint32_t d_round, d_pages;
static uint32_t d_seed;
static uint32_t d_rnd(uint32_t n) { d_seed = d_seed * 1664525u + 1013904223u; return (uint32_t)((uint64_t)d_seed * n >> 32); }

static LONG WINAPI d_fault(EXCEPTION_POINTERS* e)
{
    const DWORD code = e->ExceptionRecord->ExceptionCode;
    if (code == EXCEPTION_ACCESS_VIOLATION) {
        const uint64_t at = e->ExceptionRecord->ExceptionInformation[1] - (uint64_t)(uintptr_t)d_base;
        if (at < 0x100010000ull && VirtualAlloc(d_base + (at & ~0xFFFFull), 0x10000, MEM_COMMIT, PAGE_READWRITE)) { d_pages++; return EXCEPTION_CONTINUE_EXECUTION; }
    }
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION && code != EXCEPTION_INT_DIVIDE_BY_ZERO && code != EXCEPTION_STACK_OVERFLOW)
        return EXCEPTION_CONTINUE_SEARCH;
    printf("[FAIL] round %u: exception %08lX at program + 0x%llX, address %p (memory + 0x%llX)\n", d_round, code,
           (unsigned long long)((char*)e->ExceptionRecord->ExceptionAddress - (char*)GetModuleHandleA(NULL)),
           (void*)e->ExceptionRecord->ExceptionInformation[1], (unsigned long long)(e->ExceptionRecord->ExceptionInformation[1] - (uint64_t)(uintptr_t)d_base));
    fflush(stdout);
    TerminateProcess(GetCurrentProcess(), 3);
    return 0;
}
static DWORD WINAPI d_watch(LPVOID unused)
{
    (void)unused;
    for (uint32_t last = ~0u;;) {
        Sleep(5000);
        if (d_round == last) { printf("[FAIL] round %u does not end\n", last); fflush(stdout); TerminateProcess(GetCurrentProcess(), 4); }
        last = d_round;
    }
}
static uint8_t* d_memory(void)
{
    d_base = VirtualAlloc(NULL, 0x100010000ull, MEM_RESERVE, PAGE_READWRITE);
    AddVectoredExceptionHandler(1, d_fault);
    CloseHandle(CreateThread(NULL, 0, d_watch, NULL, 0, NULL));
    return d_base;
}

/* room for a job, with nothing behind its end */
static inline void* d_room(size_t size, size_t align)
{
    const size_t pages = (size + 4095) & ~(size_t)4095;
    uint8_t* const p = VirtualAlloc(NULL, pages + 4096, MEM_RESERVE, PAGE_NOACCESS);
    if (!p || !VirtualAlloc(p, pages, MEM_COMMIT, PAGE_READWRITE)) return NULL;
    return p + ((pages - size) & ~(align - 1));
}

static inline void d_room_back(void* p)
{
    MEMORY_BASIC_INFORMATION m;
    if (p && VirtualQuery(p, &m, sizeof m)) VirtualFree(m.AllocationBase, 0, MEM_RELEASE);
}

static uint32_t d_get(uint32_t a) { const uint8_t* p = d_base + a; return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static void d_set(uint32_t a, uint32_t v) { uint8_t* p = d_base + a; p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
/* One word of [at, at + size) becomes a bad one: nothing, negative, one more, one less, very large, an address of nothing, no number. */
static void d_damage(uint32_t at, uint32_t size)
{
    const uint32_t a = at + (d_rnd(size) & ~3u), v = d_get(a);
    switch (d_rnd(12)) {
    case 0: d_set(a, 0); break;
    case 1: d_set(a, ~0u); break;
    case 2: d_set(a, v + 1); break;
    case 3: d_set(a, v - 1); break;
    case 4: d_set(a, 0x80000000u); break;
    case 5: d_set(a, 0x7FFFFFFFu); break;
    case 6: d_set(a, 0xFFFFFFF0u); break;
    case 7: d_set(a, 0x7FC00000u); break;
    case 8: d_set(a, d_rnd(0x10000)); break;
    case 9: d_set(a, v ^ 1u << d_rnd(32)); break;
    case 10: d_set(a, v & 0xFFFF0000u | d_rnd(0x10000)); break;
    default: d_set(a, d_rnd(~0u)); break;
    }
}
#endif
