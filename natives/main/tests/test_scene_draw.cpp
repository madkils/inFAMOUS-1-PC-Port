/* The scene's draw next to the translated one: random views, lists with gaps, effects with emitters of every class and other things; the calls that go
 * out have to be the same ones in the same order. */
// pc: scene_draw.cpp
// translated: 0024B2B0 002501B8 000B8D70 0021A610 004ACF10 00221F90 00227FE0 00238D68 0022AFD0 00230C08 004A9D18 0021A4E0 0025B7D8 0025B8B8 003AA448 0044B4B8
#include "translated_harness.h"

using namespace harness;

enum : uint32_t { kThing = 0x00F00000, kAdd = 0x00F00100, kOther = 0x00F00200 };
static const Addr kScene = 0x00909600;
static Addr s_new;
static uint32_t s_salt;
static int s_adds, s_asked, s_begun, s_films;
static uint32_t mix(uint32_t a) { a ^= s_salt; a *= 0x9E3779B1u; a ^= a >> 15; a *= 0x85EBCA77u; return a ^ a >> 13; }
static uint64_t answer(ppu_context* c, uint32_t address, int)
{
    const Addr a = (uint32_t)c->gpr[3];
    switch (address) {
    case 0x00184518: s_films += s_salt % 16 == 0; return s_salt % 16 == 0 ? 0x101 : 0x100;
    case kAdd: s_adds++; return 0;
    case kThing: {
        s_asked++;
        if (mix(a) % 23 == 0) {                                  /* begins something new */
            const uint32_t left = r32(s_new);
            if (left) {
                const Addr thing = r32(s_new + 4 * left), list = kScene + 0x10000 - 18472;
                w32(s_new, left - 1);
                w32(thing + 4, r32(list + 4)); w32(r32(list) + 4 * r32(list + 4), thing); w32(list + 4, r32(list + 4) + 1);
                s_begun++;
            }
        }
        return 0;
    }
    case 0x002D21C8: return mix(a) & 0x80;
    case 0x000B78D0: if (mix(1) & 1) w8(kScene + 0x10000 - 0x4948, 1); return 0;
    default: return 0;
    }
}
static bool unread(uint32_t address, int argument)
{
    if (address == kAdd) return false;
    if (address == kThing || address == kOther || address == 0x00252538 || address == 0x000B2468 || address == 0x000FF458) return argument > 1;
    if (address == 0x002505A0) return argument > 2 || !argument;     /* (the scene is always the same one) */
    if (address == 0x002A49A0) return argument > 3;
    return argument > 0;
}
static Addr descriptor(uint32_t code) { const Addr d = room(16); w32(d, code); w32(d + 4, 0x0078BFC0); return d; }
static void text(Addr a, const char* s, bool capitals) { do w8(a++, (uint8_t)(capitals && *s >= 'a' && *s <= 'z' && rnd(2) ? *s - 32 : *s)); while (*s++); }
static const char* const kNames[] = {"draw_to_light_buffer", "draw_to_particle_buffer", "draw_to_bloom_buffer", "copy_light_to_bloom_buffer", "draw_to_distort_buffer",
    "draw_to_light_buffer_clamped_add", "draw_to_light_buffer_premultiplied_alpha", "draw_to_particle_buffer_premultiplied_alp", "draw_to_light_buffe", "", "draw_to_light_buffer1", "draw_to_particle_buffer@", "`draw", "{x[", "\xC4\xE4 draw"};
static Addr s_models[12];
static Addr material() { const Addr m = room(0x40); w32(m + 0x14, s_models[rnd(12)]); return m; }

int main(int argc, char** argv)
{
    start(argc > 1 ? argv[1] : 0);
    s_answer = answer; s_unread = unread; s_arguments = 6;
    s_memory[0].bytes = 0x80000;
    watch(0x00914C80, 0x180); watch(0x008FA700, 0x200); watch(0x008E9730, 16);
    static const uint32_t classes[] = {0x00221F90, 0x00227FE0, 0x0022AFD0, 0x00230C08, 0x00238D68, 0x004A9D18, kOther};
    int things = 0;
    uint64_t ticks[2] = {0, 0};
    for (int round = 0; round < 400; round++) {
        clearArena();
        Addr emitterTables[7];
        for (int k = 0; k < 7; k++) { emitterTables[k] = room(0x40); w32(emitterTables[k] + 0x28, descriptor(classes[k])); }
        const Addr effectTable = room(16), thingTable = room(16), viewTable = room(0x60);
        w32(effectTable + 8, descriptor(0x004ACF10)); w32(thingTable + 8, descriptor(kThing)); w32(viewTable + 0x54, descriptor(kAdd));
        for (Addr& m : s_models) {
            const int n = 1 + rnd(5);
            m = room(0xA0);
            const Addr surfaces = room(4 * n);
            w32(m + 0x88, surfaces); w32(m + 0x8C, n);
            for (int k = 0; k < n; k++) {
                const Addr s = room(0x20), file = room(0x100);
                w32(surfaces + 4 * k, s); w32(s + 0x10, file); w32(file + 4, 16 + rnd(60));
                text(file + r32(file + 4), kNames[rnd(sizeof kNames / sizeof *kNames)], rnd(2) == 0);
            }
        }
        const Addr pieces = room(0x100), choice = room(0x100), shown = room(4 * 8);      /* the surfaces of an emitter's pieces, by detail and use */
        w32(pieces + 0x78, choice); w32(pieces + 0x88, shown);
        for (int k = 0; k < 0x100; k++) w8(choice + k, rnd(3) ? rnd(8) : 255);
        for (int k = 0; k < 8; k++) w32(shown + 4 * k, rnd(5) ? 0x1000 + k : 0);
        const auto makeThing = [&]() -> Addr {
            const Addr e = room(0x180);
            w32(e + 0x100, rnd(4) ? effectTable : thingTable);
            Addr before = e + 0x170;
            for (int k = rnd(5); k > 0; k--) {
                const Addr m = room(0x80), form = room(0x210);
                w32(before, m); before = m + 0x68;
                w32(m, emitterTables[rnd(7)]); w32(m + 0x14, form);
                w32(form + 0xEC, rnd(5)); w32(form + 0xF0, rnd(3)); w32(form + 0x118, rnd(2));
                w32(form + 0x130, material()); w32(form + 0x18C, material()); w32(form + 0x200, material());
                if (rnd(3)) { const Addr piece = room(16), model = room(0x40); w32(form + 0x178, piece); w32(piece + 8, model); w32(model + 0x14, pieces); w32(model + 0x18, rnd(9)); }
            }
            return e + 0x100;
        };
        Addr view = 0;
        for (int k = 1 + rnd(4); k > 0; k--) {
            const Addr v = room(0x8C0);
            for (int i = 0; i < 16; i++) wf(v + 304 + 4 * i, rndf(-9, 9));
            w32(v, viewTable); w32(v + 0x284, rnd(3) ? 1 : rnd(8)); w32(v + 0x2E4, view); w32(v + 0x8B8, rnd());
            view = v;
        }
        w32(0x00914DBC, view);
        Addr shadow = 0;
        for (Addr v = view; v; v = r32(v + 0x2E4)) if (rnd(2)) { w32(v + 0x2EC, shadow); shadow = v; }
        w32(0x00914DC4, shadow);
        const Addr sky = room(0x100);
        w32(0x007CD4B0 + 0x1A50, sky);
        for (int l = 0; l < 2; l++) {
            const Addr list = kScene + 0x10000 - (l ? 18472 : 18452), data = room(4 * 256);
            const int n = rnd(round % 4 ? 20 : 90);
            for (int k = 0; k < n; k++) if (rnd(4)) { const Addr t = makeThing(); w32(data + 4 * k, t); w32(t + 4, k); }
            w32(list, data); w32(list + 4, n);
        }
        s_new = room(4 * 24);
        w32(s_new, 20);
        for (int k = 1; k <= 20; k++) w32(s_new + 4 * k, makeThing());
        if (s_next > kArena + s_memory[0].bytes) abort();
        for (int frame = 0; frame < 10; frame++) {
            s_salt = rnd();
            wf(0x00905D60 + 12, rnd(12) ? rndf(0, 0.99f) : rndf(0.995f, 1.005f));
            ppu_context c;
            cleanContext(&c);
            c.gpr[3] = kScene;
            compare("scene_draw", game::scene_draw, func_0024B2B0, c, false, false);
            s_salt = 1;
            for (int k = 0; k < 2; k++) {
                ppu_context d = c;
                const uint64_t t0 = __builtin_ia32_rdtsc();
                k ? func_0024B2B0(&d) : (void)game::scene_draw(&d);
                ticks[k] += __builtin_ia32_rdtsc() - t0;
            }
            for (int l = 0; l < 2; l++) {
                const Addr list = kScene + 0x10000 - (l ? 18472 : 18452);
                const int n = r32(list + 4);
                things += n;
                for (int k = 0; k < n; k++) if (rnd(6) == 0) w32(r32(list) + 4 * k, 0);
            }
            cleanContext(&c);
            c.gpr[3] = s_models[rnd(12)]; c.gpr[4] = 0x005B0420 + 0x28 * rnd(2);
            compare("surface_by_name", game::surface_by_name, func_0025B7D8, c, true, false);
        }
    }
    printf("%d things, %d asked, %d surfaces added, %d begun meanwhile, %d films; ticks: game %llu, pc %llu\n", things, s_asked, s_adds, s_begun, s_films, (unsigned long long)ticks[1] / 4000, (unsigned long long)ticks[0] / 4000);
    return finish("scene_draw");
}
