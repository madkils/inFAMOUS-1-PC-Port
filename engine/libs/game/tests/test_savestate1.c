/* What a save of the first game holds (inf1_savestate.c): a made-up STATE with every field known, broken files (cut at every
 * length, bytes turned over: never a crash, never a number out of its range), the running game's own values. No game.
 *   clang -std=gnu17 -O2 -Wall -Wextra -I engine/include engine/libs/game/tests/test_savestate1.c engine/libs/game/inf2_savestate.c -o t.exe && t.exe
 * With real saves it also compares each with what the game itself wrote into its PARAM.SFO (the lines with their totals):
 *   t.exe <save folder> ... */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "../inf1_savestate.c"

#define GUEST 0x4000000u
uint8_t* vm_base;
unsigned char g_ppu_st_pmap[1u << 20];
static int s_bad;
#define CHECK(c, ...) do { const int c_ = (c); printf("  [%s] ", c_ ? "ok" : "FAIL"); printf(__VA_ARGS__); printf("\n"); s_bad += !c_; } while (0)
static uint32_t s_r = 4242u;
static uint32_t rnd(void) { s_r = s_r * 1664525u + 1013904223u; return s_r >> 8; }

/* ---- a file made here ---------------------------------------------------------------------------------------------- */
static uint8_t s_b[32768]; static uint32_t s_n;
static void p8(uint32_t v) { s_b[s_n++] = (uint8_t)v; }
static void p16(uint32_t v) { p8(v >> 8); p8(v); }
static void p32(uint32_t v) { p16(v >> 16); p16(v); }
static void pf(float v) { uint32_t u; memcpy(&u, &v, 4); p32(u); }
static void pz(int n) { while (n-- > 0) p8(0); }
typedef struct made { float karma; int xp, total, diff, drops; float played[3]; } made;
enum { NODES = 60, NAMES = 33 };
static void make(const made* m)
{
    memset(s_b, 0, sizeof s_b); s_n = 0;
    p32(46); p32(2); pf(m->karma); p32((uint32_t)m->xp); p32((uint32_t)m->total);
    for (int i = 0; i < 20; i++) p32(i == 3 ? 0x80000007u : i == 19 ? 1u : 0u);                /* 5 */
    p32((uint32_t)m->drops + 3);
    p32(2); p32(1); p32(4); p32(1);
    for (int i = 0; i < m->drops; i++) { p32(1); p32((uint32_t)i); }
    p32(2); p32(0xFFFFFFFFu);
    pf(0.5f); pf(1.0f); p32(0xBADBAD13u);
    p32(1); p16(7); p32(NODES); for (int i = 0; i < NODES; i++) { p8(3); p8(0); p16(0); p16(0xFFFF); }
    p32(NAMES); for (int i = 0; i < NAMES; i++) p16('a'); p32(0xBADBAD13u);
    pz(2); p8((uint32_t)m->diff); p8(1); pf(1.0f); pf(2.0f); pf(3.0f); pf(22.0f); for (int i = 0; i < 8; i++) p32(9); for (int i = 0; i < 4; i++) pf(9.0f);
    for (int i = 0; i < 3; i++) pf(m->played[i]);
    p8(1); p8(0); p8(1); p32(21); for (int i = 0; i < 21; i++) p8(i % 3 == 0);                  /* 7 */
    p32(0xDEADFEEDu);
}
static int in_range(const pc_save_info* o, int ret)
{
    if (ret != o->ok || (o->ok != 0 && o->ok != 1)) return 0;
    if (!(o->karma >= -800.0f && o->karma <= 800.0f) || o->karma_rank < -3 || o->karma_rank > 3 || o->xp < 0 || o->xp_total < 0 || !(o->played >= 0.0f)) return 0;
    return o->difficulty >= -1 && o->difficulty <= 2 && o->powers >= -1 && o->powers <= 640 && o->drops >= -1 && o->drops <= 32 && o->stunts >= -1 && o->stunts <= 21 && !o->n_stats;
}

/* ---- real saves ---------------------------------------------------------------------------------------------------- */
static unsigned char* slurp(const char* dir, const char* file, unsigned* n)
{
    char p[1200]; snprintf(p, sizeof p, "%s/%s", dir, file);
    FILE* f = fopen(p, "rb"); if (!f) return NULL;
    unsigned char* b = (unsigned char*)calloc(1, (1u << 20) + 1);
    *n = b ? (unsigned)fread(b, 1, 1u << 20, f) : 0;
    fclose(f);
    return b;
}
static int with_total(const unsigned char* b, unsigned n, int total)      /* the number before this total in one line of the text; 0 = no such line */
{
    char t[16]; snprintf(t, sizeof t, " %d", total); const size_t m = strlen(t);
    for (unsigned i = 0; i + m < n; i++) if (!memcmp(b + i, t, m) && b[i + m] == '\n') {
        unsigned k = i; while (k && b[k] != '\n' && !(b[k] >= '0' && b[k] <= '9')) k--;
        while (k && b[k - 1] >= '0' && b[k - 1] <= '9') k--;
        return atoi((const char*)b + k);
    }
    return 0;
}
static void real_save(const char* dir)
{
    unsigned n = 0, sn = 0;
    unsigned char *b = slurp(dir, "STATE", &n), *sfo = slurp(dir, "PARAM.SFO", &sn);
    pc_save_info o; int bad = 0;
    if (!b || !sfo) { printf("  [FAIL] no save in %s\n", dir); s_bad++; free(b); free(sfo); return; }
    const int r = pc_save_parse(b, n, &o);
    bad += !r || !in_range(&o, r) || o.drops != with_total(sfo, sn, 32) || o.stunts != with_total(sfo, sn, 21) || !with_total(sfo, sn, 350);
    printf("  [%s] %s: karma %.1f (%d) xp %d/%d diff %d drops %d stunts %d powers %d played %.0f s (its text: shards %d, districts %d)\n", bad ? "FAIL" : "ok", dir + (strlen(dir) > 24 ? strlen(dir) - 24 : 0),
           o.karma, o.karma_rank, o.xp, o.xp_total, o.difficulty, o.drops, o.stunts, o.powers, o.played, with_total(sfo, sn, 350), with_total(sfo, sn, 84));
    s_bad += bad != 0;
    free(b); free(sfo);
}

static void w32(uint32_t ea, uint32_t v) { v = __builtin_bswap32(v); memcpy(vm_base + ea, &v, 4); }
int main(int argc, char** argv)
{
    pc_save_info o;
    made m = { 250.0f, 300, 900, 1, 4, { 1.0f, 2.0f, 3.0f } };
    make(&m);
    int r = pc_save_parse(s_b, sizeof s_b, &o);
    CHECK(r == 1 && o.ok && o.karma == 250.0f && o.karma_max == 800.0f && o.karma_rank == 2 && o.xp == 300 && o.xp_total == 900, "karma, experience");
    CHECK(o.difficulty == 1 && o.powers == 5 && o.powers_all == -1 && o.drops == 4 && o.drops_all == 32 && o.stunts == 7 && o.stunts_all == 21 && o.played == 6.0f, "difficulty, powers, dead drops, stunts, time");
    CHECK(o.shards == -1 && o.shards_all == 350 && o.districts == -1 && o.districts_all == 84 && o.story_done == -1 && o.side_done == -1, "what STATE does not say is not known");
    static const struct { float k; int rank; } edge[] = { { -9000, -3 }, { -500, -3 }, { -499, -2 }, { -200, -2 }, { -199, -1 }, { -0.5f, -1 }, { 0, 0 }, { 0.5f, 1 }, { 200, 1 }, { 201, 2 }, { 500, 2 }, { 501, 3 }, { 9000, 3 } };
    int bad = 0;
    for (size_t i = 0; i < sizeof edge / sizeof edge[0]; i++) { m.karma = edge[i].k; make(&m); pc_save_parse(s_b, sizeof s_b, &o); bad += o.karma_rank != edge[i].rank; }
    CHECK(!bad, "the ranks' edges");
    m.karma = NAN; m.xp = -5; m.diff = 200; m.played[1] = INFINITY; make(&m); r = pc_save_parse(s_b, sizeof s_b, &o);
    CHECK(r && o.karma == 0.0f && o.karma_rank == 0 && o.xp == 0 && o.difficulty == -1 && o.played == 4.0f, "NaN, a count below 0, a difficulty there is not");
    m = (made){ 250.0f, 300, 900, 1, 4, { 1.0f, 2.0f, 3.0f } }; make(&m);

    bad = 0;
    for (uint32_t n = 0; n < s_n; n++) { uint8_t* c = (uint8_t*)malloc(n ? n : 1); memcpy(c, s_b, n); r = pc_save_parse(c, n, &o); bad += r || !in_range(&o, r); free(c); }
    CHECK(!bad, "cut at every length: never read, no crash");
    s_b[3] = 45; CHECK(!pc_save_parse(s_b, sizeof s_b, &o) && !o.ok, "another version"); s_b[3] = 46;
    static uint8_t keep[sizeof s_b]; memcpy(keep, s_b, s_n);
    int good = 0; bad = 0;
    for (int i = 0; i < 300000; i++) {
        const int k = 1 + (int)(rnd() % 4u); uint32_t at[4];
        for (int j = 0; j < k; j++) { at[j] = 4 + rnd() % (s_n - 4); s_b[at[j]] = (uint8_t)rnd(); }
        r = pc_save_parse(s_b, rnd() % 8u ? (unsigned)sizeof s_b : rnd() % s_n, &o); bad += !in_range(&o, r); good += r;
        for (int j = 0; j < k; j++) s_b[at[j]] = keep[at[j]];
    }
    CHECK(!bad && good > 1000, "300000 files with bytes turned over, %d still read, no number out of its range", good);

    vm_base = (uint8_t*)calloc(1, GUEST); if (!vm_base) return 2;
    enum { PAIRS = 0x1800000 };
    g_ppu_st_pmap[PAIRS >> 12] = 1;
    CHECK(!pc_save_now(&o), "another game runs");
    inf1_savestate_install();
    CHECK(!pc_save_now(&o) && !o.ok, "no world");
    w32(WORLD, PAIRS); w32(PROGRESS + D_KARMA, 0xC3960000u /* -300 */); w32(PROGRESS + D_XP, 7); w32(PROGRESS + D_XP_TOTAL, 70); w32(PROGRESS + D_DIFFICULTY, 2);
    w32(PROGRESS + D_POWERS + 76, 0xFF); w32(PROGRESS + D_PAIRS, PAIRS); w32(PROGRESS + D_PAIRS_N, 2); w32(PAIRS, 1); w32(PAIRS + 8, 2); w32(PROGRESS + D_PLAYED + 8, 0x42C80000u /* 100 */);
    vm_base[PROGRESS + D_STUNTS + 20] = 1;
    CHECK(pc_save_now(&o) == 1 && o.karma == -300.0f && o.karma_rank == -2 && o.xp == 7 && o.xp_total == 70 && o.difficulty == 2 && o.powers == 8 && o.drops == 1 && o.stunts == 1 && o.played == 100.0f, "the running game's numbers");
    w32(PROGRESS + D_PAIRS_N, 0xFFFFFFFFu); CHECK(!pc_save_now(&o) && !o.ok, "a wild count of pairs");
    w32(PROGRESS + D_PAIRS_N, 2); w32(PROGRESS + D_PAIRS, 0x1900000); CHECK(!pc_save_now(&o) && !o.ok, "pairs in no memory");

    static const char kText[] = "Reputation: Hero\nCompletion: 84%\nBlast Shards: 84 of 350\nDistricts: 22 of 84\nStunts: 21 of 21\n";
    CHECK(pc_save_text_count(kText, 350) == 84 && pc_save_text_count(kText, 84) == 22 && pc_save_text_count(kText, 21) == 21 && pc_save_text_count(kText, 32) == 0, "numbers out of the save's text");
    CHECK(pc_save_text_count("84: 22\n350: 7", 350) == 7 && pc_save_text_count("", 84) == -1 && pc_save_text_count(NULL, 84) == -1 && pc_save_text_count("9999999999999999999999 1 2 3 4", 84) == 0, "another order, no text, wild numbers");
    for (int i = 1; i < argc; i++) real_save(argv[i]);
    printf(s_bad ? "%d FAILED\n" : "all ok\n", s_bad);
    return s_bad != 0;
}
