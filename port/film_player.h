/* Somebody plays by himself, for films and test runs (film_player.cpp); nothing of it runs without PS3_FILM_PLAYER. */
#pragma once
#include <stdint.h>
void film_player_init(void);                                    /* after test_play_init() */
bool film_player_on(void);
void film_player_look(uint32_t view, float* yaw, float* pitch); /* what he turns the camera by in this picture */
