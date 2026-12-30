/* test_shadow_marks.c -- the still shadow maps' look at what can move (inf1_shadowstill.c, cells): by marks (mover_lines.h) and whole.
 * A made-up scene: a list of things that can move and 120 parts of a city. The same thousands of pictures twice, once each way: things join,
 * leave, move, hardly move and are written with what they had. After every picture everything known about every thing has to be the same.
 * Then: lines written without a mark are found by the guard, and too many of them end the marks. And how much the guards do in a second.
 * Run it with test_shadow_marks_win.py. */
#include "../inf1_shadowstill.c"
#include <intrin.h>

uint8_t* vm_base; unsigned char g_vm_page_bitmap[65536 / 8]; shst_answers g_shst;
uint32_t shst_send(const shst_cmd* c) { (void)c; return 0; }
void ppu_lean_st32(uint32_t ea, uint32_t v) { w32(vm_base + ea, v); }
void ps3_indirect_call_to(ppu_context* c, uint32_t a) { (void)c; (void)a; }
int  inf1_shadowcache_kept(uint32_t v) { (void)v; return 0; }
double inf1_shadow_seconds(void) { return 0.0; }
int ppu_hook_exists(uint32_t a) { (void)a; return 1; }
int ppu_hook_set(uint32_t a, ppu_hook_fn f) { (void)a; (void)f; return 1; }
ppu_hook_fn ppu_hook_get(uint32_t a) { (void)a; return NULL; }
void ppu_hook_call(ppu_context* c, ppu_hook_body b) { (void)c; (void)b; }
static uint64_t s_nowhere;
uint64_t* pc_stat_slot(const char* g, const char* n, const char* w, int k) { (void)g; (void)n; (void)w; (void)k; return &s_nowhere; }

static int s_bad;
#define CHECK(x, ...) do { if (!(x) && s_bad++ < 12) { printf("line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
static uint32_t s_seed;
static uint32_t rnd(void) { s_seed = s_seed * 1664525u + 1013904223u; return s_seed >> 8; }

enum { MEMORY = 64 << 20, ARRAY = 0x01000000, CHUNKS = 0x01100000, PARTS_AT = 0x00A00000, MOST = 24, PARTS_N = 120, PICTURES = 6000 };
static uint32_t s_thing = 0x100000;
static uint8_t* line_at(uint32_t s) { return vm_base + CHUNKS + s / 128u * CHUNK + s % 128u * ENTRY; }
static void fill(uint8_t* e)
{
    w32(e, 0); e[0] = 11;
    s_thing += 64u;
    w32(e + 4, 0x2000000u + (rnd() & 0xFFFFu) * 16u); w32(e + 8, 64); w32(e + 12, s_thing); w32(e + 16, s_thing + 0x4000000u); w32(e + 20, s_thing + 0x5000000u);
    for (int k = 0; k < 12; k++) w32(e + 24 + 4 * k, bits((float)(rnd() % 20000u) * 0.5f));
}
static uint32_t list_count(void) { return g32(MOVERS + LIST + 4u); }
static void set_list(uint32_t count) { p32(MOVERS + LIST, ARRAY); p32(MOVERS + LIST + 4u, count); p32(MOVERS + LIST + LIST_LAST, CHUNKS + (count - 1u) * CHUNK); p32(MOVERS + LIST + LIST_SIZE, CHUNK); }
static int s_marks; static uint32_t s_moves, s_joins, s_leaves;

static void begin(int marks, uint32_t chunks)
{
    memset(vm_base, 0, MEMORY);
    free(S.it); free(S.r); free(S.state); free(S.w); free(S.maps); free(S.lost);
    if (S.cells) for (int i = 0; i < CELLS; i++) { free(S.cells[i].copy); free(S.cells[i].item); }
    free(S.cells);
    memset(&S, 0, sizeof S); memset(&g_mover_lines, 0, sizeof g_mover_lines);
    S.it = calloc(ITEMS, sizeof *S.it); S.r = calloc(ITEMS, sizeof *S.r); S.state = calloc(ITEMS, 1); S.cells = calloc(CELLS, sizeof *S.cells);
    S.w = calloc(WATCHES, sizeof *S.w); S.maps = calloc(SHST_MAPS, sizeof *S.maps); S.lost = calloc(ITEMS, sizeof *S.lost);
    S.free = -1; for (int i = 0; i < BUCKETS; i++) S.bucket[i] = -1;
    for (int i = 0; i < OUTS; i++) s_out[i] = &s_nowhere;
    s_marks = marks; s_seed = 77; s_thing = 0x100000;
    for (uint32_t i = 0; i < MOST; i++) p32(ARRAY + 4u * i, CHUNKS + i * CHUNK);
    set_list(chunks);
    for (uint32_t s = 0; s < chunks * 128u; s++) if (!(s >= 128u && s % 128u == 0u) && rnd() % 4u) fill(line_at(s));
    uint32_t before = SCENE;                            /* the chain: the parts, the movers in the middle of it */
    for (uint32_t i = 0; i < PARTS_N; i++) {
        const uint32_t ea = i == 60u ? MOVERS : PARTS_AT + i * 0x100u, at = 0x02000000u + i * CHUNK, a = 0x01F00000u + i * 16u;
        p32(before, ea); before = ea + CELL_NEXT;
        if (ea == MOVERS) continue;
        p32(a, at); p32(ea + LIST, a); p32(ea + LIST + 4u, 1); p32(ea + LIST + LIST_LAST, at); p32(ea + LIST + LIST_SIZE, CHUNK);
        for (uint32_t s = 0; s < 128u; s++) if (rnd() % 3u) fill(vm_base + at + s * ENTRY);
    }
    if (marks) { g_mover_lines.on = 1; mover_lines_all(&g_mover_lines); }
}
static void moves(uint32_t s, int how)                  /* as object_updates.cpp: the matrix is written, a mark if it is another one */
{
    uint8_t* const e = line_at(s); uint8_t was[48];
    if (e[0] != 11) return;
    memcpy(was, e + 24, 48);
    if (how == 1) for (int k = 0; k < 12; k++) w32(e + 24 + 4 * k, bits(bef(e + 24 + 4 * k) + (float)(1u + rnd() % 50u)));
    if (how == 2) { const int k = 9 + (int)(rnd() % 3u); w32(e + 24 + 4 * k, bits(bef(e + 24 + 4 * k) + 0.004f)); }        /* creeps: below the noise each time, not together */
    if (s_marks && memcmp(was, e + 24, 48)) mover_lines_mark(&g_mover_lines, s);
    s_moves += how != 0;
}
static uint64_t known(void)                             /* everything the maps go by */
{
    uint64_t h = 1469598103934665603ull;
#define H(v) h = (h ^ (uint64_t)(v)) * 1099511628211ull
    H(S.top); H(S.free);
    for (int i = 0; i < S.top; i++) { const item* t = &S.it[i]; H(S.state[i]); if (S.state[i] == FREE) continue; H(t->slot); H(t->cell); H(t->thing); H(t->moved_at); H(t->restless); H(t->seen_moving); }
#undef H
    return h;
}
static void picture(int still)                          /* what happens between two looks */
{
    const uint32_t lines = list_count() * 128u;
    for (uint32_t k = 0; k < 60u; k++) moves(rnd() % lines, 1);
    for (uint32_t k = 0; k < 30u; k++) moves(k * 7u % lines, 2);
    for (uint32_t k = 0; k < 100u; k++) moves(rnd() % lines, 0);
    if (!still) {
        for (uint32_t k = rnd() % 3u; k; k--) {
            const uint32_t s = rnd() % lines;
            if (s >= 128u && s % 128u == 0u) continue;
            uint8_t* const e = line_at(s);
            if (e[0] == 11) { memset(e, 0, ENTRY); s_leaves++; } else { fill(e); s_joins++; }
            if (s_marks) mover_lines_all(&g_mover_lines);
        }
        if (rnd() % 400u == 0u && list_count() < MOST) { fill(line_at(lines + 1u)); set_list(list_count() + 1u); if (s_marks) mover_lines_all(&g_mover_lines); }
    }
    /* what has not moved for a while counts as still */
    for (int i = 0; i < S.top; i++) if (S.state[i] == MOVING && S.frame - S.it[i].moved_at >= 6u) set_state(i, STILL);
}
static uint64_t s_was[PICTURES];

int main(void)
{
    vm_base = calloc(1, MEMORY);
    uint64_t ticks[2] = { 0, 0 }, looks = 0, whole = 0, marked = 0;
    for (int way = 0; way < 2; way++) {
        begin(way, 5);
        for (int p = 0; p < PICTURES && !S.off; p++) {
            S.frame++;
            if (p) picture(rnd() % 4u != 0u);
            const uint64_t t = __rdtsc();
            cells(0.25);
            ticks[way] += __rdtsc() - t;
            const uint64_t h = known();
            if (!way) s_was[p] = h; else CHECK(s_was[p] == h, "picture %d: something else is known", p);
        }
        CHECK(!S.off, "switched off");
        CHECK(!S.unsaid, "%u lines said to be without a mark", S.unsaid);
        looks = S.looks; whole = S.whole; marked = S.marked;
    }
    CHECK(whole < looks / 2u && marked, "%llu of %llu whole, %llu lines", (unsigned long long)whole, (unsigned long long)looks, (unsigned long long)marked);
    printf("%d pictures, %u moves, %u joined, %u left: the same; the list compared whole in %llu of %llu, %.1f lines a picture; ticks a picture: whole %.0f, by marks %.0f\n", PICTURES,
           s_moves / 2u, s_joins / 2u, s_leaves / 2u, (unsigned long long)whole, (unsigned long long)looks, (double)marked / (double)looks, (double)ticks[0] / PICTURES, (double)ticks[1] / PICTURES);

    /* written without a mark: the guard finds it, one round later at the latest */
    begin(1, 5); S.frame = 1; cells(1.0); S.frame = 2; cells(1.0);
    uint32_t s = 0; while (line_at(s)[0] != 11 || !s) s++;
    w32(line_at(s) + 24 + 36, bits(5e5f));
    int n = 0; const int i = S.cells[0].item[s];
    while (S.it[i].moved_at < 3u && n < 100) { S.frame = 3u + (uint32_t)n++; cells(1.0); }
    CHECK(n <= (PARTS_N + 6) / GUARD_CHUNKS + 1 && S.unsaid == 1u && g_mover_lines.on, "found after %d pictures, %u unsaid", n, S.unsaid);
    /* and when it goes on like this, the whole list is looked at again */
    for (int k = 0; k < 4000 && g_mover_lines.on; k++) { S.frame++; w32(line_at(s) + 24 + 36, bits(5e5f + (float)k)); cells(1.0); }
    CHECK(!g_mover_lines.on, "still believed");
    S.frame++; w32(line_at(s) + 24 + 36, bits(7e5f)); cells(1.0);
    CHECK(S.it[i].moved_at == S.frame, "not seen at once without marks");
    /* a line past the room for marks: everything is looked at */
    begin(1, 5); cells(1.0); CHECK(!g_mover_lines.all, "all"); mover_lines_mark(&g_mover_lines, MOVER_LINES + 3u); CHECK(g_mover_lines.all, "not all");

    /* the guards: 30 rounds a second at every rate, never more than one a picture */
    static const int rate[] = { 20, 30, 60, 144, 300 };
    for (int r = 0; r < 5; r++) {
        float owed = 0.f; int sum = 0, most = 0;
        for (int p = 0; p < rate[r] * 10; p++) { const double x = 30.0 / rate[r]; const int k = guard_share(&owed, GUARD, x < 1.0 ? x : 1.0); sum += k; if (k > most) most = k; }
        const int want = GUARD * 10 * (rate[r] < 30 ? rate[r] : 30);
        CHECK(abs(sum - want) <= 1 && most <= GUARD, "%d a second: %d in ten seconds instead of %d", rate[r], sum, want);
    }
    printf(s_bad ? "%d FAILED\n" : "all good\n", s_bad);
    return s_bad != 0;
}
