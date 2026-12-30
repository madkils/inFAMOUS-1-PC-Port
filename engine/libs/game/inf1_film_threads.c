/* inf1_film_threads.c -- PS3_PC_FILM_CALLS: the threads of the films are only called when there is a film for them.
 *
 * The game has a thread that loads films ("SP Movie Loader") and one that plays them ("SP Movie Player"): full screens, but also the
 * televisions of the city. Both sleep on a condition of the film manager, and the main thread signals both in every picture
 * (func_00187F88, with the manager's mutex held), film or not. A thread that is called takes the mutex, looks through the manager's
 * lists, finds nothing, takes the mutex again and sleeps. On four busy cores that is dear for the main thread: its unlock hands the
 * mutex to the first of the two, and until that one gets a core and is through, the main thread's next lock in the same step waits for it.
 *
 * Here the main thread looks at the same lists itself (it has the mutex, a dozen reads), and leaves the signal out if the thread would
 * find nothing. As these signals come in every picture, a film that is asked for after them is seen one picture later at most. The
 * signals of a shutdown, which these threads need to end, come from other places and are not touched.
 *
 * What the two look for:
 *   the manager:  +0x3B films may start, +0x50 its lists: {first, last} for each state a film can be in
 *   a film:       +0x14 the next in the list, +0x2C wants to play, +0x54 an error or "stop"
 *   the loader (func_00187550): in the lists of states A and B a film with +0x54; the first of state 3 if films may start; any
 *                 film in the lists of states C and D. A to D stand in a table of the game's.
 *   the player (func_00186418 with func_00185698): in the list of state 1 a film that wants to play.
 * PS3_PC_FILM_CALLS=0: every signal as in the game. 2: signals as in the game, but counts what would be left out ("[films]", at the end). */
#include "../../include/ps3emu/ps3_edition.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "../../runtime/ppu/ppu_context.h"

extern uint8_t* vm_base;
int inf1_film_threads_idle(const ppu_context* c);
/* PS3_PC_TV_UNSEEN (inf1_film_unseen.c): called in the manager's step while its mutex is held; the renderer sets it. NULL = off */
void (*g_inf1_film_step)(ppu_context* c, uint32_t manager);

#define CALL_LOADER  EA(0x00188090)
#define CALL_PLAYER  EA(0x0018809C)         /* where the two signals of a picture come back to */
enum {
    LOADER = 0x80, PLAYER = 0x90,                                /* the threads' objects in the manager; each begins with the manager's address */
    MAY_START = 0x3B, LISTS = 0x50, STATES = 5,
    NEXT = 0x14, WANTS_TO_PLAY = 0x2C, STOPS = 0x54,
    MOST = 256                                                   /* films in a list: more is not believed */
};
static int s_mode = -1;
static uint64_t s_calls[2], s_needless[2], s_strange;

static inline uint32_t load(uint32_t ea) { return __builtin_bswap32(__atomic_load_n((const uint32_t*)(vm_base + ea), __ATOMIC_RELAXED)); }
static inline uint32_t first_in(uint32_t manager, uint32_t state) { return state < STATES ? load(manager + LISTS + 8 * state) : 1u; }   /* 1 = cannot be: signal */

/* 1 = no film of the list has the field set */
static int none(uint32_t film, uint32_t field, int byte)
{
    for (int n = 0; film; film = load(film + NEXT)) {
        if (++n > MOST || film < 0x10000u) return 0;
        if (byte ? vm_base[film + field] != 0 : load(film + field) != 0) return 0;
    }
    return 1;
}
static int loader_idle(uint32_t manager, uint32_t toc)
{
    const uint32_t table = load(load(toc - (EA(0x0078BFC0) - EA(0x00784264))) - (EA(0x0076DBC4) - EA(0x00765C94))) + 768;
    if (!none(first_in(manager, load(table)), STOPS, 0) || !none(first_in(manager, load(table + 4)), STOPS, 0)) return 0;
    if (vm_base[manager + MAY_START] && first_in(manager, 3)) return 0;
    return !first_in(manager, load(table + 8)) && !first_in(manager, load(table + 12));
}

static void say(void)
{
    if (s_strange) fprintf(stderr, "[films] %llu signals of the film manager's step were not understood and sent as in the game\n", (unsigned long long)s_strange);
    if (s_calls[0]) fprintf(stderr, "[films] the main thread had %llu signals for the loading thread, %llu of them for nothing; %llu for the playing thread, %llu for nothing (PS3_PC_FILM_CALLS)\n",
                            (unsigned long long)s_calls[0], (unsigned long long)s_needless[0], (unsigned long long)s_calls[1], (unsigned long long)s_needless[1]);
}

/* Asked at every signal that would wake somebody, with the mutex held. 1 = leave it out */
int inf1_film_threads_idle(const ppu_context* c)
{
    static int there = -1;
    if (there < 0) there = ps3_edition_has("film-threads");
    if (!there) return 0;
    const uint32_t from = (uint32_t)c->lr;
    if (from != CALL_LOADER && from != CALL_PLAYER) return 0;
    void (*const step)(ppu_context*, uint32_t) = __atomic_load_n(&g_inf1_film_step, __ATOMIC_ACQUIRE);
    if (step) {
        const uint32_t m = (uint32_t)c->gpr[24];
        if (m >= 0x10000u && load(m + LOADER) == m && load(m + PLAYER) == m) step((ppu_context*)c, m);
    }
    if (s_mode < 0) {
        const char* const e = getenv("PS3_PC_FILM_CALLS");
        s_mode = e && *e ? atoi(e) : 0;       /* off until films, skipped films and televisions have been played with it */
        if (s_mode) atexit(say);
    }
    if (!s_mode) return 0;
    const int player = from == CALL_PLAYER;
    const uint32_t manager = (uint32_t)c->gpr[24];
    if (manager < 0x10000u || load(manager + LOADER) != manager || load(manager + PLAYER) != manager) {   /* not the code this was written for */
        s_strange++;
        return 0;
    }
    const int idle = player ? none(first_in(manager, 1), WANTS_TO_PLAY, 1) : loader_idle(manager, (uint32_t)c->gpr[2]);
    s_calls[player]++;
    s_needless[player] += (uint64_t)idle;
    return idle && s_mode == 1;
}
