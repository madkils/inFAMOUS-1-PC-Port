/* inf1_savestate.c -- [saves] what a save of the first game holds: its STATE file read for the save list, and the same
 * numbers of the running game (include/ps3emu/pc_saves.h). Reads only, guest memory too. The whole layout: docs/SAVES.md.
 *
 * STATE is 32768 bytes, big-endian: the player's progress written field after field, version 46 first, 0xDEADFEED last,
 * zeros after it. The progress lies at PROGRESS in the running game, and a field's place there is given as D_*.
 *
 * Not from the file: how many blast shards and districts the player has. The file's list of shards also holds those that a
 * mission gave, which the game does not count, and a district needs the game's own tables. The game writes both numbers
 * into PARAM.SFO's text, so only the totals are given here and the list takes the rest from there (pc_saves.h). */
#include "../../include/ps3emu/ps3_edition.h"
#include "../../include/ps3emu/pc_saves.h"
#include <stdint.h>
#include <string.h>

extern uint8_t* vm_base;
extern unsigned char g_ppu_st_pmap[1u << 20];            /* 0 = no page of the game's memory (runtime/spu/spu_coherency.c) */

enum { S1_VERSION = 46, S1_POWERS = 20, S1_PAIRS = 1000, S1_NODES = 4096, S1_STUNTS = 21, S1_DROPS_ALL = 32, S1_SHARDS_ALL = 350, S1_DISTRICTS_ALL = 84 };
#define PROGRESS     EA(0x007D5F94)
#define WORLD        EA(0x00915DB0)
#define IMAGE1_END   EA(0x009EF000)         /* 0 = no world */
enum { D_KARMA = 4, D_XP = 8, D_XP_TOTAL = 12, D_POWERS = 16, D_PAIRS = 96, D_PAIRS_N = 100, D_DIFFICULTY = 160, D_PLAYED = 232, D_STUNTS = 253 };
#define KARMA1_END 800.0f

typedef struct s1_facts { float karma, played; int xp, xp_total, difficulty, powers, drops, stunts; } s1_facts;

static uint32_t s1_be32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
static float s1_f(uint32_t u) { float f; if ((u & 0x7F800000u) == 0x7F800000u) return 0.0f; memcpy(&f, &u, 4); return f; }      /* NaN, inf = 0 */
static int s1_n(uint32_t u) { return u > 0x7FFFFFFFu ? 0 : (int)u; }

/* The game's seven names. A bound belongs to the name further from the good end, and only 0 itself is none of them. */
static int s1_rank(float k)
{
    if (k < 0.0f) return k <= -500.0f ? -3 : k <= -200.0f ? -2 : -1;
    return k > 500.0f ? 3 : k > 200.0f ? 2 : k > 0.0f ? 1 : 0;
}
static void s1_nothing(pc_save_info* o)
{
    memset(o, 0, sizeof *o);
    o->difficulty = o->story_done = o->story_all = o->side_done = o->side_all = -1;
    o->drops = o->drops_all = o->shards = o->shards_all = o->powers = o->powers_all = -1;
    o->districts = o->districts_all = o->stunts = o->stunts_all = -1;
}
static int s1_fill(const s1_facts* f, pc_save_info* o)
{
    const float k = f->karma < -KARMA1_END ? -KARMA1_END : f->karma > KARMA1_END ? KARMA1_END : f->karma;
    o->karma = k; o->karma_max = KARMA1_END; o->karma_rank = s1_rank(k);
    o->xp = f->xp; o->xp_total = f->xp_total;
    o->difficulty = f->difficulty;
    o->played = f->played > 0.0f && f->played < 1e8f ? f->played : 0.0f;
    o->powers = f->powers;
    o->drops = f->drops < S1_DROPS_ALL ? f->drops : S1_DROPS_ALL; o->drops_all = S1_DROPS_ALL;
    o->stunts = f->stunts; o->stunts_all = S1_STUNTS;
    o->shards_all = S1_SHARDS_ALL; o->districts_all = S1_DISTRICTS_ALL;
    return o->ok = 1;
}

int pc_save_text_count(const char* text, int all)
{
    if (!text || !*text || all <= 0) return -1;
    while (*text) {
        long n[3]; int m = 0;
        while (*text && *text != '\n') {
            if (*text < '0' || *text > '9') { text++; continue; }
            long v = 0;
            for (; *text >= '0' && *text <= '9'; text++) if (v < 1000000) v = v * 10 + (*text - '0');
            if (m < 3) n[m++] = v;
        }
        if (*text) text++;
        if (m != 2 || (n[0] != all && n[1] != all)) continue;
        const long have = n[1] == all ? n[0] : n[1];
        if (have <= all) return (int)have;               /* (84 shards of 350 are not 350 districts of 84) */
    }
    return 0;
}

/* ---- the file ------------------------------------------------------------------------------------------------------ */
typedef struct s1_file { const uint8_t* p; uint32_t n, at; int bad; } s1_file;
static const uint8_t* s1_take(s1_file* r, uint32_t n)    /* the next n bytes; past the end: bad, and zeros for the small ones */
{
    static const uint8_t none[8] = { 0 };
    if (r->bad || n > r->n - r->at) { r->bad = 1; return none; }
    r->at += n;
    return r->p + r->at - n;
}
static uint32_t s1_32(s1_file* r) { return s1_be32(s1_take(r, 4)); }
static uint32_t s1_8(s1_file* r) { return *s1_take(r, 1); }

static int s1_read(const void* state, unsigned size, s1_facts* f)
{
    s1_file r = { (const uint8_t*)state, size, 0, !state };
    memset(f, 0, sizeof *f);
    if (s1_32(&r) != S1_VERSION) return 0;               /* (the game also takes 37 to 45, of before it was sold) */
    s1_take(&r, 4);
    f->karma = s1_f(s1_32(&r)); f->xp = s1_n(s1_32(&r)); f->xp_total = s1_n(s1_32(&r));
    for (int i = 0; i < S1_POWERS; i++) f->powers += __builtin_popcount(s1_32(&r));
    const uint32_t pairs = s1_32(&r);
    if (pairs > S1_PAIRS) return 0;
    for (uint32_t i = 0; i < pairs; i++) { f->drops += s1_32(&r) == 1u; s1_take(&r, 4); }
    s1_take(&r, 8);
    if (s1_32(&r) != 0xBADBAD13u || s1_32(&r) != 1u) return 0;       /* the story, in the form with 6 bytes a node */
    s1_take(&r, 2);
    const uint32_t nodes = s1_32(&r);
    if (nodes > S1_NODES) return 0;
    s1_take(&r, 6u * nodes);
    const uint32_t names = s1_32(&r);
    if (names > size) return 0;
    s1_take(&r, 2u * names);
    if (s1_32(&r) != 0xBADBAD13u) return 0;
    s1_take(&r, 2);
    const uint32_t d = s1_8(&r);
    f->difficulty = d <= 2u ? (int)d : -1;
    s1_take(&r, 1 + 12 + 4 + 8 * 4 + 4 * 4);
    for (int i = 0; i < 3; i++) { const float s = s1_f(s1_32(&r)); if (s > 0.0f) f->played += s; }
    s1_take(&r, 3);
    if (s1_32(&r) != S1_STUNTS) return 0;
    for (int i = 0; i < S1_STUNTS; i++) f->stunts += s1_8(&r) != 0u;
    return s1_32(&r) == 0xDEADFEEDu && !r.bad;
}
int inf1_save_parse(const void* state, unsigned size, pc_save_info* out)
{
    s1_facts f;
    s1_nothing(out);
    return s1_read(state, size, &f) ? s1_fill(&f, out) : 0;
}

/* ---- the running game ---------------------------------------------------------------------------------------------- */
static int s_inf1_runs;
void inf1_savestate_install(void) { __atomic_store_n(&s_inf1_runs, 1, __ATOMIC_RELEASE); }

static int s1_ok(uint32_t ea, uint32_t len)
{
    if (!vm_base || ea < 0x10000u || ea >= 0xC0000000u || !len || len > 0x100000u) return 0;
    for (uint32_t p = ea >> 12, e = (ea + len - 1u) >> 12; p <= e; p++)
        if (p << 12 >= IMAGE1_END && !__atomic_load_n(&g_ppu_st_pmap[p], __ATOMIC_RELAXED)) return 0;
    return 1;
}
int inf1_save_now(pc_save_info* out)                     /* -1 = another game runs */
{
    s1_facts f;
    if (!__atomic_load_n(&s_inf1_runs, __ATOMIC_ACQUIRE)) return -1;
    s1_nothing(out);
    if (!vm_base || !s1_be32(vm_base + WORLD)) return 0;
    const uint8_t* const d = vm_base + PROGRESS;
    memset(&f, 0, sizeof f);
    f.karma = s1_f(s1_be32(d + D_KARMA));
    f.xp = s1_n(s1_be32(d + D_XP)); f.xp_total = s1_n(s1_be32(d + D_XP_TOTAL));
    for (int i = 0; i < S1_POWERS; i++) f.powers += __builtin_popcount(s1_be32(d + D_POWERS + 4 * i));
    const uint32_t list = s1_be32(d + D_PAIRS), n = s1_be32(d + D_PAIRS_N);
    if (n > S1_PAIRS || (n && !s1_ok(list, 8u * n))) return 0;
    for (uint32_t i = 0; i < n; i++) f.drops += s1_be32(vm_base + list + 8u * i) == 1u;
    const uint32_t hard = s1_be32(d + D_DIFFICULTY);
    f.difficulty = hard <= 2u ? (int)hard : -1;
    for (int i = 0; i < 3; i++) { const float s = s1_f(s1_be32(d + D_PLAYED + 4 * i)); if (s > 0.0f) f.played += s; }
    for (int i = 0; i < S1_STUNTS; i++) f.stunts += d[D_STUNTS + i] != 0u;
    return s1_fill(&f, out);
}
