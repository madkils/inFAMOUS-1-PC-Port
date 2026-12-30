/* pc_program_places.inc -- (PS3_PC_PROGRAM_PLACES, on by default) fragment programs that stay where they are.
 *
 * Included by rsx_draw_engine.c after pc_materials.inc, before eng_fp_current. Draw thread only.
 *
 * A material's program without constants of its own lies in the loaded data and is never written again, but nobody told the
 * renderer: at every draw that named it, its bytes were compared with a kept copy (76 to 138 KB of cold memory a picture), and with
 * more places in use than the eight of the memo they were copied, hashed and looked up by content instead (150 to 240 times a
 * picture). Both to learn that nothing had changed.
 *
 * Here a place that held the same program in three pictures gets that program's entry for good, as a program of a block has one
 * (pc_materials.inc): one for each content, never changed, never freed, so whoever kept a pointer to it may go on using it. When
 * the place has been quiet for a while its pages are watched (rsx_wtrack.h: the first write to one is noticed), and from then on
 * "is it still the same program?" reads one or two numbers and none of its bytes. A place that cannot be watched, or was written
 * near, is compared as before; the longer it takes to stay quiet, the longer it waits for the next try. A place whose bytes are
 * others loses its entry and goes the old way until it stands still again. */

enum { PP_PLACES = 2048, PP_KINDS = 4096, PP_MOST = 2048, PP_STAYS = 3, PP_IN_USE = 8 };
typedef struct {
    u64 key;                              /* location, offset and a mark; 0: nobody's */
    u64 content;                          /* of the program seen here last */
    const eng_fp_memo* m;                 /* its entry, once it has stayed */
    const u8* at;                         /* where it lies, by the map numbered xlate */
    rsx_wt_seen w;                        /* is it still that program? (rsx_wtrack.h) */
    u32 xlate, size, seen;                /* seen: the picture of the last look */
    u32 same;                             /* pictures with this content */
} pp_place;
enum { PP_LEFT, PP_LOOKED, PP_LOOKED_BYTES, PP_LOST, PP_ENTRIES, PP_COUNTS };
static u64* s_pp_n[PP_COUNTS];
static struct {
    int on, check;                        /* on: -1 until eng_fp_current asked for the first time */
    pp_place* place;                      /* PP_PLACES, two for each value of the hash */
    eng_fp_memo** kind;                   /* PP_KINDS: the entries by content */
    u32 kinds, full;
    u64 checked, differ;                  /* check mode */
} s_pp = { -1, 0, NULL, NULL, 0, 0, 0, 0 };

static inline void pp_count(int k, u64 n) { __atomic_store_n(s_pp_n[k], *s_pp_n[k] + n, __ATOMIC_RELAXED); }

static void pp_init(void)
{
    static const char* const t[PP_COUNTS][2] = {
        { "programs not touched", "their pages were not written since the last look: no byte read" },
        { "programs looked at", "at their place, compared with their entry: not watched yet, or something was written near them" },
        { "bytes looked at", "of those" },
        { "programs gone", "another program lies at the place now" },
        { "programs that stay", "with an entry of their own (as it stands)" } };
    const char* e = getenv("PS3_PC_PROGRAM_PLACES");
    const int want = !e || !*e ? !PS3_TITLE_INF2 : (*e == '1' || *e == '2') && !e[1] ? *e - '0' : 0;
    s_pp.on = want && !s_guest_reader && !s_fp_kpatch;      /* (a recording has no memory to watch) */
    s_pp.check = want == 2;
    for (int k = 0; k < PP_COUNTS; k++) s_pp_n[k] = pc_stat_slot(PC_MATERIAL_GROUP, t[k][0], t[k][1], k == PP_ENTRIES ? PC_STAT_LEVEL : PC_STAT_COUNT);
    if (s_pp.on) {
        s_pp.place = (pp_place*)calloc(PP_PLACES, sizeof *s_pp.place);
        s_pp.kind = (eng_fp_memo**)calloc(PP_KINDS, sizeof *s_pp.kind);
        if (!s_pp.place || !s_pp.kind) s_pp.on = 0;
    }
    if (want) fprintf(stderr, "[materials] programs that stay at their place %s (PS3_PC_PROGRAM_PLACES)%s\n",
                      s_pp.on ? "are watched and not compared" : "are compared at every draw", s_pp.on && s_pp.check ? ", each look checked" : "");
}

static inline u64 pp_key(u32 loc, u32 off) { return (u64)(loc | 0x80000000u) << 32 | off; }
static inline pp_place* pp_row(u64 key) { return &s_pp.place[(key * 0x9E3779B97F4A7C15ull >> 53) & (PP_PLACES - 2u)]; }

static inline void pp_unwatch(pp_place* p) { p->w.stamp = 0; p->w.sum = 0; p->w.since = g.frames; }      /* (how long it waits stays) */
static inline eng_fp_memo* pp_hit(pp_place* p, u32 loc, u32 off)
{
    eng_fp_memo* const m = (eng_fp_memo*)p->m;
    p->seen = g.frames;
    m->loc = loc; m->off = off;           /* one entry for all places with this content: it is this draw's */
    m->used = ++s_memo_clock;
    return m;
}
/* Check mode: is a program called untouched really the same? */
static __attribute__((noinline)) int pp_untouched_check(const pp_place* p)
{
    const int same = !memcmp(p->m->bytes, p->at, p->m->size);
    s_pp.checked++;
    if (same) { rsx_wt_note_verified(); return 1; }
    s_pp.differ++;
    rsx_wt_report_miss("fragment program", p->at, p->m->size);
    return 0;
}

/* The entry of the program at a place, if it is one that stays there and it is still the same; else NULL */
static const eng_fp_memo* pp_take(u32 loc, u32 off)
{
    if (s_pp.on <= 0) return NULL;
    const u64 key = pp_key(loc, off);
    pp_place* p = pp_row(key);
    if (p->key != key) { p++; if (p->key != key) return NULL; }
    if (!p->m) return NULL;
    const u32 size = p->m->size, map = __atomic_load_n(&g_gcm_xlate_gen, __ATOMIC_ACQUIRE);
    if (__builtin_expect(p->xlate != map, 0)) {             /* the map of the memory changed: perhaps it means another place */
        const u8* at = eng_guest_ptr(NULL, loc, off, size);
        if (!at) { p->m = NULL; p->same = 0; return NULL; }
        if (at != p->at) { p->at = at; pp_unwatch(p); }
        p->xlate = map;
    }
    const int same = rsx_wt_same(&p->w, p->at, p->m->bytes, size);
    if (same == 2 && (__builtin_expect(!s_pp.check, 1) || pp_untouched_check(p))) { pp_count(PP_LEFT, 1); return pp_hit(p, loc, off); }
    pp_count(PP_LOOKED, 1); pp_count(PP_LOOKED_BYTES, size);
    if (same == 1) return pp_hit(p, loc, off);
    pp_count(PP_LOST, 1);
    p->m = NULL; p->same = 0; p->content = 0;
    pp_unwatch(p);
    return NULL;
}

/* The entry for the content of m (an entry of the memo); made here the first time. NULL: no room */
static const eng_fp_memo* pp_entry(const eng_fp_memo* m)
{
    u32 k = (u32)(m->content >> 40) & (PP_KINDS - 1u);
    for (; s_pp.kind[k]; k = (k + 1u) & (PP_KINDS - 1u)) {
        const eng_fp_memo* o = s_pp.kind[k];
        if (o->content == m->content && o->size == m->size && !memcmp(o->bytes, m->bytes, m->size)) return o;
    }
    if (s_pp.kinds >= PP_MOST) {
        if (!s_pp.full++) fprintf(stderr, "[materials] frame %u: %u programs have an entry of their own, no room for more: others are compared as before\n", g.frames, s_pp.kinds);
        return NULL;
    }
    const size_t head = offsetof(eng_fp_memo, constants) + offsetof(rsx_fp_constant_block, values) + (size_t)m->constants.count * 16u;
    eng_fp_memo* n = (eng_fp_memo*)calloc(1, head + 16u);
    u8* bytes = (u8*)malloc(m->size);
    u16* blk = m->kp_ok && m->kp_n ? (u16*)malloc(m->kp_n * sizeof *blk) : NULL;
    if (!n || !bytes || (m->kp_ok && m->kp_n && !blk)) { free(n); free(bytes); free(blk); return NULL; }
    memcpy(n, m, head);
    memcpy(bytes, m->bytes, m->size);
    if (blk) memcpy(blk, m->kp_blk, m->kp_n * sizeof *blk);
    n->bytes = bytes; n->bcap = m->size; n->kp_blk = blk;
    n->fill = ++s_fp_fill_clock;
    n->stays = 1;
    s_pp.kind[k] = n;
    pc_stat_set(s_pp_n[PP_ENTRIES], ++s_pp.kinds);
    return n;
}

/* The program at a place went the old way: m is the memo's entry for it. Has it been here for some pictures? */
static void pp_note(u32 loc, u32 off, eng_fp_memo* m)
{
    if (s_pp.on <= 0 || m->stays || m->prep || !m->structural) return;
    if (!m->content) m->content = eng_khash(m->bytes, m->size, 0x6A09E667F3BCC909ull) | 1u;
    const u64 key = pp_key(loc, off);
    pp_place* p = pp_row(key);
    if (p->key != key && (p[1].key == key || (p->key && (!p[1].key || p[1].seen < p->seen)))) p++;
    if (p->key != key || p->content != m->content || p->size != m->size) {
        if (p->key != key) {
            if (p->m && g.frames - p->seen < PP_IN_USE) return;     /* both places of the row are in use */
            p->key = key; p->w.calm = 0;
        }
        p->content = m->content; p->size = m->size;
        p->m = NULL; p->same = 1; p->seen = g.frames;
        pp_unwatch(p);
        return;
    }
    if (p->m || p->seen == g.frames) return;
    p->seen = g.frames;
    if (++p->same < PP_STAYS) return;
    p->xlate = __atomic_load_n(&g_gcm_xlate_gen, __ATOMIC_ACQUIRE);
    p->at = eng_guest_ptr(NULL, loc, off, m->size);
    p->m = p->at ? pp_entry(m) : NULL;                      /* (its bytes are looked at again before it is used) */
    pp_unwatch(p);
    if (!p->m) p->same = 0;
}

/* Two programs with the same instructions, whatever their constants: all that the renderer works out from a program but the
 * constants is the same (the hash is over the instructions and both counts) */
static inline int pp_same_kind(const eng_fp_memo* a, const eng_fp_memo* b)
{
    return a == b || (a->structural && a->structural == b->structural && a->size == b->size && a->constants.count == b->constants.count &&
                      a->constants_ok == b->constants_ok && a->tex_mask == b->tex_mask && a->sampled_units == b->sampled_units &&
                      a->gamma_cand == b->gamma_cand && a->expand_cand == b->expand_cand);
}

/* PS3_PC_PROGRAM_PLACES=2: once in 600 pictures */
static void pp_report(void)
{
    static u32 last;
    if (!s_pp.check || s_pp.on <= 0 || g.frames - last < 600u) return;
    last = g.frames;
    fprintf(stderr, "[materials-check] frame %u: %llu programs called untouched were compared, %llu differ; %u entries\n",
            g.frames, (unsigned long long)s_pp.checked, (unsigned long long)s_pp.differ, s_pp.kinds);
}
