/* inf1_film_unseen.c -- the film manager's side of PS3_PC_TV_UNSEEN (libs/video/pc_film_seen.h).
 *
 * Called in every picture from the manager's step on the main thread, which holds the manager's mutex then (inf1_film_threads.c).
 * It goes through the manager's films, says where the pictures of each kind lie and counts the decoded ones. With the switch at 1 it
 * also holds a television's film that nobody draws: with the game's own pause (func_00187E58, back with func_00182E28; both count, so
 * the game's own pause and this one do not get in each other's way), and lets it go on as soon as it was drawn again.
 *
 * What is never held: a film with sound of its own, a full screen, a film before its second picture, one that is to stop.
 *   the manager:  +0x40 its films, +0x44 how many
 *   a film:       +0x28 its kind (0, 1 televisions, 2 full screen, 3), +0x34 paused by the game's clock, +0x38 how often paused,
 *                 +0x40 the decoder, +0x44 its picture buffers, +0x54 an error or "stop"
 *   the decoder:  +0x0C the picture it is at, +0xE0 tracks of sound
 *   the buffers:  +0x08 lines of the brightness, +0x10 lines of the colours; two pictures from +0x1C, 0x30 apart, each three planes 12
 *                 bytes apart: {address, bytes a line} */
#include "../../include/ps3emu/ps3_edition.h"
#include <stdint.h>
#include <stdio.h>
#include "../../runtime/ppu/ppu_context.h"
#include "../video/pc_film_seen.h"

extern uint8_t* vm_base;
extern void ps3_indirect_call_to(ppu_context* ctx, uint32_t addr);
extern void (*g_inf1_film_step)(ppu_context* c, uint32_t manager);
unsigned long long ilp_now_us(void);

#define PAUSE        EA(0x00187E58)
#define GO_ON        EA(0x00182E28)
enum {
    FILMS = 0x40, FILM_COUNT = 0x44,
    KIND = 0x28, BY_CLOCK = 0x34, PAUSED = 0x38, DECODER = 0x40, BUFFERS = 0x44, STOPS = 0x54,
    AT_PICTURE = 0x0C, TRACKS = 0xE0,
    LINES_Y = 0x08, LINES_C = 0x10, FIRST_PLANE = 0x1C, PICTURE_STEP = 0x30, PLANE_STEP = 0x0C,
    MOST = 64, HOLD_AFTER_US = 1000000
};
static struct { uint32_t film, decoder, picture, held; uint64_t since, held_at, moved; } s_film[MOST];
static uint32_t s_strange;

static inline uint32_t load(uint32_t ea) { return __builtin_bswap32(__atomic_load_n((const uint32_t*)(vm_base + ea), __ATOMIC_RELAXED)); }

/* Is this the call this file was written for: r3 the condition of one of the two threads, r2 what the pause finds the mutex with? */
static int as_expected(const ppu_context* c)
{
    const uint32_t cond = (uint32_t)c->gpr[3], toc = (uint32_t)c->gpr[2];
    if (toc < 0x10000u) return 0;
    const uint32_t a = load(toc - (EA(0x0078BFC0) - EA(0x00784264)));
    if (a < 0x10000u) return 0;
    const uint32_t globals = load(a - (EA(0x0076DBC4) - EA(0x00765BE0)));
    return globals >= 0x10000u && (cond == globals + 312u || cond == globals + 320u);
}
/* The caller's registers come back as they were; its stack is used below what a function may still keep under its pointer. */
static void game(ppu_context* c, uint32_t function, uint32_t film)
{
    const ppu_context saved = *c;
    c->gpr[1] = saved.gpr[1] - 0x400u;
    c->gpr[3] = film;
    ps3_indirect_call_to(c, function);
    *c = saved;
}

static void places(unsigned set, uint32_t buffers)
{
    uint32_t ea[PC_FILM_PLANES], bytes[PC_FILM_PLANES];
    const uint32_t y = load(buffers + LINES_Y), k = load(buffers + LINES_C);
    for (uint32_t i = 0; i < PC_FILM_PLANES; i++) {
        const uint32_t at = buffers + FIRST_PLANE + i / 3u * PICTURE_STEP + i % 3u * PLANE_STEP, line = load(at + 4), lines = i % 3u ? k : y;
        if (line > 4096u || lines > 4096u) { s_strange++; return; }
        ea[i] = load(at);
        bytes[i] = ea[i] >= 0x10000u ? line * lines : 0;     /* (a set may have one picture only) */
    }
    pc_film_planes(set, ea, bytes);
}

static void step(ppu_context* c, uint32_t manager)
{
    const uint64_t now = ilp_now_us();
    const uint32_t n = load(manager + FILM_COUNT), films = load(manager + FILMS);
    if (n > MOST || (n && films < 0x10000u)) { s_strange++; return; }
    for (uint32_t i = 0; i < MOST; i++) {                    /* films that are gone */
        if (!s_film[i].film) continue;
        uint32_t k = 0;
        while (k < n && load(films + 4 * k) != s_film[i].film) k++;
        if (k < n) continue;
        if (s_film[i].held) pc_film_held(-1);
        s_film[i].film = 0;
    }
    for (uint32_t k = 0; k < n; k++) {
        const uint32_t film = load(films + 4 * k);
        if (film < 0x10000u) continue;
        uint32_t i = 0, empty = MOST;
        for (; i < MOST && s_film[i].film != film; i++) if (!s_film[i].film && empty == MOST) empty = i;
        if (i == MOST) {
            if (empty == MOST) continue;
            i = empty;
            s_film[i].film = film; s_film[i].decoder = 0; s_film[i].held = 0;
        }
        const uint32_t decoder = load(film + DECODER), kind = load(film + KIND), buffers = load(film + BUFFERS);
        const unsigned set = kind == 2u ? PC_FILM_FULL : kind == 3u ? PC_FILM_THIRD : PC_FILM_TV;
        const uint32_t picture = decoder >= 0x10000u ? load(decoder + AT_PICTURE) : 0;
        if (decoder != s_film[i].decoder) {                  /* it begins, or ended */
            s_film[i].decoder = decoder; s_film[i].picture = picture; s_film[i].since = now; s_film[i].moved = 0;
        } else if (picture != s_film[i].picture) {
            pc_film_decoded(set, picture > s_film[i].picture ? picture - s_film[i].picture : 1u, now);     /* (fewer: it began again) */
            s_film[i].picture = picture; s_film[i].moved = now;
        }
        if (decoder >= 0x10000u && buffers >= 0x10000u) places(set, buffers);

        const uint64_t last = pc_film_last_drawn(set);
        if (s_film[i].held) {
            if (last < s_film[i].held_at && decoder && !load(film + STOPS)) continue;
            if (!vm_base[film + BY_CLOCK] || load(film + PAUSED) > 1u) {                    /* (only the clock's pause left: this one is gone already) */
                game(c, GO_ON, film);
            }
            s_film[i].held = 0;
            pc_film_held(-1);
        } else if (pc_film_seen_mode() == 1 && set == PC_FILM_TV && decoder >= 0x10000u && !load(decoder + TRACKS) && picture > 1u &&
                   s_film[i].moved && now - s_film[i].moved < HOLD_AFTER_US && !load(film + PAUSED) && !load(film + STOPS) &&
                   now - s_film[i].since > HOLD_AFTER_US && now - (last < now ? last : now) > HOLD_AFTER_US && as_expected(c)) {
            game(c, PAUSE, film);
            s_film[i].held = 1; s_film[i].held_at = now;
            pc_film_held(1);
        }
    }
    pc_film_step(now);
    if (s_strange == 1u) { s_strange++; fprintf(stderr, "[tv] the film manager does not look as expected: the counts of films may be wrong\n"); }
}

void pc_film_seen_ready(void) { __atomic_store_n(&g_inf1_film_step, step, __ATOMIC_RELEASE); }
