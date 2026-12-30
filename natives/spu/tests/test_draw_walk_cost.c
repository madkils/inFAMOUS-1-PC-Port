/* What a scene walk (../draw_walk.h) costs, and where: made-up parts of a world, about as large as the game's (lists of 128 things, four in
 * five out of view, 500 nodes), looked at from many places with shapes that hide things. Flags as in test_draw_walk.c;
 *   t.exe [lists of 128 things] [shapes that hide things] [rounds] [half the size of the part]
 * Cycles of the median round, eight at a time against planes at once, taken in turns:
 *   far     nothing of the tree is in the processor's caches
 *   near    it is, but the processor has not seen this view: its guesses are new */
static unsigned long long s_count[2][5];
static int s_new;
#define WALK_COUNT(what, n) (s_count[s_new][what] += (n))
#define main static other_test
#include "test_draw_walk.c"
#undef main

static uint32_t apart(uint32_t size) { const uint32_t ea = s_end; s_end = (ea + size + 15u + 16u * rnd(40)) & ~15u; return ea; }
static uint8_t* box_cmd(uint8_t* p, uint32_t holds, int cx, int cy, int cz, int hx, int hy, int hz)
{
    const uint8_t b[12] = { 1, 0, 0, 0, 0, (uint8_t)(int8_t)cx, (uint8_t)(int8_t)cy, (uint8_t)(int8_t)cz, 0, (uint8_t)hx, (uint8_t)hy, (uint8_t)hz };
    memcpy(p, b, 12);
    w16(p + 2, holds);
    return p + 12;
}
/* a box around all of it; near by: a node with a box for each part; far away: one part */
static made whole_thing(void)
{
    const uint32_t n = 1 + rnd(6), near_size = 12 + 20 * n, near_ = apart(near_size), far_ = apart(8), ea = apart(36);
    const int x = 3 + (int)rnd(12), y = 3 + (int)rnd(12), z = 4 + (int)rnd(20);
    uint8_t* p = box_cmd(s_mem + near_, 20 * n, 0, 0, 0, x, y, z);
    for (uint32_t i = 0; i < n; i++) p = item_at(box_cmd(p, 8, (int)rnd((uint32_t)x) - x / 2, (int)rnd((uint32_t)y) - y / 2, (int)rnd((uint32_t)z) - z / 2, x / 2, y / 2, z / 2));
    item_at(s_mem + far_);
    p = box_cmd(s_mem + ea, 24, 0, 0, 0, x, y, z);
    memset(p, 0, 24);
    p[0] = 5; p[1] = (uint8_t)(1 + rnd(4));
    w16(p + 8, near_size); w32(p + 12, near_); w32(p + 16, far_); w16(p + 20, 8);
    return (made){ .ea = ea, .size = 36 };
}
static made part_of_world(int lists, float half)
{
    enum { MODELS = 300 };
    made model[MODELS];
    for (int i = 0; i < MODELS; i++) model[i] = whole_thing();
    const uint32_t first = apart(16u * (uint32_t)lists);
    for (int k = 0; k < lists; k++) {
        const uint32_t ea = apart(128 * INSTANCE_SIZE);
        for (int i = 0; i < 128; i++) {
            uint8_t* const p = s_mem + ea + INSTANCE_SIZE * i;
            const made m = model[rnd(MODELS)];
            const float a = rndf(0, 6.28f), c = cosf(a), s = sinf(a), to[12] = { c, s, 0, -s, c, 0, 0, 0, 1, rndf(-half, half), rndf(-half, half), rndf(-20, 60) };
            memset(p, 0, INSTANCE_SIZE);
            p[0] = INSTANCE;
            w32(p + 4, m.ea); w32(p + 8, m.size); w32(p + 16, 0x100000u + 32u * rnd(5000)); w32(p + 20, rnd(1000));
            for (int j = 0; j < 12; j++) wf(p + 24 + 4 * j, to[j]);
        }
        uint8_t* const q = s_mem + first + 16 * k;
        memset(q, 0, 16);
        q[0] = 4; q[1] = LEVELS;
        w16(q + 8, 128 * INSTANCE_SIZE); w32(q + 12, ea);
    }
    return (made){ .ea = first, .size = 16u * (uint32_t)lists };
}

static void plane_put(uint8_t* p, const float n[3], const float at[3], uint32_t behind, uint32_t front)
{
    for (int i = 0; i < 3; i++) wf(p + 4 * i, n[i]);
    wf(p + 12, n[0] * at[0] + n[1] * at[1] + n[2] * at[2]);
    w32(p + 16, behind); w32(p + 20, front);
}
/* four sides, far and near, then the shapes: a wall and four planes through the camera and its edges. Behind all five = hidden */
static void view_at(uint8_t* par, uint8_t* planes, float half, int shapes)
{
    const float a = rndf(0, 6.28f), x = cosf(a), y = sinf(a), s = sinf(0.6f), c = cosf(0.6f), cam[3] = { rndf(-half, half), rndf(-half, half), 8.0f };
    const float side[6][3] = { { x * s - y * c, y * s + x * c, 0 }, { x * s + y * c, y * s - x * c, 0 }, { x * 0.4f, y * 0.4f, 0.9f }, { x * 0.4f, y * 0.4f, -0.9f }, { x, y, 0 }, { -x, -y, 0 } };
    const float end[3] = { cam[0] + 3000.0f * x, cam[1] + 3000.0f * y, 0 };
    uint32_t k = 0;
    for (; k < 6; k++) plane_put(planes + 32 * k, side[k], k == 5 ? end : cam, 0, 1);
    for (int o = 0; o < shapes; o++) {
        const float r = rndf(40, 2 * half), b = a + rndf(-0.6f, 0.6f), u = cosf(b), v = sinf(b), w = rndf(5, 40), top = rndf(5, 40);
        const float mid[3] = { cam[0] + u * r, cam[1] + v * r, 0 }, wall[3] = { -u, -v, 0 };
        const float l = 1.0f / sqrtf(r * r + w * w), up = 1.0f / sqrtf(r * r + (top - 8) * (top - 8)), down = 1.0f / sqrtf(r * r + 13 * 13);
        const float edge[4][3] = { { (-v * r - u * w) * l, (u * r - v * w) * l, 0 }, { (v * r - u * w) * l, (-u * r - v * w) * l, 0 },
                                   { -u * (top - 8) * up, -v * (top - 8) * up, r * up }, { -u * 13 * down, -v * 13 * down, -r * down } };
        plane_put(planes + 32 * k++, wall, mid, 1, 5);
        for (uint32_t j = 0; j < 4; j++) plane_put(planes + 32 * k++, edge[j], cam, j < 3, 4 - j);
    }
    const float none[3] = { 0, 0, 0 };
    plane_put(planes + 32 * k, none, none, 0, 0);
    wf(planes + 32 * k++ + 12, -1.0f);                  /* (everything is in front of it) */
    memset(par, 0, P_FIRST_PLANE);
    for (int i = 0; i < 3; i++) wf(par + P_CAMERA + 4 * i, cam[i]);
    w32(par + P_PLANES, k); w32(par + P_FLAGS, 1); w16(par + P_STRIDE, 32);
    for (int i = 0; i < LEVELS; i++) wf(par + P_DISTANCE + 4 * i, 40.0f * (float)(1 << i));
    wf(par + P_Z_SCALE, 0.6f);
}

static int by_size(const void* a, const void* b) { const uint64_t x = *(const uint64_t*)a, y = *(const uint64_t*)b; return (x > y) - (x < y); }
static uint64_t median(uint64_t* v, int n) { qsort(v, (size_t)n, sizeof *v, by_size); return v[n / 2]; }

int main(int argc, char** argv)
{
    enum { PARTS = 12, OTHER = 96 << 20, ROUNDS_MAX = 2000 };
    const int lists = argc > 1 ? atoi(argv[1]) : 4, shapes = argc > 2 ? atoi(argv[2]) : 6, asked = argc > 3 ? atoi(argv[3]) : 200, rounds = asked < ROUNDS_MAX ? asked : ROUNDS_MAX;
    const float half = argc > 4 ? (float)atof(argv[4]) : 400.0f;
    static const int way[2] = { WAY_MEMORY, WAY_MEMORY | WAY_AT_ONCE };
    static uint64_t t[2][2][ROUNDS_MAX];
    if (lists < 1 || lists > 32 || shapes < 0 || shapes > 90 || rounds < 1) return 2;
    s_mem = _mm_malloc(MEMORY, 65536);
    memset(s_mem, 0, MEMORY);
    memset(g_vm_page_bitmap, 0xFF, sizeof g_vm_page_bitmap);
    uint8_t* const other = malloc(OTHER);
    memset(other, 1, OTHER);
    const unsigned nearest = _mm_getcsr(), ps3 = nearest | SPU_MXCSR_RZFZ;
    s_end = FIRST; s_seed = 77;
    made part[PARTS];
    uint32_t end[PARTS];
    for (int i = 0; i < PARTS; i++) { part[i] = part_of_world(lists, half); end[i] = s_end; }
    static uint8_t par[P_FIRST_PLANE], planes[PLANE_SIZE * PLANES_MAX];
    output a = { malloc(12u * OUT_MAX), 0 };
    volatile uint64_t sum = 0;
    uint64_t items = 0;
    for (int r = 0; r < rounds; r++) {
        const int k = r % PARTS;
        _mm_setcsr(nearest);
        view_at(par, planes, half, shapes);
        _mm_setcsr(ps3);
        for (int q = 0; q < 4; q++) {                   /* far, near for the one, then for the other; who begins changes */
            const int side = (q & 1) ^ (r & 1), near_ = q >> 1;
            if (!near_) for (size_t i = 0; i < OTHER; i += 64) sum += other[i];
            else for (uint32_t e = k ? end[k - 1] : FIRST; e < end[k]; e += 64) sum += s_mem[e];
            s_new = side;
            const uint64_t c = __rdtsc();
            go(&a, par, planes, part[k], way[side]);
            t[side][near_][r] = __rdtsc() - c;
            items += a.n;
        }
    }
    for (int side = 0; side < 2; side++) {
        const double n = 2.0 * rounds;
        printf("%s: far %.1f, near %.1f thousand cycles; a walk has %.0f nodes, %.0f instances in groups, %.0f boxes at once, %.0f looks at planes, %.0f boxes one at a time, %.0f items\n",
               side ? "planes at once  " : "eight at a time ", (double)median(t[side][0], rounds) / 1e3, (double)median(t[side][1], rounds) / 1e3, (double)s_count[side][0] / n,
               (double)s_count[side][1] / n, (double)s_count[side][2] / n, (double)s_count[side][3] / n, (double)s_count[side][4] / n, (double)items / (4.0 * rounds));
    }
    return 0;
}
