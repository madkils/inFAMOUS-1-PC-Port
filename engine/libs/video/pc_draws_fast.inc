/*
 * (pc_draws, 2026-12-22) A compiled list's draw (pc_draws_lists.inc) on the executor's objects: found by the key parts
 * its record carries, collected, no register read. Included by rsx_pcr_native.inc after np_draw_common; every check that
 * one makes on the material and the mesh is made here too, and any "no" sends the draw there (return 0: nothing done).
 *
 * THE MESH. np_mesh_key hashes the layout's arrays; the record brings a term for each vertex-array register, and those of the same
 * arrays are added up here (pcl_geo_sum). A small table leads from (layout, sum, index range) to the mesh the executor found for
 * it (rsx_pcl_learn, after a draw that went the old way). A mesh with an attribute that has no array uses that attribute's current value (0x1C00..): its first entry only
 * names those attributes, a second one is found with their values.
 */
#define PCL_AL 16384u
typedef struct { u64 key, mkey; np_mesh* me; u32 cv, frame; } pcl_alias;
static pcl_alias* s_pal;
static struct { u64 key; np_mat* m; } s_pcl_lm;
static u64 s_pal_st[4];   /* found, not found, stored, thrown out */
enum { PCLW_MODE, PCLW_SOFT, PCLW_NEW, PCLW_ZSNAP, PCLW_CHECK, PCLW_PROGRAM, PCLW_MESH, PCLW_MESH_OLD, PCLW_ROOM, PCLW_N };
static u64 s_pclw[PCLW_N];   /* why a record's draw went the old way */
extern int g_pcl_check;      /* PS3_PC_DRAWS_LISTS=2 */
static u64 s_pal_chk[2];     /* its meshes compared with np_mesh_key's, others */
static u32 s_pal_all;        /* the arrays that always count: none, or all with PS3_PC_LISTS_ARRAYS=0 */
/* geo: a term for each of (address, format) x 16 arrays, then the five registers all arrays share (s_geo_idx, pc_draws_lists.inc) */
static inline u64 pcl_geo_sum(const u64* geo, u32 arrays)
{
    u64 g = geo[32] + geo[33] + geo[34] + geo[35] + geo[36];
    for (arrays = (arrays | s_pal_all) & 0xFFFFu; arrays; arrays &= arrays - 1u) {
        const u32 a = (u32)__builtin_ctz(arrays);
        g += geo[2u * a] + geo[2u * a + 1u];
    }
    return g;
}
void rsx_pcl_report(double f)
{
    static const char* const why[PCLW_N] = { "no kept pass, or a mode that draws the old way", "a soft layer", "material not known", "its depth picture moved",
                                             "material to be checked", "its program", "mesh not known", "mesh to be checked", "no room" };
    char b[512]; int p = 0; b[0] = 0;
    for (int i = 0; i < PCLW_N; i++) if (s_pclw[i] && p < (int)sizeof b - 64) p += snprintf(b + p, sizeof b - (size_t)p, "%s %s %.1f", p ? "," : "", why[i], (double)s_pclw[i] / f);
    fprintf(stderr, "[lists] per frame, draws that went the registers' way because of:%s\n", p ? b : " -");
    if (g_pcl_check) fprintf(stderr, "[lists] CHECK: %llu meshes compared, %llu different\n", (unsigned long long)s_pal_chk[0], (unsigned long long)s_pal_chk[1]);
    memset(s_pclw, 0, sizeof s_pclw);
}
#define PCL_WAY(why) do { s_pclw[why]++; return 0; } while (0)
int rsx_pcl_can(void)
{
    if (!s_npm || !np_on()) return -1;      /* no executor yet: asked again at the next list */
    if (!pcd_on()) return 0;
    if (!s_pal) {
        const char* const e = getenv("PS3_PC_LISTS_ARRAYS");
        s_pal_all = e && *e == '0' ? 0xFFFFu : 0u;
        s_pal = (pcl_alias*)calloc(PCL_AL, sizeof(pcl_alias));
    }
    return s_pal != NULL;
}
static inline pcl_alias* pal_find(u64 key)
{
    pcl_alias* a = &s_pal[(u32)(key ^ (key >> 31)) & (PCL_AL - 4u)];
    for (u32 w = 0; w < 4u; w++) if (a[w].key == key) return &a[w];
    return NULL;
}
static void pal_store(u64 key, np_mesh* me, u32 cv)
{
    pcl_alias *b = &s_pal[(u32)(key ^ (key >> 31)) & (PCL_AL - 4u)], *v = pal_find(key);
    if (!v) {
        v = b;
        for (u32 w = 0; w < 4u; w++) { if (!b[w].key) { v = &b[w]; break; } if (b[w].frame < v->frame) v = &b[w]; }
        if (v->key && v->frame + 30u >= g.frames) s_pal_st[3]++;
        s_pal_st[2]++;
    }
    *v = (pcl_alias){ key, me ? me->key : 0u, me, cv, g.frames };
}
static inline u64 pal_key(const np_mat* m, u64 gk, u32 ix_off, u32 ix_fmt, u32 nidx)
{
    const u64 h = np_mix(np_mix(np_mix(m->pcd_lay, gk), (u64)ix_off << 32 | ix_fmt), nidx);
    return h ? h : 1u;
}
static u64 pal_cv(u64 h, u32 cv)
{
    h = np_mix(h, cv);
    for (; cv; cv &= cv - 1u) {
        const u32* d = &g.rsx.regs[(0x1C00u >> 2) + (u32)__builtin_ctz(cv) * 4u];
        h = np_mix(h, (u64)d[0] << 32 | d[1]); h = np_mix(h, (u64)d[2] << 32 | d[3]);
    }
    return h ? h : 1u;
}

/* dyn: pcl_dynr's order (pc_draws_lists.inc) */
int rsx_pcl_draw(u64 k, const u64* geo, u32 ix_off, u32 ix_fmt, u32 nidx, const u32* dyn)
{
    RT_SCOPE(RT_DRAW);
    if (!s_np.valid || !s_npm || s_npv > 0 || s_nml > 0 || g_np_stats > 0 || g_pcr_skin || g_pcr_mesh_idx) PCL_WAY(PCLW_MODE);
    if ((s_wide_box && s_hud_after) || s_fd_hud_block != 0 || __atomic_load_n(&s_fd_skipfp, __ATOMIC_RELAXED) > 1 || s_dl_verify || s_fd_verify) PCL_WAY(PCLW_MODE);
    if (__builtin_expect(s_po.np, 0) && post_np()) PCL_WAY(PCLW_SOFT);   /* (post) as np_draw_common; it may put its layer down: before anything is looked up */
    if (!s_np.valid) PCL_WAY(PCLW_MODE);
    u64 key = np_mix(s_np.pass_key, k); if (!key) key = 1u;
    np_mat* m = s_pcl_lm.m;
    if (key != s_pcl_lm.key || !m || m->key != key) {
        if (!(m = np_mat_slot(key, 0))) PCL_WAY(PCLW_NEW);
        s_pcl_lm.key = key; s_pcl_lm.m = m;
    }
    if (m->skin || m->key != key) PCL_WAY(PCLW_NEW);
    if (m->frame != g.frames || m->ev != s_dl_ev || m->surf_gen != s_surf_gen || m->zgen != s_dl_zgen ||
        m->tex_tgen != s_tex_tgen || m->icon_gen != s_icon_gen || m->vp_gen != g.rsx.vp_gen) {
        if (s_mats > 1 || !np_mat_owned(m)) PCL_WAY(PCLW_CHECK);
        s_npn[5]++;
    }
    /* a unit that reads the depth buffer as a picture (every lamp's does): still that picture? As np_draw_common asks */
    if (m->zsn.n && !eng_zsnap_check(&m->zsn)) PCL_WAY(PCLW_ZSNAP);
    if (!np_fp_take(m)) PCL_WAY(PCLW_PROGRAM);
    u64 ak = pal_key(m, pcl_geo_sum(geo, m->layout.mask), ix_off, ix_fmt, nidx);
    pcl_alias* a = pal_find(ak);
    if (a && a->cv) { a->frame = g.frames; a = pal_find(pal_cv(ak, a->cv)); }
    np_mesh* me = a ? a->me : NULL;
    if (!me || me->key != a->mkey) { s_pal_st[1]++; PCL_WAY(PCLW_MESH); }
    if (__builtin_expect(g_pcl_check, 0)) {
        s_pal_chk[0]++;
        if (me->key != np_mesh_key(&m->layout, ix_off, ix_fmt, nidx) && s_pal_chk[1]++ < 8u)
            fprintf(stderr, "[lists] CHECK: a record's draw found another mesh than its registers name (%u indices from 0x%08X)\n", nidx, ix_off);
    }
    if (!np_mesh_ok(me) || me->stride != m->layout.stride) PCL_WAY(PCLW_MESH_OLD);
    if (me->own != s_own_gen && s_np_own > 0) npo_own(me);
    a->frame = g.frames; me->frame = g.frames; s_pal_st[0]++;
    if (g_pcd_n && !pcd_same_pass()) rsx_pcd_flush(PCD_WHY_PASS);
    int fpb_new = 0;
    if (!np_draw_ready(m, &fpb_new)) PCL_WAY(PCLW_ROOM);
    pcd_dyn d;
    pcd_dyn_of(&d, m, dyn[0], dyn[1], dyn[2], dyn[3], dyn[4], dyn[5], dyn[6], dyn[7], dyn[8]);
    pcd_take(m, me, s_np.xf, &d);
    np_draw_done(m, me);
    s_np.last_m = (const void*)m;
    return 1;
}
/* A record's draw went the old way (its registers are applied): where that found its mesh, for the next frame's. */
void rsx_pcl_learn(const u64* geo, u32 ix_off, u32 ix_fmt, u32 nidx)
{
    const np_mat* m = s_np_lmat; np_mesh* me = s_np_lmesh;
    if (!m || !me) return;
    u32 cv = 0;
    for (u32 s = 0; s < m->layout.count; s++) {
        const u32 a = m->layout.attrs[s] & 15u;
        if (!((g.rsx.regs[(0x1740u >> 2) + a] >> 4) & 15u) || s_np_curval) cv |= 1u << a;
    }
    const u64 ak = pal_key(m, pcl_geo_sum(geo, m->layout.mask), ix_off, ix_fmt, nidx);
    if (!cv) { pal_store(ak, me, 0u); return; }
    pal_store(ak, NULL, cv);
    pal_store(pal_cv(ak, cv), me, 0u);
}
