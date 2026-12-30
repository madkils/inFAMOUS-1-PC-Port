/* What the save list needs from the running game (saves.cpp) */
#pragma once
void saves_init(void);
void saves_frame(bool goes);                     /* the game's main thread, once a frame; goes: its clock runs */
