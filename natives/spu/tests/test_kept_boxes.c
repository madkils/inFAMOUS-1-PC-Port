/* The boxes that are kept of the scene's lists (../kept_boxes.h, ../draw_walk.h): made-up lists with gaps, looked at from many places, with
 * changes in between. No game. Flags as in test_draw_walk.c, and natives/spu/kept_boxes.c;   t.exe [rounds] [seconds with threads]
 *   told        lines get another matrix, come and go, whole lists are made anew, and it is told: the same items in the same order as one at a time
 *   not told    somebody writes a line and says nothing: found within 128 walks
 *   threads     three walk while one writes and tells; when it is quiet again, the items have to be right */
#include <stdint.h>
#include "damaged.h"
#define main static other_test
#include "test_draw_walk.c"
#undef main

enum { CHUNKS = 6, MODELS = 200, THIRD_PASS = 190 };     /* the models from THIRD_PASS on have items for the third pass */
static int s_third;                                     /* lines may lead to those */
static made s_model[MODELS];
static uint32_t s_chunk[CHUNKS];
static void line_gap(uint8_t* p) { p[0] = 0; w16(p + 2, 72); w32(p + 4, rnd(128)); }
static void line_thing(uint8_t* p)
{
    const made m = s_model[rnd(s_third ? MODELS : THIRD_PASS)];
    w32(p + 4, m.ea); w32(p + 8, rnd(40) ? m.size : 0);
    w32(p + 16, 0x100000u + 32u * rnd(5000)); w32(p + 20, rnd(1000));
    matrix_at(p + 24, s_far);
    if (rnd(300) == 0) wf(p + 24, rnd(2) ? 1e7f : NAN);
    p[0] = INSTANCE;
}
static void chunk_make(int c, uint32_t of_100)
{
    uint8_t* const p = s_mem + s_chunk[c];
    for (uint32_t i = 0; i < KEPT_LINES; i++) if (rnd(100) < of_100) line_thing(p + KEPT_LINE * i); else line_gap(p + KEPT_LINE * i);
    if (!c) return;
    memset(p, 0, KEPT_LINE);
    p[0] = INSTANCE; w32(p + 4, s_chunk[c - 1]); w32(p + 8, KEPT_CHUNK);
    memcpy(p + 24, UNIT, sizeof UNIT);
}
/* one change; told = 0: nobody hears of it */
static void change(int told)
{
    const int c = (int)rnd(CHUNKS);
    const uint32_t i = 1 + rnd(KEPT_LINES - 1), what = rnd(100);
    uint8_t* const p = s_mem + s_chunk[c] + KEPT_LINE * i;
    if (what < 80 && p[0] == INSTANCE) { matrix_at(p + 24, s_far); if (told) kept_boxes_line(s_chunk[c], i); return; }
    if (what < 98 || !told) { if (p[0] == INSTANCE) line_gap(p); else line_thing(p); }
    else chunk_make(c, 5 + rnd(95));
    if (told) kept_boxes_anew(s_chunk[c]);
}
static void view(uint8_t* par, uint8_t* planes)
{
    const float cam[3] = { rndf(-3000, 3000), rndf(-3000, 3000), rndf(-200, 200) }, to = rndf(0, 6.28f), wide = rndf(0.2f, 1.2f), d[2] = { cosf(to), sinf(to) };
    const float n[6][3] = { { d[0] * sinf(wide) - d[1] * cosf(wide), d[1] * sinf(wide) + d[0] * cosf(wide), 0 }, { d[0] * sinf(wide) + d[1] * cosf(wide), d[1] * sinf(wide) - d[0] * cosf(wide), 0 },
                            { d[0] * 0.5f, d[1] * 0.5f, 0.866f }, { d[0] * 0.5f, d[1] * 0.5f, -0.866f }, { d[0], d[1], 0 }, { -d[0], -d[1], 0 } };
    const uint32_t n_planes = 4 + rnd(3);
    memset(par, 0, P_FIRST_PLANE);
    for (uint32_t i = 0; i < n_planes; i++) {
        for (int k = 0; k < 3; k++) wf(planes + 32 * i + 4 * k, n[i][k]);
        wf(planes + 32 * i + 12, n[i][0] * cam[0] + n[i][1] * cam[1] + n[i][2] * cam[2] - (i == 5 ? 5000.0f : 0.0f));
        w32(planes + 32 * i + 16, i == 4 && n_planes > 5 && rnd(2) ? 1 : 0);
        w32(planes + 32 * i + 20, i + 1 < n_planes ? 1 : 0);
    }
    for (int k = 0; k < 3; k++) wf(par + P_CAMERA + 4 * k, cam[k]);
    w32(par + P_PLANES, n_planes); w32(par + P_FLAGS, 1u << rnd(3)); w16(par + P_STRIDE, 32);
    for (int i = 0; i < LEVELS; i++) wf(par + P_DISTANCE + 4 * i, 200.0f * (float)(1 << i) / 4.0f);
    wf(par + P_Z_SCALE, 0.7f);
}
static void look_from(output* to, const uint8_t* par, const uint8_t* planes, int kept)
{
    walk w;
    w.room = walk_room_get();
    w.user = to; w.mem = kept ? s_mem : NULL; w.fetch = one; w.arrive = arrive; w.write = keep; w.at_once = w.gaps = w.kept = kept;
    w.first = kept ? s_chunk[CHUNKS - 1] : 0;
    to->n = 0;
    slot s[2];
    if (walk_begin(&w, par, planes, 0)) walk_all(&w, s, s_mem + s_chunk[CHUNKS - 1], KEPT_CHUNK);
}
static int same(const output* a, const output* b) { return a->n == b->n && !memcmp(a->it, b->it, 12u * a->n); }

static volatile LONG s_stop;
static uint8_t s_par[64][P_FIRST_PLANE], s_planes[64][PLANE_SIZE * 8];
static uint64_t s_walked[3];
static DWORD WINAPI walker(void* which)
{
    _mm_setcsr(_mm_getcsr() | SPU_MXCSR_RZFZ);
    output o = { malloc(12u * OUT_MAX), 0 };
    for (uint32_t i = 0; !s_stop; i++) { look_from(&o, s_par[(i * 7 + (uint32_t)(uintptr_t)which) & 63], s_planes[(i * 7 + (uint32_t)(uintptr_t)which) & 63], 1); s_walked[(uintptr_t)which]++; }
    free(o.it);
    return 0;
}

int main(int argc, char** argv)
{
    const int rounds = argc > 1 ? atoi(argv[1]) : 4000, seconds = argc > 2 ? atoi(argv[2]) : 2;
    int bad = 0, slowest = 0, never = 0;
    uint64_t items = 0;
    s_mem = _mm_malloc(MEMORY, 65536);
    memset(s_mem, 0, MEMORY);
    memset(g_vm_page_bitmap, 0xFF, sizeof g_vm_page_bitmap);
    _mm_setcsr(_mm_getcsr() | SPU_MXCSR_RZFZ);
    g_kept_on = 1;
    s_seed = 5; s_end = FIRST; s_far = 4000.0f; s_odd = 0;
    for (int i = 0; i < MODELS; i++) { s_item_pass = (i < THIRD_PASS ? 1 + rnd(3) : 4) << 13; s_model[i] = thing(2); }
    for (int c = 0; c < CHUNKS; c++) { s_chunk[c] = s_end = (s_end + 127) & ~127u; s_end += KEPT_CHUNK; }
    for (int c = 0; c < CHUNKS; c++) { chunk_make(c, c == 0 ? 100 : 10 + 15 * (uint32_t)c); kept_boxes_anew(s_chunk[c]); }
    output a = { malloc(12u * OUT_MAX), 0 }, b = { malloc(12u * OUT_MAX), 0 };
    uint8_t par[P_FIRST_PLANE], planes[PLANE_SIZE * 8] = { 0 };

    for (int r = 0; r < rounds; r++) {
        if (r % 100 == 0) {                             /* for a while nothing is for the third pass */
            s_third = r / 100 & 1;
            for (int c = 0; c < CHUNKS; c++) { chunk_make(c, 10 + 15 * (uint32_t)c); kept_boxes_anew(s_chunk[c]); }
        }
        for (uint32_t k = rnd(3) ? rnd(12) : 0; k--;) change(1);
        view(par, planes);
        look_from(&a, par, planes, 0);
        look_from(&b, par, planes, 1);
        items += a.n;
        if (!same(&a, &b)) {
            uint64_t lost = 0, more = 0;
            const uint32_t n = b.n;
            compare(&a, &b, 1, &lost, &more);
            /* (a box that is all in view is not asked again for what is in it: more is allowed only where a box does not hold what is in it) */
            if (bad++ < 8) printf("  round %d: %u items instead of %u, %llu lost, %llu too many\n", r, n, a.n, (unsigned long long)lost, (unsigned long long)more);
        }
    }
    printf("[%s] told: %d rounds, %llu items, %d differ; %u lists walked by kept boxes, %u without, %u walks not begun; %u lists and %u lines renewed, %u found that nobody told\n", bad || s_kept_found ? "FAIL" : "ok",
           rounds, (unsigned long long)items, bad, s_kept_walks, s_kept_old, s_kept_empty, s_kept_renewed, s_kept_lines, s_kept_found);
    bad += s_kept_found != 0;
    s_third = 1;

    s_kept_said = 8;                                    /* (no lines about them here) */
    uint32_t wrong_walks = 0;
    for (int r = 0; r < rounds / 10; r++) {
        change(0);
        int k = 0, last = 0;
        const uint32_t before = s_kept_found;
        for (; k < 128; k++) {
            view(par, planes);
            look_from(&a, par, planes, 0);
            look_from(&b, par, planes, 1);
            if (!same(&a, &b)) { last = k + 1; wrong_walks++; }
        }
        if (last > slowest) slowest = last;
        view(par, planes);
        if (s_kept_found == before) never++;            /* (a line that is written as it was, or one without a box that got another matrix) */
    }
    printf("[%s] not told: %d changes, the last wrong walk was the %dth after one (at most 128), %u walks wrong of %d; %d changes made no difference to a box\n", slowest >= 128 ? "FAIL" : "ok", rounds / 10,
           slowest, wrong_walks, rounds / 10 * 128, never);
    bad += slowest >= 128;

    for (int i = 0; i < 64; i++) view(s_par[i], s_planes[i]);
    s_third = 0;
    for (int c = 0; c < CHUNKS; c++) { chunk_make(c, 40); kept_boxes_anew(s_chunk[c]); }
    HANDLE t[3];
    for (uintptr_t i = 0; i < 3; i++) t[i] = CreateThread(NULL, 0, walker, (void*)i, 0, NULL);
    int wrong = 0, checks = 0;
    const uint64_t end = GetTickCount64() + 1000u * (uint32_t)seconds;
    uint32_t old = s_kept_old, found = s_kept_found;
    while (GetTickCount64() < end) {
        s_third = rnd(8) == 0;                          /* (a line for the third pass now and then) */
        for (uint32_t k = 200; k--;) change(1);
        for (int k = 0; k < 4; k++) {                   /* nothing is written now */
            const uint32_t v = rnd(64);
            look_from(&a, s_par[v], s_planes[v], 0);
            look_from(&b, s_par[v], s_planes[v], 1);
            checks++;
            if (!same(&a, &b)) wrong++;
        }
    }
    s_stop = 1;
    WaitForMultipleObjects(3, t, TRUE, INFINITE);
    printf("[%s] threads: %d of %d walks wrong while nothing was written; %llu other walks, %u lists walked as before because somebody renewed them, %u found that nobody told (a line that was being written)\n", wrong ? "FAIL" : "ok", wrong, checks,
           (unsigned long long)(s_walked[0] + s_walked[1] + s_walked[2]), s_kept_old - old, s_kept_found - found);
    return bad || wrong;
}
