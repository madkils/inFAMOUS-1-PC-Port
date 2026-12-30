/* ps3_edition.h -- what differs between the editions of a game, for an engine that is one finished program for all of them.
 *
 * EA(0x0010DBE8): an address of the game, written as it is in the edition that the port was made with. Another edition has the
 * same function or variable somewhere else, and the engine reads from edition.txt beside it where (port/edition.cpp;
 * tools/edition.py finds it out and writes that file). Without the file the addresses are the ones in the sources.
 * It is a value and not a constant: no enum, no case, no table of a C file that is there before the program runs.
 *
 * The game's own library is compiled on the player's PC from sources with the right numbers in them. There, and in the tests,
 * EA(x) is x. */
#ifndef PS3EMU_PS3_EDITION_H
#define PS3EMU_PS3_EDITION_H
#include <stdint.h>
#ifdef PS3_EDITION_TABLE
#include "title_addresses.h"            /* tools/rebuild.py writes it: enum { ea_0x0010DBE8, ..., PS3_EA_COUNT }, PS3_EA_LIST(X) */
#ifdef __cplusplus
extern "C" {
#endif
extern uint32_t ps3_ea[];               /* filled before anything of C++ is set up */
int ps3_edition_has(const char* part);  /* 0: this edition is so different there that the part is left out (tools/edition.py, PARTS) */
#ifdef __cplusplus
}
#endif
#define EA(a) (ps3_ea[ea_##a])
#else
#define EA(a) (a)
#define ps3_edition_has(part) 1
#endif
#endif
