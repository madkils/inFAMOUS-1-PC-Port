/* pc_film_seen.c -- which films are drawn (pc_film_seen.h) */
#include "pc_film_seen.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LOAD(p)     __atomic_load_n(&(p), __ATOMIC_ACQUIRE)
#define STORE(p, v) __atomic_store_n(&(p), (v), __ATOMIC_RELEASE)
enum { WAITING = 64, SAY_EVERY_US = 30000000 };

static struct {
    uint64_t plane[PC_FILM_PLANES];                 /* address << 32 | bytes: one word, so that a reader never sees half of it */
    uint64_t last;                                  /* draw thread writes: when it was drawn last */
    uint64_t back, away_most, looked;               /* draw thread writes */
    /* main thread only */
    uint64_t decoded, drawn, unseen, holds;
    struct { uint64_t at; uint32_t n; } wait[WAITING];   /* decoded, not decided yet; oldest first */
    uint32_t nwait;
} s_set[PC_FILM_SETS];
static uint32_t s_gen;
static uint64_t s_said, s_said_decoded;
static int s_held;

int pc_film_seen_mode(void)
{
    static int mode = -1;
    if (mode < 0) {
        const char* const e = getenv("PS3_PC_TV_UNSEEN");
        const int m = e && *e ? atoi(e) : 0;         /* off until it has been counted in runs */
        mode = m == 1 || m == 2 ? m : 0;
    }
    return mode;
}

void pc_film_planes(unsigned set, const uint32_t ea[PC_FILM_PLANES], const uint32_t bytes[PC_FILM_PLANES])
{
    if (set >= PC_FILM_SETS) return;
    int other = 0;
    for (int i = 0; i < PC_FILM_PLANES; i++) {
        const uint64_t v = ea[i] && bytes[i] ? (uint64_t)ea[i] << 32 | bytes[i] : 0;
        if (s_set[set].plane[i] != v) { STORE(s_set[set].plane[i], v); other = 1; }
    }
    if (other) STORE(s_gen, s_gen + 1u ? s_gen + 1u : 1u);
}
uint32_t pc_film_planes_gen(void) { return LOAD(s_gen); }

int pc_film_set_at(uint64_t ea)
{
    for (int s = 0; s < PC_FILM_SETS; s++)
        for (int i = 0; i < PC_FILM_PLANES; i++) {
            const uint64_t v = LOAD(s_set[s].plane[i]);
            if (v && ea - (v >> 32) < (uint32_t)v) return s;
        }
    return -1;
}

void pc_film_drawn(uint32_t sets, uint64_t now)
{
    for (int s = 0; s < PC_FILM_SETS; s++) {
        if (!(sets >> s & 1u)) continue;
        const uint64_t last = s_set[s].last;
        if (last && now > last + PC_FILM_WINDOW_US) {
            STORE(s_set[s].back, s_set[s].back + 1u);
            if (now - last > s_set[s].away_most) STORE(s_set[s].away_most, now - last);
        }
        STORE(s_set[s].last, now ? now : 1u);
    }
}
void pc_film_looked_up(uint32_t sets)
{
    for (int s = 0; s < PC_FILM_SETS; s++) if (sets >> s & 1u) STORE(s_set[s].looked, s_set[s].looked + 1u);
}
uint64_t pc_film_last_drawn(unsigned set) { return set < PC_FILM_SETS ? LOAD(s_set[set].last) : 0; }
int pc_film_in_view(unsigned set, uint64_t now)
{
    const uint64_t last = pc_film_last_drawn(set);
    return last && now <= last + PC_FILM_WINDOW_US;
}

void pc_film_decoded(unsigned set, uint32_t pictures, uint64_t now)
{
    if (set >= PC_FILM_SETS || !pictures || !pc_film_seen_mode()) return;      /* (0: only the places are wanted, for PS3_PC_FILM_MASK) */
    s_set[set].decoded += pictures;
    uint32_t n = s_set[set].nwait;
    if (n == WAITING) { s_set[set].wait[n - 1u].n += pictures; return; }   /* (a step that did not come for long) */
    s_set[set].wait[n].at = now; s_set[set].wait[n].n = pictures;
    s_set[set].nwait = n + 1u;
}
void pc_film_held(int change)
{
    if (change > 0) s_set[PC_FILM_TV].holds++;
    s_held += change;
}

void pc_film_count_get(unsigned set, struct pc_film_count* out)
{
    memset(out, 0, sizeof *out);
    if (set >= PC_FILM_SETS) return;
    out->decoded = s_set[set].decoded; out->drawn = s_set[set].drawn; out->unseen = s_set[set].unseen; out->holds = s_set[set].holds;
    out->back = LOAD(s_set[set].back); out->away_most = LOAD(s_set[set].away_most); out->looked = LOAD(s_set[set].looked);
}
static void say(void)
{
    static const char* const name[PC_FILM_SETS] = { "on televisions", "of the third kind", "full screen" };
    for (unsigned s = 0; s < PC_FILM_SETS; s++) {
        struct pc_film_count c;
        pc_film_count_get(s, &c);
        if (!c.decoded) continue;
        fprintf(stderr, "[tv] films %s: %llu pictures decoded, %llu of them drawn within half a second, %llu not; %llu times back in view after more than "
                        "that (the longest %.1f s); %llu frames asked for the picture and did not draw it; held %llu times%s\n", name[s],
                (unsigned long long)c.decoded, (unsigned long long)c.drawn, (unsigned long long)c.unseen, (unsigned long long)c.back,
                (double)c.away_most / 1e6, (unsigned long long)c.looked, (unsigned long long)c.holds, s == PC_FILM_TV && s_held ? ", held now" : "");
    }
}
void pc_film_step(uint64_t now)
{
    uint64_t all = 0;
    if (!pc_film_seen_mode()) return;
    for (int s = 0; s < PC_FILM_SETS; s++) {
        const uint64_t last = LOAD(s_set[s].last);
        uint32_t k = 0;
        for (; k < s_set[s].nwait; k++) {
            const uint64_t at = s_set[s].wait[k].at;
            if (last >= at && last) s_set[s].drawn += s_set[s].wait[k].n;     /* (this is asked in every picture: a later draw is one within the time) */
            else if (now > at + PC_FILM_WINDOW_US) s_set[s].unseen += s_set[s].wait[k].n;
            else break;
        }
        if (k) memmove(s_set[s].wait, s_set[s].wait + k, (s_set[s].nwait - k) * sizeof s_set[s].wait[0]);
        s_set[s].nwait -= k;
        all += s_set[s].decoded;
    }
    if (!s_said) { s_said = now ? now : 1u; atexit(say); }
    if (now - s_said >= SAY_EVERY_US && all != s_said_decoded) { s_said = now; s_said_decoded = all; say(); }
}
