/* What a view draws of a character: its pieces, each a mesh and the matrices of some joints.
 *
 * On the PS3 the main thread packed every piece into a job (0x3E0400: a stream of commands, a list of 14 to 50 places in memory, a
 * gap in the command buffer that the graphics chip waited at), and an SPU unpacked, skinned and sorted out its triangles. On a PC
 * the graphics card does that from a mesh that is kept (natives/spu/j2e6aac_gpu.h), and all that is new in a picture are the matrices.
 * So a piece whose mesh is there is sent from here at once: a few numbers and its matrices. No job, no gap, no thread to
 * wake, and no room needed in the queue of jobs (when that was nearly full, the game left the whole character out).
 *
 * All pieces of a character or none: is there one whose mesh has to be made first, or of a kind not known here, the game's own
 * version packs its jobs as ever, and one of the helper threads makes the mesh.
 *
 * THE POSE IS FINISHED when a piece is drawn, and nobody touches it before the piece's job is done. One frame of the game (00192C90):
 *   00287058  the pass over all objects. Only here poses are made: 000282C8 takes the older of an object's two poses and starts the animation
 *             job for it (003F6FB8, its only caller), and the object is not done before that job is (000285A0). The pass ends when all objects
 *             are done and the ring of the animation jobs is empty (00401628). Then the physics may move whole poses (00202068), still inside.
 *   0024B2B0  the draw, and with it every call of 0014D858
 *   001164E8  waits for the jobs of the pieces; then the next frame begins
 * So the matrices copied here are those that the job would read.
 *
 *   PS3_PC_SKIN_MAIN=1   turns it on; unset: every piece is a job, until a run with the check says "clean"
 *   PS3_PC_MAIN1_CHECK=1 every piece is a job, and the job says whether it draws with the matrices that were seen here (lines [skin]:
 *                        ../spu/j2e6aac_gpu.h, the check) */
#include "../spu/skin_main.h"
#include "game_functions.h"
#include "scene_nodes.h"

namespace game {
namespace {

static const Addr kMaterial = 0x008E7250;                        /* what the material that is drawn says about pieces (Material) */
static const Addr kJobs = 0x008E4190;                            /* where jobs go: +0x10 the command buffer with the gaps (0 = the usual one), +0x14 = 1 other gaps */
static const Addr kCommandBuffer = 0x009689A4;                   /* -> the buffer {begin, end, now, ..} */
static const Addr kNoBlend = 0x0076FEDC;                         /* a float: no way between two meshes */

enum { kMostPieces = 48 };
enum : uint32_t { kMostBytes = 16 * 8 + 4 * SKIN_MAIN_WORDS };   /* a piece's in the command buffer */

/* The commands of the two kinds of pieces there are, as the material names them: {command, operand}. What they do in the job: j2e6aac_stream.h */
constexpr uint16_t kPicture[] = {0x0400, 0x0600, 0x0800, 0x0A00, 0x0A10, 0x0A20, 0x0C00, 0x0E00, 0x1800, 0x1900, 0x1F00, 0x2107, 0x2500, 0x2700, 0x2A10, 0x2A20, 0};
constexpr uint16_t kShadow[] = {0x0400, 0x0600, 0x0800, 0x0A00, 0x0C00, 0x0E00, 0x1800, 0x1900, 0x1F00, 0x2101, 0x2500, 0x2600, 0x2700, 0x2A10, 0};
enum : uint16_t { kBlendMeshes = 0x15, kOffsets = 0x1A };        /* two more, which do nothing without a second mesh or offsets */

struct Material {
    Addr at = kMaterial;
    uint64_t flags() const { return load64(at); }
    Addr format() const { return load32(at + 0x08); }            /* +0 how indices are packed, +8 -> the layout of the vertices going out */
    Addr attributes() const { return load32(at + 0x0C); }        /* 16 bytes: what each vertex input is; 16 bytes: offsets */
    Addr commands() const { return load32(at + 0x10); }
    uint32_t lod() const { return load32(at + 0x38); }

    /* 1 a piece for the picture, 0 one for a shadow map, -1 something else */
    int kind() const
    {
        if (!commands()) return -1;
        const bool noBlend = load32(at + 0x3C) == load32(kNoBlend);
        uint32_t n = 0;
        bool picture = true, shadow = true;
        for (Addr from = commands();; from += 2) {
            const uint16_t v = load16(from);
            if (v >> 8 == kOffsets || (v >> 8 == kBlendMeshes && noBlend)) { if (from - commands() > 64) return -1; continue; }
            picture = picture && v == kPicture[n];
            shadow = shadow && v == kShadow[n];
            if (!picture && !shadow) return -1;
            n++;
            if (!v) return picture;
        }
    }
    /* nothing asked for that the two kinds do not have? */
    bool plain() const
    {
        const uint64_t f = flags();
        return load8(format()) == 0 && (f & 0x71) && !((f & 4) && (load32(at + 0x28) | load32(at + 0x2C))) && !load32(at + 0x4C) &&
               load32(kJobs + 0x14) != 1;
    }
};

/* One piece of the mesh's file, 48 bytes: +0 its vertex streams, 8 bytes each, +4 its triangles, 16 bytes a level of detail, +0xC what
 * moves its vertices, 48 bytes a level, +0x21 the first stream of the packed ones, +0x24 how many vertices, 8 bytes a level, +0x28 the
 * layout of the packed vertices */
bool readPiece(Addr piece, const Material& m, int picture, uint32_t lod, skin_main_piece* to)
{
    const Addr streams = load32(piece), triangles = load32(piece + 0x04) + 16 * lod, skin = load32(piece + 0x0C) + 48 * lod;
    const Addr vertices = load32(piece + 0x24) + 8 * lod;
    if (!streams || !load32(piece + 0x04) || !load32(piece + 0x0C) || !load32(piece + 0x24)) return false;
    if (load16(vertices + 4) || load32(skin + 0x1C)) return false;       /* vertices left out, a second set of weights */
    to->picture = picture;
    to->vertices = (uint32_t)load16(vertices) + load16(vertices + 2);
    to->triangles = load16(triangles);
    to->indices = load32(triangles + 8);
    to->layout_out = load32(m.format() + 8);
    to->layout_in = load32(piece + 0x28);
    to->kinds = load32(skin + 0x0C); to->kinds_size = load16(skin);
    to->shared = load32(skin + 0x10); to->shared_size = load16(skin + 2);
    to->each = load32(skin + 0x14); to->each_size = load16(skin + 4);
    to->weights = load32(skin + 0x18); to->weights_size = load16(skin + 6);
    for (uint32_t k = 0; k < 3; k++) to->packed[k] = k && !picture ? 0 : load32(streams + 8 * (load8(piece + 0x21) + k));
    to->attributes = m.attributes();
    to->runs = load32(skin + 0x20); to->run_count = load16(skin + 8);
    return true;
}

PC_INLINE void put32(uint8_t* to, uint32_t v) { v = __builtin_bswap32(v); memcpy(to, &v, 4); }

/* The vertex inputs that are not skinned (colours, places in the textures): the chip reads them from the mesh's file as it is */
uint8_t* setPlainInputs(uint8_t* to, Addr piece, Addr attributes)
{
    const Addr streams = load32(piece);
    for (uint32_t a = 0; a < 16; a++) {
        const uint8_t is = load8(attributes + a);
        if (is < 0xF0) continue;
        put32(to, 0x00040000 | (0x1680 + 4 * a));
        put32(to + 4, load32(streams + 8 * (is & 7) + 4) + load8(attributes + 16 + a));
        to += 8;
    }
    return to;
}

struct Batch {
    skin_main_draw draw[kMostPieces];
    Addr piece[kMostPieces];
    uint32_t count;
    Addr buffer, from;                                           /* the command buffer, and where it goes on */
    alignas(16) uint8_t place[64];                               /* the matrix of a thing without joints */
    void drop() { for (uint32_t k = 0; k < count; k++) skin_main_drop(&draw[k]); }
};
Batch s_batch;                                                   /* the main thread's */

/* its joints' matrices: of the newer of its owner's two poses; 0: it has none */
PC_INLINE Addr jointsOf(Addr part)
{
    if (!(load16(load32(part + 0x0C) + 6) & 0x100)) return 0;
    const Addr owner = load32(load32(part + 4) + 4);
    return load32(owner + 400 + 96 * load32(owner + 0x188) + 0x48);
}

/* What is there to send of a part: all its pieces into the batch, their meshes held. kAll, or why its jobs have to do it (SKIN_LEFT_*; the
 * batch is empty then, and nothing has changed) */
enum { kAll = -1 };
int gather(Addr part, const Material& m, Batch& b)
{
    const Addr mesh = load32(part + 0x0C), pieces = load32(mesh + 52);
    const int32_t count = (int32_t)load32(mesh + 56);
    const int picture = m.kind();
    b.count = 0;
    if (picture < 0) return SKIN_LEFT_COMMANDS;
    if (count > kMostPieces || !m.plain()) return SKIN_LEFT_FORM;
    if (count <= 0) return kAll;

    const Addr other = load32(kJobs + 0x10);
    b.buffer = other ? other : load32(kCommandBuffer);
    b.from = load32(b.buffer + 8);
    const uint32_t most = (uint32_t)count * kMostBytes;
    if (UNLIKELY((uint64_t)b.from + most > load32(b.buffer + 4) || !plainPages(b.from, most))) return SKIN_LEFT_ROOM;

    skin_main_piece p;
    p.matrices = jointsOf(part);
    p.matrix = 0;
    if (!p.matrices) {
        if (UNLIKELY(load16(mesh + 6) & 0x100)) return SKIN_LEFT_FORM;           /* (joints, but no pose yet) */
        Mat4 at;
        if (!partMatrix(part, &at)) return SKIN_LEFT_FORM;
        const Vec rows[4] = {at.x, at.y, at.z, at.pos};
        for (int k = 0; k < 4; k++) _mm_store_si128((__m128i*)(b.place + 16 * k), swapWords(_mm_castps_si128(rows[k])));
        p.matrix = b.place;
    }
    const uint32_t lod = m.lod();
    for (; b.count < (uint32_t)count; b.count++) {
        const Addr piece = pieces + 48 * b.count;
        if (readPiece(piece, m, picture, lod, &p) && skin_main_find(&p, &b.draw[b.count])) { b.piece[b.count] = piece; continue; }
        b.drop();
        b.count = 0;
        return SKIN_LEFT_MESH;
    }
    return kAll;
}

/* where the first matrix of a piece lies: its job knows it by that (0: it has no joints) */
Addr firstMatrix(Addr piece, uint32_t lod, Addr joints)
{
    const Addr skins = load32(piece + 0x0C), skin = skins + 48 * lod, runs = joints && skins ? load32(skin + 0x20) : 0;
    for (uint32_t k = 0, all = runs ? load16(skin + 8) : 0; k < all; k++)
        if (load16(runs + 4 * k + 2)) return joints + 64 * load16(runs + 4 * k);
    return 0;
}

}   /* namespace */

/* 0014D858 (part) draws one of a character's parts: +4 its owner, +0xC the mesh, +0x14 where it is, when it has no joints */
bool character_draw(ppu_context* c)
{
    if (UNLIKELY(!mainThread(c)) || UNLIKELY(g_checking) || !skin_main_on()) return false;
    const Material m;
    Batch& b = s_batch;
    if (gather(argInt(c, 3), m, b) != kAll) return false;
    if (!b.count) return true;

    uint8_t* to = vm_base + b.from;
    for (uint32_t k = 0; k < b.count; k++) {
        to = setPlainInputs(to, b.piece[k], m.attributes());
        const uint32_t list = skin_main_send(&b.draw[k]);
        if (UNLIKELY(!list)) continue;                           /* (no memory for a list: this piece is missing in this picture) */
        uint32_t token[SKIN_MAIN_WORDS];
        skin_main_token(list, token);
        memcpy(to, token, sizeof token);
        to += sizeof token;
    }
    const uint32_t bytes = (uint32_t)(to - (vm_base + b.from));
    if (bytes) storedPages(b.from, bytes);
    store32(b.buffer + 8, b.from + bytes);
    return true;
}

/* The check: what character_draw would do with this call is noted, piece by piece; the game's version has to run after it. It must see
 * every call, whichever version of the caller runs (main_thread.cpp): each job asks for its note. */
void character_note(const ppu_context* c)
{
    if (!skin_main_able()) return;
    const Addr part = argInt(c, 3), mesh = load32(part + 0x0C), pieces = load32(mesh + 52);
    const Material m;
    Batch& b = s_batch;
    const int why = mainThread(c) ? gather(part, m, b) : SKIN_LEFT_THREAD;
    if (why == kAll) {
        for (uint32_t k = 0; k < b.count; k++) skin_main_note(&b.draw[k]);
        return;
    }
    const Addr joints = jointsOf(part);
    for (int32_t k = 0, count = (int32_t)load32(mesh + 56); k < count; k++) skin_main_left(why, firstMatrix(pieces + 48 * (uint32_t)k, m.lod(), joints));
}

}   /* namespace game */
