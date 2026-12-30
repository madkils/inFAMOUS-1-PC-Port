/* The step of scene nodes and objects next to the translated one: random trees of nodes, some with a body, a skeleton, surfaces and
 * something that follows them; the same memory has to come out, and the same calls in the same order. */
// pc: scene_nodes.cpp object_updates.cpp light_records.cpp pose_rate.cpp ../spu/kept_boxes.c
// translated: 00354F20 00280E28 003546A0 00354D88 00280FB0 00353868 00286658 00028160 00470238 003566D8 00355B10 00351AA8 00355D00 00356820
// translated: 00355420 003559D0 00202D00 002028A0 00202D98 00202E98 003855F8 0037EEE0 0016DDD8 00024018 00355280 00355188 00353A80 003582E0 00355300 003810D0
// translated: 0031F6B8 0031BBC8 00280440 000C1620 00166660 00166708 00389BB0 00387790
// translated: 00351000 00351360 00354418 00280DC8 003530A0 00351928 003524A8 003553C0 00350DD8 00353A00 00353610 00354780
// translated: 00114250 0037F258 00380850 00384448 003814A0 0037EFA8 003846B0 00397D78 003978B0 003978C8 00397D90
// translated: 0037F0A8 00380858 00381CB8 00381EA8 00443FE8 00445128 00445400 00445718 00445788 00445FB0 004460A8 004460E4 004460E8 00446128 00447070 0044B9B8 0044BB98 00457090
#include "translated_harness.h"
#include "ps3emu/pc_city_inf1.h"

using namespace harness;
/* what the files under test want from elsewhere */
extern "C" const pc_city_host* pc_city_host_table(void) { static pc_city_host none; return &none; }
namespace game { bool job_is_done(ppu_context* c) { func_004015D8(c); return true; } bool g_restsWhole; bool frame_time_may_rest(uint32_t) { return true; } }

enum { kNodes = 14, kJoints = 4 };
static Addr s_plain, s_object, s_follows, s_strange, s_body, s_strangeBody, s_follower;
static Addr s_node[kNodes], s_codes;
enum : uint32_t { kStub = 0x00010000 };                          /* + 0x1000 * kind + slot: methods that are not under test */

static bool s_isDrawn;
static uint64_t answer(ppu_context* c, uint32_t address, int number)
{
    if (address == 0x002DA3C0) { wf((uint32_t)c->gpr[3] + 0x2F0, (float)c->fpr[1]); return 0; }      /* (a lamp's brightness: compared as memory) */
    if (address - kStub < 0x8000 && (address & 0xFFF) == 0x104) return s_isDrawn;
    const uint32_t h = (address * 2654435761u ^ (uint32_t)number * 40503u) >> 5;
    const uint32_t slot = address & 0xFFF;
    if (address - kStub < 0x8000) {
        if (slot == 0x40 || slot == 0x50 || slot == 0x10) {      /* a matrix */
            const Addr out = (uint32_t)c->gpr[3];
            for (int k = 0; k < 16; k++) wf(out + 4 * k, (k & 3) == 3 ? k == 15 : (float)((int)(h >> k & 15) - 7) * 0.13f);
            return out;
        }
        if (slot == 0x70) return h & 1 ? s_node[h % kNodes] + 160 : 0;
        return h & 1;
    }
    return 0;
}
static bool unread(uint32_t address, int argument)
{
    if (address - kStub < 0x8000) {
        const uint32_t slot = address & 0xFFF;
        if (slot == 0x40 || slot == 0x50 || slot == 0x10) return argument == 0 || (slot != 0x50 && argument > 1);
        if (slot == 0x80 || slot == 0x84 || slot == 0x78) return argument > 1;
        return argument > 0;
    }
    return argument > 0;
}
static Addr method(uint32_t code) { static Addr at; if (!code) { at = s_codes; return 0; } at += 8; w32(at, code); w32(at + 4, 0x0078BFC0); return at; }
static Addr table(uint32_t kind, uint32_t slots, std::initializer_list<uint32_t> own)
{
    const Addr t = room(slots);
    for (uint32_t k = 0; k < slots; k += 4) w32(t + k, method(kStub + 0x1000 * kind + k));
    for (const uint32_t* p = own.begin(); p != own.end(); p += 2) w32(t + p[0], method(p[1]));
    return t;
}
static void matrix(Addr a, float place, float scale)
{
    float q[4], n = 0;
    for (float& v : q) { v = rndf(-1, 1); n += v * v; }
    n = 1 / __builtin_sqrtf(n + 1e-6f);
    for (float& v : q) v *= n;
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    w3(a, (1 - 2 * (y * y + z * z)) * scale, 2 * (x * y + z * w) * scale, 2 * (x * z - y * w) * scale);
    w3(a + 16, 2 * (x * y - z * w) * scale, (1 - 2 * (x * x + z * z)) * scale, 2 * (y * z + x * w) * scale);
    w3(a + 32, 2 * (x * z + y * w) * scale, 2 * (y * z - x * w) * scale, (1 - 2 * (x * x + y * y)) * scale);
    w3(a + 48, rndf(-place, place), rndf(-place, place), rndf(-place, place), 1);
}
static void rotation(Addr a)
{
    float q[4], n = 0;
    for (float& v : q) { v = rndf(-1, 1); n += v * v; }
    n = 1 / __builtin_sqrtf(n + 1e-6f);
    w3(a, q[0] * n, q[1] * n, q[2] * n, q[3] * n);
}
static bool s_endsInZero;
static void build()
{
    s_endsInZero = rnd(2);
    clearArena();
    s_codes = room(8 * 4096);
    method(0);
    static const uint32_t classes[4] = {0x003978B0, 0x003978C8, 0x00397D78, 0x00397D90};
    static const uint32_t infos[4] = {0x00750104, 0, 0x00750F5C, 0x00750FA4};
    s_plain = table(0, 0x110, {8, classes[0], 0x40, 0x3559D0, 0x50, 0x355B10, 0x70, 0x354780, 0x78, 0x354418, 0x88, 0x353868, 0x8C, 0x3546A0, 0x90, 0x355420});
    s_object = table(1, 0x110, {8, classes[2], 0x40, 0x3559D0, 0x50, 0x286658, 0x70, 0x354780, 0x78, 0x280DC8, 0x88, 0x280FB0, 0x8C, 0x280E28, 0x90, 0x355420});
    s_follows = table(2, 0x110, {8, classes[3], 0x40, 0x3559D0, 0x50, 0x3566D8, 0x70, 0x354780, 0x78, 0x354418, 0x88, 0x353868, 0x8C, 0x3546A0, 0x90, 0x355420});
    s_strange = table(3, 0x110, {8, classes[2], 0x78, 0x354418, 0x88, 0x280FB0, 0x8C, 0x280E28, 0x90, 0x355420});
    s_body = table(4, 0x20, {8, 0x351360, 0xC, 0x351000, 0x10, 0x351AA8});
    s_strangeBody = table(5, 0x20, {});
    w32(infos[0] + 4, 3 + rnd(3)); w32(infos[2] + 4, 20); w32(infos[3] + 4, rnd(120));

    for (int k = 0; k < kNodes; k++) s_node[k] = room(768);
    for (int k = 0; k < kNodes; k++) {
        const Addr n = s_node[k], pivot = room(0x200), joints = room(64 * (kJoints + 1));
        const uint32_t kind = rnd(10);
        const Addr t = kind < 3 ? s_plain : kind < 7 ? s_object : kind < 9 ? s_follows : s_strange;
        w32(n, t);
        w32(n + 0x14, pivot);
        const int parent = k ? (int)rnd(k + 2) - 2 : -1;
        if (parent >= 0) w32(n + 0x1C, s_node[parent]);
        w8(n + 0x58, rnd(8) == 0);
        w32(n + 0x60, rnd(2) ? 0xFFFFFFFFu : rnd(kJoints));
        w8(n + 0x64, rnd(5) != 0);
        const float scale = rnd(3) ? 1.0f : rndf(0.5f, 2);
        w3(n + 0x70, scale, scale, rnd(4) ? scale : rndf(0.5f, 2));
        rotation(n + 0x80);
        w3(n + 0x90, rndf(-9, 9), rndf(-9, 9), rndf(-9, 9));
        w32(n + 0xA4, 0xFFFFFFFFu);
        w32(n + 0xA8, rnd(3) - 1);
        matrix(n + 0xB0, 300, 1);
        w32(n + 0xF0, rnd(1000));
        w32(n + 0xF8, joints);
        for (int j = 0; j <= kJoints; j++) matrix(joints + 64 * j, 300, rnd(3) ? 1.0f : rndf(0.5f, 2));
        w3(pivot + 0x70, rndf(-1, 1), rndf(-1, 1), rndf(-1, 1), rnd(2) ? 0 : 7.0f);
        w3(pivot + 0x80, rndf(-3, 3), rndf(-3, 3), rndf(-3, 3), rnd(2) ? 0 : 7.0f);
        if (rnd(2)) {
            const Addr b = room(128);
            w32(n + 0xF4, b);
            w32(b, rnd(8) ? s_body : s_strangeBody);
            w32(b + 4, n);
            w8(b + 8, rnd(6) == 0);
            const float speed = rnd(3) == 0 ? 0 : rnd(2) ? 5.0f : 0.01f, spin = rnd(3) == 0 ? 0 : rnd(2) ? 2.0f : 1e-5f;
            w3(b + 0x10, rndf(-speed, speed), rndf(-speed, speed), rndf(-speed, speed));
            w3(b + 0x20, rndf(-spin, spin), rndf(-spin, spin), rndf(-spin, spin));
            w3(b + 0x30, 1, 2, 3); w3(b + 0x40, 0.1f, 0.2f, 0.3f); w3(b + 0x50, 4, 5, 6); rotation(b + 0x60);
        }
        w32(n + 0x118, s_endsInZero ? 0 : n + 0x114);            /* (what stands behind the last) */
        w32(n + 0x110, r32(n + 0x118));
        w32(n + 0x150, rnd(4));
        if (rnd(4) == 0) {                                       /* something follows it from outside */
            const Addr f = room(256);
            w32(n + 0x148, f);
            w32(f + 0xA8, rnd(4) ? n : 0);
        }
        const Addr hung = room(256);
        w32(n + 0x11C, hung);
        w8(hung + 0x9B, 1);
        if (rnd(3)) {                                            /* the animation */
            const Addr a = room(0x640), skeleton = room(0x100 + 48 * kJoints);
            w32(n + 0x160, a);
            const Addr cell = room(16);
            w32(cell, skeleton); w32(a + 0x610, rnd(6) ? cell : 0);
            w32(a + 0x618, rnd(5)); w32(a + 0x628, rnd(5)); w32(a + 0x62C, rnd(3));
            w32(skeleton + 0x44, 0x80);
            for (int j = 0; j < kJoints; j++) {
                const Addr m = room(64);
                matrix(m, 2, 1);
                for (int r = 0; r < 3; r++) for (int col = 0; col < 4; col++) wf(skeleton + 0x80 + 48 * j + 16 * r + 4 * col, rf(m + 16 * col + 4 * r));
            }
        }
        if (t == s_object || t == s_strange) {
            w32(n + 0x188, rnd(2));
            const uint32_t now = rnd();
            for (int p = 0; p < 2; p++) {
                const Addr pose = n + 400 + 96 * p, own = room(64 * kJoints);
                matrix(pose, 300, 1);
                w32(pose + 0x40, rnd(6) ? 3 : 0xFFFFFFFFu);
                w32(pose + 0x44, now + (p == (int)r32(n + 0x188) ? (rnd(6) ? 24 + rnd(100) : 0) : 0));
                w32(pose + 0x48, own);
                for (int j = 0; j < kJoints; j++) matrix(own + 64 * j, 300, 1);
            }
            /* without a skeleton no joint of it can be asked */
        }
        const Addr surfaces = room(192 * 3);                     /* +288: {.., the first at +24, how many at +28} */
        if (t == s_object || t == s_strange) {
            if (rnd(2)) w3(n + 288, rndf(-20, 20), rndf(-20, 20), rndf(-20, 20));
            w32(n + 288 + 24, surfaces);
            w32(n + 288 + 28, rnd(4));
            for (int s = 0; s < 3; s++) {
                const Addr at = surfaces + 192 * s, place = room(64), shape = room(128);
                matrix(at, 300, 1); matrix(at + 64, 300, 1);
                w32(at + 0x90, rnd(2) ? room(256) : 0);
                w32(at + 0x9C, place); w32(place + 0x14, n);
                w32(at + 0xA0, shape); w3(shape, rndf(-1, 1), rndf(-1, 1), 0, 2);
                w32(shape + 0x64, rnd(kJoints + 1) - 1 << 22);
                w32(at + 0xA4, rnd(3) ? rnd(1000) : r32(n + 0xF0)); w32(at + 0xA8, rnd(1000));
                w8(at + 0xAC, rnd(5) == 0); w8(at + 0xAD, rnd(3) == 0);
            }
        }
    }
    /* what hangs on what, as a list: {first at +0x110 .. behind the last at +0x118}, the next at +0x20 */
    for (int k = 0; k < kNodes; k++) {
        const Addr p = r32(s_node[k] + 0x1C);
        if (!p) continue;
        w32(s_node[k] + 0x20, r32(p + 0x110));
        w32(p + 0x110, s_node[k]);
    }
}
static ppu_context args(uint32_t a, uint32_t b = 0, uint32_t d = 0) { ppu_context c; cleanContext(&c); c.gpr[3] = a; c.gpr[4] = b; c.gpr[5] = (uint64_t)(int64_t)(int32_t)d; return c; }

/* a joint of an object without a skeleton cannot be asked for: no such node in the game */
static bool sound(Addr n)
{
    for (; n; n = r32(n + 0x1C)) {
        const Addr p = r32(n + 0x1C);
        if (p && (r32(p) == s_object) && r32(n + 0x60) != ~0u && !(r32(p + 0x160) && r32(r32(p + 0x160) + 0x610))) w32(n + 0x60, ~0u);
    }
    return true;
}

/* a light: its place, the place's numbers for the renderer, one of four kinds */
static Addr makeLight(Addr table)
{
    const Addr n = room(0x300), form = room(0x180), hung = room(0x100);
    w32(n, table); w32(n + 0x14, form); w32(n + 0x1E0, hung); w32(n + 0x60, ~0u);
    w8(hung + 0x9B, 1);
    const float scale = rnd(20) == 0 ? 0 : rndf(0.01f, 80);
    w3(n + 0x70, scale, scale, scale);
    rotation(n + 0x80);
    w3(n + 0x90, rndf(-9, 9), rndf(-900, 900), rndf(-9, 9));
    matrix(n + 0xB0, 300, scale);
    for (int k = 0; k < 4; k++) {
        static const uint32_t odd[] = {0, 0x80000000, 0x00000001, 0x38000000, 0x387FFFFF, 0x33000000, 0x477FF000, 0x7F7FFFFF, 0xC7800000};
        if (rnd(4) == 0) w32(n + 0x1D0 + 4 * k, odd[rnd(9)]); else wf(n + 0x1D0 + 4 * k, rndf(-1, 1) * (float)(1 << rnd(17)));
        wf(form + 0x140 + 4 * k, rndf(-1, 1)); wf(form + 0x90 + 4 * k, rndf(0, 9)); wf(form + 0xB0 + 4 * k, rnd(9) ? rndf(0, 1) : 0.5f);
    }
    wf(form + 0xC0, rndf(0, 3)); wf(form + 0x150, rndf(0, 3));
    w32(form + 0xC4, rnd(5));
    for (int k = 0; k < 32; k += 4) w32(hung + 112 + k, rnd());
    return n;
}

int main(int argc, char** argv)
{
    int drawn = 0, moving = 0, told = 0, states[3] = {};                    /* (is there something to compare?) */
    start(argc > 1 ? argv[1] : 0);
    s_answer = answer;
    s_unread = unread;
    s_memory[0].bytes = 0x40000;                                 /* (enough for one tree) */
    s_silent = [](uint32_t a) { const uint32_t slot = a & 0xFFF; return a - kStub < 0x8000 && (slot == 0x40 || slot == 0x50 || (slot == 0x10 && a >= kStub + 0x4000)); };
    s_arguments = 3;
    wf(0x007BC650 + 8, 1.0f / 30);
    watch(0x009151A0, 16);
    for (int round = 0; round < 4000; round++) {
        build();
        if (s_next > kArena + s_memory[0].bytes) abort();
        for (int k = 0; k < kNodes; k++) sound(s_node[k]);
        wf(0x007BC650 + 8, rndf(0.01f, 0.05f));
        for (int k = 0; k < kNodes; k++) {
            const Addr n = s_node[k], t = r32(n), out = room(64);
            if (t == s_object) {
                const bool joints = r32(n + 0x160) && r32(r32(n + 0x160) + 0x610);
                compare("object_get_motion", game::object_get_motion, func_00286658, args(out, n, joints ? rnd(kJoints + 1) - 1 : ~0u), true, false);
                moving += r32(out) != 0;
            } else if (t == s_follows) compare("parent_get_motion", game::parent_get_motion, func_003566D8, args(out, n), true, false);
            else compare("node_get_motion", game::node_get_motion, func_00355B10, args(out, n), true, false);
            switch (rnd(4)) {
            case 0: compare("node_begin", game::node_begin, func_003546A0, args(n), true, false); break;
            case 1: if (t == s_object || t == s_strange) compare("object_begin", game::object_begin, func_00280E28, args(n), true, false); break;
            case 2: compare("node_decide_state", game::node_decide_state, func_00354D88, args(n), false, false); break;
            default: compare("node_step", game::node_step, func_00354F20, args(n), true, false); break;
            }
            told += r32(n + 0x148) && rf(r32(n + 0x148) + 64) != 0;
            for (int i = 0; i < s_logs[1].n && i < 4096; i++)
                if ((s_logs[1].call[i].address & 0xFFF) == 0x80) states[(s_logs[1].call[i].r[1] + 1) % 3]++;
        }
        const Addr view = room(0x300);                           /* drawing: classes 110 .. 117 among what hangs on an object */
        w32(view + 0x284, rnd(4) != 0);
        w32(0x00750FA4 + 4, 110 + rnd(8));
        for (int k = 0; k < kNodes && s_endsInZero; k++) {
            const Addr n = s_node[k], values = room(64), joints = room(64), a = r32(n + 0x160);
            if (!a) continue;
            w8(n + 0x2B8, rnd(2)); w32(0x007D5F80 + 0x10C, rnd(4));
            w32(a + 0x640, values); w32(r32(n + 0x14) + 0x1F0, joints); w32(r32(n + 0x14) + 0x1F4, rnd(6));
            for (int i = 0; i < 8; i++) { wf(values + 4 * i, rndf(0, 1)); w32(joints + 8 * i, rnd(4) - 1); w32(joints + 8 * i + 4, rnd(8)); }
            s_isDrawn = rnd(8) != 0;
            compare("object_draw", game::object_draw, func_0031F6B8, args(n, view), false, false);
            drawn += s_logs[1].n > 2;
        }
        const Addr lights = table(6, 0x100, {8, 0x003978B0, 0x40, 0x3559D0, 0x50, 0x355B10, 0x60, 0xC1620, 0x70, 0x354780, 0x8C, 0x3546A0, 0x90, 0x355420});
        for (int k = 0; k < 4; k++) {
            const Addr light = makeLight(lights);
            compare("light_write_record", game::light_write_record, func_000C1620, args(light, r32(light + 0x1E0) + 112), false, false);
            compare("light_step", game::light_step, func_00166708, args(light), true, false);
        }
        for (int k = 0; k < kNodes; k++)
            if (r32(s_node[k]) == s_object && r32(s_node[k] + 0x1C) == 0) compare("object_follow", game::object_follow, func_00280FB0, args(s_node[k]), false, false);
    }
    printf("lamps drawn %d, objects that move %d, motions told %d, states -1 %d, 0 %d, 1 %d\n", drawn, moving, told, states[0], states[1], states[2]);
    return finish("nodes");
}
