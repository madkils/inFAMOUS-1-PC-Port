/* wws_desc.h -- a job's descriptor, read once for each form it comes in (wws_dispatch.c).
 *
 * A descriptor is a list of eight-byte commands (a flag word, a data word) and, behind the last one, the job's parameters. The game
 * writes it anew for every job, but each place in the game that starts jobs always writes the same commands: the same buffer sets
 * of the same size, the same order. Only the addresses in the data words change.
 *
 * So the commands are walked and checked once a form. What is kept of it: the answer of the checks, the filled-in wws_njob without its
 * addresses and sizes, and which command has which address. Every descriptor is compared with it, command by command (one exclusive-or
 * each), before it is used, and its addresses are put in: no walk, no table of sets, no table of buffers. So it does not matter that
 * the game writes another one to the same place, or that a set comes as a plain load now and as a DMA list the next time: that is
 * another form.
 *
 * A job names its buffers by set and number, and may use two in turn (the sound jobs: the job counter's lowest bit). For PC code only
 * the set counts: nj->buf[set] is the one load the set has in this job, whichever number it goes to. A buffer nothing is loaded into is
 * room in the local store and does not take its place. Two loads into one set are left to the translated job.
 *
 * The checks are those of the job manager's local store (which pages, how many buffers): the translated job may have to run even when
 * there is PC code for it, and it is too late to find out about them once the entry is claimed. */
#ifndef WWS_DESC_H
#define WWS_DESC_H

#include <stdint.h>
#include <string.h>
#include "wws_njob.h"

#define WWS_DESC_MAX 64                  /* commands: the length has 9 bits */

typedef struct wws_shape {
    uint32_t len;                        /* the descriptor's length with its parameters, 0 = empty place */
    uint32_t n;                          /* commands, RunJob is the last one */
    const char* bad;                     /* what the job manager's code here does not know: SPURS takes the workload back; NULL = all known */
    const char* not_direct;              /* .. or only what PC code on the game's memory cannot take; NULL = nothing */
    uint8_t code;                        /* the command with the code's address */
    uint8_t n_buf, n_dep;
    uint8_t buf_at[WWS_NJOB_SETS], buf_set[WWS_NJOB_SETS], dep_at[4];
    uint16_t params;                     /* where the parameters begin, 0 = none */
    wws_njob nj;                         /* all that is the same for every one of them */
    uint64_t is[WWS_DESC_MAX], mask[WWS_DESC_MAX];     /* the commands as they lie in memory, and the bits that belong to the form */
} wws_shape;

#define WWS_SHAPES 32                    /* a power of two; two places for each key */
typedef struct wws_shapes { wws_shape at[WWS_SHAPES]; uint32_t turn; uint64_t made; } wws_shapes;

/* a big-endian word of a command as this processor reads the command: the flag word is the low half */
static inline uint32_t wws_cmd_flags(uint64_t raw) { return __builtin_bswap32((uint32_t)raw); }
static inline uint32_t wws_cmd_data(uint64_t raw) { return __builtin_bswap32((uint32_t)(raw >> 32)); }
static inline uint64_t wws_cmd(const uint8_t* at, uint32_t k) { return __atomic_load_n((const uint64_t*)(const void*)(at + 8 * k), __ATOMIC_RELAXED); }

static inline int wws_shape_fits(const wws_shape* s, const uint8_t* d, uint32_t len)
{
    if (s->len != len) return 0;
    uint64_t off = 0;
    for (uint32_t k = 0; k < s->n; k++) off |= (wws_cmd(d, k) ^ s->is[k]) & s->mask[k];
    return !off;
}

static inline void wws_shape_make(wws_shape* s, const uint8_t* d, uint32_t len)
{
    struct { uint32_t held, first, pages, bufs, used; } set[16];
    struct { uint32_t key, plain, at; } use[32];
    uint32_t nbuf = 0, nuse = 0;
    memset(set, 0, sizeof set);
    memset(s, 0, sizeof *s);
    s->len = len;
    s->bad = "a command list without RunJob";
    for (uint32_t p = 0; p + 8 <= len; p += 8) {
        const uint64_t raw = wws_cmd(d, p >> 3);
        const uint32_t F = wws_cmd_flags(raw), D = wws_cmd_data(raw), g = (F >> 5) & 15;
        s->is[s->n] = raw; s->mask[s->n] = 0xFFFFFFFFu;
        const uint32_t at = s->n++;
        if (!F) continue;
        switch ((F >> 9) & 7) {
        case 1: {                                      /* reserve a buffer set */
            const uint32_t first = D >> 24, bufs = (D >> 8) & 0xFF, pages = ((D >> 16) & 0xFF) * bufs;
            s->mask[at] = ~0ull;
            if (pages && (first < 16 || first + pages > 248)) { s->bad = "ReserveBufSet: the manager's own pages"; return; }
            if (!D || bufs > 32 - nbuf) { s->bad = "ReserveBufSet: too many buffers"; return; }
            for (uint32_t k = 0; k < 16; k++)
                if (set[k].held && pages && first < set[k].first + set[k].pages && set[k].first < first + pages) {
                    s->bad = "ReserveBufSet: pages reserved twice";
                    return;
                }
            set[g].held = 1; set[g].first = first; set[g].pages = pages; set[g].bufs = bufs; set[g].used = 0;
            nbuf += bufs;
            s->nj.buf[g].pages = (uint8_t)(D >> 16); s->nj.buf[g].nbufs = (uint8_t)bufs;
            break;
        }
        case 2: {                                      /* use a buffer */
            if (F & 0x10000u) { s->bad = "UseBuffer: the 'already placed' form"; return; }
            if (set[g].used >= set[g].bufs) { s->bad = "UseBuffer: no buffer in the set"; return; }
            if (nuse == 32) { s->bad = "UseBuffer: too many"; return; }
            set[g].used++;
            use[nuse].key = F & 0x1FF; use[nuse].plain = (F & 0xC000u) == 0x8000u; use[nuse].at = at; nuse++;
            s->mask[at] = __builtin_bswap32(0x3FFFFu);   /* the size (the upper 14 bits) is the job's own, like the address */
            wws_nbuf* const b = &s->nj.buf[g];
            b->used = 1;
            if (!(F & 0x8000u)) break;
            if (b->load) { s->not_direct = "two buffers of a set are loaded"; break; }
            if (!b->pages) s->not_direct = "a buffer of a set without room";
            b->load = 1; b->list = (F & 0x4000u) != 0; b->share = (F & 0x2000u) != 0;
            s->buf_at[s->n_buf] = (uint8_t)at; s->buf_set[s->n_buf++] = (uint8_t)g;
            break;
        }
        case 3:                                        /* give reserved sets back */
            s->mask[at] = ~0ull;
            for (uint32_t k = 0; k < 16; k++) if (D & (1u << k)) set[k].held = 0;
            break;
        case 4:                                        /* a dependency cell */
            if (s->n_dep == 4) { s->bad = "ReqDepDec: more than 4"; return; }
            s->dep_at[s->n_dep++] = (uint8_t)at;
            break;
        case 5: {                                      /* run: the buffer it names holds the code */
            uint32_t k = nuse;
            while (k && use[k - 1].key != (F & 0x1FF)) k--;
            if (!k) { s->bad = "RunJob: no code buffer"; return; }
            if (!use[k - 1].plain) { s->bad = "RunJob: the code comes by a DMA list"; return; }
            s->code = (uint8_t)use[k - 1].at;
            const uint32_t q = p + 8 + ((p + 8) & 8);  /* the parameters follow, 16-aligned */
            if (q < len) { s->params = (uint16_t)q; s->nj.params_len = len - q; }
            s->nj.n_deps = s->n_dep;
            s->bad = NULL;
            return;
        }
        default: s->bad = "a command list that ends without RunJob"; return;
        }
    }
}

/* The form of the descriptor at d (len bytes). It stays where it is until the thread meets 32 others. */
static inline const wws_shape* wws_shape_of(wws_shapes* c, const uint8_t* d, uint32_t len)
{
    const uint32_t no_size = __builtin_bswap32(0x3FFFFu);
    uint32_t h = ((uint32_t)wws_cmd(d, 0) & no_size) * 0x9E3779B1u + len * 0x85EBCA6Bu;
    for (uint32_t k = 1; k < 3 && 8 * k + 8 <= len; k++) h = (h ^ ((uint32_t)wws_cmd(d, k) & no_size)) * 0xC2B2AE35u;
    h = (h ^ h >> 15) & (WWS_SHAPES - 1);
    if (wws_shape_fits(&c->at[h], d, len)) return &c->at[h];
    if (wws_shape_fits(&c->at[h ^ 1], d, len)) return &c->at[h ^ 1];
    if (c->at[h].len && (!c->at[h ^ 1].len || (++c->turn & 1))) h ^= 1;
    wws_shape_make(&c->at[h], d, len);
    c->made++;
    return &c->at[h];
}
static inline uint32_t wws_shape_code(const wws_shape* s, const uint8_t* d) { return wws_cmd_data(wws_cmd(d, s->code)) & ~15u; }

/* nj for this descriptor (a form with neither bad nor not_direct) */
static inline void wws_shape_fill(const wws_shape* s, const uint8_t* d, wws_njob* nj)
{
    *nj = s->nj;
    for (uint32_t k = 0; k < s->n_buf; k++) {
        const uint64_t raw = wws_cmd(d, s->buf_at[k]);
        wws_nbuf* const b = &nj->buf[s->buf_set[k]];
        b->ea = wws_cmd_data(raw) & ~15u; b->size = (wws_cmd_flags(raw) >> 18) << 4;
    }
    for (uint32_t k = 0; k < s->n_dep; k++) nj->dep_ea[k] = wws_cmd_data(wws_cmd(d, s->dep_at[k]));
    if (s->params) nj->params = d + s->params;
}

#endif /* WWS_DESC_H */
