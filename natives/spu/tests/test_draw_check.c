/* What decides whether an object's matrix is sent again, and the check that tells one matrix more from a wrong draw (../draw_check.h).
 * Made-up worlds (test_draw_list.c), changed in two ways: they lie as far from the origin as the city's end does, and next to an object
 * stands another one in the same place that has it from other numbers. No game. Built as test_draw_list.c, with this file in its place:
 *   clang $F natives/spu/tests/test_draw_check.c a.o d.o -o t.exe && t.exe [worlds]
 * Then each result is damaged (a draw left out, a draw twice, a number of a matrix, the header's count): the check has to see all of it. */
#define REAL_LINES
#include "test_draw_list.c"

unsigned char* g_spu_coh_bitmap;
int spu_coh_is_reserved(uint32_t ea) { (void)ea; return 0; }
#define NB32(p) be32(p)
#include "differ.inc"

static float rf(uint32_t a) { const uint32_t v = be32(s_m + a); float f; memcpy(&f, &v, 4); return f; }

/* The object `twin` of object k: the same place in the world, some of it moved from its own matrix into its parent's. */
static void make_twin(uint32_t k, uint32_t twin)
{
    const uint32_t from_o = A_OBJECT + 32 * k, to_o = A_OBJECT + 32 * twin, pl = A_PLACED + 48 * twin, lo = A_LOCAL + 64 * twin;
    const uint32_t from_pl = be32(s_m + from_o + 8), from_lo = be32(s_m + from_o + 12);
    uint8_t object[32], placed[48], local[64];
    memcpy(object, s_m + from_o, 32); memcpy(placed, s_m + from_pl, 48); memcpy(local, s_m + from_lo, 64);
    memcpy(s_m + to_o, object, 32); memcpy(s_m + pl, placed, 48); memcpy(s_m + lo, local, 64);
    w32(to_o + 8, pl); w32(to_o + 12, lo);
    const float d[3] = { (float)rnd(2000) - 1000, (float)rnd(2000) - 1000, (float)rnd(200) };
    for (uint32_t r = 0; r < 3; r++) wf(pl + 16 * r + 12, rf(pl + 16 * r + 12) + d[r]);
    for (uint32_t c = 0; c < 3; c++) {
        double s = rf(lo + 48 + 4 * c);
        for (uint32_t r = 0; r < 3; r++) s -= (double)rf(lo + 16 * r + 4 * c) * d[r];
        wf(lo + 48 + 4 * c, (float)s);
    }
}
static void change_world(uint8_t* mem, uint32_t seed)
{
    s_m = mem;
    s_seed = seed * 31337u + 5u;
    const uint32_t entries = (be32(mem + A_DIR_END) - A_DIR) / 256;
    const float away = seed % 4 ? -(float)(rnd(2000) + 70000) : 0;
    uint32_t objects = 0;
    while (objects < 400 && be32(mem + A_OBJECT + 32 * objects + 4)) objects++;
    wf(A_VIEW + IN_CAMERA, rf(A_VIEW + IN_CAMERA) + away);
    for (uint32_t k = 0; k < objects; k++) wf(A_LOCAL + 64 * k + 48, rf(A_LOCAL + 64 * k + 48) + away);
    for (uint32_t k = 0; k < objects; k++) make_twin(k, objects + k);
    for (uint32_t k = 0; k < entries; k++) {
        const uint32_t e = A_DIR + 256 * k, items = be32(mem + e + 12), n = be16(mem + e + 0x10 + 198);
        for (uint32_t i = 1; i < n; i++) if (rnd(2)) {
            const uint32_t at = items + 12 * i, before = (be32(mem + at - 8) - A_OBJECT) / 32;
            if (before < objects) { w32(at + 4, A_OBJECT + 32 * (before + objects)); w32(at + 8, be32(mem + at - 4)); }
        }
    }
}

enum { PUTS = 4096 };
static wws_put s_put[2][PUTS];
static wws_sides s_sides;
/* the kept PUTs of the module, and what the SPU's way left, as the PUTs it was made of */
static void sides(const uint8_t* spu)
{
    memset(&s_sides, 0, sizeof s_sides);
    s_sides.m = s_module;
    for (int i = 0; i < 2; i++) s_sides.of[i].put = s_put[i];
    uint32_t n = 0;
    for (uint32_t k = 0; k < s_kept_n && n < PUTS; k++)
        s_put[0][n++] = (wws_put){ s_kept[k].ea, s_kept[k].size, s_kept_data + s_kept[k].at, s_kept[k].marked ? s_kept_marks + s_kept[k].at : NULL, 0 };
    s_sides.of[0].n = n;
    n = 0;
    for (uint32_t ea = A_COMMANDS; ea < be32(spu + A_COUNTER) && n < PUTS; ea += BLOCK) s_put[1][n++] = (wws_put){ ea, BLOCK, spu + ea, NULL, 0 };
    for (uint32_t ea = A_RECORDS; ea < be32(spu + A_REC_COUNTER) && n < PUTS; ea += 112) s_put[1][n++] = (wws_put){ ea, 112, spu + ea, NULL, 0 };
    if (n < PUTS) s_put[1][n++] = (wws_put){ A_RESULT, HEADER, spu + A_RESULT, NULL, 0 };
    s_sides.of[1].n = n;
}
static int settle(const uint8_t* spu) { sides(spu); return check_lists(&s_sides, A_RESULT, (uint32_t)IO_COMMANDS - A_COMMANDS); }
/* do all the PUTs have the same bytes, but for floats? one_limit: with the module's limits alone, as before there were sums */
static int same_bytes(const uint8_t* spu, int one_limit, wws_ndiff* d)
{
    static uint8_t marks[BLOCK];
    for (uint32_t k = 0; k < s_kept_n; k++) {
        const uint32_t size = s_kept[k].size;
        if (size > BLOCK) continue;
        memset(marks, 0, sizeof marks);
        if (s_kept[k].marked) memcpy(marks, s_kept_marks + s_kept[k].at, size);
        for (uint32_t i = 0; one_limit && i < size; i++) if (marks[i] >= WWS_DC_SUM && marks[i] < WWS_DC_SUM + 64) marks[i] = WWS_DC_FLOAT;
        if (wws_njob_differ(s_module, s_kept_data + s_kept[k].at, spu + s_kept[k].ea, size, marks, d) != size) return 0;
    }
    return 1;
}
/* a block of the module's that has a draw, and where in it the draw's commands begin */
static uint8_t* some_draw(uint32_t* words)
{
    for (int tries = 0; tries < 200; tries++) {
        const uint32_t k = rnd(s_kept_n);
        if (s_kept[k].size != BLOCK) continue;
        uint8_t *const b = s_kept_data + s_kept[k].at, *const marks = s_kept_marks + s_kept[k].at;
        for (uint32_t i = rnd(BLOCK / 8) * 4; i + 32 < BLOCK; i += 4)
            if (marks[i] != 1 && be32(b + i) == 0x8181C && be32(b + i + 12) == 0x41808) {      /* (1: behind the list's end) */
                *words = 8 + (be32(b + i + 20) >> 18 & 0x7FF); return b + i; }
    }
    return NULL;
}

int main(int argc, char** argv)
{
    const uint32_t worlds = argc > 1 ? (uint32_t)atoi(argv[1]) : 1000;
    uint8_t* const spu = _mm_malloc(MEM, 65536), *const pc = _mm_malloc(MEM, 65536);
    uint32_t bad = 0, checked = 0, one_limit = 0, apart = 0, more = 0, fewer = 0, damaged = 0, missed = 0, draws = 0;
    wws_ndiff d = { 0 };
    g_spu_coh_bitmap = calloc(1, 1 << 22);
    memset(g_vm_page_bitmap, 0xFF, sizeof g_vm_page_bitmap);
    s_kept_data = malloc(KEPT_BYTES); s_kept_marks = malloc(KEPT_BYTES);
    for (uint32_t w = 1; w <= worlds; w++) {
        const int kind = make_world(spu, w);
        change_world(spu, w);
        (void)make_world(pc, w);
        change_world(pc, w);
        s_kept_n = s_kept_bytes = 0;
        if (kind == LAMPS) continue;                        /* (their matrices are sent the same way; their programs have marks of their own) */
        if (!spu_way(spu, 0) || !pc_way(pc, CHECK)) { printf("world %u: not taken\n", w); bad++; continue; }
        wws_ndiff none = { 0 };
        const int same = same_bytes(spu, 0, &d);
        one_limit += !same_bytes(spu, 1, &none);
        checked++;
        const int ok = settle(spu), rows = s_sides.counts[1][0] - s_sides.counts[1][1];
        draws += (uint32_t)s_sides.counts[0][0];
        if (!ok || s_sides.counts[0][0] != s_sides.counts[0][1]) {
            if (bad++ < 10) printf("world %u: %d draws, the SPU's way %d; %d rows more\n", w, s_sides.counts[0][0], s_sides.counts[0][1], rows);
            continue;
        }
        apart += !same; more += rows > 0; fewer += rows < 0;
        if (!s_sides.counts[0][0]) continue;
        for (int how = 0; how < 4; how++) {
            uint32_t words;
            uint8_t* const at = some_draw(&words);
            if (!at) break;
            uint8_t was[BLOCK * 2];
            uint8_t* spot = at;
            uint32_t size = words * 4;
            if (how == 3) {                                 /* the header's count */
                spot = NULL;
                for (uint32_t k = 0; k < s_kept_n; k++) if (s_kept[k].ea == A_RESULT) spot = s_kept_data + s_kept[k].at + 8;
                if (!spot) break;
                size = 4;
            } else if (how == 2) {                          /* a number of a matrix: the last one before the draw */
                const uint8_t* const marks = s_kept_marks - s_kept_data + at;
                uint32_t back = 4;
                while (back < 2048 && (size_t)(at - s_kept_data) > back && !(marks[-(int)back] >= WWS_DC_SUM && marks[-(int)back] < WWS_DC_SUM + 64)) back += 4;
                if (back >= 2048 || (size_t)(at - s_kept_data) <= back) continue;
                spot = at - back; size = 4;
            }
            memcpy(was, spot, size);
            if (how == 0) memset(spot, 0, size);            /* no draw */
            else if (how == 1) { put(spot, 6, be32(spot + 24) ^ 0x100); }        /* other triangles */
            else if (how == 2) { const uint32_t v = be32(spot); float f; memcpy(&f, &v, 4); f += 1 + fabsf(f) * 0.01f; uint32_t n; memcpy(&n, &f, 4); put(spot, 0, n); }
            else put(spot, 0, be32(spot) + 1);
            damaged++;
            if (settle(spu) == 1) { missed++; if (missed < 10) printf("world %u: damage %d not seen (%08X, was %08X, mark %u)\n", w, how, be32(spot), be32(was), s_kept_marks[spot - s_kept_data]); }
            memcpy(spot, was, size);
        }
        if (settle(spu) != 1) { printf("world %u: damaged for good\n", w); bad++; }
    }
    printf("[%s] %u worlds, %u draws, the same number on both sides; %u of them have other commands: %u a matrix more, %u one fewer; %u wrong\n",
           bad || missed ? "FAIL" : "ok", checked, draws, apart, more, fewer, bad);
    printf("     with one limit for the whole city %u were called different; floats differ by up to %.2g relative, %.2g, or %.2g last places of their terms\n",
           one_limit, d.rel, d.abs, d.places);
    printf("     %u damaged lists, %u not seen\n", damaged, missed);
    return bad || missed || (worlds >= 100 && (!more || !fewer));
}
