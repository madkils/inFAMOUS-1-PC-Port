/* The scene walk (../draw_walk.h) on made-up trees: many instances at a time against one at a time. The items have to be the same, in
 * the same order, also where boxes end exactly at a wall that hides things (the second half of the rounds: nothing is turned, and the
 * planes go through the sides of boxes). No game.
 *   clang -std=gnu17 -O2 -march=x86-64-v2 -DPS3_GAME_MODULE -DSPU_FLOAT_RZ_ONLY=1 -DSPU_LS_FASTPATH=1 -D_CRT_SECURE_NO_WARNINGS -Iengine/include
 *         -Iengine/runtime/spu natives/spu/tests/test_draw_walk.c -o t.exe && t.exe          (and once with x86-64-v3) */
#include "../draw_walk.h"
#include <math.h>
#include <time.h>

unsigned char g_vm_page_bitmap[65536 / 8];
volatile int g_spu_jobrec_mode;
int (spu_native_ea_ok)(uint32_t ea, uint32_t size) { (void)ea; (void)size; return 0; }
static const pc_city_host* s_city;                       /* (test_draw_walk_city.c has one) */
const pc_city_host* pc_city_host_table(void) { return s_city; }

enum { MEMORY = 48 << 20, FIRST = 0x20000, OUT_MAX = 1 << 20 };
static uint8_t* s_mem;
static uint32_t s_end;
static uint32_t s_seed = 1;
static uint32_t rnd(uint32_t n) { s_seed = s_seed * 1664525u + 1013904223u; return (uint32_t)((uint64_t)s_seed * n >> 32); }
static float rndf(float lo, float hi) { return lo + (hi - lo) * (float)rnd(1u << 24) / (float)(1u << 24); }
static void w32(uint8_t* p, uint32_t v) { v = __builtin_bswap32(v); memcpy(p, &v, 4); }
static void w16(uint8_t* p, uint32_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void wf(uint8_t* p, float f) { uint32_t v; memcpy(&v, &f, 4); w32(p, v); }

typedef struct made { uint32_t ea, size; int open; float lo[3], hi[3]; } made;       /* open: no box holds all of it. Else: what it takes up */
static uint32_t s_item;
static float s_far = 6000.0f;      /* how far apart the things are */
static int s_odd = 1;               /* now and then an empty instance, a number past the bounds */
static int s_loose;                 /* boxes need not hold what is in them (in the game they do) */
static int s_flat;                  /* nothing is turned or made larger, and the sides of boxes are kept: */
static float s_side[64][3];
static uint32_t s_sides;
static uint32_t s_item_pass = 0x2000;                   /* the passes an item is for: the upper three of its 16 bits */
static uint8_t* item_at(uint8_t* p) { p[0] = 7; p[1] = (uint8_t)rnd(120); w16(p + 2, s_item_pass | rnd(64)); w32(p + 4, ++s_item); return p + 8; }
static uint8_t* box_at(uint8_t* p)
{
    p[0] = (uint8_t)rnd(4);
    for (int i = 1; i < 4; i++) p[i] = (uint8_t)rnd(256);
    p[4] = (uint8_t)rnd(5);
    for (int i = 5; i < 8; i++) p[i] = (uint8_t)rnd(200);
    return p + 8;
}
static void box_bounds(const uint8_t* p, float lo[3], float hi[3])
{
    for (int i = 0; i < 3; i++) {
        const float c = (float)((int)(int8_t)p[1 + i] * (1 << p[0])), h = (float)(p[5 + i] << p[4]);
        lo[i] = c - h; hi[i] = c + h;
    }
}
/* the box at p, made larger until it holds m */
static void box_around(uint8_t* p, const made* m)
{
    float lo[3], hi[3];
    box_bounds(p, lo, hi);
    int in = 1;
    for (int i = 0; i < 3; i++) { in &= m->lo[i] >= lo[i] && m->hi[i] <= hi[i]; lo[i] = fminf(lo[i], m->lo[i]); hi[i] = fmaxf(hi[i], m->hi[i]); }
    if (in) return;
    for (int s = 0;; s++) {
        const float u = (float)(1 << s);
        int fits = 1;
        for (int i = 0; i < 3; i++) {
            const float c = roundf((lo[i] + hi[i]) * 0.5f / u), h = ceilf(fmaxf(hi[i] - c * u, c * u - lo[i]) / u);
            fits &= fabsf(c) <= 127.0f && h <= 255.0f;
            if (fits) { p[1 + i] = (uint8_t)(int8_t)c; p[5 + i] = (uint8_t)h; }
        }
        if (fits) { p[0] = p[4] = (uint8_t)s; return; }
    }
}
/* a thing: a box around it, a distance, items, some of them in a node of their own; now and then something unusual */
static made thing(int depth);
static made list_of(int n, int depth);
static made thing(int depth)
{
    made near_ = { 0 };
    if (depth && rnd(3) == 0) near_ = depth > 1 && rnd(4) == 0 ? list_of(1 + (int)rnd(9), depth - 1) : thing(depth - 1);
    const uint32_t ea = s_end;
    uint8_t *const from = s_mem + ea, *p = from, *box = NULL, *step = NULL;
    if ((!s_odd || rnd(12)) && (s_loose || !near_.open)) { box = p; p[0] = 1; box_at(p + 4); if (near_.size && !s_loose) box_around(p + 4, &near_); p += 12; }
    if (rnd(2)) { p[0] = 3; p[1] = (uint8_t)rnd(7); w16(p + 2, rnd(400)); w16(p + 4, rnd(400)); w16(p + 6, rnd(400)); w16(p + 8, 8); p += 12; p = item_at(p); step = p; }
    if (near_.size) { p[0] = 5; p[1] = (uint8_t)rnd(7); w16(p + 2, rnd(100)); w16(p + 4, rnd(100)); w16(p + 6, rnd(100)); w16(p + 8, near_.size);
                      w32(p + 12, near_.ea); w32(p + 16, near_.ea); w16(p + 20, near_.size); p += 24; }
    for (uint32_t i = 1 + rnd(5); i; i--) p = item_at(p);
    if (box) w16(box + 2, (uint32_t)((step && !rnd(20) ? step : p) - box) - 12u);
    const uint32_t size = (uint32_t)(p - from);
    s_end = (ea + size + 15u) & ~15u;
    made m = { ea, size, .open = !box || 12u + be16(box + 2) < size };
    if (box) box_bounds(box + 4, m.lo, m.hi);
    return m;
}
static void matrix_at(uint8_t* p, float far_)
{
    const float a = rndf(0, 6.28f), b = rndf(0, 6.28f), s = rndf(0.5f, 2.0f), ca = cosf(a) * s, sa = sinf(a) * s, cb = cosf(b), sb = sinf(b);
    if (s_flat) {
        for (int i = 0; i < 9; i++) wf(p + 4 * i, i % 4 ? 0.0f : 1.0f);
        for (int i = 0; i < 3; i++) wf(p + 36 + 4 * i, (float)((int)rnd(2 * (uint32_t)far_) - (int)far_) * 0.1f);
        return;
    }
    const float m[12] = { ca, sa, 0, -sa * cb, ca * cb, sb * s, sa * sb, -ca * sb, cb * s, rndf(-far_, far_), rndf(-far_, far_), rndf(-far_ / 8, far_ / 8) };
    for (int i = 0; i < 12; i++) wf(p + 4 * i, m[i]);
}
static made list_of(int n, int depth)
{
    made* t = malloc(sizeof *t * (size_t)n);
    for (int i = 0; i < n; i++) t[i] = i && rnd(3) == 0 ? t[rnd((uint32_t)i)] : thing(depth);
    const uint32_t ea = s_end;
    uint8_t* p = s_mem + ea;
    made all = { ea, 72u * (uint32_t)n, 0, { 1e9f, 1e9f, 1e9f }, { -1e9f, -1e9f, -1e9f } };
    for (int i = 0; i < n; i++) {
        p[0] = 11;
        w32(p + 4, t[i].ea); w32(p + 8, s_odd && !rnd(40) ? 0 : t[i].size);
        w32(p + 16, 0x100000u + 32u * rnd(5000)); w32(p + 20, rnd(1000));
        matrix_at(p + 24, depth > 2 ? s_far : 200.0f);
        if (s_odd && !s_flat && rnd(300) == 0) wf(p + 24, rnd(2) ? 1e7f : NAN);     /* numbers past the bounds: the exact way */
        float m[12];
        for (int k = 0; k < 12; k++) { const uint32_t v = be32(p + 24 + 4 * k); memcpy(&m[k], &v, 4); if (!(fabsf(m[k]) < 1e5f)) all.open = 1; }
        all.open |= t[i].open;
        for (int k = 0; k < 3; k++) {
            float mid = m[9 + k], half = 0.0f;
            for (int j = 0; j < 3; j++) { mid += m[3 * j + k] * (t[i].lo[j] + t[i].hi[j]) * 0.5f; half += fabsf(m[3 * j + k]) * (t[i].hi[j] - t[i].lo[j]) * 0.5f; }
            all.lo[k] = fminf(all.lo[k], mid - half); all.hi[k] = fmaxf(all.hi[k], mid + half);
        }
        const uint8_t* const b = s_mem + t[i].ea;
        if (s_flat && b[0] == 1 && depth > 2 && rnd(4) == 0) {           /* a side of its box, in the world */
            const uint32_t k = rnd(3);
            float at; uint32_t v; memcpy(&v, p + 60 + 4 * k, 4); v = __builtin_bswap32(v); memcpy(&at, &v, 4);
            const float c = (float)(int8_t)b[5 + k] * (float)(1 << b[4]), h = (float)b[9 + k] * (float)(1 << b[8]);
            float* const to = s_side[s_sides++ & 63];
            to[0] = (float)k; to[1] = rnd(2) ? 1.0f : -1.0f; to[2] = to[1] * at + to[1] * c + h;
            to[2] += fabsf(to[2]) * 0x1p-22f * (float)((int)rnd(9) - 4);     /* a hair to one side or the other */
        }
        p += 72;
    }
    free(t);
    s_end = (ea + all.size + 15u) & ~15u;
    return all;
}

typedef struct output { uint32_t (*it)[3]; uint32_t n; } output;
static void keep(walk* w)
{
    output* const o = w->user;
    for (uint32_t i = 0; i < w->count && o->n < OUT_MAX; i++) memcpy(o->it[o->n++], w->room->items[i].w, 12);
    w->count = 0;
    memset(w->per_key, 0, sizeof w->per_key);
}
static void one(walk* w, slot* s, uint32_t ea, uint32_t size) { (void)w; (void)size; s->p = s_mem + ea; }
static void arrive(walk* w, slot* s) { (void)w; (void)s; }

/* how: WAY_MEMORY nodes read where they are (instances eight at a time), WAY_AT_ONCE the planes for all of them at once, and nothing asked
 * inside a box that is all in view. 0 = one at a time, as the PS3 */
enum { WAY_MEMORY = 1, WAY_AT_ONCE = 2, WAYS = 4 };
static void go(output* to, const uint8_t* par, const uint8_t* planes, made first, int how)
{
    walk w;
    w.room = walk_room_get();
    w.user = to; w.mem = how & WAY_MEMORY ? s_mem : NULL; w.fetch = one; w.arrive = arrive; w.write = keep; w.at_once = (how & WAY_AT_ONCE) != 0; w.gaps = (how & WAY_MEMORY) != 0; w.kept = 0; w.first = 0;
    to->n = 0;
    slot s[2];
    if (walk_begin(&w, par, planes, 0)) walk_all(&w, s, s_mem + first.ea, first.size);
}

static int by_item(const void* a, const void* b) { return memcmp(a, b, 12); }
/* the items of b that a has not, and the other way round. any_order: a thing too many moves those behind it: only what is there counts */
static void compare(const output* a, output* b, int any_order, uint64_t* lost, uint64_t* more)
{
    uint32_t i = 0, k = 0, both = 0;
    if (a->n == b->n && !memcmp(a->it, b->it, 12u * a->n)) return;
    uint32_t (*const old)[3] = malloc(12u * a->n + 1);
    memcpy(old, a->it, 12u * a->n);
    if (any_order) { qsort(old, a->n, 12, by_item); qsort(b->it, b->n, 12, by_item); }
    while (i < a->n && k < b->n) {
        const int d = memcmp(old[i], b->it[k], 12);
        if (!d) { i++; k++; both++; }
        else if (any_order && d < 0) i++;
        else k++;
    }
    free(old);
    *lost += a->n - both;
    *more += b->n - both;
}

int main(int argc, char** argv)
{
    static const char* const name[WAYS] = { "one at a time", "eight at a time", "planes at once, by nodes asked for", "planes at once" };
    const int rounds = argc > 1 ? atoi(argv[1]) : 400;
    s_mem = _mm_malloc(MEMORY, 65536);
    memset(g_vm_page_bitmap, 0xFF, sizeof g_vm_page_bitmap);
    _mm_setcsr(_mm_getcsr() | SPU_MXCSR_RZFZ);
    output out[WAYS];
    for (int k = 0; k < WAYS; k++) out[k] = (output){ malloc(12u * OUT_MAX), 0 };
    uint64_t items = 0, lost[2][WAYS] = { { 0 } }, more[2][WAYS] = { { 0 } }, cycles[WAYS] = { 0 };
    int bad = 0;
    for (int r = 0; r < rounds; r++) {
        s_seed = (uint32_t)r * 7919u + 1u; s_end = FIRST; s_item = 0;
        s_loose = r % 8 == 7;
        s_flat = r >= rounds / 2; s_sides = 0;
        const made first = list_of(1 + (int)rnd(300), 3);
        uint8_t par[P_FIRST_PLANE] = { 0 }, planes[PLANE_SIZE * 12] = { 0 };
        /* a view: a pyramid from the camera, and behind its four planes one more or a wall that hides things */
        const float cam[3] = { rndf(-3000, 3000), rndf(-3000, 3000), rndf(-200, 200) }, to = rndf(0, 6.28f), wide = rndf(0.3f, 1.2f);
        const float d[2] = { cosf(to), sinf(to) };
        const float n[6][3] = { { d[0] * sinf(wide) - d[1] * cosf(wide), d[1] * sinf(wide) + d[0] * cosf(wide), 0 },
                                { d[0] * sinf(wide) + d[1] * cosf(wide), d[1] * sinf(wide) - d[0] * cosf(wide), 0 },
                                { d[0] * 0.5f, d[1] * 0.5f, 0.866f }, { d[0] * 0.5f, d[1] * 0.5f, -0.866f },
                                { d[0], d[1], 0 }, { -d[0], -d[1], 0 } };
        const uint32_t n_planes = 4 + rnd(3);
        for (uint32_t i = 0; i < n_planes; i++) {
            for (int k = 0; k < 3; k++) wf(planes + 32 * i + 4 * k, n[i][k]);
            wf(planes + 32 * i + 12, n[i][0] * cam[0] + n[i][1] * cam[1] + n[i][2] * cam[2] - (i == 5 ? 5000.0f : 0.0f));
            w32(planes + 32 * i + 16, i == 4 && n_planes > 5 && rnd(2) ? 1 : 0);
            w32(planes + 32 * i + 20, i + 1 < n_planes ? 1 : 0);
            if (s_flat && s_sides && (i == 3 || i > 3)) {                /* in view only what is on the other side of a box's side */
                const float* const side = s_side[rnd(s_sides < 64 ? s_sides : 64)];
                for (int k = 0; k < 3; k++) wf(planes + 32 * i + 4 * k, k == (int)side[0] ? side[1] : 0.0f);
                wf(planes + 32 * i + 12, side[2]);
            }
        }
        for (int k = 0; k < 3; k++) wf(par + P_CAMERA + 4 * k, cam[k]);
        w32(par + P_PLANES, n_planes); w32(par + P_FLAGS, 1); w16(par + P_STRIDE, 32);
        for (int i = 0; i < LEVELS; i++) wf(par + P_DISTANCE + 4 * i, 200.0f * (float)(1 << i) / 4.0f);
        wf(par + P_Z_SCALE, 0.7f);

        for (int k = 0; k < WAYS; k++) {
            const uint64_t c = __builtin_ia32_rdtsc();
            go(&out[k], par, planes, first, k);
            cycles[k] += __builtin_ia32_rdtsc() - c;
            const uint64_t before = lost[s_loose][k];
            compare(&out[0], &out[k], s_loose, &lost[s_loose][k], &more[s_loose][k]);
            if (lost[s_loose][k] != before && bad++ < 20) printf("  round %d, %s: %u items instead of %u\n", r, name[k], out[k].n, out[0].n);
        }
        items += out[0].n;
    }
    for (int k = 1; k < WAYS; k++) {
        const int ok = !lost[0][k] && !lost[1][k] && !more[0][k] && (!more[1][k] || (k & WAY_AT_ONCE));
        bad += !ok;
        printf("  [%s] %s: %llu lost, %llu too many (must be 0); where boxes do not hold what is in them %llu lost (must be 0), %llu more; %.1f Mcycles\n", ok ? "ok" : "FAIL",
               name[k], (unsigned long long)lost[0][k], (unsigned long long)more[0][k], (unsigned long long)lost[1][k], (unsigned long long)more[1][k], (double)cycles[k] / 1e6);
    }
    printf("  %llu items in %d trees, %s %.1f Mcycles\n", (unsigned long long)items, rounds, name[0], (double)cycles[0] / 1e6);
    return bad != 0;
}
