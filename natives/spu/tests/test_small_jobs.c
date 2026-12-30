/* A small job done at once (../small_jobs.c) against the same job handed over: the particles, on settings made up in
 * test_fx_particles.c. All of the game's memory has to be the same afterwards. fake_job.h says how to build it; -Iengine/include, too. */
#define main particles_main
#include "test_fx_particles.c"
#undef main

#define SPU_COHERENCY_H                     /* in place of the engine's */
static uint32_t s_reserved, s_told, s_locks, s_hooked;
static int spu_coh_is_reserved(uint32_t ea) { return ea == s_reserved; }
static uint64_t spu_lockline_mask_ea(uint32_t ea) { (void)ea; return 1; }
static void spu_lockline_lock_mask(uint64_t m) { s_locks += (uint32_t)m; }
static void spu_lockline_unlock_mask(uint64_t m) { s_locks -= (uint32_t)m; }
static void spu_coh_notify_write_except(uint32_t ea, const void* self) { (void)self; if (ea != s_reserved || s_locks != 1) g_wrong++; s_told++; }
static int spu_native_ea_ok(uint32_t ea, uint32_t size) { return ea >= BASE && ea - BASE + (uint64_t)size <= GUEST; }
#include "../small_jobs.c"
uint8_t* vm_base;
static void hook(uint32_t ea, uint32_t size) { (void)ea; s_hooked += size; }
void (*g_spu_put_hook)(uint32_t, uint32_t) = hook;
uint64_t* pc_stat_slot(const char* a, const char* b, const char* c, int k) { static uint64_t x[2]; (void)a; (void)c; (void)k; return &x[b[0] == 'j']; }
void pc_switch_add(const char* e, const char* g, const char* w, int on, pc_switch_fn f) { (void)e; (void)g; (void)w; (void)on; (void)f; }
/* the other two kinds: only what they are given is looked at */
static uint32_t s_seen[4];
static int look(wws_njob* nj) { fx_input in; if (!fx_open(&in, nj, 0)) return 0; s_seen[0] = in.size; s_seen[1] = in.count; s_seen[2] = nj->params_len; s_seen[3] = nj->job != NULL; return 1; }
static uint32_t amount(const uint8_t* state) { return state[0]; }
const small_job small_job_sparks = { look, 0x2A0, 0x210, amount }, small_job_arcs = { look, 0x370, 0x2B0, amount };

static uint32_t s_seed = 1;
static uint32_t rnd(uint32_t n) { s_seed = s_seed * 1664525u + 1013904223u; return (uint32_t)((uint64_t)s_seed * n >> 32); }

typedef struct { uint32_t n, at[3 * 32]; } entries_t;
static void entry(entries_t* e, uint32_t bytes, uint32_t ea, uint32_t way)
{
    e->at[3 * e->n] = __builtin_bswap32(bytes); e->at[3 * e->n + 1] = __builtin_bswap32(ea); e->at[3 * e->n + 2] = __builtin_bswap32(way);
    e->n++;
}
static uint8_t s_before[GUEST], s_theirs[GUEST];

int main(void)
{
    vm_base = g_mem - BASE;
    uint32_t done = 0, handed = 0, same = 0, drawn = 0;
    CHECK(small_job_wanted(SMALL_JOB_PARTICLES) && small_job_wanted(SMALL_JOB_SPARKS) && small_job_wanted(SMALL_JOB_ARCS) && !small_job_wanted(1) && !small_job_wanted(5), "which kinds");
    for (uint32_t round = 0; round < 400; round++) {
        g_top = BASE;
        world_t w = make_world(rnd(5), rnd(3) ? 4000.0f : -4000.0f);
        const uint32_t list = take_ea(8 * 64), out = take_ea(PARTICLES_MAX * 32);
        if (!rnd(3)) at_ea(w.in + FX_VIEW_MAP)[0] = 1;
        if (!rnd(3)) at_ea(w.in + IN_SHAPES)[0] = 1;
        for (uint32_t step = 0; step < 4; step++) {
            const uint32_t born = step && rnd(2) ? 0 : rnd(120), count = G32(w.in + IN_COUNT), now = 100000 + 24 * step;
            P16(w.in + IN_BORN, born);
            P32(w.in + FX_VIEW_NOW, now);
            P32(w.cursor, w.sprites + 16 * rnd(8));
            if (!rnd(8)) P32(w.in + FX_VIEW_POINTS_END, w.sprites + 512);           /* no room */
            entries_t e = { 0, { 0 } };
            entry(&e, 320, w.in, 1); entry(&e, 144, w.in + 320, 1); entry(&e, 192, w.in + 464, 1); entry(&e, 160, w.in + 656, 3);
            if (at_ea(w.in + FX_VIEW_MAP)[0]) entry(&e, FX_MAP_SIZE, w.map, 1);
            if (at_ea(w.in + IN_SHAPES)[0]) entry(&e, SHAPES_SIZE, w.shapes, 1);
            if (born) entry(&e, AT_SIZE, w.at, 1);
            if (count) entry(&e, 32 * count, w.records, 1);
            entry(&e, 0, out, 3); entry(&e, 16240, 0, 2);
            uint8_t params[32] = { 0, 0, 0, 2 };
            const uint32_t to[2] = { __builtin_bswap32(w.in + 656), __builtin_bswap32(out) };
            memcpy(params + 8, to, 8);

            /* handed over: the list in the game's memory, the services of a job thread */
            memcpy(s_before, g_mem, GUEST);
            fake_job f;
            memset(&f, 0, sizeof f);
            f.nj.job = &f.entry; f.nj.read = fake_read; f.nj.put = fake_put; f.nj.atomic_add = fake_add;
            f.nj.params = params; f.nj.params_len = 32; f.list = list;
            for (uint32_t i = 0; i < e.n; i++) if (__builtin_bswap32(e.at[3 * i + 2]) & 1) fake_piece(&f, __builtin_bswap32(e.at[3 * i + 1]), __builtin_bswap32(e.at[3 * i]));
            f.nj.buf[0].used = f.nj.buf[0].load = f.nj.buf[0].list = 1; f.nj.buf[0].ea = list; f.nj.buf[0].size = 8 * f.pieces;
            g_sent_bytes = 0;
            CHECK(g_job.run(&f.nj), "the job runs");
            memcpy(at_ea(list), s_before + (list - BASE), 8 * 64);
            memcpy(s_theirs, g_mem, GUEST);
            drawn += G32(w.in + IN_DRAWN);

            /* at once */
            memcpy(g_mem, s_before, GUEST);
            s_reserved = rnd(2) ? w.cursor : (w.in + 656) & ~127u; s_told = 0;
            const int small = count + born <= SMALL_JOB_LIMIT;
            const int ok = small_job_do(SMALL_JOB_PARTICLES, (const uint8_t*)e.at, e.n, params, 0);
            CHECK(ok == small, "%u particles: %s", count + born, ok ? "done" : "handed over");
            if (!ok) {
                CHECK(!memcmp(g_mem, s_before, GUEST), "handed over: nothing written");
                handed++;
                CHECK(small_job_do(SMALL_JOB_PARTICLES, (const uint8_t*)e.at, e.n, params, 1), "the queue is full: done all the same");
            } else done++;
            const int is_same = !memcmp(g_mem, s_theirs, GUEST);
            CHECK(is_same, "round %u, step %u: the same memory", round, step);
            CHECK(!s_locks && (s_told || s_reserved == w.cursor), "who had reserved a line is told");
            same += (uint32_t)is_same;
            const uint32_t t = w.records;       /* the next step reads what this one wrote (the game has two buffers) */
            w.records = out;
            memmove(at_ea(t), at_ea(out), PARTICLES_MAX * 32);
            w.records = t;
            P32(w.in + FX_VIEW_POINTS_END, w.sprites_end);
        }
    }
    printf("%u done at once, %u too large, %u the same; %u sprites\n", done, handed, same, drawn);
    CHECK(done > 500 && handed > 100 && drawn > 10000 && s_hooked, "all cases came");

    {   /* the shapes of input it takes */
        const uint32_t at = take_ea(0x20000);
        entries_t e = { 0, { 0 } };
        const uint8_t params[32] = { 0 };
        entry(&e, 320, at, 1); entry(&e, 144, at + 0x1000, 1); entry(&e, 64, at + 0x2000, 1); entry(&e, 144, at + 0x3000, 3); entry(&e, 0x9000, at + 0x4000, 1); entry(&e, 5120, 0, 2);
        CHECK(small_job_do(SMALL_JOB_SPARKS, (const uint8_t*)e.at, e.n, params, 0) && s_seen[0] == 0x2A0 + 0x9000 && s_seen[1] == 5 && s_seen[2] == 32 && s_seen[3], "sparks: %u bytes in %u pieces", s_seen[0], s_seen[1]);
        CHECK(!small_job_do(SMALL_JOB_ARCS, (const uint8_t*)e.at, e.n, params, 0), "other settings than arcs have");
        CHECK(!small_job_do(SMALL_JOB_SPARKS, (const uint8_t*)e.at, 3, params, 0), "settings that end too soon");
        at_ea(at + 0x3000)[0] = 200;
        CHECK(!small_job_do(SMALL_JOB_SPARKS, (const uint8_t*)e.at, e.n, params, 0) && small_job_do(SMALL_JOB_SPARKS, (const uint8_t*)e.at, e.n, params, 1), "too much work, unless there is no other way");
        e.at[3 * 3 + 1] = 0;
        CHECK(!small_job_do(SMALL_JOB_SPARKS, (const uint8_t*)e.at, e.n, params, 1), "a state that is not there");
    }
    CHECK(!g_wrong, "%d wrong transfers", g_wrong);
    printf("small jobs: %d checks, %d failed\n", s_passed + s_fails, s_fails);
    (void)particles_main;
    return s_fails != 0;
}
