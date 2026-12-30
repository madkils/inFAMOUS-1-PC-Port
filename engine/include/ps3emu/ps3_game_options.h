/*
 * ps3_game_options -- options of the game's own menu that the F2 menu shows too (libs/video/vk_overlay_menu.inc, row_game).
 *
 * They are no settings of the port: the game keeps them in its save, and its own menu shows the same value. The title registers
 * each one with the id of its row; a row nobody registered is not there. get() and set() run on the menu's thread and may not
 * touch the game's memory in a way the game cannot stand at any moment: get() reads one value (-1: no game is loaded, nothing to
 * change yet), set() leaves the wish for the game's own thread.
 *
 * Header-only state, as in ps3_settings.h. Register before the first frame.
 */
#ifndef PS3EMU_PS3_GAME_OPTIONS_H
#define PS3EMU_PS3_GAME_OPTIONS_H

#include "ps3_settings.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char* id;                  /* the row's id in the menu's groups ("subs", "camspeed") */
    const char* label;
    const char* says;
    const char* const* value;        /* the names of its values, 0 .. n - 1 */
    int n, usual;                    /* usual: what the row shows while there is no game to ask */
    int  (*get)(void);
    void (*set)(int value);
} ps3_game_option;

enum { PS3_GAME_OPTIONS_MAX = 8 };
typedef struct { int n; const ps3_game_option* o[PS3_GAME_OPTIONS_MAX]; } ps3_game_options_state;
PS3_SETTINGS_SHARED ps3_game_options_state g_ps3_game_options = { 0 };

/* `o` must outlive the program */
static inline void ps3_game_option_register(const ps3_game_option* o)
{
    const int n = __atomic_load_n(&g_ps3_game_options.n, __ATOMIC_RELAXED);
    if (n >= PS3_GAME_OPTIONS_MAX) return;
    g_ps3_game_options.o[n] = o;
    __atomic_store_n(&g_ps3_game_options.n, n + 1, __ATOMIC_RELEASE);
}
static inline const ps3_game_option* ps3_game_option_find(const char* id)
{
    const int n = __atomic_load_n(&g_ps3_game_options.n, __ATOMIC_ACQUIRE);
    for (int i = 0; i < n; i++) if (!strcmp(g_ps3_game_options.o[i]->id, id)) return g_ps3_game_options.o[i];
    return 0;
}

#ifdef __cplusplus
}
#endif

#endif
