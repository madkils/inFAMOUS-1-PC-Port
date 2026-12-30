/* Which walking area is a point over? (001D7E50; characters, cars and spawners ask, some of them several times a frame)
 *
 * An area is a piece of floor out of flat faces. The nearest one below the point wins, else the nearest one above. The game asks the
 * box of every area of the city, and an area lies anywhere in memory. Here the boxes stand in one row in the order of the game's
 * list; one is read anew when its area was updated (001E08B8 says so), or when the list has another one at its place. So a question
 * costs a pass over a packed list, and only the areas around the point are looked at themselves.
 *
 * Declined, and the game's code does it: another thread asks or updates an area, 001E08B8 does not run here, more than kMost
 * places in the list, a point that is not finite. */
#include "game_functions.h"
#include "scene_nodes.h"

namespace game {
namespace {

/* The areas of the world: +0x208 their list (entries: +4 the area, or 0 while it is not loaded), +0x20C how many; the same list is
 * sorted by cells: +0x218 where each cell's part begins.
 * An area: a node; +0x104 {its search tree}, +0x130 the box around it in three directions 120 degrees apart (least, greatest), its form
 * (+0x14): +0x90 corners (16 bytes), +0x98 faces {first, behind the last: 16 bits each}, +0xA8 their corners (4 bytes each, a
 * number first), +0xCC not to be found without its cell, +0xE4 it has edges (its tree is one of the world, else of its own space) */
enum : uint32_t { kList = 0x208, kCells = 0x218, kTree = 0x104, kBox = 0x130 };

PC_INLINE uint32_t rawWord(Addr a) { uint32_t v; memcpy(&v, vm_base + a, 4); return v; }

struct Boxes {
    enum { kMost = 8192, kChanged = 64 };
    struct Box { Vec least, greatest; };
    Addr list;
    int32_t used;                                                /* rows from here on have never been asked for */
    bool updates, elsewhere, all;                                /* 001E08B8 runs here; .. on another thread, too; too many have changed */
    int32_t changes;
    Addr changed[kChanged];
    uint32_t entry[kMost], area[kMost];                          /* as the game has them (not turned round) */
    Box box[kMost];

    void read(int32_t i, uint32_t e, uint32_t a)
    {
        entry[i] = e; area[i] = a;
        const Addr at = __builtin_bswap32(a);
        if (a) box[i] = Box{loadVec(at + kBox), loadVec(at + kBox + 16)};
        else box[i].least = box[i].greatest = splat(__builtin_nanf(""));      /* nothing is in it */
    }
    /* the rows up to `end` are good for this list, but for what the list itself says */
    void refresh(Addr now, int32_t end)
    {
        if (UNLIKELY(now != list || all)) {
            list = now; used = 0; all = false; changes = 0;
        }
        for (; changes; changes--) {
            const uint32_t a = __builtin_bswap32(changed[changes - 1]);
            const __m128i wanted = _mm_set1_epi32((int)a);
            for (int32_t i = 0; i < used; i += 4) {
                int hit = _mm_movemask_ps(_mm_castsi128_ps(_mm_cmpeq_epi32(_mm_loadu_si128((const __m128i*)(area + i)), wanted)));
                for (; hit; hit &= hit - 1) { const int32_t k = i + __builtin_ctz(hit); if (k < used) read(k, entry[k], a); }
            }
        }
        for (; used < end; used++) {
            const uint32_t e = rawWord(list + 4 * (Addr)used);
            read(used, e, e ? rawWord(__builtin_bswap32(e) + 4) : 0);
        }
    }
} s_boxes;

/* ---- the face under or over a point --------------------------------------------------------------------------- */

/* 0036C3A8 a search tree out of planes: 16 bytes {normal x, y, distance, left, right (16 bits: a face with the top bit, else how
 * many places further)}. Whoever stands nearer to a plane than `reach` is looked for on both sides; the lesser face wins (001DFC50) */
int32_t treeFace(Addr node, Vec p, float reach, int depth, bool* good)
{
    for (int steps = 0; steps < 4096; steps++) {
        const float x = loadFloat(node) * first(p) + 0.0f, y = loadFloat(node + 4) * first(lane<1>(p)) + 0.0f;
        const float over = x + y - loadFloat(node + 8);
        const int32_t left = (int16_t)load16(node + 0xC), right = (int16_t)load16(node + 0xE);
        int32_t next;
        if (over > reach) next = right;
        else if (over < -reach) next = left;
        else {
            if (UNLIKELY(depth >= 48)) break;
            const int32_t a = left < 0 ? left : treeFace(node + 16 * (Addr)left, p, reach, depth + 1, good);
            const int32_t b = right < 0 ? right : treeFace(node + 16 * (Addr)right, p, reach, depth + 1, good);
            return a == -1 ? b : b == -1 || a <= b ? a : b;
        }
        if (next < 0) return next;
        node += 16 * (Addr)next;
    }
    *good = false;                                               /* (no tree is that deep) */
    return -1;
}

/* 001E1358 -> the face, or 0 */
Addr faceAt(Addr area, Addr form, Vec p, bool* good)
{
    if (!load32(form + 0xE4)) {
        const Mat4 back = inverse(loadVec(area + 0xB0), loadVec(area + 0xC0), loadVec(area + 0xD0), loadVec(area + 0xE0));
        p = transform(ready(back), back.pos, p);
        if (UNLIKELY(!finite(w0(p)))) { *good = false; return 0; }
    }
    const Addr tree = load32(load32(area + kTree));
    if (!tree) return 0;
    const int32_t face = treeFace(tree, p, loadFloat(0x007878E0), 0, good);
    return face == -1 ? 0 : load32(form + 0x98) + ((uint32_t)face << 1 & 0xFFFE);
}

/* 001E0F38 how high is the face at this place? (the first three of its corners that make a plane; none: the point's own height) */
float faceHeight(Addr area, Addr form, Addr face, Vec p)
{
    const int32_t begin = load16(face), end = load16(face + 2);
    const float z = first(lane<2>(p));
    if (end - begin < 3) return z;
    const Mat4 m = loadMat4(area + 0xB0);
    const Axes axes = ready(m);
    const Addr numbers = load32(form + 0xA8), corners = load32(form + 0x90);
    const auto corner = [&](int32_t k) { return transform(axes, m.pos, loadPoint(corners + 16u * load16(numbers + 4u * (uint32_t)k))); };
    const Vec a = corner(begin);
    Vec b = corner(begin + 1);
    for (int32_t k = begin + 2; k < end; k++) {
        const Vec c = corner(k);
        Vec normal;
        float distance;
        if (LIKELY(planeOf(a, b, c, &normal, &distance)))
            return mulAdd(1.0f, reciprocal(first(lane<2>(normal))) * (distance - dot3f(p, normal)) + 0.0f, z);
        b = c;
    }
    return z;
}

}   /* namespace */

/* an area gets a new box (001E08B8 begins; from the check, too, when the game's version of it runs) */
void walk_area_changed(const ppu_context* c, Addr area)
{
    Boxes& s = s_boxes;
    if (UNLIKELY(!mainThread(c))) { s.elsewhere = true; return; }
    s.updates = true;
    if (s.changes < Boxes::kChanged) s.changed[s.changes++] = area;
    else s.all = true;
}

/* 001D7E50 (the areas of the world, .., v2 the point, r7 its cell or -1: all) -> the area, or 0 */
bool walk_area_at(ppu_context* c)
{
    const Addr world = argInt(c, 3);
    const int32_t cell = (int32_t)argInt(c, 7);
    const Vec p = argVec(c, 2);
    Boxes& s = s_boxes;
    if (UNLIKELY(!mainThread(c) || !s.updates || s.elsewhere || !finite(w0(p)))) return false;
    const Addr list = load32(world + kList);
    int32_t begin = 0, count;
    if (cell == -1) count = (int32_t)load32(world + kList + 4);
    else {                                                       /* (001D36F0) */
        const Addr cells = load32(world + kCells) + 4 * (Addr)cell;
        begin = (int32_t)load32(cells);
        count = (int32_t)load32(cells + 4) - begin;
        if (count == 1) {
            const Addr e = load32(list + 4 * (Addr)begin);
            returnAddr(c, e ? load32(e + 4) : 0);
            return true;
        }
    }
    if (count <= 0) { returnAddr(c, 0); return true; }
    if (UNLIKELY(begin < 0 || begin > Boxes::kMost - count || count > Boxes::kMost)) return false;
    s.refresh(list, begin + count);

    const Vec slantY = _mm_setr_ps(0.5f, -0.5f, 1, 0);
    const Vec along = w1(mulAdd(_mm_setr_ps(0.866025388f, 0.866025388f, 0, 0), lane<0>(p), mul(slantY, lane<1>(p))));
    const float z = first(lane<2>(p)), far = loadFloat(0x0078EDC0 + 0x28);
    float below = -far, above = far;
    Addr under = 0, over = 0;
    for (int32_t i = begin; i < begin + count; i++) {
        const uint32_t e = rawWord(list + 4 * (Addr)i), a = e ? rawWord(__builtin_bswap32(e) + 4) : 0;
        if (UNLIKELY(e != s.entry[i] || a != s.area[i])) s.read(i, e, a);
        if (LIKELY(_mm_movemask_ps(_mm_and_ps(_mm_cmpge_ps(along, s.box[i].least), _mm_cmpge_ps(s.box[i].greatest, along))) != 15)) continue;
        const Addr area = __builtin_bswap32(a), form = load32(area + 0x14);
        if (cell == -1 && load8(form + 0xCC)) continue;
        bool good = true;
        const Addr face = faceAt(area, form, p, &good);
        if (UNLIKELY(!good)) return false;
        if (!face) continue;
        const float height = faceHeight(area, form, face, p);
        if (height > z) { if (above > height) { above = height; over = area; } }
        else if (height > below) { below = height; under = area; }
    }
    returnAddr(c, under ? under : over);
    return true;
}

}   /* namespace game */
