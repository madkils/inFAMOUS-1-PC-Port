/* What the main thread sends of a character's pieces, against the job the game packs for each of them: the job's list of places in
 * memory and its commands are read back, and every array, every matrix and every vertex input has to be the one the PC version names.
 * Then the check's side (character_note): it changes nothing, notes the same pieces, and those it leaves to their jobs with the place of
 * their first matrix, which has to be the one in the job's list. */
// pc: character_pieces.cpp
// translated: 0014D858 003E0400 0041A070 0041BEF0 003AA4C0 0041B840 0041B700
#include "translated_harness.h"
#include "../spu/skin_main.h"

using namespace harness;
enum { kMost = 8 };
enum : uint32_t { kMaterial = 0x008E7250, kJobs = 0x008E4190, kBuffer = 0x008E40D4, kWhereBuffer = 0x009689A4, kFrame = 0x008E3880, kIo = 0x00968A00 };

/* ---- the PC version's side ---- */
struct Sent { skin_main_piece p; uint8_t matrix[64 * 64]; uint32_t matrices; };
static Sent s_sent[kMost];
static int s_found, s_out, s_dropped, s_refuse, s_noted, s_leftOver;
static struct { int why; uint32_t at; } s_left[kMost];
extern "C" {
int skin_main_able(void) { return 1; }
int skin_main_on(void) { return 1; }
int skin_main_find(const skin_main_piece* p, skin_main_draw*)
{
    if (s_found == s_refuse) return 0;
    Sent& s = s_sent[s_found++];
    s.p = *p;
    s.matrices = 0;
    for (uint32_t r = 0; r < p->run_count; r++)
        for (uint32_t k = 0, first = r16(p->runs + 4 * r); k < r16(p->runs + 4 * r + 2); k++)
            memcpy(s.matrix + 64 * s.matrices++, p->matrix ? p->matrix : vm_base + p->matrices + 64 * (first + k), 64);
    return 1;
}
uint32_t skin_main_send(const skin_main_draw*) { return 0x1000u + (uint32_t)s_out++; }
void skin_main_drop(const skin_main_draw*) { s_dropped++; }
void skin_main_token(uint32_t list, uint32_t to[4]) { to[0] = 0x00010800; to[1] = 0; to[2] = __builtin_bswap32(list); to[3] = 0; }
void skin_main_note(const skin_main_draw*) { s_noted++; }
void skin_main_left(int why, uint32_t at) { if (s_leftOver < kMost) { s_left[s_leftOver].why = why; s_left[s_leftOver].at = at; } s_leftOver++; }
}

/* ---- the game's side: its jobs, as they are pushed ---- */
struct Job { uint32_t list, bytes; };
static Job s_job[kMost];
static int s_jobs;
static Addr s_matrixRoom;
static uint64_t answer(ppu_context* c, uint32_t address, int)
{
    if (address == 0x00495220) { w32((uint32_t)c->gpr[4], s_matrixRoom); return 0; }
    if (address == 0x0041F4D0 && s_jobs < kMost) {
        const Addr job = (uint32_t)c->gpr[5], list = r32(job + 0x1C) & ~15u;
        s_job[s_jobs++] = Job{list, job - list};
    }
    return 0;
}
/* a place in the job's input -> where in the game's memory it comes from */
static Addr placeOf(const Job& j, uint32_t offset)
{
    uint32_t at = 0;
    for (uint32_t k = 0; k < j.bytes; k += 8) {
        const uint32_t size = r32(j.list + k);
        if (offset < at + size) return r32(j.list + k + 4) + (offset - at);
        at += size;
    }
    return 0;
}
static bool s_say;
#define SAME(what, a, b) do { const uint32_t x = (a), y = (b); if (x != y) { if (s_say) fprintf(stderr, "  %s: job %X, pc %X\n", what, x, y); good = false; } } while (0)
static bool sameArray(const Job& j, const char* what, uint32_t offset, uint32_t size, Addr pc, uint32_t pcSize)
{
    bool good = true;
    SAME(what, size, pcSize);
    if (size) SAME(what, placeOf(j, offset), pc);
    return good;
}
static bool samePiece(const Job& j, const Sent& s)
{
    bool good = true;
    const skin_main_piece& p = s.p;
    const Addr stream = placeOf(j, 0);
    Addr at = stream + 2;
    const auto h = [&](int k) { return (uint32_t)r16(at + 2 * k); };
    SAME("04", h(0), 0x0400);
    const Addr mesh = placeOf(j, h(1));
    if (memcmp(vm_base + mesh, vm_base + p.attributes, 16)) { good = false; if (s_say) fprintf(stderr, "  attributes\n"); }
    at += 4;
    SAME("06", h(0), 0x0600); SAME("vertices", h(1), p.vertices); SAME("vertices left out", h(2), 0);
    at += 8;
    SAME("08", h(0), 0x0800); SAME("layout out", placeOf(j, h(1)), p.layout_out); SAME("layout in", placeOf(j, h(2)), p.layout_in);
    at += 6;
    for (uint32_t a = 0; a < (p.picture ? 3u : 1u); a++, at += 4) { SAME("0A", h(0), 0x0A00 + 0x10 * a); SAME("packed", placeOf(j, h(1)), p.packed[a]); }
    SAME("0C", h(0), 0x0C00); SAME("indices", placeOf(j, h(1)), p.indices); SAME("triangles", h(2), p.triangles);
    at += 8;
    SAME("0E", h(0), 0x0E00);
    at += 4;
    SAME("18", h(0), 0x1800);
    good = sameArray(j, "kinds", h(1), h(2), p.kinds, p.kinds_size) && good;
    good = sameArray(j, "shared", h(3), h(4), p.shared, p.shared_size) && good;
    good = sameArray(j, "each", h(5), h(6), p.each, p.each_size) && good;
    good = sameArray(j, "weights", h(7), h(9), p.weights, p.weights_size) && good;
    SAME("second weights", h(8), 0);
    at += 20;
    SAME("19", h(0), 0x1900); SAME("matrices", h(2), s.matrices);
    for (uint32_t k = 0, first = h(1); k < s.matrices; k++)
        if (memcmp(vm_base + placeOf(j, first + 64 * k), s.matrix + 64 * k, 64)) { good = false; if (s_say) fprintf(stderr, "  matrix %u\n", k); }
    at += 6;
    SAME("1F", h(0), 0x1F00); SAME("21", h(1), p.picture ? 0x2107 : 0x2101);
    return good;
}

/* where the first matrix lies in the game's memory that a job reads */
static Addr firstMatrixOf(const Job& j)
{
    const Addr stream = placeOf(j, 0);
    for (Addr at = stream + 2, end = stream + r16(stream); at < end;) {
        static const uint8_t kBytes[0x2B] = {2, 0, 0, 0, 4, 0, 8, 0, 6, 0, 4, 0, 8, 0, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 20, 6};
        const uint32_t code = r16(at) >> 8;
        if (code == 0x19) return placeOf(j, r16(at + 2));
        if (code >= sizeof kBytes || !kBytes[code]) return 0;
        at += kBytes[code];
    }
    return 0;
}
/* the check's side of a call: nothing is written; the pieces are noted, or left to their jobs */
static bool sameNotes(ppu_context* c, const uint8_t* before, Addr begin, int count)
{
    s_found = s_noted = s_leftOver = s_dropped = 0;
    game::character_note(c);
    if (memcmp(before, vm_base + kArena, kArenaBytes) || r32(kBuffer + 8) != begin) return false;
    if (s_refuse >= 0) return !s_noted && s_leftOver == count && s_dropped == s_refuse;
    return s_noted == count && s_found == count && !s_leftOver && !s_dropped;
}

/* how long the gap for a job is that begins at a place (0: none does) */
static uint32_t gapAt(Addr at)
{
    for (int k = 0; k < s_jobs; k++) {
        const Addr mesh = placeOf(s_job[k], r16(placeOf(s_job[k], 0) + 4));
        if (r32(mesh + 0x20) == at) return r32(mesh + 0x24);
    }
    return 0;
}
/* the vertex inputs that were set, one after the other: {register, value} */
struct Set { int n; uint32_t reg[256], value[256]; int lists; };
static void parse(Set* g, Addr from, Addr to, bool gaps)
{
    memset(g, 0, sizeof *g);
    while (from < to) {
        const uint32_t head = r32(from);
        if (!head) { from += 4; continue; }
        if (const uint32_t gap = gaps ? gapAt(from) : 0) { g->lists++; from += gap; continue; }
        if (!gaps && head == 0x00080100) { g->lists++; from += 16; continue; }
        const uint32_t n = head >> 18 & 0x7FF;
        for (uint32_t k = 0; k < n && g->n < 256; k++) { g->reg[g->n] = (head & 0x1FFC) + 4 * k; g->value[g->n++] = r32(from + 4 + 4 * k); }
        from += 4 + 4 * n;
    }
}

int main(int argc, char** argv)
{
    start(argc > 1 ? argv[1] : 0);
    s_answer = answer;
    int bad = 0, runs = 0, pieces = 0, jointed = 0, declined = 0, sets = 0;
    uint64_t bytes[2] = {};
    uint8_t* const before = (uint8_t*)malloc(kArenaBytes);
    for (; runs < 4000; runs++) {
        clearArena();
        /* the material */
        const bool picture = rnd(3) != 0;
        static const uint16_t kStreams[2][20] = {{0x0400, 0x0600, 0x0800, 0x0A00, 0x0C00, 0x0E00, 0x1800, 0x1900, 0x1F00, 0x2101, 0x2500, 0x2600, 0x2700, 0x2A10, 0},
                                                 {0x0400, 0x0600, 0x0800, 0x0A00, 0x0A10, 0x0A20, 0x0C00, 0x0E00, 0x1800, 0x1900, 0x1F00, 0x2107, 0x2500, 0x2700, 0x2A10, 0x2A20, 0}};
        const Addr commands = room(64), format = room(16), out = room(64), attributes = room(32), view = room(112);
        for (uint32_t k = 0, to = commands; k == 0 || kStreams[picture][k - 1]; k++) {
            if (rnd(20) == 0) { w16(to, rnd(2) ? 0x1A00 : 0x1500); to += 2; }        /* what does nothing */
            w16(to, kStreams[picture][k]); to += 2;
        }
        w32(format + 8, out); w16(out, 64);
        w8(attributes, 1);
        for (uint32_t a = 1; a < 16; a++) { w8(attributes + a, rnd(3) == 0 ? 0xF0 | (rnd(2) << 3) | rnd(8) : 0); w8(attributes + 16 + a, (uint8_t)rnd(64)); }
        if (picture) { w8(attributes + 2, 2); w8(attributes + 14, 3); }
        const uint32_t lod = rnd(3);
        memset(vm_base + kMaterial, 0, 88);
        w32(kMaterial + 4, (uint32_t[]){0x40, 0x20, 0x10, 1, 0x71}[rnd(5)] | (rnd(2) ? 8 : 0));
        w32(kMaterial + 8, format); w32(kMaterial + 0xC, attributes); w32(kMaterial + 0x10, commands); w32(kMaterial + 0x18, view); w32(kMaterial + 0x38, lod);
        w32(kMaterial + 0x3C, r32(0x0076FEDC)); w32(kMaterial + 0x50, ~0u);
        /* where jobs and commands go */
        const Addr queue = room(64), jobs = room(32), memory = room(0x20000, 64), buffer = room(0x8000, 128), io = room(0x2000), counts = room(64);
        memset(vm_base + kJobs, 0, 0x24);
        w32(kJobs, queue); w32(queue, room(256)); w32(queue + 4, 0x4000); w32(kJobs + 4, queue); w32(kJobs + 8, queue); w32(kJobs + 0xC, jobs);
        w32(kJobs + 0x18, 0x1230000); w32(kJobs + 0x1C, 0x4560000);
        w32(jobs, memory); w32(jobs + 4, memory + 0x20000);
        w32(kFrame + 0x914, counts); w32(counts + 0x24, 512); w32(counts + 0x28, 3);
        w32(kIo + 0x34, io);
        for (uint32_t k = 0; k < 0x1000; k++) w16(io + 2 * k, (uint16_t)(k & 0xFF));
        const Addr begin = buffer + 4 * rnd(32);
        w32(kWhereBuffer, kBuffer); w32(kBuffer, buffer); w32(kBuffer + 4, buffer + 0x8000); w32(kBuffer + 8, begin); w32(kBuffer + 12, 0);
        s_matrixRoom = room(128);
        /* the part */
        const bool joints = rnd(3) != 0;
        const Addr part = room(32), mesh = room(64), holder = room(16), owner = room(700), pose = room(32);
        const uint32_t count = 1 + rnd(kMost), bones = joints ? 1 + rnd(40) : 1;
        w32(part + 4, holder); w32(holder + 4, owner); w32(part + 0xC, mesh); w32(part + 0x14, pose);
        w16(mesh + 6, joints ? 0x100 : 0);
        w3(mesh + 40, rndf(-5, 5), rndf(-5, 5), rndf(-5, 5));
        w32(mesh + 56, count);
        w32(owner + 0x188, rnd(2));
        for (uint32_t k = 0; k < 2; k++) {
            const Addr matrices = room(64 * 64);
            for (uint32_t i = 0; i < 64 * 16; i++) wf(matrices + 4 * i, rndf(-100, 100));
            w32(owner + 400 + 96 * k + 0x48, matrices);
        }
        const Addr rows = room(48), place = room(64);
        for (uint32_t i = 0; i < 12; i++) wf(rows + 4 * i, rndf(-3, 3));
        for (uint32_t i = 0; i < 16; i++) wf(place + 4 * i, (i & 3) == 3 ? (i == 15 ? 1.0f : 0.0f) : rndf(-300, 300));
        w32(pose + 8, rows); w32(pose + 12, place);
        const Addr all = room(48 * count);
        w32(mesh + 52, all);
        for (uint32_t n = 0; n < count; n++) {
            const Addr piece = all + 48 * n, streams = room(8 * 16), triangles = room(48), skin = room(48 * 3), vertices = room(24), in = room(128), indexes = room(12);
            const uint32_t packed = rnd(4);
            w32(piece, streams); w32(piece + 4, triangles); w32(piece + 8, indexes); w32(piece + 0xC, skin); w32(piece + 0x10, room(16)); w8(piece + 0x21, (uint8_t)packed);
            w32(piece + 0x24, vertices); w32(piece + 0x28, in);
            w16(in, 128);
            for (uint32_t k = 0; k < 16; k++) { w32(streams + 8 * k, room(16) + rnd(16)); w32(streams + 8 * k + 4, rnd() & 0x8FFFFFFF); }
            for (uint32_t a = 0; a < 3; a++) for (uint32_t k = 0; k < 4; k++) w8(in + 8 + 8 * a + 4 + k, k < 3 ? 8 + rnd(5) : 0);
            for (uint32_t l = 0; l < 3; l++) {
                const uint32_t v = 4 + rnd(600);
                w16(vertices + 8 * l, (uint16_t)(v / 2)); w16(vertices + 8 * l + 2, (uint16_t)(v - v / 2));
                w16(triangles + 16 * l, (uint16_t)(1 + rnd(900))); w32(triangles + 16 * l + 8, room(16) + 2 * rnd(8));
                const Addr k = skin + 48 * l;
                w16(k, (uint16_t)((v + 3) / 4));
                for (uint32_t i = 0; i < 4; i++) {
                    if (i) w16(k + 2 * i, rnd(5) ? (uint16_t)(1 + rnd(900)) : 0);
                    if (r16(k + 2 * i) || rnd(2)) w32(k + 0xC + 4 * i, room(16) + rnd(16));
                }
                uint32_t left = bones, runsOf = 0, first = joints ? rnd(4) : 0;
                const Addr run = room(4 * 40);
                while (left && first < 60 && runsOf < 36) {
                    uint32_t m = 1 + rnd(left);
                    if (first + m > 60) m = 60 - first;
                    w16(run + 4 * runsOf, (uint16_t)first); w16(run + 4 * runsOf + 2, (uint16_t)m);
                    left -= m; first += m + rnd(3); runsOf++;
                }
                w16(k + 8, (uint16_t)runsOf); w32(k + 0x20, run);
            }
        }

        ppu_context c;
        cleanContext(&c);
        c.gpr[3] = part;
        memcpy(before, vm_base + kArena, kArenaBytes);
        s_found = s_out = s_dropped = s_jobs = 0;
        s_refuse = rnd(10) == 0 ? (int)rnd(count) : -1;
        const bool taken = game::character_draw(&c);
        bool good = true;
        if (s_refuse >= 0) {                                     /* one is not there yet: nothing is done */
            good = !taken && s_dropped == s_refuse && !s_out && !memcmp(before, vm_base + kArena, kArenaBytes) && r32(kBuffer + 8) == begin;
            good = sameNotes(&c, before, begin, (int)count) && good;
            cleanContext(&c);
            c.gpr[3] = part;
            func_0014D858(&c);
            good = good && s_jobs == (int)count;
            for (int k = 0; good && k < s_jobs; k++) good = s_left[k].why == SKIN_LEFT_MESH && s_left[k].at == (joints ? firstMatrixOf(s_job[k]) : 0);
            declined++;
        } else {
            static Set pc, game;
            good = taken && s_found == (int)count && s_out == (int)count && !s_dropped;
            parse(&pc, begin, r32(kBuffer + 8), false);
            bytes[0] += r32(kBuffer + 8) - begin;
            memcpy(vm_base + kArena, before, kArenaBytes);
            w32(kBuffer + 8, begin);
            cleanContext(&c);
            c.gpr[3] = part;
            good = sameNotes(&c, before, begin, (int)count) && good;         /* (s_sent is now what was noted) */
            func_0014D858(&c);
            parse(&game, begin, r32(kBuffer + 8), true);
            bytes[1] += r32(kBuffer + 8) - begin;
            good = good && s_jobs == (int)count && pc.lists == (int)count && game.lists == (int)count && pc.n == game.n && !memcmp(pc.reg, game.reg, sizeof pc.reg) && !memcmp(pc.value, game.value, sizeof pc.value);
            s_say = bad < 4;
            if (!good && s_say) fprintf(stderr, "run %d: taken %d, pieces %u, found %d, jobs %d, lists %d/%d, inputs set %d/%d\n", runs, taken, count, s_found, s_jobs, game.lists, pc.lists, game.n, pc.n);
            for (int k = 0; k < s_jobs && k < s_found; k++) good = samePiece(s_job[k], s_sent[k]) && good;
            pieces += s_found;
            jointed += joints ? s_found : 0;
            sets += pc.n;
        }
        if (!good) bad++;
    }
    printf("character_pieces: %d runs, %d different; %d pieces (%d with joints), %d vertex inputs, %d declined; bytes of commands: %llu, the game's %llu\n", runs, bad, pieces, jointed, sets, declined,
           (unsigned long long)bytes[0], (unsigned long long)bytes[1]);
    return bad != 0;
}
