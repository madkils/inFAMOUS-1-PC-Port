/* The far sun-shadow map drawn 30 times a second at most (inf1_shadowcache.c) together with the still maps (inf1_shadowstill.c): the real hooks
 * of both over a small made-up scene, and a stand-in for the game's functions round them. Looked at:
 *   - how old a map gets and how many are drawn, at 24 to 300 pictures a second with uneven pictures; a game too slow for a picture between two maps has a map in every one;
 *   - a picture that shows the map again starts nothing for the far cascade (no walk, no lists, no still map laid), tells the draw engine so
 *     and has the matrix of the map; the cascade before it is drawn as ever;
 *   - old against new: all that this picture's far cascade shows lies inside what the kept map was made for;
 *   - a drawn picture lays the still map and lists what moves, as without this;
 *   - a piece of a standing thing that is hidden or shown (0x112058) is seen in the next picture, with the guard asleep.
 *   clang -std=gnu17 -O1 -msse4.1 -I engine/include -DSHADOW_HOLD_TEST engine/libs/game/tests/test_shadow_hold.c engine/libs/game/inf1_shadowcache.c \
 *         -o t.exe && t.exe        (Windows: test_shadow_hold_win.py) */
#include "../inf1_shadowstill.c"
#include "../../../include/ps3emu/ps3_settings.h"

uint8_t* vm_base;
unsigned char g_vm_page_bitmap[65536 / 8];
volatile uint32_t g_shc_saves, g_shc_pins, g_shc_save_miss, g_shc_restores, g_shc_restore_hits, g_shc_restore_miss, g_shc_broken;
shst_answers g_shst = { .tiles = 32 };
void inf1_shadowcache_install(void);
static double t_now = 100.0;
double shadow_hold_test_seconds(void) { return t_now; }
void ppu_lean_st32(uint32_t ea, uint32_t v) { v = __builtin_bswap32(v); memcpy(vm_base + ea, &v, 4); }
static uint64_t t_slots[256]; static int t_n_slots;
uint64_t* pc_stat_slot(const char* g, const char* n, const char* w, int k) { (void)g; (void)n; (void)w; (void)k; return &t_slots[t_n_slots++ & 255]; }
static uint64_t t_pictures;
uint64_t pc_stats_frames(void) { return t_pictures; }
static shst_cmd t_sent[256]; static uint32_t t_number;
uint32_t shst_send(const shst_cmd* c) { t_sent[++t_number & 255u] = *c; return t_number; }

/* ---- hooks ---- */
static struct { uint32_t at; ppu_hook_fn fn; } t_hook[32]; static int t_hooks;
static ppu_hook_fn* hook_at(uint32_t a) { for (int i = 0; i < t_hooks; i++) if (t_hook[i].at == a) return &t_hook[i].fn; t_hook[t_hooks].at = a; return &t_hook[t_hooks++].fn; }
int ppu_hook_exists(uint32_t a) { (void)a; return 1; }
int ppu_hook_set(uint32_t a, ppu_hook_fn f) { *hook_at(a) = f; return 1; }
ppu_hook_fn ppu_hook_get(uint32_t a) { return *hook_at(a); }
void ppu_hook_call(struct ppu_context* c, ppu_hook_body b) { b(c); }

/* ---- the game round them ---- */
enum { T_CAMERA = 0x20000, T_LIGHT = 0x22000, T_KIND = 0x23000, T_VIEWS = 0x30000, T_NODES = 0x50000, T_MANAGERS = 0x70000, T_CHUNK = 0x80000, T_ARRAY = 0x8F000,
       T_THINGS = 0x90000, T_JOINTS = 0xA0000, T_COMMANDS = 0xB0000, T_BUFFER = 0xC0000, T_WORDS = 0xD0000, T_JOBS = 0xF0000, T_GROUPS = 0xF8000 };
static float t_eye[3], t_yaw;
static int t_own_views, t_bad, t_walks[8], t_walked[8], t_passes[8];    /* by cascade; 4 on: the still maps' own views */
static float t_reader[2];               /* the matrix the readers' one was made from */
static float t_hull[2][16][2]; static int t_hull_n[2];                  /* what the cascade shows, over the sun's plane; 1: the far one's */
#define BAD(...) do { if (t_bad++ < 20) { printf("  WRONG: " __VA_ARGS__); printf("\n"); } } while (0)
static const float kX[3] = { 1.f, 0.f, 0.f }, kY[3] = { 0.f, 0.957826f, 0.287348f };      /* the map's right and down */
static uint32_t view_at(int i) { return T_VIEWS + 0x1000u * (uint32_t)i; }
static int index_of(uint32_t v) { return (int)((v - T_VIEWS) / 0x1000u); }
static int cascade_of(uint32_t v) { return index_of(v) < 4 ? index_of(v) : 4; }

static void to_game(ppu_context* c, uint32_t f, ppu_hook_body b) { ppu_hook_fn h = *hook_at(f); if (h) h(c, b); else b(c); }
static float cross2(const float* o, const float* a, const float* b) { return (a[0] - o[0]) * (b[1] - o[1]) - (a[1] - o[1]) * (b[0] - o[0]); }
static int by_x(const void* a, const void* b) { const float *p = a, *q = b; return p[0] < q[0] ? -1 : p[0] > q[0] ? 1 : p[1] < q[1] ? -1 : p[1] > q[1]; }

static void f_readers(ppu_context* c) { const uint32_t v = (uint32_t)c->gpr[3]; if (cascade_of(v) == 3) { t_reader[0] = gf(v + V_FIT + 48u); t_reader[1] = gf(v + V_FIT + 52u); } }
static void f_fit(ppu_context* c)
{
    const uint32_t v = (uint32_t)c->gpr[3]; const int far = (int)g32(v + V_CASCADE) == 3;
    const float z0 = far ? 3000.f : 910.f, z1 = far ? 20000.f : 3000.f, wide = far ? 39000.f : 7000.f;
    const float f[3] = { cosf(t_yaw), sinf(t_yaw), 0.f }, r[3] = { sinf(t_yaw), -cosf(t_yaw), 0.f };
    float p[8][2], h[16][2]; int n = 0;
    for (int i = 0; i < 8; i++) {
        const float d = i & 4 ? z1 : z0, x = (i & 1 ? 0.8f : -0.8f) * d, y = (i & 2 ? 0.45f : -0.45f) * d;
        const float w[3] = { t_eye[0] + f[0] * d + r[0] * x, t_eye[1] + f[1] * d + r[1] * x, t_eye[2] + y };
        p[i][0] = dot3(w, kX); p[i][1] = dot3(w, kY);
    }
    qsort(p, 8, sizeof p[0], by_x);
    for (int i = 0; i < 8; i++) { while (n > 1 && cross2(h[n - 2], h[n - 1], p[i]) <= 0.f) n--; memcpy(h[n++], p[i], 8); }
    for (int i = 6, low = n + 1; i >= 0; i--) { while (n >= low && cross2(h[n - 2], h[n - 1], p[i]) <= 0.f) n--; memcpy(h[n++], p[i], 8); }
    n--;
    if (index_of(v) < 4) { memcpy(t_hull[far], h, sizeof h); t_hull_n[far] = n; }
    float a0 = 1e9f, b0 = 1e9f, a1 = -1e9f, b1 = -1e9f;
    for (int i = 0; i < n; i++) { a0 = fminf(a0, h[i][0]); a1 = fmaxf(a1, h[i][0]); b0 = fminf(b0, h[i][1]); b1 = fmaxf(b1, h[i][1]); }
    const float s = 2.f / wide, k = 512.f * s, sz = 1e-5f;
    const float u = floorf(0.5f * (a0 + a1) * k) - 512.f, w = floorf(0.5f * (b0 + b1) * k) - 512.f;     /* whole texels */
    const float m[16] = { s * kX[0], -s * kY[0], 0, 0, s * kX[1], -s * kY[1], 0, 0, s * kX[2], -s * kY[2], -sz, 0, -(512.f + u) / 512.f, (w + 512.f) / 512.f, 0.5f, 1.f };
    for (uint32_t i = 0; i < 16u; i++) { pf(v + V_FIT + 4u * i, m[i]); pf(v + V_FIT_COPY + 4u * i, m[i]); pf(v + V_FIT_BACK + 4u * i, i % 5u ? 0.f : 1.f); }
    const float bounds[4] = { (a0 * k - u) / 512.f - 1.f, 1.f - (b1 * k - w) / 512.f, (a1 * k - u) / 512.f - 1.f, 1.f - (b0 * k - w) / 512.f };
    pf(v + V_BOUNDS, fmaxf(bounds[0], -1.f)); pf(v + V_BOUNDS + 4u, fmaxf(bounds[1], -1.f)); pf(v + V_BOUNDS + 16u, fminf(bounds[2], 1.f)); pf(v + V_BOUNDS + 20u, fminf(bounds[3], 1.f));
    const uint32_t nodes = T_NODES + 0x1000u * (uint32_t)index_of(v), flat = nodes + 0x800u;
    for (int i = 0; i < n; i++) {
        const float* q = h[i]; const float* e = h[(i + 1) % n];
        const float h0 = -(e[1] - q[1]), h1 = e[0] - q[0], l = 1.f / sqrtf(h0 * h0 + h1 * h1);
        for (uint32_t z = 0; z < 3u; z++) pf(nodes + 32u * (uint32_t)i + 4u * z, (h0 * kX[z] + h1 * kY[z]) * l);
        pf(nodes + 32u * (uint32_t)i + 12u, (h0 * q[0] + h1 * q[1]) * l);
    }
    p32(v + 0x80Cu, nodes); p32(v + 0x810u, (uint32_t)n);
    c->gpr[3] = v;
    to_game(c, 0x00255D70, f_readers);
    memcpy(vm_base + flat, vm_base + nodes, 32u * (size_t)n);           /* flat for the SPUs, after it */
    for (int i = 0; i < n; i++) p32(flat + 32u * (uint32_t)i + 16u, 0u);
    p32(v + V_PLANES, flat); p32(v + V_PLANES + 4u, (uint32_t)n);
    c->gpr[3] = 1;
}
static void f_walk_jobs(ppu_context* c)                 /* a job for each cell: how many things its lists hold */
{
    const uint32_t v = (uint32_t)c->gpr[4];
    t_walks[cascade_of(v)]++;
    for (uint32_t cell_ = g32(SCENE); cell_; cell_ = g32(cell_ + CELL_NEXT)) {
        uint32_t at = g32(cell_ + LIST + LIST_LAST), size = g32(cell_ + LIST + LIST_SIZE);
        for (int first = 1; at; first = 0) {
            uint32_t next = 0;
            for (uint32_t e = 0; e + ENTRY <= size; e += ENTRY) { if (!e && g32(at + 8u) == CHUNK) next = g32(at + 4u); else if (vm_base[at + e] == 11) t_walked[cascade_of(v)]++; }
            at = next; size = CHUNK; (void)first;
        }
    }
}
static void f_walk_view(ppu_context* c)
{
    const uint32_t v = (uint32_t)c->gpr[4], m = g32(v + V_MANAGER);
    c->gpr[3] = SCENE;
    to_game(c, 0x00251490, f_walk_jobs);
    p32(m + M_USED, g32(m + M_USED) + 3u);
    p32(v + V_JOBS, T_JOBS + 0x100u * (uint32_t)index_of(v)); p32(v + V_JOBS + 4u, 1u); p32(T_JOBS + 0x100u * (uint32_t)index_of(v) + 0x18u, 5u);
}
static void f_kick(ppu_context* c)
{
    const uint32_t v = (uint32_t)c->gpr[4];
    p32(v + V_MANAGER, T_MANAGERS + 0x100u * (uint32_t)index_of(v)); p32(g32(v + V_MANAGER) + M_LIST, 0x1000u);
    c->gpr[3] = SCENE;
    f_walk_view(c);
}
static void f_lists(ppu_context* c) { const uint32_t v = (uint32_t)c->gpr[3], at = g32(T_BUFFER + 8u); p32(at, 0xAA000000u | (uint32_t)cascade_of(v) << 8 | g32(v + 0x388u)); p32(T_BUFFER + 8u, at + 4u); t_passes[cascade_of(v)]++; }
static void f_pass(ppu_context* c) { const uint32_t at = g32(T_BUFFER + 8u); p32(at, 0xCC000000u); p32(T_BUFFER + 8u, at + 4u); to_game(c, 0x00253CF8, f_lists); }
void ps3_indirect_call_to(ppu_context* c, uint32_t f)
{
    switch (f) {
    case F_NEW_VIEW: { const uint32_t v = view_at(4 + t_own_views++), i = (uint32_t)c->gpr[4]; if (t_own_views > 12) exit(3);
        p32(v + V_OWNERS, 1u); p32(v + V_FLAGS, 2u); p32(v + V_CASCADE, i); p32(OWN_VIEWS + 4u * i, v); break; }
    case F_FIT: to_game(c, F_FIT, f_fit); break;
    case F_WALK_VIEW: f_walk_view(c); break;
    default: break;                                     /* room in the buffer, the light's axes, cells' lists, owners, jobs that begin */
    }
}

/* ---- pictures ---- */
static uint32_t rnd(void) { static uint32_t s = 1; s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
static float some(float a, float b) { return a + (b - a) * (float)(rnd() & 0xFFFFu) / 65535.f; }
typedef struct { int pictures, drawn, again, laid; double oldest; float outside; } tally;
static struct { float hull[16][4], scissor[4], fit[2]; int n; double at; int have; } K;      /* the kept map: its opened outline and rectangle */

static void things_move(void)
{
    for (int i = 0; i < 40; i++) {
        uint8_t* e = vm_base + T_CHUNK + ENTRY * i;
        if (i % 4 == 0) { const float x = bef(e + 24 + 36) + 30.f; w32(e + 24 + 36, bits(x)); }
    }
}
static void camera_is(void)
{
    const float f[3] = { cosf(t_yaw), sinf(t_yaw), 0.f }, r[3] = { sinf(t_yaw), -cosf(t_yaw), 0.f }, up[3] = { 0, 0, 1 };
    for (uint32_t k = 0; k < 3u; k++) {
        pf(T_CAMERA + 0x180u + 16u * k, r[k] / 0.8f); pf(T_CAMERA + 0x184u + 16u * k, up[k] / 0.45f); pf(T_CAMERA + 0x188u + 16u * k, f[k]); pf(T_CAMERA + 0x18Cu + 16u * k, f[k]);
        pf(T_CAMERA + 0x1B0u + 4u * k, 0.f); pf(T_CAMERA + 0x170u + 4u * k, t_eye[k]); pf(T_CAMERA + V_EYE + 4u * k, t_eye[k]);
    }
    pf(T_CAMERA + 0x1BCu, 0.f); pf(T_CAMERA + V_DETAIL, 1.f);
}
/* who is listed for the walk beside the still map: what moves or is new, and the hidden ones that can move (they are there at once when shown) */
static int listed(void)
{
    int n = (int)S.n_state[MOVING] + (int)S.n_state[NEW];
    for (int i = 0; i < S.top; i++) n += S.state[i] == HIDDEN && S.it[i].by_flag && S.it[i].cell == 0;
    return n;
}
static void picture(ppu_context* c, tally* t)
{
    t_pictures++; t->pictures++;
    camera_is(); things_move();
    memset(t_walks, 0, sizeof t_walks); memset(t_walked, 0, sizeof t_walked); memset(t_passes, 0, sizeof t_passes);
    p32(T_BUFFER + 8u, T_WORDS);
    for (int i = 2; i < 4; i++) {
        c->gpr[3] = view_at(i); c->gpr[4] = T_LIGHT; c->gpr[5] = T_CAMERA;
        to_game(c, F_FIT, f_fit);
        if (!(c->gpr[3] & 1u)) BAD("no fit");
        c->gpr[3] = SCENE; c->gpr[4] = view_at(i); c->gpr[5] = T_LIGHT;
        to_game(c, 0x002541E8, f_kick);
    }
    for (int i = 2; i < 4; i++) {
        const uint32_t from = g32(T_BUFFER + 8u);
        c->gpr[3] = view_at(i);
        to_game(c, 0x00254900, f_pass);
        int keep = 0, serve_ = 0, lay = 0, draws = 0;
        for (uint32_t a = from; a < g32(T_BUFFER + 8u); a += 4u) {
            const uint32_t w = g32(a);
            if (w == 0x1FF0u) { keep++; g_shc_saves++; g_shc_pins++; }
            if (w == 0x1FF4u) { serve_++; g_shc_restores++; g_shc_restore_hits++; }
            if (w == 0x00080100u && g32(a + 4u) == SHST_TOKEN) lay += t_sent[g32(a + 8u) & 255u].op == SHST_LAY;
            if (w >> 24 == 0xAAu && (w >> 8 & 255u) == (uint32_t)i) draws++;
            if (w >> 24 == 0u) a += w >> 18 << 2;       /* a command's numbers are no commands */
        }
        if (draws != 1) BAD("cascade %d has %d passes", i, draws);
        if (i == 2) { if (keep || serve_) BAD("the wrong cascade is kept"); if (S.c[1].now && (!lay || !t_walks[2])) BAD("cascade 2 lacks its still map or its walk"); continue; }
        const uint32_t v = view_at(3);
        if (keep && serve_) BAD("kept and served at once");
        if (serve_) {
            t->again++;
            if (lay || t_walks[3] || t_walks[4] > (S.c[1].now ? 2 : 0) + (S.c[0].now ? 0 : 9)) BAD("work for a map that is shown again: laid %d, walks %d, own %d", lay, t_walks[3], t_walks[4]);
            if (!K.have) { BAD("shown again, but never kept"); continue; }
            if (t_reader[0] != K.fit[0] || t_reader[1] != K.fit[1]) BAD("the readers look with another matrix than the map's");
            if (t_now - K.at > t->oldest) t->oldest = t_now - K.at;
            /* all this picture shows against what the map was made for */
            for (int q = 0; q < t_hull_n[1]; q++) for (int z = 0; z < 8; z++) {
                const float* p0 = t_hull[1][q]; const float* p1 = t_hull[1][(q + 1) % t_hull_n[1]];
                const float a = p0[0] + (p1[0] - p0[0]) * (float)z / 8.f, b = p0[1] + (p1[1] - p0[1]) * (float)z / 8.f;
                float out = 0.f;
                for (int e = 0; e < K.n; e++) out = fmaxf(out, (K.hull[e][2] - a * K.hull[e][0] - b * K.hull[e][1]) * 1024.f / 39000.f);
                const float x = gf(v + V_FIT) * a / kX[0] + gf(v + V_FIT + 48u), y = -b * 2.f / 39000.f + gf(v + V_FIT + 52u);
                out = fmaxf(out, 512.f * fmaxf(fmaxf(K.scissor[0] - x, x - K.scissor[2]), fmaxf(K.scissor[1] - y, y - K.scissor[3])));
                if (out > t->outside) t->outside = out;
            }
            continue;
        }
        t->drawn++; t->laid += lay;
        if (S.c[0].now && (lay != 1 || t_walks[3] != 1 || t_walked[3] != listed())) BAD("a drawn map: laid %d, walks %d, %d things of %d", lay, t_walks[3], t_walked[3], listed());
        K.have = keep;
        if (keep) {
            const uint32_t a = g32(v + V_PLANES); K.n = (int)g32(v + V_PLANES + 4u); K.at = t_now;
            for (int e = 0; e < K.n; e++) { const float q[3] = { gf(a + 32u * e), gf(a + 32u * e + 4u), gf(a + 32u * e + 8u) }; K.hull[e][0] = dot3(q, kX); K.hull[e][1] = dot3(q, kY); K.hull[e][2] = gf(a + 32u * e + 12u); }
            K.scissor[0] = gf(v + V_BOUNDS); K.scissor[1] = gf(v + V_BOUNDS + 4u); K.scissor[2] = gf(v + V_BOUNDS + 16u); K.scissor[3] = gf(v + V_BOUNDS + 20u);
            K.fit[0] = gf(v + V_FIT + 48u); K.fit[1] = gf(v + V_FIT + 52u);
        }
    }
    managers_back(c);
}

/* what the game's writers of an object's bit 0x40 do (0x112980, 0x1128F8 ...): the bit, then their common end */
static void f_pieces(ppu_context* c) { (void)c; }
static void piece(ppu_context* c, int i, int hidden, int told, uint32_t from)
{
    uint8_t* const o = vm_base + T_THINGS + 64 * i + 32;
    *o = (uint8_t)(hidden ? *o | 0x40u : *o & ~0x40u);
    c->gpr[3] = T_THINGS + 64u * (uint32_t)i; c->lr = from;
    if (told) to_game(c, 0x00112058, f_pieces);
}
static int pictures_until(ppu_context* c, int i, int state, int most)
{
    static tally t;
    for (int n = 1; n <= most; n++) { t_now += 1.0 / 60.0; picture(c, &t); if (S.state[S.cells[0].item[i]] == state) return n; }
    return 0;
}
static void pieces(ppu_context* c)
{
    const double hz = S.guard_hz;
    S.guard_hz = 1e-9;
    int n = 0;
    for (int i = 1; i < 40; i++) {
        if (i % 4 == 0) continue;
        if (S.state[S.cells[0].item[i]] != STILL) { BAD("thing %d does not stand", i); continue; }
        piece(c, i, 1, 1, 0x0027FF68u); if ((n = pictures_until(c, i, HIDDEN, 40)) != 1) BAD("thing %d hidden: seen after %d pictures", i, n);
        piece(c, i, 0, 1, 0x0027FFA0u); if ((n = pictures_until(c, i, STILL, 40)) != 1) BAD("thing %d shown: seen after %d pictures", i, n);
    }
    const uint32_t said = S.event_n;
    piece(c, 1, 1, 1, 0x00114084u); if (S.event_n != said) BAD("a thing that is only being made is told");
    if (pictures_until(c, 1, HIDDEN, 40)) BAD("seen without being told: this test proves nothing");
    piece(c, 1, 0, 1, 0x0027FFA0u); pictures_until(c, 1, STILL, 2);
    /* a part of the city streams in: hundreds of things nobody knows yet, a piece hidden and one shown in each */
    for (uint32_t k = 0; k < 600u; k++) { c->gpr[3] = 0x02000000u + k / 2u * 512u; c->lr = 0x0027FFE0u; to_game(c, 0x00112058, f_pieces); }
    if (S.event_n - S.event_done != PIECES_TOLD) BAD("%u told of 600", S.event_n - S.event_done);
    static tally t; t_now += 1.0 / 60.0; picture(c, &t);
    if (S.sweep || S.event_n != S.event_done) BAD("everything is asked again");
    S.guard_hz = hz;
    printf("pieces hidden and shown: seen in the next picture; without the hook not once in 40 (the guard asleep)\n");
}

int main(void)
{
    vm_base = calloc(0x0F000000u, 1);
    if (!vm_base) return 2;
    static ppu_context c;
    c.thread_id = 1;
    pf(SETTINGS, 20000.f); p32(SETTINGS + 4u, 4u); p32(SETTINGS + 8u, 1024u);
    for (uint32_t i = 0; i < 7u; i++) pf(DISTANCES + 4u * i, 1000.f * (float)(i + 1u));
    pf(HEIGHT_COUNTS, 1.f);
    p32(T_LIGHT + L_KIND, T_KIND);
    p32(COMMANDS, T_BUFFER); p32(T_BUFFER, T_WORDS); p32(T_BUFFER + 4u, T_WORDS + 0x10000u);
    for (int i = 0; i < 4; i++) { const uint32_t v = view_at(i); p32(v + V_FLAGS, 2u); p32(v + V_CASCADE, (uint32_t)i); p32(v + V_CAMERA, T_CAMERA); p32(v + 0x384u, T_GROUPS); p32(v + 0x388u, 1u); }
    p32(T_GROUPS, T_GROUPS + 0x100u);                   /* one group of materials without a list left */
    /* 40 things, a box with one caster each; every fourth one moves */
    p32(SCENE, MOVERS); p32(MOVERS + LIST, T_ARRAY); p32(MOVERS + LIST + 4u, 1u); p32(T_ARRAY, T_CHUNK); p32(MOVERS + LIST + LIST_LAST, T_CHUNK); p32(MOVERS + LIST + LIST_SIZE, 40u * ENTRY);
    static const uint8_t box_[20] = { 1, 0, 0, 8, 6, 0, 0, 0, 6, 2, 2, 2, 7, 0, 0x40, 0, 0, 1, 0, 0 };
    memcpy(vm_base + T_COMMANDS, box_, 20);
    for (uint32_t i = 0; i < 40u; i++) {
        uint8_t* e = vm_base + T_CHUNK + ENTRY * i;
        e[0] = 11; w32(e + 4, T_COMMANDS); w32(e + 8, 20u); w32(e + 12, T_THINGS + 64u * i); w32(e + 16, T_THINGS + 64u * i + 32u); w32(e + 20, 0u);
        for (int k = 0; k < 3; k++) w32(e + 24 + 16 * k, 0x3F800000u);
        w32(e + 60, bits(some(-20000.f, 20000.f))); w32(e + 64, bits(some(-20000.f, 20000.f)));
        p32(T_THINGS + 64u * i + 32u + 12u, T_JOINTS + 64u * i);
    }
    inf1_shadowcache_install(); inf1_shadowstill_install();
    if (S.level != 2) { printf("not installed\n"); return 1; }
    ps3_setting_fn hz = ps3_setting_applier("PS3_PC_SHADOW_FAR_HZ");

    static const struct { double fps, hz; float walk, turn; } kRun[] = {        /* cm and degrees a second */
        { 60, 30, 600, 20 }, { 24, 30, 600, 40 }, { 30, 30, 600, 40 }, { 40, 30, 600, 40 }, { 60, 30, 600, 40 }, { 72, 30, 600, 40 }, { 90, 30, 3000, 40 }, { 120, 30, 600, 40 }, { 144, 30, 3000, 90 },
        { 240, 30, 600, 90 }, { 300, 30, 600, 200 }, { 30, 20, 600, 40 }, { 33, 20, 600, 40 }, { 45, 20, 600, 40 }, { 60, 20, 600, 40 }, { 144, 20, 600, 40 }, { 60, 0, 600, 40 }, { 60, 30, 3000, 200 }, { 60, 30, 0, 0 } };
    printf("pictures  maps  walk  turn |  maps/s  shown again  oldest ms  outside, texels\n");
    for (unsigned r = 0; r < sizeof kRun / sizeof kRun[0]; r++) {
        char text[16]; snprintf(text, sizeof text, "%g", kRun[r].hz); hz(text);
        tally warm = { 0 }, t = { 0 };
        const int bad = t_bad;
        float turn = kRun[r].turn;
        for (int i = 0, n = (int)(12 * kRun[r].fps); i < n; i++) {
            const double d = (1.0 + (double)some(-0.06f, 0.06f)) / kRun[r].fps;
            t_now += d; t_yaw += turn * 0.0174533f * (float)d; t_eye[0] += kRun[r].walk * cosf(t_yaw) * (float)d; t_eye[1] += kRun[r].walk * sinf(t_yaw) * (float)d;
            if (rnd() % 97u == 0u) turn = -turn;
            picture(&c, i < 2 * kRun[r].fps || (!r && i < 300) ? &warm : &t);
            if (S.off) { printf("still maps went off\n"); return 1; }
        }
        const double seconds = t.pictures / kRun[r].fps, rate = t.drawn / seconds;
        printf("%8.0f %5.0f %5.0f %5.0f | %7.1f  %11d  %9.1f  %6.2f%s\n", kRun[r].fps, kRun[r].hz, (double)kRun[r].walk, (double)kRun[r].turn, rate, t.again, 1e3 * t.oldest, (double)t.outside, t_bad > bad ? "   <- WRONG" : "");
        if (!S.c[0].now || !S.c[1].now) BAD("the still maps are not in use");
        if (kRun[r].hz == 0 || kRun[r].fps <= 1.7 * kRun[r].hz) { if (t.again) BAD("a slow game does not get a map a picture"); }
        else {
            if (t.oldest > 1.15 / kRun[r].hz) BAD("a map was shown for too long");
            if (kRun[r].turn <= 40 && rate > 1.25 * kRun[r].hz) BAD("more maps than asked for");
            if (rate < (kRun[r].fps < 2 * kRun[r].hz ? 0.7 : 0.85) * kRun[r].hz) BAD("fewer maps than asked for");
            if (t.outside > 4.5f) BAD("this picture shows more than the map was made for");
        }
        if (t.again + t.drawn != t.pictures) BAD("pictures without either");
    }
    pieces(&c);
    printf(t_bad ? "%d WRONG\n" : "all right\n", t_bad);
    return t_bad != 0;
}
