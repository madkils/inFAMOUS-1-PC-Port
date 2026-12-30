/* jobmod_68fb7b34a4d0.c -- the sound's output, a job of the sound's own SPURS instance (module base 0x4000).
 *
 * WHAT THE JOB DOES
 * Once a block: the master buss (a channel after the other) becomes frames of eight channels in the order of the audio port and
 * goes into the ring the port plays from. If the game asks for it, the channels are also stored as they are ("capture"). Then the
 * buss is cleared for the next block.
 *
 * TWO WAYS
 * The whole job on the game's memory (this file, with sound_job.h). It hands back: a list of loudspeakers that is not for eight
 * channels, a kind of output that does not exist, a block that is not as long as the port's.
 * Then, or with this job in PS3_PC_JOBS_OFF, the translated job runs; its lookup in the module's cache is in sound_cache.c.
 *
 * NUMBERS
 * Samples only change their place: every bit is the original's.
 */
#include "sound_job.h"

enum {
    IMAGE = 32544,                  /* the module's bytes from 0x4000 on */
    LANES = 8, FRAME_BYTES = 4 * LANES,
    FORMAT = 13,                    /* the loudspeakers' record for eight channels */
    P_CAPTURE = 4, P_OUTPUT = 0x14, S_CAPTURE = 0, S_OUTPUT = 0x10
};
/* the port's order of the lanes in the record */
static const uint8_t k_port_order[LANES] = { 1, 6, 0, 7, 2, 5, 3, 4 };

typedef struct output_t {           /* written when the job is done */
    uint32_t capture;               /* where the channels go as they are, 0 = nowhere */
    uint32_t to, first, start;      /* where the frames go, how many bytes there, where the rest of them goes */
    uint8_t  frames[SJ_FRAMES * FRAME_BYTES] ALIGNED;
} output_t;

/* one of the four addresses the game has sent with the job */
static uint32_t place_of(const sj_job* j, uint32_t which)
{
    const wws_nbuf* const b = &j->nj->buf[4];
    const uint8_t* const p = which < 4 && b->ea && !b->list && b->size >= 0x1C ? j->nj->read(j->nj, b->ea, 0x1C) : NULL;
    return p ? g32(p + 0xC + 4 * which) : 0;
}

static int run_output(sj_job* j)
{
    static const uint8_t silence[4 * SJ_FRAMES] ALIGNED;
    sj_voice* const v = &j->v[0];
    output_t* const o = j->own;
    if (j->n != 1) return sj_no(j->nj, SJ_NO_VOICES, j->n, 1);
    if (!sj_rests(v)) {
        const uint8_t* const capture = sj_changed(v, 0x1FCE9, P_CAPTURE), * const output = sj_changed(v, 0x1013513, P_OUTPUT);
        if (capture) {
            sj_whole(v, 0x1FCE9, 1, capture, 2, 3);
            sj_whole(v, 0x1FCE9, 2, capture, 2, 8);
            if (!(v->status & SJ_BAD)) memcpy(v->S + S_CAPTURE, capture, 12);
        }
        if (output) {
            sj_whole(v, 0x1013513, 0, output, 0, 1);
            sj_whole(v, 0x1013513, 3, output, 2, 8);
            if (!(v->status & SJ_BAD)) memcpy(v->S + S_OUTPUT, output, 16);
        }
    }
    o->capture = o->to = 0;
    if (!sj_settle(j)) return 1;

    const sj_port* const in = &v->port[0];
    const uint8_t* const capture = v->S + S_CAPTURE, * const output = v->S + S_OUTPUT;
    const uint32_t bytes = FRAME_BYTES * j->frames, shift = g32(j->buss + 0x20);
    if (!in->channels || g32(capture + 4) - 2 > 1 || shift > 16 || 8u << shift != bytes || (j->frames > 256 && j->frames != 512)) return sj_no(j->nj, SJ_NO_BLOCK, j->frames, shift);
    if (g32(capture) & 1u && !(o->capture = place_of(j, g32(capture + 4)))) return sj_no(j->nj, SJ_NO_INPUT, j->nj->buf[4].ea, g32(capture + 4));
    const uint32_t to = place_of(j, g32(output)), start = g32(output + 4), left = start + g32(output + 8) - to;
    if (!to || ((to | start | left) & 15u) || (left < bytes && !start)) return sj_no(j->nj, SJ_NO_PLACE, to, left);
    o->to = to; o->start = start; o->first = left < bytes ? left : bytes;

    const uint8_t* const format = j->speakers + 1952 + 32 * FORMAT, * from[LANES];
    if (g32(format) != LANES) return sj_no(j->nj, SJ_NO_TABLE, g32(format), LANES);
    for (uint32_t i = 0; i < LANES; i++) {
        const uint32_t channel = format[16 + k_port_order[i]];
        if (channel >= 8) return sj_no(j->nj, SJ_NO_TABLE, i, channel);
        from[i] = in->to[channel] ? in->to[channel]->from : silence;
    }
    for (uint32_t half = 0; half < LANES; half += 4)
        for (uint32_t i = 0; i < j->frames; i += 4) {
            vf x[4];
            for (uint32_t k = 0; k < 4; k++) x[k] = _mm_loadu_ps((const float*)(const void*)(from[half + k] + 4 * i));
            turn_4(x);
            for (uint32_t k = 0; k < 4; k++) _mm_storeu_ps((float*)(void*)(o->frames + FRAME_BYTES * (i + k) + 4 * half), x[k]);
        }
    return 1;
}
static void close_output(sj_job* j)
{
    const output_t* const o = j->own;
    wws_njob* const nj = j->nj;
    if (o->capture)
        for (uint32_t k = 0; k < 8; k++) {
            const sj_bin* const b = j->v[0].port[0].to[k];
            if (b) nj->put(nj, o->capture + k * g32(j->buss), b->from, 4 * j->frames, NULL);
        }
    if (!o->to) return;
    const uint32_t bytes = FRAME_BYTES * j->frames;
    if (o->first) nj->put(nj, o->to, o->frames, o->first, NULL);
    if (o->first < bytes) nj->put(nj, o->start, o->frames + o->first, bytes - o->first, NULL);
}

static const uint8_t k_whole[0x1000];       /* the states: whole numbers */
static const sj_plugin k_output = { 0xB180, 0x4240, 0x41C8, run_output, k_whole, 0, 0, close_output, 1 };
static int run(wws_njob* nj)
{
    static const sj_plugin* const plugins[] = { &k_output };
    output_t own;
    return sj_run(nj, plugins, 1, IMAGE, &own);
}

SOUND_JOB(jobmod_68fb7b34a4d0_e80, "sound output", run)
