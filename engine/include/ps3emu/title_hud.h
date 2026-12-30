/* title_hud.h -- where a piece of the HUD belongs on a picture that is not 16:9, told to the draw engine by the title's own code.
 *
 * The draw engine keeps what is drawn after the composite (PS3_ASPECT_HUD_AFTER) 16:9 in the middle of a wide picture. It sees single
 * draws, not what they are pieces of. A title that knows may say so: a NO_OPERATION with the two words THUD_TOKEN and a word made of
 * these holds for every draw behind it, until the next one (to the graphics chip it is nothing). 0 = nothing is told, as at the start
 * of each frame. (rsx_draw_engine.c, eng_wide_place) */
#ifndef PS3EMU_TITLE_HUD_H
#define PS3EMU_TITLE_HUD_H

enum { THUD_TOKEN = 0x54485544 };           /* 'THUD' */
#define THUD_MOVE_MAX 32767                 /* bits 0-15, signed: how much of the free side the piece is moved by. In a wide picture the free
                                             * sides are left (-) and right (+), in one taller than 16:9 below (-) and above (+) */
#define THUD_EDGE  0x00010000u              /* its own place is off the middle: when it crosses the edge of the 16:9, it goes to the screen's */
#define THUD_WHOLE 0x00020000u              /* a picture: never stretched, even if it is as wide as the 16:9 */
#define THUD_ASK   0x00040000u              /* it may go towards a side when it lives there: bits 0-15 are how far (0 .. THUD_MOVE_MAX), the engine finds
                                             * out from the boxes of all such pieces whether, and to which side */
#define THUD_ID_SHIFT 19                    /* bits 19-30, with THUD_ASK: a number for the piece, the same for all of its parts and in every frame */
#define THUD_ID_MASK 0xFFFu
#define THUD_TOLD  0x80000000u              /* the title knows this draw */

#endif
