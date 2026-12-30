/* rsx_tex_count.inc -- why a texture was made, and which one (included by rsx_draw_engine.c, after the store of kept textures).
 *
 * The number of uploads alone says nothing: one small texture the game rewrites every frame makes 36,000 of them in ten minutes, and
 * 1,800 new ones hide behind it. Every texture made is counted once, by the reason (rows "Textures" of pc_stats.h):
 *   new         contents never seen before, made while a draw waited
 *   again       contents that were made before: the one that must stay 0
 *   own         a picture of the PC's own (button icons, texture packs, HD), or one marked to be made again for them
 *   rewritten   other contents at a place that got its last ones less than ENG_RES_MIN_LIFE frames ago: video, water
 *   back        found in video memory by its contents: nothing decoded, nothing uploaded
 *   ahead       made between two frames, before any draw asked for it
 * PS3_TEX_LOG=1 (or PS3_TEX_AHEAD=1): a "[textures]" line every 600 frames, and the places rewritten most.
 * All of it runs on the draw thread. */
#include "../../include/ps3emu/pc_stats.h"

enum { TXM_NEW, TXM_AGAIN, TXM_OWN, TXM_REWRITTEN, TXM_BACK, TXM_AHEAD, TXM_N };
static struct { u64 n, bytes; } s_tc[TXM_N];
static u64 s_tc_distinct;               /* different contents among new, again, own and ahead */
static u64 s_tc_loops;                  /* rewritten with contents an earlier rewrite had (a video that loops) */
static u64 s_tc_ahead_again;            /* made ahead though the contents were made before */

/* Contents seen: open addressing, eight places a number may be in. Full there: the first is overwritten, so "seen before" can be
 * missed (never invented) once tens of thousands are in. */
#define TXM_SEEN 65536u
static u64 s_tc_seen[2][TXM_SEEN];       /* [1]: the rewritten ones, which would push the others out */
static int eng_tc_seen(u64* set, u64 id)
{
    const u32 at = (u32)(id >> 20);
    for (u32 k = 0; k < 8u; k++) {
        u64* p = &set[(at + k) & (TXM_SEEN - 1u)];
        if (*p == id) return 1;
        if (!*p) { *p = id; return 0; }
    }
    set[at & (TXM_SEEN - 1u)] = id;
    return 0;
}

/* e: the entry as it is now. rewritten: its place held other contents, for `life` frames. */
static void eng_tc_note(const eng_texture* e, int rewritten, u32 life, int took, int marked)
{
    static uint64_t *row[TXM_N], *kb_draw, *kb_ahead;
    if (__builtin_expect(!kb_ahead, 0)) {
        row[TXM_NEW]       = pc_stat_slot("Textures", "made at a draw: new", "textures seen for the first time, made while a draw waited for them", PC_STAT_COUNT);
        row[TXM_AGAIN]     = pc_stat_slot("Textures", "made at a draw: again", "textures made a second time: should stay 0", PC_STAT_COUNT);
        row[TXM_OWN]       = pc_stat_slot("Textures", "made at a draw: own pictures", "button icons, texture packs, HD textures", PC_STAT_COUNT);
        row[TXM_REWRITTEN] = pc_stat_slot("Textures", "rewritten by the game", "textures the game itself changes all the time: water, video", PC_STAT_COUNT);
        row[TXM_BACK]      = pc_stat_slot("Textures", "found in video memory", "textures that came back and were still there: no upload", PC_STAT_COUNT);
        row[TXM_AHEAD]     = pc_stat_slot("Textures", "made ahead", "textures made between two frames, before a draw asked for them", PC_STAT_COUNT);
        kb_draw  = pc_stat_slot("Textures", "made at a draw (KB)", "size of the textures made while a draw waited", PC_STAT_COUNT);
        kb_ahead = pc_stat_slot("Textures", "made ahead (KB)", "size of the textures made between two frames", PC_STAT_COUNT);
    }
    if (!e->handle) return;
    const u64 id = eng_res_mix(e->content_hash, e->format, e->width, e->height, e->levels, e->pitch, e->remap, e->cubemap, e->depth);
    const int early = s_prep_cur || s_tc_early;
    int why;
    if (took) why = TXM_BACK;
    else if (rewritten && !marked && !early && life < ENG_RES_MIN_LIFE) {
        why = TXM_REWRITTEN;
        s_tc_loops += (u64)eng_tc_seen(s_tc_seen[1], id);
    } else {
        const int before = eng_tc_seen(s_tc_seen[0], id);
        s_tc_distinct += !before;
        why = early ? TXM_AHEAD : marked || e->icon_atlas || e->modded || e->hd ? TXM_OWN : before ? TXM_AGAIN : TXM_NEW;
        if (early) s_tc_ahead_again += (u64)before;
    }
    s_tc[why].n++; s_tc[why].bytes += e->span;
    pc_stat_add(row[why], 1);
    if (why == TXM_AHEAD) pc_stat_add(kb_ahead, (e->span + 1023u) >> 10);
    else if (why != TXM_BACK) pc_stat_add(kb_draw, (e->span + 1023u) >> 10);
}

static int eng_tc_log(void)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("PS3_TEX_LOG"); on = (e && *e && *e != '0') || s_ta_on > 0; }
    return on;
}

/* Once a presented frame: the levels, and every 600 frames the line. */
static void eng_tc_frame(void)
{
    static uint64_t *distinct, *cache_mb, *kept_mb, *cap_mb, *unused;
    static u64 unused_was;
    if (!unused) {
        distinct = pc_stat_slot("Textures", "different textures", "different contents made since the start (without the rewritten ones)", PC_STAT_LEVEL);
        cache_mb = pc_stat_slot("Textures", "in use (MB)", "textures the draws can reach", PC_STAT_LEVEL);
        kept_mb  = pc_stat_slot("Textures", "kept (MB)", "textures out of use, still in video memory", PC_STAT_LEVEL);
        cap_mb   = pc_stat_slot("Textures", "room for kept (MB)", "what this graphics card has left for them", PC_STAT_LEVEL);
        unused   = pc_stat_slot("Textures", "made ahead, never drawn", "gone again before a draw asked for them", PC_STAT_COUNT);
    }
    if (s_tc_unused != unused_was) { pc_stat_add(unused, s_tc_unused - unused_was); unused_was = s_tc_unused; }
    if (g.frames % 30u == 0u) {
        pc_stat_set(distinct, s_tc_distinct);
        pc_stat_set(cache_mb, s_tex_bytes >> 20);
        pc_stat_set(kept_mb, s_res_bytes >> 20);
        pc_stat_set(cap_mb, __atomic_load_n(&s_res_cap, __ATOMIC_RELAXED) >> 20);
    }
    if (g.frames % 600u || !eng_tc_log()) return;

    static u64 was_n[TXM_N], was_b[TXM_N], was_loops, was_again, was_late, was_unused;
    u64 n[TXM_N], b[TXM_N];
    for (int i = 0; i < TXM_N; i++) { n[i] = s_tc[i].n - was_n[i]; b[i] = s_tc[i].bytes - was_b[i]; was_n[i] = s_tc[i].n; was_b[i] = s_tc[i].bytes; }
    const u64 late = __atomic_load_n(&s_tp_st[7], __ATOMIC_RELAXED);
    u32 waiting = 0, worst[4] = { 0 }, nw = 0;
    for (u32 i = 0; i < g.n_textures; i++) {        /* the four places rewritten most */
        eng_texture* e = &g.textures[i];
        waiting += e->handle && e->ahead == 1u;
        if (!e->changes) continue;
        u32 k = nw < 4u ? nw++ : 4u;
        if (k == 4u) { if (g.textures[worst[3]].changes >= e->changes) continue; k = 3; }
        while (k && g.textures[worst[k - 1u]].changes < e->changes) { worst[k] = worst[k - 1u]; k--; }
        worst[k] = i;
    }
#define TXM_U(v) ((unsigned long long)(v))
#define TXM_M(v) ((double)(v) / 1048576.0)
    fprintf(stderr, "[textures] frame %u, last 600: at a draw %llu new + %llu again + %llu own pictures (%.1f MB; %llu of them decoded ahead) | "
            "rewritten %llu (%.1f MB; %llu with contents they had before) | back from video memory %llu | ahead %llu (%.1f MB; %llu made before), "
            "never drawn %llu, not drawn yet %u | since the start: %llu different ones | in use %u (%.0f MB), kept %u (%llu of %llu MB)\n",
            g.frames, TXM_U(n[TXM_NEW]), TXM_U(n[TXM_AGAIN]), TXM_U(n[TXM_OWN]), TXM_M(b[TXM_NEW] + b[TXM_AGAIN] + b[TXM_OWN]), TXM_U(late - was_late),
            TXM_U(n[TXM_REWRITTEN]), TXM_M(b[TXM_REWRITTEN]), TXM_U(s_tc_loops - was_loops), TXM_U(n[TXM_BACK]),
            TXM_U(n[TXM_AHEAD]), TXM_M(b[TXM_AHEAD]), TXM_U(s_tc_ahead_again - was_again), TXM_U(s_tc_unused - was_unused), waiting,
            TXM_U(s_tc_distinct), g.n_textures, TXM_M(s_tex_bytes), s_res_n, TXM_U(s_res_bytes >> 20),
            TXM_U(__atomic_load_n(&s_res_cap, __ATOMIC_RELAXED) >> 20));
    was_late = late; was_loops = s_tc_loops; was_again = s_tc_ahead_again; was_unused = s_tc_unused;
    for (u32 k = 0; k < nw; k++) {
        const eng_texture* e = &g.textures[worst[k]];
        fprintf(stderr, "[textures] rewritten %u times: %s memory 0x%08X, format 0x%02X, %ux%u, %u sizes, %u bytes\n", e->changes,
                e->location == RSX_LOCATION_LOCAL ? "graphics" : "main", e->offset, e->format, e->width, e->height, e->levels, e->span);
    }
#undef TXM_U
#undef TXM_M
    if (nw) for (u32 i = 0; i < g.n_textures; i++) g.textures[i].changes = 0;
}
