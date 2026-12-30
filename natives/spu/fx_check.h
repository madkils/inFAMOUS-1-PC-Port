/* fx_check.h -- what the effects' jobs do only while they are compared with the translated ones: in the replay of recordings and
 * under PS3_PC_JOBS_VERIFY (njob.h). The game runs none of it.
 *
 *   fx_marks, fx_mark*   how each byte that a job sends is to be compared (WWS_DC_*, wws_njob.h): floats within the module's limits,
 *                        half floats and colours by one last place, what rests on random numbers not at all, all else bit for bit
 *   FX_RANDOM, FX_CLOSE  results that cannot be compared: how many there are rests on random numbers, or on the last digit of a sum
 *                        (a particle at the very edge of the view). The job is declined then, in the check only, and shows in the
 *                        statistics under that name. FX_CLOSE is found by computing the job again with its numbers moved a little.
 *   fx_ps3_wanted        the translated job runs for the comparison: this folder's functions inside of it have to decline, too
 */
#ifndef NATIVES_SPU_FX_CHECK_H
#define NATIVES_SPU_FX_CHECK_H

#include "fx_pc.h"

enum { FX_EXACT = 0, FX_NOBODY = 1, FX_HALF = WWS_DC_HALF, FX_FLOAT = WWS_DC_FLOAT, FX_NEAR = WWS_DC_NEAR };

static inline int fx_is_checked(const wws_njob* nj) { return !nj->job || nj->capture; }

/* run() says at its beginning whether the translated job comes next, on the same thread; that one's first function asks */
static FX_TLS int fx_ps3_is_next;
static inline void fx_run_begins(const wws_njob* nj) { fx_ps3_is_next = nj->capture; }
static inline int fx_ps3_wanted(void)
{
    const int wanted = fx_ps3_is_next;
    fx_ps3_is_next = 0;
    return wanted;
}

/* Marks for an output of `size` bytes, all FX_EXACT; good until the next call. NULL = nobody compares: nj->put takes that. */
FX_COLD uint8_t* fx_marks_made(uint32_t size)
{
    static FX_TLS uint8_t* marks;
    static FX_TLS uint32_t room;
    if (size > room) {
        free(marks);
        marks = (uint8_t*)malloc(size);
        room = marks ? size : 0;
    }
    if (marks) memset(marks, FX_EXACT, size);
    return marks;
}
static inline uint8_t* fx_marks(const wws_njob* nj, uint32_t size) { return __builtin_expect(fx_is_checked(nj), 0) ? fx_marks_made(size) : NULL; }

/* `n` records of `record` bytes, each with the same fields */
typedef struct { uint16_t at, size; uint8_t as; } fx_field;
/* a float that is only right to about 1 in 200: its upper half as a number, one more or less */
#define FX_ROUGH_FIELD(at) { (at), 2, FX_HALF }, { (at) + 2, 2, FX_NOBODY }
#define FX_MARK_RECORDS(marks, n, record, fields) fx_mark_records(marks, n, record, fields, sizeof(fields) / sizeof(fields)[0])
FX_COLD void fx_mark_records(uint8_t* marks, uint32_t n, uint32_t record, const fx_field* f, uint32_t fields)
{
    for (; n; n--, marks += record)
        for (uint32_t i = 0; i < fields; i++) memset(marks + f[i].at, f[i].as, f[i].size);
}
/* `n` half floats at `p`, whose values may be off by `off`: compared if that is no more than their last place */
FX_COLD void fx_mark_halves(uint8_t* marks, const uint8_t* p, uint32_t n, float off)
{
    for (; n; n--, p += 2, marks += 2) {
        const uint32_t exponent = p[0] >> 2 & 31u;
        const float last_place = fx_float((exponent + 102u) << 23);     /* 2^(exponent - 15 - 10) */
        marks[0] = marks[1] = last_place >= off ? FX_HALF : FX_NOBODY;
    }
}
/* the greatest of n half floats, without its sign: how far off a part of a vector may be hangs on the vector's length */
FX_COLD float fx_greatest_half(const uint8_t* p, uint32_t n)
{
    float most = 0.0f;
    for (; n; n--, p += 2) {
        const float v = __builtin_fabsf(fx_from_half(fx_u16(p)));
        most = v > most ? v : most;
    }
    return most;
}
/* A number that jumps from one end of its range to the other (an angle, a place in a texture): not compared next to the ends. */
static inline int fx_is_near(float v, float end, float off) { return !(__builtin_fabsf(__builtin_fabsf(v) - end) > off); }

/* Are two results the same but for what their marks and limits allow? */
FX_COLD int fx_is_same(const uint8_t* a, const uint8_t* b, uint32_t size, const uint8_t* marks, float rel, float abs)
{
    const wws_nmod limits = { .flags = WWS_NMOD_MARKED, .rel = rel, .abs = abs };
    wws_ndiff d = { 0, 0, 0 };
    return wws_njob_differ(&limits, a, b, size, marks, &d) == size;
}

/* the view a little wider (by > 0) or narrower: what is drawn in both cases is not at its very edge */
FX_COLD void fx_widen_view(uint8_t* view, float by)
{
    for (uint32_t i = 0; i < 4; i++) {
        uint8_t* const p = view + FX_VIEW_PLANES + 16 * i + 12;
        fx_putf(p, fx_f32(p) - by);
    }
}
/* n floats, each moved by one last digit up or down, or left */
FX_COLD void fx_jitter(uint8_t* p, uint32_t n, uint32_t* seed)
{
    for (; n; n--, p += 4) {
        *seed = *seed * 1664525u + 1013904223u;
        if (fx_f32(p) != 0.0f) fx_put32(p, fx_u32(p) + (*seed >> 16) % 3u - 1u);
    }
}
#endif
