/* sound_job.h -- what the sound's jobs have in common as PC code on the game's memory (njob.h): jobmod_42f77b31ebf2.c (voices),
 * jobmod_44377568bd76.c (MP3 voices), jobmod_542edebc6499.c (groups, reverb, master) and jobmod_68fb7b34a4d0.c (output).
 *
 * A job is one plugin (what is done, a table in the module's image) and up to four voices. A voice has a block of parameters,
 * which the game writes, and a block of states, which the job writes back whole:
 *
 *   parameters  +4 a counter's place << 26, +8 a work area, +0x10 the time it starts with, +0x18 five ports of 8 bytes, the modules' own
 *   states      +0 status, +4 where the block lies in main memory, +0xC seconds played, +0x10 the first error (module, depth, which
 *               value), +0x1C how large the work area is, +0x20 time, +0x28 the ports as the job knows them, the modules' own
 *
 * A port is a buss: format << 16 and the address of its first channel; a channel is 128 or 256 floats. Jobs add to busses, and
 * the one that reads a buss clears it.
 *
 * The order: sj_open (everything is read and nothing written), the plugin's setup and sound, sj_close (everything is written).
 * Until sj_close a job can be handed back to the translated code.
 *
 * THE GAME'S OWN THREADS
 * No word is counted on by both sides, so there is nothing to lock. The parameters are taken as they are at the start, in one go.
 * What a job makes is written first (samples left over, busses), then the states, and a voice's status last, in one store.
 *
 * WHAT IS NOT DONE ANY MORE
 * The SPU copies parameters, states, busses, tables and samples to local store and back, keeps the busses in a cache of its own,
 * and takes up channels nobody adds anything to. Here everything is read where it lies; a buss is added up once in the host's
 * byte order for all voices of the job, and only channels that got something are written.
 *
 * NUMBERS
 * The whole job rounds toward zero as the SPU does. It costs nothing, and what is carried on from call to call (places in the
 * samples, volumes, lengths) stays where the original has it. Without FMA products and sums of samples are rounded one after the
 * other. SOUND_LIMIT is what a float in memory may be off by.
 */
#ifndef NATIVES_SPU_SOUND_JOB_H
#define NATIVES_SPU_SOUND_JOB_H

#include "njob.h"
#include "sound_mix.h"

#define SOUND_LIMIT 3.2e-5f         /* -90 dB of a full scale of 1.0 */

/* njob.h of before the marks for floats */
#ifndef WWS_DC_FLOAT
#define WWS_DC_FLOAT 3
#endif
#ifdef WWS_NMOD_MARKED
#define SOUND_JOB(module, name, run) SPU_NJOB(module, name, run, 1u << 1 | 1u << 2 | 1u << 5, WWS_NMOD_ANY_ORDER | WWS_NMOD_ANY_SPLIT | WWS_NMOD_MARKED, \
                                              .rel = SOUND_LIMIT, .abs = SOUND_LIMIT, .reasons = sj_reasons)
#else
#define SOUND_JOB(module, name, run) SPU_NJOB(module, name, run, 1u << 1 | 1u << 2 | 1u << 5, WWS_NMOD_ANY_ORDER)
#endif

/* why a job is handed back (nj->fallback), and what the log calls it. bad_ea, bad_size: the two numbers that say most about it, mostly the one
 * that is wrong first; bad_op: the line of the source. */
enum { SJ_NO_INPUT = 1, SJ_NO_PLUGIN = 2, SJ_NO_TABLE = 4, SJ_NO_VOICES = 8, SJ_NO_BLOCK = 16, SJ_NO_BUSS = 32, SJ_NO_CHANNELS = 64, SJ_NO_SETTING = 128,
       SJ_NO_PLACE = 256, SJ_NO_ROOM = 512, SJ_NO_STREAM = 1024, SJ_NO_NAME = 2048 };
static const char* const sj_reasons[] = { "an input that is not there", "a plugin or a kind of job it does not know", "a table that is built otherwise",
    "how many voices, or where their states are", "a block's length or its rate", "a buss of another kind, or read and added to", "how many channels",
    "a setting it does not know", "a pitch, a place or a count out of range", "a work area that is laid out otherwise", "an MP3 stream it does not know",
    "something without a name", NULL };
static __attribute__((noinline, cold)) int sj_no_(wws_njob* nj, uint32_t why, uint32_t a, uint32_t b, uint32_t line)
{
    if (!nj->fallback) { nj->bad_ea = a; nj->bad_size = b; nj->bad_op = line; }         /* the first one is the cause */
    nj->fallback |= why;
    return 0;
}
#define sj_no(nj, why, a, b) sj_no_(nj, why, a, b, __LINE__)

/* numbers in the game's memory */
INLINE uint32_t g32(const void* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
INLINE float gf(const void* p) { const uint32_t v = g32(p); float f; memcpy(&f, &v, 4); return f; }
INLINE void p32(void* p, uint32_t v) { v = __builtin_bswap32(v); memcpy(p, &v, 4); }
INLINE void pf(void* p, float f) { uint32_t v; memcpy(&v, &f, 4); p32(p, v); }

enum { SJ_VOICES = 4, SJ_PORTS = 5, SJ_FRAMES = 512, SJ_BINS = 48, SJ_STATE = 0x1800, SJ_PAR = 0x400 };
/* what a voice is told (RunJob's parameters) .. */
enum { SJ_START = 1, SJ_RELEASE = 4, SJ_PAUSE = 8, SJ_RESUME = 0x10, SJ_STOP = 0x20, SJ_MARK = 0x40, SJ_UNMARK = 0x80, SJ_REST = 0x100 };
/* .. and its status */
enum { SJ_ON = 1, SJ_PENDING = 2, SJ_PAUSED = 4, SJ_MARKED = 8, SJ_NO_SOURCE = 0x10, SJ_BAD_VALUE = 0x20, SJ_BAD = 0xE0 };

typedef struct sj_bin {             /* a channel of a buss */
    uint32_t ea;
    int in, touched;                /* read and cleared / added to */
    const uint8_t* from;
    float* at;
} sj_bin;

typedef struct sj_port {
    uint32_t channels;              /* 0 = not connected */
    uint32_t n;                     /* channels without the low one */
    const uint8_t* format;          /* its record: channels, n, mask, index, order */
    const uint8_t* angles;          /* where the loudspeakers are, NULL = nothing to pan */
    sj_bin* to[8];
} sj_port;

typedef struct sj_voice {
    wws_njob* nj;
    const uint8_t* P;               /* the modules' own parameters, in par */
    uint8_t* S;                     /* the modules' own states, in state */
    uint32_t ea;
    uint32_t flags, dirty, status;
    int stopped_early;              /* told to start and to stop at once: nothing is written */
    uint32_t bad, bad_depth, bad_value;
    sj_port port[SJ_PORTS];
    int muted;                      /* what its filters remember was not kept up */
    uint8_t par[SJ_PAR] ALIGNED;    /* the block as it was at the start: the game may write the next values meanwhile */
    uint8_t state[SJ_STATE] ALIGNED;
} sj_voice;

typedef struct sj_job {
    wws_njob* nj;
    const uint8_t* image;           /* the module, as it lies in main memory */
    uint32_t image_size;
    const uint8_t* plugin, * speakers, * buss;
    uint32_t circle;                /* which of the two sets of angles the game has chosen, from the speakers' start */
    int last;                       /* the last voice that is not at rest */
    uint32_t n, frames, all, active, par_size, state_size, par_first, state_first;
    float rate, per_rate, per_frame, seconds;
    int checked;                    /* somebody compares what is written */
    struct { uint32_t at, n; } rough[2];    /* bytes of the modules' states that rounding makes different, and the busses with them: not compared */
    int bad;                        /* something unknown: hand the job back */
    int raw;                        /* a buss that is read stays as it lies: sj_bin.from */
    void* own;                      /* the plugin's */
    uint32_t n_bins;
    sj_bin bin[SJ_BINS];
    sj_voice v[SJ_VOICES];
    float sound[SJ_BINS][SJ_FRAMES + 16] ALIGNED;
} sj_job;

/* a table of the module by its address in local store */
INLINE const uint8_t* sj_table(const sj_job* j, uint32_t ls) { return j->image + (ls - 0x4000u); }
INLINE int sj_rests(const sj_voice* v) { return (v->flags & SJ_REST) != 0; }

/* ------------------------------------------------------------------------------------------------------------------ */
/* Values out of range                                                                                                 */
/* ------------------------------------------------------------------------------------------------------------------ */
static void sj_wrong(sj_voice* v, uint32_t module, uint32_t depth, uint32_t value)
{
    if (v->status & SJ_BAD) return;
    v->bad = module; v->bad_depth = depth; v->bad_value = value;
    v->status |= SJ_BAD_VALUE;
    v->flags |= SJ_STOP;
}
INLINE void sj_range(sj_voice* v, uint32_t module, uint32_t value, float x, float lo, float hi)
{
    if (UNLIKELY(lo > x || x > hi)) sj_wrong(v, module, 0, value);
}
/* the same for whole numbers; p = the module's parameters */
INLINE uint32_t sj_whole(sj_voice* v, uint32_t module, uint32_t value, const uint8_t* p, uint32_t lo, uint32_t hi)
{
    const uint32_t x = g32(p + 4 * value);
    if (UNLIKELY(x < lo || x > hi)) sj_wrong(v, module, 0, value);
    return x;
}
/* a module's parameters if the game has changed them */
INLINE const uint8_t* sj_changed(const sj_voice* v, uint32_t module, uint32_t at) { return v->dirty >> (module >> 24) & 1u ? v->P + at : NULL; }

/* ------------------------------------------------------------------------------------------------------------------ */
/* Busses                                                                                                              */
/* ------------------------------------------------------------------------------------------------------------------ */
static sj_bin* sj_channel(sj_job* j, uint32_t ea, int in)
{
    for (uint32_t i = 0; i < j->n_bins; i++)
        if (j->bin[i].ea == ea) {
            if (in || j->bin[i].in) j->bad = !sj_no(j->nj, SJ_NO_BUSS, ea, i);       /* one reads and clears what another adds to: the order would matter */
            return &j->bin[i];
        }
    const uint8_t* const from = j->nj->read(j->nj, ea, 4 * j->frames);
    if (!from || (ea & 15u) || j->n_bins == SJ_BINS) { j->bad = !sj_no(j->nj, from ? SJ_NO_BUSS : SJ_NO_INPUT, ea, 4 * j->frames); return NULL; }
    sj_bin* const b = &j->bin[j->n_bins];
    b->ea = ea; b->in = in; b->touched = 0; b->from = from; b->at = j->sound[j->n_bins++];
    if (in && !j->raw) for (uint32_t i = 0; i < j->frames; i += N) N_STORE(b->at + i, N_GET(from + 4 * i));
    return b;
}
/* the channel's sum, made empty by the first who adds to it */
INLINE uint8_t* sj_add_to(const sj_job* j, sj_bin* b)
{
    if (!b->touched) { memset(b->at, 0, 4 * j->frames); b->touched = 1; }
    return (uint8_t*)b->at;
}
static void sj_connect(sj_job* j, sj_port* p, uint32_t what, uint32_t ea, int in)
{
    const uint32_t format = what >> 16 & 255u, type = what >> 24, index = format == 255 ? g32(j->speakers) : format;
    if (type || index > 21) { j->bad = !sj_no(j->nj, SJ_NO_BUSS, what, ea); return; }
    p->format = j->speakers + 1952 + 32 * index;
    p->channels = g32(p->format);
    p->n = g32(p->format + 4);
    if (!p->channels || p->channels > 8 || p->n > 8) { j->bad = !sj_no(j->nj, SJ_NO_CHANNELS, what, p->channels); return; }
    p->angles = NULL;
    if (g32(p->format + 12) <= 13 && p->n > 1)
        p->angles = j->speakers + j->circle + 160 * (p->n - 2);
    const uint32_t mask = g32(p->format + 8);
    for (uint32_t k = 0; k < 8; k++) {
        p->to[k] = NULL;
        if (mask >> k & 1u) { p->to[k] = sj_channel(j, ea, in); ea += g32(j->buss); }
    }
}

/* ------------------------------------------------------------------------------------------------------------------ */
/* The voices                                                                                                          */
/* ------------------------------------------------------------------------------------------------------------------ */
/* where block i of a buffer set lies: a list of { size, address } or one block after the other */
INLINE uint32_t sj_block(wws_njob* nj, uint32_t set, uint32_t i, uint32_t size)
{
    const wws_nbuf* const b = &nj->buf[set];
    if (!b->ea) return 0;
    if (!b->list) return (i + 1) * size <= b->size ? b->ea + i * size : 0;
    if (8 * i + 8 > b->size) return 0;
    const uint8_t* const e = nj->read(nj, b->ea + 8 * i, 8);
    return e && (g32(e) & 0x7FFFu) >= size ? g32(e + 4) : 0;
}

/* what the game told voice i -> 0 = handed back */
static int sj_voice_open(sj_job* j, uint32_t i)
{
    sj_voice* const v = &j->v[i];
    const uint8_t* const g = j->plugin;
    const uint32_t par_ea = sj_block(j->nj, 1, i, j->par_size), ea = sj_block(j->nj, 2, i, j->state_size);
    const uint8_t* const state = ea ? j->nj->read(j->nj, ea, j->state_size) : NULL;
    const uint8_t* const par = par_ea ? j->nj->read(j->nj, par_ea, j->par_size) : NULL;
    if (!par || !state) return sj_no(j->nj, SJ_NO_INPUT, par ? ea : par_ea, par ? j->state_size : j->par_size);
    v->nj = j->nj;
    memcpy(v->par, par, j->par_size);
    memcpy(v->state, state, j->state_size);
    v->P = v->par + j->par_first;
    v->S = v->state + j->state_first;
    v->ea = g32(state + 4);
    if (v->ea != ea) return sj_no(j->nj, SJ_NO_VOICES, ea, v->ea);
    v->dirty = g32(j->nj->params + 0x10 + 8 * i);
    v->flags = g32(j->nj->params + 0x14 + 8 * i);
    v->bad = v->bad_depth = 0;
    v->bad_value = ~0u;
    v->stopped_early = v->muted = 0;
    for (uint32_t k = 0; k < SJ_PORTS; k++) v->port[k].channels = 0;

    uint32_t st = g32(state);
    const uint32_t told = v->flags, all = j->all;
    const int stop = (told & SJ_STOP) != 0, release = (told & SJ_RELEASE) != 0, paused = (st & SJ_PAUSED) != 0;
    int start = told & SJ_START;
    const int resume = (told & SJ_RESUME) && paused, pause = (told & SJ_PAUSE) && !paused, waits = (st & SJ_PENDING) && !start;
    if ((!(st & SJ_ON) && !start && !waits) || (!start && paused && !resume && !stop && !release)) {
        v->flags |= SJ_REST;
        v->status = st;
        return 1;
    }
    if (stop) {
        v->flags = SJ_STOP;
        v->dirty = 0;
        st &= ~(uint32_t)SJ_PENDING;
        v->stopped_early = start;
        start = 0;
    }
    /* the parameters are not all there yet while a counter's place is named: 0 = they are, 32 = none of them counts */
    const uint32_t place = g32(v->par + 4) >> 26;
    const uint32_t but = place && place < 32 ? 1u << (place - 1) : 0;
    if (place == 32) v->dirty = 0;
    else if (resume) v->dirty |= all & ~but;
    else if (place) { v->dirty &= ~but; v->flags = 0; }
    if (!stop && (start || waits)) {
        int later = 0;
        if (start) later = (v->dirty & all) != all;
        else {
            st &= ~(uint32_t)SJ_PENDING;
            v->dirty |= all;
            v->flags |= SJ_START;
            start = 1;
            later = place != 0;
        }
        if (later) {
            st |= SJ_PENDING;
            v->flags = (v->flags | SJ_REST) & ~(uint32_t)SJ_START;
            start = 0;
        }
    }
    if (start) {
        memset(v->S, 0, g32(g + 0x124));
        st = SJ_ON;
        memset(v->state + 0xC, 0, 12);
        p32(v->state + 0x18, ~0u);
        memcpy(v->state + 0x20, v->par + 0x10, 4);
    }
    /* another buss */
    if (!stop) {
        uint32_t moved = 0;
        for (uint32_t k = 0; k < SJ_PORTS; k++) {
            const uint32_t index = g32(g + 0x248 + 8 * k);
            if (index == ~0u) continue;
            const uint8_t* const now = v->par + 0x18 + 8 * index;
            uint8_t* const was = v->state + 0x28 + 8 * index;
            if (g32(now + 4) != g32(was + 4)) { memcpy(was, now, 8); moved = 1; }
        }
        if (moved) v->dirty |= g32(g + 0x240);
    }
    if (v->flags & SJ_MARK) st |= SJ_MARKED;
    if (v->flags & SJ_UNMARK) st &= ~(uint32_t)SJ_MARKED;
    if (pause) st |= SJ_PAUSED;
    if (resume || release || stop) st &= ~(uint32_t)SJ_PAUSED;
    v->status = st;
    p32(v->state, st);
    j->active++;
    j->last = (int)i;
    return 1;
}

/* everything is read here; 0 = something unknown. plugin: where the module has its table, its setup and its sound function. */
static int sj_open(sj_job* j, wws_njob* nj, uint32_t plugin, uint32_t setup, uint32_t sound)
{
    const uint8_t* const g = j->plugin;
    j->n = g32(nj->params + 4);
    if (g32(g) != 0x42524250u || g32(g + 0x228) != setup || g32(g + 0x22C) != sound || g32(nj->params) != plugin) return sj_no(nj, SJ_NO_TABLE, plugin, g32(g + 0x228));
    if (!j->n || j->n > SJ_VOICES || j->n > g32(g + 0x230) || nj->params_len < 0x10 + 8 * j->n) return sj_no(nj, SJ_NO_VOICES, j->n, g32(g + 0x230));
    j->all = g32(g + 0x23C);
    const uint32_t ports = 8 * (g32(g + 0x244) | 1u);
    j->par_first = ports + 24;
    j->state_first = ports + 40;
    j->par_size = (ports + g32(g + 0xA4) + 151) & ~127u;
    j->state_size = (ports + g32(g + 0x124) + 167) & ~127u;
    if (j->state_size > SJ_STATE || j->par_size > SJ_PAR) return sj_no(nj, SJ_NO_TABLE, j->state_size, j->par_size);
    for (uint32_t k = 0; k < SJ_PORTS; k++) {
        const uint32_t index = g32(g + 0x248 + 8 * k);
        if (index != ~0u && index >= (g32(g + 0x244) | 1u)) return sj_no(nj, SJ_NO_TABLE, k, index);
    }

    const uint32_t speakers = sj_block(nj, 5, 0, 0xA80), buss = sj_block(nj, 5, 1, 0x80);
    j->speakers = speakers ? nj->read(nj, speakers, 0xA80) : NULL;
    j->buss = buss ? nj->read(nj, buss, 0x80) : NULL;
    if (!j->speakers || !j->buss) return sj_no(nj, SJ_NO_INPUT, j->speakers ? buss : speakers, j->speakers ? 0x80 : 0xA80);
    if (g32(j->speakers + 8) != 0xBEEFBEEFu || g32(j->buss + 12) != 0xBEEFBEEFu) return sj_no(nj, SJ_NO_TABLE, speakers, buss);
    /* the word before the angles points to the chosen ones; in a copy that an SPU has used (a recording) it is an address there */
    j->circle = g32(j->speakers + 4) - (g32(j->speakers + 0x14) ? nj->buf[5].ls : g32(j->speakers + 16));
    if (j->circle != 32 && j->circle != 992) return sj_no(nj, SJ_NO_TABLE, g32(j->speakers + 4), g32(j->speakers + 0x14));
    j->frames = g32(j->buss + 0x28);
    if (!j->frames || (j->frames & 15u) || j->frames > SJ_FRAMES || g32(j->buss) < 4 * j->frames) return sj_no(nj, SJ_NO_BLOCK, j->frames, g32(j->buss));
    j->per_frame = gf(j->buss + 0x2C);
    j->rate = (float)g32(j->buss + 0x30);
    j->per_rate = gf(j->buss + 0x34);
    j->seconds = gf(j->buss + 0x38);

    j->active = j->n_bins = 0;
    j->bad = 0;
    j->checked = nj->capture || !nj->job;
    memset(j->rough, 0, sizeof j->rough);
    for (uint32_t i = 0; i < j->n; i++) if (!sj_voice_open(j, i)) return 0;
    for (uint32_t i = 0; i < j->n; i++) {
        sj_voice* const v = &j->v[i];
        if (sj_rests(v) || !j->active) continue;
        if (g32(v->par + 8) & 127u) return sj_no(nj, SJ_NO_ROOM, g32(v->par + 8), i);
        for (uint32_t k = 0; k < SJ_PORTS; k++) {
            const uint32_t index = g32(g + 0x248 + 8 * k);
            if (index == ~0u) continue;
            const uint32_t what = g32(v->state + 0x28 + 8 * index), ea = g32(v->state + 0x2C + 8 * index);
            if (what | ea) sj_connect(j, &v->port[k], what, ea, index == 0 && g32(g + 0x220) >> 24);
        }
    }
    return !j->bad;
}

/* between setup and sound: who has nothing to play. A voice that only waits looks like the last one that plays, as in the
 * original: the game sees its states. -> 0 = no sound to make */
static int sj_settle(sj_job* j)
{
    for (uint32_t i = 0; i < j->n; i++) {
        sj_voice* const v = &j->v[i];
        if (v->status & SJ_BAD) {
            p32(v->state + 0x10, v->bad); p32(v->state + 0x14, v->bad_depth); p32(v->state + 0x18, v->bad_value);
        }
        if ((v->status & SJ_NO_SOURCE) || (g32(v->state) & SJ_PENDING)) {
            v->flags |= SJ_REST;
            if (!--j->active) return 0;
            if ((int)i == j->last)
                for (int k = (int)i - 1; k >= 0; k--) if (!sj_rests(&j->v[k])) { j->last = k; break; }
        }
        if (sj_rests(v)) {
            if (j->last != (int)i) {
                uint8_t own[8];
                memcpy(own, v->state + 4, 8);
                memcpy(v->state, j->v[j->last].state, j->state_size);
                memcpy(v->state + 4, own, 8);
            }
        } else {
            if (v->flags & SJ_STOP) v->status &= ~(uint32_t)SJ_ON;
            pf(v->state + 0xC, gf(v->state + 0xC) + j->seconds);
        }
    }
    return 1;
}

/* One plugin of a module */
typedef struct sj_plugin {
    uint32_t at, setup, sound;                  /* in local store: the table and its two functions */
    int (*run)(sj_job* j);                      /* setup, sj_settle, sound; 0 = handed back */
    const uint8_t* kinds;                       /* as many bytes as they have: put's marks for the modules' states */
    uint32_t filters, n_filters;                /* where in them the filters lie, 0x30 bytes each */
    void (*close)(sj_job* j);                   /* writes what the plugin has besides busses and states; NULL = nothing */
    int raw;                                    /* the output: the game names places with the job, and samples stay as they lie */
} sj_plugin;

/* everything is written here */
static void sj_close(sj_job* j, const sj_plugin* plugin)
{
    static const uint8_t floats[4 * SJ_FRAMES] = { [0 ... 4 * SJ_FRAMES - 1] = WWS_DC_FLOAT };
    static const uint8_t any[4 * SJ_FRAMES] = { [0 ... 4 * SJ_FRAMES - 1] = 1 };
    static const uint8_t zeros[4 * SJ_FRAMES];
    wws_njob* const nj = j->nj;
    const uint32_t bytes = 4 * j->frames;
    if (plugin->close) plugin->close(j);
    for (uint32_t i = 0; i < j->n_bins; i++) {
        sj_bin* const b = &j->bin[i];
        if (b->in || !(b->touched || j->checked)) continue;             /* a check wants to see all that the original writes */
        uint8_t sum[4 * SJ_FRAMES] ALIGNED;
        if (b->touched) for (uint32_t k = 0; k < bytes; k += 4 * N) N_PUT(sum + k, N_ADD(N_GET(b->from + k), N_LOAD((const uint8_t*)b->at + k)));
        else memcpy(sum, b->from, bytes);
        nj->put(nj, b->ea, sum, bytes, j->rough[0].n ? any : floats);
    }
    for (uint32_t i = 0; i < j->n; i++) {
        sj_voice* const v = &j->v[i];
        if (!((v->status & (SJ_NO_SOURCE | SJ_PENDING)) || !sj_rests(v)) || v->stopped_early) continue;
        p32(v->state, v->status);
        uint8_t kind[SJ_STATE];
        if (j->checked) {
            memset(kind, 0, j->state_first);
            memset(kind + 0xC, WWS_DC_FLOAT, 4);
            if (sj_rests(v)) memset(kind + j->state_first, 1, j->state_size - j->state_first);      /* another voice's */
            else memcpy(kind + j->state_first, plugin->kinds, j->state_size - j->state_first);
            /* what a filter remembers that is off, or that nobody hears */
            for (uint32_t k = 0; k < plugin->n_filters; k++) {
                const uint32_t at = plugin->filters + 0x30 * k;
                if (v->muted || !g32(v->S + at + 0x24)) memset(kind + j->state_first + at + 0x14, 1, 16);
            }
            for (uint32_t k = 0; k < 2 && !sj_rests(v); k++) memset(kind + j->state_first + j->rough[k].at, 1, j->rough[k].n);
        }
        const sj_port* const p = &v->port[0];
        if (g32(j->plugin + 0x220) >> 24 && p->channels)
            for (uint32_t k = 0; k < 8; k++) if (p->to[k]) nj->put(nj, p->to[k]->ea, zeros, bytes, NULL);
        /* the status goes last and alone: who sees that a voice has ended sees all the rest, too */
        nj->put(nj, v->ea + 4, v->state + 4, j->state_size - 4, j->checked ? kind + 4 : NULL);
        nj->put(nj, v->ea, v->state, 4, NULL);
    }
}

/* The whole module */
INLINE int sj_run(wws_njob* nj, const sj_plugin* const* plugins, uint32_t n, uint32_t image_bytes, void* own)
{
    if (!nj->params || nj->params_len < 0x18 || !nj->buf[0].ea) return sj_no(nj, SJ_NO_INPUT, nj->buf[0].ea, nj->params_len);
    sj_job job, * const j = &job;               /* 120 KB of a stack of 1 MB, most of it never touched */
    const uint32_t at = g32(nj->params);
    const sj_plugin* p = NULL;
    for (uint32_t i = 0; i < n; i++) if (plugins[i]->at == at) p = plugins[i];
    if (!p || !(g32(nj->params + 8) & 4u) != !p->raw) return sj_no(nj, SJ_NO_PLUGIN, at, g32(nj->params + 8));
    j->nj = nj;
    j->raw = p->raw;
    j->own = own;
    j->image = nj->read(nj, nj->buf[0].ea, image_bytes);
    if (!j->image) return sj_no(nj, SJ_NO_INPUT, nj->buf[0].ea, image_bytes);
    j->plugin = sj_table(j, at);
    const unsigned mode = _mm_getcsr();
    _mm_setcsr(0xFFC0);                         /* toward zero, no denormals, no exceptions */
    int done = sj_open(j, nj, at, p->setup, p->sound);
    if (done && j->active) {
        done = p->run(j) && !j->bad;
        if (done) sj_close(j, p);
    }
    _mm_setcsr(mode);
    return done || nj->fallback ? done : sj_no(nj, SJ_NO_NAME, at, 0);
}

#endif
