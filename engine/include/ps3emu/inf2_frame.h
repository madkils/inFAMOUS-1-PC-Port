/*
 * inf2_frame.h -- (spoons2) the frame's own clock for inFAMOUS 2's PC-sized budgets (engine/libs/game/inf2_frame.c).
 *
 * Fed once a frame by the hook on the world loader's slice (0x000B1388, the main loop's one call a frame). Gives:
 *  - the target frame time: the frame cap (PS3RECOMP_FPS_CAP) or else the display's refresh as the OS reports it;
 *  - the game's own work last frame: the frame's length minus the loader slice minus the cap's beat waits
 *    (cellPad.c / rsx_vulkan_backend.c g_ps3_pace_wait_us);
 *  - "over target": the frame (without the beat waits) is longer than the target (small-spoons item 10's governor).
 * Not a benchmark: it reads the frame that runs anyway.
 */
#ifndef PS3EMU_INF2_FRAME_H
#define PS3EMU_INF2_FRAME_H
#ifdef __cplusplus
extern "C" {
#endif
double inf2_frame_target_ms(void);   /* 1000 / (cap or refresh); 16.67 until known */
double inf2_frame_work_ms(void);     /* the game's own work last frame (the max of the last 8), 0 = not measured yet */
double inf2_frame_last_ms(double* slice_ms);   /* (#171) the last frame alone: its work, and its loader slice into *slice_ms */
int    inf2_frame_over_target(void); /* 1 = the frame is over its target (smoothed); 0 also when not measured */
int    inf2_frame_loader_busy(void); /* 1 = the world loader still has requests queued */
int    inf2_frame_slice_free(void);  /* 1 = a frame cap is set and leaves room for the loader's whole slice */
int    inf2_frame_loading(void);     /* 1 = no camera ran for 250 ms: a loading screen (or a movie), no world drawn */
void   inf2_frame_install(void);     /* engine/libs/game/inf2_frame.c; called from inf2_dlogic_install */

/* The first inFAMOUS has the same loader, once a frame on its main thread, at other addresses, and none of inf2_frame_install's
 * hooks. Its port (port/title_hooks.cpp) hooks the loader's slice itself and tells the frame clock from there: begin before the
 * slice (world: the last frame ran the world, not a loading screen or a pause), slice_done after it. */
void   inf2_frame_title_begin(int world);
void   inf2_frame_title_slice_done(void);

/* PS3_IO_WAIT / PS3_PC_LOAD_ONCE (inf2_iowait.c): where a title has the two loops over its loader's queues. */
typedef struct {
    unsigned drain, drain_end;       /* the loop that polls until the queues are empty, first byte / past the last */
    unsigned slice, slice_end;       /* the loop with a deadline, once a frame (needs a hook slot); the loader object is its r3, the
                                      * deadline the 64-bit time base value at r3 + 8 */
    unsigned queues;                 /* the three queues' heads in the loader object: this offset, + 8, + 16; not 0 = work queued */
    unsigned clock_ptr, clock_rate;  /* a pointer to the clock object is at clock_ptr; its float at + clock_rate is 0.0 while the
                                      * clock is stopped: the slice then lasts 30 ms without an early exit */
} inf2_iowait_at;
void   inf2_iowait_install_at(const inf2_iowait_at* at);   /* once, before the game runs; NULL: inFAMOUS 2's */
#ifdef __cplusplus
}
#endif
#endif
