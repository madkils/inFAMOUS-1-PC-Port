/* ps3_play_line.h -- how fast the game ran, a line a minute of play in the log and one for the whole run at its end:
 *   [port] 60 s: average 118.4 fps, 1 % low 74, worst frame 41.2 ms, 0 frames over 50 ms, processor 31 %, card 78 %
 * Loading screens and films are not in it. */
#ifndef PS3EMU_PS3_PLAY_LINE_H
#define PS3EMU_PS3_PLAY_LINE_H
#ifdef __cplusplus
extern "C" {
#endif
/* Once a presented frame, on the thread that presents. card_ms: what the last finished frame took on the graphics card, 0 = not measured. */
void ps3_play_line_frame(double card_ms);
#ifdef __cplusplus
}
#endif
#endif
