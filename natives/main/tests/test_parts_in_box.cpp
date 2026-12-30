/* The parts of breakable things that a box touches, next to the translated search: random things with random bones and parts, boxes near
 * them and far off, with and without movement. */
// pc: parts_in_box.cpp
// translated: 001C5E30 00385700 00381B88
#include "translated_harness.h"

using namespace harness;

static Addr s_hits, s_velocity[64], s_thing[64];
static int s_things, s_moved;
static uint64_t answer(ppu_context* c, uint32_t address, int)
{
    if (address == 0x00361A30) return s_hits;
    if (address == 0x00355280) {                                 /* how fast a thing moves */
        for (int k = 0; k < s_things; k++) if (s_thing[k] == (uint32_t)c->gpr[3]) memcpy(&c->vr[2], vm_base + s_velocity[k], 16);
        s_moved++;
        return 0;
    }
    return 0;
}
static bool silent(uint32_t address) { return address == 0x00355280; }      /* (the PC version asks only when it matters) */

static void matrix(Addr at, float spread, float scale)
{
    float q[4], len = 0;
    for (int k = 0; k < 4; k++) { q[k] = rndf(-1, 1); len += q[k] * q[k]; }
    len = 1 / __builtin_sqrtf(len + 1e-9f);
    const float x = q[0] * len, y = q[1] * len, z = q[2] * len, w = q[3] * len;
    w3(at, scale * (1 - 2 * (y * y + z * z)), scale * 2 * (x * y + z * w), scale * 2 * (x * z - y * w));
    w3(at + 16, scale * 2 * (x * y - z * w), scale * (1 - 2 * (x * x + z * z)), scale * 2 * (y * z + x * w));
    w3(at + 32, scale * 2 * (x * z + y * w), scale * 2 * (y * z - x * w), scale * (1 - 2 * (x * x + y * y)));
    w3(at + 48, rndf(-spread, spread), rndf(-spread, spread), rndf(-spread, spread), 1);
}
static void box(Addr at, float spread, float size)
{
    for (int k = 0; k < 3; k++) { const float m = rndf(-spread, spread), h = rndf(0, size); wf(at + 4 * k, m - h); wf(at + 12 + 4 * k, m + h); }
}

int main(int argc, char** argv)
{
    start(argc > 1 ? argv[1] : 0);
    s_answer = answer;
    s_silent = silent;
    s_memory[0].bytes = 0x80000;
    const Addr scratch = 0x00925944;
    uint64_t ticks[2] = {0, 0};
    int hits = 0, none = 0, most = 0, waiting = 0;
    for (int round = 0; round < 600; round++) {
        clearArena();
        const Addr table = room(16), code = room(16), head = room(16), out = room(16), query = room(32);
        w32(scratch, table); w32(table, code); w32(code, 0x00361A30); w32(code + 4, 0x0078BFC0);
        s_hits = room(256 * 12);
        s_things = 1 + rnd(40);
        const float spread = round % 3 == 0 ? 10.0f : round % 3 == 1 ? 60.0f : 300.0f;
        Addr last = head;
        for (int k = 0; k < s_things; k++) {
            const Addr record = room(32), thing = s_thing[k] = room(0x160), shape = room(32);
            const int bones = 1 + rnd(4), groups = rnd(12) ? 1 + rnd(4) : 0;
            s_velocity[k] = room(16);
            w3(s_velocity[k], rndf(-20, 20), rndf(-20, 20), rndf(-20, 20), rndf(-9, 9));
            w32(last, record); last = record + 0x14;
            w32(record, thing); w32(record + 4, shape); w8(record + 8, rnd(8) != 0);
            w32(thing + 0x150, rnd(4)); w32(thing + 0xA8, rnd(3) ? ~0u : rnd(9));
            const Addr matrices = room(64 * (bones + 1));
            w32(thing + 0xF8, matrices);
            for (int b = 0; b <= bones; b++) matrix(matrices + 64 * b, spread, rnd(4) ? 1.0f : rndf(0.3f, 3.0f));
            const Addr group = room(32 * (groups + 1));
            int parts = 0;
            for (int g = 0; g < groups; g++) {
                parts += rnd(6);
                w32(group + 32 * g, rnd(3) ? 0 : (uint32_t)(rnd(bones + 1) - 1)); w32(group + 32 * g + 4, parts);
                box(group + 32 * g + 8, 3, 8);
            }
            const Addr part = room(40 * (parts + 1)), gone = room(parts + 16);
            for (int p = 0; p < parts; p++) { box(part + 40 * p + 16, 6, 3); w8(gone + p, rnd(4) == 0); }
            w32(shape, part); w32(shape + 16, group); w32(shape + 20, groups);
            w32(record + 16, gone);
        }
        w32(out + 8, 5);
        for (int q = 0; q < 20; q++) {
            const int near = rnd(s_things);
            const Addr at = r32(s_thing[near] + 0xF8) + 48;
            const float size = rnd(4) ? rndf(0, 4) : rndf(0, spread);
            float lo[3], hi[3];
            for (int k = 0; k < 3; k++) { const float m = rnd(5) ? rf(at + 4 * k) + rndf(-6, 6) : rndf(-spread, spread); lo[k] = m - size; hi[k] = m + size; }
            w3(query, lo[0], lo[1], lo[2], rndf(-9, 9)); w3(query + 16, hi[0], hi[1], hi[2], rndf(-9, 9));
            ppu_context c;
            cleanContext(&c);
            c.gpr[3] = head; c.gpr[4] = query; c.gpr[7] = out;
            const float t = rnd(3) ? 0.0f : rndf(-0.5f, 0.5f);
            game::setVec(&c, 2, _mm_set1_ps(t));
            const int asked = s_moved;
            w32(out, 0); w32(out + 4, 0);
            compare("parts_in_box", game::parts_in_box, func_001C5E30, c, false, false);
            const int n = (int)r32(out + 4);
            hits += n; none += !n; most = n > most ? n : most; waiting += t == 0.0f && s_moved > asked;

            /* the check in the game: only noted */
            game::Rehearsal noted;
            noted.asked = 0;
            game::g_rehearsal = &noted;
            ppu_context d = c;
            game::parts_in_box(&d);
            game::g_rehearsal = 0;
            bool same = noted.asked == n;
            for (int k = 0; same && k < n; k++) same = noted.ask[k].surface == r32(s_hits + 12 * k + 8);
            if (!same) { s_failed++; fprintf(stderr, "noted %d, found %d\n", noted.asked, n); }

            for (int k = 0; k < 2; k++) {
                d = c;
                w32(out + 4, 0);
                const uint64_t t0 = __builtin_ia32_rdtsc();
                k ? func_001C5E30(&d) : (void)game::parts_in_box(&d);
                ticks[k] += __builtin_ia32_rdtsc() - t0;
            }
        }
    }
    printf("%d parts, at most %d at once, %d questions without any; ticks: game %llu, pc %llu\n", hits, most, none, (unsigned long long)ticks[1] / s_run, (unsigned long long)ticks[0] / s_run);
    return finish("parts_in_box");
}
