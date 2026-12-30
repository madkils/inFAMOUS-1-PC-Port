/* ps3_cohlines -- which 128-byte lines send the game's stores the long way (spu_coherency.c: a lock, a full fence, a walk over everybody who
 * may hold a reservation), who stores there, and does anybody still reserve them?
 * PS3_COH_LINES=1 (off by default): "[coh-lines]" lines in the log every 30 s (that time alone) and at the end (the whole run). The same
 * switch counts who asks for the time on the main thread. tools/coh_lines.py puts names to the addresses.
 * Off: a load and a branch, only on the long way itself and where a line is reserved; the short way of a store has nothing of it.
 * engine/runtime/diag/ps3_cohlines.c */
#ifndef PS3EMU_PS3_COHLINES_H
#define PS3EMU_PS3_COHLINES_H

#include <stdint.h>

enum { PS3_COH_STORE, PS3_COH_SWAP, PS3_COH_OTHER };                       /* a plain store of the game's; a store-conditional; the SPU side or its PC code */
enum { PS3_COH_BY_SPU, PS3_COH_BY_LWARX, PS3_COH_BY_PC };                  /* who reserves: a translated SPU program, the game's lwarx, PC code that only marks */

typedef struct {
    /* The next long way of this thread was asked for at `ra`. A name that is there already stays (the outermost place wins). */
    void (*from)(const void* ra, int kind);
    /* the same with a clock around it: open, the store, close. same = the bytes that are there already are stored again */
    void (*open)(const void* ra, int same);
    void (*close)(void);
    /* spu_coherency.c: `ea` was stored; so many SPUs / other threads held a reservation on its line, which this store takes away; woke: some
     * thread of the game sleeps until a line changes */
    void (*note)(uint32_t ea, int kind, const void* ra, unsigned held_spu, unsigned held_ppu, int woke);
    /* spu_coherency.c: the line is reserved. place, of an SPU: the program (its number << 18 | address in the local store) */
    void (*reserved)(uint32_t ea, int by, uint32_t place, const void* ra);
} ps3_coh_lines_calls;

#ifdef __cplusplus
extern "C" {
#endif
extern const ps3_coh_lines_calls* g_ps3_coh_lines;                         /* spu_coherency.c; NULL = off; set before the game starts */
void ps3_coh_lines_begin(void);                                            /* on the game's main thread */
#ifdef __cplusplus
}
#endif

#define PS3_COH_LINES_ON() __builtin_expect(g_ps3_coh_lines != 0, 0)

#endif
