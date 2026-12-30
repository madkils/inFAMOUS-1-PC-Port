/* njob.h -- a whole SPU job as PC code on the game's memory.
 *
 *     static int run(wws_njob* nj);
 *     SPU_NJOB(jobmod_50f371dc382d_e3d90, "scene walk", run, 0, 0)
 *
 * The job manager hands over the job's descriptor, decoded: nj->buf[set] says where in main memory each input lies and nj->params
 * holds the parameters. run() reads there, computes, and writes the results where the game reads them, through nj->put,
 * nj->atomic_add and nj->line_update (engine/libs/spurs/wws_njob.h says what each does). There is no local store, no copying in and out and
 * no register file. It returns 1 when the job is done; 0 = it met something it does not know and has written nothing: the older way
 * (native.h's functions inside the translated job) runs then.
 *
 * list_sets: bit s = buffer set s is a DMA list. flags: WWS_NMOD_ANY_ORDER when the results are written in an order of its own,
 * WWS_NMOD_ANY_SPLIT when they are also cut otherwise (one large nj->put for many small ones): the replay then compares what is in
 * memory after the job.
 *
 * What it computes need not be the same bits as on the PS3. Whole numbers, addresses, counts and lists the
 * game reads again are the same; positions, colours and sound stay within the limits the file names at its top. The replay and the
 * check in the running game take the limits from here, as fields after the flags:
 *
 *     SPU_NJOB(jobmod_50f371dc382d_e3d90, "scene walk", run, 0, WWS_NMOD_MARKED, .rel = 2e-5f, .abs = 1e-4f)
 *
 * A float may be off by rel * its size or by abs, whichever is more; without limits every bit counts. With WWS_NMOD_MARKED only the
 * words that nj->put's last argument marks with WWS_DC_FLOAT are floats. That is the safe way: without it a word counts as one when
 * it looks like one, and some addresses do.
 *
 * nj->put takes any address and any length (nothing has to be cut into 16 KB or be 16-aligned). When run() is called, the processor
 * rounds to nearest and takes numbers too small for a normal float as 0; what run() changes there is undone after it.
 *
 * Switches: PS3_PC_JOBS, PS3_PC_JOBS_OFF, PS3_PC_JOBS_VERIFY (wws_njob.h).
 */
#ifndef NATIVES_SPU_NJOB_H
#define NATIVES_SPU_NJOB_H

#include "native.h"
#include "../../engine/libs/spurs/wws_njob.h"

#define SPU_NJOB(module_, name_, run_, list_sets_, flags_, ...)                                                       \
    static const wws_nmod NATIVE_CAT(njob_, module_) = { .module = NATIVE_IMAGE_##module_, .name = (name_), .run = (run_), \
                                                          .list_sets = (list_sets_), .flags = (flags_), .image = #module_, __VA_ARGS__ }; \
    __attribute__((constructor)) static void NATIVE_CAT(njob_register_, module_)(void)                                \
    { wws_njob_register(NATIVE_IMAGE_##module_, &NATIVE_CAT(njob_, module_)); }

#endif
