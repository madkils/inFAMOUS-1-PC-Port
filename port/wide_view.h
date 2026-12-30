/* The shape of the picture and the field of view (wide_view.cpp). */
#pragma once
void wide_view_announce(void);              /* with the settings read, before anybody asks for the shape */
void wide_view_init(void);                  /* the program is in memory and has not run yet */
struct ppu_context;
void wide_view_frame(ppu_context* ctx, bool goes);  /* once a frame on the game's main thread; goes: the world's clock does */
float wide_view_tangent(float half);        /* what the game's +0x2A4 is for this half angle: with the picture's shape and the player's field of view */
