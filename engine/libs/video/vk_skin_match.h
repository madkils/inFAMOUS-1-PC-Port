/* vk_skin_match.h -- (pc/skin) the palette a skinned piece was drawn with a frame ago, for its motion vectors, where the title
 * gives every draw a palette of its own (PCR_OP_MESH) and no name for whose it is. Plain C without Vulkan: tests/test_skin_match.c.
 *
 * The palettes of the last few frames still lie in the skinning buffer, so only their places are kept. Two people can wear the same
 * mesh: of the last frame's palettes of this mesh the one whose first bone is nearest is taken, if it is within the table's reach (same_reach.h; somebody
 * who appears, or is put elsewhere, has no frame before). The same mesh with the same first bone is one piece in several passes. */
#pragma once
#include <stdint.h>
#include <string.h>
#define SKM_MAX   2048u                /* pieces a frame */
#define SKM_HEADS 1024u
#define SKM_FAR   300.0f               /* units a frame, while nobody set a reach: 90 m/s at 30 frames */
typedef struct { uint64_t mesh, put; float at[3]; uint32_t pal, rows, next; } skm_ent;   /* put: the buffer's bytes written before it */
typedef struct { uint32_t n; uint16_t head[SKM_HEADS]; skm_ent e[SKM_MAX]; } skm_frame;
typedef struct { skm_frame f[2]; uint32_t now; float reach; } skm_tab;

static inline uint32_t skm_home(uint64_t mesh) { return (uint32_t)(mesh * 0x9E3779B97F4A7C15ull >> 54); }
static void skm_clear(skm_tab* t)
{
    for (int i = 0; i < 2; i++) { t->f[i].n = 0; memset(t->f[i].head, 0, sizeof t->f[i].head); }
}
/* another picture begins: what was drawn is the last frame's */
static void skm_next(skm_tab* t)
{
    t->now ^= 1u;
    t->f[t->now].n = 0; memset(t->f[t->now].head, 0, sizeof t->f[t->now].head);
}
/* The first row of the palette this piece had a frame ago, ~0 = none; and the piece is noted. pal: 3 rows of 4 floats a bone,
 * in the world; at_row: where it was put; put: the bytes written so far, ring: how many of them the buffer keeps */
static uint32_t skm_find(skm_tab* t, uint64_t mesh, const float* pal, uint32_t rows, uint32_t at_row, uint64_t put, uint64_t ring)
{
    const float at[3] = { pal[3], pal[7], pal[11] };
    const uint32_t h = skm_home(mesh);
    const skm_frame* const l = &t->f[t->now ^ 1u];
    uint32_t best = ~0u;
    float d = t->reach > 0.0f ? t->reach * t->reach : SKM_FAR * SKM_FAR;
    for (uint32_t i = l->head[h]; i; i = l->e[i - 1u].next) {
        const skm_ent* const e = &l->e[i - 1u];
        if (e->mesh != mesh || e->rows != rows || put - e->put > ring) continue;
        const float x = e->at[0] - at[0], y = e->at[1] - at[1], z = e->at[2] - at[2], q = x * x + y * y + z * z;
        if (q < d) { d = q; best = e->pal; }                  /* (never with a NaN) */
    }
    skm_frame* const f = &t->f[t->now];
    for (uint32_t i = f->head[h]; i; i = f->e[i - 1u].next)
        if (f->e[i - 1u].mesh == mesh && !memcmp(f->e[i - 1u].at, at, sizeof at)) return best;
    if (f->n < SKM_MAX) {
        skm_ent* const e = &f->e[f->n++];
        *e = (skm_ent){ .mesh = mesh, .put = put, .at = { at[0], at[1], at[2] }, .pal = at_row, .rows = rows, .next = f->head[h] };
        f->head[h] = (uint16_t)f->n;
    }
    return best;
}
/* One matrix that moves nothing: a mesh without bones */
static inline int skm_still(const float* pal, uint32_t rows)
{
    static const float still[12] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0 };
    return rows == 3u && !memcmp(pal, still, sizeof still);
}
/* what a piece's places are relative to: a corner of a coarse grid, so that a character's pieces mostly share it (its constants) */
static inline void skm_origin(const float* pal, float org[3])
{
    for (int i = 0; i < 3; i++) {
        const float v = pal[4 * i + 3];
        org[i] = v > -1e7f && v < 1e7f ? (float)((int32_t)(v * (1.0f / 512.0f)) * 512) : 0.0f;
    }
}
/* The rows of four words a draw has in the skinning buffer (vk_skin_inst_hlsl.h, vk_skin_motion.h's vertex shader); -> how many words. pal:
 * the palette it is drawn with, vtx: its vertices; own (at row `at`): the matrices that say where it is, `was`: those of a frame ago (~0: none,
 * then only the draw's row). at == pal: one row serves both. Else the vectors' rows stand behind the draw's, *mrow = 1. org: skm_origin(own) */
#define SKM_ROW_MAX 20u
static inline uint32_t skm_rows(uint32_t row[SKM_ROW_MAX], uint32_t pal, uint32_t vtx, uint32_t at, uint32_t was, const float* own, float org[3], uint32_t* mrow)
{
    const float one = 1.0f;
    row[0] = pal; row[1] = vtx; row[2] = row[3] = 0u;
    *mrow = 0u;
    if (was == ~0u) return 4u;
    uint32_t* const r = row + (at == pal ? 0u : 4u);
    *mrow = at == pal ? 0u : 1u;
    skm_origin(own, org);
    r[0] = at; r[1] = vtx; r[2] = r[3] = 0u;
    memcpy(&r[4], org, 12); memcpy(&r[7], &one, 4);
    r[8] = r[9] = was; memcpy(&r[10], &one, 4); r[11] = 0u;
    memcpy(&r[12], org, 12); r[15] = 0u;
    return at == pal ? 16u : 20u;
}
