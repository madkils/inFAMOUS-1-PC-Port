/* What the F2 menu changes in the game itself. Both: init before the game starts, frame once a frame on the game's main thread,
 * at the entry of a hook (nothing to do: one load each). */
#pragma once
#include "ps3emu/ps3_edition.h"
struct ppu_context;
void sound_volumes_init(void);                   /* sound_volumes.cpp: music, voices, effects */
void sound_volumes_frame(ppu_context* ctx);
void game_options_init(void);                    /* game_options.cpp: subtitles, camera speed */
void game_options_frame(ppu_context* ctx);

const unsigned GAME_TOC = EA(0x0078BFC0);        /* r2 of every function of the game's */
