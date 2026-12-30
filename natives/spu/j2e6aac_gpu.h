/* Character pieces drawn by the graphics card (docs/SKINNING.md). Included by jobmod_2e6aac472eee.c.
 *
 * The job's input holds a whole piece: packed vertices, plain indices, bones and weights per vertex, this frame's matrices. All
 * but the matrices are the same every frame. So the first job of a piece makes a mesh from them, once; every job after it
 * finds the mesh by its content and sends the graphics card a draw list: the mesh, the matrices, one draw. The list's number
 * goes into the gap the main thread left in the command buffer, where the job's own draw commands would have gone. Nothing is
 * unpacked, skinned, tested or written to video memory.
 *
 *   gpu_draw     1. reads the command stream: does it ask only for what the card can do, with formats known here?
 *                2. looks the mesh up, or makes it
 *                3. sends the list and fills the gap
 *                Until 3 nothing has changed: the job can still go its own way.
 *
 * THREE WAYS IN
 *   skin_main_*  the main thread itself, at the moment a piece is to be drawn, when its mesh is there already (skin_main.h): no job
 *   skin_direct  a job on the game's memory (njob.h). The game describes the input as a list of 14 to 50 pieces: the mesh's arrays lie
 *                where the level's data does, only the commands, the view and the matrices are new. Nothing is gathered (15 KB a
 *                job on the average), and a mesh that was here before is not read again: the places of its arrays and a few of
 *                their bytes say which one it is. All of its bytes are asked again every KNOWN_AGAIN-th time.
 *                It draws, or hands the job back untouched; there is no skinning on the CPU in it.
 *   start_job    inside the translated job, with the input in local store: what skin_direct hands back, everything with
 *                PS3_PC_SKIN_JOB=0, and the comparison.
 *
 * PS3_PC_GPUSKIN=1         on (off without it)
 * PS3_PC_GPUSKIN_SHADOW=0  only the picture's pieces; the shadow maps' stay with the job
 * PS3_PC_SKIN_FORMS=0      only bent pieces culled on one side, as most are; those seen from both sides, those without bones and those without
 *                          tangents stay with the job
 * PS3_PC_PLACE_MV=0        pieces without bones have the camera's motion vectors only, as if they stood still
 * PS3_PC_GPUSKIN_VERIFY=1  the job works as ever and draws; what the card would make of the piece is computed beside it and
 *                          compared. Changes nothing, also while jobs are recorded or replayed.
 * PS3_PC_SKIN_JOB=0        no job on the game's memory: each is started, and its input copied, as on the PS3
 * PS3_PC_SKIN_MAIN=1       pieces whose mesh is there are drawn by the main thread itself. Off until a run with PS3_PC_MAIN1_CHECK=1 says
 *                          "clean" (docs/SKINNING.md)
 * A line [skin] in the log every 16384 pieces.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "ps3emu/pc_stats.h"
#include "ps3emu/ps3_pcr.h"
#include "draw_job.h"
#include "skin_main.h"
#include "spu_coherency.h"

extern uint8_t* vm_base;
extern unsigned char* g_spu_coh_bitmap;                     /* a bit per 128-byte line: some thread reserves it (or did) */

enum { GPU_PICTURE, GPU_SHADOW, GPU_KINDS };                /* position, normal, tangent; position only */
enum { STAYS_OTHER_STREAM, STAYS_FORMAT, STAYS_MESH, STAYS_GAP, STAYS_REFUSED, STAYS_SHADOW, STAYS_MEMORY, STAYS_RENDERER, STAYS_N };
static const char* const STAYS_NAME[STAYS_N] = { "other commands", "other formats", "mesh not possible", "gap in the command buffer",
                                                 "list refused", "shadow pieces switched off", "no memory",
                                                 "renderer without draw lists or without its own vertex conversion" };

static int s_gpu, s_gpu_shadow = 1, s_gpu_verify, s_gpu_forms = 1, s_gpu_place = 1;
static uint64_t *s_stat_card, *s_stat_cpu, *s_stat_meshes, *s_stat_mb;
static uint64_t s_pieces, s_drawn[GPU_KINDS], s_stays[STAYS_N], s_made, s_direct, s_main, s_both_sides, s_rigid;

__attribute__((constructor)) static void gpu_switches(void)
{
    const char* e = getenv("PS3_PC_GPUSKIN");
    s_gpu = !(e && *e == '0');
    e = getenv("PS3_PC_GPUSKIN_SHADOW");
    s_gpu_shadow = !(e && *e == '0');
    e = getenv("PS3_PC_GPUSKIN_VERIFY");
    s_gpu_verify = e && *e == '1';
    e = getenv("PS3_PC_SKIN_FORMS");
    s_gpu_forms = !(e && *e == '0');
    e = getenv("PS3_PC_PLACE_MV");
    s_gpu_place = !(e && *e == '0');
    pc_switch_add("PS3_PC_GPUSKIN", "Characters", "the graphics card skins the characters", s_gpu, NULL);
    s_stat_card = pc_stat_slot("Characters", "pieces on the card", "drawn from a mesh and this frame's bones", PC_STAT_COUNT);
    s_stat_cpu = pc_stat_slot("Characters", "pieces on the CPU", "skinned by the job", PC_STAT_COUNT);
    s_stat_meshes = pc_stat_slot("Characters", "meshes", "pieces kept for the card", PC_STAT_LEVEL);
    s_stat_mb = pc_stat_slot("Characters", "mesh memory (MB)", "main memory they take", PC_STAT_LEVEL);
}

/* ---- the input ---------------------------------------------------------------------------------------------------- */
/* The commands name everything by its offset in the input. Its parts, in this order, are one in local store or many in main memory. */
typedef struct { const uint8_t* p; uint32_t at, size; } gpu_part;
typedef struct { const gpu_part* part; int n; } gpu_input;

/* [at, at + size) if it lies in one part, else NULL */
static const uint8_t* input_at(const gpu_input* in, uint32_t at, uint32_t size)
{
    int low = 0, high = in->n;
    while (high - low > 1) {
        const int k = (low + high) >> 1;
        if (in->part[k].at <= at) low = k; else high = k;
    }
    const gpu_part* const p = &in->part[low];
    return in->n && at >= p->at && at - p->at <= p->size && size <= p->size - (at - p->at) ? p->p + (at - p->at) : NULL;
}

/* ---- what the command stream says --------------------------------------------------------------------------------- */
typedef struct { const uint8_t* p; uint32_t size; } gpu_bytes;
enum { FROM_LAYOUT_OUT, FROM_LAYOUT_IN, FROM_KINDS, FROM_SHARED, FROM_EACH, FROM_WEIGHTS, FROM_INDICES, FROM_STREAM, FROM_N = FROM_STREAM + 3 };
typedef struct {
    int kind, attributes;
    int skinned, usual;                             /* bent by bones; one of the two kinds the main thread knows too (character_pieces.cpp) */
    int line;                                       /* where in this file it was turned down */
    uint32_t key;                                   /* PCR_SKIN_*: which attributes, what is done to them */
    uint32_t vertices, triangles;
    gpu_bytes from[FROM_N];                         /* all the mesh is made from: the layouts, the four skinning streams, the
                                                       indices, and packed positions, normals, tangents */
    const uint8_t* record[3];                       /* position, normal, tangent: the format */
    uint32_t bits[3];                               /* .. and bits a vertex */
    uint32_t bones, bone_count;                     /* offset in the input: they may be in many parts */
    uint32_t place;                                 /* .. of the matrix the vertex program moves a piece without bones by; 0: none */
    uint32_t registers[4], register_count;          /* the array offsets the job would have set */
    uint32_t gap, gap_size;                         /* in main memory */
    uint32_t give_back;                             /* where command 0x1F is */
} gpu_piece;

/* The commands (0x5F28 reads them; what each does: j2e6aac_stream.h). A piece has them in ascending order, each once but for 0x0A and 0x2A:
 *   0x04 the mesh's record, 0x06 how many vertices, 0x08 the layouts, 0x0A one packed attribute (positions, then normals, then tangents),
 *   0x0C the triangles, 0x0E the view, 0x27 write the indices, 0x2A write one stream of vertices, 0x1F give the input back to the job
 *   manager, so that the next job can load
 *   0x18, 0x19, 0x21  bones and weights, the matrices, the skinning. A piece without bones has none of the three.
 *   0x25, 0x26        the triangle tests; the list of the vertices still in use
 *   0x05              a byte: the tests keep the triangles that face away. A material that is seen from both sides (hair, cloth).
 *   0x0F              a matrix the tests put before the view's: the vertices go out in the thing's own space, its vertex program moves them.
 *                     Nothing to do here, the card culls after that program. It goes along for the motion vectors: the palette says nothing
 *                     about such a piece (PS3_PC_PLACE_MV=0: not).
 * Most pieces have three attributes, bones and tests, or for a shadow map one: they are the usual ones. */
enum { CODE_END = 0, CODE_MESH = 4, CODE_SIDES = 5, CODE_COUNTS = 6, CODE_LAYOUTS = 8, CODE_ATTRIBUTE = 0x0A, CODE_TRIANGLES = 0x0C, CODE_VIEW = 0x0E,
       CODE_MODEL = 0x0F, CODE_WEIGHTS = 0x18, CODE_BONES = 0x19, CODE_GIVE_BACK = 0x1F, CODE_SKIN = 0x21, CODE_TESTS = 0x25, CODE_TESTS_LIST = 0x26,
       CODE_INDICES = 0x27, CODE_STREAM = 0x2A, CODE_N = 0x2D };
#define CODES(a, b) ((1ull << (a)) | (1ull << (b)))
static const uint64_t CODES_NEEDED = CODES(CODE_MESH, CODE_COUNTS) | CODES(CODE_LAYOUTS, CODE_ATTRIBUTE) | CODES(CODE_TRIANGLES, CODE_GIVE_BACK) |
                                     CODES(CODE_INDICES, CODE_STREAM);
static const uint64_t CODES_SKIN = CODES(CODE_WEIGHTS, CODE_BONES) | 1ull << CODE_SKIN, CODES_TESTS = CODES(CODE_TESTS, CODE_TESTS_LIST);
static const uint64_t CODES_KNOWN = CODES(CODE_MESH, CODE_COUNTS) | CODES(CODE_LAYOUTS, CODE_ATTRIBUTE) | CODES(CODE_TRIANGLES, CODE_GIVE_BACK) |
                                    CODES(CODE_INDICES, CODE_STREAM) | CODES(CODE_WEIGHTS, CODE_BONES) | CODES(CODE_SKIN, CODE_VIEW) |
                                    CODES(CODE_TESTS, CODE_TESTS_LIST) | CODES(CODE_SIDES, CODE_MODEL);
/* how long each command is, in halfwords (the module's table at 0x10500); 0: there is none */
static const uint8_t COMMAND_LENGTH[CODE_N] = { [0x00] = 1, [0x04] = 2, 2, 4, 4, 3, 4, 2, 3, 4, 7, 2, 2, 2, 3, 2, 2, 3, 4, 2, 3, 10, 3, 4, 3, 2, 3,
                                                1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 1, 1, 2, 1 };

FORCE_INLINE uint32_t be32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
/* a layout: its first halfword is its size */
FORCE_INLINE int read_layout(const gpu_input* in, uint32_t at, gpu_bytes* to)
{
    const uint8_t* const p = input_at(in, at, 16);
    if ((at & 1u) || !p) return 0;
    to->size = be16(p);
    to->p = input_at(in, at, to->size);
    return to->size >= 16u && to->p;
}
static const uint8_t NO_BYTES[16];                       /* where an array that is not there is said to be: a piece is known by the places */
FORCE_INLINE int read_bytes(const gpu_input* in, uint32_t at, uint32_t size, gpu_bytes* to)
{
    to->p = size ? input_at(in, at, size) : NO_BYTES;
    to->size = size;
    return to->p != NULL;
}

/* the format of packed positions, normals or tangents (a) in the layout: 0 = none known here */
static int gpu_record(gpu_piece* p, uint32_t a, uint32_t record)
{
    if (record + 8u > p->from[FROM_LAYOUT_IN].size) return 0;
    const uint8_t* const r = p->record[a] = p->from[FROM_LAYOUT_IN].p + record;
    const uint32_t meaning = r[0], comps = r[1] & 15u;
    if (meaning != a + 1u || (comps != 3u && !(a == 2u && comps == 4u)) || r[1] & 0x90u) return 0;
    for (uint32_t k = 0; k < 4; k++) p->bits[a] += r[4 + k];
    return p->bits[a] <= 84u;
}
/* The streams going out (streams: a bit for each that is written), each a list of attributes: {how many, bytes a vertex}, then for each
 * {which, form and count, where in the vertex}. Positions are three floats; normals and tangents 11-11-10 bits, or half floats, the tangent
 * then with a fourth number. That says what the vertex program is used to get; the places in the vertex mean nothing here. Every attribute
 * that is unpacked has to go out. */
static int gpu_outputs(gpu_piece* p, uint32_t streams)
{
    enum { FLOAT3 = 0x03, HALF3 = 0x13, HALF4 = 0x14, PACKED3 = 0x43 };
    const gpu_bytes out = p->from[FROM_LAYOUT_OUT];
    uint32_t found = 0;
    p->key = 0x80000000u;
    for (uint32_t s = 1; s < 8u; s++) {
        if (!(streams >> s & 1u)) continue;
        if (2u * s + 4u > out.size) return 0;
        const uint32_t at = be16(out.p + 2u * s + 2u), count = at + 4u <= out.size ? be16(out.p + at) : 0;
        if (!count || count > 3u || at + 4u + 4u * count > out.size) return 0;
        for (uint32_t k = 0; k < count; k++) {
            const uint32_t what = out.p[at + 4u + 4u * k], form = out.p[at + 5u + 4u * k];
            if (!what || what > (uint32_t)p->attributes || found >> what & 1u) return 0;
            if (what == 1u ? form != FLOAT3 : form != PACKED3 && form != (what == 2u ? HALF3 : HALF4)) return 0;
            if (form == HALF4 && (p->record[2][1] & 15u) == 4u) p->key |= PCR_SKIN_B_W;
            found |= 1u << what;
        }
    }
    return found == (2u << p->attributes) - 2u;
}
/* What each of the RSX's 16 vertex attributes is: 0 nothing, 1 position, 2 normal, 3 tangent, 0xF0 upwards an array the main
 * thread has set itself. 15 in the key: the vertex program does not get it. */
static int gpu_attributes(gpu_piece* p, const uint8_t* is)
{
    uint32_t found = 0;
    p->key |= 0xFF0u;
    p->register_count = 0;
    for (uint32_t a = 0; a < 16; a++) {
        const uint32_t what = is[a];
        if (!what || what >= 0xF0u) continue;
        if (what > (uint32_t)p->attributes || found >> what & 1u) return 0;
        found |= 1u << what;
        if (what > 1u && a == 15u) return 0;
        const uint32_t shift = 4u * (what - 1u);
        p->key = (p->key & ~(15u << shift)) | a << shift;
        p->registers[p->register_count++] = 0x1680u + 4u * a;
    }
    if (!(found & 8u)) p->key &= ~PCR_SKIN_B_W;
    return found == (2u << p->attributes) - 2u || (s_gpu_forms && found & 2u);
}

/* -1 = known; else why the piece stays with the job */
#define TURNED_DOWN(why) return (p->line = __LINE__, (why))
static int gpu_read(const gpu_input* in, gpu_piece* p)
{
    const uint8_t* const head = input_at(in, 0, 16);
    if (!head) TURNED_DOWN(STAYS_OTHER_STREAM);
    const uint32_t stream_size = be16(head);
    const uint8_t* const stream = input_at(in, 0, stream_size);
    if (!stream) TURNED_DOWN(STAYS_OTHER_STREAM);
    const uint8_t *c[CODE_N], *packed[3] = { NULL, NULL, NULL };
    uint64_t there = 0;
    uint32_t attributes = 0, streams = 0, last = 0;
    for (uint32_t at = 2;;) {
        if (at + 2u > stream_size) TURNED_DOWN(STAYS_OTHER_STREAM);
        const uint8_t* const cmd = stream + at;
        const uint32_t code = cmd[0];
        if (code == CODE_END) break;
        if (code >= CODE_N || !(CODES_KNOWN >> code & 1u) || code < last) TURNED_DOWN(STAYS_OTHER_STREAM);
        at += 2u * COMMAND_LENGTH[code];
        if (at > stream_size) TURNED_DOWN(STAYS_OTHER_STREAM);
        if (code == CODE_ATTRIBUTE) {
            if (attributes == 3u) TURNED_DOWN(STAYS_OTHER_STREAM);
            packed[attributes++] = cmd;
        } else if (code == CODE_STREAM) {
            const uint32_t s = cmd[1] >> 4;
            if (cmd[1] & 15u || !s || s > 7u || streams >> s & 1u) TURNED_DOWN(STAYS_OTHER_STREAM);
            streams |= 1u << s;
        } else if (code == last) TURNED_DOWN(STAYS_OTHER_STREAM);
        there |= 1ull << code;
        c[code] = cmd;
        last = code;
    }
    if (~there & CODES_NEEDED || (there & CODES_SKIN && ~there & CODES_SKIN) || (there & CODES_TESTS && !(there >> CODE_VIEW & 1u)))
        TURNED_DOWN(STAYS_OTHER_STREAM);
    p->skinned = (there & CODES_SKIN) != 0;
    p->usual = p->skinned && there >> CODE_TESTS & 1u && !(there & CODES(CODE_SIDES, CODE_MODEL)) && attributes != 2u;
    if (!p->usual && !s_gpu_forms) TURNED_DOWN(STAYS_OTHER_STREAM);
    /* the operands of the commands that have nothing but one: everything is tested, written, and bent that was unpacked */
    if ((p->skinned && c[CODE_SKIN][1] != (1u << attributes) - 1u) || c[CODE_GIVE_BACK][1] || c[CODE_INDICES][1] ||
        (there >> CODE_TESTS & 1u && c[CODE_TESTS][1]) || (there >> CODE_TESTS_LIST & 1u && c[CODE_TESTS_LIST][1]))
        TURNED_DOWN(STAYS_OTHER_STREAM);
    p->kind = attributes == 1u ? GPU_SHADOW : GPU_PICTURE;
    p->attributes = (int)attributes;
    p->place = 0;

    p->vertices = be16(c[CODE_COUNTS] + 2);
    if (be16(c[CODE_COUNTS] + 4) || !p->vertices || p->vertices > 0x1000u) TURNED_DOWN(STAYS_FORMAT);      /* none left out */
    gpu_bytes* const f = p->from;
    if (!read_layout(in, be16(c[CODE_LAYOUTS] + 2), &f[FROM_LAYOUT_OUT]) || !read_layout(in, be16(c[CODE_LAYOUTS] + 4), &f[FROM_LAYOUT_IN]))
        TURNED_DOWN(STAYS_FORMAT);

    for (uint32_t a = 0; a < 3; a++) {
        f[FROM_STREAM + a] = (gpu_bytes){ NULL, 0 };
        p->record[a] = NULL;
        p->bits[a] = 0;
        if (a >= attributes) continue;
        const uint8_t* const cmd = packed[a];
        if (cmd[1] & 15u || !gpu_record(p, a, 8u + 8u * (cmd[1] >> 4)) ||
            !read_bytes(in, be16(cmd + 2), (p->bits[a] * p->vertices + 7u) >> 3, &f[FROM_STREAM + a]))
            TURNED_DOWN(STAYS_FORMAT);
    }

    const uint8_t* const tris = c[CODE_TRIANGLES];
    p->triangles = be16(tris + 4);
    if (tris[1] & 15u || !p->triangles || !read_bytes(in, be16(tris + 2), 6u * p->triangles, &f[FROM_INDICES])) TURNED_DOWN(STAYS_FORMAT);

    if (p->skinned) {
        const uint8_t* const skin = c[CODE_WEIGHTS];
        if (be16(skin) & 15u || be16(skin + 16)) TURNED_DOWN(STAYS_FORMAT);     /* weights as floats; a second set of them */
        const uint32_t groups = (p->vertices + 3u) >> 2;
        if (be16(skin + 4) < groups || !read_bytes(in, be16(skin + 2), groups, &f[FROM_KINDS]) ||
            !read_bytes(in, be16(skin + 6), be16(skin + 8), &f[FROM_SHARED]) || !read_bytes(in, be16(skin + 10), be16(skin + 12), &f[FROM_EACH]) ||
            !read_bytes(in, be16(skin + 14), be16(skin + 18), &f[FROM_WEIGHTS]))
            TURNED_DOWN(STAYS_FORMAT);
        const uint8_t* const bones = c[CODE_BONES];
        p->bones = be16(bones + 2);
        p->bone_count = be16(bones + 4);
        if (bones[1] & 15u || !p->bone_count || p->bone_count > 255u) TURNED_DOWN(STAYS_FORMAT);
    } else {
        for (int k = FROM_KINDS; k <= FROM_WEIGHTS; k++) f[k] = (gpu_bytes){ NO_BYTES, 0 };
        p->bones = 0;
        p->bone_count = 1;                                                       /* one that moves nothing */
        if (s_gpu_place && p->kind == GPU_PICTURE && there >> CODE_MODEL & 1u) p->place = be16(c[CODE_MODEL] + 2);
    }

    int both_sides = 0;
    if (there >> CODE_SIDES & 1u) {
        const uint8_t* const sides = input_at(in, be16(c[CODE_SIDES] + 2), 16);
        if (!sides) TURNED_DOWN(STAYS_FORMAT);
        both_sides = (int8_t)sides[0] > 0;
    }

    /* The mesh's record: its first 16 bytes are the RSX's vertex attributes; +0x20 the gap and its size. */
    const uint8_t* const mesh = input_at(in, be16(c[CODE_MESH] + 2), 44);
    if (!gpu_outputs(p, streams)) TURNED_DOWN(STAYS_FORMAT);
    if (!mesh || be32(mesh + 0x18) || be32(mesh + 0x1C) || be32(mesh + 0x28) || !gpu_attributes(p, mesh)) TURNED_DOWN(STAYS_FORMAT);
    if (there & CODES_TESTS && !both_sides) p->key |= PCR_SKIN_CULL;             /* (else the material's own setting holds, as for the job's triangles) */
    if (p->skinned && attributes > 1u) p->key |= 1u << 14 | 1u << 12;            /* unit length; normals by the cofactors */
    p->gap = be32(mesh + 0x20);
    p->gap_size = be32(mesh + 0x24);
    if ((p->gap | p->gap_size) & 15u || p->gap_size < 16u || p->gap_size > 0x1000u) TURNED_DOWN(STAYS_GAP);

    p->give_back = (uint32_t)(c[CODE_GIVE_BACK] - stream);
    return -1;
}

/* ---- meshes ------------------------------------------------------------------------------------------------------- */
typedef struct gpu_mesh {
    pcr_mesh pm;                /* what the renderer sees; pm.refs: lists on their way that name it */
    uint64_t name[2];           /* the content's hash */
    uint64_t used;              /* s_clock when it was last wanted */
    struct gpu_mesh* next;
    uint32_t bytes;
    uint32_t impossible;        /* only a note that this content stays with the job */
} gpu_mesh;

#define MESH_ROWS 4096u
static gpu_mesh* s_mesh[MESH_ROWS];
static volatile int s_mesh_lock;
static uint64_t s_clock, s_mesh_bytes, s_mesh_budget, s_mesh_count, s_mesh_dropped, s_mesh_number;   /* all behind the lock */

static void mesh_lock(void)
{
    while (__atomic_exchange_n(&s_mesh_lock, 1, __ATOMIC_ACQUIRE)) while (__atomic_load_n(&s_mesh_lock, __ATOMIC_RELAXED)) _mm_pause();
}
static void mesh_unlock(void) { __atomic_store_n(&s_mesh_lock, 0, __ATOMIC_RELEASE); }

FORCE_INLINE uint64_t mix(uint64_t a, uint64_t b)
{
    const unsigned __int128 r = (unsigned __int128)a * b;
    return (uint64_t)r ^ (uint64_t)(r >> 64);
}
static void name_add(uint64_t h[2], const uint8_t* p, uint32_t size)
{
    uint64_t v[4], a = h[0] + size, b = h[1];
    for (;; p += 32, size -= 32) {
        if (size < 32) { if (!size) break; memset(v, 0, sizeof v); memcpy(v, p, size); size = 32; }
        else memcpy(v, p, 32);
        a = mix(a ^ v[0], v[1] ^ 0x9E3779B97F4A7C15ull) + v[1];
        b = mix(b ^ v[2], v[3] ^ 0xD6E8FEB86659FD93ull) + v[3];
        if (size == 32) break;
    }
    h[0] = a;
    h[1] = b;
}

/* Everything the mesh is made from. Not the matrices, the view, the gap, nor where in the input things lie. */
static void mesh_name(const gpu_piece* p, uint64_t name[2])
{
    uint64_t h[2] = { (uint64_t)p->vertices << 32 | p->triangles, 0xA0761D6478BD642Full + (uint64_t)(p->attributes | (p->skinned ? 0 : 4)) };
    for (int a = 0; a < p->attributes; a++) name_add(h, p->record[a], 8);
    for (int k = 0; k < FROM_N; k++) name_add(h, p->from[k].p, p->from[k].size);
    name[0] = mix(h[0] ^ 0xE7037ED1A0B428DBull, h[1] ^ 0x8EBC6AF09C88C6E3ull);
    name[1] = mix(h[1] ^ 0x589965CC75374CC3ull, h[0] ^ 0x1D8E4E27C47D124Full);
}

/* One attribute of all vertices, by the job's own unpacking: x y z w per vertex, big-endian. */
static int mesh_attribute(const gpu_piece* p, int a, uint8_t* to)
{
    const uint8_t* const r = p->record[a];
    const uint32_t comps = r[1] & 15u, numbers = be16(r + 2), sets = r[1] & 0x20 ? 3u : 2u;
    const gpu_bytes layout = p->from[r[1] & 0x40 ? FROM_LAYOUT_IN : FROM_LAYOUT_OUT], bits = p->from[FROM_STREAM + a];
    if ((numbers & 3u) || numbers + 4u * comps * sets > layout.size) return 0;
    u128 scale, offset, bias;
    uint8_t width[4];
    for (uint32_t k = 0; k < 4; k++) {
        const int there = k < comps;
        width[k] = there ? r[4 + k] : 0;
        if (!there && r[4 + k]) return 0;
        scale._u32[k] = there ? be32(layout.p + numbers + 4u * k) : 0;
        offset._u32[k] = there ? be32(layout.p + numbers + 4u * (comps + k)) : 0x3F800000u;       /* the missing one is 1 */
        bias._u32[k] = there && sets == 3u ? be32(layout.p + numbers + 4u * (2u * comps + k)) : 0;
    }
    unpack_plan u;
    if (!unpack_prepare(&u, width, &scale, &offset, &bias)) return 0;
    uint8_t* const copy = (uint8_t*)calloc(1, bits.size + 128u);                /* it reads whole groups, and behind them */
    if (!copy) return 0;
    memcpy(copy, bits.p, bits.size);
    unpack_run(&u, copy, to, (p->vertices + 7u) >> 3);
    free(copy);
    return 1;
}

/* Bones and weights of every vertex: four byte indices into the palette, four byte weights (THE SKINNING, in the module's
 * file). rows: 16 floats a vertex, these two are the 13th and 14th. */
static int mesh_influences(const gpu_piece* p, float* rows)
{
    if (!p->skinned) {                                                           /* all of it is moved by bone 0 */
        const uint32_t whole = 255u;
        for (uint32_t v = 0; v < p->vertices; v++) memcpy(&rows[16u * v + 13u], &whole, 4);
        return 1;
    }
    const uint32_t groups = (p->vertices + 3u) >> 2;
    const uint8_t *shared = p->from[FROM_SHARED].p, *each = p->from[FROM_EACH].p, *weights = p->from[FROM_WEIGHTS].p;
    const uint8_t *const shared_end = shared + p->from[FROM_SHARED].size, *const each_end = each + p->from[FROM_EACH].size;
    const uint8_t* const weights_end = weights + p->from[FROM_WEIGHTS].size;
    uint32_t bone[4] = { 0 }, weight[4] = { 0 };
    for (uint32_t g = 0; g < groups; g++) {
        const int kind = p->from[FROM_KINDS].p[g] & 15;
        if (kind == SKIN_SAME ? !g : kind != SKIN_ONE_BONE && kind != SKIN_BONE_EACH && kind != SKIN_BLEND_SHARED && kind != SKIN_BLEND)
            return 0;
        if (kind != SKIN_SAME) {
            const int one = kind == SKIN_ONE_BONE || kind == SKIN_BONE_EACH, together = kind == SKIN_ONE_BONE || kind == SKIN_BLEND_SHARED;
            memset(bone, 0, sizeof bone);
            memset(weight, 0, sizeof weight);
            for (int i = 0, more = 1; more; i++) {
                uint32_t b[4];
                if (i == 4) return 0;                                            /* more than four influences */
                if (together) {
                    if (shared_end - shared < 2) return 0;
                    b[0] = b[1] = b[2] = b[3] = be16(shared);
                    shared += 2;
                } else {
                    if (each_end - each < 8) return 0;
                    for (uint32_t v = 0; v < 4; v++) b[v ^ 1u] = be16(each + 2u * v);
                    each += 8;
                }
                if (!one && weights_end - weights < 4) return 0;
                more = !one && (!i || (together ? b[0] : b[2]) & SKIN_MORE);     /* b[2] is the last of the four halfwords */
                for (uint32_t v = 0; v < 4; v++) {
                    const uint32_t at = b[v] & ~15u;
                    if (at % 48u || at / 48u >= p->bone_count) return 0;
                    bone[v] |= at / 48u << (8 * i);
                    weight[v] |= (one ? 255u : weights[v]) << (8 * i);
                }
                if (!one) weights += 4;
            }
        }
        for (uint32_t v = 4u * g; v < 4u * g + 4u && v < p->vertices; v++) {
            memcpy(&rows[16u * v + 12u], &bone[v & 3u], 4);
            memcpy(&rows[16u * v + 13u], &weight[v & 3u], 4);
        }
    }
    return 1;
}

/* rows and indices of the mesh; 0 = this content cannot be drawn by the card */
static int mesh_fill(const gpu_piece* p, float* rows, uint8_t* indices, uint8_t* work)
{
    memset(rows, 0, 64u * (size_t)p->vertices);
    for (int a = 0; a < p->attributes; a++) {
        if (!mesh_attribute(p, a, work)) return 0;
        for (uint32_t v = 0; v < p->vertices; v++) store_i((uint8_t*)&rows[16u * v + 4u * (uint32_t)a], _mm_shuffle_epi8(load_i(work + 16u * v), NATIVE_BSWAP));
    }
    if (!mesh_influences(p, rows)) return 0;
    memcpy(indices, p->from[FROM_INDICES].p, 6u * p->triangles);
    for (uint32_t k = 0; k < 3u * p->triangles; k++) if (be16(indices + 2u * k) >= p->vertices) return 0;
    return 1;
}

static gpu_mesh* mesh_make(const gpu_piece* p, const uint64_t name[2])
{
    const uint32_t row_bytes = 64u * p->vertices, index_bytes = 6u * p->triangles, work_bytes = 16u * ((p->vertices + 7u) & ~7u);
    const uint32_t head = (uint32_t)(sizeof(gpu_mesh) + 15u) & ~15u;
    uint8_t* const work = (uint8_t*)malloc(work_bytes);
    uint8_t* block = (uint8_t*)rsx_pcr_mesh_alloc((size_t)head + row_bytes + index_bytes);
    gpu_mesh* m = (gpu_mesh*)(void*)block;
    if (work && m) {
        memset(m, 0, sizeof *m);
        m->bytes = head + row_bytes + index_bytes;
        if (!mesh_fill(p, (float*)(void*)(block + head), block + head + row_bytes, work)) {
            rsx_pcr_mesh_free(block);                                            /* a small one to remember it by */
            m = (gpu_mesh*)rsx_pcr_mesh_alloc(sizeof(gpu_mesh));
            if (m) { memset(m, 0, sizeof *m); m->bytes = sizeof *m; m->impossible = 1; }
        } else {
            m->pm.magic = PCR_MESH_MAGIC;
            m->pm.numv = p->vertices;
            m->pm.nidx = 3u * p->triangles;
            m->pm.key = p->key & ~PCR_SKIN_CULL;
            m->pm.vtx = (const float*)(const void*)(block + head);
            m->pm.idx = block + head + row_bytes;
        }
        if (m) memcpy(m->name, name, sizeof m->name);
    } else if (m) {
        rsx_pcr_mesh_free(m);
        m = NULL;
    }
    free(work);
    return m;
}

/* Lock held. Over the budget: takes out what was not wanted during the older quarter of the time since the oldest was; a chain
 * of meshes nobody can still get at (references are only taken behind the lock). The card has copies of its own. */
static gpu_mesh* mesh_take_old(void)
{
    if (!s_mesh_budget) s_mesh_budget = rsx_pcr_mesh_budget(0);
    if (s_mesh_bytes <= s_mesh_budget) return NULL;
    uint64_t oldest = s_clock;
    for (uint32_t r = 0; r < MESH_ROWS; r++) for (gpu_mesh* m = s_mesh[r]; m; m = m->next) if (m->used < oldest) oldest = m->used;
    const uint64_t until = oldest + (s_clock - oldest) / 4u;
    gpu_mesh* out = NULL;
    for (uint32_t r = 0; r < MESH_ROWS; r++)
        for (gpu_mesh** at = &s_mesh[r]; *at;) {
            gpu_mesh* const m = *at;
            if (m->used > until || __atomic_load_n(&m->pm.refs, __ATOMIC_ACQUIRE)) { at = &m->next; continue; }
            *at = m->next;
            m->next = out;
            out = m;
            s_mesh_bytes -= m->bytes;
            s_mesh_count--;
            s_mesh_dropped++;
        }
    return out;
}

static gpu_mesh* mesh_find(const uint64_t name[2])     /* lock held; with a reference */
{
    for (gpu_mesh* m = s_mesh[name[0] % MESH_ROWS]; m; m = m->next)
        if (m->name[0] == name[0] && m->name[1] == name[1]) {
            m->used = ++s_clock;
            __atomic_fetch_add(&m->pm.refs, 1u, __ATOMIC_RELAXED);
            return m;
        }
    return NULL;
}
static void mesh_release(gpu_mesh* m) { __atomic_fetch_sub(&m->pm.refs, 1u, __ATOMIC_ACQ_REL); }

/* A piece comes back every picture, from the same places. So what its content is called is kept by the places, with a sample of the
 * content: where another level's data comes to lie, other bytes lie at once. A name is asked for again in full now and then, in case
 * something was changed in its place all the same. Behind the meshes' lock. */
enum { KNOWN_ROWS = 1024, KNOWN_WAYS = 4, KNOWN_AGAIN = 64 };
typedef struct { uint64_t where, sample, name[2]; uint32_t used, times; } known_piece;
static known_piece s_known[KNOWN_ROWS][KNOWN_WAYS];
static uint32_t s_known_clock;
static uint64_t s_known_not, s_known_wrong;

static void piece_sample(const gpu_piece* p, uint64_t* where, uint64_t* sample)
{
    uint64_t w[2] = { (uint64_t)p->vertices << 32 | p->triangles, p->key }, h[2] = { p->key, p->bone_count };
    for (int k = FROM_KINDS; k < FROM_N; k++) {
        const gpu_bytes* const f = &p->from[k];
        w[0] = mix(w[0] ^ (uint64_t)(uintptr_t)f->p, w[1] ^ 0x9E3779B97F4A7C15ull) + f->size;
        if (f->size < 48u) continue;
        _mm_prefetch((const char*)f->p + f->size / 3u, _MM_HINT_T0);
        _mm_prefetch((const char*)f->p + f->size - 16u, _MM_HINT_T0);
    }
    name_add(h, p->from[FROM_LAYOUT_OUT].p, p->from[FROM_LAYOUT_OUT].size);
    name_add(h, p->from[FROM_LAYOUT_IN].p, p->from[FROM_LAYOUT_IN].size);
    for (int k = FROM_KINDS; k < FROM_N; k++) {
        const gpu_bytes* const f = &p->from[k];
        if (f->size < 48u) { name_add(h, f->p, f->size); continue; }
        uint8_t both[32];
        memcpy(both, f->p + f->size / 3u, 16);
        memcpy(both + 16, f->p + f->size - 16u, 16);
        name_add(h, both, sizeof both);
    }
    *where = mix(w[0], 0xE7037ED1A0B428DBull) | 1u;
    *sample = mix(h[0] ^ 0x8EBC6AF09C88C6E3ull, h[1] ^ 0x589965CC75374CC3ull);
}
static gpu_mesh* known_find(uint64_t where, uint64_t sample)    /* with a reference; NULL = its name has to be worked out */
{
    known_piece* const row = s_known[where >> 1 & (KNOWN_ROWS - 1)];
    for (int k = 0; k < KNOWN_WAYS; k++) {
        if (row[k].where != where || row[k].sample != sample) continue;
        row[k].used = ++s_known_clock;
        return ++row[k].times % KNOWN_AGAIN ? mesh_find(row[k].name) : NULL;
    }
    return NULL;
}
static void known_keep(uint64_t where, uint64_t sample, const uint64_t name[2])
{
    known_piece* const row = s_known[where >> 1 & (KNOWN_ROWS - 1)];
    known_piece* to = row;
    for (int k = 0; k < KNOWN_WAYS; k++) {
        if (row[k].where == where && row[k].sample == sample) { to = &row[k]; break; }
        if ((int32_t)(row[k].used - to->used) < 0) to = &row[k];
    }
    if (to->where == where && to->sample == sample) {
        if (memcmp(to->name, name, sizeof to->name)) s_known_wrong++;
    } else to->times = 0;
    to->where = where;
    to->sample = sample;
    to->used = ++s_known_clock;
    memcpy(to->name, name, sizeof to->name);
    s_known_not++;
}

/* The piece's mesh if it is there already, with a reference. in_place: the arrays are where the game keeps them. */
static gpu_mesh* mesh_there(const gpu_piece* p, int in_place, uint64_t name[2])
{
    uint64_t where = 0, sample = 0;
    if (in_place) {
        piece_sample(p, &where, &sample);
        mesh_lock();
        gpu_mesh* const k = known_find(where, sample);
        mesh_unlock();
        if (k) return k;
    }
    mesh_name(p, name);
    mesh_lock();
    if (in_place) known_keep(where, sample, name);
    gpu_mesh* const m = mesh_find(name);
    mesh_unlock();
    return m;
}
/* The piece's mesh, with a reference (the list takes it over: rsx_pcr_lists.c gives it back). NULL = no memory. */
static gpu_mesh* mesh_of(const gpu_piece* p, int in_place)
{
    uint64_t name[2];
    gpu_mesh* m = mesh_there(p, in_place, name);
    if (m) return m;

    gpu_mesh* mine = mesh_make(p, name);
    if (!mine) return NULL;
    gpu_mesh* old = NULL;
    mesh_lock();
    m = mesh_find(name);                                   /* another job may have been faster */
    if (!m) {
        m = mine;
        mine = NULL;
        m->pm.uid = m->pm.guid = ++s_mesh_number;          /* never used twice: the renderer's copies go by it */
        m->pm.refs = 1;
        m->used = ++s_clock;
        m->next = s_mesh[name[0] % MESH_ROWS];
        s_mesh[name[0] % MESH_ROWS] = m;
        s_mesh_bytes += m->bytes;
        s_mesh_count++;
        old = mesh_take_old();
        pc_stat_set(s_stat_meshes, s_mesh_count);
        pc_stat_set(s_stat_mb, s_mesh_bytes >> 20);
    }
    mesh_unlock();
    if (mine) rsx_pcr_mesh_free(mine);
    else __atomic_fetch_add(&s_made, 1, __ATOMIC_RELAXED);
    while (old) { gpu_mesh* const next = old->next; rsx_pcr_mesh_free(old); old = next; }
    return m;
}

/* A matrix as the shader wants it: three rows of four, host floats. In the input: x, y and z axis, then the place. */
FORCE_INLINE void gpu_matrix(const uint8_t* from, float* to)
{
    __m128 x = bswap_ps(_mm_loadu_ps((const float*)(const void*)from)), y = bswap_ps(_mm_loadu_ps((const float*)(const void*)(from + 16)));
    __m128 z = bswap_ps(_mm_loadu_ps((const float*)(const void*)(from + 32))), w = bswap_ps(_mm_loadu_ps((const float*)(const void*)(from + 48)));
    _MM_TRANSPOSE4_PS(x, y, z, w);
    _mm_storeu_ps(to, x);
    _mm_storeu_ps(to + 4, y);
    _mm_storeu_ps(to + 8, z);
}
/* 0 = one of them is not there in one part. */
static int gpu_bones(const gpu_input* in, const gpu_piece* p, float* to)
{
    if (!p->skinned) {
        static const float still[12] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0 };
        memcpy(to, still, sizeof still);
        return 1;
    }
    for (uint32_t n = 0; n < p->bone_count; n++, to += 12) {
        const uint8_t* const from = input_at(in, p->bones + 64u * n, 64);
        if (!from) return 0;
        gpu_matrix(from, to);
    }
    return 1;
}

/* ---- the comparison ------------------------------------------------------------------------------------------------ */
#define CHECK_LIMIT 0.1f       /* game units (centimetres); the recordings stay below 0.05 at 70,000 from the origin */
typedef struct { gpu_mesh* mesh; uint32_t key, bones; float palette[12 * 255]; } gpu_check;
static _Thread_local gpu_check* t_check;       /* the job this thread is in: what the card would have got (mesh NULL: nothing) */
static volatile int s_check_lock;
static uint64_t s_check_vertices, s_check_pieces, s_check_over;
static float s_check_worst[3];                 /* position, normal, tangent */

/* What rsx_vp_apply_skin's shader text does, number by number (rsx_vp_decompiler.c). */
static void shader_vertex(const float* row, const float* palette, uint32_t bones, uint32_t key, float out[3][4])
{
    uint32_t index, weight;
    memcpy(&index, &row[12], 4);
    memcpy(&weight, &row[13], 4);
    float m[3][4] = { { 0 } };
    for (int j = 0; j < 4; j++) {
        const float w = (float)(weight >> (8 * j) & 255u) * (1.0f / 255.0f);
        const uint32_t b = index >> (8 * j) & 255u;
        if (w == 0.0f || b >= bones) continue;
        for (int r = 0; r < 3; r++) for (int c = 0; c < 4; c++) m[r][c] += w * palette[12u * b + 4u * (uint32_t)r + (uint32_t)c];
    }
    for (int r = 0; r < 3; r++) out[0][r] = m[r][0] * row[0] + m[r][1] * row[1] + m[r][2] * row[2] + m[r][3];
    out[0][3] = 1.0f;
    for (int s = 0; s < 2; s++) {
        const float* const n = row + 4 + 4 * s;
        float* const o = out[1 + s];
        for (int r = 0; r < 3; r++) {
            const float *a = m[(r + 1) % 3], *b = m[(r + 2) % 3];
            o[r] = key >> (12 + s) & 1u ? (a[1] * b[2] - a[2] * b[1]) * n[0] + (a[2] * b[0] - a[0] * b[2]) * n[1] + (a[0] * b[1] - a[1] * b[0]) * n[2]
                                        : m[r][0] * n[0] + m[r][1] * n[1] + m[r][2] * n[2];
        }
        if (key >> 14 & 1u) {
            const float l = o[0] * o[0] + o[1] * o[1] + o[2] * o[2], k = 1.0f / sqrtf(l > 1e-30f ? l : 1e-30f);
            for (int r = 0; r < 3; r++) o[r] *= k;
        }
        o[3] = s && key & PCR_SKIN_B_W ? n[3] : 1.0f;
    }
}

/* After the skinning command, or before the triangle tests of a piece without bones: the job's vertices are in its three arrays (+0x2B0),
 * 16 bytes each, not yet packed. */
COLD void gpu_compare(const spu_context* ctx, uint32_t geo)
{
    gpu_check* const k = t_check;
    const gpu_mesh* const m = k->mesh;
    const unsigned mode = _mm_getcsr();
    _mm_setcsr(0x1F80u);                       /* the card rounds to the nearest; the SPU's threads cut */
    float worst[3] = { 0 };
    uint32_t where = 0;
    /* (1 to 3 of them: what the vertex program does not get is not looked at) */
#define COMPARED(a) (!(a) || (k->key >> (4 * (a)) & 15u) != 15u)
    for (int a = 0; a < 3; a++) if (COMPARED(a) && !fits(ls_u32(ctx, geo + 0x2B0u + 4u * (uint32_t)a), 16u * m->pm.numv)) goto done;
    for (uint32_t v = 0; v < m->pm.numv; v++) {
        float out[3][4];
        shader_vertex(m->pm.vtx + 16u * v, k->palette, k->bones, k->key, out);
        for (int a = 0; a < 3; a++) {
            if (!COMPARED(a)) continue;
            const uint32_t at = ls_u32(ctx, geo + 0x2B0u + 4u * (uint32_t)a) + 16u * v;
            float job[4], sum = 0;
            _mm_storeu_ps(job, bswap_ps(_mm_loadu_ps((const float*)(const void*)(ctx->ls + at))));
            for (int c = 0; c < (a == 2 && k->key & PCR_SKIN_B_W ? 4 : 3); c++) sum += (job[c] - out[a][c]) * (job[c] - out[a][c]);
            const float d = sum >= 0.0f ? sqrtf(sum) : 1e30f;                    /* (not a number: as far off as can be) */
            if (d > worst[a]) { worst[a] = d; if (!a) where = v; }
        }
    }
    while (__atomic_exchange_n(&s_check_lock, 1, __ATOMIC_ACQUIRE)) _mm_pause();
    s_check_vertices += m->pm.numv;
    s_check_pieces++;
    for (int a = 0; a < 3; a++) if (worst[a] > s_check_worst[a]) s_check_worst[a] = worst[a];
    const uint64_t over = worst[0] > CHECK_LIMIT || worst[1] > 0.02f || worst[2] > 0.02f ? ++s_check_over : 0;
    __atomic_store_n(&s_check_lock, 0, __ATOMIC_RELEASE);
    if (over && over <= 16)
        fprintf(stderr, "[skin] a piece differs: %u vertices, %u triangles, %u bones, key %08X: position %.4f (vertex %u), normal %.4f, tangent %.4f\n",
                m->pm.numv, m->pm.nidx / 3u, k->bones, k->key, (double)worst[0], where, (double)worst[1], (double)worst[2]);
done:
    _mm_setcsr(mode);
    mesh_release(k->mesh);
    k->mesh = NULL;
}

static void gpu_check_begin(const gpu_input* in, const gpu_piece* p, gpu_mesh* m)
{
    if (!t_check) t_check = (gpu_check*)calloc(1, sizeof(gpu_check));
    if (!t_check) { mesh_release(m); return; }
    if (t_check->mesh) mesh_release(t_check->mesh);                              /* (a job that was not skinned here) */
    t_check->mesh = NULL;
    if (!gpu_bones(in, p, t_check->palette)) { mesh_release(m); return; }
    t_check->mesh = m;
    t_check->key = p->key;
    t_check->bones = p->bone_count;
}

/* ---- the draw ----------------------------------------------------------------------------------------------------- */
COLD void gpu_log(void)
{
    char why[400];
    int n = 0;
    why[0] = 0;
    for (int k = 0; k < STAYS_N; k++) {
        const uint64_t c = __atomic_load_n(&s_stays[k], __ATOMIC_RELAXED);
        if (c && n < 320) n += snprintf(why + n, sizeof why - (size_t)n, ", %s %llu", STAYS_NAME[k], (unsigned long long)c);
    }
    mesh_lock();
    const uint64_t meshes = s_mesh_count, bytes = s_mesh_bytes, dropped = s_mesh_dropped, named = s_known_not, wrong = s_known_wrong;
    mesh_unlock();
    fprintf(stderr, "[skin] pieces so far %llu: on the card %llu for the picture, %llu for shadow maps; on the CPU%s | meshes %llu (%.1f MB), made %llu, dropped %llu\n",
            (unsigned long long)s_pieces, (unsigned long long)s_drawn[GPU_PICTURE], (unsigned long long)s_drawn[GPU_SHADOW], n ? why + 1 : " none",
            (unsigned long long)meshes, (double)bytes / 1048576.0, (unsigned long long)s_made, (unsigned long long)dropped);
    fprintf(stderr, "[skin] sent by the main thread %llu, by jobs on the game's memory %llu: %llu read in full, %llu of them had changed in their place | "
            "seen from both sides %llu, without bones %llu\n",
            (unsigned long long)s_main, (unsigned long long)s_direct, (unsigned long long)named, (unsigned long long)wrong,
            (unsigned long long)s_both_sides, (unsigned long long)s_rigid);
    if (s_gpu_verify)
        fprintf(stderr, "[skin] compared: %llu pieces, %llu vertices; largest distance: position %.5f, normal %.5f, tangent %.5f; over the limit: %llu pieces\n",
                (unsigned long long)s_check_pieces, (unsigned long long)s_check_vertices, (double)s_check_worst[0], (double)s_check_worst[1],
                (double)s_check_worst[2], (unsigned long long)s_check_over);
}

FORCE_INLINE int gap_writable(uint32_t ea, uint32_t size)
{
    uint32_t reserved = 0;
    if (!spu_native_ea_ok(ea, size)) return 0;
    for (uint32_t b = ea >> 10; b <= (ea + size - 1u) >> 10; b++) reserved |= __atomic_load_n(&g_spu_coh_bitmap[b], __ATOMIC_RELAXED);
    return !reserved;
}

/* The gap: the list's number, then nothing (a zero word is a command with no data, as the job itself pads with). Until now its
 * first word and the first of every 128 bytes were jumps to themselves, where the graphics chip waits: they go from the
 * end to the front, the very first word last. */
void skin_main_token(uint32_t list, uint32_t to[SKIN_MAIN_WORDS])
{
    to[0] = __builtin_bswap32(0x00080100u);
    to[1] = __builtin_bswap32(PCR_TOKEN_MAGIC);
    to[2] = __builtin_bswap32(list);
    to[3] = 0;
}
static void gap_fill(uint32_t ea, uint32_t size, uint32_t list)
{
    uint8_t* const at = vm_base + ea;
    for (uint32_t n = size - 16u; n; n -= 16u) {
        _mm_storeu_si128((__m128i*)(void*)(at + n), _mm_setzero_si128());
        __atomic_signal_fence(__ATOMIC_SEQ_CST);
    }
    uint32_t token[SKIN_MAIN_WORDS], *const w = (uint32_t*)(void*)at;
    skin_main_token(list, token);
    for (int k = 3; k > 0; k--) __atomic_store_n(&w[k], token[k], __ATOMIC_RELAXED);
    __atomic_store_n(&w[0], token[0], __ATOMIC_RELEASE);
    if (g_spu_put_hook) g_spu_put_hook(ea, size);
}

/* ---- the check of the main thread's way ---- */
/* The main thread notes what it would draw and leaves the piece to its job. The job then asks: was it noted, and with the matrices that it
 * draws with? Every note is for one job: it is taken away when that job has asked. What the main thread would have left to the job is noted
 * as well, with the reason. So each piece the card draws ends in one of four numbers:
 *   the same               the main thread would have sent the same list
 *   with other matrices    noted, but the matrices at that place have changed since: it came too early
 *   left to its job        the main thread would not have drawn it
 *   it did not know        neither. A thing without joints that was left to its job is one of these (its matrix gets its place only when the
 *                          job is made), so there may be as many as were left without a place, and not one more.
 * Clean: no other matrices, and nothing unknown beyond that. */
enum { NOTES = 4096 };
typedef struct { uint64_t mesh, matrices; uint32_t at, open; } main_note;        /* mesh 0: left to its job; at: the first matrix' address, 0 = not in the game's memory */
static main_note s_note[NOTES];
static uint32_t s_notes, s_note_checks;
static uint64_t s_note_same, s_note_other, s_note_left, s_note_not, s_note_alone;
static uint64_t s_left[SKIN_LEFT_N], s_left_placeless;
static const char* const LEFT_NAME[SKIN_LEFT_N] = { "other commands", "another form", "no room in the command buffer", "a mesh not there", "another thread" };
static volatile int s_note_lock;
static void note_lock(void) { while (__atomic_exchange_n(&s_note_lock, 1, __ATOMIC_ACQUIRE)) _mm_pause(); }
static void note_unlock(void) { __atomic_store_n(&s_note_lock, 0, __ATOMIC_RELEASE); }
static uint64_t note_name(const float* palette, uint32_t bones)
{
    uint64_t h[2] = { bones, 0xA0761D6478BD642Full };
    name_add(h, (const uint8_t*)palette, 48u * bones);
    return mix(h[0] ^ 0xE7037ED1A0B428DBull, h[1] ^ 0x8EBC6AF09C88C6E3ull);
}
static uint32_t note_place(const uint8_t* p)
{
    const uintptr_t from = (uintptr_t)vm_base, at = (uintptr_t)p;
    return at > from && at - from <= 0xFFFFFFFFu ? (uint32_t)(at - from) : 0;
}
static void note_put(main_note n)                                                /* lock held */
{
    main_note* const to = &s_note[s_notes++ % NOTES];
    if (to->open && to->mesh) s_note_alone++;                                    /* (the game left it out, or the CPU drew it) */
    n.open = 1;
    *to = n;
    __atomic_store_n(&s_note_checks, 1u, __ATOMIC_RELAXED);
}
static void note_add(const gpu_mesh* m, uint32_t key, const float* palette, uint32_t bones, const uint8_t* first)
{
    const main_note n = { m->pm.uid ^ (uint64_t)key << 32, note_name(palette, bones), note_place(first), 0 };
    note_lock();
    note_put(n);
    note_unlock();
}
COLD void note_ask(const gpu_mesh* m, uint32_t key, const float* palette, uint32_t bones, const uint8_t* first)
{
    const main_note n = { m->pm.uid ^ (uint64_t)key << 32, note_name(palette, bones), note_place(first), 0 };
    main_note *other = NULL, *left = NULL, *same = NULL;
    uint32_t ago = 0;
    note_lock();
    for (uint32_t k = 0, all = s_notes < NOTES ? s_notes : NOTES; k < all; k++) {                      /* the newest first */
        main_note* const o = &s_note[(s_notes - 1u - k) % NOTES];
        if (!o->open) continue;
        if (o->mesh == n.mesh && o->matrices == n.matrices) { same = o; break; }
        if (!n.at || o->at != n.at) continue;
        if (o->mesh == n.mesh && !other) { other = o; ago = k; }
        if (!o->mesh && !left) left = o;
    }
    main_note* const mine = same ? same : other ? other : left;
    if (mine) mine->open = 0;
    uint64_t* const count = same ? &s_note_same : other ? &s_note_other : left ? &s_note_left : &s_note_not;
    const uint64_t many = ++*count, all = s_note_same + s_note_other + s_note_left + s_note_not;
    const uint64_t now[5] = { s_note_same, s_note_other, s_note_left, s_note_not, s_note_alone }, placeless = s_left_placeless;
    uint64_t why[SKIN_LEFT_N];
    memcpy(why, s_left, sizeof why);
    note_unlock();
    if (!same && other && many <= 16)
        fprintf(stderr, "[skin] a piece's matrices are not those the main thread saw (%u matrices from %08X, %u vertices, %s; noted %u notes ago)\n", bones, n.at,
                m->pm.numv, (key & 0xFF0u) == 0xFF0u ? "shadow map" : "picture", ago);
    if (!mine && now[3] > placeless && now[3] - placeless <= 16)
        fprintf(stderr, "[skin] a piece the main thread did not know (%u matrices from %08X, %u vertices, %s)\n", bones, n.at, m->pm.numv,
                (key & 0xFF0u) == 0xFF0u ? "shadow map" : "picture");
    if (all & 0xFFFu) return;
    char line[200];
    int at = 0;
    line[0] = 0;
    for (int k = 0; k < SKIN_LEFT_N && at < 150; k++)
        if (why[k]) at += snprintf(line + at, sizeof line - (size_t)at, ", %s %llu", LEFT_NAME[k], (unsigned long long)why[k]);
    fprintf(stderr, "[skin] the main thread's way, checked: %llu pieces the same, %llu with other matrices, %llu it did not know (up to %llu may be), %llu left to their jobs: %s\n",
            (unsigned long long)now[0], (unsigned long long)now[1], (unsigned long long)now[3], (unsigned long long)placeless, (unsigned long long)now[2],
            now[1] || now[3] > placeless ? "NOT CLEAN" : "clean");
    fprintf(stderr, "[skin] what the main thread would have left to jobs: %s; noted, but no job drew it on the card: %llu\n", at ? line + 2 : "nothing",
            (unsigned long long)now[4]);
}

/* The list: the registers the job's commands would have set (here: the start of video memory, nothing is read through them),
 * the mesh with its matrices, the draw. gpu_list_head writes all before the matrices -> how many words; gpu_list_send the rest:
 * 0 = refused. */
enum { LIST_WORDS = 2 + 2 * 5 + 5 + 12 * 256 + 4 + 1 };
static uint32_t gpu_list_head(uint32_t* w, const uint32_t* registers, uint32_t register_count, const gpu_mesh* m, uint32_t key, uint32_t bones)
{
    uint32_t n = 0;
    w[n++] = (uint32_t)PCR_OP_REGS << 24 | (1u + 2u * (register_count + 2u));
    w[n++] = register_count + 2u;
    for (uint32_t k = 0; k < register_count; k++) { w[n++] = registers[k]; w[n++] = 0; }
    w[n++] = 0x181Cu; w[n++] = 0;                                                /* the index array: offset; 16 bits, video memory */
    w[n++] = 0x1820u; w[n++] = 0x10u;
    w[n++] = (uint32_t)PCR_OP_MESH << 24 | (4u + 12u * bones);
    w[n++] = (uint32_t)(uintptr_t)&m->pm;
    w[n++] = (uint32_t)((uint64_t)(uintptr_t)&m->pm >> 32);
    w[n++] = key;
    w[n++] = bones;
    return n;
}
static uint32_t gpu_list_send(uint32_t* w, uint32_t n, uint32_t state, const gpu_mesh* m)
{
    w[n++] = (uint32_t)PCR_OP_DRAW << 24 | 3u;
    w[n++] = 0;
    w[n++] = 0x10u;
    w[n++] = m->pm.nidx;
    w[n++] = (uint32_t)PCR_OP_END << 24;
    return rsx_pcr_list_submit_fin(w, n, 1, NULL, w, state);
}
static uint32_t gpu_list(const gpu_input* in, const gpu_piece* p, const gpu_mesh* m)
{
    uint32_t w[LIST_WORDS];
    const uint32_t n = gpu_list_head(w, p->registers, p->register_count, m, p->key, p->bone_count);
    if (!gpu_bones(in, p, (float*)(void*)&w[n])) return 0;
    const uint8_t* const place = p->place ? input_at(in, p->place, 48) : NULL;
    if (place) {                                             /* its three rows stand there as a palette's do */
        for (uint32_t k = 0; k < 12u; k++) w[n + 12u + k] = be32(place + 4u * k);
        w[n - 5u] += 12u;
        return gpu_list_send(w, n + 24u, n - 5u, m);
    }
    if (__builtin_expect(__atomic_load_n(&s_note_checks, __ATOMIC_RELAXED) != 0, 0) && p->usual)      /* (the main thread leaves the others) */
        note_ask(m, p->key, (const float*)(const void*)&w[n], p->bone_count, input_at(in, p->bones, 64));
    return gpu_list_send(w, n + 12u * p->bone_count, n - 5u, m);
}

/* Which pieces stay with the job for their commands or formats: each kind once in the log, twelve at most. They have no motion vectors
 * of their own (docs/RESOLUTION.md), so it matters what they are. line: where gpu_read turned it down. */
COLD void gpu_note_other(const gpu_input* in, int why, int line)
{
    static uint32_t seen[12], n;
    static char lock;
    const uint8_t* const head = input_at(in, 0, 16);
    const uint32_t size = head ? be16(head) : 0;
    const uint8_t* const c = size ? input_at(in, 0, size) : NULL;
    const uint8_t* mesh = NULL;
    gpu_bytes out = { NULL, 0 };
    uint32_t vertices = 0;
    char text[400];
    int to = 0;
    uint32_t h = (2166136261u ^ (uint32_t)line) * 16777619u;
    text[0] = 0;
#define SAY(...) do { if (to < (int)sizeof text - 40) to += snprintf(text + to, sizeof text - (size_t)to, __VA_ARGS__); } while (0)
    for (uint32_t at = 2; c && at + 2u <= size;) {
        const uint32_t code = c[at], length = code < CODE_N ? 2u * COMMAND_LENGTH[code] : 0;
        h = ((h ^ code) * 16777619u ^ c[at + 1]) * 16777619u;
        SAY(" %02X%02X", code, c[at + 1]);
        if (!length || at + length > size) { SAY(" (unknown)"); break; }
        if (!code) break;
        if (code == CODE_COUNTS) vertices = be16(c + at + 2);
        if (code == CODE_LAYOUTS && !read_layout(in, be16(c + at + 2), &out)) out.size = 0;
        if (code == CODE_MESH) mesh = input_at(in, be16(c + at + 2), 16);
        at += length;
    }
    for (uint32_t i = __atomic_load_n(&n, __ATOMIC_ACQUIRE); i--;) if (seen[i] == h) return;
    if (__atomic_test_and_set(&lock, __ATOMIC_ACQUIRE)) return;            /* (somebody else writes one: the next piece will do) */
    uint32_t i = 0;
    while (i < n && seen[i] != h) i++;
    if (i == n && n < sizeof seen / sizeof seen[0]) {
        seen[n] = h;
        __atomic_store_n(&n, n + 1u, __ATOMIC_RELEASE);
        if (why == STAYS_FORMAT && out.size) { SAY(" | layout"); for (uint32_t k = 0; k + 4u <= out.size && k < 64u; k += 4) SAY(" %08X", be32(out.p + k)); }
        if (why == STAYS_FORMAT && mesh) { SAY(" | inputs"); for (uint32_t k = 0; k < 16u; k += 4) SAY(" %08X", be32(mesh + k)); }
        fprintf(stderr, "[skin] a piece with %s stays with the job (line %d): %u vertices,%s\n", STAYS_NAME[why], line, vertices, text);
    }
#undef SAY
    __atomic_clear(&lock, __ATOMIC_RELEASE);
}

/* Draws the piece. Returns -1 (*back: where the one command is that still has to run, 0x1F), or why it stays with the job: then nothing
 * has changed. check: only the comparison is made ready. */
static int gpu_piece_draw(const gpu_input* in, int in_place, int check, uint32_t* back)
{
    gpu_piece p;
    int why = check || (rsx_pcr_lists_on() && rsx_pcr_raw_on()) ? gpu_read(in, &p) : STAYS_RENDERER;
    if (why < 0 && p.kind == GPU_SHADOW && !s_gpu_shadow) why = STAYS_SHADOW;
    if (why < 0 && !check && !gap_writable(p.gap, p.gap_size)) why = STAYS_GAP;
    if (UNLIKELY(why == STAYS_OTHER_STREAM || why == STAYS_FORMAT)) gpu_note_other(in, why, p.line);
    if (why >= 0) return why;
    gpu_mesh* const m = mesh_of(&p, in_place);
    if (!m) return STAYS_MEMORY;
    if (m->impossible) { mesh_release(m); return STAYS_MESH; }
    if (check) { gpu_check_begin(in, &p, m); return STAYS_N; }
    const uint32_t list = gpu_list(in, &p, m);
    if (!list) { mesh_release(m); return STAYS_REFUSED; }
    gap_fill(p.gap, p.gap_size, list);
    __atomic_fetch_add(&s_drawn[p.kind], 1, __ATOMIC_RELAXED);
    if (!(p.key & PCR_SKIN_CULL)) __atomic_fetch_add(&s_both_sides, 1, __ATOMIC_RELAXED);
    if (!p.skinned) __atomic_fetch_add(&s_rigid, 1, __ATOMIC_RELAXED);
    *back = p.give_back;
    return -1;
}
static void gpu_counted(int why)
{
    if (why >= 0 && why < STAYS_N) __atomic_fetch_add(&s_stays[why], 1, __ATOMIC_RELAXED);
    pc_stat_add(why < 0 ? s_stat_card : s_stat_cpu, 1);
    if (!(__atomic_add_fetch(&s_pieces, 1, __ATOMIC_RELAXED) & 0x3FFFu)) gpu_log();
}

/* The job's context at geo is set up (a copy of the commands at +0x500), its input at in is there. Returns 0: the job does its work
 * itself (nothing has changed). Else the piece is drawn, and what is returned is the address of the command that still has to run. */
static uint32_t gpu_draw(const spu_context* ctx, uint32_t geo, uint32_t in)
{
    if (!s_gpu && !s_gpu_verify) return 0;
    if (!s_gpu_verify && g_spu_jobrec_mode) return 0;       /* recorded and replayed jobs: every PUT as the job makes it */
    const gpu_part part = { ctx->ls + in, 0, LS_SIZE - in };
    const gpu_input input = { &part, 1 };
    uint32_t back = 0;
    const int why = gpu_piece_draw(&input, 0, s_gpu_verify, &back);
    gpu_counted(why);
    return why < 0 ? geo + 0x500u + back : 0;
}

/* ---- the job on the game's memory ---------------------------------------------------------------------------------- */
/* Set 0 is the code, set 1 the list of the input's pieces. The job has no result but the gap. */
static int skin_direct(wws_njob* nj)
{
    enum { INPUT = 1, PIECES_MAX = 128 };
    static draw_switch on = { "PS3_PC_SKIN_JOB", "characters: pieces recognised and sent to the card without starting their job", 0 };
    if (!draw_job_on(&on) || !s_gpu || s_gpu_verify || draw_as_ps3(nj) || g_spu_jobrec_mode) return 0;
    draw_piece piece[PIECES_MAX];
    gpu_part part[PIECES_MAX];
    const int pieces = draw_pieces(nj, INPUT, piece, PIECES_MAX);
    if (pieces <= 0) return 0;
    int n = 0;
    uint32_t at = 0;
    for (int k = 0; k < pieces; k++) {
        const uint32_t size = piece[k].size;
        if (size & 15u) return 0;
        if (n && part[n - 1].p + part[n - 1].size == piece[k].p) part[n - 1].size += size;       /* it goes on where the last one ended */
        else part[n++] = (gpu_part){ piece[k].p, at, size };
        at += size;
    }
    const gpu_input input = { part, n };
    uint32_t back;
    if (gpu_piece_draw(&input, 1, 0, &back) >= 0) return 0;     /* (the job counts it, and says why) */
    __atomic_fetch_add(&s_direct, 1, __ATOMIC_RELAXED);
    gpu_counted(-1);
    return 1;
}
SPU_NJOB(jobmod_2e6aac472eee_ec2c0, "character pieces", skin_direct, 1u << 1, 0)

/* ---- the main thread's own way (skin_main.h) ------------------------------------------------------------------------- */
int skin_main_able(void) { return s_gpu && !s_gpu_verify && !g_spu_jobrec_mode && rsx_pcr_lists_on() && rsx_pcr_raw_on(); }
int skin_main_on(void)
{
    static draw_switch on = { "PS3_PC_SKIN_MAIN", "characters: the main thread sends the pieces whose mesh is there itself", 0 };
    static int s_wanted;                                                         /* 0: not asked yet, 1 yes, -1 no */
    if (!s_wanted) { const char* const e = getenv("PS3_PC_SKIN_MAIN"); s_wanted = e && *e == '1' ? 1 : -1; }
    return s_wanted > 0 && draw_job_on(&on) && skin_main_able();
}

FORCE_INLINE int main_bytes(uint32_t ea, uint32_t size, gpu_bytes* to)
{
    to->size = size;
    to->p = !size ? NO_BYTES : ea && spu_native_ea_ok(ea, size) ? vm_base + ea : NULL;
    return to->p != NULL;
}
FORCE_INLINE int main_layout(uint32_t ea, gpu_bytes* to)
{
    return !(ea & 1u) && main_bytes(ea, 16, to) && be16(to->p) >= 16u && main_bytes(ea, be16(to->p), to);
}

int skin_main_find(const skin_main_piece* piece, skin_main_draw* to)
{
    gpu_piece p;
    gpu_bytes* const f = p.from;
    gpu_bytes is;
    p.kind = piece->picture ? GPU_PICTURE : GPU_SHADOW;
    p.attributes = piece->picture ? 3 : 1;
    p.skinned = p.usual = 1;
    p.vertices = piece->vertices;
    p.triangles = piece->triangles;
    if ((!piece->picture && !s_gpu_shadow) || !p.vertices || p.vertices > 0x1000u || !p.triangles) return 0;
    if (!main_layout(piece->layout_out, &f[FROM_LAYOUT_OUT]) || !main_layout(piece->layout_in, &f[FROM_LAYOUT_IN])) return 0;
    for (uint32_t a = 0; a < 3; a++) {
        f[FROM_STREAM + a] = (gpu_bytes){ NULL, 0 };
        p.record[a] = NULL;
        p.bits[a] = 0;
        if (a < (uint32_t)p.attributes &&
            (!gpu_record(&p, a, 8u + 8u * a) || !main_bytes(piece->packed[a], (p.bits[a] * p.vertices + 7u) >> 3, &f[FROM_STREAM + a])))
            return 0;
    }
    if (piece->kinds_size < (p.vertices + 3u) >> 2 || !main_bytes(piece->kinds, (p.vertices + 3u) >> 2, &f[FROM_KINDS]) ||
        !main_bytes(piece->shared, piece->shared_size, &f[FROM_SHARED]) || !main_bytes(piece->each, piece->each_size, &f[FROM_EACH]) ||
        !main_bytes(piece->weights, piece->weights_size, &f[FROM_WEIGHTS]) || !main_bytes(piece->indices, 6u * p.triangles, &f[FROM_INDICES]) ||
        !gpu_outputs(&p, piece->picture ? 1u << 1 | 1u << 2 : 1u << 1) || !main_bytes(piece->attributes, 16, &is) || !gpu_attributes(&p, is.p))
        return 0;
    p.key |= PCR_SKIN_CULL | (piece->picture ? 1u << 14 | 1u << 12 : 0u);
    /* where the matrices are */
    to->bones = to->runs = 0;
    if (!piece->run_count || piece->run_count > SKIN_MAIN_RUNS) return 0;
    gpu_bytes runs, run;
    if (!main_bytes(piece->runs, 4u * piece->run_count, &runs)) return 0;
    for (uint32_t k = 0; k < piece->run_count; k++) {
        const uint32_t first = be16(runs.p + 4u * k), count = be16(runs.p + 4u * k + 2);
        if (!count) continue;
        if (piece->matrix) {
            if (first || count != 1u) return 0;
            run.p = piece->matrix;
        } else if (!main_bytes(piece->matrices + 64u * first, 64u * count, &run)) return 0;
        to->run[to->runs].at = run.p;
        to->run[to->runs++].count = count;
        to->bones += count;
    }
    if (!to->bones || to->bones > 255u) return 0;
    p.bone_count = to->bones;
    uint64_t name[2];
    gpu_mesh* const m = mesh_there(&p, 1, name);
    if (!m) return 0;
    if (m->impossible) { mesh_release(m); return 0; }
    to->mesh = m;
    to->key = p.key;
    to->register_count = p.register_count;
    memcpy(to->registers, p.registers, sizeof to->registers);
    return 1;
}

static void main_palette(const skin_main_draw* d, float* to)
{
    for (uint32_t k = 0; k < d->runs; k++)
        for (uint32_t n = 0; n < d->run[k].count; n++, to += 12) gpu_matrix(d->run[k].at + 64u * n, to);
}
uint32_t skin_main_send(const skin_main_draw* d)
{
    uint32_t w[LIST_WORDS];
    gpu_mesh* const m = (gpu_mesh*)d->mesh;
    const int kind = (d->key & 0xFF0u) == 0xFF0u ? GPU_SHADOW : GPU_PICTURE;
    const uint32_t n = gpu_list_head(w, d->registers, d->register_count, m, d->key, d->bones);
    main_palette(d, (float*)(void*)&w[n]);
    const uint32_t list = gpu_list_send(w, n + 12u * d->bones, n - 5u, m);
    if (!list) { mesh_release(m); return 0; }
    __atomic_fetch_add(&s_drawn[kind], 1, __ATOMIC_RELAXED);
    __atomic_fetch_add(&s_main, 1, __ATOMIC_RELAXED);
    gpu_counted(-1);
    return list;
}
void skin_main_drop(const skin_main_draw* d) { mesh_release((gpu_mesh*)d->mesh); }
void skin_main_note(const skin_main_draw* d)
{
    float palette[12 * 255];
    main_palette(d, palette);
    note_add((const gpu_mesh*)d->mesh, d->key, palette, d->bones, d->run[0].at);
    skin_main_drop(d);
}
void skin_main_left(int why, uint32_t at)
{
    const main_note n = { 0, 0, at, 0 };
    note_lock();
    s_left[why]++;
    if (why != SKIN_LEFT_COMMANDS) { if (at) note_put(n); else s_left_placeless++; }                   /* (those with other commands never ask) */
    __atomic_store_n(&s_note_checks, 1u, __ATOMIC_RELAXED);
    note_unlock();
}
