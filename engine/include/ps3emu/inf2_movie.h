/*
 * inf2_movie.h -- where a title keeps the requests of its movies, for the skip by a held button (engine/libs/game/inf2_movie_skip.c).
 * inFAMOUS 2's places are the default; the first inFAMOUS has the same streaming manager with other offsets and gives its own.
 */
#ifndef PS3EMU_INF2_MOVIE_H
#define PS3EMU_INF2_MOVIE_H
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    unsigned mgr_ptr[2];      /* two guest words that hold the address of the streaming manager */
    unsigned arr, cnt;        /* in the manager: its requests (an array of pointers) and their number */
    unsigned state;           /* in a request: 0..5, over 4 = finished */
    unsigned bink;            /* its Bink handle, 0 = not open (HBINK: width +0, height +4, frames +8, frame number +12) */
    unsigned error;           /* 0, or why it ends early; the game's own cancel writes -132 here if it was 0 */
} inf2_movie_at;
void inf2_movie_install_at(const inf2_movie_at* at);   /* once, before the game runs; NULL: inFAMOUS 2's */
#ifdef __cplusplus
}
#endif
#endif
