/* The effects' step: once a frame every effect that is near enough goes one step on: its emitters follow what it hangs on, make new
 * particles when it is time, and are taken away when they are done.
 *
 * An effect is in one of three lists by its distance: near ones, ones that have gone out of reach since the last frame, and ones that have to
 * be asked. What the game did for each: a walk that closes the gaps of the list through calls for every entry; where the effect is, which it
 * asked of all of them and used only for the last list; a chain of three calls for each emitter to learn that nothing has begun or ended; the
 * whole matrix of the effect for a position. Here the lists are walked in place, the next effects are fetched ahead, and an emitter
 * between two events costs a comparison. The events themselves and the particles are left to where they are.
 *
 * LIMITS: none; a frame without time (the game stands still) is the game's own. */
#include "game_functions.h"
#include "scene_nodes.h"

namespace game {

namespace {

enum : uint32_t {
    /* an effect */
    kForm = 0x14, kActive = 0x100, kActiveAt = 0x104, kEntry = 0x110, kEntryAt = 0x118, kPlace = 0x150, kEmitters = 0x170, kParent = 0x178, kJoint = 0x17C,
    kAmount = 0x1A0, kPhase = 0x1A4, kPlaceIsWorld = 0x1AC, kMayBegin = 0x1AD, kOwnMatrix = 0x1AE, kAlive = 0x1B0, kWorld = 0xB0,
    /* an emitter: +0x14 its form, +0x20 where it is, +0x30 its sound, +0x34 the effect, +0x3C when its phase began, +0x40 the phase, +0x44 births left
     * over or how long to wait, +0x48 births a second */
    kEmitterPlace = 0x20, kSound = 0x30, kEffect = 0x34, kBegan = 0x3C, kPhaseAt = 0x40, kLeft = 0x44, kRate = 0x48, kStays = 0x65, kNextEmitter = 0x68,
    /* its methods */
    kStep = 0x14, kBirths = 0x1C, kMove = 0x24, kLeaves = 0x2C, kStops = 0x30,
};
const Addr kClock = 0x007BC650;                                  /* +4 now, in 1/1440 s; +8 the frame, in seconds */
const Addr kActiveList = 0x00914DD8;                             /* {effects at work, how many, kind, room} */
const Addr kCamera = 0x00914DBC;
const Addr kWalks = 0x009B6CC8;                                  /* the walks over emitters under way: who takes one away moves them on */
const Addr kSpace = 0x00907F50;                                  /* all things that are asked for by distance */

/* Has a node joints of its own (their matrices at +0xF8)? A method says which class it is, a constant for each table of methods, so
 * the answer is kept: table << 32 | 1 yes / 2 no */
uint64_t s_jointed[256];
bool jointed(ppu_context* c, Addr node)
{
    const Addr table = load32(node);
    uint64_t* const kept = &s_jointed[table >> 3 & 255];
    const uint64_t known = __atomic_load_n(kept, __ATOMIC_RELAXED);
    if (LIKELY(known >> 32 == table)) return known & 1;
    c->gpr[3] = node;
    call(c, method(node, 8), 0x0021D27C);
    const uint32_t kind = load32(argInt(c, 3) + 4);
    const bool yes = kind - 4 <= 100;
    __atomic_store_n(kept, (uint64_t)table << 32 | (yes ? 1 : 2), __ATOMIC_RELAXED);
    return yes;
}

/* where an effect is in the world */
Vec effectPlace(ppu_context* c, Addr effect)
{
    const Vec own = loadVec(effect + kPlace);
    if (load8(effect + kPlaceIsWorld)) return own;
    Addr matrix = effect + kWorld;
    if (const Addr parent = load32(effect + kParent)) {
        const int32_t joint = (int32_t)load32(effect + kJoint);
        if (LIKELY(jointed(c, parent))) {
            if (UNLIKELY(g_poseRate != 0)) pose_asked(parent, joint, POSE_EFFECT);
            matrix = jointMatrix(parent, joint);
        }
        else {
            StackFrame frame(c, 64);
            c->gpr[3] = frame.room(); c->gpr[4] = parent;
            callFunction(c, func_003576C8, 0x0021D2A4);
            const Mat4 m = loadMat4(frame.room());
            return flushed(transform(ready(m), m.pos, own));
        }
    } else if (!load8(effect + kOwnMatrix)) return own;
    const Mat4 m = loadMat4(matrix);
    return flushed(transform(ready(m), m.pos, own));
}

/* A list of things with gaps {things, how many}: each thing knows its place in it (+8). The walk closes the gaps behind it; things may leave or come
 * at the end meanwhile. */
struct Walk {
    ppu_context* c;
    Addr list;
    int32_t at, kept;
    Addr next()
    {
        const Addr things = load32(list);
        const int32_t count = (int32_t)load32(list + 4);
        Addr thing = 0;
        while (at < count && !(thing = load32(things + (uint32_t)at * 4))) at++;
        if (!thing) {
            if (LIKELY(kept <= count)) store32(list + 4, (uint32_t)kept);
            else { c->gpr[3] = list; c->gpr[4] = (uint64_t)(int64_t)kept; callFunction(c, func_0049ACD8, 0x00189AEC); }
            return 0;
        }
        if (at + 3 < count) {
            const Addr later = load32(things + (uint32_t)at * 4 + 12) - kEntry;
            prefetch(later + kForm); prefetch(later + kActive); prefetch(later + kPlace); prefetch(later + kEmitters); prefetch(later + kPlaceIsWorld);
        }
        if (at != kept) { store32(thing + 8, (uint32_t)kept); store32(things + (uint32_t)kept * 4, thing); }
        at++; kept++;
        return thing;
    }
};

/* into the list of effects at work, and out of it */
void begin(ppu_context* c, Addr effect)
{
    if ((int32_t)load32(effect + kActiveAt) >= 0) return;
    const uint32_t count = load32(kActiveList + 4);
    store32(effect + kActiveAt, count);
    if (UNLIKELY((int32_t)load32(kActiveList + 12) < (int32_t)count + 1)) {
        c->gpr[3] = kActiveList; c->gpr[4] = (uint64_t)(int64_t)(int32_t)(count + 1);
        callFunction(c, func_004833D0, 0x0021D5C8);
    }
    store32(load32(kActiveList) + count * 4, effect + kActive);
    store32(kActiveList + 4, count + 1);
}
void end(Addr effect)
{
    const int32_t at = (int32_t)load32(effect + kActiveAt);
    if (at < 0) return;
    store32(effect + kActiveAt, 0xFFFFFFFFu);
    store32(load32(kActiveList) + (uint32_t)at * 4, 0);
}
void tellEmitters(ppu_context* c, Addr effect, uint32_t slot, uint32_t from)
{
    for (Addr emitter = load32(effect + kEmitters); emitter; emitter = load32(emitter + kNextEmitter)) {
        c->gpr[3] = emitter;
        call(c, method(emitter, slot), from);
    }
}
void stopEmitters(ppu_context* c, Addr effect) { if (load8(effect + kAlive)) tellEmitters(c, effect, kStops, 0x0021965C); }

/* An emitter's phases (its form's +0xA0: {phases, how many}, 16 bytes each: what, _, _, how long, < 0 for ever). -> is it still in one? */
bool emitterPhases(ppu_context* c, Addr emitter)
{
    const Addr form = load32(emitter + kForm), phases = form + 0xA0;
    int32_t at = (int32_t)load32(emitter + kPhaseAt);
    if ((int32_t)load32(phases + 4) <= at) return false;
    /* how many it makes may hang on the way it looks, or on the level of detail: the game's */
    const bool plain = !(load32(form + 0x7C) == 2 && load8(form + 0x104)) && load32(form + 0x118) == 0xFFFFFFFFu;
    while (plain) {
        const Addr phase = load32(phases) + (uint32_t)at * 16;
        const uint32_t what = load32(phase);
        const float since = (float)(int32_t)(load32(kClock + 4) - load32(emitter + kBegan)) * 0.0006944444612599909f;
        bool over = true;
        if (what == 2) {                                         /* waits */
            if (loadFloat(emitter + kLeft) > since) return true;
        } else if (what == 1) {                                  /* so many a second */
            const float fresh = loadFloat(emitter + kRate) * loadFloat(kClock + 8);
            const float births = (float)((double)loadFloat(load32(emitter + kEffect) + kAmount) * fresh + loadFloat(emitter + kLeft));
            if (UNLIKELY(!(__builtin_fabsf(births) < 1.0e9f))) break;
            const int32_t whole = (int32_t)births;
            storeFloat(emitter + kLeft, births - (float)whole);
            c->gpr[3] = emitter; c->gpr[4] = (uint64_t)(int64_t)whole;
            call(c, method(emitter, kBirths), 0x0021FA44);
            const float lasts = loadFloat(phase + 12);
            over = !(lasts < 0.0f) && since >= lasts;
        } else break;
        if (over) { c->gpr[3] = emitter; callFunction(c, func_0021C110, 0x0021F6C0); }
        const int32_t now = (int32_t)load32(emitter + kPhaseAt);
        if (now == at) return true;
        at = now;
        if ((int32_t)load32(phases + 4) <= at) return false;
    }
    c->gpr[3] = emitter;
    callFunction(c, func_0021F4B8, 0x0021FD84);
    return (argInt(c, 3) & 0xFF) != 0;
}

/* One emitter, one step. what: 1 it may begin new things, 2 it goes when it has nothing left. *alive: it has something in the air; *waits: it will have */
void stepEmitter(ppu_context* c, Addr emitter, uint32_t what, uint8_t* alive, uint8_t* waits)
{
    const bool busy = (what & 1) && emitterPhases(c, emitter);
    const bool sounds = load32(emitter + kSound) != 0;
    if (sounds) storeVec(emitter + kEmitterPlace, effectPlace(c, load32(emitter + kEffect)));
    c->gpr[3] = emitter;
    call(c, method(emitter, kMove), 0x0021FC44);
    const uint8_t left = (uint8_t)c->gpr[3];
    if (const Addr sound = sounds ? load32(emitter + kSound) : 0) {      /* the sound goes along */
        const Addr place = sound + 0x28;
        const uint32_t state = load32(sound + 0xB0);
        const Vec at = loadVec(emitter + kEmitterPlace);
        if ((state & 15) != 1) {
            store32(sound + 0xB0, (state & ~15u) | 1);
            c->gpr[3] = sound;
            callFunction(c, func_002881D0, 0x0021FC7C);
        }
        const Vec off = absolute(sub(loadPoint(place), at));
        if ((_mm_movemask_ps(_mm_cmplt_ps(off, splat(9.99999975e-05f))) & 7) != 7) {
            storeFloat(place, _mm_cvtss_f32(at)); storeFloat(place + 4, _mm_cvtss_f32(lane<1>(at))); storeFloat(place + 8, _mm_cvtss_f32(lane<2>(at)));
            if ((int32_t)load32(sound + 0x18) > 0) {
                c->gpr[3] = kSpace; c->gpr[4] = sound + 0x14;
                callFunction(c, func_0018A058, 0x0021FE20);
            }
        }
    }
    if (busy) *waits = load8(emitter + kStays) == 0;
    else {
        *waits = 0;
        if (!left && (what & 2)) { c->gpr[3] = emitter; callFunction(c, func_0021AE98, 0x0021FD74); }
    }
    *alive = left;
}

/* all emitters of an effect; an effect that has none left goes */
void stepEffect(ppu_context* c, Addr effect)
{
    const uint32_t phase = load32(effect + kPhase);
    uint32_t what = phase == 0 ? 3 : phase != 2;
    if (load8(effect + kPlaceIsWorld) && !load8(effect + kMayBegin)) what &= ~1u;
    bool stays = false;
    uint8_t any = 0;
    {
        StackFrame frame(c, 16);
        const Addr walk = frame.room();                          /* {where the next one's address is, the walk around this one} */
        store32(walk, effect + kEmitters);
        store32(walk + 4, load32(kWalks));
        store32(kWalks, walk);
        while (const Addr emitter = load32(load32(walk))) {
            store32(walk, emitter + kNextEmitter);
            const Method step = method(emitter, kStep);
            uint8_t alive, waits;
            if (LIKELY(step.code == 0x0021FB90)) stepEmitter(c, emitter, what, &alive, &waits);
            else {
                c->gpr[3] = emitter; c->gpr[4] = what; c->gpr[5] = walk + 8; c->gpr[6] = walk + 9;
                call(c, step, 0x0021B150);
                alive = load8(walk + 8); waits = load8(walk + 9);
            }
            stays |= alive || waits;
            if (!any) any = alive;
        }
        if (LIKELY(load32(kWalks) == walk)) store32(kWalks, load32(walk + 4));
        else { c->gpr[3] = walk; callFunction(c, func_004ACCB8, 0x0021B1B8); }
    }
    store8(effect + kAlive, any);
    if (load32(effect + kPhase) == 1) store32(effect + kPhase, 2);
    if (!stays) { c->gpr[3] = effect; callFunction(c, func_00219908, 0x0021B228); }
    if (!load32(effect + kEmitters)) { c->gpr[3] = effect; callFunction(c, func_0021AFC8, 0x0021B1E8); }
}

}   /* namespace */

/* 0021D210 where an effect is -> v2 */
bool effect_place(ppu_context* c)
{
    setVec(c, 2, effectPlace(c, argInt(c, 3)));
    return true;
}

/* 0021FB90 an emitter's step (emitter, what it may do, out: alive, out: waits) */
bool emitter_step(ppu_context* c)
{
    const Addr aliveAt = argInt(c, 5), waitsAt = argInt(c, 6);
    uint8_t alive, waits;
    stepEmitter(c, argInt(c, 3), argInt(c, 4), &alive, &waits);
    store8(aliveAt, alive);
    store8(waitsAt, waits);
    return true;
}

/* 0021D4B0 the effects' step (their manager) */
bool effects_step(ppu_context* c)
{
    const Addr self = argInt(c, 3), space = self + 48;
    if (!(loadFloat(kClock + 8) > 0.0f)) return false;
    callFunction(c, func_0021C9F0, 0x0021D4F4);
    const Addr camera = load32(kCamera);
    const Vec eye = camera ? loadVec(camera + 0xA0) : zero();
    c->gpr[3] = space;
    setVec(c, 2, eye);
    callFunction(c, func_0018A148, 0x0021D540);

    Walk near = {c, space + 36, 0, 0};
    while (const Addr entry = near.next()) {
        const Addr effect = entry - kEntry;
        begin(c, effect);
        stepEffect(c, effect);
    }
    Walk gone = {c, space + 52, 0, 0};
    while (const Addr entry = gone.next()) {
        const Addr effect = entry - kEntry;
        end(effect);
        if (load8(load32(effect + kForm) + 0x13A)) {             /* it does not last */
            tellEmitters(c, effect, kLeaves, 0x002196DC);
            store8(effect + kAlive, 0);
        }
        if (load8(effect + kAlive)) stopEmitters(c, effect);
        else {
            const uint32_t at = load32(entry + 8);
            store32(entry + 8, 0xFFFFFFFFu);
            store32(load32(space + 52) + at * 4, 0);
        }
    }
    Walk asked = {c, space + 68, 0, 0};
    while (const Addr entry = asked.next()) {
        const Addr effect = entry - kEntry, form = load32(effect + kForm);
        bool far = false;
        if (load32(form + 0x12C) == 1) {
            const Vec off = sub(effectPlace(c, effect), eye);
            const float reach = loadFloat(form + 0x114);
            far = dot3f(off, off) >= reach * reach;
        }
        if (far) { end(effect); stopEmitters(c, effect); }
        else { begin(c, effect); stepEffect(c, effect); }
    }
    return true;
}

}   /* namespace game */
