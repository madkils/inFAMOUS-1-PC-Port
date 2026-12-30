/* rsx_title_camera.inc -- PS3_UP_CAMERA=title: the title sends each picture's camera itself (ps3emu/title_camera.h), the draw
 * engine's part of the way. Included by rsx_draw_engine.c in front of the jitter, whose one place (eng_jitter_add) all paths of
 * a scene draw go through, the native lists' and the city's too: the first one of them sends the camera, with its own viewport. */
#include "title_camera_math.h"
#include "same_reach.h"
unsigned long long ilp_now_us(void);
#define TCAM_RING 64u                                   /* cameras on their way: one or two a picture */
static struct {
    title_camera ring[TCAM_RING];
    u32 number;                                         /* (the title's thread) */
    title_camera c, was;                                /* (the draw thread:) what came last, what was sent last */
    int waits, sent;
    u32 gf, at;                                         /* the game frame and the present it was sent in */
    u32 zloc, zoff;                                     /* the depth buffer of that first scene draw */
    float d[32];
    u32 n, n_cut, n_kept, n_none, n_lost, said;
} s_tcam;

uint32_t title_camera_send(const title_camera* c)
{
    const u32 n = ++s_tcam.number ? s_tcam.number : ++s_tcam.number;
    title_camera* r = &s_tcam.ring[n % TCAM_RING];
    __atomic_store_n(&r->number, 0u, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    memcpy(&r->cut, &c->cut, sizeof *r - offsetof(title_camera, cut));
    __atomic_store_n(&r->number, n, __ATOMIC_RELEASE);
    return n;
}
/* cellGcmSys.c, in stream order: a picture begins here */
void rsx_draw_engine_title_camera(u32 number)
{
    const title_camera* const from = &s_tcam.ring[number % TCAM_RING];
    title_camera c;
    const int there = __atomic_load_n(&from->number, __ATOMIC_ACQUIRE) == number;
    if (there) { c = *from; __atomic_thread_fence(__ATOMIC_ACQUIRE); }
    if (!there || __atomic_load_n(&from->number, __ATOMIC_RELAXED) != number || !tcam_ok(&c)) {
        if (s_tcam.n_lost++ < 4u) fprintf(stderr, "[up] a picture's camera %s: no motion vectors for it\n", there ? "has no numbers to use" : "came too late");
        return;
    }
    /* one nobody drew with is forgotten here: a small picture's in front of the big one. But not that the game cut there: it says so once,
     * and only the numbers were left to find it, which let 40 degrees or 5 m pass */
    if (s_tcam.waits && s_tcam.c.cut && !c.cut) { c.cut = 1; s_tcam.n_kept++; }
    s_tcam.c = c; s_tcam.waits = 1;
    s_gf_comp = 0;                                      /* the next composite ends another picture, whichever way its scene is drawn */
}
static int eng_tcam_log(void)
{
    static int lg = -1;                                 /* PS3RECOMP_UP_CAMLOG=1: a line a picture */
    if (__builtin_expect(lg < 0, 0)) { const char* e = getenv("PS3RECOMP_UP_CAMLOG"); lg = e && *e == '1'; }
    return lg && s_tcam.said < 6000u && ++s_tcam.said;
}
/* THINGS THAT MOVE (title_camera.h). Taken as they come, one a thing and picture; a thing whose matrix in the last picture is
 * known becomes a mover: its box now and then. They go to the backend with the composite, the big ones first: a car's wheels have boxes of their own
 * inside of the car's. A busy street has 190 of them; when there is no room the smallest one goes without, not the last one. */
#define TMOV_RING 2048u
#define TMOV_SEEN 2048u
#define TMOV_FAR  300.0                                 /* units a frame: farther is put there, not moved; at more pictures a second less (same_reach.h) */
#define TMOV_BIG  1500.0                                /* half a box: a sky or a whole block that turns would take everything in it along */
typedef struct { u32 number, name; float v[21]; u32 before, now; } tmov_said;
volatile uint32_t g_title_movers;
static struct {
    tmov_said ring[TMOV_RING];
    u32 number;                                         /* (the thread that reads the commands) */
    struct { u32 name, gf, now; float v[21]; } seen[TMOV_SEEN];                /* (the draw thread) */
    float out[TMOV_MAX][32], size[TMOV_MAX];
    u32 n, said, n_all, n_new, n_not, n_lost, pictures;
    same_pace pace; float reach;                         /* how far one of them can have got since the last picture; 0: TMOV_FAR */
} s_tmov;

/* words: the TMOV_WORDS - 1 behind the token, big-endian */
u32 rsx_draw_engine_title_mover_put(const void* words)
{
    const u32 n = ++s_tmov.number ? s_tmov.number : ++s_tmov.number;
    tmov_said* const r = &s_tmov.ring[n % TMOV_RING];
    u32 w[TMOV_WORDS - 1];
    memcpy(w, words, sizeof w);
    for (u32 i = 0; i < TMOV_WORDS - 1; i++) w[i] = __builtin_bswap32(w[i]);
    __atomic_store_n(&r->number, 0u, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    r->name = w[0]; memcpy(r->v, &w[1], sizeof r->v); r->before = w[22]; r->now = w[23];
    __atomic_store_n(&r->number, n, __ATOMIC_RELEASE);
    return n;
}
/* the box -1..1 to the world minus `org`: three axes and the middle */
static void tmov_box(const float v[21], const float lo[3], const float hi[3], const float org[3], float m[12])
{
    for (int k = 0; k < 3; k++) {
        double at = (double)v[9 + k] + ((double)v[12 + k] - (double)org[k]);
        for (int a = 0; a < 3; a++) {
            const double e = 0.5 * ((double)hi[a] - lo[a]);
            m[3 * a + k] = (float)(v[3 * a + k] * (e > 0.25 ? e : 0.25));
            at += v[3 * a + k] * 0.5 * ((double)hi[a] + lo[a]);
        }
        m[9 + k] = (float)at;
    }
}
/* now, was: a thing's 21 numbers in this picture and the one before -> set_mover's 32. 0 = not one to have vectors of its own */
static int tmov_make(const float now[21], const float was[21], double reach, float out[32], float* size)
{
    for (int i = 0; i < 21; i++) if (!(now[i] > -1e9f && now[i] < 1e9f)) return 0;
    memset(out, 0, 32 * sizeof *out);
    tmov_box(now, now + 15, now + 18, now + 12, out); tmov_box(was, now + 15, now + 18, now + 12, out + 12);     /* (the same box: another level of detail has another) */
    double big = 0, far_ = 0;
    for (int a = 0; a < 3; a++) {
        const double l = sqrt((double)out[3 * a] * out[3 * a] + (double)out[3 * a + 1] * out[3 * a + 1] + (double)out[3 * a + 2] * out[3 * a + 2]);
        out[27 + a] = (float)l; big += l * l;
        const double d = (double)out[21 + a] - out[9 + a]; far_ += d * d;
    }
    memcpy(out + 24, now + 12, 12);
    *size = (float)big;
    return big < TMOV_BIG * TMOV_BIG && far_ < reach * reach;
}
/* a mover of this size: where it goes; TMOV_MAX = nowhere, all there are are bigger */
static u32 tmov_room(float size)
{
    if (s_tmov.n < TMOV_MAX) return s_tmov.n++;
    u32 least = 0;
    for (u32 i = 1; i < TMOV_MAX; i++) if (s_tmov.size[i] < s_tmov.size[least]) least = i;
    s_tmov.n_not++;                                     /* (one of the two) */
    return s_tmov.size[least] < size ? least : TMOV_MAX;
}
/* Is it still the same thing? The name is the object's place in the memory, and the next object may get it. Another level of detail has about
 * the same box; one with an edge more than half as long again, or shorter by as much, is somebody else and has not moved from there.
 * (Small ones: what a hand's width more or less is says nothing.) PS3_PC_MOVER_SAME=0: not looked at. */
static int tmov_same(const float now[21], const float was[21])
{
    static int on = -1;
    if (__builtin_expect(on < 0, 0)) { const char* e = getenv("PS3_PC_MOVER_SAME"); on = !(e && *e == '0'); }
    for (int a = 0; on && a < 3; a++) {
        const float l = now[18 + a] - now[15 + a], k = was[18 + a] - was[15 + a], more = l > k ? l : k, less = l > k ? k : l;
        if (more > 1.5f * less + 20.0f) return 0;
    }
    return 1;
}
static void tmov_take(const tmov_said* said)
{
    const tmov_said c = *said;
    const u32 h = (c.name >> 4) * 0x9E3779B1u >> 21;
    u32 at = h;
    for (u32 i = 0; i < 8u; i++) {                      /* its own place, or the one that was not used for the longest */
        const u32 k = (h + i) % TMOV_SEEN;
        if (s_tmov.seen[k].name == c.name) { at = k; break; }
        if (s_gf - s_tmov.seen[k].gf > s_gf - s_tmov.seen[at].gf) at = k;
    }
    const int known = s_tmov.seen[at].name == c.name;
    if (known && s_tmov.seen[at].gf == s_gf) return;    /* (another of its materials) */
    s_tmov.n_all++;
    if (!known || s_tmov.seen[at].now != c.before || !tmov_same(c.v, s_tmov.seen[at].v)) s_tmov.n_new++;      /* (not how long ago: it may have stood still since) */
    else {
        float out[32], size;
        const u32 to = tmov_make(c.v, s_tmov.seen[at].v, s_tmov.reach > 0.0f ? s_tmov.reach : TMOV_FAR, out, &size) ? tmov_room(size) : (s_tmov.n_not++, TMOV_MAX);
        if (to < TMOV_MAX) { memcpy(s_tmov.out[to], out, sizeof out); s_tmov.size[to] = size; }
    }
    s_tmov.seen[at].name = c.name; s_tmov.seen[at].gf = s_gf; s_tmov.seen[at].now = c.now; memcpy(s_tmov.seen[at].v, c.v, sizeof c.v);
}
/* SMALL PIECES (title_camera.h): records = the first copy's record, its place in the guest's memory. Each piece that flew becomes a box
 * with sides along the world's axes, as wide as it reaches. A pass that draws them again (a shadow) says nothing new. */
static void eng_tcam_pieces(const u8* records)
{
    static struct { const u8* at; u32 gf; } done[32]; static u32 n_done;
    tmov_pieces h;
    memcpy(&h, records - sizeof h, sizeof h);
    if (h.magic != TMOV_PIECES || !h.n || h.n > TMOV_PIECES_MAX || h.copies > 4096u || !(h.reach > 0.0f && h.reach < 1000.0f)) return;
    for (u32 i = 0; i < 32u; i++) if (done[i].at == records && done[i].gf == s_gf) return;
    done[n_done % 32u].at = records; done[n_done++ % 32u].gf = s_gf;
    for (u32 i = 0; i < h.n; i++) {
        tmov_piece p; float r[12], now[21] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 }, was[21], out[32], size;
        memcpy(&p, records - sizeof h - (size_t)(i + 1u) * sizeof p, sizeof p);
        if (p.k >= h.copies) return;
        for (u32 k = 0; k < 12u; k++) { u32 w; memcpy(&w, records + (size_t)p.k * TMOV_COPY + 4u * k, 4); w = __builtin_bswap32(w); memcpy(&r[k], &w, 4); }
        const float half = h.reach * sqrtf(r[0] * r[0] + r[4] * r[4] + r[8] * r[8]);        /* (a turn times the size) */
        memcpy(was, now, sizeof was);
        for (u32 k = 0; k < 3u; k++) {
            const double to = (double)h.place[3][k] - h.eye[k];
            now[9 + k] = (float)(to + (double)h.place[0][k] * r[3] + (double)h.place[1][k] * r[7] + (double)h.place[2][k] * r[11]);
            was[9 + k] = (float)(to + (double)h.place[0][k] * p.was[0] + (double)h.place[1][k] * p.was[1] + (double)h.place[2][k] * p.was[2]);
            now[12 + k] = was[12 + k] = h.eye[k]; now[15 + k] = was[15 + k] = -half; now[18 + k] = was[18 + k] = half;
        }
        s_tmov.n_all++;
        const u32 to = tmov_make(now, was, TMOV_FAR, out, &size) ? tmov_room(size) : (s_tmov.n_not++, TMOV_MAX);
        if (to < TMOV_MAX) { memcpy(s_tmov.out[to], out, sizeof out); s_tmov.size[to] = size; }
    }
}
/* cellGcmSys.c, in stream order */
void rsx_draw_engine_title_mover(u32 number)
{
    const tmov_said* const from = &s_tmov.ring[number % TMOV_RING];
    if (!g.be || !g.be->set_mover) return;
    const int there = __atomic_load_n(&from->number, __ATOMIC_ACQUIRE) == number;
    const tmov_said c = *from;
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (!there || __atomic_load_n(&from->number, __ATOMIC_RELAXED) != number) { s_tmov.n_lost++; return; }
    tmov_take(&c);
}
/* rsx_pcr_lists.c, PCR_OP_MOVED: the same numbers, in a list of the draw thread's */
void rsx_draw_engine_title_moved(const u32* w)
{
    tmov_said c;
    if (!g.be || !g.be->set_mover) return;
    c.number = 0; c.name = w[0]; memcpy(c.v, &w[1], sizeof c.v); c.before = w[22]; c.now = w[23];
    tmov_take(&c);
}
static __attribute__((noinline)) void eng_tcam_movers(void)
{
    const u32 n = s_tmov.n;
    u32 order[TMOV_MAX];
    for (u32 i = 0; i < n; i++) {
        u32 k = i;
        for (; k && s_tmov.size[order[k - 1u]] < s_tmov.size[i]; k--) order[k] = order[k - 1u];
        order[k] = i;
    }
    for (u32 i = 0; i < n; i++) pcd_be()->set_mover(g.be->user, s_tmov.out[order[i]]);
    s_tmov.n = 0;
}
/* are they wanted? A picture with a jitter is one of a temporal method; the title's jobs are a frame ahead, so it holds for a while */
static void tmov_ask(const float* jit)
{
    static int on = -1;
    if (__builtin_expect(on < 0, 0)) {
        const char* e = getenv("PS3_PC_MOVER_MV");
        on = !(e && *e == '0') && g.be->set_mover;
        fprintf(stderr, "[up] motion vectors of cars and other moving things (PS3_PC_MOVER_MV): %s\n", on ? "their own" : "the camera's");
    }
    if (on && (jit[0] != 0.0f || jit[1] != 0.0f)) g_title_movers = 16u;
    else if (g_title_movers) g_title_movers = g_title_movers - 1u;
    s_tmov.reach = same_reach(&s_tmov.pace, ilp_now_us());
    if (g_title_movers && ++s_tmov.pictures % 1800u == 0u && s_tmov.said++ < 200u)
        fprintf(stderr, "[up] moving things, all in all: %u told, %u without a picture before, %u too big, too far or too many, %u lost\n",
                s_tmov.n_all, s_tmov.n_new, s_tmov.n_not, s_tmov.n_lost);
}
/* the first scene draw of a picture: xf is its viewport epilogue without the jitter */
static __attribute__((noinline)) void eng_tcam_first_draw(const float* xf, const float* jit)
{
    s_tcam.waits = 0;
    if (!g.be->set_camera || (s_tcam.sent && s_tcam.gf == s_gf)) return;        /* (one a picture) */
    const int cut = !s_tcam.sent || g.frames - s_tcam.at > 2u || s_gf - s_tcam.gf > 1u || tcam_cut(&s_tcam.was, &s_tcam.c);
    tcam_packet(&s_tcam.c, xf, jit, cut, s_tcam.d);
    tmov_ask(jit);
    s_tcam.was = s_tcam.c; s_tcam.gf = s_gf; s_tcam.at = g.frames;
    { rsx_dsp_surface sf;
      rsx_dsp_get_surface(&g.rsx, &sf);                 /* (the targets are the registers' on every path) */
      s_tcam.zloc = sf.zeta_location; s_tcam.zoff = sf.zeta_offset; }
    s_tcam.n++; s_tcam.n_cut += (u32)cut;
    if (!s_tcam.sent) { s_tcam.sent = 1; fprintf(stderr, "[up] the title's camera is there: motion vectors from now on (near %g, far %g, half angles' tangents %.4f %.4f)\n",
                                                 s_tcam.c.znear, s_tcam.c.zfar, s_tcam.c.tan_x, s_tcam.c.tan_y); }
    if (eng_tcam_log())
        fprintf(stderr, "[upcam] f %u picture %u at %.2f %.2f %.2f jitter %.6f %.6f cut %d (asked %u) | cuts %u of %u, pictures without %u\n", g.frames, s_gf,
                s_tcam.c.eye[0], s_tcam.c.eye[1], s_tcam.c.eye[2], jit[0], jit[1], cut, s_tcam.c.cut, s_tcam.n_cut, s_tcam.n, s_tcam.n_none);
    pcd_be()->set_camera(g.be->user, s_tcam.d);
}
/* the composite: is it one of a picture without a scene? Then the last camera again as a cut and without a jitter (nothing was
 * drawn with one), so that no upscaler mixes it with anything */
static __attribute__((noinline)) void eng_tcam_composite(void)
{
    if (!s_tcam.sent || s_tcam.gf == s_gf || !g.be->set_camera) return;
    s_tcam.d[24] = s_tcam.d[25] = 0.0f; s_tcam.d[26] = 1.0f;
    s_tcam.n_none++;
    pcd_be()->set_camera(g.be->user, s_tcam.d);
}
/* The scene's depth buffer for the composite (rsx_draw_backend.set_composite): inFAMOUS 2 has it bound there, another title may
 * put its frame together in a target of its own without one. 0 = the bound one. */
static u32 eng_tcam_depth(void)
{
    if (!s_tcam.sent) return 0;
    for (u32 i = 0; i < g.n_zdepths; i++)
        if (g.zdepths[i].handle && g.zdepths[i].location == s_tcam.zloc && g.zdepths[i].offset == s_tcam.zoff) return g.zdepths[i].handle;
    return 0;
}
