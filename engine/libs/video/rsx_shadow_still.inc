/* rsx_shadow_still.inc -- still sun-shadow maps (ps3emu/shadow_still.h), the draw engine's part of the way: finds the depth buffer
 * that is bound at a command's place in the stream and hands both to the backend. Included by rsx_draw_engine.c. */
shst_answers g_shst;
#define SHST_RING 256u                                  /* commands on their way: a few a frame */
static shst_cmd s_shst_ring[SHST_RING];
static u32 s_shst_number;

uint32_t shst_send(const shst_cmd* c)
{
    const u32 n = ++s_shst_number ? s_shst_number : ++s_shst_number;
    shst_cmd* r = &s_shst_ring[n % SHST_RING];
    __atomic_store_n(&r->number, 0u, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    memcpy(&r->op, &c->op, sizeof *r - offsetof(shst_cmd, op));
    __atomic_store_n(&r->number, n, __ATOMIC_RELEASE);
    return n;
}

static void eng_shst_fault(const char* what, u32 a, u32 b)
{
    static u32 said;
    __atomic_add_fetch(&g_shst.faults, 1u, __ATOMIC_RELAXED);
    if (said++ < 16u) fprintf(stderr, "[shstill] a still shadow map was not stored or laid: %s (%u, %u)\n", what, a, b);
}

/* PS3_PC_SHADOW_STILL_CUT (default 1; 0 = the whole window, as before): a map is laid only where the game lets this shadow map
 * be drawn at all. The game puts the scissor around what the cascade shows before it draws the casters (0x254900), so outside
 * of it the depth buffer holds the clear's 1 with casters drawn by the game itself, too, and no light looks there. Four texels
 * more, which the readers' filter takes (inf1_shadowstill.c shows its tiles with the same four). The command stands behind the
 * scissor in the stream, so the registers hold this cascade's. */
static void eng_shst_cut(shst_cmd* c)
{
    static int on = -1;
    if (__builtin_expect(on < 0, 0)) {
        const char* e = getenv("PS3_PC_SHADOW_STILL_CUT"); on = !(e && *e == '0');
        fprintf(stderr, "[shstill] still shadow maps are laid %s (PS3_PC_SHADOW_STILL_CUT)\n", on ? "only where the cascade is looked at" : "over the whole shadow map");
    }
    if (c->x1 <= c->x0 || c->y1 <= c->y0) { c->x0 = c->y0 = 0; c->x1 = c->y1 = SHST_WINDOW; }
    const u32 h = rsx_dsp_reg(&g.rsx, M_SCISSOR_HORIZONTAL), v = rsx_dsp_reg(&g.rsx, M_SCISSOR_VERTICAL);
    if (!on || !(h >> 16) || !(v >> 16)) return;        /* (no width or height: no scissor, as for the draws) */
    const int32_t more = 4, x0 = (int32_t)(h & 0xFFFFu) - more, y0 = (int32_t)(v & 0xFFFFu) - more;
    const int32_t x1 = x0 + (int32_t)(h >> 16) + 2 * more, y1 = y0 + (int32_t)(v >> 16) + 2 * more;
    const int32_t a = x0 > c->x0 ? x0 : c->x0, b = y0 > c->y0 ? y0 : c->y0, r = x1 < c->x1 ? x1 : c->x1, d = y1 < c->y1 ? y1 : c->y1;
    if (r <= a || d <= b) return;                       /* a scissor beside the window: nothing we know, all of it */
    c->x0 = a; c->y0 = b; c->x1 = r; c->y1 = d;
}

/* cellGcmSys.c, in stream order */
void rsx_draw_engine_still_map(u32 number)
{
    if (!g.ready || !g.be) return;
    const shst_cmd* const from = &s_shst_ring[number % SHST_RING];
    if (__atomic_load_n(&from->number, __ATOMIC_ACQUIRE) != number) { eng_shst_fault("the command is gone", number, from->number); return; }
    shst_cmd c = *from;
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (__atomic_load_n(&from->number, __ATOMIC_RELAXED) != number || c.map >= SHST_MAPS) { eng_shst_fault("the command is gone", number, c.map); return; }
    if (!g.be->shadow_still) { __atomic_store_n(&g_shst.refused, 1u, __ATOMIC_RELEASE); return; }

    rsx_pcd_sync(PCD_WHY_BE);                           /* (pc_draws) what was collected before this place is drawn before it */
    s_dl_ev++; s_dl.valid = 0;                          /* the next draw goes the whole way */
    rsx_pcr_native_pass_moved();
    u32 targets[RSX_BE_MAX_COLOR_TARGETS];
    const u32 n = eng_current_target_set(targets);
    rsx_dsp_surface sf;
    rsx_dsp_get_surface(&g.rsx, &sf);
    /* the shadow map's scale (PS3RECOMP_SHADOW_RES), in quarters */
    const u32 kq = n && g.surfaces[targets[0]].kq > 4u ? g.surfaces[targets[0]].kq : 4u;
    const u32 slot = n ? eng_zdepth_get(sf.zeta_location, sf.zeta_offset, eng_fxres_px(sf.clip_w, kq), eng_fxres_px(sf.clip_h, kq)) : ENG_INVALID;
    if (slot == ENG_INVALID || sf.clip_w != SHST_WINDOW || sf.clip_h != SHST_WINDOW) {
        if (c.op != SHST_ASK) eng_shst_fault("no depth buffer of that size", sf.clip_w, sf.clip_h);
        return;                                         /* (asked again) */
    }
    if (kq & 3u) {                                      /* a texel would not be a whole number of pixels */
        if (!g_shst.refused) fprintf(stderr, "[shstill] no still shadow maps: the shadow maps' scale is %.2f, not a whole number\n", (double)kq * 0.25);
        __atomic_store_n(&g_shst.refused, 1u, __ATOMIC_RELEASE);
        return;
    }
    eng_zdepth* z = &g.zdepths[slot];
    if (!z->cleared) {                                  /* a depth buffer nobody cleared yet holds nothing */
        g.be->clear_depth_stencil(g.be->user, z->handle, RSX_BE_CLEAR_DEPTH | RSX_BE_CLEAR_STENCIL, 1.0f, 0);
        z->cleared = 1; z->had_write = 0;
    }
    if (c.op == SHST_LAY) { eng_shc_slot_written(slot, 4); eng_shst_cut(&c); }      /* [shcache] before the draw */
    g.be->shadow_still(g.be->user, z->handle, kq / 4u, &c);
    if (c.op != SHST_LAY) return;
    z->had_write = 1; z->stamp = ++s_surf_clock; z->kq = (u8)kq;
    z->snapshot_valid = 0; z->crop_z_valid = 0; z->snapshot_rgba_valid = 0; z->crop_valid = 0;
}
