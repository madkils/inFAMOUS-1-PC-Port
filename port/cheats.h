/* The Cheats page of the F2 menu (cheats.cpp). */
#pragma once
struct ppu_context;
void cheats_init(void);                                  /* after everything else that puts code into the game's functions */
void cheats_frame_on(ppu_context* ctx);
extern volatile unsigned g_cheats_each_frame;            /* what has to be done once a frame, 0 = nothing (one bit a cheat) */

/* once a frame on the game's main thread, at the entry of a hook. Nothing to do: one load */
inline void cheats_frame(ppu_context* ctx) { if (g_cheats_each_frame) cheats_frame_on(ctx); }
