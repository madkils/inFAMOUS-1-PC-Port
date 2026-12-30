/* mover_lines.h -- which lines of the scene's list of things that can move were written: marks instead of comparing all of them.
 *
 * The still shadow maps (libs/game/inf1_shadowstill.c) want to know, once a picture, who of them has another place. They used to hold
 * the whole list, 9 KB for every 128 things, against a copy. Whoever writes a line says so here instead: the PC code that lets a
 * thing follow its joint (natives/main/object_updates.cpp) and the hooks of the game's own three functions that write one.
 *
 * A writer marks AFTER it has written, the reader takes the mark away BEFORE it reads: a line written meanwhile is looked at again in
 * the next picture, none is missed. `all` says that lines came or went: everything has to be compared, as ever. */
#ifndef PS3EMU_MOVER_LINES_H
#define PS3EMU_MOVER_LINES_H

#include <stdint.h>

enum { MOVER_LINES = 16384, MOVER_WORDS = MOVER_LINES / 32 };

typedef struct mover_lines {
    uint32_t on;                                        /* somebody reads the marks */
    uint32_t all;
    uint32_t bit[MOVER_WORDS];
} mover_lines;

static inline void mover_lines_all(mover_lines* m) { __atomic_store_n(&m->all, 1u, __ATOMIC_RELEASE); }
/* this line may have another matrix now */
static inline void mover_lines_mark(mover_lines* m, uint32_t line)
{
    if (line >= MOVER_LINES) { mover_lines_all(m); return; }
    uint32_t* const w = &m->bit[line / 32u];
    const uint32_t b = 1u << (line % 32u);
    /* (no look first whether it is set already: that could pass by the write of the line, and the reader takes the mark away meanwhile) */
    __atomic_fetch_or(w, b, __ATOMIC_SEQ_CST);
}
/* the reader's: lines came or went since the last time? */
static inline int mover_lines_take_all(mover_lines* m) { return __atomic_load_n(&m->all, __ATOMIC_RELAXED) && __atomic_exchange_n(&m->all, 0u, __ATOMIC_SEQ_CST); }
/* the marks of 32 lines, and away with them */
static inline uint32_t mover_lines_take(mover_lines* m, uint32_t word)
{
    return __atomic_load_n(&m->bit[word], __ATOMIC_RELAXED) ? __atomic_exchange_n(&m->bit[word], 0u, __ATOMIC_SEQ_CST) : 0u;
}
#endif
