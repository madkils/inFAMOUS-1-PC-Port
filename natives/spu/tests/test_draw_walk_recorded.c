/* The scene walk (../draw_walk.h) on walks recorded in the game: the same items in the same order in every way it can go, and what each way
 * costs. No engine, no window; the recordings (PS3_JOBREC, engine/runtime/spu/spu_jobrec.c) hold the game's data and are not in the repository.
 *   flags as in test_draw_walk.c, and natives/spu/kept_boxes.c;   t.exe [-r=<rounds>] [-v] work/jobrec/67/ovl205_*.jrec
 * A recording has the parameters, the planes and the first list in the job's local store, and every node the PS3 fetched: every node that
 * a walk can get to. The first list gets an address of its own.
 *   as it was   eight at a time where instances lie side by side      over gaps   PS3_PC_WALK_GAPS      kept   PS3_PC_WALK_KEPT
 *   far         nothing of the lists, the nodes and the kept boxes is in the processor's caches        near   all of it is */
#include <stdint.h>
#include "damaged.h"
#define main static other_test
#include "test_draw_walk.c"
#undef main

typedef struct { char magic[8]; uint32_t version, header, state, event; int32_t module; uint32_t entry, ret, number, spu, events, data, lines; uint64_t at_ms, ns; } rec_head;
typedef struct { uint8_t type, stream; uint16_t command; uint32_t a, ea, size, d, length, at; } rec_event;
static uint8_t s_there[(1 << 16) + 1];
enum { STORE = 0x40000, FIRST_LIST = 0x20000000, WAY_KEPT = 4, RANGES = 8192 };
static struct { uint32_t ea, size; } s_range[RANGES];
static uint32_t s_ranges, s_not_there;
/* a node that the recording does not have (nobody asked for it then): empty, and told */
static void one_recorded(walk* w, slot* s, uint32_t ea, uint32_t size)
{
    static const uint8_t none[INPUT_MAX] = { 0 };
    (void)w;
    s->p = s_there[ea >> 16] && s_there[(ea + size) >> 16] ? s_mem + ea : none;
    if (s->p == none && s_not_there++ < 8) printf("  not in the recording: %08X size 0x%X\n", ea, size);
}

static void put(uint32_t ea, const uint8_t* from, uint32_t size)
{
    for (uint32_t p = ea >> 16; p <= (ea + size - 1) >> 16; p++)
        if (!s_there[p]) {
            s_there[p] = 1;
            if (!VirtualAlloc(s_mem + ((size_t)p << 16), 65536, MEM_COMMIT, PAGE_READWRITE)) { printf("no memory\n"); exit(2); }
            g_vm_page_bitmap[p >> 3] |= (unsigned char)(1u << (p & 7u));
        }
    memcpy(s_mem + ea, from, size);
    if (s_ranges < RANGES) { s_range[s_ranges].ea = ea; s_range[s_ranges++].size = size; }
}
static float at_float(const uint8_t* p) { const uint32_t v = be32(p); float f; memcpy(&f, &v, 4); return f; }
/* The store holds several jobs' parameters: this one's, those of one before, and room for the next one's, which are fetched meanwhile. Known by the
 * seven distances (always in the same proportion); this job's are the ones whose two buffers for nodes, right behind, are fetched into. */
static uint32_t parameters_in(const uint8_t* store, const uint8_t* events, uint32_t n)
{
    uint32_t best = 0, most = 0;
    for (uint32_t a = 0; a + 3 * INPUT_MAX <= STORE; a += 16) {
        const float d = at_float(store + a + P_DISTANCE), last = at_float(store + a + P_DISTANCE + 24);
        if (!(d > 1.0f && last > 5e5f && last < 1e8f && fabsf(at_float(store + a + P_DISTANCE + 4) / d - 1.875f) < 0.01f)) continue;
        uint32_t nodes = 1;
        for (uint32_t i = 0; i < n; i++) {
            rec_event e;
            memcpy(&e, events + (size_t)i * sizeof e, sizeof e);
            if (e.type != 4 || !(e.command & 0x40)) continue;
            if (e.a == a) { nodes = 0; break; }         /* the next job's */
            nodes += e.a == a + INPUT_MAX || e.a == a + 2 * INPUT_MAX;
        }
        if (nodes > most) { most = nodes; best = a; }
    }
    return best;
}
static uint32_t s_first;                                /* where the first list is in the game's memory */
static void go_way(output* to, const uint8_t* par, const uint8_t* planes, uint32_t size, int way)
{
    walk w;
    w.room = walk_room_get();
    w.user = to; w.mem = way ? s_mem : NULL; w.fetch = one_recorded; w.arrive = arrive; w.write = keep;
    w.at_once = way > 0; w.gaps = way > 1; w.kept = way > 2; w.first = way > 2 ? s_first : 0;
    to->n = 0;
    slot s[2];
    if (walk_begin(&w, par, planes, 0)) walk_all(&w, s, s_mem + s_first, size);
}
static void flush(const void* p, size_t size) { for (size_t i = 0; i < size + 63; i += 64) _mm_clflush((const uint8_t*)p + i); }
static int by_size(const void* a, const void* b) { const uint64_t x = *(const uint64_t*)a, y = *(const uint64_t*)b; return (x > y) - (x < y); }
static uint64_t median(uint64_t* v, int n) { qsort(v, (size_t)n, sizeof *v, by_size); return v[n / 2]; }

int main(int argc, char** argv)
{
    enum { WAYS_ = 4, ROUNDS = 999 };
    static const char* const name[WAYS_] = { "one at a time", "as it was", "over gaps", "kept" };
    static uint64_t t[WAYS_][2][ROUNDS];
    double sum[3][WAYS_][2] = { { { 0 } } };
    int rounds = 15, tell = 0, bad = 0, jobs[3] = { 0 };
    LARGE_INTEGER f0, f1, hz;
    QueryPerformanceFrequency(&hz); QueryPerformanceCounter(&f0);
    const uint64_t c0 = __rdtsc();
    g_kept_on = 1;
    s_mem = VirtualAlloc(NULL, 1ull << 32, MEM_RESERVE, PAGE_READWRITE);
    output out[WAYS_];
    for (int k = 0; k < WAYS_; k++) out[k] = (output){ malloc(12u * OUT_MAX), 0 };
    _mm_setcsr(_mm_getcsr() | SPU_MXCSR_RZFZ);
    for (int a = 1; a < argc; a++) {
        if (!strncmp(argv[a], "-r=", 3)) { rounds = atoi(argv[a] + 3); if (rounds < 1 || rounds > ROUNDS) return 2; continue; }
        if (!strcmp(argv[a], "-v")) { tell = 1; continue; }
        FILE* const file = fopen(argv[a], "rb");
        if (!file) { printf("cannot open %s\n", argv[a]); return 2; }
        fseek(file, 0, SEEK_END); const long size = ftell(file); fseek(file, 0, SEEK_SET);
        uint8_t* const all = malloc((size_t)size + 1);
        const int read = fread(all, 1, (size_t)size, file) == (size_t)size;
        fclose(file);
        const rec_head* const h = (const rec_head*)all;
        const uint8_t *const store = all + h->header + h->state + 128 * 16, *const events = store + STORE, *const data = events + (size_t)h->events * h->event;
        const uint32_t par_at = read && h->event == sizeof(rec_event) ? parameters_in(store, events, h->events) : 0;
        if (!par_at) { printf("%s: not a walk\n", argv[a]); free(all); continue; }
        const uint8_t *const par = store + par_at, *const planes = par + P_FIRST_PLANE, *const list = planes + be32(par + P_PLANES) * PLANE_SIZE;
        const uint32_t list_size = be32(par + P_LIST_SIZE), moving = par[P_HEADER_BYTE] == 1;
        s_ranges = 0;
        s_not_there = 0;
        s_first = FIRST_LIST;
        for (uint32_t i = 0; i < h->events; i++) {
            rec_event e;
            memcpy(&e, events + (size_t)i * sizeof e, sizeof e);
            if (e.type != 4 || !e.length || !(e.command & 0x40)) continue;
            put(e.ea, data + e.at, e.length);
            if (e.size == KEPT_CHUNK) kept_boxes_anew(e.ea);
        }
        if (s_first == FIRST_LIST) { put(FIRST_LIST, list, list_size); if (list_size == KEPT_CHUNK) kept_boxes_anew(FIRST_LIST); }
        for (int k = 0; k < WAYS_; k++) {
            go_way(&out[k], par, planes, list_size, k);
            if (out[k].n != out[0].n || memcmp(out[k].it, out[0].it, 12u * out[0].n)) {
                uint64_t lost = 0, more = 0;
                const uint32_t n = out[k].n;
                compare(&out[0], &out[k], 1, &lost, &more);
                if (lost || k < 1 || !more) bad++;
                printf("%s: %s: %u items instead of %u, %llu lost, %llu too many\n", argv[a], name[k], n, out[0].n, (unsigned long long)lost, (unsigned long long)more);
            }
        }
        for (int r = 0; r < rounds; r++)
            for (int q = 0; q < 2 * (WAYS_ - 1); q++) {
                const int k = 1 + (q / 2 + r) % (WAYS_ - 1), near_ = q & 1;
                if (!near_) {
                    for (uint32_t i = 0; i < s_ranges; i++) flush(s_mem + s_range[i].ea, s_range[i].size);
                    for (uint32_t i = 0; i < KEPT_MAX && k == 3; i++) if (g_kept_key[i]) flush(&g_kept[i], sizeof g_kept[i]);
                    _mm_mfence();
                }
                const uint64_t c = __rdtsc();
                go_way(&out[k], par, planes, list_size, k);
                t[k][near_][r] = __rdtsc() - c;
            }
        jobs[moving]++;
        jobs[2]++;
        if (tell) printf("%.17s %s", strlen(argv[a]) > 30 ? argv[a] + strlen(argv[a]) - 30 : argv[a], moving ? "moving" : "still ");
        for (int k = 1; k < WAYS_; k++)
            for (int n = 0; n < 2; n++) {
                const double c = (double)median(t[k][n], rounds);
                sum[moving][k][n] += c; sum[2][k][n] += c;
                if (tell) printf("  %s %s %.1f", name[k], n ? "near" : "far", c / 1e3);
            }
        if (tell) printf(" thousand cycles, %u items\n", out[0].n);
        free(all);
        for (uint32_t p = 0; p < 65536; p++)
            if (s_there[p]) { s_there[p] = 0; g_vm_page_bitmap[p >> 3] = 0; VirtualFree(s_mem + ((size_t)p << 16), 65536, MEM_DECOMMIT); }
    }
    QueryPerformanceCounter(&f1);
    const double ghz = (double)(__rdtsc() - c0) / ((double)(f1.QuadPart - f0.QuadPart) / (double)hz.QuadPart) / 1e9;
    for (int g = 0; g < 3; g++) {
        static const char* const what[3] = { "still things", "things that can move", "all" };
        if (!jobs[g]) continue;
        printf("%-21s %3d walks, us each:", what[g], jobs[g]);
        for (int k = 1; k < WAYS_; k++) printf("  %s far %.1f near %.1f;", name[k], sum[g][k][0] / jobs[g] / ghz / 1e3, sum[g][k][1] / jobs[g] / ghz / 1e3);
        printf("\n");
    }
    printf("%s\n", bad ? "[FAIL]" : "[ok] the same items in the same order, or more than the game's own (never fewer)");
    return bad != 0;
}
