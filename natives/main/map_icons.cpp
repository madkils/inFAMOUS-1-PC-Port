/* The icons on the map, the small one in the corner and the large one: where each of them is, how large, in what colour, and one draw a
 * picture for all that show it.
 *
 * A layer of icons (r3): +0x14 what kinds there are (at its +0x100, 96 bytes each), +0xA0 the icons (68 bytes each), +0xB0 for every kind
 * its pictures {on this level, above, below}, +0xC0 the pictures (24 bytes each), +0xD0 the first icon that is free, +0xD8 the layer's
 * colour, +0xDC when it began.
 * An icon: +0 its place, +0x20 its size, +0x24 not nearer than that, +0x28 its own angle, +0x2C its colour, +0x34 when it came or began to go,
 * +0x38 its level {0 this one, 1 above, 2 below}, +0x40 {2: it has its own angle, 4: it goes, 8: nobody is here}, +0x41 its kind, +0x42 where in
 * the pulse it is.
 * A kind: +0 how icons come and +0xC how they go {opacity, size, seconds}, +0x18 the opacity's and +0x24 the size's pulse {the other end,
 * seconds there and back, seconds from one to the next}, +0x38 only on that map, +0x3C not farther than that, +0x40 its depth, +0x50 it stays on
 * the map's edge, +0x51 its size does not follow the map's.
 * What is drawn: three rows of a matrix and the colour, 52 bytes.
 *
 * All of it hangs on the clock (1440 to the second), nothing on how often it is asked. */
#include "game_functions.h"
#include "math3d.h"

namespace game {

namespace {

const Addr kMap = 0x00922FA0;                                    /* +0x17E0 what a metre is on the screen, +0x17E4 the map, +0x1A50 {0, 1} */
const Addr kClock = 0x007BC650;                                  /* +0x24 the time now */
const Addr kScratch = 0x00925944;                                /* memory for the length of a function (memory_areas.h) */
const float kTick = 0.000694444461f, kHalf = 0.5f;
enum : uint32_t { kIconBytes = 68, kKindBytes = 96, kPictureBytes = 24, kQuadBytes = 52 };

PC_INLINE float larger(float a, float b) { return a > b ? a : b; }
PC_INLINE float smaller(float a, float b) { return a < b ? a : b; }
PC_INLINE float ticks(uint32_t since, uint32_t now) { return (float)(int32_t)(now - since); }

/* sine and cosine as the game works them out */
struct Turn { float sine, cosine; };
PC_INLINE Turn turnOf(float angle)
{
    const float quarters = angle * 0.6366197466850281f;
    const int32_t q = (int32_t)(quarters + __builtin_copysignf(kHalf, quarters));
    const float n = (float)q;
    const float x = mulAdd(-n, 7.549790126404332e-08f, mulAdd(-n, 1.570796251296997f, angle)), xx = x * x;
    const float even = mulAdd(mulAdd(mulAdd(xx, -0.0013602249091491103f, 0.04165669530630112f), xx, -0.4999990165233612f), xx, 1.0f);
    const float odd = mulAdd(mulAdd(mulAdd(xx, -0.0001950727018993348f, 0.00833207555115223f), xx, -0.16666652262210846f), xx * x, x);
    const float s = q & 1 ? even : odd, c = q & 1 ? odd : even;
    return Turn{q & 2 ? -s : s, (q + 1) & 2 ? -c : c};
}

/* one row of what is drawn (never -0 but in the last place) */
PC_INLINE void storeRow(Addr at, float a, float b, float d, float place)
{
    _mm_storeu_si128((__m128i*)(vm_base + at), swapWords(_mm_castps_si128(flushed(_mm_setr_ps(a + 0.0f, b + 0.0f, d + 0.0f, place)))));
}

/* what all icons of a layer have in common */
struct Map {
    Vec origin;
    float range, scale, angle, unit;
    int32_t which;                                               /* which map it is; -1: none */
    bool levels, flat;                                           /* icons above and below look different; no far and near on the large one */
};

/* a value between its own and the pulse's other end, there and back */
PC_INLINE float pulsed(ppu_context* c, Addr pulse, uint32_t phase, float now, float own)
{
    const float length = loadFloat(pulse + 4);
    if (LIKELY(!(length >= 9.999999747378752e-05f))) return own;
    const float every = loadFloat(pulse + 8);
    c->fpr[1] = mulAdd((float)phase, every * 0.003921568859368563f, now);
    c->fpr[2] = every;
    callFunction(c, func_004447C0, 0x0034DF18);
    const float at = larger(smaller((float)c->fpr[1] / length, loadFloat(kMap + 0x1A54)), loadFloat(kMap + 0x1A50));
    return mulAdd(loadFloat(pulse) - own, (kHalf - __builtin_fabsf(kHalf - at)) * 2.0f, own);
}

/* above, below or here: with some room between, so that an icon does not flicker on a stair */
PC_INLINE uint32_t levelOf(uint32_t was, float higher)
{
    switch (was) {
    case 0: return higher < -400.0f ? 2 : higher <= 400.0f ? 0 : 1;
    case 1: return higher < -400.0f ? 2 : higher >= 300.0f ? 1 : 0;
    case 2: return higher > 400.0f ? 1 : higher > -300.0f ? 0 : 2;
    }
    return was;
}

Addr scratch(ppu_context* c, Addr pair, uint32_t bytes)
{
    store32(pair, bytes);
    store32(pair + 4, 16);
    c->gpr[3] = kScratch;
    c->gpr[4] = pair;
    call(c, method(kScratch, 0), 0x0034D18C);
    return argInt(c, 3);
}

}   /* namespace */

/* 0034CE38 draws a layer (r3) into a view (r4) */
bool map_icons(ppu_context* c)
{
    const Addr layer = argInt(c, 3), view = argInt(c, 4), icons = layer + 0xA0, pictures = layer + 0xC0;
    const int32_t most = (int32_t)load32(icons + 4), pictureCount = (int32_t)load32(pictures + 4);
    if (UNLIKELY(most > 32768 || pictureCount > 4096)) return false;
    StackFrame f(c, 64);
    const Addr pair = f.room(), quadList = pair + 16, indexList = pair + 32;

    Map map = {zero(), -1.0f, 1.0f, 0.0f, loadFloat(kMap + 0x17E0), -1, true, true};
    if (const Addr at = load32(kMap + 0x17E4)) {
        map.origin = loadVec(at + 0x2C0);
        map.range = loadFloat(at + 0x2E8) * loadFloat(at + 0x2D0);
        map.which = (int32_t)load32(load32(at + 0x14) + 12);
        c->gpr[3] = at;
        callFunction(c, func_00346830, 0x0034CF9C);
        map.scale = (float)c->fpr[1];
        c->gpr[3] = at;
        callFunction(c, func_0034CDD0, 0x0034CFBC);
        map.angle = (float)c->fpr[1];
        map.levels = load8(at + 0x2EC) != 0;
        map.flat = !map.levels;
    }
    const uint32_t now = load32(kClock + 0x24);
    const float layerTime = ticks(load32(layer + 0xDC), now) * kTick;
    const __m128i bytesToWords = _mm_setr_epi8(0, -1, -1, -1, 1, -1, -1, -1, 2, -1, -1, -1, 3, -1, -1, -1);
    const auto colourAt = [&](Addr at, Vec times) {              /* four bytes, 0 .. 1 each */
        uint32_t raw;
        memcpy(&raw, vm_base + at, 4);
        return mul(mul(_mm_cvtepi32_ps(_mm_shuffle_epi8(_mm_cvtsi32_si128((int)raw), bytesToWords)), splat(0.003921568859368563f)), times);
    };
    const Vec layerColour = colourAt(layer + 0xD8, one());
    const Addr kinds = load32(load32(layer + 0x14) + 0x100), kindPictures = load32(layer + 0xB0), firstPicture = load32(pictures);
    const Turn mapTurn = turnOf(map.angle);

    c->gpr[3] = kScratch;
    callFunction(c, func_00362588, 0x0034D10C);
    /* for the game: the quads, and their numbers sorted by picture. For us: how many a picture has, where its numbers go, the depth it is
     * drawn at, and the picture of each quad. (The game had room for 288 a picture and wrote on behind that.) */
    struct Drawn { uint32_t count, next; float depth; };
    Addr quads = 0, numbers = 0;
    Drawn* drawn = 0;
    uint16_t* ofQuad = 0;
    if (LIKELY(most > 0 && pictureCount > 0)) {
        quads = scratch(c, pair, (uint32_t)most * (kQuadBytes + 4) + (uint32_t)pictureCount * (uint32_t)sizeof(Drawn));
        numbers = quads + (uint32_t)most * kQuadBytes;
        drawn = (Drawn*)(void*)(vm_base + numbers + (uint32_t)most * 4);
        ofQuad = (uint16_t*)(void*)(vm_base + numbers + (uint32_t)most * 2);
        memset(drawn, 0, (uint32_t)pictureCount * sizeof(Drawn));
    }
    uint32_t used = 0;
    int32_t last = -1;                                           /* the last icon that is there */

    for (int32_t i = 0; i < (int32_t)load32(icons + 4); i++) {
        const Addr icon = load32(icons) + (uint32_t)i * kIconBytes;
        const uint32_t flags = load8(icon + 0x40);
        if (flags & 8) continue;
        const uint32_t kindNumber = load8(icon + 0x41);
        const Addr kind = kinds + kindNumber * kKindBytes;
        const bool goes = flags & 4;

        /* coming and going */
        const Addr change = goes ? kind + 12 : kind;
        const float length = loadFloat(change + 8), age = mulAdd(ticks(load32(icon + 0x34), now), kTick, 0.0250000004f);
        const Vec colour = colourAt(icon + 0x2C, layerColour);
        float opacity = first(lane<3>(colour)), size = loadFloat(icon + 0x20);
        if (length > age) {
            float t = smaller(reciprocal(length) * age, 1.0f);
            if (!goes) t = 1.0f - t;
            opacity = mulAdd(loadFloat(change) - opacity, t, opacity);
            size = mulAdd(loadFloat(change + 4) - size, t, size);
        } else if (goes) {                                       /* it is gone: its place is free */
            c->gpr[3] = layer;
            c->gpr[4] = icon;
            callFunction(c, func_0034A358, 0x0034DE70);
            continue;
        }
        last = i;

        /* is it on this map, and with which picture? */
        const int32_t only = (int32_t)load32(kind + 0x38);
        if (only != -1 && only != map.which) continue;
        uint32_t level = 0;
        if (map.levels) {
            const uint32_t was = load32(icon + 0x38);
            level = levelOf(was, loadFloat(icon + 8) - first(lane<2>(map.origin)));
            if (level != was) store32(icon + 0x38, level);
        }
        const Addr picture = load32(kindPictures + kindNumber * 12 + level * 4);
        if (!picture) continue;
        const uint32_t number = (picture - firstPicture) / kPictureBytes;
        if (UNLIKELY(number >= (uint32_t)pictureCount)) continue;                             /* (never seen; the game would write beside its lists) */

        /* where */
        float x = loadFloat(icon), y = loadFloat(icon + 4);
        const float nearest = loadFloat(icon + 0x24), farthest = loadFloat(kind + 0x3C);
        const bool ranged = !map.flat && (nearest >= 0.0f || farthest >= 0.0f), edge = map.range >= 0.0f && load8(kind + 0x50);
        if (ranged || edge) {
            const float toX = x - first(map.origin), toY = y - first(lane<1>(map.origin)), away = lengthOf(toX * toX + toY * toY);
            if (ranged && ((farthest >= 0.0f && away > farthest) || (nearest >= 0.0f && away < nearest))) continue;
            if (edge) {
                const float part = reciprocal(larger(away, 9.999999747378752e-05f)) * smaller(away, map.range);
                x = mulAdd(part, toX, first(map.origin));
                y = mulAdd(part, toY, first(lane<1>(map.origin)));
            }
        }

        /* how */
        const uint32_t phase = load8(icon + 0x42);
        opacity = pulsed(c, kind + 0x18, phase, layerTime, opacity);
        opacity = larger(smaller(opacity, loadFloat(kMap + 0x1A54)), loadFloat(kMap + 0x1A50));
        size = pulsed(c, kind + 0x24, phase, layerTime, size);
        size *= load8(kind + 0x51) ? 1.0f : map.scale;
        const Turn turn = flags & 2 ? turnOf(loadFloat(icon + 0x28)) : mapTurn;
        const float depth = loadFloat(kind + 0x40), along = turn.cosine * size, across = turn.sine * size;

        const Addr quad = quads + used * kQuadBytes;
        storeRow(quad, along, -across, 0.0f, x * map.unit + 0.0f);
        storeRow(quad + 16, across, along, 0.0f, y * map.unit + 0.0f);
        storeRow(quad + 32, 0.0f, 0.0f, ((1.0f - turn.cosine) + turn.cosine) * size, depth);
        const __m128i bytes = _mm_cvttps_epi32(add(mul(_mm_blend_ps(colour, splat(opacity), 8), splat(255.0f)), splat(kHalf)));
        const uint32_t rgba = (uint32_t)_mm_cvtsi128_si32(_mm_shuffle_epi8(bytes, _mm_setr_epi8(0, 4, 8, 12, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1)));
        memcpy(vm_base + quad + 48, &rgba, 4);
        ofQuad[used++] = (uint16_t)number;
        drawn[number].count++;
        drawn[number].depth = depth;
    }

    /* places nobody has at the end of the list go */
    const auto resize = [&](int32_t to) {
        c->gpr[3] = icons;
        c->gpr[4] = (uint64_t)(int64_t)to;
        callFunction(c, func_004D0D40, 0x0034D498);
    };
    resize(last + 1);
    const int32_t left = (int32_t)load32(icons + 4);
    if ((int32_t)load32(layer + 0xD0) > left) store32(layer + 0xD0, (uint32_t)left);

    /* one draw a picture */
    if (used) {
        uint32_t from = 0;
        for (int32_t p = 0; p < pictureCount; p++) { drawn[p].next = from; from += drawn[p].count; }
        for (uint32_t q = 0; q < used; q++) {
            const uint16_t swapped = __builtin_bswap16((uint16_t)q);
            memcpy(vm_base + numbers + 2 * drawn[ofQuad[q]].next++, &swapped, 2);
        }
        storedPages(quads, (uint32_t)most * (kQuadBytes + 2));
        store32(quadList, quads); store32(quadList + 4, used); store32(quadList + 8, 5); store32(quadList + 12, used);
        for (int32_t p = 0; p < pictureCount; p++) {
            const Drawn d = drawn[p];
            if (!d.count) continue;
            store32(indexList, numbers + 2 * (d.next - d.count));
            store32(indexList + 4, d.count);
            c->gpr[3] = load32(pictures) + (uint32_t)p * kPictureBytes;
            c->gpr[4] = view;
            c->gpr[6] = quadList;
            c->gpr[7] = indexList;
            c->fpr[1] = d.depth;
            callFunction(c, func_00347780, 0x0034D510);
        }
    }
    c->gpr[3] = kScratch;
    callFunction(c, func_00362820, 0x0034D550);
    return true;
}

}   /* namespace game */
