/* What hides behind walls: the space a view sees, cut by planes that stand in a tree.
 *
 * Every frame each view makes two trees of planes. In both a plane has what lies behind it (0 = nothing more: hidden, or inside
 * something solid) and what lies before it (0 = open):
 *  - what is seen (view + 0x800): the view's own four planes, then the shadow of each big thing that hides others (a house, a
 *    wall): the faces that look at the eye, and a plane through the eye and each edge of its outline. characters.cpp asks it
 *    whether a box or a sphere is seen; what is not seen is not drawn.
 *  - what is solid near the eye (view + 0x82C): the faces of such things as they are. Sound goes round it.
 *
 * A thing is put in by carrying its polygons down the tree: at each plane they go to the side they are on, one that lies on
 * both is cut in two, and where they come to an open place, their planes are what divides it from then on.
 * The game carries a list of pointers to polygons with pointers to points, makes two new lists at every plane and works out
 * each corner's side again for each polygon it belongs to. Nearly always the whole thing is on one side. Here a thing is a
 * small block of points side by side with its polygons as numbers into it: one pass over the points, eight at once, says
 * where it goes, and only what a plane really cuts is divided. The tree comes out the same, to the bit.
 *
 * Declined (nothing written, the game's own code runs): numbers that are none, shapes beyond the limits below. */
#include "game_functions.h"
#include "scene_nodes.h"
#include "seen_space.h"
#include "stream_boxes.h"

namespace game {
namespace {

enum {
    kPoints = 128,                                               /* corners of one piece of a thing (a house: 16) */
    kFaces = 64,                                                 /* polygons of a thing (the game has room for 32 faces, 32 edges) */
    kSides = 30,                                                 /* corners of a polygon */
    kPieces = 48,                                                /* pieces of it that wait for their turn, and two at work */
    kPlanes = 1024,                                              /* planes one thing brings; the trees hold 508 and 1024 */
};
static const Addr kWay = 0x00787634;                             /* 1: a thing's planes are put in order first; 2: at each open place; else never */
static const Addr kMostSeen = 0x0078A888, kMostSolid = 0x00786338;       /* planes in a tree */
enum : uint32_t { kViewEye = 0x9B0, kViewAhead = 0x990 };

struct Polygon { uint8_t plane, corners, corner[kSides]; };
struct Piece {
    int points, polygons;
    float x[kPoints + 8], y[kPoints + 8], z[kPoints + 8];
    Polygon polygon[kFaces];
};
/* planes for an open place: behind each other; `at` is the word that will lead to them */
struct Chain { Addr at; uint16_t first, planes; };

/* one thing on its way down a tree; used by the main thread only */
struct Thing {
    int planes;
    alignas(16) float plane[kFaces][4];
    uint8_t rank[kFaces];                                        /* 1 an edge of the outline, 2 a face: edges come first */
    int unused, waiting, chains, used, room;
    uint8_t free[kPieces];
    struct { Addr at; uint8_t piece; } wait[kPieces];
    Chain chain[kPlanes];
    uint8_t planeOfChain[kPlanes];
    Piece piece[kPieces];
};
static Thing s_thing;

enum Outcome { kFits, kFull, kUnknown };

/* a plane is behind another where the distance is below zero; the game's vector unit takes what is no ordinary number for zero */
static const float kBehind = -1.17549435e-38f;

/* the distances of all points from a plane -> bit 0: one is behind it, bit 1: one is not */
PC_INLINE uint32_t sidesOf(const Piece& p, Vec plane, float* distance)
{
    uint32_t behind = 0, before = 0;
#if defined(__AVX__)
    const __m256 px = _mm256_set1_ps(first(plane)), py = _mm256_set1_ps(first(lane<1>(plane))), pz = _mm256_set1_ps(first(lane<2>(plane)));
    const __m256 pw = _mm256_set1_ps(first(lane<3>(plane))), limit = _mm256_set1_ps(kBehind);
    for (int i = 0; i < p.points; i += 8) {
        const __m256 xy = _mm256_add_ps(_mm256_mul_ps(px, _mm256_loadu_ps(p.x + i)), _mm256_mul_ps(py, _mm256_loadu_ps(p.y + i)));
        const __m256 d = _mm256_sub_ps(_mm256_add_ps(xy, _mm256_mul_ps(pz, _mm256_loadu_ps(p.z + i))), pw);
        _mm256_storeu_ps(distance + i, d);
        const uint32_t there = p.points - i >= 8 ? 0xFFu : (1u << (p.points - i)) - 1;
        const uint32_t m = (uint32_t)_mm256_movemask_ps(_mm256_cmp_ps(d, limit, _CMP_LE_OQ));
        behind |= m & there;
        before |= ~m & there;
    }
#else
    const Vec px = lane<0>(plane), py = lane<1>(plane), pz = lane<2>(plane), pw = lane<3>(plane), limit = splat(kBehind);
    for (int i = 0; i < p.points; i += 4) {
        const Vec xy = add(_mm_mul_ps(px, _mm_loadu_ps(p.x + i)), _mm_mul_ps(py, _mm_loadu_ps(p.y + i)));
        const Vec d = sub(add(xy, _mm_mul_ps(pz, _mm_loadu_ps(p.z + i))), pw);
        _mm_storeu_ps(distance + i, d);
        const uint32_t there = p.points - i >= 4 ? 0xFu : (1u << (p.points - i)) - 1;
        const uint32_t m = (uint32_t)_mm_movemask_ps(_mm_cmple_ps(d, limit));
        behind |= m & there;
        before |= ~m & there;
    }
#endif
    return (behind ? 1u : 0u) | (before ? 2u : 0u);
}

/* one side of a cut under construction: the piece, and which number the points of the old one have in it */
struct Side {
    Piece* piece;                                                /* 0: nobody asks for this side */
    bool points;                                                 /* false: only the planes of its polygons are wanted */
    bool fits;
    uint8_t number[kPoints];
    void begin(Piece* p, bool withPoints)
    {
        piece = p; points = withPoints; fits = true;
        if (p) p->points = p->polygons = 0;
        if (withPoints) memset(number, 0xFF, sizeof number);
    }
    uint8_t add(float x, float y, float z)
    {
        const int n = piece->points;
        if (UNLIKELY(n == kPoints)) { fits = false; return 0; }
        piece->x[n] = x; piece->y[n] = y; piece->z[n] = z;
        piece->points = n + 1;
        return (uint8_t)n;
    }
    uint8_t take(const Piece& from, uint8_t k)
    {
        if (number[k] == 0xFF) number[k] = add(from.x[k], from.y[k], from.z[k]);
        return number[k];
    }
    Polygon* polygon(uint8_t plane)
    {
        Polygon* const g = &piece->polygon[piece->polygons++];
        g->plane = plane;
        g->corners = 0;
        return g;
    }
};

/* Where the edge from a point to the next one goes through the plane */
struct Point { float x, y, z; };
PC_INLINE Point crossing(const Piece& p, const float* distance, uint8_t from, uint8_t to)
{
    const float t = reciprocal(distance[from] - distance[to]) * distance[from];
    return Point{mulAdd(t, p.x[to] - p.x[from], p.x[from]), mulAdd(t, p.y[to] - p.y[from], p.y[from]), mulAdd(t, p.z[to] - p.z[from], p.z[from])};
}

/* A piece that lies on both sides of a plane becomes two. A cut polygon's corners stand in the order the game gives them: the
 * next cut goes along the same edges in the same direction then. */
bool cut(const Piece& p, const float* distance, Side& before, Side& behind)
{
    for (int f = 0; f < p.polygons; f++) {
        const Polygon& g = p.polygon[f];
        const int n = g.corners;
        int comes = -1, goes = -1;                               /* the first corner before the plane, the first behind it */
        bool was = distance[g.corner[n - 1]] <= kBehind;
        for (int i = 0; i < n; i++) {
            const bool is = distance[g.corner[i]] <= kBehind;
            if (was != is) (is ? goes : comes) = i;
            was = is;
        }
        if (comes < 0) {                                         /* all on one side */
            Side& s = was ? behind : before;
            if (!s.piece) continue;
            Polygon* const to = s.polygon(g.plane);
            if (!s.points) continue;
            to->corners = (uint8_t)n;
            for (int i = 0; i < n; i++) to->corner[i] = s.take(p, g.corner[i]);
            continue;
        }
        const Point in = crossing(p, distance, g.corner[(comes + n - 1) % n], g.corner[comes]);
        const Point out = crossing(p, distance, g.corner[(goes + n - 1) % n], g.corner[goes]);
        for (int side = 0; side < 2; side++) {
            Side* const s = side ? &behind : &before;
            if (!s->piece) continue;
            Polygon* const to = s->polygon(g.plane);
            if (!s->points) continue;
            const bool front = !side;
            const int own = front ? comes : goes, other = front ? goes : comes;      /* this side's corners go from own up to other */
            const uint8_t a = s->add(in.x, in.y, in.z), b = s->add(out.x, out.y, out.z);
            int k = 0;
            if ((own < other ? other - own : n - own + other) + 2 > kSides) return false;
            if (own < other) {
                for (int i = own; i < other; i++) to->corner[k++] = s->take(p, g.corner[i]);
                to->corner[k++] = front ? b : a;
                to->corner[k++] = front ? a : b;
            } else {
                for (int i = 0; i < other; i++) to->corner[k++] = s->take(p, g.corner[i]);
                to->corner[k++] = front ? b : a;
                to->corner[k++] = front ? a : b;
                for (int i = own; i < n; i++) to->corner[k++] = s->take(p, g.corner[i]);
            }
            to->corners = (uint8_t)k;
        }
    }
    return before.fits && behind.fits;
}

/* The order in which the planes of an open place come: edges of the outline before faces; the one that looks most away from
 * `ahead` first, then always the one that is least like any of those before it, so that the first few tell the most.
 * (336CC8 and 45368 compare each with all before it every time; here each keeps the most it was like one so far.) */
void putInOrder(const Thing& t, uint8_t* plane, int n, Vec ahead)
{
    if (n <= 1) return;
    alignas(16) float x[kFaces + 4], y[kFaces + 4], z[kFaces + 4], like[kFaces + 4];
    for (int i = 0; i < n; i++) { const float* const p = t.plane[plane[i]]; x[i] = p[0]; y[i] = p[1]; z[i] = p[2]; }
    const auto compare = [&](int from, Vec with, bool fresh) {
        const Vec wx = lane<0>(with), wy = lane<1>(with), wz = lane<2>(with);
        for (int i = from & ~3; i < n; i += 4) {
            const Vec d = add(add(mul(_mm_load_ps(x + i), wx), mul(_mm_load_ps(y + i), wy)), mul(_mm_load_ps(z + i), wz));
            _mm_store_ps(like + i, fresh ? d : _mm_max_ps(d, _mm_load_ps(like + i)));
        }
    };
    for (int i = n; i & 3; i++) x[i] = y[i] = z[i] = 0;
    compare(0, ahead, true);
    for (int k = 0; k < n - 1; k++) {
        int best = k;
        for (int i = k + 1; i < n; i++) {
            const int a = t.rank[plane[i]], b = t.rank[plane[best]];
            if (a < b || (a == b && like[i] < like[best])) best = i;
        }
        const auto swap = [&](float* v) { const float f = v[k]; v[k] = v[best]; v[best] = f; };
        const uint8_t chosen = plane[best];
        plane[best] = plane[k];
        plane[k] = chosen;
        swap(x); swap(y); swap(z); swap(like);
        compare(k + 1, _mm_load_ps(t.plane[chosen]), k == 0);
    }
}

/* the polygons that came to an open place */
PC_INLINE bool open(Thing& t, Addr at, const Piece& p, const Vec* ahead)
{
    if (t.used + p.polygons > t.room) return false;
    Chain& c = t.chain[t.chains++];
    c.at = at;
    c.first = (uint16_t)t.used;
    c.planes = (uint16_t)p.polygons;
    for (int i = 0; i < p.polygons; i++) t.planeOfChain[t.used++] = p.polygon[i].plane;
    if (ahead) putInOrder(t, t.planeOfChain + c.first, p.polygons, *ahead);
    return true;
}

/* piece 0 goes down the tree. What is behind a plane goes first, then what is before it: so the game numbers the planes. */
Outcome carry(Thing& t, Addr tree, const Vec* ahead)
{
    alignas(32) float distance[kPoints + 8];
    Side before, behind;
    if (!t.piece[0].polygons) return kFits;
    Addr at = load32(tree + 4);
    if (!at) return open(t, tree + 4, t.piece[0], ahead) ? kFits : kFull;
    t.unused = 0;
    for (int k = kPieces; --k > 0;) t.free[t.unused++] = (uint8_t)k;
    t.waiting = 0;
    for (int now = 0;;) {
        const Vec plane = loadVec(at);
        const Addr back = load32(at + 0x10), front = load32(at + 0x14);
        const uint32_t sides = sidesOf(t.piece[now], plane, distance);
        if (sides == 1) {
            if (back) { at = back; continue; }
        } else if (sides == 2) {
            if (front) { at = front; continue; }
            if (!open(t, at + 0x14, t.piece[now], ahead)) return kFull;
        } else {
            if (t.unused < 2) return kUnknown;
            const int f = t.free[--t.unused], b = t.free[--t.unused];
            before.begin(&t.piece[f], front != 0);
            behind.begin(back ? &t.piece[b] : 0, back != 0);
            if (!cut(t.piece[now], distance, before, behind)) return kUnknown;
            t.free[t.unused++] = (uint8_t)now;
            const bool some = t.piece[f].polygons != 0;
            if (back && t.piece[b].polygons) {
                if (some) { t.wait[t.waiting].at = at; t.wait[t.waiting++].piece = (uint8_t)f; }
                else t.free[t.unused++] = (uint8_t)f;
                now = b;
                at = back;
                continue;
            }
            t.free[t.unused++] = (uint8_t)b;
            now = f;
            if (some && front) { at = front; continue; }
            if (some && !open(t, at + 0x14, t.piece[now], ahead)) return kFull;
        }
        /* this one is where it belongs: the next that waits */
        for (;;) {
            t.free[t.unused++] = (uint8_t)now;
            if (!t.waiting) return kFits;
            t.waiting--;
            now = t.wait[t.waiting].piece;
            at = load32(t.wait[t.waiting].at + 0x14);
            if (at) break;
            if (!open(t, t.wait[t.waiting].at + 0x14, t.piece[now], ahead)) return kFull;
        }
    }
}

/* the thing: corners and faces out of its record, as it stands in the world. outline: only faces that look at the eye, and the
 * planes through the eye along the outline. false = not for this code */
bool shape(Thing& t, Addr owner, uint32_t index, Addr view, bool outline)
{
    const Addr record = load32(load32(owner) + 0x58) + index * 64;
    const Addr corners = load32(record + 0x24), faces = load32(record + 0x34);
    const int32_t cornerCount = (int32_t)load32(record + 0x28), faceCount = (int32_t)load32(record + 0x38);
    if (cornerCount < 0 || cornerCount > kPoints / 2 || faceCount < 0 || faceCount > kFaces / 2) return false;
    const Mat4 m = loadMat4(load32(load32(owner + 4) + 0xF8) + (load32(record + 0x20) + 1) * 64);
    const Axes axes = ready(m);
    const Vec eye = loadVec(view + kViewEye);
    Piece& p = t.piece[0];
    p.points = cornerCount;
    p.polygons = t.planes = 0;
    alignas(16) Vec corner[kPoints];
    Vec all = w0(eye);
    for (int32_t i = 0; i < cornerCount; i++) {
        const Vec v = corner[i] = w0(transform(axes, m.pos, loadVec(corners + 16 * (uint32_t)i)));
        all = _mm_max_ps(all, absolute(v));                      /* (a NaN is found below: v is the second operand then) */
        if (UNLIKELY(!numbers(v))) return false;
        p.x[i] = first(v); p.y[i] = first(lane<1>(v)); p.z[i] = first(lane<2>(v));
    }
    if (!finite(w0(eye)) || !finite(all)) return false;

    const auto add = [&](Vec a, Vec b, Vec c, uint8_t rank) -> Polygon* {
        Vec normal;
        float distance;
        if (!planeOf(a, b, c, &normal, &distance)) return 0;
        if (UNLIKELY(t.planes == kFaces)) return 0;
        _mm_store_ps(t.plane[t.planes], flushed(_mm_blend_ps(normal, splat(distance), 8)));
        t.rank[t.planes] = rank;
        Polygon* const g = &p.polygon[p.polygons++];
        g->plane = (uint8_t)t.planes++;
        return g;
    };
    const auto addFace = [&](Addr face) {
        const uint32_t n = load32(face + 0x10);
        const Addr sides = load32(face + 0x14);
        if (n < 3 || n > kSides) return false;
        uint8_t k[kSides];
        for (uint32_t i = 0; i < n; i++) {
            const uint32_t at = load32(sides + 8 * i);
            if (at >= (uint32_t)cornerCount) return false;
            k[i] = (uint8_t)at;
        }
        if (Polygon* const g = add(corner[k[0]], corner[k[1]], corner[k[2]], 2)) {
            g->corners = (uint8_t)n;
            memcpy(g->corner, k, n);
        }
        return true;
    };
    if (!outline) {
        for (int32_t f = 0; f < faceCount; f++) if (!addFace(faces + 32 * (uint32_t)f)) return false;
        return true;
    }

    /* which faces look at the eye: in the thing's own space */
    const Mat4 back = inverse(m.x, m.y, m.z, m.pos);
    const Vec own = transform(ready(back), back.pos, eye);
    if (UNLIKELY(!finite(w0(own)))) return false;
    bool looks[kFaces / 2];
    for (int32_t f = 0; f < faceCount; f++) {
        const Vec plane = loadVec(faces + 32 * (uint32_t)f);
        if (UNLIKELY(!finite(plane))) return false;
        looks[f] = dot3f(plane, own) - first(lane<3>(plane)) > 0.0f;
    }
    /* far behind a corner, as the eye sees it: once for both edges that meet there */
    uint8_t far[kPoints / 2];
    memset(far, 0xFF, sizeof far);
    bool good = true;
    const auto beyond = [&](uint32_t k) {
        if (far[k] == 0xFF) {
            const Vec d = sub(corner[k], eye);
            const Vec v = _mm_add_ps(eye, mul(mul(d, splat(inverseSqrt(dot3f(d, d)))), splat(1000000.0f)));
            if (UNLIKELY(!finite(w0(v)))) { good = false; return (uint8_t)0; }
            const int n = p.points++;
            corner[n] = v;
            p.x[n] = first(v); p.y[n] = first(lane<1>(v)); p.z[n] = first(lane<2>(v));
            far[k] = (uint8_t)n;
        }
        return far[k];
    };
    for (int32_t f = 0; f < faceCount; f++) {
        if (!looks[f]) continue;
        const Addr face = faces + 32 * (uint32_t)f, sides = load32(face + 0x14);
        const uint32_t n = load32(face + 0x10);
        if (n < 3 || n > kSides) return false;
        for (uint32_t i = 0; i < n; i++) {
            const uint32_t next = load32(sides + 8 * i + 4);
            if (next >= (uint32_t)faceCount) return false;
            if (looks[next]) continue;
            const uint32_t a = load32(sides + 8 * i), b = load32(sides + 8 * (i + 1 == n ? 0 : i + 1));
            if (a >= (uint32_t)cornerCount || b >= (uint32_t)cornerCount) return false;
            const uint8_t farA = beyond(a), farB = beyond(b);
            if (UNLIKELY(!good)) return false;
            if (Polygon* const g = add(corner[a], corner[farA], corner[farB], 1)) {
                g->corners = 4;
                g->corner[0] = (uint8_t)a; g->corner[1] = farA; g->corner[2] = farB; g->corner[3] = (uint8_t)b;
            }
        }
    }
    for (int32_t f = 0; f < faceCount; f++) if (looks[f] && !addFace(faces + 32 * (uint32_t)f)) return false;
    return t.planes < kFaces;
}

/* the tree's fields: +0 the view, +4 the first plane, +8 (a byte) it is full, +0xC the planes {where, how many}.
 * A plane, 32 bytes: +0 it, +0x10 what comes behind it, +0x14 before it */
Outcome put(Addr owner, uint32_t index, Addr tree, bool outline)
{
    Thing& t = s_thing;
    const uint32_t count = load32(tree + 0x10), most = load32(outline ? kMostSeen : kMostSolid);
    if (!shape(t, owner, index, load32(tree), outline)) return kUnknown;
    t.chains = t.used = 0;
    t.room = count < most ? (int)(most - count) : 0;
    if (t.room > kPlanes) return kUnknown;
    const uint32_t way = load32(kWay);
    const Vec ahead = loadVec(load32(tree) + kViewAhead);
    if (way == 1 || way == 2) {
        if (UNLIKELY(!finite(w0(ahead)))) return kUnknown;
        if (way == 1) {                                          /* (a cut keeps the order) */
            uint8_t order[kFaces];
            Piece& p = t.piece[0];
            Polygon was[kFaces];
            for (int i = 0; i < p.polygons; i++) order[i] = (uint8_t)i;
            memcpy(was, p.polygon, sizeof(Polygon) * (size_t)p.polygons);
            putInOrder(t, order, p.polygons, ahead);
            for (int i = 0; i < p.polygons; i++) p.polygon[i] = was[order[i]];
        }
    }
    return carry(t, tree, way == 2 ? &ahead : 0);
}

/* the planes go into the tree. If there is no room for all, the thing is left out (the game takes back what it has put in). */
bool putIn(Addr owner, uint32_t index, Addr tree, bool outline)
{
    const Outcome o = put(owner, index, tree, outline);
    if (o == kUnknown) return false;
    const Thing& t = s_thing;
    if (o == kFull) { store8(tree + 8, 1); return true; }
    if (!t.used) return true;
    const uint32_t count = load32(tree + 0x10);
    const Addr begin = load32(tree + 0xC) + count * 32;
    if (!plainPages(begin, (uint32_t)t.used * 32)) return false;
    for (int k = 0; k < t.chains; k++) {
        const Chain& chain = t.chain[k];
        Addr next = 0, at = begin + (uint32_t)chain.first * 32;  /* the last of a chain stands first */
        for (int i = chain.planes; i-- > 0; next = at, at += 32) {
            storeVec(at, _mm_load_ps(t.plane[t.planeOfChain[chain.first + i]]));
            const uint32_t links[2] = {__builtin_bswap32(next), 0};
            memcpy(vm_base + at + 0x10, links, 8);
        }
        store32(chain.at, next);
    }
    storedPages(begin, (uint32_t)t.used * 32);
    store32(tree + 0x10, count + (uint32_t)t.used);
    return true;
}

/* ---- which things? ------------------------------------------------------------------------------------------------
 * They hang in the scenes' trees of boxes, streams of commands (scene_boxes.cpp), here with some more of them: streams for
 * near and for far, for the state of the story, for one side of a plane. */
struct Rest { Addr at, owner; uint32_t bytes; uint8_t level; uint16_t matrix, matrices; };
struct Found { float worth; Addr owner; uint32_t index; Vec least, greatest; };
enum { kDeep = 384, kMatrices = 64, kFound = 1024 };             /* (the game keeps up to 384 streams, too) */
static const Addr kDistances = 0x0078AD80;                       /* from which distance on a level is the right one */
static const Addr kFlatter = 0x00786C30;                         /* 0.6: height counts less */
static const Addr kStory = 0x008E4B60;                           /* 128 bits */
static const Addr kNear = 0x007B9B10, kSolidWorth = 0x007B9C10;

struct Search {
    Rest rest[kDeep];
    Mat4 matrix[kMatrices];
    BoxTurn turn[kMatrices];
    Found found[kFound];
    uint16_t order[kFound];
    int count;
    /* the view's own planes, side by side: at this time they are all the tree holds */
    alignas(16) float x[4], y[4], z[4], w[4];
    bool four;
};
static Search s_search;

struct Eye {
    Addr tree, view;
    bool outline;                                                /* what hides: in the view; else what is solid: near the eye */
    Vec at, camera, near;
    float reach[8];                                              /* up to where a level is taken, squared */
    float flatter, least;
};

/* four planes, each before the last and nothing behind any? */
bool fourPlanes(Search& s, Addr tree)
{
    Addr at = load32(tree + 4);
    for (int i = 0; i < 4; i++, at = load32(at + 0x14)) {
        if (!at || load32(at + 0x10)) return false;
        const Vec p = loadVec(at);
        s.x[i] = first(p); s.y[i] = first(lane<1>(p)); s.z[i] = first(lane<2>(p)); s.w[i] = first(lane<3>(p));
    }
    return !at;
}
/* is a box where things are looked for? */
PC_INLINE bool wanted(const Search& s, const Eye& e, Vec least, Vec greatest)
{
    if (e.outline) {
        if (UNLIKELY(!s.four)) return boxSeen(e.tree, least, greatest) != 0;
        /* the corner farthest before each plane; not one of them behind its plane */
        const Vec px = _mm_load_ps(s.x), py = _mm_load_ps(s.y), pz = _mm_load_ps(s.z);
        const Vec x = _mm_max_ps(mul(px, lane<0>(least)), mul(px, lane<0>(greatest)));
        const Vec y = _mm_max_ps(mul(py, lane<1>(least)), mul(py, lane<1>(greatest)));
        const Vec z = _mm_max_ps(mul(pz, lane<2>(least)), mul(pz, lane<2>(greatest)));
        return !_mm_movemask_ps(_mm_cmplt_ps(sub(add(add(x, y), z), _mm_load_ps(s.w)), zero()));
    }
    const Vec d = sub(e.at, _mm_max_ps(least, _mm_min_ps(greatest, e.at)));      /* 00383218: how far is it to the box? */
    return _mm_movemask_ps(_mm_cmpgt_ps(e.near, splat(lengthOf(dot3f(d, d))))) == 15;
}
/* is a place of a stream nearer than its level reaches? */
PC_INLINE bool isNear(const Eye& e, const BoxTurn& t, Vec place, uint32_t level)
{
    Vec d = sub(transform(t.axes, t.pos, place), e.camera);
    d = _mm_blend_ps(d, mul(d, splat(e.flatter)), 4);
    return e.reach[level] > dot3f(d, d);
}
PC_INLINE Vec shortPlace(Addr a)
{
    uint64_t raw;
    memcpy(&raw, vm_base + a, 8);
    const __m128i v = _mm_shuffle_epi8(_mm_cvtsi64_si128((long long)raw), _mm_setr_epi8(-1, -1, 1, 0, -1, -1, 3, 2, -1, -1, 5, 4, -1, -1, -1, -1));
    return mul(_mm_cvtepi32_ps(_mm_srai_epi32(v, 16)), splat(4.0f));
}
PC_INLINE bool storyHas(uint32_t bit) { return load8(kStory + 15 - (bit >> 3 & 15)) >> (bit & 7) & 1; }

/* is the eye on the right side of a plane (four floats) that stands in a stream's space? (4B5E00) */
bool rightSide(const Eye& e, const Mat4& m, Addr a)
{
    const Mat4 back = inverse(m.x, m.y, m.z, m.pos);
    const Vec n = _mm_setr_ps(loadFloat(a), loadFloat(a + 4), loadFloat(a + 8), 0);
    const Vec lo = _mm_unpacklo_ps(back.x, back.z), lo1 = _mm_unpacklo_ps(back.y, zero());
    const Vec hi = _mm_unpackhi_ps(back.x, back.z), hi1 = _mm_unpackhi_ps(back.y, zero());
    const Vec turned = rotate(ready(_mm_unpacklo_ps(lo, lo1), _mm_unpackhi_ps(lo, lo1), _mm_unpacklo_ps(hi, hi1)), n);
    float w = loadFloat(a + 12) + dot3f(m.pos, turned);
    const float squared = dot3f(turned, turned);
    Vec plane = turned;
    if (squared >= 9.99999975e-05f) {
        const float f = inverseSqrt(squared);
        plane = mul(turned, splat(f));
        w = w * f + 0.0f;
    }
    return dot3f(plane, e.camera) - w >= 0.0f;
}

/* one thing: how large does it look? */
PC_INLINE bool find(Search& s, const Eye& e, Addr owner, uint32_t index)
{
    const Addr record = load32(load32(owner) + 0x58) + index * 64;
    const BoxTurn turn(loadMat4(jointMatrix(load32(owner + 4), (int32_t)load32(record + 0x20))));
    Found& f = s.found[s.count];
    turn.turn(loadVec(record), loadVec(record + 16), &f.least, &f.greatest);
    const Vec size = sub(f.greatest, f.least), away = sub(e.at, mul(add(f.least, f.greatest), splat(0.5f)));
    f.worth = reciprocal(lengthOf(dot3f(away, away))) * lengthOf(dot3f(size, size)) + 0.0f;
    if (!(e.least < f.worth)) return true;
    f.owner = owner;
    f.index = index;
    return ++s.count < kFound;
}

/* all things of a scene that are where it matters and large enough. false = more than there is room for */
bool searchScene(Search& s, const Eye& e, Addr stream, uint32_t length)
{
    int deep = 0, now = 0, matrices = 1;
    Addr at = stream, end = stream + (length & 0xFFFF), owner = 0;
    uint32_t level = 7;
    s.matrix[0] = identity();
    s.turn[0] = BoxTurn(s.matrix[0]);
    bool room = true;
    const auto later = [&](Addr begin, uint32_t bytes, uint32_t itsLevel) {
        if (!bytes) return;
        if (UNLIKELY(deep == kDeep)) { room = false; return; }
        s.rest[deep++] = Rest{begin, owner, bytes, (uint8_t)itsLevel, (uint16_t)now, (uint16_t)matrices};
    };
    const auto meets = [&](Addr packed) {
        Vec a, b, lo, hi;
        loadPackedBox(packed, &a, &b);
        s.turn[now].turn(a, b, &lo, &hi);
        return wanted(s, e, lo, hi);
    };
    for (;;) {
        if (at >= end) {
            if (!deep || !room) return room;
            const Rest& r = s.rest[--deep];
            at = r.at; end = at + r.bytes; owner = r.owner; level = r.level; now = r.matrix; matrices = r.matrices;
        }
        const uint32_t its = load8(at + 1);
        bool as = true;
        switch (load8(at)) {
        case 0: at += load16(at + 2); break;
        case 1: {                                                /* only if this box is met: else over what it holds */
            const uint32_t bytes = load16(at + 2);
            at += 12;
            if (!meets(at - 8)) at += bytes;
            break;
        }
        case 2:                                                  /* a stream behind a box */
            if (meets(at + 4)) later(load32(at + 12), load16(at + 2), level);
            at += 16;
            break;
        case 3:                                                  /* the next only if it is near enough for the level */
            if (its < level && !isNear(e, s.turn[now], shortPlace(at + 2), its)) at += load16(at + 8);
            at += 12;
            break;
        case 4:                                                  /* a stream, if near enough */
            if (its >= level) later(load32(at + 12), load16(at + 8), level);
            else if (isNear(e, s.turn[now], shortPlace(at + 2), its)) later(load32(at + 12), load16(at + 8), its);
            at += 16;
            break;
        case 6: as = storyHas(load8(at + 0x16)); [[fallthrough]];        /* the story decides which */
        case 5:                                                  /* a stream for near and one for far */
            if (as && its >= level) later(load32(at + 12), load16(at + 8), level);
            else if (as && isNear(e, s.turn[now], shortPlace(at + 2), its)) later(load32(at + 12), load16(at + 8), its);
            else later(load32(at + 16), load16(at + 20), level);
            at += 24;
            break;
        case 10:                                                 /* a stream that is seen from one side only */
            if (!(load32(e.view + 0x284) & 0x20) || rightSide(e, s.matrix[now], at + 8)) later(load32(at + 4), load16(at + 2), level);
            at += 24;
            break;
        case 11: {                                               /* a stream with a matrix and an owner of its own */
            const uint32_t bytes = load32(at + 8);
            if (bytes) {
                if (UNLIKELY(matrices == kMatrices)) return false;
                const Mat4 own = Mat4{w0(loadPoint(at + 24)), w0(loadPoint(at + 36)), w0(loadPoint(at + 48)), w1(loadPoint(at + 60))};
                const Mat4 m = compose(s.matrix[now], own);
                Mat4& to = s.matrix[matrices];
                to = Mat4{flushed(m.x), flushed(m.y), flushed(m.z), flushed(m.pos)};
                s.turn[matrices] = BoxTurn(to);
                const Addr was = owner;
                const int wasNow = now;
                now = matrices++;
                owner = load32(at + 12);
                later(load32(at + 4), bytes & 0xFFFF, level);
                owner = was;
                now = wasNow;
            }
            at += 72;
            break;
        }
        case 12:                                                 /* as 4 */
            if (its >= level) later(load32(at + 4), load16(at + 2), level);
            else if (isNear(e, s.turn[now], loadPoint(at + 8), its)) later(load32(at + 4), load16(at + 2), its);
            at += 20;
            break;
        case 14: as = storyHas(load8(at + 0x1A)); [[fallthrough]];
        case 13:                                                 /* as 6 and 5 */
            if (as && its >= level) later(load32(at + 4), load16(at + 2), level);
            else if (as && isNear(e, s.turn[now], loadPoint(at + 8), its)) later(load32(at + 4), load16(at + 2), its);
            else later(load32(at + 20), load16(at + 24), level);
            at += 28;
            break;
        default:                                                 /* a thing */
            if (!find(s, e, owner, load32(at + 4))) return false;
            at += 8;
            break;
        }
    }
}

/* The largest things first, until the tree is full; what is hidden behind others already adds nothing. */
bool pass(ppu_context* c, bool outline)
{
    if (!mainThread(c)) return false;
    const Addr scenes = argInt(c, 3), tree = argInt(c, 4);
    if (UNLIKELY(load8(scenes + 8) != 0)) {                      /* something was moved: the trees are made anew */
        Suspended rehearsal;
        callFunction(c, func_002524D0, outline ? 0x00252DDC : 0x00252B20);
        c->gpr[3] = scenes;
        c->gpr[4] = tree;
    }
    Search& s = s_search;
    Eye e;
    e.tree = tree;
    e.view = load32(tree);
    e.outline = outline;
    const Addr camera = load32(e.view + 0x2E0);
    e.at = loadVec(e.view + kViewEye);
    e.camera = loadVec(camera + kViewEye);
    e.near = loadVec(kNear);
    e.flatter = loadFloat(kFlatter);
    e.least = outline ? 0.5f : loadFloat(kSolidWorth);
    const float factor = loadFloat(camera + 0x2A8);
    if (!finite(w0(e.at)) || !finite(w0(e.camera)) || !(factor == factor)) return false;
    for (int i = 0; i < 7; i++) {
        const float r = loadFloat(kDistances + 4 * (uint32_t)(i + 1)) * factor;
        e.reach[i] = r * r + 0.0f;
    }
    e.reach[7] = 0;
    s.four = outline && fourPlanes(s, tree);
    s.count = 0;
    for (Addr scene = load32(scenes); scene; scene = load32(scene + 0x98))
        if (const uint32_t bytes = load32(scene + 0x34))
            if (!searchScene(s, e, load32(scene + 0x30), bytes)) return false;

    const int n = s.count;
    for (int i = 0; i < n; i++) {                                /* (some dozens at most) */
        int k = i;
        for (const float worth = s.found[i].worth; k && s.found[s.order[k - 1]].worth < worth; k--) s.order[k] = s.order[k - 1];
        s.order[k] = (uint16_t)i;
    }
    for (int i = 0; i < n && !load8(tree + 8); i++) {
        const Found& f = s.found[s.order[i]];
        if (!shown(load32(f.owner + 4))) continue;
        const int there = outline ? boxSeen(tree, f.least, f.greatest) : wanted(s, e, f.least, f.greatest);
        if (!there || putIn(f.owner, f.index, tree, outline)) continue;
        c->gpr[3] = f.owner;                                     /* not for the code above: the game's */
        c->gpr[4] = (uint64_t)(int64_t)(int32_t)f.index;
        c->gpr[5] = tree;
        if (outline) callFunction(c, func_00194238, 0x00252FA8);
        else callFunction(c, func_00193EC0, 0x00252CF8);
    }
    return true;
}

}   /* namespace */

/* 00194238 (the owner {its shape, its pose}, which of its shapes, tree) what it hides */
bool occluder_hide(ppu_context* c) { return mainThread(c) && putIn(argInt(c, 3), argInt(c, 4), argInt(c, 5), true); }
/* 00193EC0 the same arguments: it is solid */
bool occluder_solid(ppu_context* c) { return mainThread(c) && putIn(argInt(c, 3), argInt(c, 4), argInt(c, 5), false); }
/* for the check: how many planes a call will add; -1 = none, there is no room; -2 = declined */
int occluder_planes(const ppu_context* c, bool outline)
{
    const Outcome o = put(argInt(c, 3), argInt(c, 4), argInt(c, 5), outline);
    return o == kFits ? s_thing.used : o == kFull ? -1 : -2;
}

/* 00252D78 (scenes, tree, which holds the view's own planes) everything that hides something */
bool view_hide(ppu_context* c) { return pass(c, true); }
/* 00252AC0 (scenes, tree, empty) everything solid near the eye */
bool view_solid(ppu_context* c) { return pass(c, false); }
/* for the check: how many planes the tree holds after such a call, which is taken back; -1 = declined */
int view_planes_after(const ppu_context* c, bool outline)
{
    static uint8_t was[kPlanes * 32], fields[20];
    if (!mainThread(c)) return -1;
    const Addr tree = argInt(c, 4), planes = load32(tree + 0xC);
    const uint32_t bytes = load32(outline ? kMostSeen : kMostSolid) * 32;
    if (bytes > sizeof was || !plainPages(planes, bytes) || !plainPages(tree, sizeof fields)) return -1;
    memcpy(was, vm_base + planes, bytes);
    memcpy(fields, vm_base + tree, sizeof fields);
    ppu_context trial = *c;
    const int after = pass(&trial, outline) ? (int)load32(tree + 0x10) : -1;
    memcpy(vm_base + planes, was, bytes);
    memcpy(vm_base + tree, fields, sizeof fields);
    return after;
}

}   /* namespace game */
