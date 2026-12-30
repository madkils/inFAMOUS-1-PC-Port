/* The effects' step next to the translated one: random lists with gaps, effects that hang on nodes with joints and without, emitters in all phases,
 * with sounds, that end, begin others and go; what their methods do is made up here, the same for both. */
// pc: effects_step.cpp pose_rate.cpp
// translated: 0021D4B0 0021D3F8 0021D210 00189A08 0021B068 0021FB90 0021E880 0021F4B8 00219C78 00219610 00219690 00189900 0049ACD8 004ACCB8 00219908 0021AFC8 0021AE98 004ACD18 004833D0
#include "translated_harness.h"

using namespace harness;

enum : uint32_t { kKind = 0x00F00000, kBirth = 0x00F00100, kMove = 0x00F00200, kLeave = 0x00F00300, kStop = 0x00F00400, kOther = 0x00F00500, kGoes = 0x00F00600 };
static Addr s_self, s_spare, s_matrix[4];
static uint32_t s_salt;
static int s_births, s_phases, s_moves, s_sounds, s_gone, s_new;
static uint32_t mix(uint32_t a) { a ^= s_salt; a *= 0x9E3779B1u; a ^= a >> 15; a *= 0x85EBCA77u; return a ^ a >> 13; }

static uint64_t answer(ppu_context* c, uint32_t address, int)
{
    const Addr a = (uint32_t)c->gpr[3];
    const uint32_t h = mix(a);
    switch (address) {
    case kKind: return r32(a + 0x40);
    case kBirth: s_births++; return 0;
    case kMove:
        s_moves++;
        if (h % 41 == 0) {                                       /* begins another effect */
            const uint32_t left = r32(s_spare);
            if (left) {
                const Addr entry = r32(s_spare + 4 * left), list = s_self + (h & 1024 ? 84 : 116);
                w32(s_spare, left - 1);
                w32(entry + 8, r32(list + 4)); w32(r32(list) + 4 * r32(list + 4), entry); w32(list + 4, r32(list + 4) + 1);
                s_new++;
            }
        }
        return h % 5 ? 0x100 | (h >> 8 & 3) : 0;
    case kOther: w8((uint32_t)c->gpr[5], h & 1); w8((uint32_t)c->gpr[6], h >> 1 & 1); return 0;
    case 0x0021C110: {                                           /* the next phase */
        const Addr phases = r32(a + 0x14) + 0xA0;
        uint32_t at = r32(a + 0x40) + 1;
        if (at >= r32(phases + 4) && h % 3 == 0 && r32(a + 0x3C) != r32(0x007BC654)) at = 0;      /* (not twice in a frame) */
        w32(a + 0x40, at); w32(a + 0x3C, r32(0x007BC654));
        wf(a + 0x44, at && at < r32(phases + 4) && r32(r32(phases) + 16 * at) == 2 ? 0.01f * (h & 63) : 0); wf(a + 0x48, (float)(h >> 8 & 127));
        s_phases++;
        return 0;
    }
    case 0x003576C8: { const Addr m = r32((uint32_t)c->gpr[4] + 0x44); if (s_silent) for (int k = 0; k < 64; k++) vm_base[a + k] = vm_base[m + k]; return a; }
    case 0x0018A058: s_sounds++; return 0;
    case 0x0021AD88: s_gone++; return 0;
    case 0x004832C0: w32(a + 12, 256); return 0;
    case 0x00387D78: return 64;
    case 0x003876A8: c->fpr[1] = 0.5 * (h & 7); return 0;
    default: return 0;
    }
}
static bool silent(uint32_t address) { return address == kKind || address == 0x003576C8 || address == 0x00126C30 || address == 0x00444AF8; }
static bool unread(uint32_t address, int argument) { return argument > 0 && address != kBirth && address != 0x0018A058 && address != 0x004832C0 && address != kOther; }

static Addr descriptor(uint32_t code) { const Addr d = room(16); w32(d, code); w32(d + 4, 0x0078BFC0); return d; }
static void matrix(Addr m, float spread)
{
    for (int k = 0; k < 3; k++) w3(m + 16 * k, rndf(-1, 1), rndf(-1, 1), rndf(-1, 1));
    w3(m + 48, rndf(-spread, spread), rndf(-spread, spread), rndf(-spread, spread), 1);
}

static Addr s_table[2], s_nodeTable[2], s_forms[24], s_nodes[8];
static Addr makeForm()
{
    const Addr f = room(0x200), phases = room(16 * 6);
    const int n = rnd(5);
    for (int k = 0; k < n; k++) {
        w32(phases + 16 * k, rnd(5) ? 1 + rnd(2) : rnd(3) == 0 ? 3 : 6 + rnd(3));
        wf(phases + 16 * k + 12, rnd(3) ? rndf(0, 0.6f) : -1.0f);
    }
    w32(f + 0xA0, phases); w32(f + 0xA4, n);
    w32(f + 0x7C, rnd(3)); w8(f + 0x104, rnd(2)); w32(f + 0x118, rnd(5) ? ~0u : rnd(3));
    w32(f + 0x12C, rnd(4) != 0); wf(f + 0x114, rndf(5, 60)); w8(f + 0x13A, rnd(3) == 0);
    return f;
}
static Addr makeEffect()
{
    const Addr e = room(0x1C0);
    w32(e + 0x14, s_forms[rnd(24)]);
    matrix(e + 0xB0, 30); matrix(e + 0x120, 30); w3(e + 0x150, rndf(-30, 30), rndf(-30, 30), rndf(-30, 30), rnd(2));
    if (rnd(2)) { w32(e + 0x178, s_nodes[rnd(8)]); w32(e + 0x17C, rnd(4) - 1); }
    wf(e + 0x1A0, rnd(3) ? 1.0f : rndf(0, 2)); w32(e + 0x1A4, rnd(3));
    w8(e + 0x1AC, rnd(4) == 0); w8(e + 0x1AD, rnd(2)); w8(e + 0x1AE, rnd(2)); w8(e + 0x1B0, rnd(2));
    w32(e + 0x104, ~0u); w32(e + 0x10C, ~0u); w32(e + 0x118, ~0u); w32(e + 0x114, ~0u);
    Addr before = 0;
    for (int k = rnd(5); k > 0; k--) {
        const Addr m = room(0x70);
        w32(m, s_table[rnd(8) == 0]); w32(m + 4, 1000); w32(m + 0x14, s_forms[rnd(24)]); w32(m + 0x34, e);
        w32(m + 0x3C, rnd(1000)); w32(m + 0x40, rnd(3)); wf(m + 0x44, rndf(0, 1)); wf(m + 0x48, rndf(0, 300)); w8(m + 0x65, rnd(3) == 0);
        if (rnd(3) == 0) {
            const Addr sound = room(0xC0);
            w32(m + 0x30, sound); w32(sound + 0xB0, rnd(3) | rnd(2) << 4); w32(sound + 0x18, rnd(3));
            w3(sound + 0x28, rndf(-30, 30), rndf(-30, 30), rndf(-30, 30));
        }
        w32(m + 0x6C, before); w32(before ? before + 0x68 : e + 0x170, m);
        before = m;
    }
    w32(e + 0x174, before);
    return e;
}

int main(int argc, char** argv)
{
    start(argc > 1 ? argv[1] : 0);
    s_answer = answer; s_silent = silent; s_unread = unread;
    s_memory[0].bytes = 0x80000;
    watch(0x00914D00, 0x140); watch(0x009B6CC0, 32);
    int kept = 0;
    for (int round = 0; round < 300; round++) {
        clearArena();
        const Addr stop = descriptor(kStop), leave = descriptor(kLeave), birth = descriptor(kBirth), move = descriptor(kMove), goes = descriptor(kGoes);
        for (int k = 0; k < 2; k++) {
            s_table[k] = room(0x40);
            for (int slot = 0; slot < 14; slot++) w32(s_table[k] + 4 * slot, goes);
            w32(s_table[k] + 0x14, descriptor(k ? (uint32_t)kOther : 0x0021FB90u));
            w32(s_table[k] + 0x1C, birth); w32(s_table[k] + 0x24, move); w32(s_table[k] + 0x2C, leave); w32(s_table[k] + 0x30, stop);
            s_nodeTable[k] = 0x30000000 + 0x100 * (2 * round % 14 + k) + 0x100;      /* (their class is kept by address) */
        }
        const Addr kinds[2] = {room(16), room(16)};
        w32(kinds[0] + 4, 4 + rnd(101)); w32(kinds[1] + 4, rnd(2) ? rnd(4) : 105 + rnd(9));
        for (int k = 0; k < 2; k++) w32(s_nodeTable[k] + 8, descriptor(kKind));
        for (int k = 0; k < 8; k++) {
            const Addr n = s_nodes[k] = room(0x100), joints = room(64 * 4);
            w32(n, s_nodeTable[k & 1]); w32(n + 0xF8, joints); w32(n + 0x40, kinds[k & 1]); w32(n + 0x44, joints);
            for (int j = 0; j < 4; j++) matrix(joints + 64 * j, 30);
        }
        for (Addr& f : s_forms) f = makeForm();
        s_self = room(0x200);
        w3(s_self + 48, 1, 2, 3);
        const int effects = 1 + rnd(round % 3 ? 12 : 80);
        const Addr active = room(4 * 512), camera = room(0x100);
        w32(0x00914DD8, active); w32(0x00914DDC, 0); w32(0x00914DE4, rnd(3) ? 256 : 1);
        w32(0x00914DBC, rnd(9) ? camera : 0); w32(0x009B6CC8, 0);
        w3(camera + 0xA0, rndf(-30, 30), rndf(-30, 30), rndf(-30, 30));
        s_spare = room(4 * 40);
        w32(s_spare, 30);
        for (int k = 1; k <= 30; k++) w32(s_spare + 4 * k, makeEffect() + 0x110);
        int in[3] = {0, 0, 0};
        const Addr lists[3] = {room(4 * 256), room(4 * 256), room(4 * 256)};
        for (int k = 0; k < effects; k++) {
            const Addr e = makeEffect();
            const int l = rnd(3);
            while (rnd(4) == 0 && in[l] < 180) in[l]++;          /* gaps */
            w32(e + 0x118, in[l]); w32(lists[l] + 4 * in[l]++, e + 0x110);
            if (rnd(2)) { const uint32_t n = r32(0x00914DDC); w32(e + 0x104, n); w32(active + 4 * n, e + 0x100); w32(0x00914DDC, n + 1); }
        }
        for (int l = 0; l < 3; l++) { if (rnd(3) == 0) in[l]++; w32(s_self + 84 + 16 * l, lists[l]); w32(s_self + 88 + 16 * l, in[l]); w32(s_self + 96 + 16 * l, 256); }
        if (s_next > kArena + s_memory[0].bytes) abort();
        for (int frame = 0; frame < 30; frame++) {
            s_salt = rnd();
            w32(0x007BC654, 1000 + frame * 24); wf(0x007BC658, 1.0f / (30 + rnd(270)));
            ppu_context c;
            cleanContext(&c);
            c.gpr[3] = s_self;
            compare("effects_step", game::effects_step, func_0021D4B0, c, false, false);
            const Addr e = (r32(s_self + 116) && r32(s_self + 120) ? r32(r32(s_self + 116)) : 0);
            if (e) {
                cleanContext(&c); c.gpr[3] = e - 0x110;
                compare("effect_place", game::effect_place, func_0021D210, c, false, true);
            }
            kept += r32(s_self + 88) + r32(s_self + 104) + r32(s_self + 120);
            int left = 0;                                        /* (the scene closes the gaps when it draws) */
            for (uint32_t k = 0; k < r32(0x00914DDC); k++)
                if (const Addr x = r32(active + 4 * k)) { w32(active + 4 * left, x); w32(x + 4, left++); }
            w32(0x00914DDC, left);
            if (rnd(4) == 0) {                                   /* one goes from list to list */
                const int from = rnd(3), to = rnd(3);
                const Addr f = s_self + 84 + 16 * from, t = s_self + 84 + 16 * to;
                const uint32_t n = r32(f + 4);
                if (n && from != to && r32(t + 4) < 200) {
                    const Addr slot = r32(f) + 4 * rnd(n), entry = r32(slot);
                    if (entry) { w32(slot, 0); w32(entry + 8, r32(t + 4)); w32(r32(t) + 4 * r32(t + 4), entry); w32(t + 4, r32(t + 4) + 1); }
                }
            }
        }
    }
    printf("%d in the lists, %d moves, %d births, %d phases, %d sounds moved, %d emitters gone, %d effects new\n", kept, s_moves, s_births, s_phases, s_sounds, s_gone, s_new);
    return finish("effects_step");
}
