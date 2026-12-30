/* rsx_film_seen.inc -- which draws use a picture of a film (PS3_PC_TV_UNSEEN, pc_film_seen.h; included by rsx_draw_engine.c).
 *
 * There are many ways to a draw here: the whole tail, the delta engine's kept state, the fast tail, kept materials, collected
 * batches, runs that go on with what is bound. None of them is marked by itself. They all end in the backend's table, so the table
 * is what is watched: binding textures notes which films are bound, every drawing call after it counts as drawn with them. A new way
 * to draw is covered without knowing of this. Which textures are films' is learned where all of them come from, the look-up
 * (eng_texture_slot), and by going through the cache when the films' buffers move, and now and then.
 *
 * What draws without binding here:
 *   the static city keeps its materials' textures itself: while it holds a film's, every drawing of the city counts;
 *   the still shadow maps (shadow_still) draw depth only, the passes of the port's own (post_run, gfx_run) read pictures of the
 *   scene, not of the game's textures.
 * Off, nothing is put in between: one test in the look-up is all that is left.
 *
 * PS3_PC_FILM_MASK (port/camera_view.cpp: how strongly; here: more than 0?): the same knowledge for the temporal methods. A television stands
 * still, so its vectors say, while its picture is another one 30 times a second. While such a method runs, the stencil value of a draw with a film's
 * picture gets the bit of things whose texture moves (ps3emu/title_camera.h). So does one with a texture the game wrote anew twice within
 * FLM_ANEW_FOR frames. The bit gets into the buffer only where the game writes a value whatever was there (PS3RECOMP_STENCIL_MARKS).
 * Not in it: the static city, whose materials are drawn all together, and full screens, which stand in no scene. */
#include "pc_film_seen.h"
unsigned long long ilp_now_us(void);

enum { FLM_MOST = 32, FLM_LOOK_EVERY = 64, FLM_ANEW = PC_FILM_SETS, FLM_ANEW_FOR = 60 };     /* FLM_ANEW: one more "set", no film: textures written anew */
#define FLM_SCREENS (1u << PC_FILM_TV | 1u << PC_FILM_THIRD | 1u << FLM_ANEW)
static struct {
    const rsx_draw_backend* real;
    rsx_draw_backend be;
    u32 n, handle[FLM_MOST]; u8 set[FLM_MOST];
    u32 at[FLM_MOST];                   /* the frame it was seen in as such */
    u32 ref, bit;                       /* the stencil value the engine asked for; what it was sent with on top */
    u32 marked, frames;                 /* draws with the bit, since the last log line */
    u64 some;                           /* bit handle & 63: worth a look */
    u32 bound, vbound;                  /* the sets that are bound */
    u32 asked, drawn;                   /* .. looked up / drawn in this frame */
    u32 gen, full;
} s_flm;

static u32 flm_sets(const u32* tex, u32 mask, u32 most)
{
    u32 r = 0;
    if (!tex) return 0;
    for (; mask; mask &= mask - 1u) {
        const u32 u = (u32)__builtin_ctz(mask);
        if (u >= most) break;
        const u32 h = tex[u];
        if (__builtin_expect(!(s_flm.some >> (h & 63u) & 1u), 1) || !h) continue;
        for (u32 i = 0; i < s_flm.n; i++) if (s_flm.handle[i] == h) r |= 1u << s_flm.set[i];
    }
    return r;
}
static __attribute__((noinline)) void flm_mark(u32 sets)
{
    s_flm.marked += s_flm.bit != 0u;
    s_flm.drawn |= sets;
    if (sets & ((1u << PC_FILM_SETS) - 1u)) pc_film_drawn(sets, ilp_now_us());
}
#define FLM_DRAWN() do { const u32 b_ = s_flm.bound | s_flm.vbound; if (__builtin_expect(b_ != 0u, 0)) flm_mark(b_); } while (0)
#define FLM_REAL    s_flm.real

static int flm_mask(void)
{
    static int on = -1;
    if (__builtin_expect(on < 0, 0)) { const char* e = getenv("PS3_PC_FILM_MASK"); on = e && strtod(e, NULL) > 0.0; }
    return on;
}
/* (a test that compares would compare with the bit: such a draw keeps its value) */
static u32 flm_bit(void)
{
    return (s_flm.bound | s_flm.vbound) & FLM_SCREENS && flm_mask() && g_title_movers && rsx_dsp_reg(&g.rsx, M_STENCIL_FUNC) == 0x0207u ? TITLE_STENCIL_SLIDES : 0u;
}
static void flm_set_stencil_ref(void* u, u32 ref) { s_flm.ref = ref; s_flm.bit = flm_bit(); FLM_REAL->set_stencil_ref(u, ref | s_flm.bit); }
/* other textures are bound: the value may have been sent before them */
static void flm_ref_again(void* u)
{
    const u32 bit = flm_bit();
    if (bit == s_flm.bit) return;
    s_flm.bit = bit;
    FLM_REAL->set_stencil_ref(u, s_flm.ref | bit);
}
#define FLM_REF(u) do { if (__builtin_expect((s_flm.bound | s_flm.vbound | s_flm.bit) != 0u, 0)) flm_ref_again(u); } while (0)

static void flm_forget(u32 h)
{
    u64 some = 0;
    u32 n = 0;
    for (u32 i = 0; i < s_flm.n; i++) {
        if (s_flm.handle[i] == h) continue;
        s_flm.handle[n] = s_flm.handle[i]; s_flm.at[n] = s_flm.at[i]; s_flm.set[n++] = s_flm.set[i];
        some |= 1ull << (s_flm.handle[i] & 63u);
    }
    s_flm.n = n; s_flm.some = some;
}
static void flm_note(u32 handle, u32 set)
{
    for (u32 i = 0; i < s_flm.n; i++) if (s_flm.handle[i] == handle) { s_flm.set[i] = (u8)set; s_flm.at[i] = g.frames; return; }
    if (s_flm.n == FLM_MOST) { s_flm.full++; memmove(s_flm.handle, s_flm.handle + 1, sizeof s_flm.handle - sizeof s_flm.handle[0]);
                             memmove(s_flm.at, s_flm.at + 1, sizeof s_flm.at - sizeof s_flm.at[0]);
                             memmove(s_flm.set, s_flm.set + 1, sizeof s_flm.set - 1u); s_flm.n--; }
    s_flm.handle[s_flm.n] = handle; s_flm.at[s_flm.n] = g.frames; s_flm.set[s_flm.n++] = (u8)set;
    s_flm.some |= 1ull << (handle & 63u);
}
/* the game wrote this texture anew, `life` frames after the last time; it is `handle` now */
static __attribute__((noinline)) void flm_written(u32 handle, u32 life) { if (life <= FLM_ANEW_FOR) flm_note(handle, FLM_ANEW); }
static __attribute__((noinline)) void flm_no_film(u32 handle)
{
    for (u32 i = 0; i < s_flm.n; i++) if (s_flm.handle[i] == handle && s_flm.set[i] == FLM_ANEW && g.frames - s_flm.at[i] <= FLM_ANEW_FOR) return;
    flm_forget(handle);
}
/* the look-up gave `handle` for the texture at this place */
static __attribute__((noinline)) void flm_looked_up(u32 location, u32 offset, u32 handle, int asked)
{
    const u8* const p = eng_guest_ptr(NULL, location, offset, 1u);
    const int set = p && vm_base && p >= vm_base ? pc_film_set_at((u64)(p - vm_base)) : -1;
    if (set < 0) { if (s_flm.some >> (handle & 63u) & 1u) flm_no_film(handle); return; }     /* (the handle is another texture's now) */
    if (asked) s_flm.asked |= 1u << set;
    flm_note(handle, (u32)set);
}

static void flm_bind_textures(void* u, const u32* t, const rsx_be_sampler_desc* s, u32 m) { s_flm.bound = flm_sets(t, m, RSX_BE_MAX_TEXTURES); FLM_REAL->bind_textures(u, t, s, m); FLM_REF(u); }
static void flm_bind_vertex_textures(void* u, const u32* t, const rsx_be_sampler_desc* s, u32 m) { s_flm.vbound = flm_sets(t, m, RSX_BE_MAX_VERTEX_TEXTURES); FLM_REAL->bind_vertex_textures(u, t, s, m); FLM_REF(u); }
static void flm_texture_release(void* u, u32 h) { if (s_flm.some >> (h & 63u) & 1u) flm_forget(h); FLM_REAL->texture_release(u, h); }
static void flm_draw(void* u, rsx_topology t, const void* v, u32 vc, u32 st, const u32* ix, u32 ic) { FLM_DRAWN(); FLM_REAL->draw(u, t, v, vc, st, ix, ic); }
static void flm_draw_vbuf(void* u, rsx_topology t, u32 vb, u32 vc, u32 st, const u32* ix, u32 ic) { FLM_DRAWN(); FLM_REAL->draw_vbuf(u, t, vb, vc, st, ix, ic); }
static void flm_draw_vbuf_ib(void* u, rsx_topology t, u32 vb, u32 vc, u32 st, u32 ib, u32 ic) { FLM_DRAWN(); FLM_REAL->draw_vbuf_ib(u, t, vb, vc, st, ib, ic); }
static void flm_draw_vbuf_ib_again(void* u, rsx_topology t, u32 vb, u32 vc, u32 st, u32 ib, u32 ic) { FLM_DRAWN(); FLM_REAL->draw_vbuf_ib_again(u, t, vb, vc, st, ib, ic); }
static void flm_draw_raw(void* u, rsx_topology t, const struct rsx_be_raw_attr* a, u32 na, const void* d, u32 b, u32 vc, const u32* ix, u32 ic) { FLM_DRAWN(); FLM_REAL->draw_raw(u, t, a, na, d, b, vc, ix, ic); }
static void flm_draw_raw_ib(void* u, rsx_topology t, const struct rsx_be_raw_attr* a, u32 na, const void* d, u32 b, u32 vc, u32 ib, u32 ic) { FLM_DRAWN(); FLM_REAL->draw_raw_ib(u, t, a, na, d, b, vc, ib, ic); }
static int flm_draw_run_append(void* u, const void* rows, u32 first, u32 count, const void* tail, u32 tb, u32 total, u32 gen, u32 vb, u32 vc, u32 st, u32 ib, u32 ic)
{
    const int done = FLM_REAL->draw_run_append(u, rows, first, count, tail, tb, total, gen, vb, vc, st, ib, ic);
    if (done) FLM_DRAWN();
    return done;
}
static void flm_draw_batch(void* u, const struct rsx_be_batch* b) { FLM_DRAWN(); FLM_REAL->draw_batch(u, b); }
static void flm_fx_draw(void* u, u32 h, u32 start, u32 end, u32 st) { FLM_DRAWN(); FLM_REAL->fx_draw(u, h, start, end, st); }
static void flm_draw_arcs(void* u, u32 id, const s8 slot[4], u32 n) { FLM_DRAWN(); FLM_REAL->draw_arcs(u, id, slot, n); }
static void flm_city_draw(void* u, const struct city_cull_view* v)
{
    u32 sets = 0;
    if (FLM_REAL->city_holds) for (u32 i = 0; i < s_flm.n; i++) if (!(sets >> s_flm.set[i] & 1u) && FLM_REAL->city_holds(u, s_flm.handle[i])) sets |= 1u << s_flm.set[i];
    if (__builtin_expect(s_flm.bit != 0u, 0)) { s_flm.bit = 0; FLM_REAL->set_stencil_ref(u, s_flm.ref); }     /* (it binds its own) */
    if (sets) flm_mark(sets);
    FLM_REAL->city_draw(u, v);
}

/* once a present, between frames */
static __attribute__((noinline)) void flm_frame(void)
{
    if (!g.be || !g.ready) return;
    if (g.be != &s_flm.be) {             /* the first time, or another backend was set */
        memset(&s_flm, 0, sizeof s_flm);
        s_flm.real = g.be; s_flm.be = *g.be;
#define FLM_SET(name) if (g.be->name) s_flm.be.name = flm_##name;
        FLM_SET(bind_textures) FLM_SET(bind_vertex_textures) FLM_SET(texture_release) FLM_SET(draw) FLM_SET(draw_vbuf) FLM_SET(draw_vbuf_ib)
        FLM_SET(draw_vbuf_ib_again) FLM_SET(draw_raw) FLM_SET(draw_raw_ib) FLM_SET(draw_run_append) FLM_SET(draw_batch) FLM_SET(fx_draw)
        FLM_SET(draw_arcs) FLM_SET(city_draw)
        if (flm_mask()) FLM_SET(set_stencil_ref)
#undef FLM_SET
        g.be = &s_flm.be;
        s_dl_ev++; s_dl.valid = 0;      /* the next draw binds everything: from here on it is seen what is bound */
        rsx_pcr_native_engine_drew();
        pc_film_seen_ready();
        fprintf(stderr, "[tv] draws with pictures of films are watched (PS3_PC_TV_UNSEEN, PS3_PC_FILM_MASK)\n");
    }
    const u32 gen = pc_film_planes_gen();
    s_flm_on = flm_mask() ? 2 : gen != 0u;
    if (flm_mask() && ++s_flm.frames == 1800u) {
        if (s_flm.marked) fprintf(stderr, "[tv] marked for the temporal methods: %.1f draws a picture (PS3_PC_FILM_MASK), %u textures of the kind now\n", (double)s_flm.marked / 1800.0, s_flm.n);
        s_flm.marked = s_flm.frames = 0;
    }
    if (gen != s_flm.gen || (gen && g.frames % FLM_LOOK_EVERY == 0u)) {
        if (gen != s_flm.gen) { s_flm.n = 0; s_flm.some = 0; s_flm.gen = gen; }
        for (u32 i = 0; i < g.n_textures; i++)
            if (g.textures[i].handle) flm_looked_up(g.textures[i].location, g.textures[i].offset, g.textures[i].handle, 0);
    }
    if (s_flm.asked & ~s_flm.drawn) pc_film_looked_up(s_flm.asked & ~s_flm.drawn);
    s_flm.asked = s_flm.drawn = 0;
}
#define FLM_FRAME() do { if (__builtin_expect(pc_film_seen_mode() != 0 || (flm_mask() && (g_title_movers || s_flm.real)), 0)) flm_frame(); } while (0)
