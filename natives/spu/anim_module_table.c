/* anim_module_table.c -- the animation job's loaded modules that are PC code, by the address the game knows them by
 * (anim_module.h). Filled before main() by the modules' own files, read-only afterwards. */
#include <stdint.h>
#include <string.h>

#include "anim_module.h"

#define ROOM 32

static struct { uint32_t at; anim_module_fn fn; const char* name; } s_table[ROOM];
static uint32_t s_n;

void anim_module_register(uint32_t at, const char* name, anim_module_fn fn)
{
    if (s_n < ROOM) { s_table[s_n].at = at; s_table[s_n].fn = fn; s_table[s_n].name = name; s_n++; }
}
anim_module_fn anim_module_find(uint32_t at)
{
    for (uint32_t i = 0; i < s_n; i++) if (s_table[i].at == at) return s_table[i].fn;
    return 0;
}
