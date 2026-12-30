/* Materials without patched programs (PS3_PC_MATERIALS, on by default; what goes to the renderer: ps3emu/pc_material.h; the
 * whole way and its counts: docs/MATERIALS.md).
 *
 * The game's way: a constant of a fragment program stands in the program's code. 0025CD40 and 0025BB90, the only two functions
 * that change one, copy the whole program into a buffer of the frame (0025BB08) and write the value wherever the program uses it;
 * the renderer then finds out from the bytes what that was.
 *
 * Here a program is taken apart once. Where the copy would stand there is a block with the rows of constants, and the command
 * that names the copy names the block: at the same moments, so order and lifetime are the game's. A material's own program gets a
 * block, too, one a frame: its draws need no look at the code either. Vertex programs, which the game writes into the command
 * buffer whole for each material it begins, go over as a pointer to a copy made once.
 *
 * A fragment program (material +0x1C): +0 its bytes, +4, +6 a bit each for ten textures, +8 settings, +0xC where the chip finds
 * it, +0x10 where its code is, counted from here, +0x18 for each constant where its list is: {how many (16 bits), the places in
 * units of 16 bytes (16 bits each)}. Material +0x24: the copy (or 0), +0x28 a byte: the chip has not been told of it yet.
 *
 * What stays the game's way, material by material: programs with a branch or without an end, constants at a place where no
 * instruction reads one, materials whose program the draw list job reads and patches itself (bytes +0x1FC, +0x2C0), a full
 * buffer. Where a block stands already, the whole program is made from it first. */
#include <stdio.h>
#include <stdlib.h>

#include "material_records.h"
#include "ps3emu/pc_stats.h"

namespace game {
namespace {

enum Why : uint8_t { FITS, BRANCH, NO_END, PLACE, JOB, ROOM, OTHER, kWhys };
const char* const kWhy[kWhys] = {"", "a branch in the program", "no end found", "a constant where no instruction reads one",
    "the draw list job reads the program", "the frame's buffer is full", "another program in the copy, or too many places"};

/* ---- counters --------------------------------------------------------------------------------------------------- */

struct Counters {
    uint64_t *begun, *materials, *copies, *copyBytes, *patches, *blocks, *same, *rowBytes, *oldWay, *unfit, *vertexRecords, *vertexBytes, *ready;
} s_n;
uint64_t s_why[kWhys];                                           /* patches that went the game's way */
uint32_t s_unfit[kWhys], s_programs, s_vertexPrograms, s_settled, s_changedCode;

__attribute__((constructor)) void registerCounters()
{
    const auto count = [](const char* name, const char* what) { return pc_stat_slot(PC_MATERIAL_GROUP, name, what, PC_STAT_COUNT); };
    s_n.begun = count("materials begun", "0025E418: programs and view of a material written");
    s_n.materials = count("different materials", "of those begun");
    s_n.patches = count("patches", "0025CD40, 0025BB90: constants of a fragment program set");
    s_n.copies = count("programs copied", "whole programs copied to change a constant (by the PC version of 0025CD40)");
    s_n.copyBytes = count("program bytes copied", "for that");
    s_n.blocks = count("constant blocks written", "for a changed constant, or a program's first use in a frame");
    s_n.same = count("constant blocks unchanged", "patches with the values that were there already");
    s_n.rowBytes = count("constant bytes written", "rows of blocks");
    s_n.oldWay = count("patches the game's way", "with PS3_PC_MATERIALS on: what does not fit");
    s_n.vertexRecords = count("vertex programs by pointer", "instead of their instructions");
    s_n.vertexBytes = count("vertex program bytes written", "into the command buffer");
    s_n.unfit = pc_stat_slot(PC_MATERIAL_GROUP, "programs that do not fit", "fragment programs without a record", PC_STAT_LEVEL);
    s_n.ready = pc_stat_slot(PC_MATERIAL_GROUP, PC_MATERIAL_READY, "the renderer takes blocks for programs", PC_STAT_LEVEL);
    const char* on = getenv("PS3_PC_MATERIALS");
    pc_switch_add("PS3_PC_MATERIALS", PC_MATERIAL_GROUP, "constants of materials in blocks, not in patched programs", !(on && *on == '0'), 0);
}

/* ---- is it on? ---------------------------------------------------------------------------------------------------- */

/* 0 off, 1 on, 2 with the patched program behind each block */
int mode()
{
    static int m = -1;
    if (LIKELY(m >= 0)) return m;
    const char* e = getenv("PS3_PC_MATERIALS");
    int want = !e || !*e ? 1 : (*e == '1' || *e == '2') && !e[1] ? *e - '0' : 0;
    if (want) {
        /* all who touch a copy have to know blocks, and a new program at an old place must not go unseen */
        const auto runs = [](uint32_t a) { const ppu_hook_fn f = ppu_hook_get(a); return f && ppu_hook_set(a, f); };
        const char* missing = g_checking ? "PS3_PC_MAIN1_CHECK compares with the game's way" : !runs(0x0025CD40) ? "0025CD40 is off" : !runs(0x0025BB90) ? "0025BB90 is off"
                              : !runs(0x0025FD30) ? "0025FD30 is off" : s_n.ready == s_n.begun ? "no room for counters" : 0;
        if (missing) want = 0;
        fprintf(stderr, missing ? "[materials] PS3_PC_MATERIALS stays off: %s\n" : "[materials] on%s: constants of materials go to the renderer in blocks (PS3_PC_MATERIALS)\n",
                missing ? missing : want == 2 ? ", checked" : "");
    }
    return m = want;
}
/* the renderer says when it understands blocks; the tables here are the main thread's */
PC_INLINE bool ready(const ppu_context* c) { return mode() && __atomic_load_n(s_n.ready, __ATOMIC_RELAXED) == 1 && mainThread(c); }

/* ---- the frame ------------------------------------------------------------------------------------------------------ */

uint32_t s_frame, s_generation = 1;                              /* frames begun; how often materials were loaded */
void report();

/* Which frame's buffer is it? The half in use, and the turn of the queue of memory to be freed (0032D9F0: 0 .. 3, one on a frame) */
uint32_t frameNow()
{
    static uint32_t last;
    const uint32_t now = (load32(0x00918120 + 0x2008) & 0xFF) << 1 | (load32(kPrograms + 4) & 1) | load32(kPrograms + 8) << 8;
    if (UNLIKELY(now != last)) {
        last = now;
        if (++s_frame % 1800 == 0 && mode()) report();
    }
    return s_frame;
}

/* ---- memory for a frame --------------------------------------------------------------------------------------------- */

PC_INLINE uint32_t round128(uint32_t bytes) { return (bytes + 127) & ~127u; }

/* 0032DC80 the next `room` bytes (a multiple of 128) of this frame's buffer; 0 = full, nothing was taken */
Addr takeRoom(uint32_t room)
{
    const Addr used = kPrograms + 0xC;
    if (UNLIKELY(!gamePage(used))) return 0;                     /* (watched since the game's own code took some once: swapWord) */
    uint32_t raw = __atomic_load_n((const uint32_t*)(const void*)(vm_base + used), __ATOMIC_ACQUIRE);
    Addr at;
    do {
        at = __builtin_bswap32(raw);
        if (UNLIKELY(!at || (at & 15) || (uint64_t)at + room > load32(kPrograms + 0x10) || !plainPages(at, room))) return 0;
    } while (!swapWord(used, raw, __builtin_bswap32(at + room)));
    return at;
}

/* ---- programs taken apart -------------------------------------------------------------------------------------------- */

uint64_t hashOf(const uint8_t* p, uint32_t bytes)
{
    uint64_t h = bytes * 0x9E3779B97F4A7C15ull, v;
    for (; bytes >= 8; p += 8, bytes -= 8) {
        memcpy(&v, p, 8);
        h = (h ^ v) * 0x9FB21C651E98DF25ull;
        h ^= h >> 32;
    }
    return h;
}
/* records by what they say: areas come and go, their programs come back at other places */
template <class Record> struct ByContent {
    struct Entry { uint64_t hash; const Record* record; } *entries;
    uint32_t room, n;
    template <class Same> const Record* find(uint64_t hash, const Same& same) const
    {
        for (uint32_t i = (uint32_t)hash; room; i++) {
            const Entry& e = entries[i & (room - 1)];
            if (!e.record) break;
            if (e.hash == hash && same(e.record)) return e.record;
        }
        return 0;
    }
    bool add(uint64_t hash, const Record* r)
    {
        if (n * 2 >= room) {
            const uint32_t more = room ? room * 2 : 1024;
            Entry* const to = (Entry*)calloc(more, sizeof(Entry));
            if (!to) return false;
            for (uint32_t k = 0; k < room; k++) {
                if (!entries[k].record) continue;
                uint32_t i = (uint32_t)entries[k].hash;
                while (to[i & (more - 1)].record) i++;
                to[i & (more - 1)] = entries[k];
            }
            free(entries);
            entries = to; room = more;
        }
        uint32_t i = (uint32_t)hash;
        while (entries[i & (room - 1)].record) i++;
        entries[i & (room - 1)] = Entry{hash, r};
        n++;
        return true;
    }
};
ByContent<pc_fragment_program> s_fragments;
ByContent<pcr_vprog> s_vertices;

/* a program's record, from its code; 0: it does not fit, *why */
const pc_fragment_program* takeApart(Addr at, uint32_t room, Why* why)
{
    const uint8_t* const code = vm_base + at;
    uint32_t count;
    const int32_t bytes = pc_program_walk(code, room, 0, 0, &count);
    if (bytes <= 0) { *why = bytes < 0 ? BRANCH : NO_END; return 0; }
    const uint64_t hash = hashOf(code, (uint32_t)bytes);
    if (const pc_fragment_program* p = s_fragments.find(hash, [&](const pc_fragment_program* r) { return r->bytes == (uint32_t)bytes && !memcmp(r->code, code, (size_t)bytes); })) return p;

    uint8_t* const memory = (uint8_t*)malloc(sizeof(pc_fragment_program) + 16 * (size_t)count + (size_t)bytes + 2 * (size_t)count);
    *why = OTHER;
    if (!memory) return 0;
    pc_fragment_program* const p = (pc_fragment_program*)(void*)memory;
    uint32_t (*const rows)[4] = (uint32_t (*)[4])(void*)(memory + sizeof(pc_fragment_program));
    uint8_t* const kept = memory + sizeof(pc_fragment_program) + 16 * (size_t)count;
    uint16_t* const place = (uint16_t*)(void*)(kept + bytes);
    memcpy(kept, code, (size_t)bytes);
    if (pc_program_walk(kept, (uint32_t)bytes, place, count, &p->count) != bytes || p->count != count) { free(memory); return 0; }
    memset(p->row_of, 0xFF, sizeof p->row_of);
    for (uint32_t r = 0; r < count; r++) {
        for (uint32_t k = 0; k < 4; k++) rows[r][k] = pc_program_word(kept + 16 * (uint32_t)place[r] + 4 * k);
        if (place[r] < 256) p->row_of[place[r]] = (uint16_t)r;
    }
    p->magic = PC_PROGRAM_MAGIC; p->id = s_fragments.n; p->bytes = (uint32_t)bytes;
    p->code = kept; p->place = place; p->rows = rows;
    if (!s_fragments.add(hash, p)) { free(memory); return 0; }
    *why = FITS;
    return p;
}

/* What is known of the program at an address. Looked at again only after materials were loaded (or when its first words differ). */
struct Kept {
    Addr program;
    uint32_t generation, bytes, offset, chip;
    const pc_fragment_program* made;
    Why why;
    bool own;                                                    /* what the chip finds at +0xC is this very code */
    Addr block;                                                  /* this frame's, with the constants it was loaded with */
    uint32_t frame, serial, place;
};
template <class T, uint32_t kRoom> struct ByAddress {
    T entries[kRoom];
    uint32_t n;
    /* the entry of an address; a new one is empty but for it. (Full: all are forgotten, their records stay) */
    T& at(Addr program)
    {
        for (uint32_t i = (program >> 4) * 0x9E3779B1u >> 16; ; i++) {
            T& e = entries[i & (kRoom - 1)];
            if (e.program == program) return e;
            if (e.program) continue;
            if (UNLIKELY(n >= kRoom - kRoom / 4)) { memset(entries, 0, sizeof entries); n = 0; return at(program); }
            n++;
            e.program = program;
            return e;
        }
    }
};
ByAddress<Kept, 4096> s_kept;

/* what the chip finds at a place (as in 0x08E4); 0: not known */
Addr behindPlace(uint32_t place)
{
    const Addr maps = 0x00968A00;
    if ((place & 3) == 1) return load32(maps) + (place & ~3u);
    if ((place & 3) != 2) return 0;
    const Addr pages = load32(maps + 0x34);                      /* for each MB of memory the chip's number for it */
    for (uint32_t mb = 0; pages && mb < 4096; mb++)
        if (load16(pages + 2 * mb) == place >> 20) return mb << 20 | (place & 0xFFFFC);
    return 0;
}

Kept& kept(Addr program)
{
    Kept& k = s_kept.at(program);
    const uint32_t generation = __atomic_load_n(&s_generation, __ATOMIC_ACQUIRE), bytes = load32(program), offset = load32(program + 0x10), chip = load32(program + 0xC);
    const uint8_t* const code = vm_base + program + offset;
    if (LIKELY(k.generation == generation && k.bytes == bytes && k.offset == offset && k.chip == chip && (!k.made || !memcmp(k.made->code, code, 16)))) {
        if (UNLIKELY(mode() == 2) && k.made && memcmp(k.made->code, code, k.made->bytes)) s_changedCode++;     /* (the log says so: never expected) */
        else return k;
    }
    if (!k.generation) s_programs++;
    if (k.why) s_unfit[k.why]--;
    k = Kept{program, generation, bytes, offset, chip, 0, FITS, false, 0, 0, 0, 0};
    if (!bytes || bytes > 0x10000 || !offset) k.why = NO_END;
    else k.made = takeApart(program + offset, bytes, &k.why);
    if (k.why) s_unfit[k.why]++;
    if (k.made) {
        const Addr there = behindPlace(chip);
        k.own = there && !memcmp(vm_base + there, k.made->code, k.made->bytes);
    }
    pc_stat_set(s_n.unfit, s_unfit[BRANCH] + s_unfit[NO_END] + s_unfit[PLACE] + s_unfit[OTHER]);
    return k;
}

/* ---- blocks ------------------------------------------------------------------------------------------------------------ */

PC_INLINE pc_constant_block* blockAt(Addr at) { return (pc_constant_block*)pc_block_at(vm_base + at); }
uint32_t s_serial;
/* the rows are written: the renderer knows them by this number */
PC_INLINE void sign(pc_constant_block* b)
{
    b->serial = ++s_serial;
    b->check = pc_block_check(b->serial, b->program);
}
/* a row where the program has it */
PC_INLINE void putRow(uint8_t* program, const pc_fragment_program* p, uint32_t row, const uint32_t (&value)[4])
{
    for (uint32_t k = 0; k < 4; k++) pc_program_put(program + 16 * (uint32_t)p->place[row] + 4 * k, value[k]);
}
void putProgram(uint8_t* to, const pc_fragment_program* p, const uint32_t (*rows)[4])
{
    memcpy(to, p->code, p->bytes);
    for (uint32_t r = 0; r < p->count; r++) putRow(to, p, r, rows[r]);
}

/* a new block with these rows; programBytes: how much the game reserves for the whole program. 0 = no room */
Addr newBlock(const pc_fragment_program* p, const uint32_t (*rows)[4], uint32_t programBytes)
{
    const uint32_t bytes = PC_BLOCK_HEAD + 16 * p->count, full = mode() == 2 ? round128(bytes) : 0;
    const uint32_t room = round128(bytes) + (full ? round128(programBytes > p->bytes ? programBytes : p->bytes) : 0);
    const Addr at = takeRoom(room);
    if (!at) return 0;
    pc_constant_block* const b = (pc_constant_block*)(void*)(vm_base + at);
    b->magic = PC_BLOCK_MAGIC; b->program = p; b->full = full; b->told = 0; b->count = p->count;
    memcpy(b->rows, rows, 16 * (size_t)p->count);
    if (UNLIKELY(full != 0)) putProgram(vm_base + at + full, p, rows);
    sign(b);
    storedPages(at, room);
    pc_stat_add(s_n.blocks, 1);
    pc_stat_add(s_n.rowBytes, 16 * p->count);
    return at;
}

/* The whole program in place of a material's block, for those who patch and read it the PS3's way */
void settle(Addr material)
{
    const Addr at = load32(material + 0x24);
    const pc_constant_block* const b = at ? blockAt(at) : 0;
    if (!b) return;
    const uint32_t reserved = load32(load32(material + 0x1C)), bytes = reserved > b->program->bytes && reserved <= 0x10000 ? reserved : b->program->bytes;
    const Addr copy = takeRoom(round128(bytes));
    if (copy) {
        putProgram(vm_base + copy, b->program, b->rows);
        storedPages(copy, bytes);
    } else {
        store8(material + 0x28, 0);                              /* (the game's own copy finds no room either) */
    }
    store32(material + 0x24, copy);
    s_settled++;
}

/* are the instructions there this program's? (its constants may be others) */
bool sameCode(const pc_fragment_program* p, const uint8_t* there)
{
    for (uint32_t block = 0, row = 0; block < p->bytes / 16; block++) {
        if (row < p->count && p->place[row] == block) { row++; continue; }
        if (memcmp(p->code + 16 * block, there + 16 * block, 16)) return false;
    }
    return true;
}

/* ---- vertex programs --------------------------------------------------------------------------------------------------- */

struct KeptVertex { Addr program; uint32_t generation, head, offset; const pcr_vprog* made; };
ByAddress<KeptVertex, 4096> s_keptVertices;

/* 0041AA70 a vertex program: +0 how many instructions (16 bits), +2 where it goes, +0x12 where its instructions are */
const pcr_vprog* takeVertex(Addr at)
{
    const uint32_t n = load16(at), start = load16(at + 2), words = 4 * n;
    const Addr code = at + load16(at + 0x12);
    if (!n || start + n > 512) return 0;                         /* (it would go round the end of the chip's memory) */
    const uint64_t hash = hashOf(vm_base + code, 4 * words) ^ start;
    const auto same = [&](const pcr_vprog* r) {
        if (r->load != start || r->ninst != n) return false;
        for (uint32_t k = 0; k < words; k++) if (PCR_VPROG_WORDS(r)[k] != load32(code + 4 * k)) return false;
        return true;
    };
    if (const pcr_vprog* p = s_vertices.find(hash, same)) return p;
    pcr_vprog* const p = (pcr_vprog*)malloc(sizeof(pcr_vprog) + 4 * (size_t)words);
    if (!p) return 0;
    *p = pcr_vprog{PCR_VPROG_MAGIC, start, n, 0};
    uint32_t* const to = (uint32_t*)(void*)(p + 1);
    for (uint32_t k = 0; k < words; k++) to[k] = load32(code + 4 * k);
    if (!s_vertices.add(hash, p)) { free(p); return 0; }
    return p;
}

/* ---- the log --------------------------------------------------------------------------------------------------------------- */

void report()
{
    char text[512];
    int n = 0;
    for (int w = 1; w < kWhys; w++) {
        if (!s_unfit[w] && !s_why[w]) continue;
        n += snprintf(text + n, sizeof text - (size_t)n, "%s%s (%u programs, %llu patches)", n ? "; " : "", kWhy[w], s_unfit[w], (unsigned long long)s_why[w]);
        if (n >= (int)sizeof text) { n = (int)sizeof text - 1; break; }
    }
    text[n] = 0;
    fprintf(stderr, "[materials] frame %u: %u fragment programs seen, %u kinds of code prepared, %u vertex programs; the game's way: %s; "
            "%u whole programs made from blocks, code changed without a load %u\n",
            s_frame, s_programs, s_fragments.n, s_vertexPrograms, n ? text : "none", s_settled, s_changedCode);
}

}   /* namespace */

/* ---- for draw_materials.cpp --------------------------------------------------------------------------------------------------- */

void program_copied(uint32_t bytes)
{
    pc_stat_add(s_n.copies, 1);
    pc_stat_add(s_n.copyBytes, bytes);
}
void vertex_words(uint32_t bytes) { pc_stat_add(s_n.vertexBytes, bytes); }

void material_begun(Addr material)
{
    static struct { Addr material; uint32_t frame; } seen[1024];
    const uint32_t frame = frameNow();
    pc_stat_add(s_n.begun, 1);
    for (uint32_t i = (material >> 4) * 0x9E3779B1u >> 22, k = 0; k < 16; i++, k++) {
        auto& s = seen[i & 1023];
        if (s.frame == frame && s.material != material) continue;
        if (s.frame == frame) return;
        s.material = material; s.frame = frame;
        break;
    }
    pc_stat_add(s_n.materials, 1);
}

uint32_t begun_program(const ppu_context* c, Addr fragment)
{
    if (!ready(c)) return load32(fragment + 0xC);
    Kept& k = kept(fragment);
    if (!k.made || !k.own) return k.chip;
    const uint32_t frame = frameNow();
    if (k.block && k.frame == frame && k.block >= load32(kPrograms + 8) && k.block < load32(kPrograms + 0xC)) {
        const pc_constant_block* const b = blockAt(k.block);
        if (LIKELY(b && b->serial == k.serial)) return k.place;
    }
    k.block = 0;
    const Addr at = newBlock(k.made, k.made->rows, k.bytes);
    if (!at) return k.chip;
    const uint32_t place = programPlace(at);
    if (place == 0xFFFFFFFF) return k.chip;
    k.block = at; k.frame = frame; k.place = place;
    k.serial = blockAt(at)->serial;
    return place;
}

const pcr_vprog* vertex_record(const ppu_context* c, Addr vertex)
{
    if (!ready(c)) return 0;
    KeptVertex& k = s_keptVertices.at(vertex);
    const uint32_t generation = __atomic_load_n(&s_generation, __ATOMIC_ACQUIRE), head = load32(vertex), offset = load16(vertex + 0x12);
    if (UNLIKELY(k.generation != generation || k.head != head || k.offset != offset || mode() == 2)) {
        const pcr_vprog* const was = k.generation == generation && k.head == head && k.offset == offset ? k.made : 0;
        if (!k.generation) s_vertexPrograms++;
        k = KeptVertex{vertex, generation, head, offset, takeVertex(vertex)};
        if (was && was != k.made) s_changedCode++;
    }
    if (k.made) pc_stat_add(s_n.vertexRecords, 1);
    return k.made;
}

bool patch_block(const ppu_context* c, Addr material, uint32_t first, int32_t count, const uint32_t (*values)[4])
{
    pc_stat_add(s_n.patches, 1);
    if (!mode()) return false;
    if (count <= 0) { settle(material); return false; }
    const Addr fragment = load32(material + 0x1C), at = load32(material + 0x24);
    const bool fresh = load8(material + 0x28);
    pc_constant_block* now = at ? blockAt(at) : 0;
    if (fresh && !now) return false;                             /* a copy is being filled the game's way */

    /* which rows are they? */
    enum { kMost = 256 };
    uint16_t row[kMost], source[kMost];
    uint32_t n = 0;
    Why why = FITS;
    const pc_fragment_program* made = 0;
    if (!ready(c)) {
        if (!now) return false;
        why = OTHER;
    } else if (load8(material + 0x1FC) || load8(material + 0x2C0)) {
        why = JOB;
    } else {
        Kept& k = kept(fragment);
        made = k.made;
        why = k.why;
        if (!why && now && now->program != made) why = OTHER;
        for (int32_t i = 0; !why && i < count; i++) {
            const Addr list = fragment + load32(fragment + 0x18 + 4 * (first + (uint32_t)i));
            for (uint32_t j = 1, places = load16(list); j <= places; j++) {
                const uint16_t r = made->row_of[load16(list + 2 * j) & 0xFF];
                if (r == PC_NO_ROW) {
                    k.why = why = PLACE;
                    s_unfit[PLACE]++;
                    break;
                }
                if (n == kMost) { why = OTHER; break; }
                row[n] = r;
                source[n++] = (uint16_t)i;
            }
        }
        /* a whole program there (the one it was loaded with, or a copy): of the same code? */
        if (!why && at && !now && !sameCode(made, vm_base + at)) why = OTHER;
    }

    uint32_t others = 0;
    Addr to = at;
    if (!why && now) {
        for (uint32_t j = 0; j < n; j++) others += memcmp(now->rows[row[j]], values[source[j]], 16) != 0;
        if (!others) {                                           /* the chip is told again all the same: the game's way would do so */
            if (!fresh) {
                now->told = 1;
                storedPages(at, PC_BLOCK_HEAD);
                store8(material + 0x28, 1);
            }
            pc_stat_add(s_n.same, 1);
            return true;
        }
    }
    if (!why && (!now || !fresh || now->told)) {                 /* a command names it already, the chip may still read it: a new one */
        if (now || !at) {
            to = newBlock(made, now ? now->rows : made->rows, load32(fragment));
        } else {
            uint32_t rows[256][4];
            if (made->count > 256) to = 0;
            else {
                for (uint32_t r = 0; r < made->count; r++)
                    for (uint32_t k = 0; k < 4; k++) rows[r][k] = pc_program_word(vm_base + at + 16 * (uint32_t)made->place[r] + 4 * k);
                to = newBlock(made, rows, load32(fragment));
            }
        }
        if (!to) why = ROOM;
    }
    if (UNLIKELY(why)) {
        s_why[why]++;
        pc_stat_add(s_n.oldWay, 1);
        settle(material);
        return false;
    }

    pc_constant_block* const b = blockAt(to);
    for (uint32_t j = 0; j < n; j++) {
        memcpy(b->rows[row[j]], values[source[j]], 16);
        if (UNLIKELY(b->full != 0)) putRow(vm_base + to + b->full, made, row[j], values[source[j]]);
    }
    sign(b);
    storedPages(to, b->full ? b->full + made->bytes : PC_BLOCK_HEAD + 16 * made->count);
    pc_stat_add(s_n.rowBytes, 16 * n);
    if (to != at) {
        store32(material + 0x24, to);
        store8(material + 0x28, 1);
    }
    return true;
}

/* 0025FD30 the materials of an area are there (their file): programs may stand where others stood. The game's version does the work */
bool materials_loaded(ppu_context*)
{
    __atomic_fetch_add(&s_generation, 1, __ATOMIC_ACQ_REL);
    return false;
}

}   /* namespace game */
