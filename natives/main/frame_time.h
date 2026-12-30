/* What frame_time.cpp offers the other rewritten functions. Main thread only. */
#pragma once
#include <stdint.h>

namespace game {

/* Of something that the game does `all` times in every frame: how many of them this frame is to do, so that it is as many a second as with
 * the PS3's 30 frames (`choice` in PS3_PC_FRAME_TIME; off: all) */
int32_t frame_time_turns(int32_t all);

/* `rests` in PS3_PC_FRAME_TIME: what moves itself is put to rest after it stood still for a whole frame of the PS3, not for one of ours.
 * frame_time_may_rest: asked after a step in which it stood still; `since` is a word of its own in the game's memory that the game does not use */
extern bool g_restsWhole;
bool frame_time_may_rest(uint32_t since);

}   /* namespace game */
