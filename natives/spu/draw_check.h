/* draw_check.h -- two results of the draw list job that are not the same bytes: do they draw the same? Asked only by the check in the
 * running game (PS3_PC_JOBS_VERIFY=220) and by tests/test_draw_check.c.
 *
 * WHY THEY CAN DIFFER. An object's matrix is sent when it is not the one the GPU has, and whether it is, is asked of the finished matrix, bit
 * by bit. Two objects in one place can have it from other numbers: one has its place in its own matrix, the other half of it in its
 * parent's. The PS3 cuts off and joins a product with its sum, the PC rounds each to nearest: so the two sums can end in the same last digit
 * on one side and not on the other. That side leaves the four rows out, and what depends on them; every command behind them stands
 * somewhere else, and byte by byte nothing fits any more. No draw hangs on it: the object is drawn in any case, with a matrix that
 * is right to the last digit. (The same with a box that just touches the one before it, in passes that wait for each other's pixels.)
 *
 * WHAT IS COMPARED. Both lists are read as the GPU reads them. At every draw the triangles, every register and every constant must be the
 * same, floats within the module's limits; so must the draws' order and number, the header's counts, and the objects' records with the
 * draws they name. Then only the commands' number may differ, and the blocks, the records and the header count as settled. Anything
 * else -- a draw too many or too few, a matrix of another object -- is WRONG. */
#ifndef NATIVES_SPU_DRAW_CHECK_H
#define NATIVES_SPU_DRAW_CHECK_H

enum { CHECK_ROWS = 512, CHECK_REGISTERS = 2048, CHECK_RECORD = 112 };
typedef struct {
    const wws_sides* sides;
    int side;
    uint32_t delta;                                         /* a block's address -> the GPU's */
    const wws_put* block;                                   /* the block that is read, and where in it */
    uint32_t at, blocks;
    uint32_t begin_ea;                                      /* where the draw's commands say "begin" */
    uint64_t triangles;                                     /* a number for its index ranges */
    int draws, rows, waits;
    uint32_t record;                                        /* the next record that nobody was drawn for yet */
    /* what the GPU has, as in memory, with the marks */
    uint8_t row[CHECK_ROWS][16], row_marks[CHECK_ROWS][16], has[CHECK_ROWS];
    uint8_t reg[CHECK_REGISTERS][4], reg_marks[CHECK_REGISTERS][4];
} check_list;

static int check_same(const wws_nmod* m, const uint8_t* a, const uint8_t* marks, const uint8_t* b, uint32_t size)
{
    wws_ndiff d = { 0 };
    return wws_njob_differ(m, a, b, size, marks, &d) == size;
}
/* The last PUT of `size` bytes at ea, or whose command to jump there is `jump`. */
static const wws_put* check_put(const check_list* l, uint32_t ea, uint32_t jump, uint32_t size)
{
    const wws_put* const p = l->sides->of[l->side].put;
    for (uint32_t k = l->sides->of[l->side].n; k--;)
        if (p[k].size == size && (jump ? ((p[k].ea + l->delta) | 0x20000000u) == jump : p[k].ea == ea)) return &p[k];
    return NULL;
}
static int check_block(check_list* l, uint32_t ea, uint32_t jump)
{
    wws_put* const p = (wws_put*)(uintptr_t)check_put(l, ea, jump, BLOCK);
    if (!p || ++l->blocks > l->sides->of[l->side].n) return 0;      /* not one of its blocks, or round in a circle */
    p->settled = 1;
    l->block = p;
    l->at = 0;
    return 1;
}
/* Up to the end of the next draw. 1: there is one; 0: the list's end; -1: not a list. */
static int check_draw(check_list* l)
{
    enum { CONSTANTS = 0x1EFC, BEGIN = 0x1808, INDICES = 0x1824, WAIT = 0x110, FORGET = 0x1FD8, RETURN = 0x20000 };
    for (;;) {
        if (l->at + 4 > BLOCK && !check_block(l, l->block->ea + BLOCK, 0)) return -1;
        const uint8_t* const p = l->block->bytes + l->at;
        const uint32_t v = be32(p), n = v >> 18 & 0x7FF, method = v & 0x1FFC;
        if (v == RETURN) return 0;
        if (v >> 29 == 1) { if (!check_block(l, 0, v)) return -1; continue; }
        if (v & 0xA0030003u || l->at + 4 + n * 4 > BLOCK) return -1;
        const uint8_t* const w = p + 4, *const marks = l->block->marks ? l->block->marks + l->at + 4 : NULL;
        const uint32_t here = l->block->ea + l->at;
        l->at += 4 + n * 4;
        if (!n) continue;                                   /* nothing: the rest of a block */
        switch (method) {
        case CONSTANTS: {
            const uint32_t first = be32(w), rows = (n - 1) / 4;
            if ((n - 1) % 4 || first >= CHECK_ROWS || rows > CHECK_ROWS - first) return -1;
            memcpy(l->row[first], w + 4, rows * 16);
            if (marks) memcpy(l->row_marks[first], marks + 4, rows * 16);
            memset(l->has + first, 1, rows);
            l->rows += (int)rows;
            break;
        }
        case BEGIN:
            if (!be32(w)) { l->draws++; return 1; }
            l->begin_ea = here;
            l->triangles = be32(w);
            break;
        case INDICES:
            for (uint32_t i = 0; i < n; i++) l->triangles = (l->triangles ^ be32(w + i * 4)) * 0x9E3779B97F4A7C15ull, l->triangles ^= l->triangles >> 29;
            break;
        case WAIT: l->waits++; break;
        case FORGET: break;
        default:
            for (uint32_t i = 0; i < n; i++) {
                const uint32_t to = (method >> 2) + (v & 0x40000000u ? 0 : i);
                if (to >= CHECK_REGISTERS) return -1;
                memcpy(l->reg[to], w + i * 4, 4);
                if (marks) memcpy(l->reg_marks[to], marks + i * 4, 4);
            }
        }
    }
}
/* Does the GPU have the same at this draw? */
static int check_state(const wws_nmod* m, const check_list* a, const check_list* b)
{
    if (a->triangles != b->triangles || memcmp(a->has, b->has, sizeof a->has)) return 0;
    for (uint32_t i = 0; i < CHECK_ROWS; i++)
        if (memcmp(a->row[i], b->row[i], 16) && !check_same(m, a->row[i], a->row_marks[i], b->row[i], 16)) return 0;
    for (uint32_t i = 0; i < CHECK_REGISTERS; i++)
        if (memcmp(a->reg[i], b->reg[i], 4) && !check_same(m, a->reg[i], a->reg_marks[i], b->reg[i], 4)) return 0;
    return 1;
}
/* The next record of a list, if there is one; and whether it is the current draw's. */
static wws_put* check_record(check_list* l, int* its)
{
    wws_put* const p = l->sides->of[l->side].put;
    while (l->record < l->sides->of[l->side].n && p[l->record].size != CHECK_RECORD) l->record++;
    if (l->record == l->sides->of[l->side].n) { *its = 0; return NULL; }
    *its = be32(p[l->record].bytes + 92) + 12 == l->begin_ea;      /* (begin_draw: "begin" is the fourth word) */
    return &p[l->record];
}
static int check_records(const wws_nmod* m, check_list* a, check_list* b)
{
    int of_a, of_b;
    wws_put *const p = check_record(a, &of_a), *const q = check_record(b, &of_b);
    if (!of_a && !of_b) return 1;
    if (!of_a || !of_b || p->ea != q->ea) return 0;
    if (!check_same(m, p->bytes, p->marks, q->bytes, 92) || !check_same(m, p->bytes + 96, p->marks ? p->marks + 96 : NULL, q->bytes + 96, 8)) return 0;
    p->settled = q->settled = 1;
    a->record++; b->record++;
    return 1;
}

/* wws_nmod.settle. result: where the header is; delta: the game's addresses -> the GPU's. */
static int check_lists(wws_sides* s, uint32_t result, uint32_t delta)
{
    static check_list two[2];                               /* (one job at a time is checked) */
    wws_put* head[2];
    for (int i = 0; i < 2; i++) {
        check_list* const l = &two[i];
        memset(l, 0, sizeof *l);
        l->sides = s; l->side = i; l->delta = delta;
        head[i] = (wws_put*)(uintptr_t)check_put(l, result, 0, HEADER);
        if (!head[i]) return 0;
        s->counts[0][i] = (int)be32(head[i]->bytes + 8);
    }
    const uint8_t *const p = head[0]->bytes, *const q = head[1]->bytes;
    int same = 1, got[2] = { 0, 0 };
    for (int i = 0; i < 2; i++) {                           /* no block: nothing to draw */
        const uint32_t first = be32(head[i]->bytes);
        if (first && !check_block(&two[i], first, 0)) return 0;
        got[i] = first != 0;
    }
    while (got[0] > 0 || got[1] > 0) {                      /* both to their ends, for the counts */
        for (int i = 0; i < 2; i++) if (got[i] > 0) got[i] = check_draw(&two[i]);
        if (!got[0] && !got[1]) break;
        same = same && got[0] > 0 && got[1] > 0 && check_state(s->m, &two[0], &two[1]) && check_records(s->m, &two[0], &two[1]);
    }
    for (int i = 0; i < 2; i++) {
        s->counts[1][i] = two[i].rows;
        s->counts[2][i] = two[i].waits;
    }
    /* the header: draws, programs, their bytes, triangles; the waits as many as there are */
    if (!same || got[0] || got[1] || memcmp(p + 8, q + 8, 16) || memcmp(p + 28, q + 28, 4) ||
        (int)be32(p + 24) != two[0].waits || (int)be32(q + 24) != two[1].waits) return 0;
    head[0]->settled = head[1]->settled = 1;
    return 1;
}
#endif
