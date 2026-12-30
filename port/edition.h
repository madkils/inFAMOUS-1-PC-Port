/* Which edition of the game this is (edition.cpp). */
#pragma once
#include <cstdint>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

struct ps3_edition_language { const char *name, *shown; };

const char* ps3_edition_title(void);            /* its title ID */
const char* ps3_edition_name(void);
const char* ps3_edition_program(void);
extern "C" const ps3_edition_language* ps3_edition_languages(void);     /* the menu's; ends with a null name. nullptr: the menu knows them itself */
void ps3_edition_say(void);                     /* one line for the log */
bool ps3_edition_fits(const uint8_t* policy_module);    /* is the program that was loaded the one that edition.txt speaks of? */
