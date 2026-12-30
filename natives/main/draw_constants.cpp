/* The shader constants of a part that is drawn.
 *
 * For every part the game hands the graphics chip the part's matrix, its matrix on the screen, the matrix of its normals
 * and the eye as the part sees it, each made from the part's matrix, which it works out anew for each of them. Here it is
 * made once. The constants go into the chip's command buffer {begin, end, now, ..}; the game's own functions write them
 * only when the buffer is full (they get a new one). */
#include "game_functions.h"
#include "scene_nodes.h"

namespace game {
namespace {

static const Addr kCommandBuffer = 0x009689A4;                  /* -> the buffer */
static const Addr kCamera = 0x007CD080;                         /* -> the camera: +0x170 the eye, +0x180 from the world to the screen (four rows) */

typedef void (*Translated)(ppu_context*);

struct Constants {
    ppu_context* c;
    Addr buffer, now;
    explicit Constants(ppu_context* ctx) : c(ctx), buffer(load32(kCommandBuffer)), now(load32(buffer + 8)) {}

    /* `rows` constants of four numbers from number `first` on; full: the game's version for as many */
    template <int N> void set(int32_t first, const Vec (&rows)[N], Translated full, uint32_t returnAddress)
    {
        const uint32_t bytes = 8 + 16 * N, words = 4 * N + 1;
        if (UNLIKELY((uint64_t)now + bytes > load32(buffer + 4))) {
            StackFrame f(c, 16 * N);
            for (int k = 0; k < N; k++) storeVec(f.room() + 16u * (uint32_t)k, rows[k]);
            c->gpr[3] = buffer;
            c->gpr[4] = (uint32_t)first;
            c->gpr[5] = f.room();
            callFunction(c, full, returnAddress);
            *this = Constants(c);
            return;
        }
        const uint32_t header = words << 18 | 0x1EFC;
        if (LIKELY(plainPages(now, bytes))) {
            uint8_t* const to = vm_base + now;
            const uint64_t head = __builtin_bswap64((uint64_t)header << 32 | (uint32_t)first);
            memcpy(to, &head, 8);
            for (int k = 0; k < N; k++) _mm_storeu_si128((__m128i*)(to + 8 + 16 * k), swapWords(_mm_castps_si128(rows[k])));
            storedPages(now, bytes);
        } else {
            store32(now, header);
            store32(now + 4, (uint32_t)first);
            for (int k = 0; k < N; k++) {
                float v[4];
                _mm_storeu_ps(v, rows[k]);
                for (int i = 0; i < 4; i++) storeFloat(now + 8u + 16u * (uint32_t)k + 4u * (uint32_t)i, v[i]);
            }
        }
        now += bytes;
        if (LIKELY(!g_rehearsal)) store32(buffer + 8, now);
    }
    /* the check compares what stands in the buffer: only while it is not full */
    bool roomFor(uint32_t bytes) const { return now + bytes <= load32(buffer + 4); }
};

/* a rehearsal cannot get a new buffer */
PC_INLINE bool cannotRehearse(const Constants& out, uint32_t bytes) { return UNLIKELY(g_rehearsal != 0) && !out.roomFor(bytes); }

PC_INLINE Vec eye(Addr camera) { return loadVec(camera + 0x170); }

/* a matrix whose place counts from the eye -> on the screen */
PC_INLINE void onScreen(Addr camera, const Mat4& m, Vec (&rows)[4])
{
    const Mat4 screen = loadMat4(camera + 0x180);
    const Axes a = ready(screen);
    const Vec none = _mm_mul_ps(screen.pos, zero());             /* (a direction's fourth number is 0: its sign is all that is left) */
    rows[0] = flushed(add(rotate(a, m.x), none));
    rows[1] = flushed(add(rotate(a, m.y), none));
    rows[2] = flushed(add(rotate(a, m.z), none));
    rows[3] = flushed(add(rotate(a, m.pos), screen.pos));
}
PC_INLINE bool allNumbers(const Vec (&r)[4]) { return numbers(r[0], r[1], r[2], r[3]); }
PC_INLINE bool allFinite(const Vec (&r)[3]) { return finite(r[0]) && finite(r[1]) && finite(r[2]); }      /* (the game's fourth numbers are 0 times these) */

/* the inverse of the axes, before the transposition: the matrix for normals has it that way round */
struct Inverse { Vec yz, zx, xy, r; };
PC_INLINE Inverse invert(const Mat4& m)
{
    const Vec xy = cross(m.x, m.y);
    return Inverse{cross(m.y, m.z), cross(m.z, m.x), xy, w0(splat(reciprocal(dot3f(xy, m.z))))};
}
PC_INLINE void forNormals(const Inverse& i, Vec (&rows)[3])
{
    rows[0] = flushed(w0(mul(i.yz, i.r)));
    rows[1] = flushed(w0(mul(i.zx, i.r)));
    rows[2] = flushed(w0(mul(i.xy, i.r)));
}
/* a place in the part's own space; `place`: the part's, counted from there */
PC_INLINE Vec toOwn(const Inverse& i, Vec place)
{
    Vec x = i.yz, y = i.zx, z = i.xy, w = zero();
    _MM_TRANSPOSE4_PS(x, y, z, w);
    return flushed(w1(mul(rotate(ready(x, y, z), negate(place)), i.r)));
}

/* the matrix of the part a draw is about, the fourth numbers as the shader wants them */
PC_INLINE bool drawnMatrix(Addr draw, Mat4* m)
{
    if (!partMatrix(load32(draw), m)) return false;
    m->x = w0(m->x); m->y = w0(m->y); m->z = w0(m->z);
    return true;
}
PC_INLINE void setMatrix(ppu_context* c, Constants& out, int32_t first, const Vec (&rows)[4], uint32_t returnAddress) { out.set(first, rows, func_0041AF30, returnAddress); }

/* 0025CD40 constants that are written into the shader itself (material, first, how many, rows) */
template <int N> PC_INLINE void patch(ppu_context* c, Constants& out, Addr material, int32_t first, const Vec (&rows)[N], uint32_t returnAddress)
{
    if (UNLIKELY(g_rehearsal != 0)) return;
    StackFrame f(c, 16 * N);
    for (int k = 0; k < N; k++) storeVec(f.room() + 16u * (uint32_t)k, rows[k]);
    c->gpr[3] = material;
    c->gpr[4] = (uint32_t)first;
    c->gpr[5] = N;
    c->gpr[6] = f.room();
    callFunction(c, func_0025CD40, returnAddress);
    out = Constants(c);
}

}   /* namespace */

/* 00261360 a part's matrix as constants (material, first constant, draw: {part, ..}); a number below 0: none wanted */
bool part_set_world(ppu_context* c)
{
    const int32_t first = (int32_t)argInt(c, 4);
    if (first < 0) return true;
    Mat4 m;
    if (!drawnMatrix(argInt(c, 5), &m)) return false;
    Constants out(c);
    if (cannotRehearse(out, 72)) return false;
    const Vec rows[4] = {m.x, m.y, m.z, m.pos};
    setMatrix(c, out, first, rows, 0x00261418);
    return true;
}

/* 00261438 the same, its place counted from the eye if the material wants that */
bool part_set_place(ppu_context* c)
{
    const Addr material = argInt(c, 3);
    const int32_t first = (int32_t)argInt(c, 4);
    if (first < 0) return true;
    Mat4 m;
    if (!drawnMatrix(argInt(c, 5), &m)) return false;
    if (load8(material + 0x2B4)) m.pos = flushed(w1(sub(m.pos, eye(load32(kCamera)))));
    if (!numbers(m.pos)) return false;
    Constants out(c);
    if (cannotRehearse(out, 72)) return false;
    const Vec rows[4] = {m.x, m.y, m.z, m.pos};
    setMatrix(c, out, first, rows, 0x00261534);
    return true;
}

/* 00261598 a part's matrix on the screen */
bool part_set_screen(ppu_context* c)
{
    const int32_t first = (int32_t)argInt(c, 4);
    if (first < 0) return true;
    Mat4 m;
    if (!drawnMatrix(argInt(c, 5), &m)) return false;
    const Addr camera = load32(kCamera);
    m.pos = w1(sub(m.pos, eye(camera)));
    Vec rows[4];
    onScreen(camera, m, rows);
    if (!allNumbers(rows)) return false;
    Constants out(c);
    if (cannotRehearse(out, 72)) return false;
    setMatrix(c, out, first, rows, 0x0026171C);
    return true;
}

/* 00261748 the matrix for a part's normals (three constants) */
bool part_set_normals(ppu_context* c)
{
    const int32_t first = (int32_t)argInt(c, 4);
    if (first < 0) return true;
    Mat4 m;
    if (!drawnMatrix(argInt(c, 5), &m)) return false;
    Vec rows[3];
    forNormals(invert(m), rows);
    if (!allFinite(rows)) return false;
    Constants out(c);
    if (cannotRehearse(out, 56)) return false;
    out.set(first, rows, func_0041AE60, 0x002618F0);
    return true;
}

/* 00261910 a part's constants, all its material wants, then the part itself (material, draw) */
bool part_draw(ppu_context* c)
{
    const Addr material = argInt(c, 3), draw = argInt(c, 4);
    const auto wanted = [&](uint32_t field) { return (int32_t)load32(material + field); };      /* first constant, or below 0 */
    const int32_t place = wanted(0x33C), screen = wanted(0x330), normals = wanted(0x340), screenPatch = wanted(0x350);
    const int32_t turn = wanted(0x344), eyeThere = wanted(0x338), eyePatch = wanted(0x34C);
    const bool wantScreen = screen >= 0 || screenPatch >= 0, wantEye = eyeThere >= 0 || eyePatch >= 0;

    /* work everything out first: what is not a number leaves it all to the game's version */
    Mat4 m;
    if (!drawnMatrix(draw, &m)) return false;
    const Vec inWorld = m.pos;
    Vec placeRows[4] = {m.x, m.y, m.z, m.pos}, screenRows[4], normalRows[3], eyeRow[1];
    const bool fromEye = place >= 0 && load8(material + 0x2B4);
    if (fromEye || wantScreen || wantEye) {
        const Addr camera = load32(kCamera);
        m.pos = w1(sub(inWorld, eye(camera)));
        if (fromEye) placeRows[3] = flushed(m.pos);
        if (!numbers(m.pos)) return false;
        if (wantScreen) {
            onScreen(camera, m, screenRows);
            if (!allNumbers(screenRows)) return false;
        }
    }
    if (normals >= 0 || wantEye) {
        const Inverse i = invert(m);
        if (normals >= 0) {
            forNormals(i, normalRows);
            if (!allFinite(normalRows)) return false;
        }
        if (wantEye) {
            eyeRow[0] = toOwn(i, m.pos);
            if (!numbers(eyeRow[0])) return false;
        }
    }
    Constants out(c);
    if (cannotRehearse(out, 72 + 72 + 56 + 24 + 24)) return false;

    if (place >= 0) setMatrix(c, out, place, placeRows, 0x00261534);
    if (screen >= 0) setMatrix(c, out, screen, screenRows, 0x0026171C);
    if (normals >= 0) out.set(normals, normalRows, func_0041AE60, 0x002618F0);
    if (screenPatch >= 0) patch(c, out, material, screenPatch, screenRows, 0x00261AEC);
    if (turn >= 0) {                                             /* how the part is turned, as a quaternion: worked out by the game's functions */
        StackFrame f(c, 64 + 64 + 16);
        const Addr matrix = f.room(), straight = matrix + 64, quaternion = matrix + 128;
        storeVec(matrix, m.x); storeVec(matrix + 16, m.y); storeVec(matrix + 32, m.z); storeVec(matrix + 48, inWorld);
        c->gpr[3] = straight; c->gpr[4] = matrix;
        callFunction(c, func_003810D0, 0x00261B78);
        c->gpr[3] = quaternion; c->gpr[4] = straight;
        callFunction(c, func_00418348, 0x00261BC8);
        const Vec row[1] = {loadVec(quaternion)};
        out.set(turn, row, func_0041AD20, 0x00261BF8);
    }
    if (eyeThere >= 0) out.set(eyeThere, eyeRow, func_0041AD20, 0x00261D54);
    if (eyePatch >= 0) patch(c, out, material, eyePatch, eyeRow, 0x00261D84);
    if (UNLIKELY(g_rehearsal != 0)) return true;
    c->gpr[3] = material;
    c->gpr[4] = draw;
    callFunction(c, func_0025B9C8, 0x00261D90);
    return true;
}

}   /* namespace game */
