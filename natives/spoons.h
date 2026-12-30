/* spoons.h -- PS3_PC_SPOONS: which of the game's caps and portions, made for a PS3's memory and time, are bigger here (docs/SPOONS.md).
 *
 *   PS3_PC_SPOONS=<words, ',' between>   only these; 1 or not set = all of them, 0 = the PS3's numbers everywhere
 *
 * Every place asks for its own word once, at the start. For C and C++, for jobs, main-thread functions and the port. */
#ifndef NATIVES_SPOONS_H
#define NATIVES_SPOONS_H
#include <stdlib.h>
#include <string.h>

static inline int spoons_word(const char* name)
{
    const char* p = getenv("PS3_PC_SPOONS");
    const size_t n = strlen(name);
    if (!p || !*p || (p[0] == '1' && !p[1])) return 1;
    for (;;) {
        size_t k = 0;
        while (p[k] && p[k] != ',') k++;
        if (k == n && !memcmp(p, name, n)) return 1;
        if (!p[k]) return 0;
        p += k + 1;
    }
}
#endif
