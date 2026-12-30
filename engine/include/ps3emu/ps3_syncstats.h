/* ps3_syncstats -- which locks and signals of the console's library does the game use, who, how often, and whom does it wake?
 * PS3_SYNC_STATS=1 (off by default): "[sync]" lines in the log every 30 s and at the end, a row for each object and place in the game.
 * Off: a load and a branch at each place. On: two reads of the clock and a few additions. engine/runtime/diag/ps3_syncstats.c */
#ifndef PS3EMU_PS3_SYNCSTATS_H
#define PS3EMU_PS3_SYNCSTATS_H

#include <stdint.h>

/* what: a number of a system call, or one of these (light mutexes and signals that never reached the system) */
enum { PS3_SYNC_LOCK = 1000, PS3_SYNC_SIGNAL, PS3_SYNC_SIGNAL_ALL, PS3_SYNC_NEEDLESS };

#ifdef __cplusplus
extern "C" {
#endif
extern int g_ps3_sync_on;                               /* set before the game starts */
void ps3_sync_begin(void);
uint64_t ps3_sync_clock(void);
/* thread `tid` of the game did `what` to `object`, from the place `lr`. from: ps3_sync_clock() before it, 0 = not timed.
 * waited: it was not to be had at once */
void ps3_sync_note(uint32_t what, uint32_t object, uint32_t lr, uint32_t tid, uint64_t from, int waited);
void ps3_sync_woke(uint32_t tid);                       /* inside such a call: it lets thread `tid` go on */
#ifdef __cplusplus
}
#endif

#define PS3_SYNC_ON() __builtin_expect(g_ps3_sync_on, 0)

#endif
