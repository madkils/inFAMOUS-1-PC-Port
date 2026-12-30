/* small_jobs.h -- small jobs that the thread which would hand them over does itself, at once.
 *
 * The game makes a job of every block of particles, sparks or arcs, every frame: a hundred to three hundred of them, most with a
 * handful of particles. As PC code such a job takes less time than handing it over (a list of its inputs, its commands, an entry in the
 * queue, a thread to be woken, and all of that read again by another processor whose cache has none of it). So job_submit
 * (natives/main/job_submit.cpp) does a small one on the spot, with the job's own code and from the same description of its inputs.
 * To the game it is a job that was done very quickly: what it is given to wait for says so.
 *
 *   small_job_wanted   is this a kind of job that can be done at once? (the switches)
 *   small_job_do       does it: 1 = done, everything written; 0 = nothing written, hand it over: it is too large, or not what this code
 *                      knows
 *
 * PS3_PC_SMALL_JOBS=0: every job is handed over; =<n>: how much work is still small (SMALL_JOB_LIMIT; about 20 processor cycles each,
 * a particle or a twentieth of an arc).
 */
#ifndef NATIVES_SPU_SMALL_JOBS_H
#define NATIVES_SPU_SMALL_JOBS_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* the game's numbers for these kinds of jobs */
enum { SMALL_JOB_PARTICLES = 0, SMALL_JOB_SPARKS = 3, SMALL_JOB_ARCS = 4, SMALL_JOB_KINDS = 5 };
enum { SMALL_JOB_LIMIT = 160 };

/* What a job's file says about itself. Its input begins with `settings` bytes in several pieces, the last of which begins at `state`: that
 * one is written back. work: how much there is to do, by that piece. */
struct wws_njob;
typedef struct small_job {
    int (*run)(struct wws_njob* nj);
    uint32_t settings, state;
    uint32_t (*work)(const uint8_t* state);
} small_job;
extern const small_job small_job_particles, small_job_sparks, small_job_arcs;

int small_job_wanted(uint32_t kind);
/* entries: `count` times {bytes, address, 1 = the job reads it, 2 = it writes it}, three words of the game's memory each.
 * params: the 32 bytes that tell the job where its results go. always: however large it is (the queue is full) */
int small_job_do(uint32_t kind, const uint8_t* entries, uint32_t count, const uint8_t params[32], int always);

#ifdef __cplusplus
}
#endif
#endif
