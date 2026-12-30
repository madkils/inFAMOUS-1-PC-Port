/* The game's scripts: what the designers wrote for missions, people and things, translated to a small machine's instructions.
 * This is that machine as PC code (000DF220), and the search for a running script by its number (000DB480).
 *
 * A running script has a stack, a chain of scopes with its variables, and a list of the calls it is in. An instruction is a
 * word {what, a, b, c}, for some with more words behind it. The operands stand on the stack below its top, with a place for
 * the result below them; an instruction before it has made room and one after it takes the operands away.
 *
 * The machine keeps where it is in the script and the stack's top at hand; the script's own fields are brought up to date
 * before any of the game's code runs, and read again after it. Only then can the script have been stopped or told to wait,
 * so only then is that asked.
 *
 * Stack and variables may hold references (kinds, below). A list beside each of them says where, in the order of their
 * places. Counting references up and down is done here; what happens when the last one goes is left to the game's code.
 *
 * An instruction that is not known here is left to the game's version, which goes on from it to the script's next pause: all of
 * the machine's state stands in the script. PS3_PC_MAIN1_OFF=000DF220 leaves everything to it. */
#include <stdio.h>

#include "game_functions.h"
#include "math3d.h"

namespace game {
namespace {

/* ---- the game's data ---- */
constexpr Addr kRunning = 0x007BBB90;           /* the scripts at work just now, each started by the one before: {list, how many} */
constexpr Addr kFreeScopes = 0x009B6ADC;        /* the pool scopes come from: +20 the free ones, +3C how many are in use */
constexpr Addr kNewestNumber = 0x007D1E00;      /* the number the next script gets, then the first and the last script */
constexpr Addr kClasses = 0x0074FB1C;           /* the game's classes, 72 bytes each: +8 the last one derived from it */
constexpr uint32_t kThingClass = 2;             /* what stands in the world */

enum : uint32_t {                               /* a running script */
    kProgram = 0x04, kOwnProgram = 0x0C, kNext = 0x10,
    kStack = 0x14, kStackSize = 0x18, kStackRoom = 0x20, kArguments = 0x24, kTop = 0x28, kArgumentsEnd = 0x2C, kOwned = 0x30, kLine = 0x44,
    kScope = 0x48, kCalls = 0x4C, kCallCount = 0x50, kCallRoom = 0x58, kPrograms = 0x5C, kProgramCount = 0x60,
    kState = 0x6C, kNumber = 0x78, kFault = 0x7C, kAwaitedAt = 0x80, kAwaitedType = 0x84, kNextScript = 0x88, kPreviousScript = 0x8C
};
enum : uint32_t { kRuns = 1, kWaits = 3, kCalled = 4, kEnded = 5 };                      /* its state */
enum : uint32_t { kCallBytes = 24, kCallLine = 0, kCallScope = 4, kCallTop = 8, kCallArguments = 12, kCallArgumentsEnd = 16, kCallReturn = 20 };
enum : uint32_t {                               /* a scope (0: how many hold it) */
    kParent = 0x0C, kNames = 0x10, kScopeProgram = 0x14, kScopeOwned = 0x18, kVariables = 0x2C, kVariablesUsed = 0x34
};
enum : uint32_t { kPlaces = 4, kPlaceCount = 8, kPlaceRoom = 16 };                         /* a list of references: what its places count from, {place, kind}, how many, room for */
enum : uint32_t { kElements = 0, kCount = 4, kType = 8, kListHolders = 12 };               /* a list as a value */
enum : uint32_t { kNone = 0, kList = 1, kThing = 2, kWatched = 3, kAnything = 4, kFunction = 5, kText = 6, kBound = 7 };       /* what a reference is */

/* ---- types: 16 bits; 8000 a list, 1xxx an enumeration, 2xxx a class, else one of these ---- */
constexpr uint8_t kSizes[20] = {0, 1, 4, 4, 16, 16, 64, 4, 4, 16, 16, 16, 0, 4, 16, 4, 8, 0, 4, 4};
constexpr uint32_t kVoidType = 0, kAnyType = 16, kFunctionType = 14, kTextType = 18, kBoundType = 19;

PC_INLINE uint32_t sizeOf(uint32_t type)
{
    if (type & 0x8000) return 4;
    const uint32_t family = type >> 12 & 3, low = type & 0xFFF;
    return family == 0 ? low < 20 ? kSizes[low] : 0 : family == 3 ? 0 : 4;
}
PC_INLINE uint32_t alignmentOf(uint32_t type)
{
    if (type & 0x8000) return 4;
    const uint32_t family = type >> 12 & 3, low = type & 0xFFF;
    if (family) return family == 3 ? 0 : 4;
    return low > 19 ? 0 : 0xDE18Cu >> low & 1 ? 4 : 0xE70u >> low & 1 ? 16 : low == 1 ? 1 : 0;
}
/* how much of it a field of the game's objects takes: a point there has no fourth number */
PC_INLINE uint32_t fieldBytes(uint32_t type)
{
    if (!(type >> 12 & 3) && (type & 0xFFF) <= 11) {
        if (0xA30u >> (type & 0xFFF) & 1) return 12;
        if ((type & 0xFFF) == 10) return 8;
    }
    return sizeOf(type);
}
PC_INLINE uint32_t kindOf(uint32_t type)
{
    if (type & 0x8000) return kList;
    if ((type >> 12 & 3) == 2) {
        const int32_t id = (int32_t)(type & 0xFFF);
        if (id >= (int32_t)kThingClass && (int32_t)load32(kClasses + kThingClass * 72 + 8) >= id) return kWatched;
        return (int32_t)load32(kClasses + 8) >= id ? kThing : kNone;
    }
    return type == kAnyType ? kAnything : type == kFunctionType ? kFunction : type == kTextType ? kText : type == kBoundType ? kBound : kNone;
}
constexpr uint32_t kKindBytes[8] = {0, 4, 4, 4, 8, 16, 4, 4};

/* ---- memory ---- */
/* up to 255 bytes that may lie over each other */
__attribute__((noinline)) void copyMore(Addr to, Addr from, uint32_t bytes)
{
    uint8_t b[256];
    if (!bytes) return;
    uint32_t k = 0;
    for (; k + 16 <= bytes; k += 16) _mm_storeu_si128((__m128i*)(b + k), _mm_loadu_si128((const __m128i*)(vm_base + from + k)));
    for (; k + 4 <= bytes; k += 4) { uint32_t v; memcpy(&v, vm_base + from + k, 4); memcpy(b + k, &v, 4); }
    for (; k < bytes; k++) b[k] = load8(from + k);
    if (UNLIKELY(!plainPages(to, bytes))) {
        for (k = 0; k < bytes; k++) store8(to + k, b[k]);
        return;
    }
    for (k = 0; k + 16 <= bytes; k += 16) _mm_storeu_si128((__m128i*)(vm_base + to + k), _mm_loadu_si128((const __m128i*)(b + k)));
    for (; k + 4 <= bytes; k += 4) { uint32_t v; memcpy(&v, b + k, 4); memcpy(vm_base + to + k, &v, 4); }
    for (; k < bytes; k++) *(volatile uint8_t*)(vm_base + to + k) = b[k];
    storedPages(to, bytes);
}
PC_INLINE void copyBytes(Addr to, Addr from, uint32_t bytes)
{
    if (LIKELY(bytes == 4)) store32(to, load32(from));
    else copyMore(to, from, bytes);
}
void clearBytes(Addr at, uint32_t bytes)
{
    uint32_t k = 0;
    for (; k + 4 <= bytes; k += 4) store32(at + k, 0);
    for (; k < bytes; k++) store8(at + k, 0);
}

/* ---- references ---- */
/* where the count of a value's holders stands (0: there is nothing to hold); not for kWatched and kAnything */
PC_INLINE Addr holdersOf(Addr at, uint32_t kind)
{
    const Addr v = load32(kind == kFunction ? at + 8 : at);
    return !v ? 0 : kind == kList ? v + kListHolders : kind == kThing ? v + 4 : v;
}
PC_INLINE bool counted(uint32_t kind) { return kind - 1 < 7 && kind != kWatched && kind != kAnything; }

/* one more / one less holds the value at a place. -> may the game's code have run? */
PC_INLINE bool hold(ppu_context* c, Addr at, uint32_t kind)
{
    if (LIKELY(counted(kind))) {
        if (const Addr n = holdersOf(at, kind)) {
            const uint32_t holders = load32(n);
            if (kind != kList || holders != ~0u) store32(n, holders + 1);        /* (a list that is part of the script has no count) */
        }
        return false;
    }
    if (kind == kWatched && !load32(at)) return false;
    c->gpr[3] = at; c->gpr[4] = kind;
    callFunction(c, func_00296250, 0x000E08A4);
    return true;
}
PC_INLINE bool release(ppu_context* c, Addr at, uint32_t kind)
{
    if (LIKELY(counted(kind))) {
        const Addr n = holdersOf(at, kind);
        if (!n) return false;
        const uint32_t holders = load32(n);
        if (kind == kList && holders == ~0u) return false;
        if (holders != 1) { store32(n, holders - 1); return false; }
    } else if (kind == kWatched && !load32(at)) return false;
    c->gpr[3] = at; c->gpr[4] = kind;
    callFunction(c, func_00296710, 0x002926B8);
    return true;
}
/* the value there gives way to another */
void assign(ppu_context* c, Addr to, Addr from, uint32_t kind)
{
    if (counted(kind) && kind != kFunction) {
        const uint32_t value = load32(from);
        hold(c, from, kind);
        release(c, to, kind);
        store32(to, value);
        return;
    }
    c->gpr[3] = to; c->gpr[4] = from; c->gpr[5] = kind;
    callFunction(c, func_002968D8, 0x000E2210);
}

/* the last one has let go of a scope */
__attribute__((noinline)) void freeScope(ppu_context* c, Addr scope)
{
    c->gpr[3] = scope;
    callFunction(c, func_00293218, 0x000E09F4);
    const Addr others = load32(kFreeScopes + 0x20);
    store32(kFreeScopes + 0x20, scope);
    store32(kFreeScopes + 0x3C, load32(kFreeScopes + 0x3C) - 1);
    store32(scope, others);
}
PC_INLINE void holdScope(Addr scope) { if (scope) store32(scope, load32(scope) + 1); }
PC_INLINE void releaseScope(ppu_context* c, Addr scope)
{
    if (!scope) return;
    const uint32_t holders = load32(scope) - 1;
    store32(scope, holders);
    if (UNLIKELY(!holders)) freeScope(c, scope);
}

/* The list of references: from now on there is one of this kind at a place (kNone: none any more). -> what was there before */
uint32_t note(ppu_context* c, Addr list, Addr at, uint32_t kind)
{
    const int32_t place = (int32_t)(at - load32(list)), count = (int32_t)load32(list + kPlaceCount);
    const Addr all = load32(list + kPlaces);
    int32_t low = 0, high = count;
    if (count > 0 && (int32_t)load32(all + 8 * (uint32_t)count - 8) < place) low = count;       /* behind all others, as a rule */
    while (low < high) {
        const int32_t middle = (low + high) >> 1;
        if ((int32_t)load32(all + 8 * (uint32_t)middle) < place) low = middle + 1; else high = middle;
    }
    const Addr entry = all + 8 * (uint32_t)low;
    if (low < count && (int32_t)load32(entry) == place) {
        const uint32_t before = load32(entry + 4);
        if (kind) { store32(entry + 4, kind); return before; }
        for (Addr e = entry, end = all + 8 * (uint32_t)count - 8; e != end; e += 8) { store32(e, load32(e + 8)); store32(e + 4, load32(e + 12)); }
        store32(list + kPlaceCount, (uint32_t)count - 1);
        return before;
    }
    if (!kind) return 0;
    if (UNLIKELY((int32_t)load32(list + kPlaceRoom) <= count)) {                                 /* the game makes room */
        c->gpr[3] = list; c->gpr[4] = at; c->gpr[5] = kind;
        callFunction(c, func_00292868, 0x000E0894);
        return 0;
    }
    for (Addr e = all + 8 * (uint32_t)count; e != entry; e -= 8) { store32(e, load32(e - 8)); store32(e + 4, load32(e - 4)); }
    store32(entry, (uint32_t)place);
    store32(entry + 4, kind);
    store32(list + kPlaceCount, (uint32_t)count + 1);
    return 0;
}
/* is there a reference at a place or behind it? */
PC_INLINE bool anyFrom(Addr list, Addr at)
{
    const int32_t count = (int32_t)load32(list + kPlaceCount);
    return count > 0 && (int32_t)load32(load32(list + kPlaces) + 8 * (uint32_t)count - 8) >= (int32_t)(at - load32(list));
}
/* this memory is given up: let go of what it refers to */
__attribute__((noinline)) void forget(ppu_context* c, Addr list, Addr at, int32_t bytes)
{
    if (bytes <= 3) return;
    const int32_t from = (int32_t)(at - load32(list)), to = from + bytes;
    for (int32_t i = (int32_t)load32(list + kPlaceCount) - 1; i >= 0; i--) {
        const Addr entry = load32(list + kPlaces) + 8 * (uint32_t)i;
        const int32_t place = (int32_t)load32(entry);
        if (place >= to) continue;
        if (place < from) return;
        release(c, (Addr)place + load32(list), load32(entry + 4));
        const uint32_t count = load32(list + kPlaceCount);
        const Addr all = load32(list + kPlaces);
        for (uint32_t k = (uint32_t)i + 1; k < count; k++) { store32(all + 8 * k - 8, load32(all + 8 * k)); store32(all + 8 * k - 4, load32(all + 8 * k + 4)); }
        store32(list + kPlaceCount, count - 1);
    }
}

/* ---- variables ---- */
PC_INLINE void usedTo(Addr scope, int32_t end)
{
    if ((int32_t)load32(scope + kVariablesUsed) < end) store32(scope + kVariablesUsed, (uint32_t)end);
}
PC_INLINE void setPlain(Addr scope, uint32_t offset, Addr from, uint32_t bytes)
{
    copyBytes(load32(scope + kVariables) + offset, from, bytes);
    usedTo(scope, (int32_t)(offset + bytes));
}
/* a reference into a variable: the first one, or in the place of another. A function that belongs to the scope itself is not
 * counted, or the two would hold each other for ever. */
void setReference(ppu_context* c, Addr scope, uint32_t offset, Addr from, uint32_t kind, bool first)
{
    const Addr at = load32(scope + kVariables) + offset, list = scope + kScopeOwned;
    const int32_t end = (int32_t)(offset + kKindBytes[kind & 7]);
    if (kind == kFunction) {
        const bool own = load32(from + 8) == scope;
        uint32_t before = 0;
        if (!first) before = note(c, list, at, own ? (uint32_t)kNone : (uint32_t)kFunction);
        if (!own) {
            hold(c, from, kFunction);
            if (first) note(c, list, at, kFunction);
            usedTo(scope, end);
        }
        if (before) release(c, at, kFunction);
        copyMore(at, from, 16);
        return;
    }
    if (first) {
        copyBytes(at, from, kKindBytes[kind & 7]);
        hold(c, at, kind);
        note(c, list, at, kind);
    } else {
        note(c, list, at, kind);
        assign(c, at, from, kind);
    }
    usedTo(scope, end);
}
PC_INLINE Addr scopeUp(Addr self, uint32_t levels)
{
    Addr scope = load32(self + kScope);
    while (levels--) scope = load32(scope + kParent);
    return scope;
}
/* A variable by its name's number: in this scope or one around it. -> the scope, 0: there is none of this type (that has a value,
 * unless `any`) */
Addr findVariable(Addr scope, uint32_t name, uint32_t type, uint32_t* offset, bool any = false)
{
    const uint32_t raw = __builtin_bswap32(name);
    for (; scope; scope = load32(scope + kParent)) {
        const Addr names = load32(scope + kNames);
        const int32_t count = (int32_t)load32(names + 8);
        const uint8_t* e = vm_base + load32(names + 4);
        for (int32_t i = 0; i < count; i++, e += 16) {
            uint32_t n;
            memcpy(&n, e, 4);
            if (n != raw) continue;
            const Addr entry = (Addr)(e - vm_base);
            const int32_t at = (int32_t)load32(entry + 4);
            if ((any || load8(entry + 12)) && load32(entry + 8) == type && at >= 0) { *offset = (uint32_t)at; return scope; }
            break;
        }
    }
    return 0;
}

/* ---- the larger instructions. They work on the script's own fields: kNext stands behind the instruction, kTop is the top. ---- */
PC_INLINE uint32_t A(uint32_t w) { return w >> 16 & 255; }
PC_INLINE uint32_t B(uint32_t w) { return w >> 8 & 255; }
PC_INLINE uint32_t C(uint32_t w) { return w & 255; }
PC_INLINE uint32_t Half(uint32_t w) { return w & 0xFFFF; }

void fault(Addr self) { store8(self + kFault, 1); }
uint32_t nextWord(Addr self)
{
    const Addr at = load32(self + kNext);
    store32(self + kNext, at + 4);
    return load32(at);
}
void drop(ppu_context* c, Addr self, int32_t bytes)
{
    const Addr top = load32(self + kTop) - (uint32_t)bytes;
    store32(self + kTop, top);
    forget(c, self + kOwned, top, bytes);
}
/* a new list for `room` values of a type at a place on the stack */
void newList(ppu_context* c, Addr self, Addr at, uint32_t room, uint32_t type, uint32_t returnAddress)
{
    c->gpr[3] = (uint64_t)(int64_t)(int32_t)room; c->gpr[4] = type;
    callFunction(c, func_00297B28, returnAddress);
    store32(at, argInt(c, 3));
    note(c, self + kOwned, at, kList);
    hold(c, at, kList);
}
void append(ppu_context* c, Addr list, Addr from)
{
    c->gpr[3] = list; c->gpr[4] = from;
    callFunction(c, func_00297768, 0x000E10AC);
}

/* a function of the script is called: 3E the function's value on the stack, 37 a function of another program by its name */
void callScript(ppu_context* c, Addr self, uint32_t w, bool byName)
{
    Addr function = load32(self + kTop) - 16;
    if (byName) {
        const Addr words = load32(self + kNext), program = load32(load32(self + kTop) - 4), scope = program ? load32(program + 0x10) : 0;
        store32(self + kNext, words + 8);
        uint32_t offset = 0;
        const Addr holder = findVariable(scope, load32(words), kFunctionType, &offset);
        if (!holder) fault(self);
        const Addr variables = holder ? load32(holder + kVariables) : 0;
        function = variables ? variables + offset : 0;
    }
    drop(c, self, (int32_t)A(w));
    const Addr start = function ? load32(function) : 0;
    if (!start) {                                                /* nothing to call: the arguments go */
        const Addr from = load32(self + kArguments);
        const uint32_t bytes = load32(self + kTop) - from;
        if (bytes) {
            forget(c, self + kOwned, from, (int32_t)bytes);
            c->gpr[3] = from; c->gpr[4] = 0; c->gpr[5] = bytes;
            callFunction(c, func_00452AB0, 0x000DC138);
        }
        return;
    }
    const Addr back = load32(self + kNext), here = load32(self + kScope), scope = load32(function + 8);
    const uint32_t line = load32(self + kLine);
    store32(self + kNext, start);
    holdScope(scope);
    store32(self + kScope, scope);                               /* (what held the old one is the entry in the list of calls now) */
    const uint32_t depth = load32(self + kCallCount);
    if (UNLIKELY((int32_t)load32(self + kCallRoom) < (int32_t)(depth + 1))) {
        c->gpr[3] = self + kCalls; c->gpr[4] = depth + 1;
        callFunction(c, func_00489F58, 0x000DF7EC);
    }
    const Addr entry = load32(self + kCalls) + kCallBytes * depth, stack = load32(self + kStack);
    store32(entry + kCallLine, line);
    store32(entry + kCallScope, here);
    store32(entry + kCallTop, load32(self + kTop) - stack);
    store32(entry + kCallArguments, load32(self + kArguments) - stack);
    store32(entry + kCallArgumentsEnd, load32(self + kArgumentsEnd) - stack);
    store32(entry + kCallReturn, back);
    store32(self + kCallCount, depth + 1);
    const uint32_t programs = load32(self + kProgramCount);
    const Addr program = load32(scope + kScopeProgram);
    if (!programs || load32(load32(self + kPrograms) + 16 * programs - 8) != program) {
        c->gpr[3] = self; c->gpr[4] = program;
        callFunction(c, func_000DD6F8, 0x000DF870);
    }
    store32(self + kLine, ~0u);
}

/* 40: back from it, with b bytes of result (a reference of kind c) to where the caller has made room */
void returnFromScript(ppu_context* c, Addr self, uint32_t w)
{
    const uint32_t depth = load32(self + kCallCount) - 1;
    const Addr entry = load32(self + kCalls) + kCallBytes * depth, left = load32(self + kScope);
    const uint32_t line = load32(entry + kCallLine), topThen = load32(entry + kCallTop), arguments = load32(entry + kCallArguments);
    const uint32_t argumentsEnd = load32(entry + kCallArgumentsEnd);
    const Addr scope = load32(entry + kCallScope), back = load32(entry + kCallReturn);
    store32(self + kCallCount, depth);
    if (load32(left + kScopeProgram) != load32(scope + kScopeProgram)) {
        c->gpr[3] = self; c->gpr[4] = load32(left + kScopeProgram); c->gpr[5] = load32(scope + kScopeProgram);
        callFunction(c, func_000DCAD0, 0x000E0970);
    }
    if (const uint32_t bytes = B(w)) {
        const Addr to = load32(self + kStack) + topThen - A(w);
        copyBytes(to, load32(self + kTop) - bytes, bytes);
        if (const uint32_t kind = C(w)) {
            note(c, self + kOwned, to, kind);
            hold(c, to, kind);
        }
    }
    store32(self + kLine, line);
    releaseScope(c, left);
    store32(self + kScope, scope);
    const Addr stack = load32(self + kStack);
    const int32_t more = (int32_t)(load32(self + kTop) - stack - topThen);
    store32(self + kArgumentsEnd, stack + argumentsEnd);
    store32(self + kArguments, stack + arguments);
    if (more > 0) drop(c, self, more);
    if (UNLIKELY((int32_t)load32(self + kStackSize) < (int32_t)argumentsEnd && (int32_t)load32(self + kStackRoom) < (int32_t)argumentsEnd)) {
        c->gpr[3] = self + kStack; c->gpr[4] = argumentsEnd;
        callFunction(c, func_00489388, 0x00489440);
    }
    store32(self + kStackSize, argumentsEnd);
    store32(self + kNext, back);
    if (!back) {                                                 /* that was its first function */
        holdScope(scope);
        c->gpr[3] = self; c->gpr[4] = kEnded;
        callFunction(c, func_000E2958, 0x000E271C);
        releaseScope(c, scope);
    }
}

/* 1D, 1E: a function or a block begins, with variables of its own; 1D: the program's first, which also sizes the stack */
void enterScope(ppu_context* c, Addr self, uint32_t w, bool first)
{
    callFunction(c, func_00489470, 0x000E0C04);
    const Addr scope = argInt(c, 3), around = load32(self + kScope);
    store32(scope, load32(scope) + 1);
    holdScope(around);
    releaseScope(c, load32(scope + kParent));
    store32(scope + kParent, around);
    store32(scope + kNames, load32(around + kNames));
    c->gpr[3] = scope; c->gpr[4] = Half(w); c->gpr[5] = 0;
    callFunction(c, func_00292438, 0x000E0C90);
    store32(scope + kScopeProgram, load8(self + kOwnProgram) ? load32(self + kProgram) : load32(load32(self + kScope) + kScopeProgram));
    nextWord(self);
    store8(self + kOwnProgram, 0);
    if (first) {
        const uint32_t bytes = nextWord(self);
        c->gpr[3] = self + kStack; c->gpr[4] = (uint64_t)(int64_t)(int32_t)bytes; c->gpr[5] = 16;
        callFunction(c, func_000DC280, 0x000E26D8);
    }
    releaseScope(c, load32(self + kScope));
    store32(self + kScope, scope);
}

/* 34, 35 a method of the thing on top of the stack, 38 a function of the game */
void callGame(ppu_context* c, Addr self, uint32_t w, Addr thing, bool method)
{
    const Addr to = A(w) ? load32(self + kTop) - A(w) : 0;
    const uint32_t detail = nextWord(self);
    if (method && !thing) {
        fault(self);
        nextWord(self);
    } else {
        const Addr which = load32(load32(self + kNext));
        if (!method) nextWord(self);
        c->gpr[3] = method ? thing : load32(self + kScope); c->gpr[4] = to; c->gpr[5] = detail;
        call(c, Method{load32(which), load32(which + 4)}, method ? 0x000DBBF4 : 0x000DBC4C);
        if (method) nextWord(self);
    }
    const uint32_t type = Half(w), state = load32(self + kState);
    if ((state == kWaits || state == kCalled) && type) {         /* the result comes when what it waits for is over */
        store32(self + kAwaitedType, type);
        store32(self + kAwaitedAt, to);
    }
    if (const uint32_t kind = kindOf(type)) note(c, self + kOwned, to, kind);
}

/* The object an instruction means by its pointer: the two words behind it name the function that gives the part of the object
 * the field is in (0: the object itself; odd: a virtual one). */
Addr partOf(ppu_context* c, Addr self, Addr object, bool toWrite)
{
    uint32_t which = nextWord(self);
    const uint32_t offset = nextWord(self);
    if (!which) return object;
    if (which & 1) which = load32(which + load32(offset + object) - 1);
    c->gpr[3] = offset + object; c->gpr[4] = toWrite;
    call(c, Method{load32(which), load32(which + 4)}, toWrite ? 0x000DB9E8 : 0x000DBB20);
    return argInt(c, 3);
}
/* 23 to 26, 2A to 33: a field of a thing. How it is reached: directly, or through the function of the game that sets or gives it. */
void field(ppu_context* c, Addr self, uint32_t w, bool toWrite, uint32_t words, bool direct, bool byAddress, bool first)
{
    const Addr place = load32(self + kTop) - A(w), at = load32(self + kNext);
    const uint32_t type = Half(w);
    store32(self + kNext, at + 4 * words);
    const uint32_t align = toWrite ? alignmentOf(type) : 0;
    const Addr value = toWrite ? (place + align + 3) & (0u - align) : place;
    Addr object = load32(toWrite ? place : (place + sizeOf(type) + 3) & ~3u);
    if (!object) { fault(self); return; }
    object = partOf(c, self, object, toWrite);
    if (direct) {
        const Addr there = object + load32(at);
        if (toWrite) copyBytes(there, value, fieldBytes(type)); else copyBytes(value, there, sizeOf(type));
        return;
    }
    const Addr which = byAddress ? load32(at) : at;
    c->gpr[3] = first; c->gpr[4] = object; c->gpr[5] = (uint64_t)load32(which) << 32 | load32(which + 4); c->gpr[6] = type; c->gpr[7] = value;
    if (toWrite) callFunction(c, func_000DD8C0, 0x000DFE84); else callFunction(c, func_000DE960, 0x000DFFD4);
}

/* 27, 28: a variable of another program by its name */
void programVariable(ppu_context* c, Addr self, uint32_t w, bool set)
{
    const uint32_t name = nextWord(self), type = Half(w), bytes = sizeOf(type), align = alignmentOf(type);
    const Addr place = load32(self + kTop) - A(w), program = load32(set ? place : (place + bytes + 3) & ~3u);
    uint32_t offset = 0;
    const Addr scope = program ? findVariable(load32(program + 0x10), name, type, &offset) : 0;
    if (!scope) { fault(self); return; }
    const Addr variables = load32(scope + kVariables);
    if (!set) {
        if (variables) copyBytes(place, variables + offset, fieldBytes(type)); else clearBytes(place, fieldBytes(type));
        return;
    }
    if (!variables) return;
    const Addr value = (place + align + 3) & (0u - align);
    if (const uint32_t kind = kindOf(type)) setReference(c, scope, offset, value, kind, false);
    else setPlain(scope, offset, value, bytes);
}
/* 29: a function of the program around this one. false: left to the game's version */
bool outerFunction(ppu_context* c, Addr self)
{
    const Addr scope = load32(load32(self + kProgram) + 0x10), outer = scope ? load32(scope + kParent) : 0;
    if (outer && !load32(outer)) return false;
    uint32_t offset = 0;
    const uint32_t name = nextWord(self);
    const Addr to = load32(self + kTop) - 16, holder = outer ? findVariable(outer, name, kFunctionType, &offset, true) : 0;
    const Addr variables = holder ? load32(holder + kVariables) : 0;
    if (!variables) { clearBytes(to, 16); return true; }
    copyMore(to, variables + offset, 16);
    note(c, self + kOwned, to, kFunction);
    hold(c, to, kFunction);
    return true;
}

/* 47: the next value of a list into the variable of a loop */
void loopValue(ppu_context* c, Addr self, uint32_t w)
{
    const Addr loop = load32(self + kTop) - 8, list = load32(loop), scope = load32(self + kScope);
    const uint32_t type = load32(list + kType), kind = kindOf(type), bytes = sizeOf(type);
    const Addr from = load32(list + kElements) + load32(loop + 4) * bytes;
    if (kind) setReference(c, scope, Half(w), from, kind, true); else setPlain(scope, Half(w), from, bytes);
}
/* 4A: the value the loop is at goes into the new list if the condition on top is true */
void keepIf(ppu_context* c, Addr self)
{
    const Addr top = load32(self + kTop), loop = top - 13;
    if (load8(top - 1)) {
        const Addr from = load32(loop + 4);
        if (!load32(loop)) newList(c, self, loop, load32(from + kCount), load32(from + kType), 0x000E2864);
        append(c, load32(loop), load32(from + kElements) + load32(loop + 8) * sizeOf(load32(from + kType)));
    }
    store32(loop + 8, load32(loop + 8) + 1);
    drop(c, self, 1);
}
/* 49: the value on top goes to the end of the new list */
void appendValue(ppu_context* c, Addr self, uint32_t w)
{
    const Addr top = load32(self + kTop), loop = top - A(w);
    if (!load32(loop)) newList(c, self, loop, load32(load32(loop + 4) + kCount), Half(w), 0x000E27A8);
    append(c, load32(loop), top - sizeOf(Half(w)));
    store32(loop + 8, load32(loop + 8) + 1);
    drop(c, self, (int32_t)A(w) - 12);
}
/* 91, 9C: a value of a list, the one with the number on the stack or any */
void listValue(ppu_context* c, Addr self, uint32_t w, bool any)
{
    const Addr top = load32(self + kTop), at = top - B(w), list = load32(at);
    int32_t index = 0;
    if (!list) { fault(self); return; }
    if (any) {
        callFunction(c, func_0044A5B8, 0x000E1818);
        const int32_t n = (int32_t)load32(list + kCount), r = (int32_t)argInt(c, 3);
        index = !n || (n == -1 && r == INT32_MIN) ? r : r % n;
    } else {
        index = (int32_t)load32(at + 4);
        if ((int32_t)load32(list + kCount) <= index || index < 0) { fault(self); return; }
    }
    const uint32_t bytes = sizeOf(load32(list + kType));
    copyBytes(top - A(w), load32(list + kElements) + (uint32_t)index * bytes, bytes);
}
/* 95: a list of the a values on the stack */
void listOf(ppu_context* c, Addr self, uint32_t w)
{
    const uint32_t type = Half(w), align = alignmentOf(type), bytes = (A(w) * sizeOf(type) + 3) & ~3u;
    const Addr top = load32(self + kTop);
    Addr list = 0;
    if (A(w)) {
        c->gpr[3] = 16;
        callFunction(c, func_003624D0, 0x000E217C);
        list = argInt(c, 3);
        c->gpr[3] = list; c->gpr[4] = A(w); c->gpr[5] = top - bytes; c->gpr[6] = type;
        callFunction(c, func_00297688, 0x000E219C);
    }
    store32(top - (bytes + ((align + 3) & (0u - align))), list);
}
/* 97: two lists behind each other */
void joinLists(ppu_context* c, Addr self)
{
    const Addr at = load32(self + kTop) - 12, a = load32(at + 4), b = load32(at + 8);
    Addr list = a ? a : b;
    if (a && b) {
        const Addr first = load32(a + kElements), second = load32(b + kElements);
        const uint32_t n = load32(a + kCount), m = load32(b + kCount), type = load32(a + kType);
        list = 0;
        if ((int32_t)(n + m) > 0) {
            c->gpr[3] = 16;
            callFunction(c, func_003624D0, 0x000E20F0);
            list = argInt(c, 3);
            c->gpr[3] = list; c->gpr[4] = (uint64_t)(int64_t)(int32_t)n; c->gpr[5] = (uint64_t)(int64_t)(int32_t)m;
            c->gpr[6] = first; c->gpr[7] = second; c->gpr[8] = (uint64_t)(int64_t)(int32_t)type;
            callFunction(c, func_00297270, 0x000E2114);
        }
    }
    store32(at, list);
}
/* 98 is a value in a list?, 99 where? */
void findInList(ppu_context* c, Addr self, uint32_t w, bool where)
{
    const uint32_t type = Half(w), align = alignmentOf(type);
    const Addr at = load32(self + kTop) - A(w), value = (at + align + (where ? 3 : 0)) & (0u - align), list = load32((value + sizeOf(type) + 3) & ~3u);
    c->gpr[3] = list; c->gpr[4] = value;
    if (where) {
        if (list) callFunction(c, func_00296FF8, 0x000E2058);
        store32(at, list ? argInt(c, 3) : ~0u);
    } else {
        if (list) callFunction(c, func_002970E0, 0x000E1FD0);
        store8(at, list ? (uint8_t)c->gpr[3] : 0);
    }
}
/* 9E: a text put together from a parts */
void joinText(ppu_context* c, Addr self, uint32_t w)
{
    StackFrame frame(c, 16);
    const Addr parts = load32(self + kTop) - A(w) * 10, to = parts - 4;
    c->gpr[3] = frame.room(); c->gpr[4] = parts; c->gpr[5] = A(w);
    callFunction(c, func_00311408, 0x000E18E0);
    store32(to, load32(frame.room()));                           /* (it comes held once, for this place) */
    note(c, self + kOwned, to, kText);
}
/* A6: a function with the a bytes on the stack bound to it */
void bind(ppu_context* c, Addr self, uint32_t w)
{
    const uint32_t code = nextWord(self), types = nextWord(self);
    const Addr values = load32(self + kTop) - A(w);
    c->gpr[3] = 16;
    callFunction(c, func_003624D0, 0x000E19DC);
    const Addr bound = argInt(c, 3), to = load32(self + kTop) - B(w);
    c->gpr[3] = bound; c->gpr[4] = code; c->gpr[5] = types; c->gpr[6] = values; c->gpr[7] = A(w);
    callFunction(c, func_00297F20, 0x000E1A00);
    if (bound) store32(bound, load32(bound) + 1);
    store32(to, bound);
    note(c, self + kOwned, to, kBound);
}
/* A8 to AE: a value into a bound one */
void setBound(ppu_context* c, Addr self, uint32_t w)
{
    static const uint8_t kKinds[8] = {0, 1, 2, 3, 4, 0, 0, 7};
    const uint32_t type = Half(w), bytes = sizeOf(type), align = alignmentOf(type), room = (bytes + 3) & ~3u;
    const Addr top = load32(self + kTop), from = top - room, bound = load32(top - (room + ((align + 3) & (0u - align))));
    const Addr to = load32(bound + 12) + A(w);
    if (w >> 24 == 0xA8) copyBytes(to, from, bytes); else assign(c, to, from, kKinds[(w >> 24) - 0xA8]);
}

/* B0: the thing with a number that one of the programs around this one knows (a = 0), or the list of things it stands for. false:
 * one nobody has looked for yet, left to the game's version */
bool namedThing(ppu_context* c, Addr self, uint32_t w)
{
    constexpr uint32_t kGroupClass = 191, kClassesWithNames = 233;
    const Addr to = load32(self + kTop) - 4;
    const auto classOf = [&](Addr object, uint32_t returnAddress) {
        c->gpr[3] = object;
        call(c, method(object, 8), returnAddress);
        return (int32_t)load32(argInt(c, 3) + 4);
    };
    Addr scope = load32(self + kScope);
    const Addr names = load32(load32(scope + kNames) + 0x30);
    const uint32_t file = names ? load32(names) : 0;
    for (; scope; scope = load32(scope + kParent)) {
        const Addr program = load32(scope + kScopeProgram);
        if (!program) continue;
        const int32_t kind = classOf(program, 0x000E1C04);
        if (kind <= 0 || kind > (int32_t)kClassesWithNames) continue;
        Addr table = load32(load32(scope + kScopeProgram) + 0x18);
        while (table && load32(table + 0x14) != file) table = load32(table + 0x18);
        if (!table) continue;
        const Addr thing = load32(load32(table + 0x4C) + 4 * Half(w));
        if (!thing) return false;
        if (!A(w)) { store32(to, thing); return true; }
        if (classOf(thing, 0x000E1CBC) != (int32_t)kGroupClass) break;
        c->gpr[3] = thing;
        callFunction(c, func_001706A0, 0x000E2904);
        store32(to, argInt(c, 3));
        return true;
    }
    store32(to, 0);
    return true;
}

/* the script is over, or has gone wrong */
void stop(ppu_context* c, Addr self)
{
    c->gpr[3] = self; c->gpr[4] = kEnded;
    callFunction(c, func_000E2958, 0x000DF5DC);
    c->gpr[3] = self + kStack;
    callFunction(c, func_000DC228, 0x000DF5E8);
}

/* ---- numbers ---- */
PC_INLINE int32_t toInt(float f) { return f >= 2147483648.0f ? INT32_MAX : _mm_cvttss_si32(_mm_set_ss(f)); }     /* (a NaN: the smallest) */
PC_INLINE int32_t quotient(int32_t a, int32_t b) { return !b || (a == INT32_MIN && b == -1) ? 0 : a / b; }
PC_INLINE int32_t ticks(float seconds) { return toInt(mulAdd(seconds, 1440.0f, 0.5f)); }     /* the world's clock */
PC_INLINE void storeTimes(Addr to, Addr from, float f)
{
    storeVec(to, flushed(mul(loadVec(from), splat(f))));
}
/* a matrix times a number: the fourth column stays that of a matrix, but times it, too */
void matrixTimes(Addr to, Addr from, float f)
{
    const Vec s = splat(f), x = mul(w0(loadVec(from)), s), y = mul(w0(loadVec(from + 16)), s), z = mul(w0(loadVec(from + 32)), s), pos = mul(w1(loadVec(from + 48)), s);
    storeVec(to + 48, flushed(pos)); storeVec(to, flushed(x)); storeVec(to + 16, flushed(y)); storeVec(to + 32, flushed(z));
}

uint8_t s_left[256];
__attribute__((noinline, cold)) void sayLeft(uint32_t what, Addr at)
{
    if (s_left[what]) return;
    s_left[what] = 1;
    fprintf(stderr, "[scripts] instruction %02X at %08X is left to the game's version\n", what, at);
}

}   /* namespace */

/* 000DF220(script): runs it until it waits, ends or goes wrong. */
bool script_run(ppu_context* c)
{
    const Addr self = argInt(c, 3);
    if (!mainThread(c) || load8(self + kFault)) return false;
    const uint64_t entryLr = c->lr;
    {
        const uint32_t n = load32(kRunning + 4);
        store32(kRunning + 4, n + 1);
        store32(load32(kRunning) + 4 * n, self);
    }
    Addr next = load32(self + kNext), top = load32(self + kTop);
    const auto leave = [&]() __attribute__((always_inline)) { store32(self + kNext, next); store32(self + kTop, top); };
    const auto back = [&]() __attribute__((always_inline)) { next = load32(self + kNext); top = load32(self + kTop); };
    const auto word = [](Addr a) __attribute__((always_inline)) { return (int32_t)load32(a); };
#define JUMP next += 4u * (uint32_t)((int16_t)Half(w) / 4) - 4u
#define DROP(n) do { const uint32_t n_ = (n); top -= n_; if (n_ > 3 && UNLIKELY(anyFrom(self + kOwned, top))) { leave(); forget(c, self + kOwned, top, (int32_t)n_); back(); goto called; } } while (0)
#define CALL(x) do { leave(); x; back(); goto called; } while (0)
#define BOOL(n, x) store8(top - (n), (x) ? 1 : 0); continue
    while (load32(self + kState) == kRuns) {
        for (;;) {
            const Addr at = next;
            const uint32_t w = load32(at);
            next = at + 4;
            switch (w >> 24) {
            case 0x00: case 0x89: case 0x8A: case 0xA4: continue;

            /* constants and places on the stack */
            case 0x01: {                                         /* a bytes that stand behind it, b aligned */
                top = (top + B(w) - 1) & (0u - B(w));
                copyBytes(top, next, A(w));
                top += A(w);
                next = (next + A(w) + 3) & ~3u;
                continue;
            }
            case 0x02: store8(top, (uint8_t)A(w)); top += 1; continue;
            case 0x3A: DROP(A(w)); continue;
            case 0x3B: top += A(w); continue;
            case 0x3C: {                                         /* the a bytes under c others move down by b */
                const Addr from = top - (C(w) + A(w)), to = from - B(w);
                copyBytes(to, from, A(w));
                if (A(w) > 3 && UNLIKELY(anyFrom(self + kOwned, from))) {
                    leave();
                    c->gpr[3] = self + kOwned; c->gpr[4] = to; c->gpr[5] = from; c->gpr[6] = A(w);
                    callFunction(c, func_002930D8, 0x000E0840);
                    back();
                    break;
                }
                continue;
            }
            case 0x3D: clearBytes(top - A(w), A(w)); continue;
            case 0x3F:                                           /* a function, with the scope it is in */
                store32(top - 8, load32(self + kScope));
                CALL(note(c, self + kOwned, top - 16, kFunction); hold(c, top - 16, kFunction));
            case 0x22: {                                         /* the value there is a reference of kind c */
                const Addr place = top - (A(w) + B(w));
                leave();
                note(c, self + kOwned, place, C(w));
                hold(c, place, C(w));
                drop(c, self, (int32_t)A(w));
                back();
                break;
            }

            /* variables */
            case 0x03: case 0x04: case 0x05: case 0x06: case 0x07: case 0x08: case 0x09: case 0x0A: {     /* an argument */
                const Addr entry = load32(self + kCalls) + kCallBytes * load32(self + kCallCount) - kCallBytes;
                const Addr from = load32(entry + kCallTop) - B(w) + load32(self + kStack);
                const uint32_t offset = load32(next);
                next += 4;
                if (w >> 24 == 0x03) { setPlain(load32(self + kScope), offset, from, A(w)); continue; }
                CALL(setReference(c, load32(self + kScope), offset, from, (w >> 24) - 3, true));
            }
            case 0x0B: {                                         /* a constant block behind it, b on */
                const uint32_t offset = load32(next);
                next += 4 + B(w);
                setPlain(load32(self + kScope), offset, next, A(w));
                next = (next + A(w) + 3) & ~3u;
                continue;
            }
            case 0x0C: case 0x14: {                              /* the stack's top into a variable b scopes further out */
                const uint32_t offset = load32(next);
                next += 4;
                setPlain(scopeUp(self, B(w)), offset, top - A(w), A(w));
                DROP(A(w) + C(w));
                continue;
            }
            case 0x0D: case 0x0E: case 0x0F: case 0x10: case 0x11: case 0x12: case 0x13:
            case 0x15: case 0x16: case 0x17: case 0x18: case 0x19: case 0x1A: case 0x1B: {
                const uint32_t offset = load32(next);
                const bool first = w >> 24 < 0x14;
                next += 4;
                leave();
                setReference(c, scopeUp(self, B(w)), offset, top - A(w), (w >> 24) - (first ? 0x0C : 0x14), first);
                drop(c, self, (int32_t)(A(w) + C(w)));
                back();
                break;
            }
            case 0x1C: {
                const uint32_t offset = load32(next);
                next += 4;
                copyBytes(top - A(w), load32(scopeUp(self, B(w)) + kVariables) + offset, A(w));
                continue;
            }
            case 0x1D: case 0x1E: CALL(enterScope(c, self, w, w >> 24 == 0x1D));
            case 0x1F: {
                leave();
                const Addr scope = load32(self + kScope), around = load32(scope + kParent);
                holdScope(around);
                releaseScope(c, scope);
                store32(self + kScope, around);
                back();
                break;
            }
            case 0x20: case 0xA1: case 0xA2: case 0xA3: case 0xB7: case 0xB8: next += 4; continue;
            case 0x21: {                                         /* a block ends: its variables go */
                const Addr scope = load32(self + kScope);
                const int32_t unused = (int32_t)(load32(scope + kVariablesUsed) - Half(w));
                if (unused <= 0) continue;
                CALL(forget(c, scope + kScopeOwned, load32(scope + kVariables) + Half(w), unused); store32(scope + kVariablesUsed, Half(w)));
            }

            /* fields of things, variables of other programs */
            case 0x23: case 0x26: CALL(field(c, self, w, true, 1, true, false, false));
            case 0x24: case 0x25: CALL(field(c, self, w, false, 1, true, false, false));
            case 0x33: CALL(field(c, self, w, true, 2, true, false, false));
            case 0x30: CALL(field(c, self, w, false, 2, true, false, false));
            case 0x2A: case 0x2C: CALL(field(c, self, w, true, 2, false, false, w >> 24 == 0x2A));
            case 0x2B: case 0x2D: CALL(field(c, self, w, false, 2, false, false, w >> 24 == 0x2B));
            case 0x31: case 0x32: CALL(field(c, self, w, true, 1, false, true, w >> 24 == 0x31));
            case 0x2E: case 0x2F: CALL(field(c, self, w, false, 1, false, true, w >> 24 == 0x2E));
            case 0x27: case 0x28: CALL(programVariable(c, self, w, w >> 24 == 0x27));
            case 0x29: {
                leave();
                if (!outerFunction(c, self)) goto unknown;
                back();
                break;
            }

            /* calls */
            case 0x34: case 0x35: CALL(callGame(c, self, w, load32(top - 4), true));
            case 0x38: CALL(callGame(c, self, w, 0, false));
            case 0x36: case 0x39:                                /* one whose arguments are named */
                leave();
                c->gpr[3] = self; c->gpr[4] = at; c->gpr[5] = w >> 24 == 0x36 ? load32(top - 4) : 0;
                callFunction(c, func_000DBEB8, 0x000E0798);
                back();
                break;
            case 0x37: case 0x3E: CALL(callScript(c, self, w, w >> 24 == 0x37));
            case 0x40: CALL(returnFromScript(c, self, w));
            case 0xB0:                                           /* a thing the program names */
                leave();
                if (!namedThing(c, self, w)) goto unknown;
                back();
                break;
            case 0xB1:
                leave();
                c->gpr[3] = self; c->gpr[4] = kEnded;
                callFunction(c, func_000E2958, 0x000E1D20);
                back();
                break;

            /* jumps */
            case 0x41: {                                         /* has the caller given this argument? */
                const Addr entry = load32(self + kCalls) + kCallBytes * load32(self + kCallCount) - kCallBytes;
                if (load8(load32(entry + kCallTop) - A(w) + load32(self + kStack))) JUMP;
                continue;
            }
            case 0x42: JUMP; continue;
            case 0x43: if (!load8(top - 1)) JUMP; top -= 1; continue;
            case 0x44: if (!load8(top - 1)) JUMP; else top -= 1; continue;                  /* and */
            case 0x45: if (load8(top - 1) == 1) JUMP; else top -= 1; continue;              /* or */
            case 0x9F: case 0xA0: next += 16; continue;
            case 0xA5: next += 4; continue;
            case 0xB5: next += 12; continue;
            case 0xB6: next += 16; continue;
            case 0xB3: case 0xB4: clearBytes(top - A(w), sizeOf(Half(w))); next += w >> 24 == 0xB3 ? 12 : 16; continue;

            /* lists */
            case 0x46: {                                         /* a loop: has the list another value? */
                const Addr list = load32(top - 8);
                if (!list || word(top - 4) >= word(list + kCount)) JUMP;
                continue;
            }
            case 0x47: CALL(loopValue(c, self, w));
            case 0x48: store32(top - 4, load32(top - 4) + 1); continue;
            case 0x49: CALL(appendValue(c, self, w));
            case 0x4A: CALL(keepIf(c, self));
            case 0x91: CALL(listValue(c, self, w, false));
            case 0x9C: CALL(listValue(c, self, w, true));
            case 0x95: CALL(listOf(c, self, w));
            case 0x96: { const Addr list = load32(top - 4); store32(top - 8, list ? load32(list + kCount) : 0); continue; }
            case 0x97: CALL(joinLists(c, self));
            case 0x98: case 0x99: CALL(findInList(c, self, w, w >> 24 == 0x99));
            case 0x9B:                                           /* the same in another order */
                leave();
                c->gpr[3] = load32(top - 4);
                callFunction(c, func_002973A8, 0x000E17E4);
                store32(top - 8, argInt(c, 3));
                back();
                break;
            case 0x9E: CALL(joinText(c, self, w));
            case 0xA6: if (top == A(w)) goto unknown; CALL(bind(c, self, w));
            case 0xA7: {                                         /* a value bound to a function */
                const Addr to = top - A(w);
                copyBytes(to, load32(load32((to + C(w) + 3) & ~3u) + 12) + B(w), C(w));
                continue;
            }
            case 0xA8: case 0xA9: case 0xAA: case 0xAB: case 0xAC: case 0xAD: case 0xAE: case 0xAF: CALL(setBound(c, self, w));

            /* whole numbers */
            case 0x4B: store32(top - 12, load32(top - 8) + load32(top - 4)); continue;
            case 0x51: store32(top - 12, load32(top - 8) - load32(top - 4)); continue;
            case 0x59: store32(top - 12, load32(top - 8) * load32(top - 4)); continue;
            case 0x63: store32(top - 12, (uint32_t)quotient(word(top - 8), word(top - 4))); continue;
            case 0x6A: { const int32_t x = word(top - 8), y = word(top - 4); store32(top - 12, (uint32_t)x - (uint32_t)quotient(x, y) * (uint32_t)y); continue; }
            case 0x80: store32(top - 12, load32(top - 8) & load32(top - 4)); continue;
            case 0x81: store32(top - 12, load32(top - 8) | load32(top - 4)); continue;
            case 0x82: { const int32_t x = word(top - 8), y = word(top - 4); store32(top - 12, (uint32_t)(x < y ? y : x)); continue; }
            case 0x84: { const int32_t x = word(top - 8), y = word(top - 4); store32(top - 12, (uint32_t)(x > y ? y : x)); continue; }
            case 0x6C: case 0x78: BOOL(12, word(top - 8) < word(top - 4));
            case 0x6D: case 0x79: BOOL(12, word(top - 8) <= word(top - 4));
            case 0x6E: case 0x7A: BOOL(12, word(top - 8) > word(top - 4));
            case 0x6F: case 0x7B: BOOL(12, word(top - 8) >= word(top - 4));
            case 0x70: case 0x7C: BOOL(12, load32(top - 8) == load32(top - 4));
            case 0x71: case 0x7D: BOOL(12, load32(top - 8) != load32(top - 4));
            case 0x7E: { const bool same = load8(top - 2) == load8(top - 1); BOOL(3, same); }
            case 0x7F: { const bool same = load8(top - 2) == load8(top - 1); BOOL(3, !same); }
            case 0x88: store8(top - 1, load8(top - 1) ^ 1); continue;
            case 0x8E: BOOL(8, load32(top - 4) != 0);
            case 0x9D: BOOL(8, load32(top - 4) == 0);
            case 0x90: store32(top - 8, load8(top - 4)); continue;
            case 0x8D: storeFloat(top - 8, (float)word(top - 4)); continue;

            /* numbers */
            case 0x4C: storeFloat(top - 12, loadFloat(top - 8) + loadFloat(top - 4)); continue;
            case 0x52: storeFloat(top - 12, loadFloat(top - 8) - loadFloat(top - 4)); continue;
            case 0x5A: storeFloat(top - 12, loadFloat(top - 8) * loadFloat(top - 4)); continue;
            case 0x64: storeFloat(top - 12, loadFloat(top - 8) / loadFloat(top - 4)); continue;
            case 0x4D: store32(top - 12, load32(top - 8) + (uint32_t)ticks(loadFloat(top - 4))); continue;      /* a time and seconds */
            case 0x53: store32(top - 12, load32(top - 8) - (uint32_t)ticks(loadFloat(top - 4))); continue;
            case 0x54: storeFloat(top - 12, (float)(int32_t)(load32(top - 8) - load32(top - 4)) * 0.0006944444612599909f); continue;
            case 0x6B:
                leave();
                c->fpr[1] = loadFloat(top - 8); c->fpr[2] = loadFloat(top - 4);
                callFunction(c, func_004447C0, 0x000E01D4);
                storeFloat(top - 12, (float)c->fpr[1]);
                back();
                break;
            case 0x72: BOOL(12, loadFloat(top - 8) < loadFloat(top - 4));
            case 0x73: BOOL(12, !(loadFloat(top - 8) > loadFloat(top - 4)));
            case 0x74: BOOL(12, loadFloat(top - 8) > loadFloat(top - 4));
            case 0x75: BOOL(12, !(loadFloat(top - 8) < loadFloat(top - 4)));
            case 0x76: BOOL(12, loadFloat(top - 8) == loadFloat(top - 4));
            case 0x77: BOOL(12, loadFloat(top - 8) != loadFloat(top - 4));
            case 0x83: { const float x = loadFloat(top - 8), y = loadFloat(top - 4); storeFloat(top - 12, x - y >= 0 ? x : y); continue; }
            case 0x85: { const float x = loadFloat(top - 8), y = loadFloat(top - 4); storeFloat(top - 12, x - y >= 0 ? y : x); continue; }
            case 0x8F: store32(top - 8, (uint32_t)toInt(loadFloat(top - 4))); continue;

            /* points and directions */
            case 0x4E: case 0x4F: storeVec(top - 48, flushed(add(loadVec(top - 32), loadVec(top - 16)))); continue;
            case 0x55: case 0x56: case 0x57: storeVec(top - 48, flushed(sub(loadVec(top - 32), loadVec(top - 16)))); continue;
            case 0x5B: case 0x60: case 0x61: case 0x62: storeTimes(top - 48, top - 32, loadFloat(top - 16)); continue;
            case 0x65: case 0x67: case 0x68: case 0x69: storeTimes(top - 48, top - 32, reciprocal(loadFloat(top - 16))); continue;
            case 0x92: store32(top - 48, load32(((top - 32) & ~15u) + (load32(top - 16) & 3) * 4)); continue;
            case 0x5C: {                                         /* a direction through a matrix, its fourth number kept */
                const Vec v = loadVec(top - 80);
                const Wide x = widenSplat(lane<0>(v)), y = widenSplat(lane<1>(v)), z = widenSplat(lane<2>(v)), t = widenSplat(lane<3>(v));
                const Vec r = mulAdd(widen(loadVec(top - 16)), t, wideMulAdd(widen(loadVec(top - 32)), z, wideMulAdd(widen(loadVec(top - 48)), y, wideMulAdd(widen(loadVec(top - 64)), x, widen(zero())))));
                storeVec(top - 96, _mm_blend_ps(flushed(r), v, 8));
                continue;
            }
            case 0x5D: {                                         /* a point through it */
                const Vec v = loadVec(top - 80);
                const Wide x = widenSplat(lane<0>(v)), y = widenSplat(lane<1>(v)), z = widenSplat(lane<2>(v));
                const Vec r = mulAdd(widen(loadVec(top - 32)), z, wideMulAdd(widen(loadVec(top - 48)), y, wideMulAdd(widen(loadVec(top - 64)), x, widen(zero()))));
                storeVec(top - 96, flushed(add(r, loadVec(top - 16))));
                continue;
            }

            /* matrices */
            case 0x50: case 0x58:
                for (uint32_t k = 0; k < 64; k += 16) {
                    const Vec x = loadVec(top - 128 + k), y = loadVec(top - 64 + k), r = flushed(w >> 24 == 0x50 ? add(x, y) : sub(x, y));
                    storeVec(top - 192 + k, k == 48 ? w1(r) : w0(r));
                }
                continue;
            case 0x5E: {
                const Wide x = widen(loadVec(top - 64)), y = widen(loadVec(top - 48)), z = widen(loadVec(top - 32));
                const Vec pos = loadVec(top - 16);
                Vec r[4];
                for (uint32_t k = 0; k < 4; k++) {
                    const Vec v = loadVec(top - 128 + 16 * k);
                    r[k] = mulAdd(z, widenSplat(lane<2>(v)), wideMulAdd(y, widenSplat(lane<1>(v)), wideMulAdd(x, widenSplat(lane<0>(v)), widen(zero()))));
                }
                r[3] = add(r[3], pos);
                for (uint32_t k = 0; k < 4; k++) storeVec(top - 192 + 16 * k, flushed(r[k]));
                continue;
            }
            case 0x5F: matrixTimes(top - 144, top - 80, loadFloat(top - 16)); continue;
            case 0x66: matrixTimes(top - 144, top - 80, 1.0f / loadFloat(top - 16)); continue;
            case 0x93: {                                         /* a row of a matrix */
                const int32_t row = word(top - 16);
                storeVec(top - 96, row > 2 ? w1(loadVec(top - 32)) : loadVec(top - 80 + 16u * (uint32_t)row));
                continue;
            }
            case 0x94: store32(top - 96, load32(((top - 80 + 16u * load32(top - 16)) & ~15u) + (load32(top - 12) & 3) * 4)); continue;

            /* a value of any type, with its type */
            case 0x8B: {
                const uint32_t type = Half(w), align = alignmentOf(type);
                const Addr to = top - A(w);
                store32(to, 0);
                leave();
                c->gpr[3] = to; c->gpr[4] = (to + 7 + align) & (0u - align); c->gpr[5] = type;
                callFunction(c, func_0032D038, 0x000E04D0);
                back();
                break;
            }
            case 0x8C: {
                const Addr to = top - A(w);
                leave();
                c->gpr[3] = (to + sizeOf(Half(w)) + 3) & ~3u; c->gpr[4] = to; c->gpr[5] = Half(w);
                callFunction(c, func_0032CDD8, 0x000E0534);
                back();
                break;
            }

            default:
            unknown:
                next = at;
                leave();
                sayLeft(w >> 24, at);
                store32(kRunning + 4, load32(kRunning + 4) - 1);
                c->gpr[3] = self;
                c->lr = entryLr;
                return false;
            }
        called:                                                  /* the game's code has run */
            break;
        }
        if (UNLIKELY(load8(self + kFault))) { stop(c, self); break; }
    }
    store32(kRunning + 4, load32(kRunning + 4) - 1);
    return true;
#undef JUMP
#undef DROP
#undef CALL
#undef BOOL
}

/* 000DB480(number) -> the running script with it, or 0. The numbers count up and are never given twice, so what was found once
 * is looked at first, and one that is gone need not be searched again. */
bool script_find(ppu_context* c)
{
    struct Known { uint32_t number, script; };
    static Known s_known[1024];
    static uint32_t s_newest;
    const uint32_t number = argInt(c, 3), newest = load32(kNewestNumber);
    const Addr first = load32(kNewestNumber + 4);
    if (!mainThread(c)) return false;
    if (number >= newest) { returnAddr(c, 0); return true; }     /* (-1: none) */
    if (newest < s_newest) for (Known& k : s_known) k = Known{0, 0};                       /* they were counted anew */
    s_newest = newest;
    Known& known = s_known[number & 1023];
    if (known.number == number + 1) {
        const Addr s = known.script;
        if (!s) { returnAddr(c, 0); return true; }
        const Addr before = load32(s + kPreviousScript);
        if (load32(s + kNumber) == number && (before ? load32(before + kNextScript) : first) == s) { returnAddr(c, s); return true; }
    }
    Addr s = load32(kNewestNumber + 8);                          /* the newest first */
    while (s && load32(s + kNumber) != number) s = load32(s + kPreviousScript);
    known = Known{number + 1, s};
    returnAddr(c, s);
    return true;
}

}   /* namespace game */
