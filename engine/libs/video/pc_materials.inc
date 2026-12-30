/* pc_materials.inc -- (PS3_PC_MATERIALS, on by default) fragment programs that come with their constants beside them
 * (ps3emu/pc_material.h: a block of rows where the PS3 has a patched copy of the program).
 *
 * Included by rsx_draw_engine.c before eng_fp_current. Draw thread only.
 *
 * A program of a block has a memo entry of its own for good: made when it is seen first, from the producer's copy of its code
 * (the same analysis every other program gets, eng_fp_current), found by the program's number and never given to another one.
 * What moves with a block is its place and the rows, taken when the block's serial number is another one than the last. So
 * "is it still the last draw's program?" reads one mark, one pointer and one number, whatever the program's size. */
#include "../../include/ps3emu/pc_material.h"
#include "../../include/ps3emu/pc_stats.h"

enum { PM_DRAWN, PM_COMPARED, PM_BYTES, PM_HASHED, PM_TAKEN, PM_ROWS, PM_COUNTS };
static u64 s_pm_nowhere[8];
static u64* s_pm_n[PM_COUNTS] = { s_pm_nowhere, s_pm_nowhere, s_pm_nowhere, s_pm_nowhere, s_pm_nowhere, s_pm_nowhere };
static struct {
    int on, check;
    eng_fp_memo** of;                     /* by the program's number */
    u32 room, made, odd;
    u64 draws, differ, unchecked;         /* check mode */
    u32 said;
} s_pm;

/* one thread writes these: no locked add */
static inline void eng_pm_count(int k, u64 n) { __atomic_store_n(s_pm_n[k], *s_pm_n[k] + n, __ATOMIC_RELAXED); }

static void eng_pm_init(void)
{
    static const char* const t[PM_COUNTS][2] = {
        { "draws with a block", "the draw's program came as a block: no look at its code" },
        { "programs compared", "fragment programs compared byte by byte with a kept copy" },
        { "program bytes compared", "of those (whole programs; the first difference ends one)" },
        { "programs hashed", "fragment programs not found by their place: copied, hashed, looked up by content" },
        { "blocks taken", "a changed block's rows taken over" },
        { "row bytes taken", "of those" } };
    for (int k = 0; k < PM_COUNTS; k++) s_pm_n[k] = pc_stat_slot(PC_MATERIAL_GROUP, t[k][0], t[k][1], PC_STAT_COUNT);
    const char* e = getenv("PS3_PC_MATERIALS");
    const int want = !e || !*e ? !PS3_TITLE_INF2 : (*e == '1' || *e == '2') && !e[1] ? *e - '0' : 0;
    s_pm.on = want && !s_guest_reader;    /* (a recording has no pointers of this run) */
    s_pm.check = want == 2;
    pc_stat_set(pc_stat_slot(PC_MATERIAL_GROUP, PC_MATERIAL_READY, "the renderer takes blocks for programs", PC_STAT_LEVEL), (u64)s_pm.on);
    if (want) fprintf(stderr, "[materials] renderer: blocks of constants are %s%s (PS3_PC_MATERIALS)\n", s_pm.on ? "understood" : "off: the memory is a recording's",
                      s_pm.check ? ", each draw's constants compared with the patched program" : "");
}

/* The program's entry; made here the first time. NULL: no memory, or not a program. */
static eng_fp_memo* eng_pm_entry(const pc_fragment_program* p)
{
    if (p->id < s_pm.room && s_pm.of[p->id]) return s_pm.of[p->id]->prep == p ? s_pm.of[p->id] : NULL;
    if (p->magic != PC_PROGRAM_MAGIC || p->id >= 65536u || !p->bytes || p->bytes > ENG_FP_MAX_BYTES) return NULL;
    if (p->id >= s_pm.room) {
        u32 room = s_pm.room ? s_pm.room : 512u;
        while (room <= p->id) room *= 2u;
        eng_fp_memo** of = (eng_fp_memo**)realloc(s_pm.of, room * sizeof *of);
        if (!of) return NULL;
        memset(of + s_pm.room, 0, (room - s_pm.room) * sizeof *of);
        s_pm.of = of; s_pm.room = room;
    }
    static rsx_fp_constant_block loaded;  /* 32 KB */
    const u8* uc = p->code;
    const u32 size = rsx_fp_program_size(uc, p->bytes);
    const int ok = size && rsx_fp_collect_constants_lean(uc, size, &loaded) >= 0;
    if (size != p->bytes || !ok || loaded.count != p->count) {
        if (s_pm.odd++ < 16u)
            fprintf(stderr, "[materials] program %u: %u bytes and %u rows of constants here, %u and %u where it was made\n", p->id, size,
                    ok ? loaded.count : 0u, p->bytes, p->count);
        if (!size || !ok) return NULL;
    }
    const u32 rows = loaded.count > p->count ? loaded.count : p->count;
    eng_fp_memo* m = (eng_fp_memo*)calloc(1, offsetof(eng_fp_memo, constants) + offsetof(rsx_fp_constant_block, values) + ((size_t)rows + 1u) * 16u);
    if (!m) return NULL;
    static const u8 all[RSX_DSP_NUM_TEXTURES] = { 1,1,1,1, 1,1,1,1, 1,1,1,1, 1,1,1,1 };
    m->size = size;
    m->structural = rsx_fp_structural_hash(uc, size, 1469598103934665603ull);
    m->constants_ok = 1;
    m->tex_mask = rsx_fp_texture_mask(uc, size);
    m->sampled_units = rsx_fp_texture_units(uc, size);
    m->gamma_cand = rsx_fp_texture_gamma_units(uc, size, all);
    m->expand_cand = rsx_fp_texture_expand_units(uc, size, all);
    m->bytes = (u8*)uc;                   /* read only: the entry is none of s_fp_memo's, which write theirs */
    m->constants.count = loaded.count;
    if (loaded.count) memcpy(m->constants.values, loaded.values, (size_t)loaded.count * 16u);
    m->prep = p;
    s_pm.of[p->id] = m;
    s_pm.made++;
    return m;
}

/* The block's rows are the entry's constants, its place the entry's */
static inline void eng_pm_take(eng_fp_memo* m, const pc_constant_block* b, u32 loc, u32 off)
{
    m->loc = loc; m->off = off;
    if (m->prep_serial == b->serial && m->fill) return;
    const u32 n = b->count < m->constants.count ? b->count : m->constants.count;
    for (u32 r = 0; r < n; r++)
        for (u32 c = 0; c < 4u; c++) m->constants.values[r][c] = rsx_fp_sanitize_constant_word(b->rows[r][c]);
    m->prep_serial = b->serial;
    m->fill = ++s_fp_fill_clock;
    eng_pm_count(PM_TAKEN, 1); eng_pm_count(PM_ROWS, (u64)n * 16u);
}

/* A block stands at the place 0x08E4 names (the caller saw the mark): its program's entry with its rows */
static const eng_fp_memo* eng_pm_current(u32 loc, u32 off, const u8* at)
{
    const pc_constant_block* b = pc_block_at(at);
    eng_fp_memo* m = b ? eng_pm_entry(b->program) : NULL;
    if (!m) {                             /* never expected: the draw has no program then */
        if (s_pm.odd++ < 16u) fprintf(stderr, "[materials] frame %u: the block at %08x (%u) is not whole\n", g.frames, off, loc);
        return NULL;
    }
    m->used = ++s_memo_clock;
    eng_pm_take(m, b, loc, off);
    eng_pm_count(PM_DRAWN, 1);
    return m;
}

/* Does the place still / now hold a block of entry m's program? Then its rows are taken (if they are others) and it is this draw's */
static int eng_pm_same(eng_fp_memo* m, u32 loc, u32 off)
{
    const u8* at = eng_guest_ptr(NULL, loc, off, PC_BLOCK_HEAD);
    const pc_constant_block* b = at ? pc_block_at(at) : NULL;
    if (!b || b->program != m->prep) return 0;
    eng_pm_take(m, b, loc, off);
    eng_pm_count(PM_DRAWN, 1);
    return 1;
}

/* Check mode, for each draw, before its constants go out (rows: what goes to the shader): behind the block stands the program
 * patched the PS3's way; its constants, taken out of it, have to be these, and its instructions the prepared program's */
static void eng_pm_check_draw(const eng_fp_memo* m, const u8* rows)
{
    if (!m || !m->prep) return;
    const u8* at = eng_guest_ptr(NULL, m->loc, m->off, PC_BLOCK_HEAD);
    const pc_constant_block* b = at ? pc_block_at(at) : NULL;
    const u8* program = b && b->full ? eng_guest_ptr(NULL, m->loc, m->off + b->full, m->size) : NULL;
    if (!program) { s_pm.unchecked++; return; }
    static rsx_fp_constant_block old;
    const u32 size = rsx_fp_program_size(program, ENG_FP_MAX_BYTES);
    const int ok = size && rsx_fp_collect_constants_lean(program, size, &old) >= 0;
    s_pm.draws++;
    const char* what = NULL;
    u32 row = 0;
    if (!ok || size != m->size || rsx_fp_structural_hash(program, size, 1469598103934665603ull) != m->structural) what = "the instructions";
    else if (old.count != m->constants.count) what = "the number of constants";
    else for (; row < old.count; row++) if (memcmp(old.values[row], rows + 16u * row, 16)) { what = "a constant"; break; }
    if (what) {
        s_pm.differ++;
        if (s_pm.said++ < 40u) {
            float o[4] = { 0 }, n[4] = { 0 };
            if (ok && row < old.count) { memcpy(o, old.values[row], 16); memcpy(n, rows + 16u * row, 16); }
            fprintf(stderr, "[materials-check] frame %u draw %u: %s of program %u (%016llx) differ: row %u, patched program %g %g %g %g, block %g %g %g %g\n",
                    g.frames, g.guest_draws, what, m->prep->id, (unsigned long long)m->structural, row, o[0], o[1], o[2], o[3], n[0], n[1], n[2], n[3]);
        }
    }
    static u32 last;
    if (g.frames - last >= 600u) {
        last = g.frames;
        fprintf(stderr, "[materials-check] frame %u: %llu draws compared, %llu differ, %llu without a patched program beside them; %u programs prepared, %u odd blocks\n",
                g.frames, (unsigned long long)s_pm.draws, (unsigned long long)s_pm.differ, (unsigned long long)s_pm.unchecked, s_pm.made, s_pm.odd);
    }
}
