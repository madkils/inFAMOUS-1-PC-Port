/* Drawing by materials: what the game writes into the graphics chip's command buffer for a material, for a group of parts
 * that share an instance (their own textures and colours), and for each part.
 *
 * The game does it with one small function per constant or texture; each asks for room, writes its words and moves the end of
 * the buffer. Here a whole step is written in one go: one test for room, one new end. When there may not be room, or a number
 * is none, the PC version declines and the game's does it all. Declining after words were written is safe: they stand behind
 * the buffer's end, where nobody reads, and the game's version writes the same places again.
 *
 * Commands with the same values as last time (a part's three textures, the places of its vertices) stay in: lists made by the
 * SPUs and by other functions set the same registers in between.
 *
 * A material, the fields used here: +0x14 its vertex program, +0x1C its fragment program, +0x24 the copy of that program with
 * this draw's constants in it, +0x28 a byte: the copy is new, the chip has to be told; +0x80 the parameters (Parameters);
 * +0x200 how vertices are laid out; from +0x300 on the numbers of its constants, below 0 = none.
 * A part: +4 its object, +8 its key, +0xC its mesh, +0x14 its pose: bytes +1, +3 (how far it is faded), +7 (flags). */
#include <stdlib.h>
#include "hud_places.h"
#include "material_records.h"
#include "ps3emu/pc_city_inf1.h"
#include "ps3emu/title_camera.h"
#include "scene_nodes.h"

namespace game {
namespace {

static const Addr kCommandBuffer = 0x009689A4;                  /* -> the buffer {begin, end, now, ..} */
static const Addr kCommands = 0x008E40D4;                       /* the one buffer there is; some of the functions name it themselves */
static const Addr kCamera = 0x007CD080;                         /* -> the camera; +0x400 the scene: +0x11C the time, colours, +0x1DC textures */
static const Addr kDrawnMaterial = 0x007CD084;                  /* -> {the material that is drawn} */
static const Addr kDrawnGroup = 0x007CD088;                     /* -> the group: +0 its instance (or 0), +0x10 lists of parts */
static const Addr kLastValues = 0x00906490 + 0x7D8;             /* the values of the instance drawn last */
static const Addr kScreenRows = 0x00917900 + 16;                /* from the world to the screen, four rows */

enum : uint32_t { kPlainMeshCode = 0x0014BCB0, kPlainPartCode = 0x00323E40 };

PC_INLINE void put32(uint8_t* to, uint32_t v) { v = __builtin_bswap32(v); memcpy(to, &v, 4); }
PC_INLINE void copy4(uint8_t* to, const uint8_t* from) { uint32_t v; memcpy(&v, from, 4); memcpy(to, &v, 4); }
PC_INLINE void copy16(uint8_t* to, const uint8_t* from) { _mm_storeu_si128((__m128i*)to, _mm_loadu_si128((const __m128i*)from)); }

/* The end of the command buffer, for one step's words */
struct Commands {
    Addr from;
    uint8_t *begin, *to;

    /* is there room for so many bytes (at least one)? Asks for the most the step may need */
    bool open(uint32_t most)
    {
        if (UNLIKELY(load32(kCommandBuffer) != kCommands)) return false;
        from = load32(kCommands + 8);
        if (UNLIKELY((uint64_t)from + most > load32(kCommands + 4) || !plainPages(from, most))) return false;
        begin = to = vm_base + from;
        return true;
    }
    uint32_t bytes() const { return (uint32_t)(to - begin); }
    void close()
    {
        if (!bytes()) return;
        storedPages(from, bytes());
        store32(kCommands + 8, from + bytes());
    }

    void words(uint32_t a, uint32_t b)
    {
        const uint64_t v = __builtin_bswap64((uint64_t)a << 32 | b);
        memcpy(to, &v, 8);
        to += 8;
    }
    void row(Vec v) { _mm_storeu_si128((__m128i*)to, swapWords(_mm_castps_si128(v))); to += 16; }
    /* constants of the vertex program from number `first` on */
    template <int N> void constants(uint32_t first, const Vec (&rows)[N])
    {
        words((4 * N + 1) << 18 | 0x1EFC, first);
        for (int k = 0; k < N; k++) row(rows[k]);
    }
    void constant(uint32_t index, Vec v) { words(0x141EFC, index); row(v); }
    /* the same, as the game's data has them */
    void copied(uint32_t first, uint32_t rows, const uint8_t* data)
    {
        words((4 * rows + 1) << 18 | 0x1EFC, first);
        for (uint32_t k = 0; k < rows; k++, to += 16) copy16(to, data + 16 * k);
    }
    /* a texture (eleven words of settings) into one of the chip's units */
    void texture(uint32_t unit, Addr settings)
    {
        const uint8_t* const s = vm_base + settings;
        put32(to, (unit * 32 + 0x1A00) | 0x200000);
        copy16(to + 4, s);
        copy16(to + 20, s + 16);
        put32(to + 36, (unit * 4 + 0x1840) | 0x40000);
        copy4(to + 40, s + 32);
        put32(to + 44, (unit * 4 + 0xB00) | 0x40000);
        copy4(to + 48, s + 36);
        put32(to + 52, (unit * 4 + 0x1D00) | 0x40000);
        copy4(to + 56, s + 40);
        to += 60;
    }
};
enum : uint32_t { kTextureBytes = 60, kConstantBytes = 24 };

/* the values of an instance: records of 44 bytes (a texture's settings, or eleven numbers) behind one word */
PC_INLINE Addr record(Addr values, uint32_t index) { return values + 44 * index + 4; }

/* ---- the matrix for normals (as in draw_constants.cpp) ---- */
PC_INLINE void forNormals(const Mat4& m, Vec (&rows)[3])
{
    const Vec xy = cross(m.x, m.y), r = w0(splat(reciprocal(dot3f(xy, m.z))));
    rows[0] = flushed(w0(mul(cross(m.y, m.z), r)));
    rows[1] = flushed(w0(mul(cross(m.z, m.x), r)));
    rows[2] = flushed(w0(mul(xy, r)));
}

/* ---- the parameters a material gives each part --------------------------------------------------------------- */

/* a whole number of a float, as the PS3 converts: too large ones end at the largest */
PC_INLINE int32_t toInt(float f)
{
    if (UNLIKELY(f >= 2147483648.0f)) return 0x7FFFFFFF;
    return _mm_cvttss_si32(_mm_set_ss(f));                       /* (too small ones and no numbers: the smallest) */
}
/* a*b + c of the scalar unit, as the translation has it in every build: rounded to double (the product is exact there), then to float */
PC_INLINE float fused(float a, float b, float c) { return (float)((double)a * (double)b + (double)c); }
PC_INLINE int32_t divided(int32_t a, int32_t b) { return UNLIKELY(b == 0 || (b == -1 && a == INT32_MIN)) ? 0 : a / b; }
PC_INLINE int32_t product(int32_t a, int32_t b) { return (int32_t)((uint32_t)a * (uint32_t)b); }

/* picture number k of a sheet of across x down pictures -> its column and row */
struct Picture { int32_t column, row; };
PC_INLINE Picture picture(int32_t k, int32_t across, int32_t down)
{
    const int32_t all = product(across, down), left = (int32_t)((uint32_t)k - (uint32_t)product(divided(k, all), all));
    const int32_t row = divided(left, across);
    return Picture{(int32_t)((uint32_t)left - (uint32_t)product(row, across)), row};
}

/* a colour's bytes, r, g, b -> -2 .. 2 each */
PC_INLINE Vec signedColour(Addr at)
{
    int32_t rgba;
    memcpy(&rgba, vm_base + at, 4);
    const Vec bytes = _mm_cvtepi32_ps(_mm_cvtepu8_epi32(_mm_cvtsi32_si128(rgba)));
    return w0(sub(mul(mul(bytes, splat(reciprocal(255.0f))), splat(4.0f)), splat(2.0f)));
}

/* What stands at material +0x80. Its values are floats and whole numbers in the instance's records. */
struct Parameters {
    Addr at;
    enum { kKinds = 11 };
    int32_t count() const { return (int32_t)load32(at + 0x168); }
    uint32_t kind(int32_t i) const { return load32(at + 0x16C + 4 * (uint32_t)i); }
    Addr values(Addr instanceValues) const { return record(instanceValues, load32(at + 0x15C)) + 4 * load32(at + 0x160); }
    /* the texture units and constants they go to; below 0 = none */
    int32_t first() const { return (int32_t)load32(at + 0x148); }
    int32_t second() const { return (int32_t)load32(at + 0x14C); }
    int32_t sheet() const { return (int32_t)load32(at + 0x150); }
    int32_t light() const { return (int32_t)load32(at + 0x154); }
    int32_t third() const { return (int32_t)load32(at + 0x158); }
    enum : uint32_t { kMostBytes = 3 * kTextureBytes };          /* of one parameter */
};
/* how many bytes of values each kind has */
const uint8_t kValueBytes[Parameters::kKinds] = {24, 32, 12, 24, 4, 8, 12, 16, 4, 32, 4};

/* what they are worked out from */
struct Drawn {
    Addr values;                                                 /* the instance's records */
    uint32_t shift;                                              /* a byte that differs from part to part */
    uint32_t flags;
    Addr colours;                                                /* the object's: three at +12 */
    Addr scene;
    Addr lastTexture;                                            /* -> the scene texture set last, or 0 */
};

/* 00298778 how far a texture has moved by now (its own function of the game; it writes nothing but its two results) */
bool moved(ppu_context* c, const Drawn& d, Addr v, float speedX, float speedY, float pause, float stepX, float stepY, float* x, float* y)
{
    uint64_t kept[8];
    memcpy(kept, &c->gpr[3], sizeof kept);
    const uint64_t back = c->lr;
    {
        StackFrame f(c, 32);
        const Addr out = f.room() + 16;
        store32(f.room(), 0); store32(f.room() + 4, out);
        store32(f.room() + 8, 0); store32(f.room() + 12, out + 4);
        c->gpr[3] = d.shift;
        c->gpr[7] = (uint64_t)(int64_t)(int32_t)load32(v + 8);
        c->fpr[1] = loadFloat(d.scene + 0x11C);
        c->fpr[2] = speedX; c->fpr[3] = speedY; c->fpr[4] = pause; c->fpr[5] = stepX; c->fpr[6] = stepY;
        callFunction(c, func_00298778, 0x0029B9B0);
        *x = loadFloat(out);
        *y = loadFloat(out + 4);
    }
    memcpy(&c->gpr[3], kept, sizeof kept);                       /* the arguments, if the game's version has to run */
    c->lr = back;
    return *x == *x && *y == *y;
}

/* 0029B460 writes all of them; false = not all can be done here */
bool setParameters(ppu_context* c, Commands& out, Parameters p, const Drawn& d)
{
    const int32_t count = p.count();
    Addr v = p.values(d.values);
    for (int32_t i = 0; i < count; i++) {
        const uint32_t kind = p.kind(i);
        if (kind >= Parameters::kKinds) continue;
        const auto number = [&](uint32_t k) { return loadFloat(v + 4 * k); };
        const auto whole = [&](uint32_t k) { return (int32_t)load32(v + 4 * k); };
        const auto constant = [&](int32_t index, float x, float y, float z, float w) { out.constant((uint32_t)index, _mm_setr_ps(x, y, z, w)); };
        switch (kind) {
        case 0: case 1: case 2: {                                /* a texture that moves: speeds, pause and steps; 1: in whole pictures */
            if (p.first() == -1) break;
            float x, y;
            if (kind == 0) {
                if (!moved(c, d, v, number(0), number(1), number(3), number(4), number(5), &x, &y)) return false;
            } else if (kind == 2) {
                if (!moved(c, d, v, number(0), number(1), 0.0f, 1.0f, 1.0f, &x, &y)) return false;
            } else {
                const float across = number(6), down = number(7);
                if (across == 0.0f || down == 0.0f) return false;
                const float w = 1.0f / across, h = 1.0f / down;
                if (!moved(c, d, v, w * number(0), h * number(1), number(3), number(4), number(5), &x, &y)) return false;
                x = w * (float)toInt(fused(w, 0.5f, x) / w);
                y = h * (float)toInt(fused(h, 0.5f, y) / h);
                if (!(x == x && y == y)) return false;
            }
            constant(p.first(), x, y, 0.0f, 0.0f);
            break;
        }
        case 3:                                                  /* one that turns and grows: the game's version (sines) */
            if (p.first() == -1) break;
            return false;
        case 4: {                                                /* one of the scene's textures */
            const int32_t unit = p.second();
            if (unit < 0) break;
            const uint32_t index = load32(v);
            if (d.lastTexture) {
                if (load32(d.lastTexture) == index) break;
                store32(d.lastTexture, index);
            }
            out.texture((uint32_t)unit, d.scene + 44 * index + 0x1DC);
            break;
        }
        case 5: case 9: {                                        /* a picture of a sheet; 9: and one of a strip, by the flags */
            if (p.sheet() < 0) break;
            const int32_t across = whole(0), down = whole(1);
            if (!across || !down) return false;
            const Picture k = picture((int32_t)d.shift, across, down);
            const float y = (float)k.row / (float)down;
            constant(p.sheet(), (float)k.column / (float)across, y, y, y);
            if (kind == 5 || p.third() < 0) break;
            const int32_t wide = whole(2), high = whole(3);
            if (!wide) return false;
            const float x = 1.0f / (float)wide;
            const uint32_t which = d.flags == 1 ? 4 : d.flags == 2 ? 5 : d.flags == 4 ? 6 : d.flags == 8 ? 7 : 0;
            const float at = (which ? (float)whole(which) * x : 0.0f) / (float)down;
            if (wide == high) constant(p.third(), x, at, x, at);
            else constant(p.third(), x, at, 1.0f, 0.0f);
            break;
        }
        case 6: {                                                /* the light on the object, in the direction the material has */
            if (p.light() < 0) break;
            const Vec way = loadPoint(v);
            if (!finite(way)) return false;
            const Vec x = mul(lane<0>(way), signedColour(d.colours + 12));
            const Vec y = mulAdd(lane<1>(way), signedColour(d.colours + 16), x);
            const Vec sum = mulAdd(lane<2>(way), signedColour(d.colours + 20), y);
            out.constant((uint32_t)p.light(), flushed(greatest(least(sum, one()), zero())));
            break;
        }
        case 7: {                                                /* a sheet that plays: speeds from .. to, across, down */
            if (p.first() < 0) break;
            const float slow = number(0), fast = number(1), across = number(2), down = number(3), time = loadFloat(d.scene + 0x120);
            if (!finite(_mm_setr_ps(slow, fast, across, down)) || !finite(splat(time))) return false;
            const float part = (float)d.shift * 0.00392156886f;
            const int32_t columns = toInt(across), rows = toInt(down), all = product(columns, rows);
            if (!columns || !rows) return false;
            const float picturesAll = across * down, speed = fused(part, fast - slow, slow) * time;
            const int32_t k = toInt(fused(part, picturesAll, speed));
            const int32_t left = (int32_t)((uint32_t)k - (uint32_t)product(divided(k, all), all));
            const int32_t column = (int32_t)((uint32_t)left - (uint32_t)product(divided(left, columns), columns));
            constant(p.first(), (float)column / across, (float)divided(left, rows) / down, 0.0f, 0.0f);
            break;
        }
        case 8: {                                                /* a colour of the scene */
            if (p.third() < 0) break;
            const uint32_t which = load32(v);
            int32_t rgba;
            memcpy(&rgba, vm_base + (which == 2 ? d.scene + 0x124 : 0x00908B98), 4);
            if (which == 1) {                                    /* its brightness, the other one's alpha */
                const uint32_t grey = (uint32_t)toInt(fused(loadFloat(d.scene + 0x128), 255.0f, 0.5f)) & 0xFF;
                rgba = (int32_t)(((uint32_t)rgba & 0xFF000000) | grey * 0x010101);
            }
            out.constant((uint32_t)p.third(), _mm_mul_ps(_mm_cvtepi32_ps(_mm_cvtepu8_epi32(_mm_cvtsi32_si128(rgba))), splat(0.00392156886f)));
            break;
        }
        case 10: {                                               /* three textures of the instance, others by the flags */
            if (p.first() < 0) break;
            const uint32_t index = load32(v) + (d.flags == 8 ? 6 : d.flags == 4 ? 3 : 0);
            out.texture((uint32_t)p.first(), record(d.values, index));
            out.texture((uint32_t)p.second(), record(d.values, index + 1));
            out.texture((uint32_t)p.third(), record(d.values, index + 2));
            break;
        }
        }
        v += kValueBytes[kind];
    }
    return true;
}

/* how many bytes that is */
uint32_t parameterBytes(Parameters p, const Drawn& d)
{
    uint32_t bytes = 0, last = d.lastTexture ? load32(d.lastTexture) : 0;
    const int32_t count = p.count();
    Addr v = p.values(d.values);
    for (int32_t i = 0; i < count; i++) {
        const uint32_t kind = p.kind(i);
        switch (kind) {
        case 0: case 1: case 2: bytes += p.first() == -1 ? 0 : kConstantBytes; break;
        case 3: bytes += p.first() == -1 ? 0 : 40; break;
        case 4:
            if (p.second() < 0 || (d.lastTexture && last == load32(v))) break;
            last = load32(v);
            bytes += kTextureBytes;
            break;
        case 5: bytes += p.sheet() < 0 ? 0 : kConstantBytes; break;
        case 6: bytes += p.light() < 0 ? 0 : kConstantBytes; break;
        case 7: bytes += p.first() < 0 ? 0 : kConstantBytes; break;
        case 8: bytes += p.third() < 0 ? 0 : kConstantBytes; break;
        case 9: bytes += p.sheet() < 0 ? 0 : p.third() < 0 ? kConstantBytes : 2 * kConstantBytes; break;
        case 10: bytes += p.first() < 0 ? 0 : 3 * kTextureBytes; break;
        default: continue;
        }
        v += kValueBytes[kind];
    }
    return bytes;
}
PC_INLINE uint32_t mostParameterBytes(int32_t count) { return count > 0 ? (uint32_t)count * Parameters::kMostBytes : 0; }

/* ---- a plain mesh: +4 how many triangles (16 bits), +0x30 where its vertex data is, +0x50 its indices --------- */
struct MeshSize {
    uint32_t indices, batches;                                   /* the chip takes 256 indices at a time */
    explicit MeshSize(Addr mesh) : indices(mesh ? 3u * load16(mesh + 4) : 0), batches((indices + 255) >> 8) {}
    uint32_t bytes() const { return indices ? 4 * (batches + 8) : 0; }
};
/* the six kinds of vertex data; fewer of them count when the layout has fewer (+0: how many), the words are written all the same */
enum : uint32_t { kVertexBytes = 48 };

/* 002995F0 */
PC_INLINE void drawMesh(Commands& out, Addr layout, Addr mesh, const MeshSize& size)
{
    for (uint32_t i = 0; i < 6; i++) {
        const uint32_t slot = load8(layout + 1 + i), offset = load8(layout + 13 + i);
        out.words((4 * slot + 0x1680) | 0x40000, offset + load32(mesh + 56 + 8u * load8(layout + 7 + i)));
    }
    out.to += 8 * (int32_t)load8(layout) - (int32_t)kVertexBytes;
    if (!size.indices) return;
    const uint32_t indices = load32(mesh + 0x50), n = size.batches, last = size.indices & 0xFF;
    out.words(0x8181C, indices & 0x7FFFFFFF);
    out.words(indices >> 31 | 0x10, 0x41808);
    out.words(5, n << 18 | 0x40001824);
    uint32_t k = 0;
    __m128i four = _mm_setr_epi32((int)0xFF000000, (int)0xFF000100, (int)0xFF000200, (int)0xFF000300);
    for (; k + 4 <= n; k += 4, four = _mm_add_epi32(four, _mm_set1_epi32(0x400))) _mm_storeu_si128((__m128i*)(out.to + 4 * k), swapWords(four));
    for (; k < n; k++) put32(out.to + 4 * k, 0xFF000000 + 0x100 * k);
    if (last) put32(out.to + 4 * (n - 1), (last - 1) << 24 | 0x100 * (n - 1));
    out.to += 4 * n;
    out.words(0x41808, 0);
}

/* ---- a fragment program with constants in it ------------------------------------------------------------------ */

/* Where the check's trial copy goes: the end of the buffer. The next free place is no good for it, other threads take that
 * at any time and the trial does not. 0 = the buffer is that full */
Addr trialCopy(uint32_t bytes)
{
    const uint32_t room = (bytes + 127) & ~127u;
    const Addr end = load32(kPrograms + 0x10) & ~127u;
    return end > room && end - room >= load32(kPrograms + 0xC) + 0x10000 ? end - room : 0;
}

/* 0025BB08 a new copy, 128-byte aligned: the chip may still use the last one. 0 = none (nothing changed) */
Addr copyProgram(Addr material, Addr program)
{
    const uint32_t bytes = load32(program), room = (bytes + 127) & ~127u;
    const Addr old = load32(material + 0x24), from = old ? old : program + load32(program + 0x10);
    const Addr used = kPrograms + 0xC;
    if (!bytes || room > 0x10000 || !gamePage(used) || !plainPages(material + 0x24, 5)) return 0;
    uint32_t raw = __atomic_load_n((const uint32_t*)(const void*)(vm_base + used), __ATOMIC_ACQUIRE);
    Addr copy;
    do {
        copy = UNLIKELY(g_rehearsal != 0) ? trialCopy(bytes) : __builtin_bswap32(raw);
        if (!copy || (uint64_t)copy + room > load32(kPrograms + 0x10) || !plainPages(copy, room)) return 0;
        if (from < copy + room && copy < from + room) return 0;
        if (UNLIKELY(g_rehearsal != 0)) break;                   /* the check: nothing is taken */
    } while (!swapWord(used, raw, __builtin_bswap32(copy + room)));
    memcpy(vm_base + copy, vm_base + from, bytes);
    storedPages(copy, bytes);
    store32(material + 0x24, copy);
    store8(material + 0x28, 1);
    program_copied(bytes);
    return copy;
}

/* The same rows into the block that stands for the program (PS3_PC_MATERIALS, material_records.cpp); false = the way below */
bool patchBlock(const ppu_context* c, Addr material, uint32_t first, int32_t count, Addr rows)
{
    uint32_t values[kMostPatched][4];
    const int32_t n = count < 0 ? 0 : count > kMostPatched ? kMostPatched : count;
    for (int32_t k = 0; k < n; k++)
        for (uint32_t j = 0; j < 4; j++) values[k][j] = load32(rows + 16 * (uint32_t)k + 4 * j);
    return patch_block(c, material, first, count == n ? n : 0, values);       /* (0: too many of them, or none) */
}

/* 0025CD40 writes constants (rows of four floats) into the program, wherever it uses them; false = nothing done.
 * A program: +0 its bytes, +0x18 for each constant where its list is {how many (16 bits), the instructions (16 bits each)} */
bool patchProgram(Addr material, uint32_t first, int32_t count, Addr rows)
{
    if (count <= 0) return false;
    const Addr program = load32(material + 0x1C);
    Addr copy = load32(material + 0x24);
    if (load8(material + 0x28)) {
        if (!copy) return false;
    } else if (!(copy = copyProgram(material, program))) return false;
    const bool plain = plainPages(copy, 0x1000);                 /* (an instruction's number has eight bits, 16 bytes each) */
    for (int32_t k = 0; k < count; k++, rows += 16) {
        /* the halves of a float change places in a program */
        __m128i v = _mm_loadu_si128((const __m128i*)(vm_base + rows));
        v = _mm_shufflehi_epi16(_mm_shufflelo_epi16(v, _MM_SHUFFLE(2, 3, 0, 1)), _MM_SHUFFLE(2, 3, 0, 1));
        const Addr places = program + load32(program + 0x18 + 4 * (first + (uint32_t)k));
        const uint32_t n = load16(places);
        for (uint32_t i = 1; i <= n; i++) {
            const Addr at = copy + ((uint32_t)load16(places + 2 * i) << 4 & 0xFF0);
            if (LIKELY(plain)) { _mm_storeu_si128((__m128i*)(vm_base + at), v); continue; }
            uint32_t w[4];
            _mm_storeu_si128((__m128i*)w, v);
            for (uint32_t j = 0; j < 4; j++) store32(at + 4 * j, __builtin_bswap32(w[j]));
        }
    }
    if (LIKELY(plain)) storedPages(copy, 0x1000);
    return true;
}
/* for a part of a longer step: always done, by the game's version if need be */
void patch(ppu_context* c, Addr material, uint32_t first, int32_t count, Addr rows, uint32_t returnAddress)
{
    if (UNLIKELY(g_rehearsal != 0)) return;                      /* (has its own check) */
    if (LIKELY(!g_checking) && (patchBlock(c, material, first, count, rows) || patchProgram(material, first, count, rows))) return;
    c->gpr[3] = material;
    c->gpr[4] = (uint64_t)(int64_t)(int32_t)first;
    c->gpr[5] = (uint64_t)(int64_t)count;
    c->gpr[6] = rows;
    callFunction(c, func_0025CD40, returnAddress);
}

/* ---- a part ---------------------------------------------------------------------------------------------------- */

PC_INLINE Drawn drawnPart(Addr part, Addr pose)
{
    return Drawn{load32(load32(load32(kDrawnGroup)) + 0x1C), load8(pose + 1), load8(pose + 7) & 15u, load32(part + 4) + 112, load32(kCamera) + 1024, 0};
}

/* What every part gets last (0025B9C8): how far it is faded, its material's parameters, the program if that is new, the mesh */
struct PartEnd {
    Addr material, part, mesh;
    int32_t fade, count;
    bool plain;                                                  /* its mesh is drawn here (0014BCB0); others have their own method */
    MeshSize size;
    PartEnd(Addr m, Addr p) : material(m), part(p), mesh(load32(p + 0xC)), fade((int32_t)load32(m + 0x300)), count((int32_t)load32(m + 0x1E8)),
        plain(load32(load32(load32(p) + 8)) == kPlainMeshCode), size(plain ? mesh : 0) {}
    Addr layout() const { return load32(load32(kDrawnMaterial)) + 512; }
    bool hasMesh() const { return plain && size.indices; }       /* (no triangles: nothing at all) */
    uint32_t most() const { return kConstantBytes + mostParameterBytes(count) + 8 + (hasMesh() ? kVertexBytes + size.bytes() : 0); }

    bool write(ppu_context* c, Commands& out) const
    {
        const Addr pose = load32(part + 0x14);
        if (fade >= 0) out.constant((uint32_t)fade, _mm_setr_ps((float)(load8(pose + 3) & 31) * fromBits(0x3D042108), 0.0f, 0.0f, 1.0f));   /* 1/31 */
        if (hasMesh() && load8(layout()) > 6) return false;
        if (count > 0 && !setParameters(c, out, Parameters{material + 128}, drawnPart(part, pose))) return false;
        if (load8(material + 0x28)) {
            out.words(0x408E4, programPlace(load32(material + 0x24)));
            store8(material + 0x28, 0);
        }
        if (hasMesh()) drawMesh(out, layout(), mesh, size);
        return true;
    }
    /* the new end of the buffer, then the part's own method if it has one */
    void finish(ppu_context* c, Commands& out) const
    {
        if (UNLIKELY(g_rehearsal != 0) && !plain) return;
        out.close();
        if (plain) return;
        c->gpr[3] = part;
        call(c, method(part, 8), 0x0025BAE0);
    }
};

/* 0031BBC8 how much a part glows (its object, its key): the object's own factor by the key, all of them by the scene's */
PC_INLINE float glow(Addr object, int32_t key)
{
    float f = 1.0f;
    if (load8(object + 0x2B8)) f = loadFloat(0x00569280 + 4 * load32(0x007D5F80 + 0x10C));
    const Addr list = load32(object + 0x14) + 496;
    const int32_t n = (int32_t)load32(list + 4);
    Addr entry = load32(list);
    for (int32_t i = 0; i < n; i++, entry += 8)
        if ((int32_t)load32(entry) == key) return f * loadFloat(load32(load32(object + 0x160) + 0x640) + 4 * load32(entry + 4));
    return f;
}

/* 00323E40 the numbers of the constants a plain part gets from its place: material +0x330 .. */
struct PlacedConstants {
    int32_t world, normals, screen, glows;
    explicit PlacedConstants(Addr material) : world((int32_t)load32(material + 0x330)), normals((int32_t)load32(material + 0x334)),
        screen((int32_t)load32(material + 0x338)), glows((int32_t)load32(material + 0x33C)) {}
    Addr glowing(Addr part) const { return glows >= 0 ? load32(load32(part + 4) + 4) : 0; }      /* the object that glows, or 0 */
    uint32_t bytes(Addr part) const { return (world >= 0 ? 72u : 0) + (normals >= 0 ? 56u : 0) + (screen >= 0 ? 72u : 0) + (glowing(part) ? kConstantBytes : 0); }
};

/* 00323E40 all of a plain part: matrices, glow, and what every part gets */
bool drawPlainPart(ppu_context* c, Addr material, Addr part)
{
    const PlacedConstants to(material);
    const PartEnd end(material, part);
    Commands out;
    if (UNLIKELY(!out.open(72 + 56 + 72 + kConstantBytes + end.most()))) return false;
    if (LIKELY(to.world >= 0 || to.normals >= 0 || to.screen >= 0)) {
        Mat4 m;
        if (!partMatrix(part, &m)) return false;
        m.x = w0(m.x); m.y = w0(m.y); m.z = w0(m.z);
        if (to.world >= 0) {
            const Vec rows[4] = {m.x, m.y, m.z, m.pos};
            out.constants((uint32_t)to.world, rows);
        }
        if (to.normals >= 0) {
            Vec rows[3];
            forNormals(m, rows);
            if (!(finite(rows[0]) && finite(rows[1]) && finite(rows[2]))) return false;      /* (the game's fourth numbers are 0 times these) */
            out.constants((uint32_t)to.normals, rows);
        }
        if (to.screen >= 0) {
            const Mat4 screen = loadMat4(kScreenRows);
            const Axes a = ready(screen);
            const Vec none = _mm_mul_ps(screen.pos, zero());     /* (a direction's fourth number is 0: its sign is all that is left) */
            const Vec rows[4] = {flushed(add(rotate(a, m.x), none)), flushed(add(rotate(a, m.y), none)), flushed(add(rotate(a, m.z), none)), flushed(add(rotate(a, m.pos), screen.pos))};
            if (!numbers(rows[0], rows[1], rows[2], rows[3])) return false;
            out.constants((uint32_t)to.screen, rows);
        }
    }
    if (const Addr object = to.glowing(part)) {
        const float f = glow(object, (int32_t)(load16(load32(part + 8)) & 0x7FFu) - 1);
        if (UNLIKELY(f != f)) return false;
        out.constant((uint32_t)to.glows, _mm_setr_ps(f, 0.0f, 0.0f, 1.0f));
    }
    if (!end.write(c, out)) return false;
    end.finish(c, out);
    return true;
}

/* ---- a group of parts with one instance ------------------------------------------------------------------------- */

/* 00299AF8 the values an instance has of its own: +0x138 how many, from +0x54 on {kind, constant, which value}, +0x150 the
 * record they begin in. Kinds 0-5 are constants of the vertex program, 6-11 the same for the fragment program: one to four
 * floats, 2 x 2, 3 x 3. One that the last instance had, too, is left out (never 3 x 3). */
struct InstanceValues {
    Addr at, now, last;                                          /* last: 0 = write them all */
    InstanceValues(Addr table, Addr values, Addr before) : at(table), now(record(values, load32(table + 0x150))), last(before ? record(before, load32(table + 0x150)) : 0) {}
    uint32_t count() const { return load32(at + 0x138); }

    struct Entry { uint32_t kind, index, offset; };
    Entry entry(uint32_t i) const { const Addr e = at + 0x54 + 12 * i; return Entry{load32(e), load32(e + 4), 4 * load32(e + 8)}; }
    bool unchanged(const Entry& e) const
    {
        if (!last) return false;
        const Addr a = now + e.offset, b = last + e.offset;
        switch (e.kind) {
        case 0: case 6: return loadFloat(a) == loadFloat(b);
        case 1: case 7: return loadFloat(a) == loadFloat(b) && loadFloat(a + 4) == loadFloat(b + 4);
        case 2: case 8: return !_mm_movemask_ps(_mm_cmpneq_ps(flushed(loadPoint(a)), flushed(loadPoint(b))));      /* (its vector unit takes denormals as 0) */
        case 5: case 11: return false;
        default: return !_mm_movemask_ps(_mm_cmpneq_ps(flushed(four(a)), flushed(four(b))));
        }
    }
    static Vec four(Addr a) { return _mm_castsi128_ps(swapWords(_mm_loadu_si128((const __m128i*)(vm_base + a)))); }

    enum : uint32_t { kMostBytes = 56 };                         /* of one value */
    uint32_t bytes() const
    {
        uint32_t sum = 0;
        for (uint32_t i = 0, n = count(); i < n; i++) {
            const Entry e = entry(i);
            if (e.kind < 6 && !unchanged(e)) sum += e.kind < 4 ? kConstantBytes : e.kind == 4 ? 40 : 56;
        }
        return sum;
    }

    void write(ppu_context* c, Commands& out) const
    {
        const Addr matrices = 0x007899EC;                        /* where the game puts together 2 x 2 and 3 x 3: +0, +0x20 for vertex, +0x50, +0x70 for fragment programs */
        for (uint32_t i = 0, n = count(); i < n; i++) {
            const Entry e = entry(i);
            if (e.kind > 11 || unchanged(e)) continue;
            const Addr v = now + e.offset;
            if (e.kind < 4) { out.copied(e.index, 1, vm_base + v); continue; }
            Addr rows = v;
            int32_t lines = 1;
            if (e.kind == 4 || e.kind == 10) {
                rows = matrices + (e.kind == 4 ? 0 : 0x50);
                lines = 2;
            } else if (e.kind == 5 || e.kind == 11) {
                rows = matrices + (e.kind == 5 ? 0x20 : 0x70);
                lines = 3;
            }
            for (int32_t k = 0; lines > 1 && k < lines * lines; k++) store32(rows + 16u * (uint32_t)(k / lines) + 4u * (uint32_t)(k % lines), load32(v + 4 * (uint32_t)k));
            if (e.kind < 6) { out.copied(e.index, (uint32_t)lines, vm_base + rows); continue; }
            if (const Addr drawn = load32(kDrawnMaterial)) patch(c, load32(drawn), e.index, lines, rows, 0x0029A110);
        }
    }
};

/* what the engine is told about the parts behind it (hud_places.h) */
void tellHud(ppu_context* c, uint32_t word)
{
    if (word == hud::g_places.last) return;
    Commands out;
    if (UNLIKELY(!out.open(12))) {
        c->gpr[3] = kCommands;
        c->gpr[4] = 3;
        callFunction(c, func_003AA4C0, 0x0025D02C);              /* a new buffer */
        if (!out.open(12)) return;
    }
    out.words(0x80100, THUD_TOKEN);
    put32(out.to, word);
    out.to += 4;
    out.close();
    hud::g_places.last = word;
}

/* 0025CF00 / 0031E090 */
bool drawGroup(ppu_context* c, Addr material, bool lit)
{
    const Addr group = load32(kDrawnGroup), instance = load32(group);
    const uint32_t textures = instance ? load32(material + 0xDC) : 0, values = instance ? load32(material + 0x1C4) : 0;
    if (textures > 64 || values > 256) return false;
    const int32_t screen = lit ? (int32_t)load32(material + 0x304) : -1;
    Commands out;
    if (UNLIKELY(!out.open(12 + 72 + kTextureBytes * textures + InstanceValues::kMostBytes * values + 1))) return false;
    if (lit) {                                                   /* the depths the instance's kind (+0x28) is drawn between */
        if (UNLIKELY(!instance)) return false;
        const Addr depths = 0x00569280 + 8 * load32(instance + 0x28);
        const uint32_t from = load32(depths + 0xC) & 0xFFFF, to = load32(depths + 0x10) & 0xFFFF;
        out.words(0x80314, from << 16 | from);
        put32(out.to, to << 16 | to);
        out.to += 4;
        if (screen >= 0) out.copied((uint32_t)screen, 4, vm_base + kScreenRows);
    }
    if (instance) {
        const Addr own = load32(instance + 0x1C);
        for (uint32_t i = 0; i < textures; i++) {                /* +0x8C {unit, record} */
            const Addr e = material + 0x8C + 8 * i;
            out.texture(load32(e), record(own, load32(e + 4)));
        }
        if (UNLIKELY(g_checking)) {
            out.close();
            c->gpr[3] = material + 140; c->gpr[4] = own; c->gpr[5] = load32(kLastValues); c->gpr[6] = kCommands;
            callFunction(c, func_00299AF8, 0x0025CFC8);
        } else {
            InstanceValues(material + 140, own, load32(kLastValues)).write(c, out);
            out.close();
        }
        store32(kLastValues, own);
    } else {
        out.close();
        store32(kLastValues, 0);
    }

    const Method draw = method(material, 0x1C);
    const bool plain = draw.code == kPlainPartCode && !g_checking;
    const uint32_t wish = hud::onScreen(load32(material + 0x324), draw.code) && !g_checking && !g_rehearsal ? load32(hud::kWish) : 0;      /* 0 at 16:9 */
    const int32_t reach = wish ? (int32_t)load32(hud::kWish + 4) : 0;
    if (UNLIKELY(wish != 0)) hud::g_places.begin();
    for (Addr list = group + 16; list; list = load32(list + 0x30)) {       /* {-> parts, how many, .., +0x30 the next list} */
        for (int32_t i = 0; i < (int32_t)load32(list + 4); i++) {
            const Addr at = load32(list) + 4 * (uint32_t)i;
            const int32_t left = (int32_t)load32(list + 4) - i;
            if (left > 2) prefetch(load32(at + 8));              /* the parts lie anywhere: fetch the next but one, and what the next one points to */
            if (left > 1) {
                const Addr next = load32(at + 4), pose = load32(next + 0x14), mesh = load32(next + 0xC);
                prefetch(pose);
                prefetch(mesh);
                prefetch(mesh + 64);
            }
            if (UNLIKELY(wish != 0)) tellHud(c, hud::g_places.word(load32(at), draw.code, wish, reach));
            if (LIKELY(plain) && LIKELY(drawPlainPart(c, material, load32(at)))) continue;
            c->gpr[3] = material;
            c->gpr[4] = at;
            call(c, draw, 0x0025D02C);
        }
    }
    if (UNLIKELY(wish != 0)) tellHud(c, 0);
    return true;
}

/* ---- a material ------------------------------------------------------------------------------------------------- */

/* 0041AA70, 0041A950 a vertex program: +0 how many instructions (16 bits), +2 where it goes, +4 .. +12 three settings, +0x12
 * where its instructions are, +0x16 how many constants it has of its own, +0x18 their numbers, then their values */
struct VertexProgram {
    Addr at;
    uint32_t instructions, constants;
    explicit VertexProgram(Addr p) : at(p), instructions(load16(p)), constants(load16(p + 0x16)) {}
    uint32_t codeBytes() const { return 8 + 132 * (instructions >> 3) + (instructions & 7 ? 4 + 16 * (instructions & 7) : 0); }
    uint32_t bytes() const { return codeBytes() + 28 + kConstantBytes * constants; }
    /* made: its instructions are ready in a record (material_records.cpp): only a pointer to them goes into the buffer, as an
     * operation for the renderer inside a command that does nothing (ps3_pcr.h). What the chip holds after it is the same */
    void write(Commands& out, const pcr_vprog* made) const
    {
        const uint32_t start = load16(at + 2);
        const uint8_t* code = vm_base + at + load16(at + 0x12);
        if (made) {
            const uint32_t operation[4] = {3, (uint32_t)PCR_OP_VPROG << 24 | 2, (uint32_t)(uintptr_t)made, (uint32_t)((uint64_t)(uintptr_t)made >> 32)};
            out.words(0x40000000 | (2 + 3) << 18 | 0x100, PCR_INLINE_MAGIC);
            memcpy(out.to, operation, 16);
            out.to += 16;
        } else {
            out.words(0x41E9C, start);
            vertex_words(codeBytes());
        }
        for (uint32_t left = made ? 0 : instructions; left;) {   /* the chip takes eight at a time */
            const uint32_t n = left < 8 ? left : 8;
            put32(out.to, n << 20 | 0xB80);
            out.to += 4;
            for (uint32_t k = 0; k < n; k++, code += 16, out.to += 16) copy16(out.to, code);
            left -= n;
        }
        out.words(0x41EA0, start);
        out.words(0x81FF0, load32(at + 4));
        out.words(load32(at + 8), 0x41EF8);
        put32(out.to, load32(at + 12));
        out.to += 4;
        const uint8_t* values = vm_base + at + (((4 * constants & 0x1FFFC) + 39) & ~15u);
        for (uint32_t k = 0; k < constants; k++, values += 16) out.copied(load32(at + 0x18 + 4 * k), 1, values);
    }
};

/* 00196ED0 the part of the picture that is drawn to, 0 .. 1 (the last of the stack of views: {-> size, four edges}) */
struct View { float left, top, right, bottom; bool good; };
PC_INLINE View currentView()
{
    const Addr views = 0x008EE580;
    const int32_t n = (int32_t)load32(views + 4);
    if (n <= 0) return View{0.0f, 0.0f, 1.0f, 1.0f, true};
    const Addr last = load32(views) + 20 * (uint32_t)n - 20, size = load32(last);
    const auto whole = [](Addr a) { return (float)(int32_t)load32(a); };
    const float w = whole(size), h = whole(size + 4);
    if (w == 0.0f || h == 0.0f) return View{0.0f, 0.0f, 0.0f, 0.0f, false};
    return View{whole(last + 4) / w, whole(last + 8) / h, whole(last + 12) / w, whole(last + 16) / h, true};
}

/* what 0025E418 writes */
struct MaterialBegin {
    Addr material, fragment;
    VertexProgram vertex;
    int32_t whole, halves;                                       /* constants for the view: in one, in two */
    static Addr programOf(Addr p) { const uint32_t offset = load32(p + 0x10); return offset ? p + offset : 0; }
    explicit MaterialBegin(Addr m) : material(m), fragment(load32(m + 0x1C)), vertex(programOf(load32(m + 0x14))),
        whole((int32_t)load32(m + 0x308)), halves((int32_t)load32(m + 0x30C)) {}
    uint32_t bytes() const { return vertex.bytes() + 60 + (whole >= 0 ? kConstantBytes : 0) + (halves >= 0 ? 2 * kConstantBytes : 0); }
};

bool beginMaterial(const ppu_context* c, Addr material)
{
    if (!load32(load32(material + 0x14) + 0x10)) return false;   /* (no vertex program: the game would take what stands at 0) */
    const MaterialBegin b(material);
    View view = {0.0f, 0.0f, 0.0f, 0.0f, true};
    if (b.whole >= 0 || b.halves >= 0) view = currentView();
    Commands out;
    if (UNLIKELY(!view.good || !out.open(b.bytes() + 4))) return false;      /* (the game asks for up to four bytes more) */
    const Addr copy = load32(material + 0x24), copies = load32(kPrograms);
    if (LIKELY(!g_rehearsal)) material_begun(material);
    b.vertex.write(out, vertex_record(c, b.vertex.at));

    /* 0041B030 the fragment program: +4, +6 a bit each for ten textures, +8 its settings, +0xC where it is */
    const int32_t registers = (int32_t)(load32(material + 0x40) + load32(material + 0x44));
    const uint32_t control = (load32(b.fragment + 8) & 0xFFFFFF) | (registers > 47 ? 0x30000000 : (uint32_t)registers << 24);
    out.words(0x408E4, begun_program(c, b.fragment));
    out.words(0x41D60, control);
    put32(out.to, 0x280B40);
    out.to += 4;
    const uint32_t high = load16(b.fragment + 4), low = load16(b.fragment + 6);
    for (uint32_t k = 0; k < 10; k++, out.to += 4) put32(out.to, (high >> k & 1) << 4 | (low >> k & 1));

    const float width = (view.right - view.left) * 0.5f, height = (view.bottom - view.top) * -0.5f;
    const float middleX = (view.right + view.left) * 0.5f, middleY = fused(view.bottom + view.top, -0.5f, 1.0f);
    if (b.whole >= 0) out.constant((uint32_t)b.whole, _mm_setr_ps(width, height, middleX, middleY));
    if (b.halves >= 0) {
        out.constant((uint32_t)b.halves, _mm_setr_ps(width, height, 0.5f, 0.5f));
        out.constant(load32(material + 0x310), _mm_setr_ps(middleX, middleY, 0.5f, 0.5f));
    }
    if (copy >= copies && copy < copies + kProgramBytes) store32(material + 0x24, 0);      /* a copy of an earlier frame */
    store8(material + 0x28, 0);
    store32(b.fragment + 8, control);
    out.close();
    return true;
}

/* 00260C10 the groups of a material, one after the other. A group: +0 its instance (below 0: a mark, see below), +8 the next
 * one, +0x10 its lists of parts {-> parts, how many, .., the next list}, +0x50 the list that is filled. Drawn groups are
 * emptied for the next frame; one that is empty already goes away. */
/* 0025AA18, 003D6130 the formats of the 16 inputs of the vertex program ({which, bytes from one vertex to the next, size and type}
 * for those that are used; the others get "none"), in one command: the game writes one for each. And the vertex cache's mark if
 * someone wants it (+0x7D4). false = declined */
PC_INLINE bool setFormats(Addr material)
{
    static const Addr kState = 0x00906490;
    enum : uint32_t { kFormats = 0x1740, kNone = 2, kUnits = 16 };
    const Addr kind = load32(material + 8);
    const int32_t many = (int32_t)load32(kind + 0x50);
    const uint32_t count = (uint32_t)many & 0xFF;
    if (UNLIKELY(count > kUnits)) return false;
    uint32_t value[kUnits];
    for (uint32_t& v : value) v = kNone;
    const Addr list = load32(kind + 0x4C);
    for (uint32_t i = 0; many > 0 && i < count; i++) {
        const uint32_t e = load32(list + 4 * i), unit = e >> 16;
        if (UNLIKELY(unit >= kUnits)) return false;
        value[unit] = e & 0xFFFF;
    }
    const bool mark = load32(kState + 0x7D4) != 0;
    Commands out;
    if (UNLIKELY(!out.open(4 + 4 * kUnits + 8))) return false;
    if (many > 0) {
        put32(out.to, kUnits << 18 | kFormats);
        out.to += 4;
        for (uint32_t k = 0; k < kUnits; k += 4) {
            _mm_storeu_si128((__m128i*)out.to, swapWords(_mm_loadu_si128((const __m128i*)(value + k))));
            out.to += 16;
        }
    }
    if (mark) {
        out.words(0x41FC0, 0);
        store32(kState + 0x7D4, 0);
    }
    out.close();
    return true;
}

/* WATER in the mask of the temporal methods (ps3emu/title_camera.h, PS3_PC_WATER_MASK). Of the game's kinds of water material the others draw into a
 * picture of their own (what is seen in the water, the lamps on it); this one lays it into the scene, behind all solid things and
 * lamps, with the depth of a surface and without a stencil test (0xBA040 turned it off). Around it the test is on, always passes and
 * writes the one bit; what the test does when it passes (replace) stands since the picture's begin (0xBA628), and whoever wants a test
 * behind it sets one of his own. */
static const Addr kWaterSurface = 0x007259C8;                   /* its table of methods */
inline int waterMask()
{
    const char* e = getenv("PS3_PC_WATER_MASK");                 /* (how much is the engine's affair, port/camera_view.cpp; here: more than 0?) */
    if (!e || !*e) return TITLE_STENCIL_WATER;
    for (; *e && *e != '-'; e++) if (*e >= '1' && *e <= '9') return TITLE_STENCIL_WATER;
    return 0;
}
const int s_waterMask = waterMask();
const volatile uint32_t* s_temporal;                             /* the engine's: a temporal method runs */
bool s_temporalAsked;
__attribute__((cold, noinline)) void findTemporal()
{
    s_temporalAsked = true;
    const pc_city_host* const h = pc_city_host_table();
    if (h && h->size >= offsetof(pc_city_host, movers) + sizeof h->movers) s_temporal = h->movers;
}
PC_INLINE uint32_t waterBit(Addr material)
{
    if (LIKELY(load32(material) != kWaterSurface) || !s_waterMask || g_checking) return 0;
    if (UNLIKELY(!s_temporalAsked)) findTemporal();
    return s_temporal && *s_temporal ? (uint32_t)s_waterMask : 0;
}

struct Groups {
    ppu_context* c;
    Addr material;
    Addr buffer() const { return load32(kCommandBuffer); }
    void run(void (*translated)(ppu_context*), uint32_t returnAddress, uint32_t a, uint32_t b = 0, uint32_t d = 0, uint32_t e = 0) const
    {
        c->gpr[3] = a; c->gpr[4] = b; c->gpr[5] = d; c->gpr[6] = e;
        callFunction(c, translated, returnAddress);
    }

    /* a mark: the place of a command that is filled in later, when it is known whether what follows can be seen; the numbers
     * count down from -1, the camera has a list of 80 bytes each at +0x700 */
    void mark(int32_t number) const
    {
        run(func_0025B920, 0x00260FD4, material);
        if (load32(kCommands + 8) + 4 > load32(kCommands + 4)) run(func_003AA4C0, 0x00261070, kCommands, 1);
        const Addr now = load32(kCommands + 8);
        store32(load32(load32(kCamera) + 0x700) + 80 * ~(uint32_t)number + 0x38, now);
        store32(kCommands + 8, now + 4);
        store32(now, 0);
        if (!load8(material + 0x29)) return;
        run(func_004198F0, 0x0026104C, buffer(), 0x207, 0, 0xFF);
        store8(0x00906490 + 0x8FC, 0);
    }
    void stencilTest(uint32_t on) const                          /* front and back */
    {
        run(func_0041BE80, 0x00261090, buffer(), 0x328, on);
        run(func_0041BE80, 0x00261090, buffer(), 0x348, on);
    }
    void draw() const
    {
        const Method m = method(material, 0x18);
        const bool lit = m.code == 0x0031E090;
        if (LIKELY(!g_checking) && (lit || m.code == 0x0025CF00) && LIKELY(drawGroup(c, material, lit))) return;
        c->gpr[3] = material;
        call(c, m, 0x00260EDC);
    }
};

bool drawGroups(ppu_context* c, Addr material)
{
    const Groups g = {c, material};
    /* the screen's matrix, with all of it moved a little to the front if the material wants that (+0x38) */
    const int32_t screen = (int32_t)load32(material + 0x304);
    Mat4 m = {};
    if (screen >= 0) {
        m = loadMat4(load32(kCamera) + (load8(material + 0x2B4) ? 384 : 304));
        const Vec forward = flushed(loadVec(material + 0x30));
        if (_mm_movemask_ps(_mm_cmpneq_ps(forward, zero()))) {
            if (!finite(forward) || !finite(m.x) || !finite(m.y) || !finite(m.z) || !finite(m.pos)) return false;
            const Vec move = _mm_blend_ps(_mm_setr_ps(0, 0, 0, 1), forward, 4);
            const auto nearer = [&](Vec row) { return flushed(mulAdd(move, lane<3>(row), w0(add(row, zero())))); };
            m = Mat4{nearer(m.x), nearer(m.y), nearer(m.z), nearer(m.pos)};
        }
    }
    StackFrame f(c, 16 + 64);
    const Addr walk = f.room(), rows = walk + 16;                /* walk: {-> the next group, the walk that was there before} */

    if (UNLIKELY(!setFormats(material))) g.run(func_0025AA18, 0x00260C70, material);
    if (load32(load32(material + 8) + 0x40)) g.run(func_0014BA50, 0x00260C8C, material);
    const bool once = load32(load32(material + 8) + 4) & 1;      /* (a setting that is off for this material) */
    if (once) g.run(func_0041BE80, 0x00261090, g.buffer(), 0x183C, 0);
    const uint32_t water = waterBit(material);
    if (UNLIKELY(water != 0)) {
        g.stencilTest(1);
        g.run(func_004198F0, 0x0026104C, g.buffer(), 0x207, water, 0xFF);
    }
    g.run(func_00419860, 0x00260CB8, g.buffer(), load8(material + 0x29) | water);
    store32(kLastValues, 0);
    if (screen >= 0) {
        storeVec(rows, m.x); storeVec(rows + 16, m.y); storeVec(rows + 32, m.z); storeVec(rows + 48, m.pos);
        g.run(func_0041AF30, 0x00260E3C, g.buffer(), (uint32_t)screen, rows);
    }

    const Addr walks = 0x009B6B8C;                               /* all walks: whoever takes a group away moves those that stand on it */
    store32(walk + 4, load32(walks));
    store32(walk, load32(kDrawnMaterial) + 8);
    store32(walks, walk);
    for (;;) {
        const Addr group = load32(load32(walk));
        store32(walk, group + 8);
        if (!group) break;
        if (const Addr next = load32(group + 8)) {               /* they lie anywhere */
            prefetch(next);
            prefetch(next + 64);
        }
        if (!load32(group + 0x14)) {
            g.run(func_000B0720, 0x00260FC4, load32(kCamera) + 896, load32(kDrawnMaterial), group);
            continue;
        }
        const int32_t instance = (int32_t)load32(group);
        if (LIKELY(instance >= 0)) {
            prefetch(load32(group + 0x10));
            store32(kDrawnGroup, group);
            g.draw();
        } else {
            g.mark(instance);
        }
        store32(group + 0x14, 0);
        store32(group + 0x50, group + 0x10);
        store32(group + 0x40, 0);
    }
    g.run(func_00419860, 0x00260F24, g.buffer(), 0);
    if (UNLIKELY(water != 0)) g.stencilTest(0);
    if (once) g.run(func_0041BE80, 0x00260F40, g.buffer(), 0x183C, 1);
    g.run(func_00115C58, 0x00260F4C, 0x008E3880);
    g.run(func_004843A0, 0x00260F58, walk);
    return true;
}

}   /* namespace */

/* 0025B9C8 what every part gets last (material, draw: {part, ..}) */
bool part_finish(ppu_context* c)
{
    const PartEnd end(argInt(c, 3), load32(argInt(c, 4)));
    Commands out;
    if (UNLIKELY(!out.open(end.most())) || !end.write(c, out)) return false;
    end.finish(c, out);
    return true;
}

/* 00323E40 a plain part (material, draw) */
bool part_draw_plain(ppu_context* c) { return drawPlainPart(c, argInt(c, 3), load32(argInt(c, 4))); }

/* 0029B460 a material's parameters (they, the instance's values, a byte, flags, the object's colours, the scene, the last
 * texture, the buffer) */
bool part_set_parameters(ppu_context* c)
{
    const Parameters p = {argInt(c, 3)};
    const Drawn d = {argInt(c, 4), argInt(c, 5) & 0xFF, argInt(c, 6), argInt(c, 7), argInt(c, 8), argInt(c, 9)};
    if (UNLIKELY(argInt(c, 10) != kCommands)) return false;
    if (d.lastTexture) {                                         /* it is changed on the way: nothing after that may decline */
        for (int32_t i = 0, n = p.count(); i < n; i++) {
            const uint32_t kind = p.kind(i);
            if (kind != 4 && kind != 8 && kind != 10) return false;
        }
    }
    Commands out;
    if (UNLIKELY(!out.open(mostParameterBytes(p.count()) + 1)) || !setParameters(c, out, p, d)) return false;
    out.close();
    return true;
}

/* 002995F0 a plain mesh (layout, mesh, the buffer) */
bool mesh_draw(ppu_context* c)
{
    const Addr layout = argInt(c, 3), mesh = argInt(c, 4);
    if (UNLIKELY(argInt(c, 5) != kCommands || load8(layout) > 6)) return false;
    const MeshSize size(mesh);
    Commands out;
    if (UNLIKELY(!out.open(kVertexBytes + size.bytes()))) return false;
    drawMesh(out, layout, mesh, size);
    out.close();
    return true;
}

/* 00299AF8 an instance's values (their table, the values, the last instance's or 0, the buffer) */
bool instance_set_values(ppu_context* c)
{
    const InstanceValues v(argInt(c, 3), argInt(c, 4), argInt(c, 5));
    Commands out;
    if (UNLIKELY(argInt(c, 6) != kCommands || v.count() > 256 || !out.open(InstanceValues::kMostBytes * v.count() + 1))) return false;
    v.write(c, out);
    out.close();
    return true;
}

/* 0025CF00 a group of parts (material); 0031E090 the same with depths and the screen's matrix before it */
bool group_draw(ppu_context* c) { return drawGroup(c, argInt(c, 3), false); }
bool group_draw_lit(ppu_context* c) { return drawGroup(c, argInt(c, 3), true); }

/* 00260C10 all groups of a material (material) */
bool material_draw(ppu_context* c) { return drawGroups(c, argInt(c, 3)); }

/* 0025E418 a material's programs and view */
bool material_begin(ppu_context* c) { return beginMaterial(c, argInt(c, 3)); }

/* 0025CD40 constants that are written into the fragment program (material, first, how many, rows) */
bool program_patch(ppu_context* c)
{
    const Addr material = argInt(c, 3), rows = argInt(c, 6);
    const uint32_t first = argInt(c, 4);
    const int32_t count = (int32_t)argInt(c, 5);
    if (LIKELY(!g_rehearsal) && patchBlock(c, material, first, count, rows)) return true;
    return patchProgram(material, first, count, rows);
}

/* 0025BB90 one row of them (material, which, four floats in f1 .. f4). As in the game, f1 .. f4 become floats first. The way of
 * the PS3 stays the game's version */
bool program_patch_row(ppu_context* c)
{
    if (UNLIKELY(g_rehearsal != 0)) return false;
    uint32_t values[1][4];
    for (int k = 0; k < 4; k++) values[0][k] = bitsOf((float)c->fpr[1 + k]);
    const Addr material = argInt(c, 3);
    if (!patch_block(c, material, argInt(c, 4), 1, values)) return false;
    c->gpr[3] = load32(material + 0x24);
    return true;
}

/* ---- for the check: how many bytes of commands a call writes; *last: nothing else writes after them ------------- */
uint32_t part_command_bytes(Addr material, Addr part, bool placed, bool* last)
{
    const PartEnd end(material, part);
    *last = end.plain;
    uint32_t bytes = placed ? PlacedConstants(material).bytes(part) : 0;
    if (end.fade >= 0) bytes += kConstantBytes;
    if (end.count > 0) bytes += parameterBytes(Parameters{material + 128}, drawnPart(part, load32(part + 0x14)));
    if (load8(material + 0x28)) bytes += 8;
    if (end.hasMesh()) bytes += mesh_command_bytes(end.layout(), end.mesh);
    return bytes;
}
uint32_t parameter_command_bytes(const ppu_context* at)
{
    return parameterBytes(Parameters{argInt(at, 3)}, Drawn{argInt(at, 4), argInt(at, 5) & 0xFF, argInt(at, 6), argInt(at, 7), argInt(at, 8), argInt(at, 9)});
}
uint32_t mesh_command_bytes(Addr layout, Addr mesh)
{
    const uint32_t bytes = 8u * load8(layout) + MeshSize(mesh).bytes();
    return bytes < kVertexBytes ? (uint32_t)kVertexBytes : bytes;
}
uint32_t instance_command_bytes(const ppu_context* at) { return InstanceValues(argInt(at, 3), argInt(at, 4), argInt(at, 5)).bytes(); }
uint32_t material_command_bytes(Addr material) { return load32(load32(material + 0x14) + 0x10) ? MaterialBegin(material).bytes() : 0; }
/* where the program that 0025CD40 writes into is, or will be; 0 = nowhere */
Addr patched_program(Addr material, uint32_t* bytes)
{
    *bytes = load32(load32(material + 0x1C));
    return load8(material + 0x28) ? load32(material + 0x24) : trialCopy(*bytes);
}

}   /* namespace game */
