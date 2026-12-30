/* The trees of planes a view hides things with, next to the translated ones: things of random shape are put in one after the other,
 * free in space and on a grid (where walls lie in one plane and corners on each other's planes), until the tree is full. */
// pc: occluders.cpp
// translated: 00194238 00338380 003381E8 00337B48 00336CC8 00336B78 00336A18 00336F10 003374B0 004CC3F0 0049BC78 0037B6C8 00193EC0 00045668 00045A20 000451A8 00046758 000465C0 00045F90 00045368 00045238 00471AD0
// translated: 00252D78 00252AC0 002524D0 0033B8A0 004B72B0 004B6068 0044A5A8 00449FC0 00449D60 00449A38 00449898 00449EC0 00449B88 004B5410 0016DDD8 00385700 00337030 004CC430 004CC5F8
// translated: 004B59E0 000455B0 00383218 00381C80 00193D20 00389A30 00477340 004B5E00 0046DD88 004B56E0 004B55C0 00387D78
#include <math.h>
#include "translated_harness.h"

using namespace harness;
using namespace game;

static uint32_t s_scratch;
static uint64_t answer(ppu_context* c, uint32_t address, int)
{
    uint32_t bytes = 0;
    switch (address) {
    case 0x00362588: case 0x00362820: return 0;
    case 0x00362530: bytes = (uint32_t)c->gpr[3]; break;
    case 0x00010000: bytes = r32((uint32_t)c->gpr[4]); break;
    case 0x003622B8: bytes = r32((uint32_t)c->gpr[3]); break;
    case 0x00361FD8: return 0;
    default: fprintf(stderr, "called: %08X\n", address); exit(3);
    }
    const uint32_t a = (s_scratch + 15) & ~15u;
    s_scratch = a + bytes;
    if (s_scratch > kStack + 0xE0000) { fprintf(stderr, "scratch\n"); exit(3); }
    return a;
}

static Addr s_view, s_tree, s_planes, s_owner, s_record, s_shape, s_pose;
static uint32_t s_most;
/* a prism with n sides (4: a box): corners below, corners above; its matrix; its record */
static void shapeAt(float x, float y, float z, float r, float h, int n, float turn, bool scaled)
{
    const Addr matrix = r32(s_pose + 0xF8) + 64 * 3, corners = room(16 * 2 * (uint32_t)n), faces = room(32 * (uint32_t)(n + 2)), sides = room(8 * 6 * (uint32_t)n);
    const float s = scaled ? rndf(0.5f, 2) : 1, cs = turn != 0 ? cosf(turn) : 1, sn = turn != 0 ? sinf(turn) : 0;
    w3(matrix, cs * s, sn * s, 0); w3(matrix + 16, -sn * s, cs * s, 0); w3(matrix + 32, 0, 0, s); w3(matrix + 48, x, y, z, 1);
    for (int i = 0; i < n; i++) {
        const float a = 6.2831853f * ((float)i + 0.5f) / (float)n, k = n == 4 ? 1.41421356f : 1;
        float px = r * k * cosf(a) / s, py = r * k * sinf(a) / s;
        if (n == 4) { px = (i == 0 || i == 3 ? r : -r) / s; py = (i < 2 ? r : -r) / s; }
        w3(corners + 16 * (uint32_t)i, px, py, 0, 1);
        w3(corners + 16 * (uint32_t)(i + n), px, py, h / s, 1);
    }
    w32(s_record + 0x20, 2);
    w32(s_record + 0x24, corners); w32(s_record + 0x28, 2 * (uint32_t)n);
    w32(s_record + 0x34, faces); w32(s_record + 0x38, (uint32_t)n + 2);
    Addr at = sides;
    const auto face = [&](int f, int count, const int* corner, const int* next) {
        float p[3][3];
        for (int k = 0; k < 3; k++) for (int j = 0; j < 3; j++) p[k][j] = rf(corners + 16 * (uint32_t)corner[k] + 4 * (uint32_t)j);
        const float u[3] = {p[1][0] - p[0][0], p[1][1] - p[0][1], p[1][2] - p[0][2]}, v[3] = {p[2][0] - p[0][0], p[2][1] - p[0][1], p[2][2] - p[0][2]};
        float m[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
        const float l = sqrtf(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
        for (float& e : m) e /= l;
        const Addr a = faces + 32 * (uint32_t)f;
        w3(a, m[0], m[1], m[2], m[0] * p[0][0] + m[1] * p[0][1] + m[2] * p[0][2]);
        w32(a + 16, (uint32_t)count); w32(a + 20, at);
        for (int k = 0; k < count; k++, at += 8) { w32(at, (uint32_t)corner[k]); w32(at + 4, (uint32_t)next[k]); }
    };
    int c[16], e[16];
    for (int i = 0; i < n; i++) {                                /* side i: between the corners i and i + 1 */
        const int j = (i + 1) % n;
        c[0] = i; c[1] = j; c[2] = j + n; c[3] = i + n;
        e[0] = n; e[1] = j; e[2] = n + 1; e[3] = (i + n - 1) % n;
        face(i, 4, c, e);
    }
    for (int i = 0; i < n; i++) { c[i] = n - 1 - i; e[i] = (n - 2 - i + n) % n; }
    face(n, n, c, e);
    for (int i = 0; i < n; i++) { c[i] = n + i; e[i] = i; }
    face(n + 1, n, c, e);
}

static bool garbage(Addr at, uint32_t, uint32_t) { return r8(s_tree + 8) && at >= s_planes + 32 * r32(s_tree + 0x10) && at < s_planes + 32 * 1100; }

/* ---- a whole pass: scenes with streams of commands ---- */
static float s_eye[3];
static int s_kinds[16];
static Addr s_owners[64];
static int s_ownerCount;
static void put8(Addr a, int v) { w8(a, (uint8_t)v); }
/* a box around a place, in 8 bytes */
static void packedBox(Addr a, float x, float y, float z, float r)
{
    int shift = 0;
    const float most = fmaxf(fmaxf(fabsf(x), fabsf(y)), fmaxf(fabsf(z), r));
    while (most > 120.0f * (float)(1 << shift)) shift++;
    const float s = (float)(1 << shift);
    put8(a, shift); put8(a + 1, (int)(x / s)); put8(a + 2, (int)(y / s)); put8(a + 3, (int)(z / s));
    put8(a + 4, shift); put8(a + 5, (int)(r / s) + 1); put8(a + 6, (int)(r / s) + 1); put8(a + 7, (int)(r / s) + 1);
}
struct Stream { Addr at; uint32_t bytes; };
static Stream stream(int depth, bool owned)
{
    const int n = 1 + (int)rnd(5);
    const Addr begin = room(80 * (uint32_t)n * 2 + 400, 16);     /* (the streams it leads to stand elsewhere) */
    Addr at = begin;
    for (int k = 0; k < n; k++) {
        static const uint8_t kMost[] = {0, 1, 1, 2, 2, 3, 4, 5, 5, 6, 10, 10, 11, 11, 12, 13, 13, 14, 9, 9, 9, 9};
        int kind = kMost[rnd(sizeof kMost)];
        if (kind == 9 && !owned) kind = 11;
        if (depth == 0 && kind != 9 && kind != 0 && kind != 3 && kind != 1) kind = owned ? 9 : 0;
        s_kinds[kind]++;
        const float x = s_eye[0] + rndf(-150, 150), y = s_eye[1] + rndf(-150, 150), z = s_eye[2] + rndf(-30, 30), r = rndf(1, 120);
        const auto lead = [&](Addr to, uint32_t bytes, bool own, bool sometimes = true) {
            const Stream s = sometimes && rnd(8) == 0 ? Stream{begin, 0} : stream(depth - 1, own);
            w32(to, s.at); w16(bytes, (uint16_t)s.bytes);
        };
        const auto shorts = [&](Addr a) { w16(a, (uint16_t)(int16_t)(x / 4)); w16(a + 2, (uint16_t)(int16_t)(y / 4)); w16(a + 4, (uint16_t)(int16_t)(z / 4)); };
        put8(at, kind); put8(at + 1, (int)rnd(9));
        switch (kind) {
        case 0: w16(at + 2, 8); at += 8; break;
        case 1: packedBox(at + 4, x, y, z, r); w16(at + 2, owned ? 8 : 0); at += 12; if (owned) { put8(at, 9); w32(at + 4, 1); at += 8; } break;
        case 2: packedBox(at + 4, x, y, z, r); lead(at + 12, at + 2, owned); at += 16; break;
        case 3: shorts(at + 2); w16(at + 8, owned ? 8 : 0); at += 12; if (owned) { put8(at, 9); w32(at + 4, 1); at += 8; } break;
        case 4: shorts(at + 2); lead(at + 12, at + 8, owned); at += 16; break;
        case 5: case 6: shorts(at + 2); lead(at + 12, at + 8, owned); lead(at + 16, at + 20, owned); put8(at + 0x16, (int)rnd(128)); at += 24; break;
        case 9: w32(at + 4, 1); at += 8; break;
        case 10: {
            float p[3] = {rndf(-1, 1), rndf(-1, 1), rndf(-1, 1)};
            w3(at + 8, p[0], p[1], p[2], p[0] * x + p[1] * y + p[2] * z);
            lead(at + 4, at + 2, owned); at += 24; break;
        }
        case 11: {
            const Stream s = stream(depth > 0 ? depth - 1 : 0, true);
            w32(at + 4, s.at); w32(at + 8, rnd(10) ? s.bytes : 0); w32(at + 12, s_owners[rnd((uint32_t)s_ownerCount)]);
            const float a = rnd(3) ? 0 : rndf(-0.5f, 0.5f), m[12] = {cosf(a), sinf(a), 0, -sinf(a), cosf(a), 0, 0, 0, 1, rndf(-5, 5), rndf(-5, 5), rndf(-5, 5)};
            for (int i = 0; i < 12; i++) wf(at + 24 + 4 * (uint32_t)i, m[i]);
            at += 72; break;
        }
        case 12: w3(at + 8, x, y, z); lead(at + 4, at + 2, owned); at += 20; break;
        default: w3(at + 8, x, y, z); lead(at + 4, at + 2, owned); lead(at + 20, at + 24, owned); put8(at + 0x1A, (int)rnd(128)); at += 28; break;
        }
    }
    return Stream{begin, at - begin};
}
static void thingAt(float far)
{
    s_owner = room(16); s_shape = room(0x80); s_pose = room(0x100); s_record = room(64 * 4);
    w32(s_owner, s_shape); w32(s_owner + 4, s_pose); w32(s_shape + 0x58, s_record); w32(s_pose + 0xF8, room(64 * 8));
    s_record += 64;
    const float a = rndf(0, 6.28f), d = rndf(3, far), r = rndf(1, 15), h = rndf(2, 40), z = s_eye[2] + rndf(-20, 5);
    const int n = rnd(3) ? 4 : 3 + (int)rnd(6);
    const float x = s_eye[0] + d * cosf(a), y = s_eye[1] + d * sinf(a), turn = rndf(0, 6);
    shapeAt(x, y, z, r, h, n, turn, false);
    w3(s_record, -r * 1.42f, -r * 1.42f, 0); w3(s_record + 16, r * 1.42f, r * 1.42f, h);
    if (rnd(6) == 0) { const Addr above = room(0x60); w32(s_pose + 0x1C, above); w8((rnd(2) ? above : s_pose) + 0x58, 1); }
    s_owners[s_ownerCount++] = s_owner;
}

static uint64_t s_ticks[2];
template <bool (*F)(ppu_context*)> static bool timed(ppu_context* c) { const uint64_t t = __builtin_ia32_rdtsc(); const bool r = F(c); s_ticks[0] += __builtin_ia32_rdtsc() - t; return r; }
template <void (*F)(ppu_context*)> static void timed(ppu_context* c) { const uint64_t t = __builtin_ia32_rdtsc(); F(c); s_ticks[1] += __builtin_ia32_rdtsc() - t; }

int main(int argc, char** argv)
{
    start(argc > 1 ? argv[1] : 0);
    s_answer = answer;
    s_silent = [](uint32_t) { return true; };
    int trees = 0, full = 0, most = 0, puts[2] = {}, ways[3] = {}, unchanged = 0;
    long long planes[2] = {};
    for (int round = 0; round < 400; round++) {
        clearArena();
        const bool outline = round & 1, grid = rnd(2);
        s_view = room(0x1000); s_tree = room(64); s_planes = room(32 * 1100); s_owner = room(16); s_record = room(64 * 4); s_shape = room(0x80); s_pose = room(0x100);
        const Addr table = room(16), code = room(16);
        w32(0x00925944, table); w32(table, code); w32(code, 0x00010000); w32(code + 4, 0);
        w32(s_owner, s_shape); w32(s_owner + 4, s_pose); w32(s_shape + 0x58, s_record); w32(s_pose + 0xF8, room(64 * 8));
        s_record += 64;
        const uint32_t way = rnd(4) ? 1 : rnd(3);
        ways[way]++;
        w32(0x00787634, way);
        const float ex = grid ? 0.5f : rndf(-20, 20), ey = grid ? 0 : rndf(-20, 20), ez = grid && rnd(2) ? 2.0f : rndf(1, 30);
        const float dir = rndf(0, 6.28f);
        w3(s_view + 0x9B0, ex, ey, ez, 1); w3(s_view + 0x990, cosf(dir), sinf(dir), rndf(-0.3f, 0.3f));
        w32(s_tree, s_view); w32(s_tree + 0xC, s_planes);
        s_most = r32(outline ? 0x0078A888 : 0x00786338);
        if (rnd(3) == 0) {                                          /* the view's own planes first, each before the last */
            Addr last = 0;
            for (int k = 0; k < 4; k++) {
                const float a = dir + (k == 0 ? 0.8f : k == 1 ? -0.8f : 3.14159f), up = k < 2 ? 0 : k == 2 ? 0.9f : -0.9f;
                const float nx = k < 2 ? -sinf(a) * (k ? -1.0f : 1.0f) : cosf(dir) * 0.5f, ny = k < 2 ? cosf(a) * (k ? -1.0f : 1.0f) : sinf(dir) * 0.5f, nz = up;
                const Addr p = s_planes + 32 * (uint32_t)k;
                w3(p, nx, ny, nz, nx * ex + ny * ey + nz * ez); w32(p + 0x14, last);
                last = p;
            }
            w32(s_tree + 4, last); w32(s_tree + 0x10, 4);
        }
        const Addr mark = s_next;
        const int things = 5 + (int)rnd(120);
        for (int k = 0; k < things && !r8(s_tree + 8); k++) {
            s_next = mark;
            const float far = rndf(5, 200), a = rndf(0, 6.28f);
            float x = ex + far * cosf(a), y = ey + far * sinf(a), z = rndf(-5, 5), r = rnd(3) ? rndf(0.3f, 3) : rndf(1, 25), h = rnd(3) ? rndf(0.3f, 6) : rndf(2, 60);
            if (grid) { x = 10 * floorf(x / 10); y = 10 * floorf(y / 10); z = 0; r = 5 * (float)(1 + rnd(2)); h = 10 * (float)(1 + rnd(4)); }
            shapeAt(x, y, z, r, h, rnd(3) ? 4 : 3 + (int)rnd(6), grid ? 0 : rndf(0, 6), !grid && rnd(4) == 0);
            ppu_context c;
            cleanContext(&c);
            c.gpr[3] = s_owner; c.gpr[4] = 1; c.gpr[5] = s_tree;
            const uint32_t before = r32(s_tree + 0x10);
            s_scratch = kStack + 0x1000;
            const int bad = s_failed;
            /* both versions of a run get the same scratch memory: the PC version asks for none */
            if (outline) compare("occluder_hide", timed<occluder_hide>, timed<func_00194238>, c, false, false, garbage);
            else compare("occluder_solid", timed<occluder_solid>, timed<func_00193EC0>, c, false, false, garbage);
            puts[outline]++;
            if (r32(s_tree + 0x10) == before) unchanged++;
            if (s_failed != bad && s_failed < 4) fprintf(stderr, "  round %d, thing %d, way %u, %s, %u planes\n", round, k, way, grid ? "grid" : "free", before);
        }
        trees++;
        planes[outline] += r32(s_tree + 0x10);
        if ((int)r32(s_tree + 0x10) > most) most = (int)r32(s_tree + 0x10);
        full += r8(s_tree + 8);
    }
    const int things = s_run;
    const uint64_t ticks[2] = {s_ticks[0], s_ticks[1]};
    s_ticks[0] = s_ticks[1] = 0;
    int passes[2] = {}, empty = 0;
    long long passPlanes[2] = {};
    for (int round = 0; round < 3000; round++) {
        clearArena();
        s_ownerCount = 0;
        const bool outline = round & 1;
        s_view = room(0x1000); s_tree = room(64); s_planes = room(32 * 1100);
        const Addr table = room(16), code = room(16), scenes = room(16);
        w32(0x00925944, table); w32(table, code); w32(code, 0x00010000); w32(code + 4, 0);
        w32(0x00787634, rnd(4) ? 1 : rnd(3));
        const float dir = rndf(0, 6.28f);
        for (float& e : s_eye) e = rndf(-100, 100);
        const Addr camera = rnd(4) ? s_view : room(0x1000);
        w3(s_view + 0x9B0, s_eye[0], s_eye[1], s_eye[2], 1); w3(s_view + 0x990, cosf(dir), sinf(dir), 0);
        if (camera != s_view) w3(camera + 0x9B0, s_eye[0] + rndf(-30, 30), s_eye[1] + rndf(-30, 30), s_eye[2] + rndf(-3, 3), 1);
        w32(s_view + 0x2E0, camera); wf(camera + 0x2A8, rnd(2) ? 1 : rndf(0.05f, 1.5f)); w32(s_view + 0x284, rnd(64));
        for (uint32_t k = 0; k < 16; k += 4) { w32(0x008E4B60 + k, rnd()); wf(0x007B9B10 + k, 40); }
        wf(0x007B9C10, 0.3f);
        w32(s_tree, s_view); w32(s_tree + 0xC, s_planes);
        const float ahead[2] = {cosf(dir), sinf(dir)};
        if (outline) {
            Addr last = 0;
            for (int k = 0; k < 4; k++) {                        /* what lies behind looks away from the picture */
                const float a = 0.9f, side = k == 0 ? 1.0f : -1.0f;
                const float nx = k < 2 ? ahead[0] * sinf(a) - side * ahead[1] * cosf(a) : ahead[0] * 0.6f, ny = k < 2 ? ahead[1] * sinf(a) + side * ahead[0] * cosf(a) : ahead[1] * 0.6f, nz = k < 2 ? 0 : k == 2 ? 0.8f : -0.8f;
                const Addr p = s_planes + 32 * (uint32_t)k;
                w3(p, nx, ny, nz, nx * s_eye[0] + ny * s_eye[1] + nz * s_eye[2]); w32(p + 0x14, last);
                last = p;
            }
            w32(s_tree + 4, last); w32(s_tree + 0x10, 4);
        }
        for (int k = 5 + (int)rnd(40); k--;) thingAt(outline ? 150 : 70);
        Addr link = scenes;
        for (int k = 1 + (int)rnd(3); k--;) {
            const Addr scene = room(0x100);
            const Stream top = stream(4, false);
            w32(scene + 0x30, top.at); w32(scene + 0x34, rnd(8) ? top.bytes : 0);
            w32(link, scene);
            link = scene + 0x98;
        }
        ppu_context c;
        cleanContext(&c);
        c.gpr[3] = scenes; c.gpr[4] = s_tree;
        s_scratch = kStack + 0x1000;
        if (outline) compare("view_hide", timed<view_hide>, timed<func_00252D78>, c, false, false, garbage);
        else compare("view_solid", timed<view_solid>, timed<func_00252AC0>, c, false, false, garbage);
        passes[outline]++;
        passPlanes[outline] += r32(s_tree + 0x10) - (outline ? 4 : 0);
        empty += r32(s_tree + 0x10) <= 4;
    }
    printf("%d passes for what hides (%lld planes), %d for what is solid (%lld), %d found nothing; commands", passes[1], passPlanes[1], passes[0], passPlanes[0], empty);
    for (const int k : s_kinds) printf(" %d", k);
    printf("\n");
    printf("%d trees, %d full, %lld and %lld planes (at most %d); %d things that hide, %d solid ones, %d added nothing; ways %d %d %d\n", trees, full, planes[1], planes[0], most, puts[1], puts[0], unchanged, ways[0], ways[1], ways[2]);
    printf("ticks a thing: the game's code %.0f, PC code %.0f\n", (double)ticks[1] / things, (double)ticks[0] / things);
    printf("ticks a pass: the game's code %.0f, PC code %.0f\n", (double)s_ticks[1] / (s_run - things), (double)s_ticks[0] / (s_run - things));
    return finish("occluders");
}
