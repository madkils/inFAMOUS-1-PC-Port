/* rsx_tex_ahead.inc -- PS3_TEX_AHEAD: textures made while their package loads, not when a draw waits for them (included by
 * rsx_draw_engine.c after rsx_tex_count.inc; on by default, 0 = off; docs/TEXTURES.md).
 *
 * The title's port hands over every texture its loader brings in, once its pixels are complete, and gets a number for it
 * (rsx_draw_engine_tex_ahead). The converter's thread (PS3_PC_TEXPREP, above) puts it in the PC's order; the draw thread uploads it at the
 * end of a frame, between two pictures (eng_ta_frame):
 *   - what came in on a loading screen without a limit (up to 64 MB at a time), at the latest before the next frame's first draw;
 *   - in play PS3_TEX_AHEAD_FRAME_MB a frame (default 2), or a quarter of what waits if that is more: a burst is through in some
 *     ten frames, and no frame pays for all of it.
 * The port asks rsx_draw_engine_tex_ahead_ready and keeps the package back until then.
 *
 * The upload is the cache's own miss (eng_texture_slot_impl): it hashes the bytes in the game's memory again and takes the converted copy
 * only if they are the same. So memory the game reused meanwhile costs a conversion, never a wrong picture. Texture packs and HD
 * pictures are asked there as always. Nothing is made ahead while the card's memory runs short (eng_tex_limit), and a full cache
 * gives up only what no draw used for ENG_RES_MIN_LIFE frames; that goes to the kept ones.
 *
 * Contents are found again in one more place than the store of kept textures: an entry whose place in the game's memory holds
 * something else by now still has its picture until that place is drawn again, which may be never. eng_tl_take hands it over. */

static u64 s_ta_frame = 2ull << 20;                     /* PS3_TEX_AHEAD_FRAME_MB */
static uint64_t* s_ta_left;                             /* counter: not a texture that can be made ahead */

/* Once, by the title's port, before the game runs: 1 = on. */
int rsx_draw_engine_tex_ahead_start(void)
{
    if (s_ta_on >= 0) return s_ta_on;
    const char* e = getenv("PS3_TEX_AHEAD");
    const char* m = getenv("PS3_TEX_AHEAD_FRAME_MB");
    const int want = !(e && *e == '0');
    if (m && atol(m) > 0) s_ta_frame = (u64)atol(m) << 20;
    s_ta_on = want && eng_tp_on();                      /* (starts the converter's thread) */
    s_ta_left = pc_stat_slot("Textures", "left to the draw", "loaded textures that are not made ahead: in main memory, or volumes", PC_STAT_COUNT);
    pc_switch_add("PS3_TEX_AHEAD", "Textures", "textures are made while they load, not when they are first drawn", s_ta_on, NULL);
    if (want) fprintf(stderr, "[textures] made ahead (PS3_TEX_AHEAD): %s, %llu MB a frame in play\n",
                      s_ta_on ? "on" : "off, the converter does not run (PS3_PC_TEXPREP)", (unsigned long long)(s_ta_frame >> 20));
    return s_ta_on;
}

/* (any thread of the game) A texture's 11 words, as rsx_draw_engine_texprep_note takes them; its pixels are complete. loading: no world is
 * on screen, so its upload need not be spread. Returns the number to ask for, 0 = nothing to wait for. */
uint32_t rsx_draw_engine_tex_ahead(const uint32_t d[11], int loading)
{
    if (s_ta_on <= 0 || __atomic_load_n(&s_tp_pause, __ATOMIC_RELAXED)) return 0;
    const u32 fw = d[1], cube = (fw >> 2) & 1u, w = d[6] >> 16, h = d[6] & 0xFFFFu;
    if ((fw & 3u) != 1u || (((fw >> 4) & 0xFu) == 3u && !cube) || !w || !h || w > ENG_MAX_TEX_DIM || h > ENG_MAX_TEX_DIM) {
        pc_stat_add(s_ta_left, 1);
        return 0;
    }
    TP_ADD(0, 1);
    rsx_tp_lock();
    if (s_tp_rt - s_tp_rh >= TP_REQ_N) { rsx_tp_unlock(); TP_ADD(2, 1); return 0; }
    u32* r = s_tp_req[s_tp_rt % TP_REQ_N];
    r[0] = d[0]; r[1] = (fw >> 8) & 0xFFu; r[2] = w; r[3] = h; r[4] = fw >> 16; r[5] = d[8] & 0xFFFFFu; r[6] = cube;
    r[7] = d[4] & 0x1FFFFu; r[8] = loading != 0;
    const u32 number = ++s_tp_rt;
    rsx_tp_wake();
    rsx_tp_unlock();
    TP_ADD(1, 1);
    return number;
}

/* (any thread) 1 = everything up to this number is converted (uploaded: and in video memory), or will not be made ahead */
int rsx_draw_engine_tex_ahead_ready(uint32_t number, int uploaded)
{
    if (!number || s_ta_on <= 0 || __atomic_load_n(&s_tp_pause, __ATOMIC_RELAXED)) return 1;
    rsx_tp_lock();
    const int ready = (int32_t)(s_tp_done - number) >= 0 &&
                      (!uploaded || !s_tp_nrdy || (int32_t)(s_tp_rdy[0]->seq - number) > 0);   /* (the list is in the order of the numbers) */
    rsx_tp_unlock();
    return ready;
}

/* Room in the cache for a texture nobody has asked for yet: a free entry, or one long out of use. */
static int eng_ta_room(void)
{
    if (g.n_textures < eng_tex_cap()) return 1;
    return s_ta_on > 0 && g.textures[eng_tex_lru_victim()].ws_frame + ENG_RES_MIN_LIFE < g.frames;
}

/* Another entry's texture with these contents and e's shape into *e, if the game no longer has it at the other place: 1 = taken over, no
 * upload. self: e's own entry. evicted: e is a new entry in that place, whose old texture may be the very one; NULL: e's bytes changed.
 * Not between places the game rewrites all the time (the buffers of a video that loops): they would only pass it to and fro. */
static u64 s_tl_taken;
static int eng_tl_take(eng_texture* e, u64 content, u32 self, u32* evicted)
{
    if (s_ta_on <= 0 || s_tex_retry <= 0) return 0;     /* (an entry left without its texture is made again at its next bind) */
    if (!evicted && !s_prep_cur && g.frames - e->res_made < ENG_RES_MIN_LIFE) return 0;
    const u64 id = eng_res_mix(content, e->format, e->width, e->height, e->levels, e->pitch, e->remap, e->cubemap, e->depth);
    const u32 i = __atomic_load_n(&s_tl_at[(id >> 20) & (ENG_TL_N - 1u)], __ATOMIC_RELAXED) - 1u;       /* a hint: everything is compared */
    if (i >= g.n_textures) return 0;
    eng_texture* q = &g.textures[i];
    if (!q->handle || q->content_hash != content || q->format != e->format || q->width != e->width || q->height != e->height ||
        q->levels != e->levels || q->pitch != e->pitch || q->remap != e->remap || q->cubemap != e->cubemap || q->depth != e->depth ||
        q->span != e->span || q->icon_atlas || q->res_marked || (i == self && !(evicted && *evicted)) ||
        (!q->ahead && g.frames - q->res_made < ENG_RES_MIN_LIFE)) return 0;
    if (!q->hd && rsx_hdtex_on() && eng_hd_candidate(e)) return 0;                                      /* (as eng_res_take) */
    if (i != self) {
        int readable = 0;
        const u64 now = eng_texture_sparse_hash(q->location, q->offset, q->span, &readable);
        if (readable && now == q->sparse_hash && q->ws_frame + 3u * ENG_RES_MIN_LIFE > g.frames) return 0;  /* the game has it twice */
    }
    e->handle = q->handle; e->modded = q->modded; e->hd = q->hd; e->icon_atlas = 0; e->res_marked = 0;
    if (g.be->city_stale) g.be->city_stale(g.be->user, q->handle);
    q->handle = 0; q->ver = ++s_tex_ver; q->own = 0; q->wt_ok = 0; q->ahead = 0;
    q->last_hash_frame = g.frames - 60u;                /* (PS3RECOMP_ENG_TEX_RETRY: at once, should it be drawn after all) */
    eng_tex_account(q);
    if (i == self) *evicted = 0;
    s_tl_taken++;
    return 1;
}

static void eng_tp_drain(u64 budget, u32 most);
/* (the draw thread, after a frame is presented) */
static void eng_ta_frame(void)
{
    if (s_ta_on <= 0) return;
    const u64 part = __atomic_load_n(&s_tp_held, __ATOMIC_RELAXED) / 4u;
    eng_tp_drain(part > s_ta_frame ? part : s_ta_frame, TP_RDY_N);
}
