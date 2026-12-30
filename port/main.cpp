/*
 * ps3recomp game project -- entry point template.
 *
 * This is the runner. It boots a lifted title through the toolkit's PPU
 * scaffold: allocate the flat guest VM, load the PPU ELF named on the command
 * line, register the lifted function table and the HLE NID handlers, start a
 * frame clock, and dispatch the entry OPD.
 *
 * The scaffold does the work; nothing below reimplements it. ppu_load_elf,
 * ppu_recomp_register, ppu_hle_init, ppu_sysprx_register, ppu_fs_register,
 * lv2_init_syscalls and ppu_run all come from the toolkit, compiled into this
 * project from PS3RECOMP_DIR (see CMakeLists.txt). What is left here is the
 * part a port owns: which backend to present through, how the frame clock is
 * paced, and whatever diagnostics the title turns out to need.
 *
 * runtime/ppu/tests/boot_main.cpp in the toolkit is the same boot in its
 * fully-instrumented form -- crash filter, hang watchdog, guest-PC sampling
 * profiler. Read it when a boot goes wrong; copy from it what the title
 * needs. It is deliberately not what a fresh project starts with.
 *
 * The one part that IS duplicated from it is the frame clock below, because a
 * port is expected to change its pacing and a shared one would be the wrong
 * shape for that. It was copied faithfully, comments and all. If a pacing bug
 * is fixed in one of the two, look at the other.
 *
 * This builds on Windows and Linux. CI builds and runs it against the
 * boot smoke title on the last two, and compile-checks it against clang-cl on
 * the first (tools/check_ppu_scaffold.py).
 */

/* The lifter's generated header, which declares ppu_context and the function
 * table. It comes first: everything below is written against that struct. */
#include "ps3emu/ps3_edition.h"
#include "ppu_recomp.h"

/* The Win32 names -- Sleep, GetTickCount64, CreateThread, InterlockedIncrement,
 * VirtualAlloc, the scalar typedefs -- from one place. On Windows this is a
 * passthrough to <windows.h>; off Windows the toolkit's shim supplies the same
 * names over pthreads and mmap, so the call sites below are written once. */
#include "win32_compat.h"
#include "ps3emu/ps3_ftrace.h"   /* PS3_FTRACE: present spans */
#include "ps3emu/ps3_framechain.h"
#include "ps3emu/ps3_toggles.h"  /* PS3_TOGGLE_FILE: knobs switched while the game runs */
#include "ps3emu/ps3_problems.h"
#include "ps3emu/ps3_start_block.h"
#include "edition.h"            /* which copy of the game this is */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <sys/mman.h>   /* the guest window (guest_vm_map_flat) */
#endif

#ifdef _WIN32
/* timeBeginPeriod: <windows.h> arrives with WIN32_LEAN_AND_MEAN set, which
 * excludes the multimedia timer API, so it is asked for by name -- and after
 * windows.h, since timeapi.h uses UINT. No shim exists off Windows because
 * there is nothing to shim: the 15.6 ms default timer granularity this works
 * around is a Windows problem. */
#include <timeapi.h>

/* Laptops with two graphics cards: both makers' drivers look for these two names in the program and then offer it the strong card.
 * (rsx_vulkan_backend.c takes that one by itself when it sees both, but a driver's own layer may show it only the saving one.)
 * What the player sets for the game in Windows or in the driver goes before. */
extern "C" {
__declspec(dllexport) unsigned long NvOptimusEnablement = 1;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}
#endif

/* ---------------------------------------------------------------------------
 * What the scaffold gives this file
 * -----------------------------------------------------------------------*/
extern "C" {
uint32_t ppu_load_elf(const char* path);      /* ELF -> guest RAM, returns entry OPD */
void     ppu_recomp_register(void);           /* generated: lifted table -> address map */
void     ppu_hle_init(void);                  /* firmware import NID -> HLE handler */
void     ppu_sysprx_register(void);           /* boot-critical CRT (sys_initialize_tls, ...) */
void     ppu_fs_register(void);               /* cellFs over the real game directory */
void     lv2_init_syscalls(void);             /* the lv2 syscall table */
void     cellPad_host_sdl_preinit(void);      /* Linux: SDL input before any other thread (#120) */
void     ps3_stderr_relay_start(void);        /* stderr through our own buffer (runtime/platform/stderr_relay.c) */
void     cellGame_init_from_paramsfo(const char* sfo_path);  /* libs/system/cellGame.c */
const char* cellGame_get_title_id(void);
void     ppu_fs_store_copy(const char* title_id);            /* runtime/ppu/ppu_fs.cpp */
int      ppu_run(uint32_t entry_opd, uint32_t stack_top);
/* toolkit ppu_loader.cpp (ppu-mem): the guest window's reservation, the hot ranges in large pages
 * with PS3_LARGE_PAGES; a toolkit without it links ppu_vm_reserve_plain below (the old one). */
uint8_t* ppu_vm_reserve(uint64_t size);
void     spu_vm_pages_committed(uint32_t ea, uint32_t size);   /* runtime/spu/spu_vm_pagemap.c: no job asks the system about these pages */

/* This project's own: load whatever real system PRX modules the title needs
 * into guest RAM and register their exports. stubs.cpp has the empty version
 * a game with no lifted PRX wants. */
void     ps3_load_prx_modules(void);

extern const char* ppu_vfs_root;              /* host dir the PS3 mount points map into */

/* The status the guest handed to sys_process_exit. A title that exits that way
 * never returns through ppu_run, so this is only read on the path where the
 * entry function unwound instead. */
extern int     g_sys_process_exit_called;
extern int32_t g_sys_process_exit_code;

/* Host-provided symbols the runtime and the HLE libraries link against. */
uint8_t* vm_base = nullptr;
extern uint32_t ppu_vm_size;                  /* ppu_loader.cpp: the OOB guard */

/* Guest-callback dispatch. g_ps3_guest_caller is the hook the HLE runtime
 * calls back into recompiled code through -- cellSysutil events and the GCM
 * vblank/flip handlers. ppu_guest_call does the OPD -> dispatch. */
typedef void (*ps3_guest_caller_fn)(uint32_t, uint64_t, uint64_t, uint64_t, uint64_t,
                                    uint64_t, uint64_t, uint64_t, uint64_t);
extern ps3_guest_caller_fn g_ps3_guest_caller;
uint64_t ppu_guest_call(uint32_t, uint64_t, uint64_t, uint64_t, uint64_t,
                        uint64_t, uint64_t, uint64_t, uint64_t);

/* The GCM half of the frame clock. */
void     cellGcmTickVBlank(void);
void     cellGcmTickFlip(void);
int      cellGcm_take_flip_pending(void);
void     cellGcm_rsx_process_fifo(void);      /* drain get -> put */
unsigned cellGcm_flip_request_count(void);
int      cellGcm_drain_sema_blocked(void);
}

/* ---------------------------------------------------------------------------
 * RSX present backend
 * -----------------------------------------------------------------------*/
/* D3D12 on Windows, Metal on Apple, and the null backend's headless software
 * path anywhere else -- the same selection runtime/host/host_posix.c and the
 * toolkit's boot harness make. All three expose the same three entry points,
 * so the frame clock below is backend-agnostic. */
#if defined(PS3RECOMP_RSX_VULKAN)
/* Vulkan when the toolkit is built with it (-DPS3RECOMP_RSX_VULKAN=ON), ahead
 * of D3D12: it is the backend that runs the shared draw engine, where the
 * inFAMOUS 2 render fixes live (the D3D12 backend drives the older live_draw
 * path and shows this title black). */
extern "C" int  rsx_vulkan_backend_init(uint32_t w, uint32_t h, const char* title);
extern "C" void inf2_shadowdist_install_at(uint32_t table);    /* engine/libs/game/inf2_shadowdist.c */
extern "C" void rsx_vulkan_backend_present(void);
extern "C" int  rsx_vulkan_backend_pump_messages(void);
extern "C" int  rsx_vulkan_prepare_shaders(uint32_t w, uint32_t h, const char* title, void (*say)(uint32_t done, uint32_t total), const char** why);
#  define rsx_backend_init    rsx_vulkan_backend_init
#  define rsx_backend_present rsx_vulkan_backend_present
#  define rsx_backend_pump    rsx_vulkan_backend_pump_messages
#  define rsx_backend_hide    rsx_vulkan_backend_hide
extern "C" void rsx_vulkan_backend_hide(void);
#  define RSX_BACKEND_NAME    "Vulkan"
#elif defined(_WIN32)
extern "C" int  rsx_d3d12_backend_init(uint32_t w, uint32_t h, const char* title);
extern "C" void rsx_d3d12_backend_present(void);
extern "C" int  rsx_d3d12_backend_pump_messages(void);
#  define rsx_backend_init    rsx_d3d12_backend_init
#  define rsx_backend_present rsx_d3d12_backend_present
#  define rsx_backend_pump    rsx_d3d12_backend_pump_messages
#  define rsx_backend_hide()  ((void)0)
#  define RSX_BACKEND_NAME    "D3D12"
#else
extern "C" int  rsx_null_backend_init(uint32_t w, uint32_t h, const char* title);
extern "C" void rsx_null_backend_present(void);
extern "C" int  rsx_null_backend_pump_messages(void);
#  define rsx_backend_init    rsx_null_backend_init
#  define rsx_backend_present rsx_null_backend_present
#  define rsx_backend_pump    rsx_null_backend_pump_messages
#  define rsx_backend_hide()  ((void)0)
#  define RSX_BACKEND_NAME    "null (headless software)"
#endif

/* ---------------------------------------------------------------------------
 * Configuration
 * -----------------------------------------------------------------------*/
/* The flat VM must span every region the PS3 memory map uses, not just the
 * game image: sys_ppu_thread_create puts thread stacks at 0xD0000000, so a
 * smaller arena makes every spawned thread's stack access out of bounds. */
#define VM_SIZE       0x100010000ull   /* the full 32-bit guest space + a 64K guard */
#define STACK_TOP     0x0FF00000u      /* main-thread stack, below the 0x10000000 segment */
#define WINDOW_WIDTH  1280
#define WINDOW_HEIGHT 720

/* ---------------------------------------------------------------------------
 * Frame clock
 * -----------------------------------------------------------------------*/
/* On real hardware the RSX raises a vblank interrupt about 60 times a second
 * and that is what drives the game's frame loop. With no RSX it is synthesized
 * here: a host thread calls cellGcmTickVBlank/TickFlip, which invoke the
 * handlers the guest registered, and drains the GCM FIFO. Without this the
 * title initialises, registers its handlers and then waits forever.
 *
 * The ticks are driven off real elapsed time rather than off how long present()
 * took. A hidden or occluded window makes present block hard, and pacing the
 * ticks behind it paces the whole game behind it. */
static volatile LONG g_frames_presented = 0;

/* Frames handed to the backend at a guest FLIP boundary -- one per frame the
 * guest actually finished. The presents made before the guest's first flip, so
 * a fresh window is not left blank through a long boot, carry no guest frame
 * and are deliberately not counted. */
extern "C" unsigned ppu_boot_frames_presented(void)
{
    return (unsigned)g_frames_presented;
}

/* GCM_FLIP_IMMEDIATE=1: complete the flip when the frame is presented instead
 * of on the next 16 ms vblank tick. The title waits on the flip before it
 * starts the next frame, and on a frame that takes ~70 ms the tick costs it
 * ~8 ms on average for nothing. */
static int g_flip_immediate = 0;


/* Toolkit sys_timer.c: PS3_TB_SCALE, the guest timebase's rate in percent.
 * Weak: a toolkit without the knob links, and the toggle does nothing. */
#if defined(_MSC_VER)
extern "C" volatile int ps3_tb_scale_pct;
#else
extern "C" __attribute__((weak)) volatile int ps3_tb_scale_pct;
#endif

static void present_guest_frame(void)
{
    const uint64_t ft_t0 = PS3_FT_ON() ? ps3_ft_now() : 0;
    rsx_backend_present();
    if (ft_t0) ps3_ft_span(PS3_FT_PRESENT, 0, 0, 0, ft_t0, ps3_ft_now());
    if (g_flip_immediate) cellGcmTickFlip();
    /* This thread increments and guest threads read, so interlocked rather
     * than a volatile ++, which on arm64 is neither atomic nor a fence. */
    InterlockedIncrement(&g_frames_presented);
}

/* cellSysutil.c: the in-game menu's Quit game (REQUEST_EXITGAME, then exit 0). */
extern "C" void ps3_host_quit(const char* why);
extern "C" int ps3_host_quitting(void);
extern "C" void ps3_host_launcher_init(void);
/* cellGcmSys.c: the frame clock's idle wait, woken early by a FIFO kick. */
extern "C" void cellGcm_fifo_kick_wait(unsigned ms);
#ifdef PORT_PGO_GEN
extern "C" int __llvm_profile_write_file(void);   /* compiler-rt profile runtime */
extern "C" void __llvm_profile_set_filename(const char*);
#endif
/* The game module (slim split, 2026-11-14): the lifted code is a DLL / .so the engine binds at the
 * start of main (ps3emu/ps3_module.h); PGO training instruments the module, not the engine. */
#include "ps3emu/ps3_module.h"
#include "ps3emu/ps3_title.h"
#include "ps3emu/ps3_host_exit.h"   /* the one place that ends the process */
#include "ps3emu/ps3_stopped.h"

static DWORD WINAPI frame_clock(LPVOID)
{
    /* PS3_QOS=1: this thread walks the FIFO, encodes the draws and presents --
     * half of every frame. It starts at QOS_CLASS_DEFAULT like any pthread. */
    const char* title = getenv("PS3_TITLE");
    if (!title || !*title) title = PS3_TITLE_NAME;      /* the window's name */

    int rsx_ok = (rsx_backend_init(WINDOW_WIDTH, WINDOW_HEIGHT, title) == 0);
    fprintf(stderr, "[rsx] %s backend init %s\n", RSX_BACKEND_NAME,
            rsx_ok ? "OK -- window open" : "FAILED");
    ps3_crash_arm();                    /* once more: a driver may have put its own there */

    /* Pacing knobs (see tools/profile_run.sh for the A/B that sets them). */
    { const char* e = getenv("GCM_FLIP_IMMEDIATE"); g_flip_immediate = e ? atoi(e) : 0; }
    int sema_fast_poll = 0;
    { const char* e = getenv("GCM_SEMA_FASTPOLL"); sema_fast_poll = e ? atoi(e) : 0; }
    /* PS3_FRAMECLOCK_US=<us>: the sleep between two passes of this loop.
     * The FIFO has no doorbell: a put the guest writes, a flip it asks for,
     * waits here until the next pass, so this is also the latency of every
     * one of those. It was a fixed 4 ms; in the New Marais walk the RSX
     * thread sat idle ~4 ms after each flip request; 1 ms gave +2..+5% fps
     * (live A/B 2026-10-22, each stretch against its neighbours; 35.9 vs
     * 33.8 fps over the whole window, mean frame 27.8 vs 29.6 ms).
     * Default 1000; 4000 is the old pacing. Read live (PS3_TOGGLE_FILE). */
    int clock_us_env = 1000;
    { const char* e = getenv("PS3_FRAMECLOCK_US"); if (e && atoi(e) > 0) clock_us_env = atoi(e); }
    /* PS3_HOT_QOS=1: this thread walks the FIFO and encodes every draw; keep
     * it on a performance core alongside the SPU threads (lv2_register.c). */
    { const char* e = getenv("PS3_HOT_QOS");
      if (e && atoi(e)) SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL); }

    /* PS3_TB_SCALE=<percent>: the guest timebase runs at that rate (toolkit
     * sys_timer.c). inFAMOUS 2 takes its frame delta from mftb, so 33 makes
     * it step its simulation as if it ran at 3x the frame rate (slowed down
     * in wall time): a frame-rate-dependence check that does not need a fast
     * machine. Default 100. Read live here (PS3_TOGGLE_FILE). */
    int tb_scale_env = 100;
    { const char* e = getenv("PS3_TB_SCALE"); if (e && atoi(e) > 0) tb_scale_env = atoi(e); }

    ULONGLONG next_tick = GetTickCount64();

    for (;;) {
        /* GCM_SEMA_FASTPOLL=1: while the drain is parked on a semaphore acquire
         * (the SPU lighting label), re-check every 1 ms instead of every 4. */
        {   int us = ps3_toggle_get("PS3_FRAMECLOCK_US", clock_us_env);
            if (us <= 0) us = clock_us_env;
            if (sema_fast_poll && cellGcm_drain_sema_blocked() && us > 1000) us = 1000;
#ifdef _WIN32
            /* The idle wait wakes early on a kick: a guest thread polling the
             * ref register found no fence queued (cellGcm_ref_on_poll), so the
             * guest waits on this thread -- walk the FIFO now instead of after
             * the rest of a ~1-2 ms Sleep. inFAMOUS 2's main thread waits here
             * for its frame-N-1 fence every frame. GCM_FIFO_KICK=0 = the old
             * plain Sleep. */
            cellGcm_fifo_kick_wait((unsigned)((us + 999) / 1000));
#else
            /* the same; under a millisecond the wait has no name for it: that is a plain sleep */
            if (us < 1000) usleep((useconds_t)us);
            else cellGcm_fifo_kick_wait((unsigned)((us + 999) / 1000));
#endif
        }
        ULONGLONG now = GetTickCount64();
        /* PS3_TOGGLE_FILE=<path>: re-read every 250 ms when it changed, so an
         * A/B flips a knob inside one run (tools/ab_live.sh). Without the
         * variable this is one predictable branch. */
        ps3_toggles_poll();

        {   const int tb = ps3_toggle_get("PS3_TB_SCALE", tb_scale_env);
            if (&ps3_tb_scale_pct && tb > 0 && tb != ps3_tb_scale_pct) ps3_tb_scale_pct = tb; }

        int fired = 0;
        while ((long long)(now - next_tick) >= 0 && fired < 240) {
            cellGcmTickVBlank();
            cellGcmTickFlip();
            /* Present a pending flip BEFORE draining any further. The flip
             * fires at a get==put frame boundary on the guest thread, so the
             * batch held right now is exactly the completed frame; presenting
             * after the drain races the guest's next-frame writes and shows a
             * mixed one. */
            if (rsx_ok && cellGcm_take_flip_pending()) {
                present_guest_frame();
            }
            /* Drain the FIFO every tick. This is what writes the RSX sync-fence
             * labels the game's per-frame logic blocks on, so it has to keep
             * advancing at 60 Hz even while present() throttles. */
            if (rsx_ok) cellGcm_rsx_process_fifo();
            next_tick += 16;             /* ~60 Hz */
            fired++;
        }
        if (fired >= 240) next_tick = now;   /* fell too far behind -- resync */

        /* Drain at the outer cadence too, not only on the 16 ms tick: titles
         * fence every render pass on a label the drain writes, and one wave of
         * those at 16 ms apiece paces the guest into single-figure frame rates.
         * The real RSX writes them in microseconds. */
        if (rsx_ok) {
            if (cellGcm_take_flip_pending()) {
                present_guest_frame();
            }
            cellGcm_rsx_process_fifo();

            /* Window events at most every 4 ms, as before PS3_FRAMECLOCK_US:
             * a windowed pump is a dispatch_sync to the main thread, and this
             * loop now runs every 1 ms. */
            /* (input064) PS3_PUMP_MS=<1..16> (default 4): on Linux / the Deck the keys and the mouse
             * arrive through this pump (rsx_vulkan_backend.c VK_LNX_INPUT), so its period is up to
             * that much input delay there (avg half); Windows reads them on cellPad's threads. */
            static ULONGLONG last_pump = 0;
            static int pump_ms = -1;
            if (pump_ms < 0) { const char* e = getenv("PS3_PUMP_MS"); pump_ms = e && atoi(e) > 0 ? atoi(e) : 4;
                               if (pump_ms > 16) pump_ms = 16; }
            if (now - last_pump >= (ULONGLONG)pump_ms || now < last_pump) {
                last_pump = now;
                const bool closed = rsx_backend_pump() != 0;
                static bool closing;
                if (!closing && (closed || ps3_host_quitting())) {
                    /* The window goes at once. The game is asked to end and does so by itself, saves written, as long as its
                     * commands are still carried out: its main thread waits for the card every frame. (They were not until
                     * 2026-12-27: it hung there and was ended after 3 s.) */
                    closing = true;
                    rsx_backend_hide();
                    if (closed) ps3_host_quit("window closed");
                }
            }
            /* Present a flip the drain just reached, now: the drain stops at
             * the flip, so the batch is exactly the finished frame, and the
             * guest is waiting on this flip before it starts the next one.
             * Consuming the pending flag here matters -- this used to present
             * on the flip count changing and leave the flag set, so the check
             * above re-showed the same frame on the next pass with no draws:
             * every frame was presented twice. Before the first flip present
             * freely, so the window is not blank during boot. */
            if (cellGcm_take_flip_pending())
                present_guest_frame();
            else if (cellGcm_flip_request_count() == 0)
                rsx_backend_present();
        }
    }
    return 0;
}

/* ---------------------------------------------------------------------------
 * VFS root
 * -----------------------------------------------------------------------*/
/* Derive the directory holding PS3_GAME from the EBOOT path
 * <root>/PS3_GAME/USRDIR/EBOOT.elf -> <root>. $PS3_VFS_ROOT overrides. */
static char s_vfs_root[1024];

static void derive_vfs_root(const char* eboot)
{
    const char* env = getenv("PS3_VFS_ROOT");
    if (env && *env) { ppu_vfs_root = env; return; }

    strncpy(s_vfs_root, eboot, sizeof s_vfs_root - 1);
    for (char* p = s_vfs_root; *p; p++) if (*p == '\\') *p = '/';
    /* strip EBOOT.elf, USRDIR and PS3_GAME */
    for (int i = 0; i < 3; i++) { char* s = strrchr(s_vfs_root, '/'); if (s) *s = 0; }
    if (!s_vfs_root[0]) strcpy(s_vfs_root, ".");
    ppu_vfs_root = s_vfs_root;
}

/* ---------------------------------------------------------------------------
 * Guest VM
 * -----------------------------------------------------------------------*/
#ifdef _WIN32
/* Demand-paging for the flat VM: reserve the whole 4 GB guest space, which
 * costs no commit, and commit each 64 KB page on first access. Every 32-bit
 * guest offset is then valid, so a garbage guest pointer reads zero instead of
 * killing the process. Faults outside the arena fall through untouched. */
static LONG WINAPI vm_commit_veh(EXCEPTION_POINTERS* ep)
{
    if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION) {
        ULONG_PTR fault = ep->ExceptionRecord->ExceptionInformation[1];
        uintptr_t base  = (uintptr_t)vm_base;
        if (vm_base && fault >= base && fault < base + VM_SIZE) {
            void* page = (void*)(fault & ~(uintptr_t)0xFFFF);
            if (VirtualAlloc(page, 0x10000, MEM_COMMIT, PAGE_READWRITE)) {
                spu_vm_pages_committed((uint32_t)((uintptr_t)page - base), 0x10000);
                return EXCEPTION_CONTINUE_EXECUTION;
            }
            ps3_problem("game memory", "Windows gives no more memory (error %lu) for the game's address %08X", GetLastError(), (unsigned)((uintptr_t)page - base));
        }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif

#ifdef _WIN32
extern "C" uint8_t* ppu_vm_reserve_plain(uint64_t size)
{
    return (uint8_t*)VirtualAlloc(NULL, (SIZE_T)size, MEM_RESERVE, PAGE_READWRITE);
}
#pragma comment(linker, "/alternatename:ppu_vm_reserve=ppu_vm_reserve_plain")
#endif

#ifndef _WIN32
/* The guest window off Windows, 4 GB aligned. The HLE turns a host pointer
 * back into a guest address by truncating it to 32 bits (GUEST_EA; toolkit
 * runtime/memory/vm.h), which holds only while the low 32 bits of vm_base are
 * zero. The old calloc'd arena sat on no such boundary, so every truncated
 * pointer named another guest address, a different one each run: silent
 * corruption, not a crash. Over-map by 4 GB and trim the head and tail (mmap
 * can hand back part of a mapping: no retry, no race). MAP_NORESERVE and lazy
 * backing: only the pages the title touches cost memory, like the Windows
 * reservation's commit on first touch.
 * guest_vm_map_flat is from ThiagoFraga761/infamous2-pc (runtime/memory/
 * guest_vm.h in its work/patches/ps3recomp.patch), MIT License, Copyright (c)
 * 2026 the infamous2-recomp contributors. */
static uint8_t* guest_vm_map_flat(size_t size)
{
    const size_t align = (size_t)0x100000000ull;
    size = (size + 0xFFFFu) & ~(size_t)0xFFFFu;   /* whole pages on any host (<= 64 KB) */
    uint8_t* raw = (uint8_t*)mmap(NULL, size + align, PROT_READ | PROT_WRITE,
                                  MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (raw == MAP_FAILED)
        return NULL;
    uint8_t* base = (uint8_t*)(((uintptr_t)raw + align - 1u) & ~(uintptr_t)(align - 1u));
    uint8_t* end = raw + size + align;
    if (base > raw)
        munmap(raw, (size_t)(base - raw));
    if (end > base + size)
        munmap(base + size, (size_t)(end - (base + size)));
    return base;
}
#endif

static bool alloc_guest_vm(void)
{
#ifdef _WIN32
    AddVectoredExceptionHandler(1, vm_commit_veh);
    vm_base = ppu_vm_reserve(VM_SIZE);   /* = VirtualAlloc(NULL, VM_SIZE, MEM_RESERVE, PAGE_READWRITE) unless PS3_LARGE_PAGES */
    ppu_vm_size = 0;              /* the whole space is backed; no OOB guard needed */
#else
    /* The whole 32-bit guest space + the 64K guard, as on Windows: 4 GB aligned
     * and backed lazily by the OS (guest_vm_map_flat above), so every guest
     * offset is valid and no OOB guard is needed. */
    vm_base = guest_vm_map_flat((size_t)VM_SIZE);
    if (vm_base) spu_vm_pages_committed(0xC0000000u, 0x10000000u);   /* video memory: readable and writable from the start */
    ppu_vm_size = 0;
#endif
    ps3_module_sync();   /* the game module's copy of vm_base */
    return vm_base != nullptr;
}

/* ---------------------------------------------------------------------------
 * Main
 * -----------------------------------------------------------------------*/
static void harness_guest_caller(uint32_t opd, uint64_t a0, uint64_t a1,
                                 uint64_t a2, uint64_t a3, uint64_t a4,
                                 uint64_t a5, uint64_t a6, uint64_t a7)
{
    ppu_guest_call(opd, a0, a1, a2, a3, a4, a5, a6, a7);
}

/* ---------------------------------------------------------------------------
 * InfamousRecomp --prepare-shaders [<PPU ELF>]   (shader-once, 2026-12-22)
 * The installer's last step: every shader the title screen would prepare, made now by all the CPUs into the game's own
 * shader cache, with no window, no sound and no game.
 * stdout carries only its own lines: "SHADERS <done> <total>", and if it fails one sentence for the player. The log
 * goes to stderr (work\prepare-shaders.log after play.ps1). No message box. It can be stopped at any time: the next one,
 * or the game's title screen, goes on from there. Exit codes: rsx_vulkan_prepare_shaders (rsx_vulkan_backend.h), 2 when
 * the port is not set up, 3 when the game module is missing, 4 when the CPU is too old.
 * -----------------------------------------------------------------------*/
#ifdef _WIN32
#include <io.h>
#else
#include <signal.h>
#include <unistd.h>
#endif
static int   s_prep;          /* 1 = this start only prepares the shaders */
static FILE* s_prep_out;      /* the caller's stdout */
static void prep_env(const char* k, const char* v)
{
#ifdef _WIN32
    _putenv_s(k, v);
#else
    setenv(k, v, 1);
#endif
}
/* everything else that is printed goes where the log goes */
static void prep_stdout_to_log(void)
{
    fflush(stdout);
#ifdef _WIN32
    if (_fileno(stdout) >= 0 && _fileno(stderr) >= 0) _dup2(_fileno(stderr), _fileno(stdout));
#else
    dup2(fileno(stderr), fileno(stdout));
#endif
}
static void prep_start(void)
{
    s_prep = 1;
#ifdef _WIN32
    if (_fileno(stdout) >= 0) { const int fd = _dup(_fileno(stdout)); if (fd >= 0) s_prep_out = _fdopen(fd, "w"); }
#else
    signal(SIGPIPE, SIG_IGN);      /* the caller may have gone: go on */
    const char* e = getenv("PS3_PREPARE_FD");      /* (the engine started itself again, ps3_module_host.c: stdout is the log by then) */
    const int fd = e && *e ? atoi(e) : dup(fileno(stdout));
    if (fd >= 0 && (s_prep_out = fdopen(fd, "w")) != NULL) { char n[16]; snprintf(n, sizeof n, "%d", fd); prep_env("PS3_PREPARE_FD", n); }
#endif
    prep_stdout_to_log();
    prep_env("PS3_NO_MSGBOX", "1");
}
static void prep_say(const char* what)
{
    fprintf(stderr, "[prepare] %s\n", what);
    if (s_prep_out) { fprintf(s_prep_out, "%s\n", what); fflush(s_prep_out); }
}
#if defined(PS3RECOMP_RSX_VULKAN)
static void prep_count(uint32_t done, uint32_t total)
{
    if (s_prep_out) { fprintf(s_prep_out, "SHADERS %u %u\n", (unsigned)done, (unsigned)total); fflush(s_prep_out); }
}
#endif
/* The settings, the game's files and its cameras are known (main): the work itself. Does not return. */
static void prep_run(void)
{
#if defined(PS3RECOMP_RSX_VULKAN)
    const char* title = getenv("PS3_TITLE");
    const char* why = "";
    if (!getenv("PS3_VFS_ROOT")) prep_env("PS3_VFS_ROOT", ppu_vfs_root);
    const int rc = rsx_vulkan_prepare_shaders(WINDOW_WIDTH, WINDOW_HEIGHT, title && *title ? title : PS3_TITLE_NAME, prep_count, &why);
    if (rc) prep_say(why);
    ps3_host_end(rc);
#else
    prep_say("This build of the game does not draw with Vulkan: it has no shaders to prepare.");
    ps3_host_end(5);
#endif
}

#ifdef _WIN32
extern "C" void vk_overlay_settings_after_start(void);   /* engine libs/video/vk_overlay.cpp (GitHub #121) */
#endif

#ifndef PORT_VERSION                    /* port/CMakeLists.txt has it */
#define PORT_VERSION "?"
#endif
int main(int argc, char** argv)
{
    ps3_host_exit_arm();   /* before any other atexit: its handler runs last and ends the process */
    ps3_problems_start();  /* the next: what went wrong is summed up at the end of the log */
    {   const ps3_start_facts facts = { PORT_VERSION, ps3_edition_title(), ps3_edition_name(), ps3_edition_program(),
                                        argc >= 2 && !strcmp(argv[1], "--prepare-shaders") ? "only the shaders are made" : NULL };
        ps3_start_block(&facts); }
    prep_env("PS3_PORT_VERSION", PORT_VERSION);         /* for F2 > About */
    ps3_fc_start();        /* PS3_FRAME_CHAIN */
    if (argc >= 2 && !strcmp(argv[1], "--prepare-shaders")) {
        prep_start();
        argv[1] = argv[0];         /* the rest as if it was not there: an ELF */
        argv++; argc--;
    }
#ifdef _WIN32
    /* (GitHub #121) the settings file now that the launcher's variables are set: the static start
     * read nothing without them, and the menu saved nowhere */
    vk_overlay_settings_after_start();
#endif
    ps3_start_block_settings();
    ps3_edition_say();
    { extern void frame_limit_init(void); frame_limit_init(); }     /* PS3RECOMP_FPS_CAP: 60 when nothing is set (frame_time.cpp) */
    { extern void picture_init(void); picture_init(); }             /* where the scene ends and the HUD begins (picture.cpp) */
    { extern void camera_view_announce(void); if (ps3_edition_has("motion")) camera_view_announce(); }     /* PS3_PC_CAMERA: motion vectors (camera_view.cpp) */
    { extern void wide_view_announce(void); if (ps3_edition_has("shape")) wide_view_announce(); }         /* PS3RECOMP_ASPECT: the picture's shape (wide_view.cpp) */
    if (argc < 2) {
        if (s_prep) prep_say("The port's launcher (tools/play) was not found beside this program: the shaders could not be prepared.");
        else printf("usage: %s <PPU ELF>\n", argv[0]);
        return 2;
    }
    /* The game module first: the lifted code's own registrations (SPU images, firmware modules,
     * hooks) run here, and everything below finds them. A missing or mismatched module is a
     * message and an exit (PS3_GAME_MODULE=<path>: another module file). */
    if (ps3_module_attach() != 0) {
        if (s_prep) prep_say("The game is not built yet, or a part of it is missing: run the installer again.");
        return 3;
    }
#ifdef PORT_PGO_GEN
    /* The engine AND the game module instrumented (Linux "Optimise for this PC": the engine is built on the
     * player's PC too). Each binary has its own profile runtime, and both read LLVM_PROFILE_FILE: the module
     * keeps it, PS3_PGO_ENGINE_FILE=<path> is the engine's own counters file, and the dump thread below writes
     * both. Unset: as before (the engine's counters only, at LLVM_PROFILE_FILE). */
    const char* pgo_engine_file = getenv("PS3_PGO_ENGINE_FILE");
    if (pgo_engine_file && *pgo_engine_file) __llvm_profile_set_filename(pgo_engine_file);
#endif

#ifdef _WIN32
#pragma comment(lib, "winmm.lib")
    /* 1 ms timer resolution. The default granularity is about 15.6 ms, which
     * inflates every shorter wait the title makes and throttles the whole
     * thing. POSIX timers are already fine-grained. */
    timeBeginPeriod(1);
    setvbuf(stdout, NULL, _IONBF, 0);   /* unbuffered: do not lose prints on a kill */
    /* PS3_SAMPLE=<ms>: the runtime's sampling profiler (ppu_loader.cpp), which
     * only the toolkit's boot harness ever started. No-op when unset. */
    { extern void ps3_sampler_start(void); ps3_sampler_start(); }
    /* A slow reader of the log (play.ps1 / the test runner copy stderr to disk through a ~4 KB
     * pipe) blocked the thread printing -- the present, 12.6 s on a busy PC (open-stall). Now
     * stderr goes through our own buffer; PS3_STDERR_RELAY=0: as before. */
    ps3_stderr_relay_start();
#endif
    ps3_host_launcher_init();
    ps3_crash_arm();                    /* PS3_CRASH_REPORT: a fault that ends the program is written down */

    printf("=== ps3recomp game runner ===\n");         /* (tools/start_game.ps1 looks for it: the game came this far) */

    if (!alloc_guest_vm()) {
        ps3_problem("game memory", "the 4 GB of addresses for the game could not be reserved");
        return 1;
    }

    { extern void title_hooks_init(void); title_hooks_init(); }
    { extern void frame_time_init(void); frame_time_init(); }
    { extern void texture_ahead_init(void); if (ps3_edition_has("textures-ahead")) texture_ahead_init(); }     /* PS3_TEX_AHEAD (texture_ahead.cpp) */

    uint32_t entry = ppu_load_elf(argv[1]);
    if (!entry) {
        ps3_problem("game file", "%s, the game's program, could not be loaded", ps3_problem_file(argv[1]));
        if (s_prep) { prep_say("The game's program file could not be read: run the installer again."); return 2; }
        return 1;
    }
    if (!ps3_edition_fits(vm_base + EA(0x0069CD80))) {     /* (stubs.cpp: the job module) */
        ps3_problem("edition", "edition.txt beside the engine does not belong to this program (%s): run the installer again", ps3_edition_title());
        if (s_prep) { prep_say("The engine and the game do not fit together: run the installer again."); return 2; }
        return 1;
    }

    { extern void wide_view_init(void); if (ps3_edition_has("shape")) wide_view_init(); }     /* the cameras for the picture's shape, before the game makes them */
    if (const char* e = getenv("PS3_PC_SHADOW_RINGS"); e && *e == '1')
        if (ps3_edition_has("shadows-far")) inf2_shadowdist_install_at(EA(0x00568338));    /* F2 > Shadow distance works here, too (docs/SHADOWS.md). Off when not set, until it is tested */
    derive_vfs_root(argv[1]);
    printf("[boot] VFS root: %s\n", ppu_vfs_root);
    if (s_prep) prep_run();        /* --prepare-shaders ends here */

    /* Real title id, from the game's own PARAM.SFO. Without it cellGame keeps
     * its BLES00000 placeholder and builds every /dev_hdd0/game/<id> path from
     * that. Same lookup as runtime/ppu/tests/boot_main.cpp. */
    {
        static const char* const kSfoLayouts[] = {
            "%s/PS3_GAME/PARAM.SFO",   /* vfs root = disc root      */
            "%s/../PARAM.SFO",         /* vfs root = .../USRDIR     */
            "%s/PARAM.SFO",            /* vfs root = the game dir   */
        };
        char sfo[1100];
        int found = 0;
        for (size_t i = 0; i < sizeof kSfoLayouts / sizeof kSfoLayouts[0]; i++) {
            snprintf(sfo, sizeof sfo, kSfoLayouts[i], ppu_vfs_root);
            FILE* f = fopen(sfo, "rb");
            if (f) { fclose(f); found = 1; break; }
        }
        if (!found)
            snprintf(sfo, sizeof sfo, "%s/PS3_GAME/PARAM.SFO", ppu_vfs_root);
        cellGame_init_from_paramsfo(sfo);
        ppu_fs_store_copy(cellGame_get_title_id());
    }

    ppu_recomp_register();   /* lifted function table -> address map */
    ps3_load_prx_modules();  /* this game's lifted system PRX, if it has any */
    ppu_hle_init();          /* firmware import NID -> HLE handlers */
    ppu_sysprx_register();   /* boot-critical CRT */
    ppu_fs_register();       /* cellFs over the game directory */
    lv2_init_syscalls();     /* the lv2 syscall table */

    cellPad_host_sdl_preinit();   /* Linux: SDL input before any other thread exists (#120, PR #130) */

    /* Install the guest-callback hook, then start the frame clock. It no-ops
     * until the title registers its vblank and flip handlers during init. */
    g_ps3_guest_caller = harness_guest_caller;
    CreateThread(NULL, 4u * 1024 * 1024, frame_clock, NULL, 0, NULL);
    /* PGO training (an instrumented game module, or an instrumented single exe): the scripted runs
     * end in a kill, which skips the profile runtime's atexit writer. PS3_PGO_DUMP_AT=<s>[,<s>...]:
     * write the counters at those times (each write replaces the file). */
#ifndef PORT_PGO_GEN
    if (getenv("PS3_PGO_DUMP_AT") && ps3_module_current() && ps3_module_current()->profile_dump)
#endif
    { static auto pgo_dump = [](LPVOID) -> DWORD {
          const char* e = getenv("PS3_PGO_DUMP_AT");
          ULONGLONG t0 = GetTickCount64();
          for (const char* p = e; p && *p;) {
              char* q; double s = strtod(p, &q); if (q == p) break;
              ULONGLONG due = t0 + (ULONGLONG)(s * 1000);
              while (GetTickCount64() < due) Sleep(200);
#ifdef PORT_PGO_GEN
              int rc = __llvm_profile_write_file();
              const char* ef = getenv("PS3_PGO_ENGINE_FILE");
              if (ef && *ef && ps3_module_current() && ps3_module_current()->profile_dump) {
                  /* both instrumented: the engine's line, then the module's under the usual words */
                  fprintf(stderr, "[pgo] engine profile written at %.0f s (rc=%d)\n", s, rc);
                  rc = ps3_module_profile_dump();
              }
#else
              int rc = ps3_module_profile_dump();
#endif
              fprintf(stderr, "[pgo] profile written at %.0f s (rc=%d)\n", s, rc);
              p = *q == ',' ? q + 1 : q;
          }
          return 0; };
      if (getenv("PS3_PGO_DUMP_AT")) CreateThread(NULL, 0, pgo_dump, NULL, 0, NULL); }
    ps3_module_sync();   /* (again, before any lifted code runs) the module's copies of the engine's pointers */
    printf("\n[boot] dispatching entry OPD 0x%08X (stack top 0x%08X)\n\n",
           entry, STACK_TOP);

    int rc = ppu_run(entry, STACK_TOP);
    printf("\n[boot] ppu_run returned %d (entry function unwound)\n", rc);

    /* A title that called sys_process_exit never reaches this line: that path
     * ends in the host exit(). Getting here means the entry function returned
     * instead, so hand back the status the guest published if it published
     * one. Returning a hardcoded 0 would report success for a run that never
     * got anywhere. */
    ps3_host_end(g_sys_process_exit_called ? (int)g_sys_process_exit_code : 0);
}
