/* pc_wait_host.h -- how a thread of the game waits on a PC: a short spin, then asleep until the one it waits for wakes it.
 *
 * On the PS3 the main thread had a core of its own and asked "done yet?" in a loop. On a PC that loop takes a hardware
 * thread away from the jobs it asks for. engine/libs/game/pc_line_wait.c has the waits for SPU jobs, pc_ref_wait.c the
 * one for the draw thread; natives/main/waits.cpp are the game's functions that use them (one import: ps3_module.h, ABI 16).
 *
 * Job counters. A job manager keeps 128 bytes that only change as one line (PUTLLC, or a PC runner's wws_line_update). From
 * +0x40 on there are four rows of eight 16-bit numbers, one row per job array: [1] the next job to be taken, [2..7] the
 * job each SPU works on now (0xFFFF: none). Every job below the least of [1..7] is done. */
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    PC_WAIT_POLLED = 1,     /* the caller's loop sleeps with sys_timer_usleep and has polled long enough: no spin here, and the
                             * vblank / flip handlers such a sleep delivers end this one, too */
    PC_WAIT_SPIN = 2        /* with it: it has not polled (`polls` is 0), so spin here first */
#define PC_WAIT_FROM(address) ((uint32_t)(address) << 8)      /* where the game waits, for the timeline (PS3_FTRACE) */
};

typedef struct pc_wait_host {
    uint32_t size;                               /* sizeof(pc_wait_host) */
    volatile uint32_t on;                        /* PS3_PC_WAITS */
    uint32_t spin_us;                            /* how long a wait spins before it sleeps (PS3_PC_WAIT_SPIN_US) */
    /* wait until every number of the row is `target` or more. 1 = it is; 0 = not yet (a handler to deliver, or 2 ms are over):
     * the caller asks again */
    int (*counters)(uint32_t row, uint32_t target, uint32_t flags);
    /* the game's code from lo up to hi polls the RSX reference counter with usleep: PS3_MAIN_WAIT (pc_ref_wait.c) */
    void (*fence_site)(uint32_t lo, uint32_t hi);
    uint32_t polls;                              /* how often a loop with usleep(1) in it goes round before it waits here (PS3_PC_WAIT_POLLS) */
} pc_wait_host;

const pc_wait_host* pc_wait_host_table(void);

/* engine only: a job runner on this side may let the waiting thread work instead. row, target: what `counters` waits for; taken:
 * the last job of these runs already. 1 = it ran a job (the wait looks again). Called from the waiting thread, no lock held. */
extern int (*volatile g_pc_wait_help)(uint32_t row, uint32_t target, int taken);

void pc_ref_wait_site(uint32_t lo, uint32_t hi);

#ifdef __cplusplus
}
#endif
