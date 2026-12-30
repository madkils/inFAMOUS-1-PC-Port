/* The debris job (../jobmod_c83dc5b0b7ee.c) on settings made up here; fake_job.h says how to build it.
 *   t.exe [work/jobrec/49/ovl214_*.jrec ...]
 * With recordings (engine/runtime/spu/spu_jobrec.c; they hold the game's data and are not in the repository) it is also compared with what the
 * game's own code made of the same input, byte by byte within the marks and limits that the check in the game uses. */
#define NATIVE_IMAGE_jobmod_c83dc5b0b7ee_e6790 1
#include "fake_job.h"
#include "../jobmod_c83dc5b0b7ee.c"

static volatile uint32_t s_movers;                          /* somebody asks for what moves */
static pc_city_host s_host = { .size = sizeof(pc_city_host), .movers = &s_movers };
const pc_city_host* pc_city_host_table(void) { return &s_host; }

typedef struct { uint32_t in, state, frame[2], drawn, drawn_end, cursor, cursor2, at, corners, faces; int turn; } world_t;
static void unit_place(uint32_t ea) { for (uint32_t i = 0; i < 16; i++) PF(ea + 4 * i, i % 5 == 0 ? 1.0f : 0.0f); }
static world_t make_world(float wide, float dt)
{
    world_t w;
    memset(&w, 0, sizeof w);
    w.in = take_ea(SETTINGS); w.state = take_ea(0x120); w.frame[0] = take_ea(ROOM * PIECE); w.frame[1] = take_ea(ROOM * PIECE);
    w.drawn = take_ea(0x10000); w.drawn_end = w.drawn + 0x10000; w.cursor = take_ea(4); w.cursor2 = take_ea(4);
    w.at = take_ea(AT_SIZE); w.corners = take_ea(48); w.faces = take_ea(16);
    memset(at_ea(w.in), 0, SETTINGS); memset(at_ea(w.at), 0, AT_SIZE);
    fake_view(w.in, 100000, dt, wide, w.cursor, w.drawn_end, w.cursor2, 0);
    PF(w.in + BIRTH_MIN, 100.0f); PF(w.in + BIRTH_MIN + 4, -5.0f); PF(w.in + BIRTH_MIN + 8, 2.0f);
    PF(w.in + BIRTH_MAX, 110.0f); PF(w.in + BIRTH_MAX + 4, 5.0f); PF(w.in + BIRTH_MAX + 8, 3.0f);
    P32(w.in + BIRTH_SHAPE, 1);
    PF(w.in + BIRTH_DIRECTION + 8, 1.0f);
    PF(w.in + BIRTH_SPEED, 100.0f); PF(w.in + BIRTH_SPEED + 4, 200.0f);
    PF(w.in + BIRTH_CONE + 4, 0.5f); PF(w.in + BIRTH_SPREAD, 1.0f); PF(w.in + BIRTH_FLATTEN, 1.0f);
    PF(w.in + BIRTH_LIFE, 0.5f); PF(w.in + BIRTH_LIFE + 4, 1.0f);
    PF(w.in + IN_SIZES, 0.5f); PF(w.in + IN_SIZES + 4, 2.0f);
    PF(w.in + IN_SIZE, 1.0f); PF(w.in + IN_ALPHA, 1.0f);
    PF(w.in + IN_FADE_START, 20000.0f); PF(w.in + IN_FADE_END, 30000.0f);
    PF(w.in + IN_BOUNCE, 0.5f); PF(w.in + IN_BOUNCE + 4, 0.5f);
    PF(w.in + IN_REACH, 10.0f); PF(w.in + IN_RADIUS, 5.0f);
    unit_place(w.in + IN_PLACE); unit_place(w.in + IN_SLOWER); unit_place(w.in + IN_SPIN_SLOWER); unit_place(w.at);
    PF(w.in + IN_PLANES + 8, 1.0f);                         /* the floor: z = 0 */
    P32(w.in + IN_SEED, 4711);
    PF(w.at + AT_AZIMUTH_STEP, 0.7f);
    return w;
}
static int step_world(world_t* w, uint32_t born)
{
    fake_job f;
    const uint32_t top = g_top, count = G32(w->in + IN_COUNT);
    P32(w->in + IN_BORN, born);
    P32(w->cursor, w->drawn);
    P32(w->cursor2, w->frame[w->turn ^ 1]);
    P32(w->in + FX_VIEW_RECORDS_END, w->frame[w->turn ^ 1] + ROOM * PIECE);
    fake_begin(&f, 1, w->state, 0);
    fake_piece(&f, w->in, SETTINGS);
    if (born) {
        fake_piece(&f, w->at, AT_SIZE);
        if (G16(w->in + BIRTH_MESH_POINTS)) fake_piece(&f, w->corners, 48);
        if (G16(w->in + BIRTH_MESH_FACES)) fake_piece(&f, w->faces, 16);
    }
    if (count) fake_piece(&f, w->frame[w->turn], count * PIECE);
    const int done = fake_run(&f, &g_job);
    if (done) {
        CHECK(G32(w->state + IN_SENT - IN_PLACE) == count + born, "%u are sent", G32(w->state + IN_SENT - IN_PLACE));
        memcpy(at_ea(w->in + IN_PLACE), at_ea(w->state), SETTINGS - IN_PLACE);
        w->turn ^= 1;
    }
    g_top = top;
    return done;
}
/* one piece that lives for ten seconds */
static uint32_t one_piece(world_t* w, float x, float z, float vx, float vz)
{
    const uint32_t p = w->frame[w->turn];
    memset(at_ea(p), 0, PIECE);
    PF(p + P_TURN + 12, 1.0f);
    PF(p + P_PLACE, x); PF(p + P_PLACE + 8, z); PF(p + P_SIZE, 1.0f); PF(p + P_SPEED, vx); PF(p + P_SPEED + 8, vz);
    P32(p + P_BIRTH, 100000); P32(p + P_DEATH, 114400);
    P32(w->in + IN_COUNT, 1);
    return p;
}
static float length3(uint32_t ea) { return sqrtf(GF(ea) * GF(ea) + GF(ea + 4) * GF(ea + 4) + GF(ea + 8) * GF(ea + 8)); }

/* A piece is thrown along the floor and falls on it. How far has it slid, how does it move and spin after `seconds`? */
static void slide(float rate, float seconds, float* x, float* v, float* spin)
{
    world_t w = make_world(100000.0f, 1.0f / rate);
    at_ea(w.in + IN_PLANE_COUNT)[0] = 1;
    PF(w.in + IN_BOUNCE, 0.0f); PF(w.in + IN_BOUNCE + 4, 0.0f);
    PF(w.in + IN_FRICTION, 0.3f); PF(w.in + IN_FRICTION + 4, 0.3f);
    PF(w.in + IN_SLOWER + 0x38, -1000.0f / rate);
    one_piece(&w, 100.0f, 5.0f, 600.0f, 0.0f);
    for (int i = 1, n = (int)(rate * seconds + 0.5f); i <= n; i++) {
        P32(w.in + FX_VIEW_NOW, 100000 + (uint32_t)((float)i * 1440.0f / rate));
        CHECK(step_world(&w, 0) && G32(w.in + IN_COUNT) == 1, "it slides");
    }
    const uint32_t p = w.frame[w.turn];
    CHECK(fabsf(GF(p + P_PLACE + 8) - 5.0f) < 0.01f && at_ea(p + P_TOUCHED)[0] == 1, "it stays on the floor: %g", GF(p + P_PLACE + 8));
    *x = GF(p + P_PLACE) - 100.0f; *v = GF(p + P_SPEED); *spin = GF(p + P_SPIN + 4);
}

/* ---- recorded jobs ---- */
typedef struct { char magic[8]; uint32_t version, header, state, event; int32_t module; uint32_t entry, ret, number, spu, events, data, lines; } rec_head;
typedef struct { uint8_t type, stream; uint16_t command; uint32_t a, ea, size, d, length, at; } rec_event;
enum { REC_DMA = 4, REC_STORE = 0x40000, REC_SETS = 0xDF0, REC_BUFFERS = 0xEB0, REC_SLOT = 0x12E0, REC_PARAMS = 0xC40, REC_INPUT = 0xB800 };
static struct { const uint8_t *store, *data; const rec_event *event, *end; uint32_t ea, size, adds, puts, wrong; } g_rec;
static const uint8_t* rec_read(wws_njob* nj, uint32_t ea, uint32_t size)
{
    static uint8_t other[0x4000];                           /* the job only asks whether the rest is there */
    (void)nj;
    return ea >= g_rec.ea && ea - g_rec.ea + size <= g_rec.size ? g_rec.store + REC_INPUT + (ea - g_rec.ea) : size <= sizeof other ? other : NULL;
}
static const rec_event* rec_put_of(uint32_t which)          /* 0 the state, 1 the pieces, 2 the matrices: the order of the game's code */
{
    for (const rec_event* e = g_rec.event; e < g_rec.end; e++) if (e->type == REC_DMA && (e->command & 0x60) == 0x20 && !which--) return e;
    return NULL;
}
static uint32_t rec_add(wws_njob* nj, uint32_t ea, uint32_t v)
{
    (void)nj; (void)ea; (void)v;
    const rec_event* const e = rec_put_of(2 - g_rec.adds++);
    return e ? e->ea : 0;
}
static void rec_put(wws_njob* nj, uint32_t ea, const uint8_t* src, uint32_t size, const uint8_t* marks)
{
    (void)nj;
    g_rec.puts++;
    for (uint32_t k = 0; k < 3; k++) {
        const rec_event* const e = rec_put_of(k);
        if (!e || e->ea != ea) continue;
        wws_ndiff d;
        const uint32_t at = e->length == size ? wws_njob_differ(&g_job, src, g_rec.data + e->at, size, marks, &d) : 0;
        if (at != size) { g_rec.wrong++; printf("  output %u, byte 0x%X of 0x%X: %08X, recorded %08X\n", k, at, size, fx_u32(src + (at & ~3u)), fx_u32(g_rec.data + e->at + (at & ~3u))); }
        return;
    }
    g_rec.wrong++;
}
static void check_recorded(const char* name)
{
    FILE* const f = fopen(name, "rb");
    CHECK(f, "%s is not there", name);
    if (!f) return;
    fseek(f, 0, SEEK_END); const long size = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t* const file = malloc((size_t)size + 1);
    const int all = fread(file, 1, (size_t)size, f) == (size_t)size;
    fclose(f);
    const rec_head* const h = (const rec_head*)file;
    CHECK(all && size > REC_STORE && h->event == sizeof(rec_event), "%s is not a recording", name);
    memset(&g_rec, 0, sizeof g_rec);
    g_rec.store = file + h->header + h->state + 128 * 16;
    g_rec.event = (const rec_event*)(g_rec.store + REC_STORE); g_rec.end = g_rec.event + h->events;
    g_rec.data = (const uint8_t*)g_rec.end;
    const uint8_t* const buffer = g_rec.store + REC_BUFFERS + 8 * g_rec.store[REC_SETS + 64 * fx_u32(g_rec.store + REC_SLOT) + 3];
    g_rec.ea = fx_u32(buffer + 4); g_rec.size = fx_u16(buffer + 2) << 4;
    wws_njob nj;                                            /* without a job entry: it is compared (fx_check.h) */
    memset(&nj, 0, sizeof nj);
    nj.read = rec_read; nj.put = rec_put; nj.atomic_add = rec_add;
    nj.params = g_rec.store + REC_PARAMS; nj.params_len = 32;
    nj.buf[0].used = nj.buf[0].load = 1; nj.buf[0].ea = g_rec.ea; nj.buf[0].size = g_rec.size;
    const int done = g_job.run(&nj);
    CHECK(done && g_rec.puts == 3 && !g_rec.wrong, "%s: done %d (0x%X), %u outputs, %u differ", name, done, nj.fallback, g_rec.puts, g_rec.wrong);
    printf("  recorded job of 0x%X bytes: %s\n", g_rec.size, done && !g_rec.wrong ? "the same" : "NOT THE SAME");
    free(file);
}

int main(int count, char** names)
{
    for (int i = 1; i < count; i++) check_recorded(names[i]);
    {   /* births, a life, and the end of it, 60 frames a second */
        world_t w = make_world(4000.0f, 1.0f / 60.0f);
        const uint32_t in = w.in;
        CHECK(step_world(&w, 100), "it runs");
        CHECK(G32(in + IN_COUNT) == 100 && G32(in + IN_BORN) == 0 && G32(in + IN_DRAWN) == 100, "100 are born: %u", G32(in + IN_COUNT));
        CHECK(G32(in + IN_DRAWN_AT) == w.drawn && G32(in + IN_PIECES_AT) == w.frame[w.turn], "where they went");
        CHECK(G32(w.cursor) == w.drawn + 5200 && G32(w.cursor2) == w.frame[w.turn] + 8000, "room for them: %u", G32(w.cursor) - w.drawn);
        CHECK(g_adds == 2 && g_puts == 3 && g_put_bytes == 0x120 + 8000 + 5200, "written once: %u, %u", g_puts, g_put_bytes);
        for (uint32_t i = 0; i < 100; i++) {
            const uint32_t p = w.frame[w.turn] + PIECE * i;
            const float v = length3(p + P_SPEED), life = (float)(G32(p + P_DEATH) - G32(p + P_BIRTH)) / 1440.0f, most = v * 0.0100001f;
            CHECK(v >= 99.9f && v <= 200.1f && GF(p + P_SPEED + 8) >= v * 0.87f, "piece %u flies %g up %g", i, v, GF(p + P_SPEED + 8));
            CHECK(life >= 0.499f && life <= 1.001f && G32(p + P_BIRTH) == 100000, "piece %u lives %g", i, life);
            CHECK(GF(p + P_PLACE) >= 100.0f - v / 60.0f && GF(p + P_PLACE) <= 110.0f + v / 60.0f && GF(p + P_SIZE) >= 0.5f && GF(p + P_SIZE) <= 2.0f, "piece %u is there: %g, size %g", i, GF(p + P_PLACE), GF(p + P_SIZE));
            for (uint32_t k = 0; k < 3; k++) CHECK(fabsf(GF(p + P_SPIN + 4 * k)) <= most, "piece %u spins %g", i, GF(p + P_SPIN + 4 * k));
        }
        for (uint32_t frame = 1; frame < 65; frame++) {
            const uint32_t now = 100000 + 24 * frame, old = w.frame[w.turn], before = G32(in + IN_COUNT);
            P32(in + FX_VIEW_NOW, now);
            uint32_t lives = 0;
            float sum = 0, sum2 = 0;
            for (uint32_t i = 0; i < before; i++) if (G32(old + PIECE * i + P_DEATH) > now) { lives++; sum += GF(old + PIECE * i + P_PLACE + 8) + GF(old + PIECE * i + P_SPEED + 8) / 60.0f; }
            CHECK(step_world(&w, 0), "frame %u", frame);
            CHECK(G32(in + IN_COUNT) == lives && G32(in + IN_DRAWN) == lives, "frame %u: %u of %u", frame, G32(in + IN_COUNT), lives);
            for (uint32_t i = 0; i < lives; i++) { const uint32_t p = w.frame[w.turn] + PIECE * i; sum2 += GF(p + P_PLACE + 8); CHECK(G32(p + P_DEATH) > now, "a dead one in the list"); }
            CHECK(fabsf(sum - sum2) < 0.01f, "frame %u: they fly on, %g for %g", frame, sum2, sum);
        }
        CHECK(G32(in + IN_COUNT) == 0 && G32(in + IN_DRAWN) == 0 && G32(in + IN_DRAWN_AT) == 0, "none is left");
        P32(in + IN_COUNT, 0);
        CHECK(step_world(&w, 0) && G32(in + IN_PIECES_AT) == 0 && G32(in + IN_BOX) == 0x7FFFFFFFu && G32(in + IN_BOX + 12) == 0xFFFFFFFFu && g_adds == 0 && g_puts == 1, "an empty box, no room taken");
    }
    {   /* what is drawn: a quarter turn about z in ten frames, size, place, colour */
        world_t w = make_world(4000.0f, 0.01f);
        uint32_t p = one_piece(&w, 100.0f, 50.0f, 0.0f, 0.0f);
        PF(p + P_SPIN + 8, 15.7079633f); PF(p + P_SIZE, 3.0f);
        PF(w.in + IN_ALPHA, 0.5f); PF(w.in + IN_SIZE + 4, -1.0f);
        for (uint32_t i = 1; i <= 10; i++) { P32(w.in + FX_VIEW_NOW, 100000 + 144 * i); CHECK(step_world(&w, 0) && G32(w.in + IN_DRAWN) == 1, "it turns"); }
        const uint32_t d = w.drawn;
        const float s = 3.0f * 0.9f;
        CHECK(fabsf(GF(d)) < 0.05f && fabsf(GF(d + 4) + s) < 0.02f && fabsf(GF(d + 16) - s) < 0.02f && fabsf(GF(d + 40) - s) < 0.001f && fabsf(GF(d + 8)) < 0.001f, "x becomes y: %g %g / %g %g", GF(d), GF(d + 4), GF(d + 16), GF(d + 20));
        CHECK(GF(d + 12) == 100.0f && GF(d + 28) == 0.0f && GF(d + 44) == 50.0f && G32(d + 48) == 0xFFFFFF80u, "its place and colour: %08X", G32(d + 48));
        CHECK(fabsf(GF(w.in + IN_BOX) - (100.0f - 27.0f)) < 0.01f && fabsf(GF(w.in + IN_BOX + 20) - (50.0f + 27.0f)) < 0.01f, "the box: %g..%g", GF(w.in + IN_BOX), GF(w.in + IN_BOX + 20));
        p = w.frame[w.turn];
        const float q = sqrtf(GF(p) * GF(p) + GF(p + 4) * GF(p + 4) + GF(p + 8) * GF(p + 8) + GF(p + 12) * GF(p + 12));
        CHECK(fabsf(q - 1.0f) < 1e-6f, "its turn stays one: %g", q);
        /* not in view; then too far away */
        w = make_world(-500.0f, 0.01f);
        one_piece(&w, 100.0f, 50.0f, 0.0f, 0.0f);
        CHECK(step_world(&w, 0) && G32(w.in + IN_DRAWN) == 0 && G32(w.in + IN_COUNT) == 1 && g_puts == 2, "outside of the view it lives on unseen");
        w = make_world(4000.0f, 0.01f);
        one_piece(&w, 100.0f, 50.0f, 0.0f, 0.0f);
        PF(w.in + IN_FADE_START, 10.0f); PF(w.in + IN_FADE_END, 50.0f);
        CHECK(step_world(&w, 0) && G32(w.in + IN_DRAWN) == 0, "far away it is not drawn");
    }
    {   /* the floor */
        world_t w = make_world(4000.0f, 0.01f);
        at_ea(w.in + IN_PLANE_COUNT)[0] = 1;
        one_piece(&w, 100.0f, 5.5f, 30.0f, -100.0f);
        CHECK(step_world(&w, 0), "down");
        uint32_t p = w.frame[w.turn];
        CHECK(GF(p + P_PLACE + 8) == 5.0f && fabsf(GF(p + P_SPEED + 8) - 50.0f) < 0.001f && GF(p + P_SPEED) == 30.0f && at_ea(p + P_TOUCHED)[0] == 1, "half of the speed comes back: %g, %g", GF(p + P_PLACE + 8), GF(p + P_SPEED + 8));
        CHECK(step_world(&w, 0) && at_ea(w.frame[w.turn] + P_TOUCHED)[0] == 0 && fabsf(GF(w.frame[w.turn] + P_PLACE + 8) - 5.5f) < 0.001f, "and up");
        PF(w.in + IN_FRICTION, 5.0f); PF(w.in + IN_FRICTION + 4, 5.0f);
        one_piece(&w, 100.0f, 5.5f, 35.0f, -100.0f);
        CHECK(step_world(&w, 0), "a rough floor");
        p = w.frame[w.turn];
        CHECK(fabsf(GF(p + P_SPEED) - 25.0f) < 0.001f && fabsf(GF(p + P_SPIN + 4) - 5.0f) < 0.001f, "it rolls: %g, %g", GF(p + P_SPEED), GF(p + P_SPIN + 4));
        at_ea(w.in + IN_LIES_FLAT)[0] = 1;
        p = one_piece(&w, 100.0f, 5.5f, 0.0f, -100.0f);
        PF(p, 0.6f); PF(p + 4, 0.0f); PF(p + 12, 0.8f);
        CHECK(step_world(&w, 0) && fabsf(GF(w.drawn + 40) - 1.0f) < 1e-5f && fabsf(GF(w.drawn + 8)) < 1e-5f && fabsf(GF(w.drawn + 24)) < 1e-5f, "it lies flat: %g %g %g", GF(w.drawn + 8), GF(w.drawn + 24), GF(w.drawn + 40));
        p = one_piece(&w, 100.0f, 5.5f, 0.0f, -100.0f);
        PF(p, 1.0f); PF(p + 12, 0.0f);
        CHECK(step_world(&w, 0) && fabsf(GF(w.drawn + 40) - 1.0f) < 1e-5f, "from its head, too: %g", GF(w.drawn + 40));
        at_ea(w.in + IN_ENDS_THERE)[0] = 1;
        one_piece(&w, 100.0f, 5.5f, 0.0f, -100.0f);
        CHECK(step_world(&w, 0) && G32(w.in + IN_COUNT) == 1 && G32(w.in + IN_DRAWN) == 1 && G32(w.frame[w.turn] + P_DEATH) == 100000 && GF(w.frame[w.turn] + P_SPEED + 8) == -100.0f, "it ends there");
        CHECK(step_world(&w, 0) && G32(w.in + IN_COUNT) == 0, "and is gone");
    }
    {   /* the same way at every frame rate */
        float x[4], v[4], s[4];
        const float rates[4] = { 60.0f, 30.0f, 144.0f, 300.0f };
        for (int i = 0; i < 4; i++) slide(rates[i], 0.5f, &x[i], &v[i], &s[i]);
        printf("  slides: %g %g %g %g; speed %g %g %g %g\n", x[0], x[1], x[2], x[3], v[0], v[1], v[2], v[3]);
        for (int i = 1; i < 4; i++) CHECK(fabsf(x[i] / x[0] - 1.0f) < 0.02f && fabsf(v[i] / v[0] - 1.0f) < 0.02f && fabsf(s[i] / s[0] - 1.0f) < 0.02f, "%g a second: %g far, %g fast, spin %g", rates[i], x[i], v[i], s[i]);
    }
    {   /* an emitter that is turned and moved: the same picture */
        world_t w = make_world(1000.0f, 0.01f);
        const float m[16] = { 0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 40, 1 };
        for (uint32_t i = 0; i < 16; i++) PF(w.in + IN_PLACE + 4 * i, m[i]);
        at_ea(w.in + IN_PLANE_COUNT)[0] = 1;
        one_piece(&w, 100.0f, -40.0f + 5.5f, 0.0f, -100.0f);
        CHECK(step_world(&w, 0) && fabsf(GF(w.frame[w.turn] + P_PLACE + 8) + 35.0f) < 1e-4f && fabsf(GF(w.in + IN_PLANES + 12) + 40.0f) < 1e-4f && G32(w.in + IN_DRAWN) == 1, "the floor is 40 lower there: %g", GF(w.in + IN_PLANES + 12));
    }
    {   /* where they were: in front of the matrices, for those that flew, and only when somebody asks */
        for (int ask = 0; ask < 2; ask++) {
            world_t w = make_world(4000.0f, 1.0f / 60.0f);
            const float m[16] = { 0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 7, 0, 40, 1 };
            for (uint32_t i = 0; i < 16; i++) PF(w.in + IN_PLACE + 4 * i, m[i]);
            s_movers = 0;
            CHECK(step_world(&w, 100), "100 of them");
            const uint32_t old = w.frame[w.turn];
            for (uint32_t i = 0; i < 100; i += 3) for (uint32_t k = 0; k < 3; k++) PF(old + PIECE * i + P_SPEED + 4 * k, 0.0f);       /* a third lies still */
            float was[100][3];
            for (uint32_t i = 0; i < 100; i++) for (uint32_t k = 0; k < 3; k++) was[i][k] = GF(old + PIECE * i + P_PLACE + 4 * k);
            s_movers = (uint32_t)ask;
            P32(w.in + FX_VIEW_POINTS_END, w.drawn + 0x20000);         /* (it keeps away from the end) */
            P32(w.in + FX_VIEW_NOW, 100024);
            const uint32_t unlike = g_unlike;
            CHECK(step_world(&w, 0) && G32(w.in + IN_DRAWN) == 100, "they fly on");
            if (ask) { CHECK(g_unlike != unlike, "a job that is compared says nothing of it"); g_unlike = unlike; }
            const uint32_t d = G32(w.in + IN_DRAWN_AT), front = ask ? sizeof(tmov_pieces) + TMOV_PIECES_MAX * sizeof(tmov_piece) : 0;
            CHECK(d == w.drawn + front && G32(w.cursor) == d + 5200 && g_adds == 2 && g_puts == 3u + (uint32_t)ask, "room: %u in front", d - w.drawn);
            if (!ask) continue;
            tmov_pieces h;
            memcpy(&h, at_ea(d - (uint32_t)sizeof h), sizeof h);
            CHECK(h.magic == TMOV_PIECES && h.n == TMOV_PIECES_MAX && h.copies == 100 && h.reach == 10.0f && h.place[0][1] == 1.0f && h.place[3][0] == 7.0f && h.place[3][2] == 40.0f, "what stands in front: %u", h.n);
            for (uint32_t i = 0; i < 3; i++) CHECK(h.eye[i] == GF(w.in + FX_VIEW_EYE + 4 * i), "the eye");
            for (uint32_t i = 0; i < h.n; i++) {
                tmov_piece q;
                memcpy(&q, at_ea(d - (uint32_t)sizeof h - (i + 1) * (uint32_t)sizeof q), sizeof q);
                CHECK(q.k < 100 && q.k % 3 && q.k == i + i / 2 + 1, "entry %u is of piece %u", i, q.k);
                CHECK(q.was[0] == was[q.k][0] && q.was[1] == was[q.k][1] && q.was[2] == was[q.k][2], "piece %u was there", q.k);
                CHECK(GF(d + DRAWN * q.k + 44) != q.was[2], "and is not now");
            }
            P32(w.in + FX_VIEW_POINTS_END, w.drawn + 5200 + 2000);
            CHECK(step_world(&w, 0) && G32(w.in + IN_DRAWN_AT) == w.drawn, "little room: without");
        }
        s_movers = 0;
    }
    {   /* births on a mesh, and what it leaves to the older way: nothing is written */
        world_t w = make_world(4000.0f, 0.01f);
        P32(w.in + BIRTH_SHAPE, 2); P32(w.in + BIRTH_DIR_KIND, 2); P16(w.in + BIRTH_MESH_POINTS, 3); P16(w.in + BIRTH_MESH_FACES, 1);
        PF(w.in + BIRTH_MESH_AREA, 100.0f); PF(w.faces, 100.0f); P16(w.faces + 4, 0); P16(w.faces + 6, 1); P16(w.faces + 8, 2);
        memset(at_ea(w.corners), 0, 48); PF(w.corners, 50.0f); PF(w.corners + 16, 60.0f); PF(w.corners + 32, 50.0f); PF(w.corners + 36, 20.0f);
        CHECK(step_world(&w, 64) && G32(w.in + IN_COUNT) == 64, "64 on a triangle: %u", G32(w.in + IN_COUNT));
        P16(w.faces + 8, 9);
        CHECK(!step_world(&w, 1) && g_puts == 0 && g_adds == 0, "a corner that is not there");
        at_ea(w.in + IN_PLANE_COUNT)[0] = 3;
        CHECK(!step_world(&w, 0) && g_puts == 0 && g_adds == 0, "three planes");
        at_ea(w.in + IN_PLANE_COUNT)[0] = 0; P32(w.in + IN_MORE, 16);
        CHECK(!step_world(&w, 0) && g_puts == 0 && g_adds == 0, "a block that nobody has seen");
        P32(w.in + IN_MORE, 0); P32(w.in + FX_VIEW_RECORDS, 0x10);
        CHECK(!step_world(&w, 0) && g_puts == 0 && g_adds == 0, "a cursor that is not there");
    }
    return fake_end("debris");
}
