/* Questions to the world: what does a line go through, which point of a path is the nearest.
 *
 * A thing that can be touched is a body: a box around it at +0 and +16, its surfaces in a list from +0x80 on, the next
 * body at +0x88. A surface (Surface, ground_contacts.h) is round (+0xAE: only its sphere) or a solid cut by planes. */
#include "game_functions.h"
#include "ground_contacts.h"
#include "plane_tree.h"
#include "trail.h"

namespace game {
namespace {

/* a place in the world: small enough that no product of four of its numbers gets out of range */
PC_INLINE bool ordinary(Vec v) { return LIKELY(!_mm_movemask_ps(_mm_cmpnlt_ps(absolute(v), splat(1.0e9f)))); }
PC_INLINE float sum3(Vec p) { return first(_mm_add_ss(_mm_add_ss(p, _mm_shuffle_ps(p, p, 1)), _mm_movehl_ps(p, p))); }
PC_INLINE Vec placeOn(Vec from, Vec to, float t) { return mulAdd(from, splat(1.0f - t), mul(to, splat(t))); }

/* ---- a line (from, to) and a sphere --------------------------------------------------------------------------- */

struct Line {
    Vec from, to, along;
    float length2, inverse2;                                     /* along * along, and 1 / that */
    Line(Vec a, Vec b) : from(a), to(b), along(sub(b, a))
    {
        length2 = sum3(mul(along, along));
        inverse2 = reciprocal(length2);
    }
    /* 00383008 where the line goes into a sphere and out of it (0 = from, 1 = to). false: it does not meet it */
    bool through(Vec sphere, float* in, float* out) const
    {
        const Vec m = sub(from, sphere);
        const float radius = first(lane<3>(sphere)), b = sum3(mul(along, m)), k = sum3(mul(m, m)) - radius * radius;
        if (UNLIKELY(length2 < 9.99999975e-05f)) { *in = 0.0f; *out = 1.0f; return k < 0.0f; }       /* only a point */
        const float inside = b * b - length2 * k, half = lengthOf(inside);
        /* (+ 0: never -0) */
        float t0 = (-half - b) * inverse2 + 0.0f, t1 = (half - b) * inverse2 + 0.0f;
        t0 = t0 < 1.0f ? t0 : 1.0f; t1 = t1 < 1.0f ? t1 : 1.0f;
        *in = t0 > 0.0f ? t0 : 0.0f; *out = t1 > 0.0f ? t1 : 0.0f;
        return inside >= 0.0f && *in != *out;
    }
    /* a place on it, and the plane that touches the sphere there */
    void touch(Vec sphere, float t, Vec* place, Vec* plane) const
    {
        *place = mulAdd(splat(t), along, from);
        const Vec d = sub(*place, sphere);
        const float l2 = sum3(mul(d, d));
        const Vec normal = l2 > 1.0e-30f ? w0(mul(d, splat(inverseSqrt(l2)))) : _mm_setr_ps(0, 0, 1, 0);
        *plane = _mm_blend_ps(normal, dot3(*place, normal), 8);
    }
};

/* ---- a line and a surface cut by planes ------------------------------------------------------------------------ */

/* only where it goes in first */
struct Entrance {
    Stretch s;
    bool begin(int, const Stretch& x) { s = x; return true; }
    void longer(int, Vec, Vec, float, Addr) {}
};
/* all stretches */
struct Stretches {
    enum { kMost = 16 };
    Stretch s[kMost];
    bool full = false;
    bool begin(int i, const Stretch& x)
    {
        if (i >= kMost) { full = true; return true; }
        s[i] = x;
        return false;
    }
    void longer(int i, Vec out, Vec plane, float t, Addr planeAt) { s[i].out = out; s[i].outPlane = plane; s[i].tOut = t; s[i].outPlaneAt = planeAt; }
};

/* -> how many stretches of the line are inside; -1 = not for this code */
template <class Out> PC_INLINE int traceSurface(Surface s, const SurfaceSpace& space, const Line& line, int most, Out& out)
{
    const Axes into = ready(space.back);
    return traceSegment(s.shape() + 0x3C, 0xFFFFFFFFu, transform(into, space.back.pos, line.from), transform(into, space.back.pos, line.to), most, out);
}
PC_INLINE bool isRound(Surface s) { return load8(s.at + 0xAE) != 0; }

/* ---- a line and a box ------------------------------------------------------------------------------------------ */

struct BoxTest {
    Vec least, greatest, from, inverse, slanted;                 /* slanted: the axes along which the line gets anywhere */
    explicit BoxTest(const Line& l) : least(_mm_min_ps(l.from, l.to)), greatest(_mm_max_ps(l.from, l.to)), from(l.from)
    {
        const Vec q = _mm_div_ps(one(), l.along);
        inverse = mulAdd(subMul(one(), q, l.along), q, q);
        slanted = _mm_cmpgt_ps(absolute(l.along), splat(9.99999975e-05f));
    }
    /* 00382600 */
    bool meets(Addr box) const
    {
        const Vec lo = loadVec(box), hi = loadVec(box + 16);
        if ((_mm_movemask_ps(_mm_and_ps(_mm_cmpgt_ps(hi, least), _mm_cmpgt_ps(greatest, lo))) & 7) != 7) return false;
        const Vec a = _mm_mul_ps(inverse, sub(lo, from)), b = _mm_mul_ps(inverse, sub(hi, from));
        const Vec near = _mm_and_ps(slanted, _mm_min_ps(a, b)), far = _mm_blendv_ps(one(), _mm_max_ps(a, b), slanted);
        const Vec in = _mm_max_ss(_mm_max_ss(_mm_max_ss(zero(), near), lane<1>(near)), lane<2>(near));
        const Vec out = _mm_min_ss(_mm_min_ss(_mm_min_ss(one(), far), lane<1>(far)), lane<2>(far));
        return _mm_comigt_ss(out, in) != 0;
    }
};

Trail<4, 10> s_bodies;                                           /* the world's list of bodies */

}   /* namespace */

/* 00383008 a line through a sphere? (v2, v3 its ends, v4 the sphere, r9 = {in, out}) */
bool line_through_sphere(ppu_context* c)
{
    const Vec from = argVec(c, 2), to = argVec(c, 3), sphere = argVec(c, 4);
    if (!ordinary(from) || !ordinary(to) || !ordinary(sphere)) return false;
    float in, out;
    const bool met = Line(from, to).through(sphere, &in, &out);
    const Addr where = argInt(c, 9);
    storeFloat(where, in);
    storeFloat(where + 4, out);
    returnInt(c, met);
    return true;
}

/* the record of a line through a sphere: +0 and +16 the places, +32 and +48 the planes there, +0x40 {in, out}.
 * -1 = not for this code (nothing written) */
static int sphereRecord(const Line& line, Vec sphere, Addr record)
{
    float t[2];
    if (!line.through(sphere, &t[0], &t[1])) return 0;
    Vec place[2], plane[2];
    for (int k = 0; k < 2; k++) line.touch(sphere, t[k], &place[k], &plane[k]);
    if (!numbers(place[0], place[1], plane[0], plane[1])) return -1;
    for (uint32_t k = 0; k < 2; k++) {
        storeVec(record + 16 * k, flushed(place[k]));
        storeVec(record + 32 + 16 * k, flushed(plane[k]));
        storeFloat(record + 0x40 + 4 * k, t[k]);
    }
    return 1;
}

/* 00383290 the same with a record (v2 the sphere, v3, v4 the ends, r9 = most records, r10 = the record) -> how many */
bool sphere_trace_line(ppu_context* c)
{
    const Vec sphere = argVec(c, 2), from = argVec(c, 3), to = argVec(c, 4);
    if (!ordinary(from) || !ordinary(to) || !ordinary(sphere)) return false;
    int n = 0;
    if ((int32_t)argInt(c, 9) > 0) n = sphereRecord(Line(from, to), sphere, argInt(c, 10));
    if (n < 0) return false;
    returnInt(c, n);
    return true;
}

/* 00202598 a line through a surface (surface, .., r9 = most records, r10 = records; v2, v3 the ends) -> how many records */
bool surface_trace_line(ppu_context* c)
{
    const Surface s = {argInt(c, 3)};
    const Vec from = argVec(c, 2), to = argVec(c, 3);
    const int most = (int32_t)argInt(c, 9);
    const Addr records = argInt(c, 10);
    if (most < 0 || !ordinary(from) || !ordinary(to)) return false;
    const Line line(from, to);
    if (isRound(s)) {
        const Vec sphere = s.sphere();
        if (!ordinary(sphere)) return false;
        const int n = most > 0 ? sphereRecord(line, sphere, records) : 0;
        if (n < 0) return false;
        if (n) { store32(records + 0x4C, 0); store32(records + 0x50, 0); }       /* no planes of a tree */
        returnInt(c, n);
        return true;
    }
    const SurfaceSpace space(s.matrix());
    if (!space.good()) return false;
    Stretches found;
    const int n = traceSurface(s, space, line, most, found);
    if (n < 0 || found.full) return false;
    const Axes back = ready(space.matrix);
    for (int k = 0; k < n; k++) {
        Stretch& x = found.s[k];
        x.in = transform(back, space.matrix.pos, x.in);
        x.out = transform(back, space.matrix.pos, x.out);
        x.inPlane = space.planeInWorld(x.inPlane);
        x.outPlane = space.planeInWorld(x.outPlane);
        if (!numbers(x.in, x.out, x.inPlane, x.outPlane)) return false;
    }
    Records out = {records};
    for (int k = 0; k < n; k++) {
        Stretch& x = found.s[k];
        x.inPlane = flushed(x.inPlane);
        x.outPlane = flushed(x.outPlane);
        out.begin(k, x);
    }
    returnInt(c, n);
    return true;
}

/* 002065C0 the first surface of all bodies that a line goes into: who can see whom, what is behind the camera, ..
 * (world; v2, v3 the ends; r9 = a question {code, toc} each surface has to pass, or 0, r10 = its argument; on the stack
 * where to put the place, the plane, the surface and the number of the plane, each may be 0) -> was there one? */
bool world_trace_line(ppu_context* c)
{
    const Vec from = argVec(c, 2), to = argVec(c, 3);
    if (!ordinary(from) || !ordinary(to)) return false;
    const Addr world = argInt(c, 3), ask = argInt(c, 9), askWith = argInt(c, 10), stack = (Addr)c->gpr[1];
    const Addr placeTo = load32(stack + 0x74), planeTo = load32(stack + 0x7C), surfaceTo = load32(stack + 0x84), numberTo = load32(stack + 0x8C);
    const bool trail = mainThread(c);
    const uint64_t lr = c->lr;
    /* the calls below leave something else where the arguments were: the game's version gets them again */
    const auto decline = [&] {
        setVec(c, 2, from); setVec(c, 3, to);
        c->gpr[3] = world; c->gpr[9] = ask; c->gpr[10] = askWith;
        c->lr = lr;
        return false;
    };

    while (const Addr moved = load32(world + 0x124)) {           /* 00205B38: bodies whose box is not up to date */
        c->gpr[3] = moved;
        callFunction(c, func_00204138, 0x00205B60);
    }

    const Line line(from, to);
    const BoxTest boxes(line);
    float best = 2.0f;
    Surface hit = {0};
    Vec hitPlane = zero();                                       /* a round surface's in the world, another's in its own space */
    Addr hitPlaneAt = 0;
    for (Addr body = load32(world + 0x11C); body; body = load32(body + 0x88)) {
        if (trail) {
            const Addr later = s_bodies.visit(body);
            prefetch(later);
            prefetch(later + 0x80);
        }
        if (LIKELY(!boxes.meets(body))) continue;
        for (Surface s = {load32(body + 0x80)}; s.at; s.at = s.next()) {
            float in, out;
            if (!line.through(s.sphere(), &in, &out)) continue;
            /* the question only looks at the surface and its owner: asked after the sphere it is asked much less often */
            if (ask) {
                c->gpr[3] = askWith;
                c->gpr[4] = s.at;
                call(c, Method{load32(ask), load32(ask + 4)}, 0x00206700);
                if (!(c->gpr[3] & 0xFF)) continue;
            }
            if (isRound(s)) {
                if (best <= in) continue;
                Vec place;
                line.touch(s.sphere(), in, &place, &hitPlane);
                best = in; hit = s; hitPlaneAt = 0;
                continue;
            }
            const SurfaceSpace space(s.matrix());
            if (!space.good()) return decline();
            Entrance e;
            const int n = traceSurface(s, space, line, 1, e);
            if (n < 0) return decline();
            if (n == 0 || best <= e.s.tIn) continue;
            best = e.s.tIn; hit = s; hitPlaneAt = e.s.inPlaneAt; hitPlane = space.planeInWorld(e.s.inPlane);
        }
    }

    const Vec place = placeOn(from, to, best);
    if (!numbers(place, hitPlane)) return decline();
    if (placeTo) storeVec(placeTo, flushed(place));
    if (planeTo) storeVec(planeTo, flushed(hitPlane));
    if (surfaceTo) store32(surfaceTo, hit.at);
    if (numberTo) store16(numberTo, hitPlaneAt ? (uint16_t)((hitPlaneAt - load32(hit.shape() + 0x30)) >> 4) : 0xFFFF);
    returnInt(c, best < 1.5f);
    return true;
}

/* ---- the nearest point on a path ------------------------------------------------------------------------------- */

namespace {

/* two numbers in the low half: a*b + c, rounded once */
PC_INLINE Vec mulAdd2(Vec a, Vec b, Vec c)
{
#if defined(__FMA__)
    return _mm_fmadd_ps(a, b, c);
#else
    return _mm_cvtpd_ps(_mm_add_pd(_mm_mul_pd(_mm_cvtps_pd(a), _mm_cvtps_pd(b)), _mm_cvtps_pd(c)));
#endif
}

/* A path on the ground: +0 how many points, +4 the points, 24 bytes each: {x, y, the x, y the curve to the next one bends
 * towards, -}. Between two of them it is a quadratic curve; t counts points. */
struct Path {
    Addr points;
    int32_t last;
    explicit Path(Addr at) : points(at + 4), last((int32_t)load32(at) - 1) {}

    struct Piece { Vec from, bend, to; float u; };
    Piece piece(float t) const
    {
        int32_t i = _mm_cvttss_si32(_mm_floor_ss(_mm_setzero_ps(), _mm_set_ss(t)));
        float u = t - (float)i;
        if (i == last) { i--; u = 1.0f; }
        const uint8_t* p = vm_base + (points + 24u * (uint32_t)i);
        const Vec a = _mm_castsi128_ps(swapWords(_mm_loadu_si128((const __m128i*)p)));
        const Vec b = _mm_castsi128_ps(swapWords(_mm_loadl_epi64((const __m128i*)(p + 24))));
        return Piece{_mm_movelh_ps(a, zero()), _mm_movehl_ps(zero(), a), b, u};
    }
    static Vec place(const Piece& p)
    {
        const float rest = 1.0f - p.u;
        const Vec bend = mul(p.bend, splat((p.u * 2.0f) * rest));
        return mulAdd2(p.to, splat(p.u * p.u), mulAdd2(p.from, splat(rest * rest), bend));
    }
};

}   /* namespace */

/* 001E5040 a point of a path, and which way it goes there (path; f1 = t; r5, r6 = where to, or 0) */
bool path_point(ppu_context* c)
{
    const float t = (float)c->fpr[1];
    if (!(__builtin_fabsf(t) < 1.0e6f) || (double)t != c->fpr[1]) return false;
    const Addr placeTo = argInt(c, 5), wayTo = argInt(c, 6);
    const Path::Piece p = Path(argInt(c, 3)).piece(t);
    if (!finite(p.from) || !finite(p.bend) || !finite(p.to)) return false;
    Vec way = zero();
    if (wayTo) {
        way = mul(p.bend, splat(p.u * -4.0f + 2.0f));
        way = mulAdd2(p.from, splat(p.u * -2.0f - 2.0f), way);
        way = _mm_movelh_ps(mulAdd2(p.to, splat(p.u * 2.0f), way), zero());
        const float l2 = sum3(mul(way, way));
        way = l2 > 1.0e-30f ? mul(way, splat(inverseSqrt(l2))) : _mm_setr_ps(1, 0, 0, 0);
        if (!numbers(way)) return false;
    }
    if (placeTo) storeVec(placeTo, flushed(_mm_movelh_ps(Path::place(p), zero())));
    if (wayTo) storeVec(wayTo, flushed(way));
    return true;
}

/* 001E56B8 the point of a path that is the nearest to another, looked for from a place on (path; f1 = that place; v2 = the
 * point; r7 = where to put t, r8 = the point found; or 0). With 003896F0, the game's search for the least value of a
 * function (steps that grow by the golden ratio until it rises again on both sides, then the golden section), and
 * 001E57E0, the function: the distance, and 100 for each point further from the start. */
bool path_nearest(ppu_context* c)
{
    const float start = (float)c->fpr[1];
    const Vec point = argVec(c, 2), xy = _mm_movelh_ps(point, zero());
    if (!(__builtin_fabsf(start) < 1.0e6f) || (double)start != c->fpr[1] || !finite(xy)) return false;
    const Path path(argInt(c, 3));
    const float end = (float)path.last;
    if (path.last < 1 || path.last > 100000) return false;
    int rounds = 0;
    const auto cost = [&](float t0) {
        const float t = 0.0f > t0 ? 0.0f : end < t0 ? end : t0;
        const Vec d = sub(Path::place(path.piece(t)), xy), q = _mm_mul_ps(d, d);
        rounds++;
        return lengthOf(first(_mm_add_ss(q, _mm_shuffle_ps(q, q, 1)))) + __builtin_fabsf(t - t0) * 100.0f;
    };
    enum { kMostRounds = 2000 };
    const float grow = fromBits(0x3FCF1BBD), part = fromBits(0x3EC39192);

    float x = start, left = 0.2f, right = 0.2f;                  /* x: the least so far; how far it is to where it is more */
    float before = cost(x - left), least = cost(x), after = cost(x + right);
    if (before < least) {                                        /* down to the left, in longer and longer steps */
        float step = left;
        after = least;
        for (;;) {
            x = x - step;
            left = step * grow;
            const float v = cost(x - left);
            if (!(v < before)) break;
            if (rounds > kMostRounds) return false;
            after = before; step = left; before = v;
        }
        right = step; least = before;
    }
    if (after < least) {                                         /* or to the right */
        float step;
        for (;;) {
            x = x + right;
            step = right * grow;
            const float v = cost(x + step);
            if (!(after > v)) break;
            if (rounds > kMostRounds) return false;
            right = step; after = v;
        }
        left = right; right = step; least = after;
    }
    float size = __builtin_fabsf(x);
    while (!((left + right) / (size - 1.0f >= 0.0f ? size : 1.0f) < 9.99999975e-05f)) {
        if (rounds > kMostRounds) return false;
        if (left > right) {
            const float step = left * part, y = x - step, v = cost(y);
            left = left - step;
            if (v >= least) left = step;
            else { size = __builtin_fabsf(y); right = step; x = y; least = v; }
        } else {
            const float step = right * part, y = x + step, v = cost(y);
            right = right - step;
            if (v < least) { x = y; left = step; size = __builtin_fabsf(y); least = v; }
            else right = step;
        }
    }
    if (!(__builtin_fabsf(least) < 1.0e30f)) return false;

    const float t = x < 0.0f ? 0.0f : x - end >= 0.0f ? end : x;
    const Addr tTo = argInt(c, 7), placeTo = argInt(c, 8);
    if (tTo) storeFloat(tTo, t);
    if (placeTo) storeVec(placeTo, flushed(_mm_movelh_ps(Path::place(path.piece(t)), zero())));
    return true;
}

/* ---- areas on things that move ---------------------------------------------------------------------------------- */

/* 001E08B8 an area is a node with corners. Every frame: its matrix, the boxes around its corners and the planes that stand
 * on its edges (area).
 * its form (+0x14): +0x90 {corners, 16 bytes each, how many}, +0xBC (16 bits) how many of them are in the first box,
 * +0xE4 the edges: two numbers of corners (16 bits) each. The boxes at +0x110 (the first corners) and +0x130 (all), three
 * directions 120 degrees apart; the planes at +0x104 {planes, 16 bytes each: normal x, y, distance, -; how many} */
bool area_update(ppu_context* c)
{
    enum { kMostCorners = 256 };
    const Addr self = argInt(c, 3), form = load32(self + 0x14);
    walk_area_changed(c, self);
    const Addr corners = load32(form + 0x90), edges = load32(form + 0xE4), sides = edges ? load32(self + 0x104) : 0;
    const int32_t count = (int32_t)load32(form + 0x94), inFirst = load16(form + 0xBC);
    if (count < 0 || count > kMostCorners) return false;
    const Addr planes = sides ? load32(sides) : 0;
    const int32_t n = sides ? (int32_t)load32(sides + 4) : 0;
    for (int32_t i = 0; i < n; i++) {
        const uint32_t pair = load32(edges + 4u * (uint32_t)i);
        if ((pair >> 16) >= (uint32_t)count || (pair & 0xFFFF) >= (uint32_t)count) return false;
    }
    if (count) { prefetch(corners); prefetch(corners + 0x40); }
    const uint64_t r3 = c->gpr[3], back = c->lr;
    const uint32_t serial = load32(0x009151A0);
    callFunction(c, func_00355420, 0x001E095C);
    const auto decline = [&] { store32(0x009151A0, serial); c->gpr[3] = r3; c->lr = back; return false; };

    const Mat4 m = loadMat4(self + 0xB0);
    const Axes axes = ready(m);
    Vec at[kMostCorners], lo[2], hi[2];
    if (count) {
        const float far = loadFloat(0x0078EDC0 + 0x28);
        Vec l = _mm_setr_ps(far, far, far, -far), h = _mm_setr_ps(-far, -far, -far, far);
        const Wide slantX = widen(_mm_setr_ps(0.866025388f, 0.866025388f, 0, 0));
        const Vec slantY = _mm_setr_ps(0.5f, -0.5f, 1, 0);
        for (int32_t i = 0; ; i++) {
            if (i == inFirst) { lo[0] = l; hi[0] = h; }
            if (i == count) break;
            const Vec p = transform(axes, m.pos, loadPoint(corners + 16u * (uint32_t)i));
            const Vec along = w1(mulAdd(slantX, widenSplat(lane<0>(p)), widen(mul(slantY, lane<1>(p)))));
            if (UNLIKELY(!finite(p) || !finite(along))) return decline();
            l = least(l, along); h = greatest(h, along);
            at[i] = p;
        }
        lo[1] = l; hi[1] = h;
        const Vec more = _mm_setr_ps(loadFloat(0x007878E4), loadFloat(0x007878E8), loadFloat(0x007878EC), loadFloat(0x007878F0));
        for (int k = inFirst <= count ? 0 : 1; k < 2; k++) {
            storeVec(self + 0x110 + 32 * (Addr)k, flushed(sub(lo[k], more)));
            storeVec(self + 0x120 + 32 * (Addr)k, flushed(add(hi[k], more)));
        }
    } else {
        for (Addr k = 0x110; k < 0x150; k += 16) storeVec(self + k, zero());
    }

    for (int32_t i = 0; i < n; i++) {
        const uint32_t pair = load32(edges + 4u * (uint32_t)i);
        const Vec from = at[pair >> 16], to = at[pair & 0xFFFF];
        const Vec side = cross(sub(to, from), _mm_setr_ps(0, 0, 1, 0));
        const float l2 = dot3f(side, side);
        const Vec normal = l2 > 1.0e-30f ? mul(side, splat(inverseSqrt(l2))) : zero();
        const Vec plane = flushed(_mm_insert_ps(normal, dot3(w1(from), normal), 0x20));
        const __m128i raw = swapWords(_mm_castps_si128(plane));
        _mm_storel_epi64((__m128i*)(vm_base + planes + 16u * (uint32_t)i), raw);
        store32(planes + 16u * (uint32_t)i + 8, bitsOf(first(lane<2>(plane))));
    }
    return true;
}

}   /* namespace game */
