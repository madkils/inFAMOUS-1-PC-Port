/* ps3_crash.c -- the program is ended by a fault of its own (a bad address, an unknown instruction, no stack left, abort()): what and where
 * goes into <report folder>/crash.txt (the one before is kept as crash-before.txt) and into the log. Without it Windows ends the process
 * and a player's report holds nothing but a number.
 *
 * Nothing runs until then but a thread that sleeps. It writes the report, because the thread that failed may have no stack left, or hold a
 * lock: the file comes first, by calls that take no lock of ours; what needs memory or the log's lock comes after it. The failed thread waits
 * for it, 10 s at most, and then for a save that another thread is writing. After that the fault goes on as it would have: same exit code, and
 * whoever listened before is asked.
 *
 * Nothing personal: files are named without their folders. An address is given as "file + offset", for whoever has that build's map, and in the
 * game's own code also as the game's function, which is the same on every PC (the game module is built on each one).
 *
 * Not seen: a damaged heap and __fastfail (Windows ends those at once), abort() inside the game module (it has a C runtime of its own).
 * PS3_CRASH_REPORT=0: off. PS3_CRASH_TEST=<read|write|run|stack|abort>[:<seconds>]: fails on purpose, 20 s after the start. */
#include "ps3emu/ps3_stopped.h"
#include "ps3emu/ps3_problems.h"
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern uint8_t* vm_base;
int  ps3_savedata_busy(void);                           /* libs/system/cellSaveData.c */
void ps3_stderr_relay_flush(unsigned ms);
uint32_t ppu_function_of(uintptr_t code);               /* ppu_loader.cpp: the game's function, 0 = none (it needs memory) */
void ppu_crash_where(char* to, int size);               /* the calling thread: the game's last call */

static struct {
    HANDLE go, done;
    volatile LONG taken;
    DWORD tid;
    ULONGLONG start;
    EXCEPTION_RECORD rec;
    CONTEXT ctx;
    char game[160];
} s_c;
static LPTOP_LEVEL_EXCEPTION_FILTER s_before;

static char s_text[48 * 1024];
static size_t s_n;
#define PUT(...) do { const int k_ = snprintf(s_text + s_n, sizeof s_text - s_n, __VA_ARGS__); \
                      if (k_ > 0) s_n = s_n + (size_t)k_ < sizeof s_text ? s_n + (size_t)k_ : sizeof s_text - 1; } while (0)

static const char* kind(DWORD code)
{
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION: return "an address that is not there";
    case EXCEPTION_IN_PAGE_ERROR: return "a file or the page file could not be read";
    case EXCEPTION_STACK_OVERFLOW: return "no stack left";
    case EXCEPTION_ILLEGAL_INSTRUCTION: return "an instruction this processor does not know";
    case EXCEPTION_PRIV_INSTRUCTION: return "an instruction that is not allowed";
    case EXCEPTION_INT_DIVIDE_BY_ZERO: return "a division by zero";
    case EXCEPTION_BREAKPOINT: return "a check that failed";
    case 0xC0000409u: return "the program gave up (abort)";
    case 0xE06D7363u: return "a C++ exception nobody took";
    default: return "a fault";
    }
}
static const char* file_of(HMODULE m, char path[MAX_PATH])
{
    if (!GetModuleFileNameA(m, path, MAX_PATH)) return "?";
    path[MAX_PATH - 1] = 0;
    const char* const b = strrchr(path, '\\');
    return b ? b + 1 : path;
}
static HMODULE module_of(uint64_t at)
{
    HMODULE m = NULL;
    return GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)(uintptr_t)at, &m) ? m : NULL;
}
static void put_place(uint64_t at)
{
    char path[MAX_PATH];
    HMODULE const m = module_of(at);
    if (m) PUT("%s + 0x%llX", file_of(m, path), (unsigned long long)(at - (uint64_t)(uintptr_t)m));
    else PUT("%016llX (no file)", (unsigned long long)at);
}
/* which build: the number that the linker gave the program and its map in common (never the map's path: it names a folder) */
static void put_build(HMODULE m)
{
    char path[MAX_PATH];
    if (!m) return;
    const uint8_t* const b = (const uint8_t*)m;
    const IMAGE_NT_HEADERS64* const nt = (const IMAGE_NT_HEADERS64*)(b + ((const IMAGE_DOS_HEADER*)b)->e_lfanew);
    PUT("  %s: made %08lX, %lu bytes", file_of(m, path), nt->FileHeader.TimeDateStamp, nt->OptionalHeader.SizeOfImage);
    const IMAGE_DATA_DIRECTORY* const dir = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
    const IMAGE_DEBUG_DIRECTORY* const d = (const IMAGE_DEBUG_DIRECTORY*)(b + dir->VirtualAddress);
    for (DWORD i = 0; dir->VirtualAddress && i < dir->Size / sizeof *d; i++) {
        const uint8_t* const r = b + d[i].AddressOfRawData;
        if (d[i].Type != IMAGE_DEBUG_TYPE_CODEVIEW || !d[i].AddressOfRawData || d[i].SizeOfData < 24 || memcmp(r, "RSDS", 4)) continue;
        PUT(", ");
        for (int k = 4; k < 20; k++) PUT("%02X", r[k]);
        break;
    }
    PUT("\n");
}

enum { FRAMES = 48, SCAN = 2048 };
static uint64_t s_frame[FRAMES], s_scan[SCAN];
static int s_frames;
static SIZE_T s_scanned;
/* the calls that led there, by Windows' own tables; the game's code may have none, so what lies on the stack is looked through as well */
static void walk(void)
{
    static CONTEXT c;
    c = s_c.ctx;
    ReadProcessMemory(GetCurrentProcess(), (LPCVOID)(uintptr_t)c.Rsp, s_scan, sizeof s_scan, &s_scanned);
    if (!s_scanned) ReadProcessMemory(GetCurrentProcess(), (LPCVOID)(uintptr_t)c.Rsp, s_scan, 4096 - (c.Rsp & 4095), &s_scanned);
    s_frame[s_frames++] = c.Rip;
    if (!module_of(c.Rip) && s_scanned >= 8) c.Rip = s_scan[0], c.Rsp += 8, s_frame[s_frames++] = c.Rip;      /* a call of nothing: who called */
    while (s_frames < FRAMES) {
        DWORD64 base = 0, place = 0;
        PVOID data = NULL;
        PRUNTIME_FUNCTION const f = RtlLookupFunctionEntry(c.Rip, &base, NULL);
        const uint64_t sp = c.Rsp;
        if (f) {
            /* (the tables are asked to read the stack: only while it is there) */
            MEMORY_BASIC_INFORMATION mi;
            if (!VirtualQuery((LPCVOID)(uintptr_t)c.Rsp, &mi, sizeof mi) || mi.State != MEM_COMMIT || (mi.Protect & (PAGE_GUARD | PAGE_NOACCESS))) break;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c.Rip, f, &c, &data, &place, NULL);
        } else {
            uint64_t back = 0;
            SIZE_T got = 0;
            if (!ReadProcessMemory(GetCurrentProcess(), (LPCVOID)(uintptr_t)c.Rsp, &back, 8, &got) || got != 8) break;
            c.Rip = back;
            c.Rsp += 8;
        }
        if (!c.Rip || c.Rsp <= sp || !module_of(c.Rip)) break;
        s_frame[s_frames++] = c.Rip;
    }
}

static void write_file(void)
{
    char now[1100], old[1100];
    const char* const dir = ps3_stopped_dir_get();
    if (!dir) return;
    snprintf(now, sizeof now, "%s/crash.txt", dir);
    snprintf(old, sizeof old, "%s/crash-before.txt", dir);
    static int first = 1;
    if (first) { first = 0; CreateDirectoryA(dir, NULL); MoveFileExA(now, old, MOVEFILE_REPLACE_EXISTING); }
    HANDLE const f = CreateFileA(now, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD done;
    WriteFile(f, s_text, (DWORD)s_n, &done, NULL);
    CloseHandle(f);
}

static void report(void)
{
    const EXCEPTION_RECORD* const r = &s_c.rec;
    const CONTEXT* const c = &s_c.ctx;
    SYSTEMTIME t;
    GetLocalTime(&t);
    PUT("The game was ended by a fault: %s (%08lX)\n%04u-%02u-%02u %02u:%02u:%02u, %llu s after the start, thread %lu", kind(r->ExceptionCode), r->ExceptionCode,
        t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, (unsigned long long)((GetTickCount64() - s_c.start) / 1000), s_c.tid);
    HANDLE const h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, s_c.tid);
    PWSTR name = NULL;
    if (h && SUCCEEDED(GetThreadDescription(h, &name)) && name) { if (*name) PUT(" \"%ls\"", name); LocalFree(name); }
    if (h) CloseHandle(h);
    PUT("\nin ");
    put_place((uint64_t)(uintptr_t)r->ExceptionAddress);
    if ((r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION || r->ExceptionCode == EXCEPTION_IN_PAGE_ERROR) && r->NumberParameters >= 2) {
        const uint64_t at = r->ExceptionInformation[1], in = at - (uint64_t)(uintptr_t)vm_base;
        PUT(", %s %016llX", r->ExceptionInformation[0] == 8 ? "running" : r->ExceptionInformation[0] ? "writing" : "reading", (unsigned long long)at);
        if (vm_base && in < 0x100010000ull) PUT(" = %08llX in the game's memory", (unsigned long long)in);
        else if (vm_base && in + 0x1000000 < 0x102010000ull) PUT(" = close to the game's memory (%+lld)", (long long)in);
    }
    PUT("\n%s\n\nregisters\n", s_c.game);
    PUT("  ax %016llX  bx %016llX  cx %016llX  dx %016llX\n  si %016llX  di %016llX  bp %016llX  sp %016llX\n", c->Rax, c->Rbx, c->Rcx, c->Rdx, c->Rsi, c->Rdi, c->Rbp, c->Rsp);
    PUT("  r8 %016llX  r9 %016llX r10 %016llX r11 %016llX\n r12 %016llX r13 %016llX r14 %016llX r15 %016llX\n", c->R8, c->R9, c->R10, c->R11, c->R12, c->R13, c->R14, c->R15);
    PUT("game's memory at %p\n", (void*)vm_base);
    MEMORYSTATUSEX m = { .dwLength = sizeof m };
    PROCESS_MEMORY_COUNTERS p = { .cb = sizeof p };
    if (GlobalMemoryStatusEx(&m) && K32GetProcessMemoryInfo(GetCurrentProcess(), &p, sizeof p))
        PUT("memory: the game %llu MB, free on this PC %llu of %llu MB, with the page file %llu of %llu MB\n", (unsigned long long)(p.PagefileUsage >> 20),
            m.ullAvailPhys >> 20, m.ullTotalPhys >> 20, m.ullAvailPageFile >> 20, m.ullTotalPageFile >> 20);
    write_file();                                       /* (what comes may fail, too) */

    PUT("\nthe calls that led there\n");
    walk();
    for (int i = 0; i < s_frames; i++) { PUT("  "); put_place(s_frame[i]); PUT("\n"); }
    PUT("\nbuilds\n");
    put_build(GetModuleHandleA(NULL));
    HMODULE own[4] = { GetModuleHandleA(NULL) };
    for (int i = 0, n = 1; i < s_frames && n < 4; i++) {        /* and the other files the calls went through */
        HMODULE const f = module_of(s_frame[i]);
        int k = 0;
        while (k < n && own[k] != f) k++;
        if (k == n && f) { own[n++] = f; put_build(f); }
    }
    write_file();

    static HMODULE all[512];
    DWORD bytes = 0;
    char path[MAX_PATH];
    if (K32EnumProcessModules(GetCurrentProcess(), all, sizeof all, &bytes)) {
        PUT("\nfiles in the process\n ");
        for (DWORD i = 0; i < bytes / sizeof all[0] && i < 512; i++) PUT(" %s", file_of(all[i], path));
        PUT("\n");
    }
    write_file();

    /* the game's functions, in the same order, then those that lie on the stack */
    PUT("\nthe game's functions among them:");
    for (int i = 0; i < s_frames; i++) { const uint32_t g = ppu_function_of((uintptr_t)s_frame[i]); if (g) PUT(" %s%08X", g >> 31 ? "SPU " : "", g & 0x7FFFFFFFu); }
    PUT("\nand on its stack:");
    uint32_t last = 0;
    for (size_t i = 0, n = 0; i < s_scanned / 8 && n < 40; i++) {
        const uint32_t g = ppu_function_of((uintptr_t)s_scan[i]);
        if (g && g != last) { PUT(" %s%08X", g >> 31 ? "SPU " : "", g & 0x7FFFFFFFu); n++; }
        if (g) last = g;
    }
    PUT("\n\nwhat had gone wrong before\n");
    s_n += (size_t)ps3_problems_text(s_text + s_n, (int)(sizeof s_text - s_n));    /* (takes no lock) */
    write_file();
    fprintf(stderr, "\n[crash] %s[crash] end\n", s_text);
    fflush(stderr);
    ps3_stderr_relay_flush(2000);
}

static DWORD WINAPI writer(LPVOID unused)
{
    (void)unused;
    WaitForSingleObject(s_c.go, INFINITE);
    report();
    SetEvent(s_c.done);
    return 0;
}

static void hand_over(const EXCEPTION_RECORD* r, const CONTEXT* c)
{
    s_c.rec = *r;
    s_c.ctx = *c;
    if (r->ExceptionCode != EXCEPTION_STACK_OVERFLOW) ppu_crash_where(s_c.game, (int)sizeof s_c.game);
    SetEvent(s_c.go);
    WaitForSingleObject(s_c.done, 10000);
    for (int w = 0; ps3_savedata_busy() && w < 5000; w += 20) Sleep(20);
}
static LONG WINAPI failed(EXCEPTION_POINTERS* e)
{
    if (InterlockedCompareExchange(&s_c.taken, 1, 0)) {
        if (s_c.tid != GetCurrentThreadId()) Sleep(20000);      /* another thread is at it, and ends the process */
        return EXCEPTION_CONTINUE_SEARCH;                       /* (the same one: whoever listened before asks us in turn) */
    }
    s_c.tid = GetCurrentThreadId();
    hand_over(e->ExceptionRecord, e->ContextRecord);
    return s_before ? s_before(e) : EXCEPTION_CONTINUE_SEARCH;
}
static void gave_up(int sig)
{
    (void)sig;
    if (!InterlockedCompareExchange(&s_c.taken, 1, 0)) {
        static CONTEXT c;
        s_c.tid = GetCurrentThreadId();
        RtlCaptureContext(&c);
        EXCEPTION_RECORD r = { .ExceptionCode = 0xC0000409u, .ExceptionAddress = __builtin_return_address(0) };
        hand_over(&r, &c);
    } else if (s_c.tid != GetCurrentThreadId()) Sleep(20000);
    TerminateProcess(GetCurrentProcess(), 0xC0000409u);         /* the code that abort() ends with */
}

/* ---- on purpose ---- */
static char s_test[32];
static __attribute__((noinline)) int deeper(volatile char* from, int n)
{
    volatile char here[4096];
    here[0] = from[0];
    return n < 0 ? 0 : deeper(here, n + 1) + here[0];
}
static DWORD WINAPI test(LPVOID ms)
{
    Sleep((DWORD)(uintptr_t)ms);
    fprintf(stderr, "[crash] test: %s (PS3_CRASH_TEST)\n", s_test);
    volatile char* volatile nothing = (volatile char*)(uintptr_t)0x1234;
    if (!strncmp(s_test, "read", 4)) return (DWORD)*nothing;
    if (!strncmp(s_test, "write", 5)) *nothing = 1;
    if (!strncmp(s_test, "run", 3)) ((void (*)(void))(uintptr_t)nothing)();
    if (!strncmp(s_test, "stack", 5)) { volatile char a = 0; return (DWORD)deeper(&a, 0); }
    if (!strncmp(s_test, "abort", 5)) abort();
    return 0;
}

/* At the start, and once more when the picture is there: a driver or a program that hooks into it may have put itself in our place. */
void ps3_crash_arm(void)
{
    static int state;
    if (!state) {
        const char* e = getenv("PS3_CRASH_REPORT");
        state = e && e[0] == '0' ? -1 : 1;
        if (state < 0) return;
        s_c.start = GetTickCount64();
        s_c.go = CreateEventA(NULL, TRUE, FALSE, NULL);
        s_c.done = CreateEventA(NULL, TRUE, FALSE, NULL);
        HANDLE const h = CreateThread(NULL, 256u * 1024u, writer, NULL, 0, NULL);
        if (!s_c.go || !s_c.done || !h) { state = -1; return; }
        CloseHandle(h);
        signal(SIGABRT, gave_up);
        e = getenv("PS3_CRASH_TEST");
        if (e && *e) {
            const char* const s = strchr(e, ':');
            snprintf(s_test, sizeof s_test, "%s", e);
            HANDLE const x = CreateThread(NULL, 0, test, (LPVOID)(uintptr_t)(s ? strtoul(s + 1, NULL, 10) * 1000u : 20000u), 0, NULL);
            if (x) CloseHandle(x);
        }
    }
    if (state < 0) return;
    LPTOP_LEVEL_EXCEPTION_FILTER const was = SetUnhandledExceptionFilter(failed);
    if (was != failed) s_before = was;
}
#elif defined(__linux__)
/* The same report, shorter: what, where, the registers, the calls that led there and the game's functions among them. The failed thread writes
 * it itself, so a thread with no stack left ends without one (the kernel cannot even call us); its signal says so: 11, and no report. */
#ifndef _GNU_SOURCE
#  define _GNU_SOURCE
#endif
#include "../platform/win32_compat.h"
#include <dlfcn.h>
#include <execinfo.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

extern uint8_t* vm_base;
int  ps3_savedata_busy(void);                           /* libs/system/cellSaveData.c */
uint32_t ppu_function_of(uintptr_t code);               /* ppu_loader.cpp: the game's function, 0 = none (it needs memory) */
void ppu_crash_where(char* to, int size);               /* the calling thread: the game's last call */

static volatile LONG s_taken;
static time_t s_start;
static char s_text[16 * 1024];
static size_t s_n;
#define PUT(...) do { const int k_ = snprintf(s_text + s_n, sizeof s_text - s_n, __VA_ARGS__); \
                      if (k_ > 0) s_n = s_n + (size_t)k_ < sizeof s_text ? s_n + (size_t)k_ : sizeof s_text - 1; } while (0)

static void put_place(uint64_t at)
{
    Dl_info d;
    if (!dladdr((void*)(uintptr_t)at, &d) || !d.dli_fname) { PUT("%016llX (no file)", (unsigned long long)at); return; }
    const char* const b = strrchr(d.dli_fname, '/');
    PUT("%s + 0x%llX", b ? b + 1 : d.dli_fname, (unsigned long long)(at - (uint64_t)(uintptr_t)d.dli_fbase));
    if (d.dli_sname) PUT(" %s", d.dli_sname);
}
static void write_out(void)
{
    char now[1100], old[1100];
    const char* const dir = ps3_stopped_dir_get();
    if (dir) {
        snprintf(now, sizeof now, "%s/crash.txt", dir);
        snprintf(old, sizeof old, "%s/crash-before.txt", dir);
        ps3_stopped_mkdir(dir);
        rename(now, old);
        FILE* const f = fopen(now, "w");
        if (f) { fwrite(s_text, 1, s_n, f); fclose(f); }
    }
    fprintf(stderr, "\n[crash] %s[crash] end\n", s_text);
    fflush(stderr);
}
static void report(const char* what, uint64_t place, const EXCEPTION_RECORD* r, const CONTEXT* c)
{
    static void* f[64];
    char game[160] = "";
    PUT("The game was ended by a fault: %s, %ld s after the start, thread %lu\nin ", what, (long)(time(NULL) - s_start), (unsigned long)GetCurrentThreadId());
    put_place(place);
    if (r && r->NumberParameters >= 2) {
        const uint64_t at = r->ExceptionInformation[1], in = at - (uint64_t)(uintptr_t)vm_base;
        PUT(", %s %016llX", r->ExceptionInformation[0] ? "writing" : "reading", (unsigned long long)at);
        if (vm_base && in < 0x100010000ull) PUT(" = %08llX in the game's memory", (unsigned long long)in);
    }
    ppu_crash_where(game, (int)sizeof game);
    PUT("\n%s\n", game);
#if defined(__x86_64__)
    if (c) {
#  define R_(n) (unsigned long long)c->n
        PUT("  ax %016llX  bx %016llX  cx %016llX  dx %016llX\n  si %016llX  di %016llX  bp %016llX  sp %016llX\n", R_(Rax), R_(Rbx), R_(Rcx), R_(Rdx), R_(Rsi), R_(Rdi), R_(Rbp), R_(Rsp));
        PUT("  r8 %016llX  r9 %016llX r10 %016llX r11 %016llX\n r12 %016llX r13 %016llX r14 %016llX r15 %016llX\n", R_(R8), R_(R9), R_(R10), R_(R11), R_(R12), R_(R13), R_(R14), R_(R15));
#  undef R_
    }
#endif
    PUT("game's memory at %p\n\nthe calls that led there\n", (void*)vm_base);
    const int n = backtrace(f, 64);
    int from = 0;
    while (from < n && (uint64_t)(uintptr_t)f[from] != place) from++;
    if (from == n) from = 0;                            /* (ours are among them then) */
    for (int i = from; i < n; i++) { PUT("  "); put_place((uint64_t)(uintptr_t)f[i]); PUT("\n"); }
    PUT("\nthe game's functions among them:");
    for (int i = from; i < n; i++) { const uint32_t g = ppu_function_of((uintptr_t)f[i]); if (g) PUT(" %s%08X", g >> 31 ? "SPU " : "", g & 0x7FFFFFFFu); }
    PUT("\n\nwhat had gone wrong before\n");
    s_n += (size_t)ps3_problems_text(s_text + s_n, (int)(sizeof s_text - s_n));    /* (takes no lock) */
    write_out();
    for (int w = 0; ps3_savedata_busy() && w < 5000; w += 20) Sleep(20);
}
static LONG WINAPI failed(EXCEPTION_POINTERS* e)
{
    if (InterlockedCompareExchange(&s_taken, 1, 0)) { Sleep(10000); return EXCEPTION_CONTINUE_SEARCH; }      /* another thread is at it, and ends the process */
    const DWORD k = e->ExceptionRecord->ExceptionCode;
    report(k == EXCEPTION_ACCESS_VIOLATION ? "an address that is not there" : k == EXCEPTION_ILLEGAL_INSTRUCTION ? "an instruction this processor does not know"
           : k == EXCEPTION_INT_DIVIDE_BY_ZERO ? "a division by zero" : "a fault", (uint64_t)(uintptr_t)e->ExceptionRecord->ExceptionAddress,
           k == EXCEPTION_ACCESS_VIOLATION ? e->ExceptionRecord : NULL, e->ContextRecord);
    return EXCEPTION_CONTINUE_SEARCH;
}
static void gave_up(int sig)
{
    if (!InterlockedCompareExchange(&s_taken, 1, 0)) report("the program gave up (abort)", (uint64_t)(uintptr_t)__builtin_return_address(0), NULL, NULL);
    signal(sig, SIG_DFL);                               /* (abort() raises it once more) */
}
void ps3_crash_arm(void)
{
    static int state;
    if (!state) {
        const char* const e = getenv("PS3_CRASH_REPORT");
        state = e && e[0] == '0' ? -1 : 1;
        if (state < 0) return;
        s_start = time(NULL);
        void* one[1];
        (void)backtrace(one, 1);                        /* it loads a library the first time: not in a fault */
        signal(SIGABRT, gave_up);
    }
    if (state > 0) SetUnhandledExceptionFilter(failed);
}
#else
void ps3_crash_arm(void) {}
#endif
