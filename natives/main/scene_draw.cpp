/* The frame's picture begins: everything at work in the scene is asked, once for every view, what it wants drawn.
 *
 * The views are the cameras (the picture, a mirror, ...). The asking goes through a table of methods for each thing and view, then for an effect
 * through another one for each of its emitters, and in nearly all views but the picture's the emitter only finds that it is not meant.
 * An emitter that is drawn looked for its surface by its name, letter by letter through the C library, anew in each view and frame. Here the
 * emitters' classes are known, so that those with nothing to say to a view are passed over; names are compared 16 letters at once; what comes
 * next in the lists is fetched ahead.
 *
 *
 *   PS3_PC_FX_WHERE=1   a diagnosis: every 600 frames, which kind of emitter was drawn into which of the picture's buffers how often. The
 *                       particle buffer is laid over the scene at the end, the light buffer is the scene itself (docs/RESOLUTION.md).
 *
 * LIMITS: none. */
#include <stdio.h>
#include <stdlib.h>
#include "game_functions.h"

namespace game {

namespace {

enum : uint32_t {
    /* a view: +0x284 what it is for (1 the picture, 2 and 4 shadows), +0x2E4 the next one, +0x2EC the next one of the shadows' */
    kUse = 0x284, kNextView = 0x2E4, kNextShadow = 0x2EC, kPicture = 1, kShadows = 6,
    /* from the scene: the things at work (two lists), the first view, two marks of the frame */
    kFirstList = 0x10000 - 18452, kSecondList = 0x10000 - 18472, kViews = 0x10000 - 18500, kCells = 0x10000 - 18304, kLate = 0x10000 - 0x4948,
    kFrame = 0x10000 - 0x4944, kRecorder = 0x10000 - 18752,
    /* an effect: a thing at work is 0x100 inside of it; an emitter */
    kInEffect = 0x100, kEmitters = 0x170, kNextEmitter = 0x68, kForm = 0x14,
    /* methods: a thing's, an emitter's, a view's */
    kAsk = 8, kDraw = 0x28, kAddSurface = 0x54,
};
const Addr kShadowViews = 0x00914DC4, kMainView = 0x00914DBC;
const Addr kFade = 0x00905D60, kSky = 0x007CD4B0, kClears = 0x008FA160, kStates = 0x007D2F00;
const Addr kPassNames = 0x0078F1E8;                              /* by an emitter's pass: "draw_to_light_buffer", ... */
const Addr kLightAdd = 0x005B0420, kLightOver = 0x005B0448, kParticleOver = 0x005B0478;      /* names of passes with another way to blend */

PC_INLINE uint8_t smallLetter(uint8_t c) { return (uint8_t)(c - 65) <= 25 ? c + 32 : c; }
PC_INLINE __m128i smallLetters(__m128i v)
{
    const __m128i capital = _mm_and_si128(_mm_cmpgt_epi8(v, _mm_set1_epi8(64)), _mm_cmpgt_epi8(_mm_set1_epi8(91), v));
    return _mm_add_epi8(v, _mm_and_si128(capital, _mm_set1_epi8(32)));
}
/* are two names the same but for capital letters? */
bool sameName(Addr a, Addr b)
{
    for (;;) {
        if (LIKELY((a & 4095) <= 4080 && (b & 4095) <= 4080)) {
            const __m128i x = _mm_loadu_si128((const __m128i*)(vm_base + a)), y = _mm_loadu_si128((const __m128i*)(vm_base + b));
            const uint32_t differ = (uint32_t)_mm_movemask_epi8(_mm_cmpeq_epi8(smallLetters(x), smallLetters(y))) ^ 0xFFFF;
            const uint32_t ends = (uint32_t)_mm_movemask_epi8(_mm_cmpeq_epi8(x, _mm_setzero_si128()));
            if (differ) return (ends & (differ - 1) & ~differ) != 0;      /* (an end before the first difference) */
            if (ends) return true;
            a += 16; b += 16;
        } else {
            const uint8_t x = load8(a++);
            if (smallLetter(x) != smallLetter(load8(b++))) return false;
            if (!x) return true;
        }
    }
}

/* the first of a model's surfaces (+0x88 {surfaces, how many}) with this name, or 0 */
Addr surfaceNamed(Addr model, Addr name)
{
    const Addr surfaces = load32(model + 0x88);
    for (int32_t k = 0, n = (int32_t)load32(model + 0x8C); k < n; k++) {
        const Addr surface = load32(surfaces + (uint32_t)k * 4), file = load32(surface + 0x10), at = load32(file + 4);
        if (sameName(at ? at + file : 0, name)) return surface;
    }
    return 0;
}

/* PS3_PC_FX_WHERE: a surface is named after the buffer it goes to */
bool whereAsked() { const char* e = getenv("PS3_PC_FX_WHERE"); return e && *e == '1'; }
const bool s_where = whereAsked();                                 /* (at the module's start: it has no locks for a first use) */
struct Place { uint32_t kind, count; char buffer[56]; };
Place s_places[48];
uint32_t s_placeCount = 0, s_whereFrames = 0;

const char* kindName(uint32_t draw)
{
    switch (draw) {
    case 0x00227FE0: return "arcs";
    case 0x00238D68: return "sparks";
    case 0x00221F90: return "particles";
    case 0x0022AFD0: return "decals";
    case 0x00230C08: return "pieces";
    }
    return "others";
}
void notePlace(Addr emitter, Addr surface)
{
    const uint32_t kind = method(emitter, kDraw).code;
    const Addr file = surface ? load32(surface + 0x10) : 0, at = file ? load32(file + 4) : 0;
    char buffer[sizeof s_places[0].buffer] = "(no name)";
    if (at) {
        uint32_t n = 0;
        for (; n + 1 < sizeof buffer; n++) { const char ch = (char)load8(at + file + n); if (ch < 32 || ch > 126) break; buffer[n] = ch; }
        buffer[n] = 0;
    }
    uint32_t i = 0;
    while (i < s_placeCount && (s_places[i].kind != kind || strcmp(s_places[i].buffer, buffer))) i++;
    if (i == sizeof s_places / sizeof s_places[0]) return;
    if (i == s_placeCount) { s_placeCount++; s_places[i] = {kind, 0, {}}; memcpy(s_places[i].buffer, buffer, sizeof buffer); }
    s_places[i].count++;
}
void tellPlaces()
{
    if (++s_whereFrames < 600) return;
    for (uint32_t i = 0; i < s_placeCount; i++)
        if (s_places[i].count) fprintf(stderr, "[fx-where] %s (%08X) -> %s: %.2f a frame\n", kindName(s_places[i].kind), s_places[i].kind, s_places[i].buffer,
                                       (double)s_places[i].count / s_whereFrames);
    s_whereFrames = s_placeCount = 0;
}

/* which surface of its material an emitter is drawn with: the one for the pass it belongs to */
Addr surfaceOfPass(Addr emitter, Addr material)
{
    const Addr model = load32(material + 0x14);
    if ((int32_t)load32(model + 0x8C) > 1) {
        const Addr form = load32(emitter + kForm);
        const uint32_t pass = load32(form + 0xEC), blend = load32(form + 0xF0);
        const Addr special = pass == 0 ? (blend == 1 ? kLightAdd : blend == 2 ? kLightOver : 0) : pass == 1 && blend == 2 ? kParticleOver : 0;
        if (special) if (const Addr surface = surfaceNamed(model, special)) return surface;
        if (const Addr surface = surfaceNamed(model, load32(kPassNames + pass * 4))) return surface;
    }
    return load32(load32(model + 0x88));
}
Addr emitterSurface(Addr emitter, Addr material)
{
    const Addr surface = surfaceOfPass(emitter, material);
    if (UNLIKELY(s_where)) notePlace(emitter, surface);
    return surface;
}

/* an effect in one view: its emitters add their surfaces */
void drawEffect(ppu_context* c, Addr effect, Addr view)
{
    const uint32_t use = load32(view + kUse);
    for (Addr emitter = load32(effect + kEmitters); emitter; emitter = load32(emitter + kNextEmitter)) {
        prefetch(load32(emitter + kNextEmitter));
        const Method draw = method(emitter, kDraw);
        uint32_t material = 0;
        switch (draw.code) {
        case 0x00227FE0: material = 0x130; break;                /* arcs */
        case 0x00238D68: material = 0x18C; break;                /* sparks */
        case 0x00221F90: case 0x0022AFD0: if (!(use & kPicture)) continue; break;      /* particles, decals */
        case 0x00230C08: if (!(use & (kPicture | kShadows))) continue; break;          /* pieces */
        case 0x004A9D18: continue;                               /* nothing to see */
        }
        c->gpr[3] = emitter;
        c->gpr[4] = view;
        if (!material) { call(c, draw, 0x0021A660); continue; }
        if (!(use & kPicture)) continue;
        const Addr from = load32(load32(emitter + kForm) + material);
        c->gpr[3] = view; c->gpr[4] = emitterSurface(emitter, from); c->gpr[5] = 0; c->gpr[6] = from; c->gpr[7] = 0; c->gpr[8] = emitter;
        call(c, method(view, kAddSurface), 0x00228070);
    }
}

/* A list of things at work {things, how many} with gaps; each knows its place in it (+4). A gap is closed with the last one. */
void askThings(ppu_context* c, Addr list, Addr firstView)
{
    for (uint32_t i = 0;; i++) {
        uint32_t count = load32(list + 4);
        const Addr things = load32(list);
        if ((int32_t)count <= (int32_t)i) return;
        Addr thing = load32(things + i * 4);
        if (UNLIKELY(!thing)) {
            const uint32_t had = count;
            while (count && !load32(things + count * 4 - 4)) count--;
            if (count != had) store32(list + 4, count);
            if ((int32_t)count <= (int32_t)i) return;
            thing = load32(things + count * 4 - 4);
            store32(things + i * 4, thing);
            store32(thing + 4, i);
            store32(list + 4, --count);
        }
        if (i + 5 < count) {
            prefetch(load32(things + i * 4 + 20));
            const Addr later = load32(things + i * 4 + 8);       /* fetched three things ago */
            if (later && load32(load32(load32(later) + kAsk)) == 0x004ACF10) prefetch(load32(later - kInEffect + kEmitters));
            else prefetch(later + 64);
            if (const Addr soon = load32(things + i * 4 + 16)) prefetch(soon - kInEffect + kEmitters);
        }
        for (Addr view = load32(firstView); view; view = load32(view + kNextView)) {
            const Method ask = method(thing, kAsk);
            if (ask.code == 0x004ACF10) { drawEffect(c, thing - kInEffect, view); continue; }
            c->gpr[3] = thing; c->gpr[4] = view;
            call(c, ask, 0x0024B918);
        }
    }
}

struct Calls {                                                   /* functions of the game, one after the other */
    ppu_context* c;
    void operator()(void (*f)(ppu_context*), uint32_t from, uint32_t a) const { c->gpr[3] = a; callFunction(c, f, from); }
    void operator()(void (*f)(ppu_context*), uint32_t from, uint32_t a, uint64_t b) const { c->gpr[4] = b; (*this)(f, from, a); }
    void operator()(void (*f)(ppu_context*), uint32_t from, uint32_t a, uint64_t b, uint64_t d) const { c->gpr[5] = d; (*this)(f, from, a, b); }
};
PC_INLINE uint64_t wide(uint32_t v) { return (uint64_t)(int64_t)(int32_t)v; }

}   /* namespace */

/* 0025B7D8 a model's surface by its name (model, name) -> surface or 0 */
bool surface_by_name(ppu_context* c) { returnAddr(c, surfaceNamed(argInt(c, 3), argInt(c, 4))); return true; }

/* 0021A4E0 the surface for an emitter (emitter, material) -> surface */
bool emitter_surface(ppu_context* c) { returnAddr(c, emitterSurface(argInt(c, 3), argInt(c, 4))); return true; }

/* 0021A610 an effect in a view (effect, view) */
bool effect_draw(ppu_context* c) { drawEffect(c, argInt(c, 3), argInt(c, 4)); return true; }

/* 0024B2B0 the scene's draw (scene) */
bool scene_draw(ppu_context* c)
{
    const Addr scene = argInt(c, 3), views = scene + kViews, cells = scene + kCells;
    const Calls run = {c};
    if (UNLIKELY(s_where)) tellPlaces();
    run(func_00184518, 0x0024B2F4, 0x008EB1E0);                  /* a film hides everything? */
    if (argInt(c, 3) & 0xFF) { run(func_000FF458, 0x0024B310, kStates, 1); return true; }

    setVec(c, 2, loadVec(load32(kSky + 0x1A50) + 0xB0));
    run(func_0024E790, 0x0024B368, kFade);
    if (__builtin_fabsf(loadFloat(kFade + 12) - 1.0f) < 0.003921568859368563f) {      /* faded out: nothing to see */
        run(func_0024DFB0, 0x0024B3B0, kFade);
        run(func_0023FE78, 0x0024B3BC, kClears);
        return true;
    }
    run(func_002501B8, 0x0024B410, cells);
    store8(scene + kLate, 0);
    store8(0x008E9734, 0);
    store32(scene + kFrame, load32(scene + kFrame) + 1);
    run(func_0024A888, 0x0024B438, scene);

    const Addr first = load32(views);
    if (first) copyMatrix(0x008FA720 + 304, first + 304);
    for (Addr v = first; v; v = load32(v + kNextView)) {
        run(func_003377F8, 0x0024B4A4, v + 0x800);
        run(func_00045608, 0x0024B4B4, v + 0x82C);
    }
    run(func_00257F90, 0x0024B4D8, load32(kMainView));
    for (Addr v = load32(views); v; v = load32(v + kNextView)) run(func_00252538, 0x0024B4F8, cells, v);
    for (Addr v = load32(views); v; v = load32(v + kNextView)) run(func_00194C68, 0x0024B524, v + 0x850);
    askThings(c, scene + kFirstList, views);

    for (Addr s = load32(kShadowViews); s; s = load32(s + kNextShadow)) {
        const uint32_t use = load32(s + kUse);
        run(func_002505A0, 0x0024B680, cells, s, !(use & kPicture) && (use & kShadows) ? 2 : 0);
    }
    for (Addr s = load32(kShadowViews); s; s = load32(s + kNextShadow)) run(func_000B2468, 0x0024B6B8, s + 0x380, wide(load32(s + 0x8B8)));
    run(func_004B4230, 0x0024B6D4, kShadowViews);
    askThings(c, scene + kSecondList, views);
    {
        StackFrame frame(c, 32);
        run(func_000B78D0, 0x0024B7E4, frame.room());
        run(func_000B8D70, 0x0024B7F4, kSky, frame.room());
        for (Addr v = load32(views); v; v = load32(v + kNextView)) run(func_003325C0, 0x0024B810, v);
        for (Addr v = load32(views); v; v = load32(v + kNextView)) run(func_00332540, 0x0024B840, v);
        run(func_000B7910, 0x0024B860, frame.room());
    }
    if (load8(scene + kLate)) { c->gpr[6] = wide(load32(scene + kFrame)); run(func_002A49A0, 0x0024B944, scene + kRecorder, 0x00915C4C, 0); }
    run(func_000FF458, 0x0024B880, kStates, 1);
    run(func_0024DFB0, 0x0024B88C, kFade);
    run(func_0023FE78, 0x0024B898, kClears);
    return true;
}

}   /* namespace game */
