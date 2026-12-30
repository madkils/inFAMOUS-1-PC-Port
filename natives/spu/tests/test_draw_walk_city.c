/* The scene walk (../draw_walk.h) and the static city: the city asked about 64 items at a time leaves the same items in the same lists, in the same
 * order, as the city asked about each one; and gives the same counts. Trees as in test_draw_walk.c, all in view, so that lists get full (1792 items)
 * now and then. Flags as there; t.exe [rounds]. The registry itself: engine/libs/video/tests/test_pc_city.c (pc_city_ask_many). */
#define main static other_test
#include "test_draw_walk.c"
#undef main

static uint32_t s_share;                                /* of 16 items so many are the city's */
static uint64_t s_one, s_many;
static uint32_t says_to(uint32_t item, uint32_t generation)
{
    const uint32_t h = (item * 2654435761u) >> 20;
    if (generation && (h & 15u) < s_share) return PC_CITY1_OWNED;
    return (h >> 4) % 5u == 4u ? PC_CITY1_WHY + (h >> 8) % 28u : (h >> 4) % 5u % 3u;
}
static uint32_t city_look(uint32_t item, uint32_t pass, uint32_t generation) { (void)pass; s_one++; return says_to(item, generation); }
static void city_look_many(const uint32_t* items, uint32_t n, uint32_t pass, uint32_t generation, uint8_t* says)
{
    (void)pass; s_many += n;
    for (uint32_t i = 0; i < n; i++) says[i] = (uint8_t)says_to(items[i], generation);
}
static uint32_t s_counts[PC_CITY1_CODES], s_generation;
static void city_walked(uint32_t pass, const uint32_t n[PC_CITY1_CODES]) { (void)pass; memcpy(s_counts, n, sizeof s_counts); }
static uint32_t city_leaves_out(uint32_t camera, uint32_t walk_) { (void)camera; (void)walk_; return s_generation; }

static uint32_t s_writes[64], s_n_writes;               /* how many items each list had */
static void keep_counted(walk* w)
{
    uint32_t sum = 0;
    for (uint32_t k = 0; k < 256; k++) sum += w->per_key[k];
    if (sum != w->count) printf("  [FAIL] the keys' counts say %u of %u items\n", sum, w->count), exit(1);
    if (s_n_writes < 64) s_writes[s_n_writes++] = w->count;
    keep(w);
}
static void go_city(output* to, const uint8_t* par, const uint8_t* planes, made first, int many, int listed)
{
    walk w;
    slot s[2];
    memset(&w, 0, sizeof w);
    to->n = 0; s_n_writes = 0;
    w.room = walk_room_get();
    w.user = to; w.mem = s_mem; w.fetch = one; w.arrive = arrive; w.write = keep_counted;
    w.at_once = w.gaps = 1;
    w.city_many = many;
    if (walk_begin(&w, par, planes, listed ? CITY_LISTED : CITY_LEFT_OUT)) walk_all(&w, s, s_mem + first.ea, first.size);
}

int main(int argc, char** argv)
{
    static pc_city_host host = { .size = sizeof(pc_city_host), .level = 3, .look = city_look, .walked = city_walked, .leaves_out = city_leaves_out, .look_many = city_look_many };
    const int rounds = argc > 1 ? atoi(argv[1]) : 400;
    s_city = &host;
    s_mem = _mm_malloc(MEMORY, 65536);
    memset(g_vm_page_bitmap, 0xFF, sizeof g_vm_page_bitmap);
    _mm_setcsr(_mm_getcsr() | SPU_MXCSR_RZFZ);
    output a = { malloc(12u * OUT_MAX), 0 }, b = { malloc(12u * OUT_MAX), 0 };
    uint64_t items = 0, left = 0;
    int bad = 0, full = 0;
    for (int r = 0; r < rounds; r++) {
        s_seed = (uint32_t)r * 6007u + 5u; s_end = FIRST; s_item = 0;
        s_item_pass = r & 1 ? 0x2000 : 0x4000;           /* the picture's items, a shadow map's */
        const made first = list_of(1 + (int)rnd(r % 4 ? 200 : 1200), 3);
        uint8_t par[P_FIRST_PLANE] = { 0 }, planes[PLANE_SIZE * 12] = { 0 };
        for (int i = 0; i < 4; i++) { wf(planes + 32 * i + 4 * (i & 1), i & 2 ? 1.0f : -1.0f); wf(planes + 32 * i + 12, r % 3 ? -60000.0f : -1500.0f); w32(planes + 32 * i + 20, i < 3); }
        w32(par + P_PLANES, 4); w32(par + P_FLAGS, r & 1 ? 1 : 2); w16(par + P_STRIDE, 32);
        for (int i = 0; i < LEVELS; i++) wf(par + P_DISTANCE + 4 * i, 200000.0f);
        wf(par + P_Z_SCALE, 0.7f);
        s_share = (uint32_t[]){ 0, 1, 8, 14, 15, 16 }[r % 6];
        s_generation = r % 7 != 6;
        const int listed = r % 11 == 10;
        uint32_t counts[PC_CITY1_CODES], writes[64], n_writes;
        go_city(&a, par, planes, first, 0, listed);
        memcpy(counts, s_counts, sizeof counts); memcpy(writes, s_writes, sizeof writes); n_writes = s_n_writes;
        go_city(&b, par, planes, first, 1, listed);
        const int same = a.n == b.n && !memcmp(a.it, b.it, 12u * a.n) && !memcmp(counts, s_counts, sizeof counts) && n_writes == s_n_writes && !memcmp(writes, s_writes, 4u * n_writes);
        if (!same && bad++ < 20) printf("  [FAIL] round %d: %u items in %u lists instead of %u in %u\n", r, b.n, s_n_writes, a.n, n_writes);
        items += a.n; left += counts[PC_CITY1_OWNED]; full += n_writes > 1;
    }
    if (s_one != s_many || !left || !full) { printf("  [FAIL] %llu asked one by one, %llu together, %llu of the city, %d walks with more than one list\n", (unsigned long long)s_one, (unsigned long long)s_many, (unsigned long long)left, full); bad++; }
    /* an engine from before look_many */
    host.size = offsetof(pc_city_host, look_many); host.look_many = NULL; s_share = 8; s_generation = 1;
    {
        uint8_t par[P_FIRST_PLANE] = { 0 }, planes[PLANE_SIZE * 4] = { 0 };
        for (int i = 0; i < 4; i++) { wf(planes + 32 * i + 4 * (i & 1), i & 2 ? 1.0f : -1.0f); wf(planes + 32 * i + 12, -60000.0f); w32(planes + 32 * i + 20, i < 3); }
        w32(par + P_PLANES, 4); w32(par + P_FLAGS, s_item_pass >> 13); w16(par + P_STRIDE, 32);
        for (int i = 0; i < LEVELS; i++) wf(par + P_DISTANCE + 4 * i, 200000.0f);
        const uint64_t before = s_one;
        s_end = FIRST; const made first = list_of(100, 3);
        go_city(&b, par, planes, first, 1, 0);
        if (s_one == before) { printf("  [FAIL] an older engine is not asked\n"); bad++; }
    }
    printf("  [%s] %d trees, %llu items listed, %llu left to the city, %d walks with more than one list\n", bad ? "FAIL" : "ok", rounds, (unsigned long long)items, (unsigned long long)left, full);
    return bad != 0;
}
