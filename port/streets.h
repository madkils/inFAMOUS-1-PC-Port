/* How many people, cars and parked cars there are on the streets (streets.cpp): PS3_STREETS, the player's wish (the F2 menu), and
 * PS3_TEST_PEOPLE, PS3_TEST_TRAFFIC, PS3_TEST_PARKED, other crowds in the same scene, to measure what the work grows with: for tests
 * only, never for play. With none of them the game's own. Before spoons_probe_init(). */
#pragma once
#include <stdint.h>
void     streets_init(void);
void     test_play_init(void);                   /* PS3_TEST_ORDERS, PS3_TEST_WATCH (test_play.cpp) */
void     test_story_init(bool orders);           /* PS3_TEST_MISSION, PS3_TEST_WARP, PS3_TEST_TASKS (test_story.cpp); from test_play_init() */
void     test_story_ask(const char* mission, const char* place);      /* "" = none; from any thread */
void     census_init(void);                      /* PS3_CENSUS (census.cpp); after test_play_init() */
int      test_people(void);                      /* the test's number of people in force, -1: none is set */
/* the characters the traffic (its manager) knows of and drives around: people, enemies, the player */
uint32_t traffic_characters(uint32_t manager);
/* cars and characters the traffic's job has places for: 1,024 (natives/spu/jobmod_c4539324c102.c), 128 when the translated one runs */
int      traffic_places(void);
