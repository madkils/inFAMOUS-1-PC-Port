/* pc_film_seen.h -- PS3_PC_TV_UNSEEN: is a film that plays on a television of the city being drawn at all?
 *
 * The game decodes the film of its televisions whether one is in view or not. Three sides meet here:
 *   the film manager's step (main thread, libs/game/inf1_film_unseen.c) says where the films' pictures lie and how many were decoded;
 *   the draw engine (draw thread, rsx_film_seen.inc) says when something was drawn with one of these pictures;
 *   here the two are put together: was a decoded picture drawn within the next half second, and how often did a film come back
 *   into view after it had not been drawn for longer than that.
 * The switch: 0 = nothing of all this; 2 = only counted, in the log as "[tv]"; 1 = a film without sound of its own that is not
 * drawn is held with the game's own pause, and goes on with the next step after it was drawn again.
 * PS3_PC_FILM_MASK uses the first half of it with the switch at 0: which draws have a film's picture, for the temporal methods' mask.
 * Times are microseconds of one clock, handed in. */
#ifndef PC_FILM_SEEN_H
#define PC_FILM_SEEN_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
struct ppu_context;
enum { PC_FILM_TV, PC_FILM_THIRD, PC_FILM_FULL, PC_FILM_SETS,     /* the game has three sets of buffers for films: televisions, one more kind, full screens */
       PC_FILM_PLANES = 6, PC_FILM_WINDOW_US = 500000 };

int  pc_film_seen_mode(void);                                      /* PS3_PC_TV_UNSEEN, read once */
/* main thread */
void pc_film_planes(unsigned set, const uint32_t ea[PC_FILM_PLANES], const uint32_t bytes[PC_FILM_PLANES]);
void pc_film_decoded(unsigned set, uint32_t pictures, uint64_t now);
void pc_film_step(uint64_t now);                                   /* once a picture: decides about the decoded pictures, writes the log now and then */
int  pc_film_in_view(unsigned set, uint64_t now);                  /* drawn within the last half second */
uint64_t pc_film_last_drawn(unsigned set);                         /* 0 = never */
void pc_film_held(int change);                                     /* a film was held (1) or let go (-1) */
/* draw thread */
uint32_t pc_film_planes_gen(void);                                 /* another number = the places are others; 0 = none yet */
int  pc_film_set_at(uint64_t ea);                                  /* the set whose picture lies there, -1 = none */
void pc_film_drawn(uint32_t sets, uint64_t now);                   /* bit s: a draw used a picture of set s */
void pc_film_looked_up(uint32_t sets);                             /* asked for in the texture cache in a frame that did not draw it */
/* the draw engine calls this once it marks its draws; from then on the film manager's step is listened to */
void pc_film_seen_ready(void);

struct pc_film_count { uint64_t decoded, drawn, unseen, back, away_most, looked, holds; };
void pc_film_count_get(unsigned set, struct pc_film_count* out);
#ifdef __cplusplus
}
#endif
#endif
