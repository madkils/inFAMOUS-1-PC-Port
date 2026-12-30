/*
 * ps3recomp - [up] PS3RECOMP_UPSCALE_MODE: the game drawn at a share of the
 * window, FSR 1 up to the window at the title's final composite, and the HUD
 * and menus drawn after it at the window's own size.
 *
 * Included once by rsx_vulkan_backend.c (after vk_eng_color_target_make). The
 * map: work\maps\upscale.md (the split point, the evidence, what is left).
 *
 *   off (the default)  PS3RECOMP_RENDER_SCALE as before; nothing here runs.
 *   ultra / quality / balanced / performance = 77 / 67 / 59 / 50 % of the
 *                      height of the window's 16:9 rectangle (or a percent
 *                      50..100; native / dlaa = 100: FSR 2 or DLSS as
 *                      anti-aliasing only), read once at the engine's init. That gives
 *                      the [res] scale (twelfths of 720p: 1080p at 67 % =
 *                      720p, at 50 % = 540p; 1440p at 67 % = 960p).
 *
 * How (16:9 only; with PS3RECOMP_ASPECT wide the scale is set, the split is not):
 *   - In this game the display buffers are also the scene's colour target
 *     (cutscene characters, forward draws and the GPU light pass write into
 *     them before the composite: PS3RECOMP_UP_LOG, upscale.md section 6), so
 *     they stay at the internal size like every other screen target.
 *   - The title's final composite (PS3_ASPECT_HUD_AFTER: inFAMOUS 2 sets
 *     136d0d1989147bd8) draws into a display buffer as before. At the first
 *     draw after it (set_composite 0) or at the present: the post chain
 *     (vk_postfx_apply_split: AA, then FSR 1 EASU + RCAS, or the Upscaling
 *     choice) from the buffer up to its twin, an image of the window's 16:9
 *     size (`scaled` = 2: viewports, scissors, snapshots, readbacks at that
 *     scale, vk_up_px); the depth bound at the composite copied up beside it
 *     (nearest) for the HUD's depth test. From then until that buffer is
 *     presented its draws -- the HUD, subtitles, the pause menu -- go to the
 *     twin (bind_targets, vk_up_bind), and the present shows the twin.
 *   - PS3RECOMP_UP_SCENE_FIRST=1, the other order, for a title whose composite
 *     reads the scene as a texture from a target of its own (docs/RESOLUTION.md):
 *     when the composite is about to be drawn, the scene alone goes through the
 *     upscaler (vk_up_finish as above, at set_composite 1), then the game's
 *     composite is drawn into the twin, at the window's size, reading the large
 *     scene. The particle layer, the glow, the grain, the tone curve and the
 *     heat's distortion then never go through the upscaler.
 *   - Frames with no composite (menus, motion comics, movies, loading) stay at
 *     the internal size and are stretched (linear) at the present.
 *   - The present's own post pass is then nothing (vk_postfx_split_active).
 * Recording: the backend's vkCmd* go through the recording ring
 * (vk_threaded_rec.h); vk_postfx records through its own entry points. So the
 * finish runs where those are in order: on the recording worker (the backend
 * on it, PS3RECOMP_VK_BT), or after a drain with s_tq.direct set.
 */

/* the picture's rectangle in the window (16:9, or [wide] the cameras' shape) at the engine's init */
static int vk_up_window(u32* ww, u32* wh)
{
    u32 w = s_vk.sc_extent.width, h = s_vk.sc_extent.height;
    if ((!w || !h) && s_vk.window) {
        int a = 0, b = 0;
        SDL_GetWindowSizeInPixels(s_vk.window, &a, &b);
        if (a > 0 && b > 0) { w = (u32)a; h = (u32)b; }
    }
    if (!w || !h || !s_vk.width || !s_vk.height) return 0;
    /* the picture's shape fitted into the window */
    const u32 gw = vk_wide_guest_w();
    if ((u64)w * s_vk.height >= (u64)h * gw) {
        *wh = h; *ww = (u32)(((u64)h * gw + s_vk.height / 2u) / s_vk.height);
        if (*ww + 4u >= w && *ww < w) *ww = w;      /* [wide] a shape given in whole pixels of 720 (3440x1440: 1720): no hair of black */
    } else {
        *ww = w; *wh = (u32)(((u64)w * s_vk.height + gw / 2u) / gw);
        if (*wh + 4u >= h && *wh < h) *wh = h;
    }
    *ww &= ~1u; *wh &= ~1u;
    return *ww >= 64u && *wh >= 64u;
}

/* vk_res_init: the internal scale q (twelfths) from the mode, and whether the
 * session splits; q as it was when the mode is off. */
static u32 vk_up_init_scale(u32 q)
{
    memset(&s_up, 0, sizeof s_up);
    const int pct = vk_postfx_upscale_mode();
    /* [drs] dynamic resolution runs on the split: with no upscaler chosen, the split is made for it (the HUD
     * at the window's size whatever the scene is drawn at), the scene at the setting's own scale, spatial only */
    const int drs_only = !pct && vk_drs_wanted() && vk_wide_split() && s_ms.n <= 1u;
    vk_postfx_set_spatial_only(drs_only);
    if (!pct && !drs_only) return q;
    /* without the title's composite nothing would ever be scaled up at it: a plain stretch of the smaller picture, the HUD in it */
    { const char* c = getenv("PS3_ASPECT_HUD_AFTER");
      if (!c || !*c) {
          VK_LOG("[up] upscaling mode %d%%%s: this title names no composite (PS3_ASPECT_HUD_AFTER) -- off\n", pct,
                 drs_only ? ", dynamic resolution" : "");
          return q;
      } }
    u32 ww = 0, wh = 0;
    if (!vk_up_window(&ww, &wh)) {
        VK_LOG("[up] upscaling mode %d%%: no window size at init -- off\n", pct);
        return q;
    }
    /* the internal height: pct of the window's, in twelfths of the guest's */
    u32 nq = drs_only ? q : (u32)(((double)wh * pct / 100.0) * 12.0 / (double)s_vk.height + 0.5);
    if (nq < 6u) nq = 6u;
    if (nq > 48u) nq = 48u;
    const u32 gw = vk_wide_guest_w();
    if (!vk_wide_split()) {
        VK_LOG("[up] upscaling mode %d%%: internal %u%% of 720p; wide picture: the HUD is scaled with it (PS3RECOMP_WIDE_SPLIT=0)\n",
               pct, (nq * 100u + 6u) / 12u);
        return nq;
    }
    /* [dlaa] 100 % (GitHub #147): FSR 2 / DLSS as anti-aliasing only (DLSS's DLAA). The twins take the
     * internal size itself, so the upscaler's input and output are the same size even when the window's
     * height is not a whole number of twelfths of 720 (1600p: 1620); the present's blit fits that to the
     * window as it fits any frame. 1080p, 1440p, 4K: the window's size exactly. */
    if (pct >= 100) {
        const u32 iw = (gw * nq + 6u) / 12u, ih = (s_vk.height * nq + 6u) / 12u;
        if (iw != ww || ih != wh)
            VK_LOG("[up] 100%%: the window's %ux%u is not a twelfth step of 720p: the game and the HUD at %ux%u, fitted at the present\n",
                   ww, wh, iw, ih);
        ww = iw; wh = ih;
    }
    if (drs_only) {                 /* [drs] a setting above the window stays supersampling: the chain ends there */
        const u32 iw = (gw * nq + 6u) / 12u, ih = (s_vk.height * nq + 6u) / 12u;
        if (ih > wh) { ww = iw; wh = ih; }
    }
    s_up.on = 1; s_up.w = ww; s_up.h = wh;
    s_up.kx = (float)ww / (float)s_vk.width; s_up.ky = (float)wh / (float)s_vk.height;
    VkFormatProperties fp;
    memset(&fp, 0, sizeof fp);
    pvkGetPhysicalDeviceFormatProperties(s_vk.phys, s_vk.depth_format, &fp);
    const VkFormatFeatureFlags bl = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT;
    s_up.dblit = (fp.optimalTilingFeatures & bl) == bl;
    /* (GitHub #158) PS3RECOMP_UP_DBLIT=0: act as a GPU whose depth format does not blit (AMD), to test that path
     * anywhere. PS3RECOMP_UP_HUDZ=0: that path as it was (the HUD on the shared scratch depth, never cleared). */
    { const char* e = getenv("PS3RECOMP_UP_DBLIT"); if (e && *e == '0') s_up.dblit = 0;
      e = getenv("PS3RECOMP_UP_HUDZ"); s_up.hudz = !(e && *e == '0'); }
    VK_LOG("[up] upscaling mode %d%%: the game at %ux%u (%u%% of 720p), FSR at its composite up to %ux%u, "
           "the HUD after it at %ux%u; HUD depth: %s\n",
           drs_only ? 0 : pct, (gw * nq + 6u) / 12u, (s_vk.height * nq + 6u) / 12u, (nq * 100u + 6u) / 12u, ww, wh, ww, wh,
           s_up.dblit ? "the scene's, copied up"
           : !s_up.hudz ? "the scratch depth (the depth format does not blit; PS3RECOMP_UP_HUDZ=0)"
           : pct >= 100 ? "the scene's, copied (the depth format does not blit, the same size copies)"
                        : "its own, cleared at the composite (the depth format does not blit)");
    return nq;
}
static void vk_up_init_done(void)
{
    vk_postfx_split_active(s_up.on && s_res.on);
    if (s_up.on && !s_res.on) s_up.on = 0;
}

/* the window-size twin of display buffer `src` (made once per buffer) */
static vk_eng_obj* vk_up_twin(void* user, const vk_eng_obj* s, u32 src)
{
    for (u32 k = 0; k < 4u; k++)
        if (s_up.tw[k].src == src) {
            vk_eng_obj* h = vk_eng_get(s_up.tw[k].hi, VK_ENG_COLOR);
            if (h && h->scaled == 2 && h->gw == s->gw && h->gh == s->gh) return h;
            s_up.tw[k].src = 0;
        }
    u32 k = 0;
    while (k < 4u && s_up.tw[k].src) k++;
    if (k == 4u) { k = (s_up.tw_next++) & 3u; vk_eng_release(user, s_up.tw[k].hi); }   /* more than four buffers: the oldest goes */
    const u32 hd = vk_eng_color_target_make(user, RSX_BE_FMT_R8G8B8A8, s->gw, s->gh, 2, NULL, 0);
    if (!hd) return NULL;
    s_up.tw[k].src = src; s_up.tw[k].hi = hd;
    VK_LOG("[up] display buffer %u: its HUD twin %u at %ux%u\n", src, hd, s_eobj[hd].w, s_eobj[hd].h);
    return &s_eobj[hd];
}

/* Run fn where vk_postfx's own recording is in order with the backend's. */
static void vk_gfx_mask(VkImageView view, u32 w, u32 h);       /* (guns) vk_guns_fx.inc */
/* PS3RECOMP_UP_DLSS_NEW=<0.9 to 1>, 0 or unset = off: DLSS's models read no mask, so a flash that is drawn into the scene itself is mixed
 * with what was there before. From this strong a mark on (above 0.9 only light that comes and goes has one, 0.93: 0.37 brighter
 * than all around it a picture ago) its vector says that it is new (vk_motion.inc, kMvNewFS). Costs the mask's pass and one more */
static float vk_up_dlss_new(void)
{
    static float from = -1.0f;
    if (from < 0.0f) { const char* e = getenv("PS3RECOMP_UP_DLSS_NEW"); from = e && *e ? strtof(e, NULL) : 0.0f; if (!(from > 0.0f)) from = 0.0f; else if (from < 0.901f) from = 0.901f; }
    return from;
}
static void vk_up_direct(void (*fn)(void))
{
    if (s_tq.running && !t_tq_worker && !s_tq.direct) {
        vk_tq_sync();
        s_tq.direct = 1;
        fn();
        s_tq.direct = 0;
    } else {
        fn();
    }
}

/* After the composite: the frame up to the window's size into the twin, the
 * composite's depth beside it, and the buffer's draws sent to the twin. */
/* [up] PS3_UP_CAMERA: this frame's and last frame's camera (rsx_draw_backend.set_camera),
 * and the camera motion vectors made from them at the composite (vk_motion.inc). */
#include "vk_up_math.h"
static struct { float cur[32], prev[32]; int n_cur, n_prev, dbg, fsr2; u32 frames, n_fsr2; VkImageView view; } s_cam;
#include "../../include/ps3emu/pc_debug_world.h"
static void vk_up_gap(void);
static int s_cam_taken = 1;             /* the last picture came to its finish (vk_up_finish), whatever became of it there */
static void vk_eng_set_camera(void* user, const float d[32])
{
    (void)user;
    /* a scene was drawn and no composite came (the picture was given up: a loading screen, a film): the vectors of this one are against a
     * picture that the history has not got */
    if (!s_cam_taken) vk_up_gap();
    s_cam_taken = 0;
    if (__builtin_expect(g_pc_debug_world, 0)) pc_dbg_world_shown(d, d[29], d[30]);     /* [debug] the boxes stay on their objects */
    if (s_cam.n_cur) { memcpy(s_cam.prev, s_cam.cur, sizeof s_cam.prev); s_cam.n_prev = 1; }
    memcpy(s_cam.cur, d, sizeof s_cam.cur); s_cam.n_cur = 1;
    vk_pmv_frame();                                   /* (pc/skin) */
}
/* ---- [first] PS3RECOMP_UP_SCENE_FIRST: the scene before the composite ---- */
static u32 vk_eng_surface_view(void* user, u32 surface, u32 remap, u32 rsx_format);     /* rsx_vulkan_backend.c */
static u32 vk_up_bound_tex(u32 u);
static void vk_up_swap_tex(u32 from, u32 to);
static int s_up_first = -1;             /* 1 = the scene first; 0 = the finished picture, as before; -1 not read yet */
static int vk_up_first_apply(const char* v)
{
    __atomic_store_n(&s_up_first, v && *v == '1', __ATOMIC_RELAXED);
    return 1;
}
static int vk_up_first(void)
{
    int v = __atomic_load_n(&s_up_first, __ATOMIC_RELAXED);
    if (__builtin_expect(v < 0, 0)) { vk_up_first_apply(getenv("PS3RECOMP_UP_SCENE_FIRST")); v = s_up_first; }
    return v;
}
/* PS3_UP_FX_UNITS=<particles>,<scene>: the units a title's composite reads the particle layer and the scene from (inFAMOUS 2: 5, 1) */
static u32 vk_up_unit(int scene)
{
    static u32 up = 5u, us = 1u;
    static int read;
    if (!read) {
        unsigned p, q;
        const char* e = getenv("PS3_UP_FX_UNITS");
        read = 1;
        if (e && sscanf(e, "%u,%u", &p, &q) == 2 && p < RSX_BE_MAX_TEXTURES && q < RSX_BE_MAX_TEXTURES) { up = p; us = q; }
    }
    return scene ? us : up;
}
/* The composite is about to be drawn into `disp`: is the scene it reads a picture of its own, the same size and format? Then that one is
 * enlarged. Else (another title, another way to draw) this picture takes the old order. */
static void vk_up_pick_scene(u32 rt, const vk_eng_obj* disp)
{
    s_up.scene = s_up.sview = 0;
    if (!vk_up_first() || s_up.first_bad) return;
    const u32 h = vk_up_bound_tex(vk_up_unit(1));
    const vk_eng_obj* v = h && h < VK_ENG_MAX_OBJ ? &s_eobj[h] : NULL;
    const u32 t = !v ? 0u : v->kind == VK_ENG_VIEW ? v->surface : h;
    const vk_eng_obj* s = t && t != rt ? vk_eng_get(t, VK_ENG_COLOR) : NULL;
    if (s && s->w == disp->w && s->h == disp->h && s->scaled == disp->scaled && s->im.fmt == VK_FORMAT_R8G8B8A8_UNORM) {
        s_up.scene = t; s_up.sview = h;
        return;
    }
    static u32 said;
    if (said++ < 3u) VK_LOG("[up] the scene first (PS3RECOMP_UP_SCENE_FIRST): not this picture, unit %u has %s: the finished picture is enlarged\n", vk_up_unit(1),
                            !v ? "no texture" : t == rt ? "the display buffer" : !s ? "no colour target" : "another size or format");
}
/* the scene's image at the window's size, made once; 0 = none */
static u32 vk_up_scene_large(u32 gw, u32 gh)
{
    const vk_eng_obj* h = s_up.sh ? vk_eng_get(s_up.sh, VK_ENG_COLOR) : NULL;
    if (h && h->scaled == 2 && h->gw == gw && h->gh == gh) return s_up.sh;
    if (s_up.sh) { const u32 old = s_up.sh; s_up.sh = 0; vk_eng_release(NULL, old); }
    s_up.sh = vk_eng_color_target_make(NULL, RSX_BE_FMT_R8G8B8A8, gw, gh, 2, NULL, 0);
    if (s_up.sh) VK_LOG("[up] the scene first: its picture %u at %ux%u, the game's last pass after it (PS3RECOMP_UP_SCENE_FIRST)\n", s_up.sh, s_eobj[s_up.sh].w, s_eobj[s_up.sh].h);
    return s_up.sh;
}
/* the composite reads the large scene, as the game's texture unit would read the small one, until the draw behind it */
static void vk_up_scene_bind(u32 large)
{
    const vk_eng_obj* v = &s_eobj[s_up.sview];
    const u32 to = v->kind == VK_ENG_VIEW ? vk_eng_surface_view(NULL, large, v->remap, v->rsx_fmt) : large;
    if (!to) { s_up.first_bad = 1; VK_LOG("[up] the scene first: no view of the large scene: the old order from now on\n"); return; }
    s_up.sfrom = s_up.sview; s_up.sto = to;
    vk_up_swap_tex(s_up.sfrom, s_up.sto);
}
static void vk_up_scene_unbind(void)
{
    if (!s_up.sto) return;
    const u32 from = s_up.sfrom, to = s_up.sto;
    s_up.sfrom = s_up.sto = 0;
    vk_up_swap_tex(to, from);                         /* the next draw may have been set up with the same textures */
}
/* [live] between frames, before a rebuild */
static void vk_up_scene_drop(void)
{
    vk_up_scene_unbind();
    s_up.scene = s_up.sview = 0; s_up.first_bad = 0;  /* (another size may fit) */
    if (s_up.sh) { const u32 h = s_up.sh; s_up.sh = 0; vk_eng_release(NULL, h); }
}
/* A history of finished pictures is none of scenes without smoke and tone curve, nor the other way round. */
static void vk_up_order(int first)
{
    if (s_up.first_was != first) { s_up.first_was = first; s_up_reset = 1; }
}
/* At the composite: the vectors from the depth bound there (the scene's, before the
 * game clears it for the HUD) into vk_motion.inc's RG16F image. */
static void vk_up_motion(vk_eng_obj* s)
{
    s_cam.view = VK_NULL_HANDLE;                      /* (none of an earlier picture's) */
    if (!s_cam.n_cur || !s_cam.n_prev) return;
    vk_eng_obj* z = s_up.sdepth ? vk_eng_get(s_up.sdepth, VK_ENG_DEPTH) : NULL;
    if (!z || !z->zv.view || z->w != s->w || z->h != s->h) {
        if (s_cam.frames++ == 0u) VK_LOG("[up] motion vectors: no sampleable scene depth at the composite (%s)\n",
                                         !z ? "none bound" : !z->zv.view ? "no depth view (PS3RECOMP_VK_ZDIRECT)" : "other size");
        return;
    }
    float pc[28];
    static int yf = -1;                               /* PS3RECOMP_UP_MV_YFIX=0: the vectors upside down, as they were once (A/B) */
    if (yf < 0) { const char* e = getenv("PS3RECOMP_UP_MV_YFIX"); yf = !(e && *e == '0'); }
    if (vk_up_motion_consts(s_cam.cur, s_cam.prev, yf, pc)) return;
    if (!s_cam.dbg) { const char* e = getenv("PS3RECOMP_UP_MV_DEBUG"); s_cam.dbg = e && (*e == '1' || *e == '2' || *e == '3') ? *e - '0' : -1;
                      s_cam.fsr2 = vk_postfx_upscaler() == 1 ? 1 : -1; }
    vk_barrier_all();
    vk_postfx_motion_own(vk_pmv_render(s_up.sdepth, z->zv.view, s->w, s->h));   /* (pc/skin) */
    vk_postfx_motion(s_vk.cmd, z->zv.view, s->im.img, s->im.view, s->w, s->h, pc, s_cam.dbg > 0 ? s_cam.dbg : 0, &s_cam.view);
    vk_bb_forget();
    vk_barrier_all();
}

/* [smaat] PS3RECOMP_AA=smaat without an upscaler: SMAA, the jitter and the resolve at the same place (the
 * title's composite, before the HUD), in the display buffer itself -- the scene's size whatever that is, so no
 * twin, no second depth and no difference at a wide aspect. What vk_smaat.inc needs that the game knows: one
 * matrix from a pixel and its depth to where it was last frame. */
static struct { int on, dead; u32 done; u32 n_fail; } s_aat;
int vk_smaat_running(void);
int vk_smaat_running(void) { return s_aat.on; }   /* the F2 menu's line */
static float vk_up_frame_ms(u64* last);
/* Does the history start anew? After a camera cut, a change of the settings, a frame that nobody took (vk_up_gap). After a step of the
 * dynamic size, too, for whoever keeps pictures of the scene's size, or has a history for each size (DLSS): but not for FSR 3, whose
 * history has the window's size and which is made for this. A flash of a rough picture came with every step.
 * PS3RECOMP_UP_DRS_KEEP=0: for FSR 3 as well. */
static int vk_up_new(int over_sizes)
{
    static int keep = -1;
    if (keep < 0) { const char* e = getenv("PS3RECOMP_UP_DRS_KEEP"); keep = !(e && *e == '0'); }
    return s_cam.cur[26] > 0.5f || s_up_reset || (s_up_sized && !(over_sizes && keep));
}
static void vk_aat_finish(void)
{
    const u32 src = s_up.pending, scene = s_up.scene;
    s_up.pending = s_up.scene = 0;
    vk_eng_obj* s = vk_eng_get(scene ? scene : src, VK_ENG_COLOR);    /* [first] the scene, in place; the composite is drawn from it then */
    if (!s || !s_cam.n_cur) return;
    vk_up_order(scene != 0);
    vk_eng_obj* z = s_up.sdepth ? vk_eng_get(s_up.sdepth, VK_ENG_DEPTH) : NULL;
    if (!z || !z->zv.view || !z->sv.view || z->w != s->w || z->h != s->h) {
        if (++s_aat.n_fail == 120u) {                 /* not a frame or two: this session cannot */
            s_aat.dead = 1;
            VK_LOG("[smaat] no sampleable scene depth at the composite (%s): SMAA from now on\n",
                   !z ? "none bound" : !z->zv.view ? "no depth view" : !z->sv.view ? "no stencil view" : "another size");
        }
        return;
    }
    if (vk_begin()) return;
    const float* c = s_cam.cur;
    const float* pv = s_cam.n_prev ? s_cam.prev : s_cam.cur;
    vk_smaat_in in;
    memset(&in, 0, sizeof in);
    if (vk_aat_consts(c, pv, s->w, s->h, in.a, in.zc, in.jitter)) return;
    in.reset = vk_up_new(0) || !s_cam.n_prev;
    { static u64 t_last; in.ms = vk_up_frame_ms(&t_last); }
    in.color = s->im.img; in.color_view = s->im.view; in.w = s->w; in.h = s->h;
    in.depth = z->zv.view; in.stencil = z->sv.view;
    const vk_eng_obj* pt = s_up.ptex && s_up.ptex < VK_ENG_MAX_OBJ ? &s_eobj[s_up.ptex] : NULL;
    in.particles = !scene && pt && pt->im.view ? pt->im.view : VK_NULL_HANDLE;
    in.own = vk_pmv_render(s_up.sdepth, z->zv.view, s->w, s->h);   /* (pc/skin) */
    vk_gprof_stamp(GP_BGAP, s->w, s->h);
    vk_barrier_all();
    if (vk_postfx_smaat(s_vk.cmd, &in)) { s_aat.done = src; s_up_reset = s_up_sized = 0; s_up.n_fin++; s_aat.n_fail = 0; }
    else if (++s_aat.n_fail == 120u) { s_aat.dead = 1; VK_LOG("[smaat] cannot run here: SMAA from now on\n"); }
    vk_bb_forget();                                   /* commands the barrier tracker did not see */
    vk_barrier_all();
    vk_gprof_stamp(GP_BPASS, 4u * 4444u, s->h);       /* PS3RECOMP_VK_GPU_PROF: "bpass 17776x..." */
    if (!s_batch.recording) vk_submit_and_wait();
}

/* The time since this upscaler's last frame, ms. By the fine clock: clock() has steps of 1 ms on Windows, so at 300 pictures a second
 * every frame was told as 3 or 4 ms, and on Linux it counts processor time. */
static float vk_up_frame_ms(u64* last)
{
    const u64 now = ps3_ft_now(), was = *last;
    *last = now;
    const double ms = was ? (double)(now - was) / 1e6 : 16.7;
    return ms < 0.1 ? 0.1f : ms > 200.0 ? 200.0f : (float)ms;       /* (after a loading screen: its history starts anew) */
}
/* A frame that no temporal method took, although the scene went on: the history is a frame older than the next vectors say, so it
 * starts anew. PS3RECOMP_UP_GAP_RESET=0: as before. */
static void vk_up_gap(void)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("PS3RECOMP_UP_GAP_RESET"); on = !(e && *e == '0'); }
    if (on) s_up_reset = 1;
}

/* [fg] PS3RECOMP_FRAMEGEN: the frame's scene for AMD's frame generation (vk_ffxup.cpp): depth, vectors, camera, and
 * the picture without the HUD (what differs from it in the shown frame is the HUD, and is not moved). */
static void vk_up_framegen(vk_eng_obj* s, vk_eng_obj* d, int fresh)
{
    static vk_image hls[3]; static int hk;   /* beside the game's work the generation still reads the last one */
    vk_image* const hlp = &hls[vk_fg_async() ? (hk = (hk + 1) % 3) : 0];
#define hl (*hlp)
    if (!vk_fg_active() || !s_cam.view || !s_cam.n_prev) return;
    vk_eng_obj* z = s_up.sdepth ? vk_eng_get(s_up.sdepth, VK_ENG_DEPTH) : NULL;
    const VkImage mvi = vk_postfx_motion_image();
    if (!z || !z->zv.view || z->w != s->w || z->h != s->h || !mvi) return;
    if (d->w != s_vk.sc_extent.width || d->h != s_vk.sc_extent.height) return;   /* bars beside the picture: not made for it */
    if (hl.img && (hl.w != d->w || hl.h != d->h)) { vk_fg_wait(); vk_destroy_image(&hl); }
    if (!hl.img) {
        if (vk_create_image(&hl, VK_FORMAT_R8G8B8A8_UNORM, d->w, d->h,
                            VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                            VK_IMAGE_ASPECT_COLOR_BIT)) { vk_destroy_image(&hl); return; }
        vk_barrier_image(hl.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED);
    }
    vk_barrier_all();
    VkImageCopy c;
    memset(&c, 0, sizeof c);
    c.srcSubresource.aspectMask = c.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    c.srcSubresource.layerCount = c.dstSubresource.layerCount = 1;
    c.extent.width = d->w; c.extent.height = d->h; c.extent.depth = 1;
    pvkCmdCopyImage(s_vk.cmd, d->im.img, VK_IMAGE_LAYOUT_GENERAL, hl.img, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
    vk_barrier_all();
    /* the pose out of the view-projection: right / up from the x / y columns, forward = the w column */
    const float* M = s_cam.cur;
    float p[12];
    const float xl = sqrtf(M[0] * M[0] + M[4] * M[4] + M[8] * M[8]), yl = sqrtf(M[1] * M[1] + M[5] * M[5] + M[9] * M[9]);
    if (!(xl > 1e-6f) || !(yl > 1e-6f)) return;
    for (int k = 0; k < 3; k++) {
        p[3 + k] = M[4 * k + 1] / yl; p[6 + k] = M[4 * k] / xl; p[9 + k] = M[4 * k + 3];
    }
    for (int k = 0; k < 3; k++) p[k] = -(M[12] / xl * p[6 + k] + M[13] / yl * p[3 + k] + M[15] * p[9 + k]);
    static u64 t_last;
    const u64 now = ps3_ft_now();                     /* ns */
    float ms = t_last ? (float)((double)(now - t_last) / 1e6) : 16.7f;
    if (!(ms > 1.0f && ms < 200.0f)) ms = 16.7f;
    t_last = now;
    const vk_dlss_image zi = { z->im.img, z->zv.view, s_vk.depth_format, VK_IMAGE_ASPECT_DEPTH_BIT, VK_DS_ASPECT, s->w, s->h };
    const vk_dlss_image mi = { mvi, s_cam.view, VK_FORMAT_R16G16_SFLOAT, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_ASPECT_COLOR_BIT, s->w, s->h };
    const vk_dlss_image hi = { hl.img, hl.view, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_ASPECT_COLOR_BIT, d->w, d->h };
    vk_fg_prepare(s_vk.cmd, &zi, &mi, &hi, s_cam.cur[24] * (float)s->w * 0.5f, -s_cam.cur[25] * (float)s->h * 0.5f,
                  fresh, ms, s_cam.cur[27], s_cam.cur[28], 2.0f * atanf(s_cam.cur[30]), p);
    vk_bb_forget();
    vk_barrier_all();
#undef hl
}
static void vk_up_finish(void)
{
    s_cam_taken = 1;
    if (!s_up.on) {
        const u32 was = s_up.n_fin;
        vk_aat_finish();
        if (s_up.n_fin == was) vk_up_gap();
        return;
    }
    const u32 src = s_up.pending;
    const u32 scene = s_up.scene;
    u32 large = 0;
    s_up.pending = s_up.scene = 0;
    vk_eng_obj* s = vk_eng_get(src, VK_ENG_COLOR);
    if (scene && s && !(large = vk_up_scene_large(s->gw, s->gh))) {     /* [first] no memory for it: after the composite, as before */
        s_up.first_bad = 1; s_up.pending = src;
        VK_LOG("[up] the scene first: no image for it: the old order from now on\n");
        return;
    }
    s_up.dh_ok = 0;
    vk_eng_obj* d = s ? vk_up_twin(NULL, s, src) : NULL;
    const u32 twin = d ? (u32)(d - s_eobj) : 0u;
    s = vk_eng_get(scene ? scene : src, VK_ENG_COLOR);                /* (the table may have moved) */
    if (scene && d) d = vk_eng_get(large, VK_ENG_COLOR);              /* [first] from here on: the scene, and its large picture */
    if (!s || !d || vk_begin()) { vk_up_gap(); return; }
    vk_up_order(scene != 0);
    const int fg_new = vk_up_new(1);                  /* [fg] before the upscaler takes the flag */
    vk_drs_touch(scene ? scene : src, 0);                           /* [drs] */
    vk_barrier_all();
    vk_up_motion(s);                                  /* [up] PS3_UP_CAMERA: before the chain (its check replaces s) */
    VkImage out = VK_NULL_HANDLE;
    uint32_t ow = 0, oh = 0;
    const VkImageSubresourceLayers cl = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    /* the post chain's descriptor sets name its source view, and a new view makes it wait for the device
     * and remake its targets (vk_postfx.c pfx_targets): the two buffers alternate, so it reads one fixed copy */
    if (s_up.lo.img && (s_up.lo.w != s->w || s_up.lo.h != s->h)) vk_destroy_image(&s_up.lo);
    if (!s_up.lo.img) {
        if (vk_create_image(&s_up.lo, VK_FORMAT_R8G8B8A8_UNORM, s->w, s->h,
                            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                            VK_IMAGE_ASPECT_COLOR_BIT)) { vk_destroy_image(&s_up.lo); return; }
        vk_barrier_image(s_up.lo.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED);
    }
    { VkImageCopy c;
      memset(&c, 0, sizeof c);
      c.srcSubresource = cl; c.dstSubresource = cl;
      c.extent.width = s->w; c.extent.height = s->h; c.extent.depth = 1;
      pvkCmdCopyImage(s_vk.cmd, s->im.img, VK_IMAGE_LAYOUT_GENERAL, s_up.lo.img, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
      vk_barrier_all(); }
    /* [up] PS3RECOMP_UP_FSR2=1: FSR 2 (vk_fsr2.inc) from this colour, the scene depth and the vectors; the
     * post chain (AA + FSR 1) when it cannot run (no camera yet, no depth view, a device without its formats) */
    int chain = 0;
    /* [up] the reactive mask FSR 2 / 3 read (characters + particle layer, vk_postfx_reactive), and DLSS with some of its models */
    VkImage rimg = VK_NULL_HANDLE; VkImageView rview = VK_NULL_HANDLE;
    {   /* [drs] the temporal upscalers make their contexts for the ladder's largest size */
        u32 mw = 0, mh = 0;
        vk_drs_max_size(&mw, &mh);
        vk_ffxup_set_max(mw, mh);
        vk_postfx_fsr2_set_max(mw, mh);
    }
    const int reads = vk_dlss_active() ? vk_dlss_reads_mask(s->w, d->w) : vk_postfx_upscaler() == 1;
    const float fresh = vk_dlss_active() && !reads ? vk_up_dlss_new() : 0.0f;
    if ((reads || fresh > 0.0f) && s_cam.view && s_cam.n_prev) {
        vk_eng_obj* z = s_up.sdepth ? vk_eng_get(s_up.sdepth, VK_ENG_DEPTH) : NULL;
        const vk_eng_obj* pt = reads && !scene && s_up.ptex && s_up.ptex < VK_ENG_MAX_OBJ ? &s_eobj[s_up.ptex] : NULL;   /* ([first] the layer is not in this picture) */
        if (z && z->sv.view && z->w == s->w && z->h == s->h) {
            vk_barrier_all();
            vk_postfx_reactive_light(s_up.lo.img, s_up.lo.view, s_cam.view, !vk_up_new(0));
            if (vk_postfx_reactive(s_vk.cmd, z->sv.view, pt && pt->im.view ? pt->im.view : VK_NULL_HANDLE, s->w, s->h, &rimg, &rview)) {
                if (reads) vk_gfx_mask(rview, s->w, s->h);
                else {      /* (the mask was only made to find the light: the model does not read it) */
                    vk_postfx_motion_fresh(s_vk.cmd, rview, fresh);
                    rimg = VK_NULL_HANDLE; rview = VK_NULL_HANDLE;
                }
            }
            vk_bb_forget();
            vk_barrier_all();
        }
    }
    /* [up] PS3RECOMP_UP_DLSS=1 (vk_dlss.cpp, NVIDIA's SDK in deps/dlss): DLSS from the same inputs as FSR 2
     * into a window-size storage image, copied into the twin like the chain's output. The jitter goes in
     * render pixels with FSR 2's convention (y flipped, see below), PS3RECOMP_UP_DLSS_JSIGN=<sx>,<sy> to test. */
    if (vk_dlss_active() && s_cam.view && s_cam.n_prev) {
        static vk_image dl_out;
        static float dsx = 0.0f, dsy = -1.0f;
        if (dsx == 0.0f) { dsx = 1.0f; const char* js = getenv("PS3RECOMP_UP_DLSS_JSIGN");
                           if (js && *js) { char* e2; dsx = strtof(js, &e2); if (*e2 == ',') dsy = strtof(e2 + 1, NULL); } }
        vk_eng_obj* z = s_up.sdepth ? vk_eng_get(s_up.sdepth, VK_ENG_DEPTH) : NULL;
        if (dl_out.img && (dl_out.w != d->w || dl_out.h != d->h)) vk_destroy_image(&dl_out);
        if (!dl_out.img) {
            if (vk_create_image(&dl_out, VK_FORMAT_R8G8B8A8_UNORM, d->w, d->h,
                                VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                                VK_IMAGE_ASPECT_COLOR_BIT)) vk_destroy_image(&dl_out);
            else vk_barrier_image(dl_out.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED);
        }
        const VkImage mvi = vk_postfx_motion_image();
        if (z && z->zv.view && z->w == s->w && z->h == s->h && dl_out.img && mvi) {
            const vk_dlss_image ci = { s_up.lo.img, s_up.lo.view, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT,
                                       VK_IMAGE_ASPECT_COLOR_BIT, s->w, s->h };
            const vk_dlss_image zi = { z->im.img, z->zv.view, s_vk.depth_format, VK_IMAGE_ASPECT_DEPTH_BIT,
                                       VK_DS_ASPECT, s->w, s->h };
            const vk_dlss_image mi = { mvi, s_cam.view, VK_FORMAT_R16G16_SFLOAT, VK_IMAGE_ASPECT_COLOR_BIT,
                                       VK_IMAGE_ASPECT_COLOR_BIT, s->w, s->h };
            const vk_dlss_image oi = { dl_out.img, dl_out.view, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT,
                                       VK_IMAGE_ASPECT_COLOR_BIT, d->w, d->h };
            static u64 t_last;
            const float ms = vk_up_frame_ms(&t_last);
            vk_barrier_all();
            const vk_dlss_image ri = { rimg, rview, VK_FORMAT_R8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT,
                                       VK_IMAGE_ASPECT_COLOR_BIT, s->w, s->h };   /* "bias current colour" */
            chain = vk_dlss_evaluate(s_vk.cmd, pvkCmdPipelineBarrier, &ci, &zi, &mi, rimg ? &ri : NULL, &oi,
                                     dsx * s_cam.cur[24] * (float)s->w * 0.5f, dsy * s_cam.cur[25] * (float)s->h * 0.5f,
                                     vk_up_new(0), ms);   /* [live] reset after a change */
            vk_bb_forget();
            vk_barrier_all();
            if (chain) { out = dl_out.img; ow = d->w; oh = d->h; s_up_reset = s_up_sized = 0; }
        }
    }
    if (!chain && vk_postfx_upscaler() == 1 && s_cam.view && s_cam.n_prev) {   /* [live] the choice now */
        vk_eng_obj* z = s_up.sdepth ? vk_eng_get(s_up.sdepth, VK_ENG_DEPTH) : NULL;
        /* FSR 2's jitter is in pixels with y the other way from our clip-space jitter (+y down in Vulkan clip
         * space): measured 2026-11-25, PS3RECOMP_UP_FSR2_JSIGN runs js-*: only (+x, -y) accumulates into smooth
         * edges, the other three stay jagged/blocky. PS3RECOMP_UP_FSR2_JSIGN=<sx>,<sy> overrides (test switch). */
        static float jsx = 0.0f, jsy = -1.0f;
        if (jsx == 0.0f) { jsx = 1.0f; const char* js = getenv("PS3RECOMP_UP_FSR2_JSIGN");
                           if (js && *js) { char* e2; jsx = strtof(js, &e2); if (*e2 == ',') jsy = strtof(e2 + 1, NULL);
                                            VK_LOG("[up] FSR 2 jitter signs %g, %g (PS3RECOMP_UP_FSR2_JSIGN)\n", jsx, jsy); } }
        const float cam[6] = { s_cam.cur[27], s_cam.cur[28], s_cam.cur[29], s_cam.cur[30],
                               jsx * s_cam.cur[24] * (float)s->w * 0.5f, jsy * s_cam.cur[25] * (float)s->h * 0.5f };
        /* [up] AMD FSR 3.1 / 4 through AMD's FSR API (vk_ffxup.cpp) first: the same inputs and jitter convention
         * as FSR 2 (it is FSR 2's successor), into a window-size storage image; FSR 2.2.1 below when it cannot run */
        const VkImage mvi = vk_postfx_motion_image();
        if (vk_ffxup_ready() && z && z->zv.view && z->w == s->w && z->h == s->h && mvi) {
            static vk_image fx_out;
            if (fx_out.img && (fx_out.w != d->w || fx_out.h != d->h)) vk_destroy_image(&fx_out);
            if (!fx_out.img) {
                if (vk_create_image(&fx_out, VK_FORMAT_R8G8B8A8_UNORM, d->w, d->h,
                                    VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                                    VK_IMAGE_ASPECT_COLOR_BIT)) vk_destroy_image(&fx_out);
                else vk_barrier_image(fx_out.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED);
            }
            if (fx_out.img) {
                const vk_dlss_image ci = { s_up.lo.img, s_up.lo.view, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT,
                                           VK_IMAGE_ASPECT_COLOR_BIT, s->w, s->h };
                const vk_dlss_image zi = { z->im.img, z->zv.view, s_vk.depth_format, VK_IMAGE_ASPECT_DEPTH_BIT,
                                           VK_DS_ASPECT, s->w, s->h };
                const vk_dlss_image mi = { mvi, s_cam.view, VK_FORMAT_R16G16_SFLOAT, VK_IMAGE_ASPECT_COLOR_BIT,
                                           VK_IMAGE_ASPECT_COLOR_BIT, s->w, s->h };
                const vk_dlss_image ri = { rimg, rview, VK_FORMAT_R8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT,
                                           VK_IMAGE_ASPECT_COLOR_BIT, s->w, s->h };
                const vk_dlss_image oi = { fx_out.img, fx_out.view, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT,
                                           VK_IMAGE_ASPECT_COLOR_BIT, d->w, d->h };
                static u64 fx_last;
                const float ms = vk_up_frame_ms(&fx_last);
                vk_barrier_all();
                chain = vk_ffxup_evaluate(s_vk.cmd, &ci, &zi, &mi, rimg ? &ri : NULL, &oi, cam[4], cam[5],
                                          vk_up_new(1), ms,
                                          s_cam.cur[27], s_cam.cur[28], 2.0f * atanf(s_cam.cur[30]));
                vk_bb_forget();
                vk_barrier_all();
                if (chain) { out = fx_out.img; ow = d->w; oh = d->h; }
            }
        }
        if (!chain && z && z->zv.view && z->w == s->w && z->h == s->h)
            chain = vk_postfx_fsr2(s_vk.cmd, s_up.lo.view, z->zv.view, s_cam.view, rview, s->w, s->h, d->w, d->h, cam,
                                   vk_up_new(0), &out, &ow, &oh) && out && ow == d->w && oh == d->h;
        if (chain) s_up_reset = s_up_sized = 0;
        if (chain && s_cam.cur[26] > 0.5f && s_cam.n_fsr2++ < 20u) VK_LOG("[up] FSR 2: history reset (camera cut)\n");
    }
    if (!chain) vk_up_gap();
    if (chain && out && ow == d->w && oh == d->h) {   /* (#152 / #154) DLSS / FSR 3 / FSR 2's output, sharpened by the
                                                       * Sharpen setting (they had none after them; FSR 1 has RCAS) */
        VkImage so = VK_NULL_HANDLE;
        vk_barrier_all();
        if (vk_postfx_sharpen_after(s_vk.cmd, out, ow, oh, &so)) out = so;
        vk_bb_forget();
    }
    if (!chain)
        chain = vk_postfx_apply_split(s_vk.cmd, s_up.lo.img, s_up.lo.view, s->w, s->h, d->w, d->h, &out, &ow, &oh) &&
                out && ow == d->w && oh == d->h;
    vk_bb_forget();                                   /* commands the barrier tracker did not see */
    if (chain) {
        VkImageCopy c;
        memset(&c, 0, sizeof c);
        c.srcSubresource = cl; c.dstSubresource = cl;
        c.extent.width = d->w; c.extent.height = d->h; c.extent.depth = 1;
        pvkCmdCopyImage(s_vk.cmd, out, VK_IMAGE_LAYOUT_GENERAL, d->im.img, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
    } else {
        /* nothing on (no AA, Upscaling = bilinear) or the chain could not run: a linear stretch */
        vk_barrier_all();
        VkImageBlit b;
        memset(&b, 0, sizeof b);
        b.srcSubresource = cl; b.dstSubresource = cl;
        b.srcOffsets[1].x = (int32_t)s->w; b.srcOffsets[1].y = (int32_t)s->h; b.srcOffsets[1].z = 1;
        b.dstOffsets[1].x = (int32_t)d->w; b.dstOffsets[1].y = (int32_t)d->h; b.dstOffsets[1].z = 1;
        pvkCmdBlitImage(s_vk.cmd, s->im.img, VK_IMAGE_LAYOUT_GENERAL, d->im.img, VK_IMAGE_LAYOUT_GENERAL, 1, &b, VK_FILTER_LINEAR);
        if (s_up.n_fx++ < 2u) VK_LOG("[up] composite: no post chain ran (AA off and Upscaling = bilinear?): linear stretch\n");
    }
    if (!scene) vk_up_framegen(s, d, fg_new);         /* [fg] (with the scene first the picture without HUD comes later: not made) */
    /* the depth bound at the composite, nearest up to the twin's size.
     * (GitHub #158) A depth format without blit (AMD's D32_SFLOAT_S8_UINT) made none here, so the HUD drew on the
     * shared scratch depth, which nothing clears after it is made: what the HUD wrote there (its depth and
     * stencil) stayed from frame to frame and later frames' HUD failed against it. Now such a GPU gets the HUD
     * its own depth too: copied when the sizes match (100 %), else cleared to the far plane here; the game's
     * clear before the HUD clears it as before (vk_up_clear_depth). */
    vk_eng_obj* z = s_up.cdepth ? vk_eng_get(s_up.cdepth, VK_ENG_DEPTH) : NULL;
    if (z && (s_up.dblit || s_up.hudz) && z->scaled == 1 && z->gw == s->gw && z->gh == s->gh) {
        if (!s_up.dh.img) {
            if (vk_create_image(&s_up.dh, s_vk.depth_format, d->w, d->h,
                                VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                VK_DS_ASPECT)) {
                vk_destroy_image(&s_up.dh); s_up.dblit = 0; s_up.hudz = 0;
            } else {
                vk_barrier_image(s_up.dh.img, VK_DS_ASPECT, VK_IMAGE_LAYOUT_UNDEFINED);
            }
        }
        if (s_up.dh.img) {
            vk_barrier_all();
            const VkImageSubresourceLayers dl = { VK_DS_ASPECT, 0, 0, 1 };
            if (s_up.dblit) {
                VkImageBlit b;
                memset(&b, 0, sizeof b);
                b.srcSubresource = dl; b.dstSubresource = dl;
                b.srcOffsets[1].x = (int32_t)z->w; b.srcOffsets[1].y = (int32_t)z->h; b.srcOffsets[1].z = 1;
                b.dstOffsets[1].x = (int32_t)d->w; b.dstOffsets[1].y = (int32_t)d->h; b.dstOffsets[1].z = 1;
                pvkCmdBlitImage(s_vk.cmd, z->im.img, VK_IMAGE_LAYOUT_GENERAL, s_up.dh.img, VK_IMAGE_LAYOUT_GENERAL, 1, &b, VK_FILTER_NEAREST);
            } else if (z->w == d->w && z->h == d->h) {   /* the same size: a copy needs no blit support */
                VkImageCopy c;
                memset(&c, 0, sizeof c);
                c.srcSubresource = dl; c.dstSubresource = dl;
                c.extent.width = d->w; c.extent.height = d->h; c.extent.depth = 1;
                pvkCmdCopyImage(s_vk.cmd, z->im.img, VK_IMAGE_LAYOUT_GENERAL, s_up.dh.img, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
            } else {
                const VkClearDepthStencilValue far_plane = { 1.0f, 0 };
                const VkImageSubresourceRange r = { VK_DS_ASPECT, 0, 1, 0, 1 };
                pvkCmdClearDepthStencilImage(s_vk.cmd, s_up.dh.img, VK_IMAGE_LAYOUT_GENERAL, &far_plane, 1, &r);
            }
            vk_bb_forget();
            s_up.dsrc = s_up.cdepth; s_up.dh_ok = 1;
        }
    }
    if (scene) {   /* [first] nothing of the finished picture was copied into the twin: where the composite should leave something out, black and not the last picture's HUD */
        const VkClearColorValue black = { .float32 = { 0, 0, 0, 1 } };
        const VkImageSubresourceRange r = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        pvkCmdClearColorImage(s_vk.cmd, s_eobj[twin].im.img, VK_IMAGE_LAYOUT_GENERAL, &black, 1, &r);
        vk_bb_forget();
    }
    vk_barrier_all();
    if (!s_batch.recording) vk_submit_and_wait();
    /* from now until the buffer is shown, its draws go to the twin */
    s_up.src = src; s_up.hi = twin;
    for (u32 i = 0; i < s_eng_bound.nrt && i < RSX_BE_MAX_COLOR_TARGETS; i++)
        if (s_eng_bound.rt[i] == src) s_eng_bound.rt[i] = s_up.hi;
    VK_FD_BUMP(1);
    if (scene) vk_up_scene_bind(large);               /* [first] and the composite itself, reading the large scene */
    if (s_up.n_fin++ == 0u)
        VK_LOG("[up] first composite: %ux%u -> %ux%u (%s%s), depth %s\n", s->w, s->h, d->w, d->h,
               chain ? "post chain" : "linear", scene ? ", the scene first" : "",
               !s_up.dh_ok ? "none (the scratch for the HUD)" : s_up.dblit ? "copied up"
               : s_up.dh.w == s->w ? "copied (no blit)" : "the HUD's own, cleared (no blit)");
}
static void vk_up_finish_any(void) { if (s_up.pending) vk_up_direct(vk_up_finish); }

/* bind_targets: a display buffer after its composite is drawn as its twin */
static void vk_up_bind(void)
{
    if (!s_up.src) return;
    for (u32 i = 0; i < s_eng_bound.nrt && i < RSX_BE_MAX_COLOR_TARGETS; i++)
        if (s_eng_bound.rt[i] == s_up.src) s_eng_bound.rt[i] = s_up.hi;
}
/* the present of `surface`: its twin when the frame went through the split */
static u32 vk_up_present_surface(u32 surface)
{
    vk_up_scene_unbind();                             /* [first] */
    if (s_up.pending) vk_up_finish_any();             /* the composite was the frame's last draw */
    if (!s_up.src) return surface;
    const u32 out = s_up.src == surface ? s_up.hi : surface;
    /* the redirect ends with the buffer's present (the next frame draws into the other one) */
    for (u32 i = 0; i < s_eng_bound.nrt && i < RSX_BE_MAX_COLOR_TARGETS; i++)
        if (s_eng_bound.rt[i] == s_up.hi) s_eng_bound.rt[i] = s_up.src;
    s_up.src = s_up.hi = 0;
    return out;
}

/* A clear of the depth the HUD's copy was made from (the game clears it
 * between the composite and the HUD): the copy too. */
static void vk_up_clear_depth(u32 depth, VkImageAspectFlags a, const VkClearDepthStencilValue* d)
{
    if (!s_up.dh_ok || depth != s_up.dsrc || !s_up.dh.img) return;
    const VkImageSubresourceRange r = { a, 0, 1, 0, 1 };
    vk_barrier_all();
    pvkCmdClearDepthStencilImage(s_vk.cmd, s_up.dh.img, VK_IMAGE_LAYOUT_GENERAL, d, 1, &r);
    vk_bb_forget();
    if (s_up.n_dclr++ < 2u) VK_LOG("[up] the scene depth cleared after the composite (aspects 0x%X, %.3f/%u): the HUD's copy too\n",
                                   (unsigned)a, (double)d->depth, (unsigned)d->stencil);
}

/* The depth for a draw into a twin: the copy of the scene's when that is the
 * bound depth, else none (the scratch). */
static VkImageView vk_up_depth_view(void)
{
    return (s_up.on && s_up.dh_ok && s_up.dh.view && s_eng_bound.depth == s_up.dsrc) ? s_up.dh.view : VK_NULL_HANDLE;
}

/* [up] The particle layer among the composite's textures: inFAMOUS 2's composite blends a 512x288
 * buffer over the scene (scene x (1 - a) + particles, upscale.md section 1), 0.4 of the guest screen
 * each way. Its alpha is the temporal upscalers' reactive mask for particles, smoke, fire and
 * Cole's lightning, which have no depth and get the camera's vectors (vk_postfx_reactive). */
static u32 vk_up_find_particles(void)
{
    { static int said;   /* once: what the composite reads, per unit (for the particle layer's unit) */
      if (!said) { said = 1;
          for (u32 u = 0; u < RSX_BE_MAX_TEXTURES; u++) {
              const u32 h = vk_up_bound_tex(u);
              if (!h || h >= VK_ENG_MAX_OBJ) continue;
              const vk_eng_obj* o = &s_eobj[h];
              const vk_eng_obj* sf = o->kind == VK_ENG_VIEW && o->surface && o->surface < VK_ENG_MAX_OBJ ? &s_eobj[o->surface] : o;
              VK_LOG("[up] composite unit %u: handle %u kind %u, surface %ux%u (guest %ux%u) scaled %u kept %u\n",
                     u, h, (unsigned)o->kind, sf->w, sf->h, sf->gw, sf->gh, (unsigned)sf->scaled, (unsigned)sf->kept);
          } } }
    for (u32 u = 0; u < RSX_BE_MAX_TEXTURES; u++) {
        const u32 h = vk_up_bound_tex(u);
        if (!h || h >= VK_ENG_MAX_OBJ) continue;
        const vk_eng_obj* o = &s_eobj[h];
        const vk_eng_obj* sf = o->kind == VK_ENG_VIEW && o->surface && o->surface < VK_ENG_MAX_OBJ ? &s_eobj[o->surface] : o;
        if (sf->kind != VK_ENG_COLOR || !o->im.view) continue;
        if (sf->gw * 5u == s_res.gw * 2u && sf->gh * 5u == s_res.gh * 2u) return h;
    }
    /* PS3RECOMP_FX_RES renders that layer larger ("full" = the screen's size: then it is the scene's size and
     * the size test above cannot tell it from the scene). The composite reads it on unit 5 whatever its size
     * (the one-time "[up] composite unit" lines: unit 1 is the scene, 5 the particles, 0 / 6 small blur
     * buffers), so unit 5 when it holds a colour target other than unit 1's. */
    const u32 h5 = vk_up_bound_tex(vk_up_unit(0)), h1 = vk_up_bound_tex(vk_up_unit(1));   /* (PS3_UP_FX_UNITS: another title's composite) */
    if (h5 && h5 < VK_ENG_MAX_OBJ && h5 != h1) {
        const vk_eng_obj* o = &s_eobj[h5];
        const vk_eng_obj* sf = o->kind == VK_ENG_VIEW && o->surface && o->surface < VK_ENG_MAX_OBJ ? &s_eobj[o->surface] : o;
        if (sf->kind == VK_ENG_COLOR && o->im.view && sf->gw * 9u == sf->gh * 16u) return h5;
    }
    return 0;
}
/* Without the split (PS3RECOMP_UPSCALE_MODE off): AA and sharpening at the title's composite, in place, so the HUD
 * and menus drawn after it keep the colours the game gave them, as on the console. PS3RECOMP_POST_HUD=1 = as before
 * (both passes over the finished frame, the HUD with it). Any aspect; a frame without a composite (menus, movies,
 * loading) gets neither pass, as with the split. */
static struct { u32 pending, n; vk_image lo; } s_ip;
static int vk_ip_wanted(void)
{
    static int v = -1;
    if (v < 0) { const char* e = getenv("PS3RECOMP_POST_HUD"); const char* c = getenv("PS3_ASPECT_HUD_AFTER");
                 v = !(e && *e == '1') && c && *c; }
    return v;
}
static void vk_ip_gate(void) { s_ip.pending = 0; vk_postfx_hud_after(vk_ip_wanted() && !s_up.on); }
static void vk_ms_dirty(vk_eng_obj* o, u32 w, u32 h);   /* vk_msaa.inc */
int vk_postfx_frame(VkCommandBuffer cmd, VkImage src, VkImageView src_view, uint32_t w, uint32_t h, VkImage* out);
int vk_postfx_frame_to(VkCommandBuffer cmd, VkImage src, VkImageView src_view, uint32_t w, uint32_t h, VkImage* out,
                       VkFramebuffer dst_fb);
VkRenderPass vk_postfx_out_rp(void);
static VkFramebuffer vk_pass_framebuffer(VkRenderPass rp, const VkImageView* views, u32 n, u32 w, u32 h);   /* below */
/* (gfx2, 2026-12-19) PS3_VK_AA_DIRECT (default 1; 0 = as before): the AA / sharpening's last pass draws straight into
 * the composite target (a framebuffer on its own view, made for the frame and retired with the batch's), instead of
 * into the pass's own image and then a full-frame copy back (measured: the composite's AA + sharpen gap 0.22-0.23 ms
 * at 720p, the passes 0.17-0.19 of it, the two copies the rest). Only for an R8G8B8A8_UNORM target that is a colour
 * attachment (what the copies already required: the same bytes either way); else the copy as before. */
static int s_aad = -1;
static u64 s_aad_n[2];   /* frames drawn straight in, frames copied back */
/* The passes themselves run on the driver's thread, as one record of the ring (PS3_VK_POST_QUEUED, default 1; 0 = as before: the
 * drawing thread waited for that thread to be done with everything, once a picture, and recorded them itself). The post chain
 * records into the command buffer directly and writes descriptor sets, so it has to run where and when the present's part of it does. */
typedef struct { VkCommandBuffer cb; VkImage src, dst; VkImageView view; VkFramebuffer fb; u32 w, h; int resolved; } ip_post_rec;
static int s_ip_queue = -1;
static void vk_ip_post_run(const u8* args)
{
    ip_post_rec p;
    memcpy(&p, args, sizeof p);
    VkImage out = VK_NULL_HANDLE;
    vk_postfx_set_resolved(p.resolved);
    if (!vk_postfx_frame_to(p.cb, p.src, p.view, p.w, p.h, &out, p.fb) || !out) return;    /* drawn into the target, or nothing to do */
    const VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
                                 .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT };
    pvkCmdPipelineBarrier(p.cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    VkImageCopy c;
    memset(&c, 0, sizeof c);
    c.srcSubresource = (VkImageSubresourceLayers){ VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }; c.dstSubresource = c.srcSubresource;
    c.extent.width = p.w; c.extent.height = p.h; c.extent.depth = 1;
    pvkCmdCopyImage(p.cb, out, VK_IMAGE_LAYOUT_GENERAL, p.dst, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
}
/* 1 = it is in the ring */
static int vk_ip_post_send(const vk_eng_obj* s, VkFramebuffer fb, int resolved)
{
#ifndef VK_TQ_NO_ASYNC_PRESENT
    if (!s_tq.running || s_tq.direct || t_tq_worker) return 0;
    tq_bcall* const r = (tq_bcall*)(void*)tq_alloc(TQ_BCALL, (u32)(sizeof(tq_bcall) + sizeof(ip_post_rec)), s_vk.cmd);
    if (!r) return 0;
    const ip_post_rec p = { s_vk.cmd, s_ip.lo.img, s->im.img, s_ip.lo.view, fb, s->w, s->h, resolved };
    r->run = vk_ip_post_run;
    memcpy(r + 1, &p, sizeof p);
    tq_commit((const u8*)r);
    return 1;
#else
    (void)s; (void)fb; (void)resolved;
    return 0;
#endif
}
static void vk_ip_finish(void)
{
    vk_eng_obj* s = vk_eng_get(s_ip.pending, VK_ENG_COLOR);
    const int resolved = s_aat.on && s_aat.done && s_aat.done == s_ip.pending;
    s_ip.pending = 0;
    vk_postfx_set_resolved(resolved);
    if (resolved && !(vk_postfx_sharpen() > 0.0f)) return;
    if (!s || (!vk_postfx_aa() && !(vk_postfx_sharpen() > 0.0f)) || vk_begin()) return;
    const VkImageSubresourceLayers cl = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    if (s_ip.lo.img && (s_ip.lo.w != s->w || s_ip.lo.h != s->h)) vk_destroy_image(&s_ip.lo);
    if (!s_ip.lo.img) {
        if (vk_create_image(&s_ip.lo, VK_FORMAT_R8G8B8A8_UNORM, s->w, s->h,
                            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                            VK_IMAGE_ASPECT_COLOR_BIT)) { vk_destroy_image(&s_ip.lo); return; }
        vk_barrier_image(s_ip.lo.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED);
    }
    VkImageCopy c;
    memset(&c, 0, sizeof c);
    c.srcSubresource = cl; c.dstSubresource = cl;
    c.extent.width = s->w; c.extent.height = s->h; c.extent.depth = 1;
    vk_barrier_all();
    pvkCmdCopyImage(s_vk.cmd, s->im.img, VK_IMAGE_LAYOUT_GENERAL, s_ip.lo.img, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
    vk_barrier_all();
    VkImage out = VK_NULL_HANDLE;
    if (__builtin_expect(s_aad < 0, 0)) {
        const char* e = getenv("PS3_VK_AA_DIRECT"); s_aad = !(e && *e == '0');
        VK_LOG("[postfx] AA / sharpening drawn straight into the composite target (PS3_VK_AA_DIRECT): %s\n", s_aad ? "on" : "off");
    }
    VkFramebuffer dfb = VK_NULL_HANDLE;
    if (s_aad && s->im.view && s->im.fmt == VK_FORMAT_R8G8B8A8_UNORM && (s->im.usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)) {
        const VkRenderPass orp = vk_postfx_out_rp();
        if (orp) dfb = vk_pass_framebuffer(orp, &s->im.view, 1, s->w, s->h);
    }
    int ran = 0, wrote = 0;
    const int sent = dfb && vk_ip_post_send(s, dfb, resolved);
    const int drain = !sent && s_tq.running && !t_tq_worker && !s_tq.direct;    /* the chain records past the ring */
    if (drain) { vk_tq_sync(); s_tq.direct = 1; }
    if (sent) {
        wrote = 1;
        s_aad_n[0]++;
        vk_batch_retire_fb(dfb);
    } else if (dfb) {
        const int r = vk_postfx_frame_to(s_vk.cmd, s_ip.lo.img, s_ip.lo.view, s->w, s->h, &out, dfb);
        wrote = r && !out;
        if (wrote) s_aad_n[0]++;
        vk_batch_retire_fb(dfb);
        ran = r && out;                                 /* drawn into its own image after all: copied back below */
    } else ran = vk_postfx_frame(s_vk.cmd, s_ip.lo.img, s_ip.lo.view, s->w, s->h, &out) && out;
    if (drain) s_tq.direct = 0;
    vk_bb_forget();
    if (ran) {
        vk_barrier_all();
        pvkCmdCopyImage(s_vk.cmd, out, VK_IMAGE_LAYOUT_GENERAL, s->im.img, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
        s_aad_n[1]++;
    }
    if ((ran || wrote) && s->ms.img) { s->ms_ok = 0; vk_ms_dirty(s, s->w, s->h); }   /* [aa] its multisampled twin is copied anew */
    vk_barrier_all();
    if (!s_batch.recording) vk_submit_and_wait();
    VK_FD_BUMP(1);
    if (s_ip.n++ == 0u) VK_LOG("[postfx] AA and sharpening at the game's composite (%ux%u), the HUD after them as the game draws it "
                               "(PS3RECOMP_POST_HUD=1: over the HUD too)\n", s->w, s->h);
}
static void vk_ip_finish_any(void)
{
    if (!s_ip.pending) return;
    if (__builtin_expect(s_ip_queue < 0, 0)) {
        const char* e = getenv("PS3_VK_POST_QUEUED"); s_ip_queue = !(e && *e == '0');
        VK_LOG("[postfx] AA / sharpening at the composite recorded in the driver's thread, nobody waits for it (PS3_VK_POST_QUEUED): %s\n", s_ip_queue ? "on" : "off");
    }
    /* Only into the target itself: a result to copy back would have to be known here. And in an open batch: alone, it is waited for */
    const vk_eng_obj* const s = vk_eng_get(s_ip.pending, VK_ENG_COLOR);
    if (s_ip_queue && s_batch.recording && s_aad > 0 && s_ip.lo.img && s && s_ip.lo.w == s->w && s_ip.lo.h == s->h && s->im.view &&
        s->im.fmt == VK_FORMAT_R8G8B8A8_UNORM && (s->im.usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) && vk_postfx_out_rp())
        vk_ip_finish();
    else vk_up_direct(vk_ip_finish);
}

/* the split's and [smaat]'s: the composite is being drawn into this target */
static void vk_up_composite_at(u32 sdepth)
{
    const u32 rt = s_eng_bound.rt[0];
    const vk_eng_obj* s = s_eng_bound.nrt == 1u ? vk_eng_get(rt, VK_ENG_COLOR) : NULL;
    /* a display-sized target at the internal size (the composite into a twin again: nothing) */
    if (!s || (s->scaled != 1 && !(s_aat.on && !s_res.on)) || s->gw != s_res.gw || s->gh != s_res.gh) return;
    s_up.pending = rt;
    s_up.cdepth = s_eng_bound.depth;
    s_up.sdepth = sdepth ? sdepth : s_eng_bound.depth;
    s_up_marked = 1;
    s_up.ptex = vk_up_find_particles();   /* (its textures are bound before the flag is sent) */
    vk_up_pick_scene(rt, s);
    s_up.n_comp++;
    if (s_up.scene) vk_up_finish_any();   /* [first] now, before the composite itself */
}

/* rsx_draw_backend.set_composite (the draw engine, before a draw whose
 * composite flag changed): 1 = the title's composite, 0 = any other draw; from bit 1 on the scene's depth
 * target, when the title's composite has another one bound (title_camera.h). */
static void vk_eng_set_composite(void* user, int on)
{
    (void)user;
    if (!s_up.on) {
        if (!on) { vk_up_scene_unbind(); vk_up_finish_any(); vk_ip_finish_any(); return; }   /* [smaat] the resolve, then the sharpening */
        if (s_aat.on && !s_up.pending) vk_up_composite_at((u32)on >> 1);
        if (!vk_ip_wanted()) return;
        const u32 t = s_eng_bound.rt[0];
        const vk_eng_obj* o = s_eng_bound.nrt == 1u ? vk_eng_get(t, VK_ENG_COLOR) : NULL;
        if (!s_ip.pending && o && o->gw == s_vk.width && o->gh == s_vk.height) s_ip.pending = t;
        return;
    }
    if (!on) { vk_up_scene_unbind(); vk_up_finish_any(); return; }
    if (!s_up.pending) vk_up_composite_at((u32)on >> 1);   /* (a second composite draw in a row: nothing) */
}
/* a released target the split names */
static void vk_up_forget(u32 handle)
{
    if (!handle) return;
    if (s_up.pending == handle) s_up.pending = 0;
    if (s_up.scene == handle) s_up.scene = 0;
    if (s_up.sh == handle) { s_up.sh = 0; s_up.sfrom = s_up.sto = 0; }
    if (s_ip.pending == handle) s_ip.pending = 0;
    if (s_aat.done == handle) s_aat.done = 0;
    if (s_up.src == handle || s_up.hi == handle) s_up.src = s_up.hi = 0;
    for (u32 k = 0; k < 4u; k++) {
        if (s_up.tw[k].src == handle && s_up.tw[k].hi) {   /* the buffer went (the engine's table): its twin too */
            const u32 hi = s_up.tw[k].hi;
            s_up.tw[k].src = s_up.tw[k].hi = 0;
            vk_eng_release(NULL, hi);
        } else if (s_up.tw[k].hi == handle) {
            s_up.tw[k].src = s_up.tw[k].hi = 0;
        }
    }
    if (s_up.dsrc == handle) { s_up.dsrc = 0; s_up.dh_ok = 0; }
    if (s_up.cdepth == handle) s_up.cdepth = 0;
    if (s_up.sdepth == handle) s_up.sdepth = 0;
    if (s_up.ptex == handle) s_up.ptex = 0;
}

/* [up] PS3RECOMP_UP_JITTER=1 (test switch for the temporal upscalers, upscale.md
 * section 8 step 1; off by default -- alone it only makes the picture shimmer):
 * rsx_draw_backend.get_jitter. Halton(2,3) from index 1, in internal pixels in
 * [-0.5, 0.5), with FSR 2's phase count ceil(8 * (window / internal)^2) (8 at
 * native). Returned as a clip-space offset of a screen-size target: x 2*jx/rw,
 * y 2*jy/rh (Vulkan clip space: +y is down the picture). */
static int s_jit_env = -1;
static u32 s_jit_phases, s_jit_rw, s_jit_rh;
static int vk_up_jitter_env(void)
{
    if (s_jit_env < 0) { const char* e = getenv("PS3RECOMP_UP_JITTER");
                         s_jit_env = (e && *e == '1') || vk_wide_split() || vk_live_wanted() || vk_postfx_aa() == VK_POSTFX_AA_SMAAT; }   /* FSR 2 / DLSS need it ([live] any time at 16:9), [smaat] at any shape */
    return s_jit_env;
}
/* rsx_draw_backend.layer_after: written where the upscaler runs (vk_up_order), read a picture later on the engine's thread: right after a
 * change of the order one layer still goes by the old one. */
static int vk_eng_layer_after(void* user) { (void)user; return *(volatile int*)&s_up.first_was; }
static void vk_eng_get_jitter(void* user, u32 frame, float out[2])
{
    (void)user;
    out[0] = out[1] = 0.0f;
    if (s_aat.on) {
        static int ph = -1;                            /* PS3RECOMP_SMAAT_JITTER=0 | 8 (tests): none, Halton(2,3) x 8 */
        if (ph < 0) { const char* e = getenv("PS3RECOMP_SMAAT_JITTER"); ph = e && *e ? atoi(e) : 4; }
        const float w = (float)vk_res_px_x(s_res.gw ? s_res.gw : 1280u), h = (float)vk_res_px(s_res.gh ? s_res.gh : 720u);
        float at[2] = { 0.0f, 0.0f };
        if (ph == 4) vk_aat_place(frame, at); else if (ph > 0) vk_up_place(frame, (u32)ph, at);
        out[0] = 2.0f * at[0] / w; out[1] = 2.0f * at[1] / h;
        return;
    }
    if (!vk_live_jitter_on()) return;                  /* [live] FSR 2 / DLSS not running now */
    if (!s_jit_phases) {                               /* once: s_res / s_up are set at init */
        s_jit_rw = vk_res_px_x(s_res.gw ? s_res.gw : 1280u);
        s_jit_rh = vk_res_px(s_res.gh ? s_res.gh : 720u);
        s_jit_phases = vk_up_phases(s_up.on ? s_up.w : 0u, s_jit_rw);
        VK_LOG("[up] jitter on (PS3RECOMP_UP_JITTER): Halton(2,3), %u phases, internal %ux%u\n",
               s_jit_phases, s_jit_rw, s_jit_rh);
    }
    if (!s_jit_rw || !s_jit_rh) return;
    float at[2];
    vk_up_place(frame, s_jit_phases, at);
    out[0] = 2.0f * at[0] / (float)s_jit_rw;
    out[1] = 2.0f * at[1] / (float)s_jit_rh;
}
