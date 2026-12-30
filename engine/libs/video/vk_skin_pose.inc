/* vk_skin_pose.inc -- (pc/skin) a skinned draw from its character's poses (rsx_draw_backend.set_skin_pose; pc_skin.h has
 * the design). Included by rsx_vulkan_backend.c after vk_eng_set_skin.
 *
 * The matrices are in the skinning buffer already (pc_skin.c put them there once, when the game made the pose), so a draw
 * is 32 bytes: two rows the vertex shader finds by the instance index (vk_skin_inst_hlsl.h):
 *     { the pose, the vertex rows, the pose before, 1 = one pose / 2 = blend }
 *     { what the translations are relative to (less what is added to every place): x, y, z (floats), the blend (float) }
 * and two more for the motion vectors' pass, only while there is one:
 *     { the poses and the blend of the frame drawn before this one, 0 }
 *     { what its translations are relative to, 0 }
 *
 * MOTION VECTORS. The temporal methods (the upscalers, SMAA + camera positions) had the camera's motion only: whoever
 * walks left the picture of a frame ago behind. While one is on, every draw from poses that writes the scene's depth is
 * remembered here (which buffers, not their contents) and vk_skin_motion.inc draws it once more at the composite, both
 * where it is and where it was, into the vectors.
 *
 * PS3_PC_SKIN_MV=1 (the title sets it; 0 = the camera's vectors only): the same for draws with a palette of their own
 * (vk_eng_set_skin). Their row is then four long as well, { palette, vertex rows, 0, 0 } first, which the vertex shader reads as
 * before; the palette of a frame ago is found by vk_skin_match.h, still in the skinning buffer. */
#include "vk_skin_match.h"
#include "same_reach.h"
unsigned long long ilp_now_us(void);
#define VK_PMV_MAX 4096u
typedef struct { VkBuffer ib; VkDeviceSize io; u32 count, row, depth, w, h; float org[3]; u64 id; } vk_pmv_draw;
static struct {
    int  on;                           /* a temporal method wants vectors: from the frame's camera to its composite */
    u32  fno, waits;                   /* s_skb_fno and s_batch_waits at that camera */
    u32  n, seen[8192], stamp;         /* this game frame's draws; seen: the draws' ids, +1, of this stamp */
    u32  seen_at[8192];
    vk_pmv_draw d[VK_PMV_MAX];
    float org[3]; u64 id; int cur; u32 row, mrow;   /* the draw set_skin_pose prepared: has a frame before it; its row, the vectors' one */
    u64  n_draws, n_same, n_none, n_full, n_place, n_frames;
} s_pmv;

static skm_tab s_skm;
static int skm_wanted(void)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("PS3_PC_SKIN_MV"); on = e && *e == '1'; }
    return on && s_skb.state > 0 && s_skb.inst;
}
extern const float* g_pcr_mesh_place;    /* rsx_pcr_lists.c, PCR_OP_MESH */
/* The row of a draw with a palette of its own (at a, its vertices at b), with the one of a frame ago behind it. A mesh without bones has a
 * palette that moves nothing, and its vertex program puts it in its place: that matrix, if the list has it, is put beside the palette for
 * the vectors alone, and they get a row of their own. Without it the piece keeps the camera's vectors. 0 = no room */
static int skm_row(const float* pal, u32 pal_rows, VkDeviceSize a, VkDeviceSize b)
{
    u32 row[SKM_ROW_MAX];
    const float* own = pal;
    u32 rows = pal_rows;
    VkDeviceSize o = a;
    s_pmv.cur = 0;
    if (g_pcr_skin_static && skm_still(pal, pal_rows)) {
        o = g_pcr_mesh_place ? vk_skb_put_at(g_pcr_mesh_place, 48u, 48u, 16u) : ~0ull;
        own = o != ~0ull ? g_pcr_mesh_place : NULL; rows = 3u;
    }
    /* (three quarters of the ring: what the frames in flight still read is never the oldest quarter) */
    const u32 was = g_pcr_skin_static && own && rows >= 3u ? skm_find(&s_skm, g_pcr_mesh_guid, own, rows, (u32)(o >> 4), s_skb.wraps * s_skb.ring_end + o,
                                                                   s_skb.ring_end / 4u * 3u) : ~0u;
    u32 mrow = 0;
    const u32 rb = 4u * skm_rows(row, (u32)(a >> 4), (u32)(b >> 4), (u32)(o >> 4), was, own, s_pmv.org, &mrow);
    const VkDeviceSize ro = vk_skb_put_at(row, rb, rb, 16u);
    if (ro == ~0ull) return 0;
    s_skb.row = (u32)(ro >> 4); s_skb.r_pal = ~0u;   /* (not a row a later set_skin may use again) */
    s_skb.n_rows++;
    if (was == ~0u) { s_pmv.n_none++; return 1; }
    u32 at[3]; for (int i = 0; i < 3; i++) memcpy(&at[i], &own[4 * i + 3], 4);
    u64 id = g_pcr_mesh_guid * 0x9E3779B97F4A7C15ull ^ (u64)row[1] << 20;
    for (int i = 0; i < 3; i++) id = (id ^ at[i]) * 0xBF58476D1CE4E5B9ull, id ^= id >> 29;
    s_pmv.cur = 1; s_pmv.row = s_skb.row; s_pmv.mrow = s_skb.row + mrow; s_pmv.id = id | 1u;
    s_pmv.n_place += mrow;
    return 1;
}
static void vk_eng_set_skin_pose(void* user, const void* pose, const float* vtx, u32 vtx_rows)
{
    (void)user;
    const pcr_pose* p = (const pcr_pose*)pose;
    s_skb.pending = 0; s_pmv.cur = 0;
    if (!vk_skb_init() || !s_skb.pose || !p || !vtx) return;
    const u32 lo = (u32)(s_skb.ring_end >> 4), hi = (u32)(VK_SKB_RING >> 4), len = p->bones * 3u;
    if (p->cur < lo || p->prev < lo || p->cur + len > hi || p->prev + len > hi) {   /* never: the draw is left out, not garbage */
        if (s_skb.n_nck++ < 16u) VK_LOG("[pc-skin] poses %u / %u (%u bones) are outside their part of the buffer\n", p->cur, p->prev, p->bones);
        return;
    }
    const VkDeviceSize b = skb_vtx(vtx, vtx_rows);
    if (b == ~0ull) return;
    const float w = p->w >= 0.0f && p->w <= 1.0f ? p->w : 1.0f;
    const int blend = p->prev != p->cur && w < 1.0f;
    const int had = p->lcur >= lo && p->lcur + len <= hi && p->lprev >= lo && p->lprev + len <= hi;
    const float lw = p->lw >= 0.0f && p->lw <= 1.0f ? p->lw : 1.0f;
    u32 row[16] = { p->cur, (u32)(b >> 4), blend ? p->prev : p->cur, blend ? 2u : 1u, 0u, 0u, 0u, 0u,
                    had ? p->lcur : 0u, had ? p->lprev : 0u, 0u, 0u, 0u, 0u, 0u, 0u };
    float rel[3], was[3];
    for (int i = 0; i < 3; i++) { rel[i] = p->org[i] - p->move[i]; was[i] = p->org[i] - p->lmove[i]; }
    memcpy(&row[4], rel, 12); memcpy(&row[7], &w, 4); memcpy(&row[10], &lw, 4); memcpy(&row[12], was, 12);
    const u32 rb = s_pmv.on && had ? 64u : 32u;
    const VkDeviceSize ro = vk_skb_put_at(row, rb, rb, 16u);
    if (ro == ~0ull) return;
    s_skb.row = (u32)(ro >> 4); s_skb.r_pal = ~0u;   /* (not a row vk_eng_set_skin may use again) */
    s_skb.pending = 1;
    s_skb.n_set++;
    if (s_pmv.on) {
        if (had) {
            s_pmv.cur = 1; s_pmv.row = s_pmv.mrow = s_skb.row; memcpy(s_pmv.org, p->org, 12);
            s_pmv.id = ((u64)p->cur << 32 | (u32)(b >> 4)) * 0x9E3779B97F4A7C15ull | 1u;
        } else s_pmv.n_none++;
    }
    if (__builtin_expect(skc_on(), 0)) {
        const float* c = pc_skin_ram(p->cur); const float* q = pc_skin_ram(p->prev);
        s_skb.off[1] = (u32)b;
        if (c) skc_note(p->cur * 16u, c, len);
        if (blend && q) skc_note(p->prev * 16u, q, len);
        skc_note((u32)b, vtx, vtx_rows);
    }
}
/* the prepared draw was recorded: count indices at io of ib; depth = the depth target it writes */
static void vk_pmv_note(VkBuffer ib, VkDeviceSize io, u32 count, u32 depth, u32 w, u32 h)
{
    s_pmv.cur = 0;
    if (s_pmv.row != s_skb.row || (io & 3u)) return;   /* (its own draw was left out: this is another) */
    u32 i = (u32)(s_pmv.id >> 40) & 8191u;   /* the same piece into the same depth again (another pass over it): once */
    for (u32 k = 0; k < 64u && s_pmv.seen_at[i] == s_pmv.stamp + 1u; k++, i = (i + 1u) & 8191u) {
        const vk_pmv_draw* o = &s_pmv.d[s_pmv.seen[i]];
        if (o->id == s_pmv.id && o->depth == depth && o->count == count) { s_pmv.n_same++; return; }
    }
    if (s_pmv.n >= VK_PMV_MAX) { s_pmv.n_full++; return; }
    if (s_pmv.seen_at[i] != s_pmv.stamp + 1u) { s_pmv.seen_at[i] = s_pmv.stamp + 1u; s_pmv.seen[i] = s_pmv.n; }
    vk_pmv_draw* d = &s_pmv.d[s_pmv.n++];
    *d = (vk_pmv_draw){ .ib = ib, .io = io, .count = count, .row = s_pmv.mrow, .depth = depth, .w = w, .h = h, .id = s_pmv.id };
    memcpy(d->org, s_pmv.org, 12);
    s_pmv.n_draws++;
}
/* what is drawn from here on is the next picture's. want: a temporal method is on */
static void vk_pmv_end(int want)
{
    s_pmv.n = 0; s_pmv.stamp++; s_pmv.cur = 0;
    const int own = want && skm_wanted();
    static int before;
    if (own && before) skm_next(&s_skm); else if (own != before) skm_clear(&s_skm);
    static same_pace pace;
    if (own) s_skm.reach = same_reach(&pace, ilp_now_us());
    before = s_skm_on = own;
    s_pmv.on = want && (s_skb.pose || own);
    s_pmv.fno = s_skb_fno; s_pmv.waits = s_batch_waits;
    s_pmv.n_frames++;
    if (s_pmv.on && s_pmv.n_frames % 600u == 0u) {
        VK_LOG("[pc-skin] motion vectors, a frame: %.1f pieces of characters drawn into them, %.1f drawn before, %.1f without a frame before, %.1f by their place | too many %llu\n",
               (double)s_pmv.n_draws / 600.0, (double)s_pmv.n_same / 600.0, (double)s_pmv.n_none / 600.0, (double)s_pmv.n_place / 600.0, (unsigned long long)s_pmv.n_full);
        s_pmv.n_draws = s_pmv.n_same = s_pmv.n_none = s_pmv.n_place = 0;
    }
}
