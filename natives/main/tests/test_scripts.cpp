/* The machine that runs the game's scripts, next to the translated one: programs put together at random out of every instruction, with
 * calls, loops, scopes and references that are counted to zero; and the search for a running script by its number. */
// pc: scripts.cpp memory_blocks.cpp
// translated: 000DF220 000DC228 000DC150 000DC0E0 000DC198 000DC280 000DB350 000DB360 000DB3C8 000DB420 000DB920 000DBA60 000DBB98 000DBC88 000DBDC0 000DCAD0 000DD6F8
// translated: 00292A88 00292C08 00292708 002933A0 00292438 002923C8 002930D8 00292868 00292618 00292770 00292B00 00296250 00296710 002968D8 00293E10 00293CE8 00293C28 00293C90 00293D48
// translated: 00293218 00293300 00293590 00292380 002927F8 00292A48 004BE080 00360988 003608D0 00360BE0 00360A40 003601A8 0035FED8 0046F7C8 00489F58 00489D50 00489400 00489388 00489288
// translated: 00489830 004897B8 00489648 000DB448 000DCDD0 000DCA58 004BDC90 004BDF50 004BDED8 004BDDC8 00387D78 00297768 00297B28 00297C10 00297C20 00296E98 00297200 00297118 00297EC8 00297E80
// translated: 00296FF8 002970E0 00297270 00297688 00296EB0 002973A8 0044A5B8 00452B88 004447C0 000A8D90 000A8DB0 0006D2E8 0006D310 003621E0 00452AB0 000DB480 00488EB8 00448368
#include "translated_harness.h"

using namespace harness;
using namespace game;

enum : uint32_t { kMethods = 0x00010000, kParts = 0x00011000, kClassOf = 0x00012000 };
static Addr s_self, s_thread, s_heap, s_code, s_codeEnd;
static uint64_t s_ticks[2];
static int s_ops[256], s_left, s_waits, s_faults, s_freed, s_grown;

static uint64_t answer(ppu_context* c, uint32_t address, int number)
{
    const uint32_t r3 = (uint32_t)c->gpr[3], r4 = (uint32_t)c->gpr[4];
    const auto take = [&](uint32_t bytes) { const Addr a = (r32(s_heap) + 15) & ~15u; w32(s_heap, a + bytes); if (a + bytes > kArena + kArenaBytes) { fprintf(stderr, "heap\n"); exit(3); } return a; };
    switch (address) {
    case 0x003624D0: case 0x003622E0: return take(r3);
    case 0x003622B8: s_grown++; return take(r32(r3));
    case 0x00489470: { const Addr a = take(0x40), e = take(8 * 10); for (uint32_t k = 0; k < 0x40; k += 4) w32(a + k, 0); w32(a + 0x1C, e); w32(a + 0x28, 10); return a; }
    case 0x000E2958: w32(r3 + 0x6C, r4); return 0;
    case 0x00311408: { const Addr t = take(0x40); w32(t, 1); w32(r3, t); return 0; }
    case 0x00297F20: { const Addr types = take(16); w32(types + 4, 0); w32(r3, 0); w32(r3 + 4, r4); w32(r3 + 8, types); w32(r3 + 12, 0); return 0; }
    case 0x003109A0: case 0x0004E658: case 0x00361FD8: case 0x00472800: s_freed++; return 0;
    case 0x001706A0: return 0;
    case kParts: return r3 + 0x40;
    case kParts + 4: return r3 + 0x20;
    case kClassOf: return r32(r3 + 0x10);
    }
    if (address >= kMethods && address < kMethods + 64) {
        uint32_t h = ((uint32_t)number + r32(s_self + 0x78)) * 2654435761u;
        h ^= h >> 15;
        if (r4) w32(r4, address == kMethods ? h & 0xFFFF : 0);
        if (h % 41 == 0) { w32(s_self + 0x6C, 2 + (h >> 8) % 3); s_waits++; }
        if (h % 89 == 0) { w8(s_self + 0x7C, 1); s_faults++; }
    }
    return 0;
}
static bool unread(uint32_t address, int argument)
{
    switch (address) {
    case 0x003624D0: case 0x003622E0: case 0x003622B8: case 0x00361FD8: case 0x003109A0: case 0x0004E658: case 0x00472800: case kClassOf: case 0x001706A0: return argument > 0;
    case 0x00489470: return true;
    }
    return false;
}

/* ---- things for the scripts to work on ---- */
static Addr s_vtable, s_group, s_plainClass, s_programs[4], s_scopes[4], s_functions[6], s_things[8], s_objects[4], s_methods, s_parts;
static const uint32_t kTypes[8] = {2, 0x8002, 0x2001, 0x2002, 16, 14, 18, 19};
static Addr newScope(Addr parent, Addr program, uint32_t holders)
{
    const Addr a = room(0x40), e = room(8 * 12), v = room(0x300), names = room(16), entries = room(16 * 20);
    w32(a, holders); w32(a + 0x0C, parent); w32(a + 0x10, names); w32(a + 0x14, program);
    w32(a + 0x18, v); w32(a + 0x1C, e); w32(a + 0x28, 12); w32(a + 0x2C, v); w32(a + 0x30, 0x300);
    w32(names + 4, entries); w32(names + 8, 18);
    for (uint32_t k = 0; k < 18; k++) {                          /* names 100 to 107: one of each kind; 110 on: numbers, points and such */
        const bool plain = k >= 8;
        w32(entries + 16 * k, k == 17 ? 107 : 100 + k); w32(entries + 16 * k + 4, plain ? 0x20 + 0x10 * (k - 8) : 0x100 + 0x20 * k);
        static const uint32_t kPlain[10] = {1, 2, 3, 4, 5, 9, 10, 11, 7, 19};
        w32(entries + 16 * k + 8, plain ? kPlain[k - 8] : kTypes[k]); w8(entries + 16 * k + 12, rnd(8) != 0);
    }
    w32(names + 0x30, 0);
    for (uint32_t k = 0; k < 0x100; k += 4) w32(v + k, rnd());
    return a;
}
static uint32_t holders() { static const uint32_t k[4] = {0, 1, 2, 9}; return k[rnd(4)]; }
static Addr newList(uint32_t type, uint32_t n)
{
    const Addr a = room(16), e = room(16 * n + 16);
    w32(a, e); w32(a + 4, n); w32(a + 8, type); w32(a + 12, rnd(5) ? holders() : ~0u);
    for (uint32_t k = 0; k < 4 * n; k++) w32(e + 4 * k, type == 2 || type == 4 ? rnd(6) : 0);
    return a;
}
static Addr newThing()                                           /* (its class, its programs and tables for B0, too) */
{
    const Addr a = room(0x80);
    w32(a, s_vtable); w32(a + 4, holders()); w32(a + 0x10, rnd(4) ? s_plainClass : s_group);
    return a;
}
static Addr newText() { const Addr a = room(0x40); w32(a, holders()); return a; }
static Addr newBound() { const Addr a = room(16), types = room(16), v = room(64); w32(a, holders()); w32(a + 8, types); w32(a + 12, v); return a; }

/* ---- a program ---- */
static Addr s_at;
static int s_cost, s_costs[6];                                   /* calls, a function's with all it calls */
static void word(uint32_t v) { w32(s_at, v); s_at += 4; if (s_at > s_codeEnd) { fprintf(stderr, "code\n"); exit(3); } }
static void op(uint32_t what, uint32_t a = 0, uint32_t b = 0, uint32_t c = 0) { s_ops[what]++; word(what << 24 | a << 16 | b << 8 | c); }
static void opHalf(uint32_t what, uint32_t a, uint32_t half) { op(what, a, half >> 8 & 255, half & 255); }
static void push(const uint32_t* v, uint32_t words) { op(1, words * 4, 16); for (uint32_t k = 0; k < words; k++) word(v[k]); }
static uint32_t bits(float f) { return bitsOf(f); }
static float number() { switch (rnd(12)) { case 0: return 0; case 1: return 1; case 2: return -1; case 3: return rndf(-1e9f, 1e9f); default: return rndf(-50, 50); } }
static uint32_t whole() { return rnd(4) ? (uint32_t)((int32_t)rnd(20) - 6) : rnd(); }
/* the words of a value of a kind (1, 2 or 4) */
static uint32_t value(uint32_t kind, uint32_t* v)
{
    switch (kind) {
    case 1: v[0] = rnd(8) ? newList(rnd(3) ? 2 : kTypes[1 + rnd(7)], 1 + rnd(5)) : 0; return 1;
    case 2: case 3: v[0] = rnd(6) ? newThing() : 0; return 1;
    case 4: v[0] = 2; v[1] = rnd(); return 2;
    case 5: { const Addr f = s_functions[5]; for (int k = 0; k < 4; k++) v[k] = r32(f + 4 * (uint32_t)k); if (rnd(2)) v[2] = s_scopes[1 + rnd(3)]; return 4; }
    case 6: v[0] = rnd(6) ? newText() : 0; return 1;
    default: v[0] = rnd(6) ? newBound() : 0; return 1;
    }
}
static const uint32_t kWords[8] = {1, 1, 1, 1, 2, 4, 1, 1};
static uint32_t place(uint32_t kind) { return kind ? 0x100 + 0x20 * kind + (kind == 5 ? 0 : 16 * rnd(2)) : 4 * rnd(56); }

static void jumpOver(uint32_t what, void (*inside)(int), int levels)
{
    const Addr jump = s_at;
    op(what);
    s_ops[what]++;
    inside(levels);
    w16(jump + 2, (uint16_t)(s_at - jump));
}
static void snippet(int levels, int function);
static void nothing(int) { op(0); op(0x89); }

/* a reference on the stack, held: 16 bytes */
static void pushHeld(uint32_t kind)
{
    uint32_t v[4] = {0, 0, 0, 0};
    value(kind, v);
    push(v, 4);
    op(0x22, 0, 16, kind);
}
/* what a function is given: 16 bytes, by its number */
static void givenTo(int f, uint32_t* v)
{
    if (f % 3 == 0) { value(6, v); value(1, v + 1); value(2, v + 2); value(7, v + 3); }
    else if (f % 3 == 1) { value(4, v); value(3, v + 2); value(1, v + 3); }
    else value(5, v);
}
static void takeGiven(int f)                                     /* (from its end: 16, 12, 8, 4) */
{
    static const uint32_t k[3][4] = {{6, 1, 2, 7}, {4, 0, 3, 1}, {5, 0, 0, 0}};
    for (uint32_t i = 0; i < 4; i++) {
        const uint32_t kind = k[f % 3][i];
        if (kind && rnd(3)) { op(3 + kind, kWords[kind] * 4, 16 - 4 * i); word(place(kind)); }
    }
}
static void snippet(int levels, int function)
{
    uint32_t v[64];
    const uint32_t level = rnd((uint32_t)levels);
    switch (rnd(40)) {
    case 0: case 1: case 2: {                                    /* whole numbers and conditions on them */
        static const uint8_t k[] = {0x4B, 0x51, 0x59, 0x63, 0x6A, 0x80, 0x81, 0x82, 0x84, 0x6C, 0x6D, 0x6E, 0x6F, 0x70, 0x71, 0x78, 0x79, 0x7A, 0x7B, 0x7C, 0x7D};
        v[0] = rnd(); v[1] = rnd(); v[2] = whole(); v[3] = rnd(5) ? whole() : v[2];
        push(v, 4);
        op(k[rnd(sizeof k)]);
        op(0x3A, 8);
        if (rnd(2)) op(0x0C, 4, level, 4), word(place(0)); else op(0x3A, 8);
        break;
    }
    case 3: case 4: case 5: {                                    /* numbers */
        static const uint8_t k[] = {0x4C, 0x52, 0x5A, 0x64, 0x6B, 0x72, 0x73, 0x74, 0x75, 0x76, 0x77, 0x83, 0x85, 0x4D, 0x53, 0x54};
        const uint8_t what = k[rnd(sizeof k)];
        v[0] = rnd(); v[1] = rnd(); v[2] = what == 0x4D || what == 0x53 || what == 0x54 ? whole() : bits(number()); v[3] = what == 0x54 ? whole() : rnd(5) || what == 0x4D || what == 0x53 ? bits(number()) : v[2];
        if ((what == 0x64 || what == 0x6B) && !(v[3] << 1)) v[3] = bits(3.5f);
        push(v, 4); op(what); op(0x3A, 16);
        break;
    }
    case 6: {                                                    /* one operand, 8 below */
        static const uint8_t k[] = {0x8D, 0x8E, 0x8F, 0x90, 0x9D, 0x96, 0x9B};
        const uint8_t what = k[rnd(sizeof k)];
        v[0] = rnd(); v[1] = rnd(); v[2] = rnd(); v[3] = rnd(4) ? rnd() : 0;
        if (what == 0x8F) { static const float f[] = {0, 1.5f, -2.5f, 3e9f, -3e9f, 77.7f}; v[3] = bits(f[rnd(6)]); }
        if (what >= 0x96 && what != 0x9D) v[3] = rnd(5) ? newList(2, rnd(6)) : 0;
        push(v, 4); op(what); op(0x3A, 16);
        break;
    }
    case 7: {                                                    /* conditions and jumps */
        v[0] = rnd(); v[1] = rnd(); v[2] = rnd(); v[3] = (rnd() & 0xFFFF0000u) | rnd(2) << 8 | rnd(2);
        push(v, 4);
        op(rnd(2) ? 0x7E : 0x7F);
        if (rnd(2)) op(0x88);
        op(0x3A, 2);
        const uint32_t what = 0x43 + rnd(3);
        jumpOver(what, nothing, levels);
        if (what == 0x43) op(0x3A, 13); else { op(0x3B, 3); op(0x3A, 15); op(0x01, 0, 16); }      /* (one byte more or less: aligned again) */
        op(0x01, 0, 16);
        break;
    }
    case 8: case 9: {                                            /* points */
        static const uint8_t k[] = {0x4E, 0x4F, 0x55, 0x56, 0x57, 0x5B, 0x60, 0x61, 0x62, 0x65, 0x67, 0x68, 0x69, 0x92};
        const uint8_t what = k[rnd(sizeof k)];
        for (int i = 0; i < 12; i++) v[i] = bits(number());
        if (what == 0x92) v[8] = rnd(4);
        if (what >= 0x65 && what <= 0x69) v[8] = bits(rndf(0.1f, 9));
        push(v, 12); op(what); op(0x3A, 48);
        break;
    }
    case 10: case 11: {                                          /* matrices */
        static const uint8_t k[] = {0x50, 0x58, 0x5C, 0x5D, 0x5E, 0x5F, 0x66, 0x93, 0x94};
        const uint8_t what = k[rnd(sizeof k)];
        for (int i = 0; i < 48; i++) v[i] = bits(number());
        if (what == 0x66) v[44] = bits(rndf(0.1f, 9));
        if (what >= 0x93) { v[44] = rnd(4); v[45] = rnd(4); }
        push(v, 48); op(what); op(0x3A, 192);
        break;
    }
    case 12: case 13: {                                          /* plain variables */
        for (int i = 0; i < 4; i++) v[i] = rnd();
        const uint32_t n = 4 * (1 + rnd(4)), to = 4 * rnd(52);
        push(v, 4);
        op(rnd(2) ? 0x0C : 0x14, n, level, 16 - n); word(to);
        op(0x3B, 16);
        op(0x1C, n, level); word(to);
        op(0x3D, n < 16 ? n : 13);
        op(0x3A, 16);
        break;
    }
    case 14: {                                                   /* a constant block */
        const uint32_t n = 1 + rnd(24), skip = 4 * rnd(3);
        op(0x0B, n, skip); word(4 * rnd(40));
        for (uint32_t k = 0; k < skip; k += 4) word(rnd());
        for (uint32_t k = 0; k < n; k += 4) word(rnd());
        op(2, rnd(256)); op(0x01, 0, 16); op(0x3A, 16);
        break;
    }
    case 15: case 16: case 17: case 18: case 19: {               /* references into variables and back */
        const uint32_t kind = 1 + rnd(7), n = kWords[kind] * 4, to = place(kind);
        pushHeld(kind);
        uint32_t w[4] = {0, 0, 0, 0};
        value(kind, w);
        for (uint32_t k = kWords[kind]; k--;) w[4 - kWords[kind] + k] = w[k];
        push(w, 4);
        op((rnd(4) ? 0x14 : 0x0C) + kind, n, level, 16 - n); word(to);
        op(0x3B, 16);
        op(0x1C, n, level); word(to);
        op(0x22, 0, n, kind);
        op(0x3A, 16 + (rnd(2) ? 16 : 0));
        op(0x01, 0, 16);
        break;
    }
    case 20: case 21: {                                          /* a block with variables of its own */
        if (levels > 5) { op(0xA4); break; }
        const bool first = rnd(3) == 0;
        opHalf(first ? 0x1D : 0x1E, 0, 0x300); word(rnd());
        if (first) word(rnd(2) ? 0 : 0x1000);
        for (uint32_t k = rnd(4); k--;) snippet(levels + 1, function);
        if (rnd(3) == 0) opHalf(0x21, 0, 4 * rnd(100));
        if (rnd(3) == 0) { op(0x3B, 16); op(0x3F); op(0x3A, 16); }
        op(0x1F);
        break;
    }
    case 22: case 23: case 24: {                                 /* a call */
        const int callee = rnd(4) ? function + 1 + (int)rnd((uint32_t)(5 - function > 0 ? 5 - function : 1)) : 5;
        if (function >= 5 || s_cost + s_costs[callee] > 200) { op(0x8A); break; }
        s_cost += s_costs[callee];
        for (int i = 0; i < 8; i++) v[i] = rnd();
        givenTo(callee, v + 4);
        push(v, 8);                                              /* the result's place, arguments */
        if (callee < 5 || rnd(2)) {
            const Addr f = s_functions[callee];
            for (int k = 0; k < 4; k++) v[k] = r32(f + 4 * (uint32_t)k);
            if (rnd(12) == 0) v[0] = 0;
            push(v, 4);
            op(0x3E, 16);
        } else {
            v[0] = v[1] = v[2] = 0; v[3] = rnd(20) ? s_programs[0] : 0;
            push(v, 4);
            op(0x37, 16); word(function < 4 && rnd(8) ? 200 : 105); word(rnd());
        }
        op(0x3A, 32);
        break;
    }
    case 25: case 26: {                                          /* methods */
        const uint32_t type = kTypes[rnd(8)], what = 0x34 + rnd(6);
        if (what == 0x37) { op(0xA4); break; }
        v[0] = v[1] = v[2] = 0; v[3] = rnd(25) ? newThing() : 0;
        push(v, 4);
        if (rnd(3)) opHalf(what, 16, type); else opHalf(what, 0, rnd(6));                      /* (0: nobody wants the result) */
        if (what != 0x36 && what != 0x39) { word(rnd()); word(s_methods + 8 * (type == 2 || type == 14 || type == 16 ? 0u : 1u)); }
        else s_ops[what]++;
        op(0x3A, 16);
        break;
    }
    case 27: case 28: case 29: {                                 /* fields */
        static const uint8_t k[] = {0x23, 0x26, 0x24, 0x25, 0x30, 0x33, 0x2A, 0x2B, 0x2C, 0x2D, 0x2E, 0x2F, 0x31, 0x32};
        static const uint16_t kKinds[] = {1, 2, 3, 4, 5, 6, 9, 10, 11, 7, 0x2001, 0x1003, 0x8002, 0x8004};
        const uint8_t what = k[rnd(sizeof k)];
        const uint32_t type = kKinds[rnd(14)], object = rnd(25) ? s_objects[rnd(4)] : 0;
        const bool write = what == 0x23 || what == 0x26 || what == 0x33 || what == 0x2A || what == 0x2C || what == 0x31 || what == 0x32;
        for (int i = 0; i < 24; i++) v[i] = rnd();
        if (write) v[0] = object;
        else for (int i = 0; i < 24; i++) v[i] = object;
        push(v, 24);
        opHalf(what, 96, type);
        const bool direct = what <= 0x26 || what == 0x30 || what == 0x33;
        word(direct ? 0x60 + 4 * rnd(20) : what < 0x2E ? s_parts : (uint32_t)s_vtable + 0x40);
        if (what == 0x30 || what == 0x33 || (what >= 0x2A && what < 0x2E)) word(rnd(64));
        const uint32_t way = rnd(3);
        word(way == 0 ? 0 : way == 1 ? s_parts : 1 + 0x10); word(way == 2 ? 0 : 16 * rnd(3));
        op(0x3A, 96);
        break;
    }
    case 30: {                                                   /* a loop over a list */
        const uint32_t kind = rnd(3) ? 0 : 1 + rnd(7);
        const Addr list = newList(kTypes[kind], kind ? 1 : 1 + rnd(4));
        if (kind) for (uint32_t k = 0; k < 4; k++) w32(r32(list) + 4 * k, 0);
        if (kind == 6) w32(r32(list), newText());
        v[0] = v[1] = 0; v[2] = rnd(8) ? list : 0; v[3] = 0;
        push(v, 4);
        const Addr loop = s_at;
        op(0x46);
        opHalf(0x47, 0, place(kind));
        op(0x48);
        opHalf(0x42, 0, (uint32_t)(loop - s_at) & 0xFFFF);
        w16(loop + 2, (uint16_t)(s_at - loop));
        op(0x3A, 16);
        break;
    }
    case 31: {                                                   /* values of a list */
        const bool any = rnd(2);
        const Addr list = newList(rnd(2) ? 2 : 4, 1 + rnd(4));
        for (int i = 0; i < 8; i++) v[i] = rnd();
        v[4] = rnd(30) ? list : 0; v[5] = rnd(30) ? rnd(r32(list + 4)) : 9;
        push(v, 8);
        op(any ? 0x9C : 0x91, 32, 16);
        op(0x3A, 32);
        break;
    }
    case 32: {                                                   /* a new list of the values that pass, or of new ones */
        const Addr list = newList(2, 3);
        w32(list + 12, 3);
        if (rnd(2)) {
            v[0] = 0; v[1] = list; v[2] = 0; v[3] = 1;
            push(v, 4); op(0x3A, 3); op(0x4A); op(0x3B, 1); op(0x4A); op(0x3A, 12); op(0x01, 0, 16);
        } else {
            v[0] = 0; v[1] = list; v[2] = 0; v[3] = rnd();
            push(v, 4); opHalf(0x49, 16, 2); op(0x3B, 4); opHalf(0x49, 16, 2); op(0x3A, 12); op(0x01, 0, 16);
        }
        break;
    }
    case 33: {                                                   /* more about lists */
        const Addr a = newList(2, 1 + rnd(4)), b = newList(2, 1 + rnd(4));
        v[0] = rnd(); v[1] = rnd(); v[2] = rnd(6) ? a : 0; v[3] = rnd(6) ? b : 0;
        push(v, 4); op(0x97); op(0x3A, 16);
        for (int i = 0; i < 8; i++) v[i] = rnd(6);
        push(v, 8); opHalf(0x95, rnd(5), rnd(2) ? 2 : 3); op(0x3A, 32);
        for (int i = 0; i < 8; i++) v[i] = rnd(6);
        for (int i = 2; i < 8; i++) v[i] = 0;
        const uint32_t what = 0x98 + rnd(2);
        v[1] = rnd(6); v[2] = rnd(6) ? a : 0; v[3] = v[2];
        push(v, 4); opHalf(what, 16, 2); op(0x3A, 16);
        break;
    }
    case 34: {                                                   /* a value of any type */
        for (int i = 0; i < 8; i++) v[i] = rnd();
        push(v, 8); opHalf(rnd(2) ? 0x8B : 0x8C, 32, 2 + rnd(2)); op(0x3A, 32);
        break;
    }
    case 35: {                                                   /* a text, a bound function */
        for (int i = 0; i < 16; i++) v[i] = rnd();
        push(v, 16);
        if (rnd(2)) op(0x9E, 2 + 2 * rnd(2)); else { op(0xA6, 16, 32); word(s_code); word(rnd()); }
        op(0x3A, 64);
        break;
    }
    case 36: {                                                   /* bound values */
        const Addr bound = newBound();
        w32(bound, 5);
        for (int i = 0; i < 8; i++) v[i] = bound;
        push(v, 8); op(0xA7, 32, 4 * rnd(4), 4 + 4 * rnd(3)); op(0x3A, 32);
        const uint32_t kind = 1 + rnd(7);
        for (int i = 0; i < 8; i++) v[i] = bound;
        v[7] = 0;
        if (rnd(3)) { v[7] = rnd(); push(v, 8); opHalf(0xA8, 4 * rnd(8), 2); }
        else { uint32_t w[4]; const uint32_t n = value(kind, w); for (uint32_t i = 0; i < n; i++) v[8 - n + i] = w[i]; push(v, 8); opHalf(0xA8 + kind, 32, kTypes[kind]); }
        op(0x3A, 32);
        break;
    }
    case 37: {                                                   /* variables of other programs */
        const uint32_t kind = rnd(18), name = kind < 8 ? 100 + kind : 102 + kind;
        static const uint32_t kPlain[10] = {1, 2, 3, 4, 5, 9, 10, 11, 7, 19};
        const uint32_t type = kind < 8 ? kTypes[kind] : kPlain[kind - 8];
        for (int i = 0; i < 16; i++) v[i] = rnd(40) ? s_programs[rnd(2)] : 0;
        if (rnd(2)) {
            for (int i = 1; i < 16; i++) v[i] = 0;
            if (kind && kind < 8) { uint32_t w[4]; const uint32_t n = value(kind, w); for (uint32_t i = 0; i < n; i++) v[1 + i] = w[i]; }
            push(v, 16); opHalf(0x27, 64, type);
        } else { push(v, 16); opHalf(0x28, 64, type); }
        word(name < 118 || rnd(8) == 0 ? (kind >= 8 ? name - 2 : name) : 100);
        op(0x3A, 64);
        op(0x3B, 16); op(0x29); word(rnd(3) ? 105 : 300); op(0x3A, 16);
        break;
    }
    case 38: {                                                   /* things by number; what has the caller given? */
        op(0x3B, 16); opHalf(0xB0, rnd(2), rnd(6)); op(0x3A, 16);
        static const uint8_t k[] = {0x20, 0xA1, 0xA2, 0xA3, 0xB7, 0xB8, 0xA5};
        op(k[rnd(sizeof k)]); word(rnd());
        if (rnd(3) == 0) { op(rnd(2) ? 0x9F : 0xA0); for (int i = 0; i < 4; i++) word(rnd()); }
        if (rnd(3) == 0) { op(0xB5); for (int i = 0; i < 3; i++) word(rnd()); op(0xB6); for (int i = 0; i < 4; i++) word(rnd()); }
        for (int i = 0; i < 4; i++) v[i] = rnd();
        push(v, 4); opHalf(0xB3, 16, 1 + rnd(5)); for (int i = 0; i < 3; i++) word(rnd());
        opHalf(0xB4, 12, 2); for (int i = 0; i < 4; i++) word(rnd());
        op(0x3A, 16);
        break;
    }
    default: {                                                   /* references that move on the stack */
        const uint32_t kind = 1 + rnd(7);
        pushHeld(6);
        for (int i = 0; i < 4; i++) v[i] = rnd();
        push(v, 4);
        pushHeld(kind);
        op(0x3B, 16);
        op(0x3C, 16, 16, 16);                                    /* down onto the plain words */
        op(0x3A, 64);
        break;
    }
    }
}

static void functionBody(int f)
{
    const uint32_t args = rnd(4);
    opHalf(0x1E, 0, 0x300); word(0);
    for (uint32_t k = 0; k < args; k++) { op(3, 4, 4 + 4 * rnd(4)); word(4 * rnd(50)); }
    takeGiven(f);
    if (rnd(3) == 0) { const Addr j = s_at; opHalf(0x41, 4, 0); op(0x89); w16(j + 2, (uint16_t)(s_at - j)); }
    for (uint32_t n = 1 + rnd(5); n--;) snippet(3, f);
    op(0x1F);
    if (rnd(3)) {
        const uint32_t kind = rnd(3) ? 0 : 1 + rnd(7);
        uint32_t v[4] = {rnd(), rnd(), rnd(), rnd()};
        if (kind) { v[1] = v[2] = v[3] = 0; value(kind, v); }
        push(v, 4);
        op(0x40, 32, kind ? 16 : 4 * (1 + rnd(4)), kind);
    } else op(0x40);
}

static void build()
{
    clearArena();
    static bool told;
    if (!told) { w32(0x0074FB1C + 8, 300); w32(0x0074FB1C + 2 * 72 + 8, 150); told = true; }
    s_heap = room(16); s_thread = room(0x100); s_vtable = room(0x80); s_plainClass = room(16); s_group = room(16); s_methods = room(16); s_parts = room(16);
    for (uint32_t k = 0; k < 2; k++) { w32(s_methods + 8 * k, kMethods + 4 * k); w32(s_methods + 8 * k + 4, 0x0078BFC0); w32(s_parts + 8 * k, kParts + 4 * k); w32(s_parts + 8 * k + 4, 0x0078BFC0); }
    const Addr classOf = room(16);
    w32(classOf, kClassOf); w32(classOf + 4, 0x0078BFC0);
    w32(s_vtable + 8, classOf); w32(s_vtable + 0x10, s_parts + 8);
    w32(s_plainClass + 4, 5); w32(s_group + 4, 191);
    s_code = room(0x30000); s_codeEnd = s_code + 0x30000;
    for (Addr& t : s_things) t = newThing();
    for (Addr& o : s_objects) { o = room(0x300); for (uint32_t k = 0; k < 0x300; k += 4) w32(o + k, k % 16 ? rnd() : (uint32_t)s_vtable); }
    for (Addr& p : s_programs) {                                 /* +10 its class and its scope, +18 the things it names */
        p = room(0x80);
        const Addr table = room(0x60), numbers = room(4 * 8);
        w32(p, s_vtable); w32(p + 0x18, table); w32(table + 0x14, 0); w32(table + 0x4C, numbers);
        for (uint32_t k = 0; k < 6; k++) w32(numbers + 4 * k, s_things[k]);
    }
    s_scopes[0] = newScope(0, s_programs[0], 1000);
    s_scopes[1] = newScope(s_scopes[0], s_programs[0], 1000);
    s_scopes[2] = newScope(s_scopes[1], s_programs[1], 1000);
    s_scopes[3] = newScope(s_scopes[0], s_programs[rnd(4)], 1000);
    /* a program's class and its scope share a field here: the scope has to look like a class, too */
    for (int k = 0; k < 4; k++) { w32(s_programs[k] + 0x10, s_scopes[k == 1 ? 2 : 0]); }
    for (Addr s : s_scopes) w32(s + 4, 7);
    s_at = s_code;
    for (Addr& f : s_functions) f = room(16);
    for (int f = 5; f >= 0; f--) {
        w32(s_functions[f], s_at); w32(s_functions[f] + 4, rnd()); w32(s_functions[f] + 8, s_scopes[1 + rnd(3)]); w32(s_functions[f] + 12, rnd());
        s_cost = 1;
        functionBody(f);
        s_costs[f] = s_cost;
    }
    s_cost = 0;
    /* a function that can be found by its name: 200 */
    const Addr names = r32(s_scopes[0] + 0x10), entry = r32(names + 4) + 16 * 18;
    w32(names + 8, 19); w32(entry, 200); w32(entry + 4, 0x2C0); w32(entry + 8, 14); w8(entry + 12, 1);
    for (uint32_t k = 0; k < 16; k += 4) w32(r32(s_scopes[0] + 0x2C) + 0x2C0 + k, r32(s_functions[5] + k));
    for (Addr s : s_scopes) for (uint32_t k = 0; k < 16; k += 4) w32(r32(s + 0x2C) + 0x100 + 0x20 * 5 + k, r32(s_functions[5] + k));

    s_self = room(0xA0);
    const Addr stack = room(0x2000), owned = room(8 * 400), calls = room(24 * 40), programs = room(16 * 40), running = room(64), main = s_at;
    const bool tight = rnd(2);
    w32(s_self, 1); w32(s_self + 4, s_programs[1]); w8(s_self + 0xC, rnd(4) == 0);
    w32(s_self + 0x10, main); w32(s_self + 0x14, stack); w32(s_self + 0x18, 0); w32(s_self + 0x20, 0x2000);
    w32(s_self + 0x24, stack); w32(s_self + 0x28, stack + 0x40); w32(s_self + 0x2C, stack);
    w32(s_self + 0x30, stack); w32(s_self + 0x34, owned); w32(s_self + 0x40, tight ? 2 : 400);
    w32(s_self + 0x44, 3); w32(s_self + 0x48, s_scopes[2]);
    w32(s_self + 0x4C, calls); w32(s_self + 0x58, tight ? 2 : 40);
    w32(s_self + 0x5C, programs); w32(s_self + 0x60, 1); w32(s_self + 0x68, tight ? 2 : 40);
    w32(programs + 8, s_programs[1]); w32(programs + 12, programs + 8);
    w32(calls, 0); w32(calls + 4, s_scopes[1]); w32(calls + 20, 0); w32(s_self + 0x50, 1);
    w32(s_self + 0x6C, 1); w32(s_self + 0x78, rnd());
    w32(0x007BBB90, running); w32(0x007BBB94, 0);
    for (uint32_t n = 4 + rnd(30); n--;) snippet(3, -1);
    if (rnd(6) == 0) op(0x9A);                                   /* one that does not exist */
    if (rnd(3)) op(0xB1); else { op(0x40); }
    w32(s_heap, room(0x40000));
}

int main(int argc, char** argv)
{
    start(argc > 1 ? argv[1] : 0);
    const int runs = argc > 2 ? atoi(argv[2]) : 6000;
    s_answer = answer; s_unread = unread;
    watch(0x007BBB80, 0x40); watch(0x009B6A00, 0x200);
    for (int i = 0; i < runs; i++) {
        build();
        ppu_context c;
        cleanContext(&c);
        c.gpr[3] = s_self;
        c.gpr[13] = s_thread + 0x7010;                           /* (the thread's own random numbers) */
        const ppu_context in = c;
        /* a script the PC version leaves in its middle goes on in the game's */
        const auto pc = [](ppu_context* x) { const uint64_t t = __builtin_ia32_rdtsc(); if (!script_run(x)) { s_left++; func_000DF220(x); } s_ticks[0] += __builtin_ia32_rdtsc() - t; return true; };
        const auto game = [](ppu_context* x) { const uint64_t t = __builtin_ia32_rdtsc(); func_000DF220(x); s_ticks[1] += __builtin_ia32_rdtsc() - t; };
        if (!compare("script_run", pc, game, in, false, false) && s_failed > 5) break;
    }
    /* the search by number */
    Addr nodes[300];
    clearArena();
    for (Addr& n : nodes) n = room(0xA0);
    w32(0x007D1E00, 1); w32(0x007D1E04, 0); w32(0x007D1E08, 0);
    int found = 0;
    for (int i = 0; i < 20000 && s_failed < 6; i++) {
        const Addr n = nodes[rnd(300)];
        if (!r32(n)) {                                           /* a new one at the end */
            const uint32_t number = r32(0x007D1E00), last = r32(0x007D1E08);
            w32(0x007D1E00, number + 1); w32(n, 1); w32(n + 0x78, number); w32(n + 0x88, 0); w32(n + 0x8C, last);
            if (last) w32(last + 0x88, n); else w32(0x007D1E04, n);
            w32(0x007D1E08, n);
        } else if (rnd(2)) {
            const Addr b = r32(n + 0x88), a = r32(n + 0x8C);
            if (a) w32(a + 0x88, b); else w32(0x007D1E04, b);
            if (b) w32(b + 0x8C, a); else w32(0x007D1E08, a);
            w32(n, 0); w32(n + 0x88, 0); w32(n + 0x8C, 0);
        }
        ppu_context c;
        cleanContext(&c);
        c.gpr[3] = rnd(20) ? r32(0x007D1E00) - 1 - rnd(rnd(3) ? 300 : 3000) : ~0u;
        compare("script_find", script_find, func_000DB480, c, true, false);
        found += (uint32_t)s_after[1].gpr[3] != 0;
    }
    /* blocks that may overlap (memmove; the game's version is the harness's here) */
    for (int i = 0; i < 20000 && s_failed < 6; i++) {
        clearArena();
        const Addr block = room(700);
        for (uint32_t k = 0; k < 700; k += 4) w32(block + k, rnd());
        ppu_context c;
        cleanContext(&c);
        const uint32_t n = rnd(4) ? rnd(40) : rnd(300);
        c.gpr[3] = block + 200 + rnd(80); c.gpr[4] = rnd(3) ? c.gpr[3] - 40 + rnd(80) : block + rnd(60); c.gpr[5] = n;
        const Addr to = argInt(&c, 3), from = argInt(&c, 4);
        uint8_t should[700];
        memcpy(should, vm_base + block, 700);
        memmove(should + (to - block), vm_base + from, n);
        if (!memory_move(&c) || argInt(&c, 3) != to || memcmp(should, vm_base + block, 700)) { s_failed++; fprintf(stderr, "memory_move: %u bytes, %d on\n", n, (int)(to - from)); }
    }
    printf("%d scripts, ticks each: the game's code %.0f, PC code %.0f; %d left to the game's version\n", runs, (double)s_ticks[1] / runs, (double)s_ticks[0] / runs, s_left);
    printf("waits %d, faults %d, freed %d, grown %d; numbers found %d\ninstructions not met:", s_waits, s_faults, s_freed, s_grown, found);
    for (int k = 0; k < 0xB9; k++) if (!s_ops[k]) printf(" %02X", k);
    printf("\n");
    return finish("test_scripts");
}
