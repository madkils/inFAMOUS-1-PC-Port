/* The commands of a tree of poses (003FD108) next to the translated ones: random trees, clips that have nothing for the pose among
 * them. The PC version leaves poses without joints out, so what is compared is what the commands mean: both lists are carried
 * out with a sign in place of each joint, and the pose at the end has to have the same joints with the same signs.
 * With PS3_PC_EMPTY_POSES=0 every byte has to be the same. Then whole characters (003FD620): the places in the job's memory, too. */
// pc: animation_commands.cpp pose_rate.cpp
// translated: 003FD108 003FAE70 003FA538 003F2EA0 003F0BD0 003F0A90 003EFF90 003F0BA0 003F7318 003F7380 003F0800 003F0900 003FF4E8 003F1920
// translated: 003FD620 003F7A18 003EF048 003EEBF8 003FD4D8 003F7910 003F86A0 003EEE28 003FB830 003F8538 003EEBD0 003EEA48 003EE598 003EE730 003EF698
// translated: 003EF3B8 003EE588 003EF2D0 003F7690 003F81A8 003EF740 003F7290
// translated: 003FF320 003FF168 003FE690 003FE5D0 003FE7E8 003FE770 003F2E58 003F22E0 003F0660 003F04A8 003F02F0 003F0148
#include "translated_harness.h"

using namespace harness;

enum : uint32_t { kDepth = 14, kLists = 0x1000 };
static Addr s_context, s_pose, s_set, s_places, s_masks, s_skeleton, s_commands, s_entries, s_commandsBefore, s_entriesBefore;
static uint32_t s_kind;                                          /* 0: the first joints, 1: those behind 128, 2: loose floats only, 3: joints and floats */
static int s_clips, s_empty;

static Addr clip()
{
    const bool nothing = s_kind && s_kind < 3 && rnd(5) < 2;
    const uint32_t bones = r32(s_skeleton + 4);
    const Addr at = room(0x80 + 64), parts = at + 0x40;
    w32(at + 4, nothing ? (s_kind == 1 ? 100u << 16 | (bones & 0xFFFF) : bones & 0xFFFF0000u) : rnd(3) ? bones : (bones & 0xFFFF0000u) + (rnd(2) ? 1 : 0) + (bones & 0xFFFF));
    w16(at + 0xC, nothing ? 1 : 2);
    w32(at + 0x14, 0x40);
    const uint32_t frames = rnd(6) ? 0 : 1 + rnd(3);
    w16(at + 0x20, frames == 2 ? 0x20 : frames == 3 ? 0x10 : 0);
    w16(at + 0x22, 1 + rnd(200));
    w32(at + 0x10, 0x3000);
    for (int k = 0; k < 4; k++) {
        const uint32_t bytes = 32 + rnd(400);
        const Addr data = room(bytes + 32);
        for (uint32_t i = 0; i < 32; i += 4) w32(data + i, rnd() | rnd());
        w32(parts + 16 * k, data - at);
        w16(parts + 16 * k + 4, (uint16_t)bytes);
        w32(parts + 16 * k + 8, 0x4000);
        w16(parts + 16 * k + 0xC, (uint16_t)rnd(40));
        w16(parts + 16 * k + 0xE, (uint16_t)(frames ? 16 + rnd(300) : 0));
    }
    s_clips++;
    s_empty += nothing;
    return at;
}
static Addr tree(int levels)
{
    const Addr node = room(0x20);
    if (levels == 0 || !rnd(6)) {
        w16(node, 1);
        wf(node + 4, rndf(0, 60));
        w32(node + 8, clip());
        if (!rnd(12)) { const Addr mask = room(64); for (int i = 0; i < 64; i += 4) w32(mask + i, rnd() | rnd()); w32(node + 12, mask); }
        return node;
    }
    w16(node, 0x2002);
    w16(node + 2, rnd(4) ? 0 : 0x8000);
    w32(node + 4, tree(levels - 1));
    w32(node + 8, tree(rnd(3) ? 0 : (int)rnd((uint32_t)levels)));
    w32(node + 0xC, rnd(2) ? 0 : rnd(4));
    wf(node + 0x10, rnd(4) ? rndf(0, 1) : (float)rnd(2));
    if (!rnd(5)) {
        const Addr counts = room(16), tables = room(16), weights = room(32 * 8);
        for (uint32_t k = 0; k < 4; k++) { w16(counts + 4 * k + 2, (uint16_t)rnd(20)); w32(tables + 4 * k, rnd(5) ? weights : 0); }
        w32(node + 0x14, counts);
        w32(node + 0x18, tables);
    }
    return node;
}

/* ---- what the commands mean ---- */
struct Signs { uint64_t has[2], joint[128]; };
static Signs s_signs[2][2 * kDepth + 2];
static uint64_t mix(uint64_t a, uint64_t b) { a = (a ^ b) * 0x9E3779B97F4A7C15ull; return a ^ a >> 29; }
static uint32_t place(uint32_t depth, uint32_t part) { return 0x1003u + 0x20 * (2 * depth + part) * 16; }      /* (0x200 apart; the last bits: which base) */
static Signs* at(int which, uint32_t where) { const uint32_t n = (where - 0x1003u) / 0x200; return n < 2 * kDepth && (where - 0x1003u) % 0x200 == 0 ? &s_signs[which][n] : 0; }
static bool has(const Signs* s, uint32_t j) { return s->has[j >> 6] >> (63 - (j & 63)) & 1; }

static Addr fetched(uint32_t data)                               /* where the job's byte `data` comes from */
{
    const Addr job = s_context + 0x58;
    uint32_t at = 0;
    for (uint32_t k = 0, used = r32(job + 0x20); k < used; k += 8) {
        const uint32_t bytes = r32(s_entries + k);
        if (data >= at && data < at + bytes) return r32(s_entries + k + 4) + (data - at);
        at += (bytes + 15) & ~15u;
    }
    return 0;
}
static const char* carryOut(int which, int* commands)
{
    const Addr job = s_context + 0x58;
    uint64_t handed[0x10000 / 16] = {};
    *commands = 0;
    for (Addr c = s_commandsBefore, end = r32(job + 0x54); c < end; c += 16) {
        if (r16(c) != 0x73C) return "a command of the job before";
        handed[r16(c + 4) >> 4] = mix((uint64_t)r16(c + 6) << 48 | (uint64_t)r16(c + 8) << 32 | r32(c + 10), 7);
    }
    for (Addr c = s_commands, end = r32(job + 0x24); c < end;) {
        const uint32_t op = r16(c);
        ++*commands;
        if (op == 0x71F) {
            const Addr data = fetched(r16(c + 4));
            const uint32_t joints = r16(c + 2) >> 8, floats = r16(c + 2) & 255;
            if (!data || r16(c + 16) != 0x202 || r16(c + 18) != r16(c + 4) + 16 * ((joints != 0) + (floats != 0))) return "a clip's data";
            for (int part = 0; part < 2; part++) {
                if (!(part ? floats : joints)) continue;
                Signs* s = at(which, r16(c + 6 + 2 * part));
                if (!s) return "a clip's place";
                const Addr mask = data + (part && joints ? 16 : 0);
                /* a weighted clip has its masks from the job's memory: the clip is known by the data behind them */
                const uint64_t from = mix(fetched(r16(c + 18)), r16(c + 10) ? handed[r16(c + 12) >> 4] : 1);
                s->has[0] = (uint64_t)r32(mask) << 32 | r32(mask + 4);
                s->has[1] = (uint64_t)r32(mask + 8) << 32 | r32(mask + 12);
                for (uint32_t j = 0; j < 128; j++) s->joint[j] = mix(from, j + 1 + 128 * part);
            }
            c += 22;
        } else if (op == 0x308) {
            const Addr data = fetched(r16(c + 4));
            const uint32_t joints = r8(s_set), size = 48 + (joints ? joints * 48 : ((r8(s_set + 1) + 3u) & ~3u) * 4);
            Signs* s = at(which, r16(c + 6) - size);
            if (!data || r16(c + 2) != 16 || !s) return "an empty pose";
            s->has[0] = (uint64_t)r32(data) << 32 | r32(data + 4);
            s->has[1] = (uint64_t)r32(data + 8) << 32 | r32(data + 12);
            c += 8;
        } else if (op == 0x622 || op == 0x822 || op == 0x623 || op == 0x823) {
            const uint32_t flags = r16(c + 2) & 255, mode = flags >> 2;
            Signs *a = at(which, r16(c + 4)), *b = at(which, r16(c + 6));
            if (!a || !b || a == b) return "a blend's places";
            uint64_t how = mix(r32(c + 8), mode + 16 * (op & 1));
            if (op & 0x800) how = mix(how, (uint64_t)r16(c + 14) << 32 | fetched(r16(c + 16)));
            Signs result = flags & 1 ? *b : *a;
            for (uint32_t j = 0; j < 128; j++) {
                const bool ina = has(a, j), inb = has(b, j);
                if (ina && inb) result.joint[j] = mix(mix(a->joint[j], how), b->joint[j]);
                else if (ina) result.joint[j] = a->joint[j];
                else if (inb && mode != 2) result.joint[j] = b->joint[j];
            }
            for (int k = 0; k < 2; k++) result.has[k] = a->has[k] | (mode == 2 ? a->has[k] & b->has[k] : b->has[k]);
            *(flags & 1 ? b : a) = result;
            c += op & 0x800 ? 18 : 14;
        } else return "an unknown command";
    }
    return 0;
}

static void makeJob()
{
    const Addr job = s_context + 0x58, manager = room(0x80), methods = room(16), code = room(16), memory = room(0x4000);
    w32(manager, methods); w32(methods + 8, code); w32(code, 0x003FF4E8); w32(code + 4, 0x0078BFC0);
    w32(manager + 0x10, memory); w32(manager + 0x14, 0x4000);
    w32(job, 0xF000); w32(job + 0xC, manager + 4); w32(job + 0x10, manager); w32(job + 0x14, manager);
    const uint32_t lists[2][8] = {{3, 16, 8, s_commands, s_entries, kLists, s_commands, kLists}, {2, 16, 24, s_commandsBefore, s_entriesBefore, kLists, s_commandsBefore, kLists}};
    for (int k = 0; k < 8; k++) { w32(job + 0x18 + 4 * k, lists[0][k]); w32(job + 0x48 + 4 * k, lists[1][k]); }
    w32(s_entries, 16);
    w32(job + 0x78, 0x80000000u + rnd(100));
    w32(job + 0x84, 0);
    w16(s_context + 0xFC, 0x5503); w16(s_context + 0x102, 0x6000);
    w16(s_context + 0x104, (uint16_t)(rnd(2) ? rnd() & 0xF : 0)); w16(s_context + 0x106, (uint16_t)(rnd(2) ? rnd() & 0xF0 : 0)); w16(s_context + 0x108, (uint16_t)(1 + rnd(3)));
}

/* ---- a whole character (003FD620) and the places in the job's memory ---- */
static Addr s_records, s_table, s_dump;
static uint32_t s_recordCount;
static uint32_t depthOf(Addr node)
{
    if (r16(node) == 1) return 1;
    const bool right = r16(node + 2) >> 15;
    const uint32_t a = depthOf(r32(node + (right ? 8 : 4))), b = depthOf(r32(node + (right ? 4 : 8))) + 1;
    return a > b ? a : b;
}
static void places()                                             /* a few that are there already */
{
    s_recordCount = rnd(8) ? 200 : 8 + rnd(12);
    s_records = room(s_recordCount * 32); s_table = room(s_recordCount * 4); s_dump = room(s_recordCount * 32 + 32);
    const uint32_t size = (0x6000 + rnd(0xA000)) & ~15u;
    uint32_t used = 0, low = 0, high = size, lows = 0, highs = 0;
    const auto put = [&](uint32_t slot, uint32_t at, uint32_t bytes) {
        const Addr e = s_records + 32 * used++;
        w32(e, 4 + rnd(4)); w32(e + 4, rnd(3)); w32(e + 8, 1 + rnd(100)); w32(e + 0xC, rnd(4)); w32(e + 0x10, at); w32(e + 0x14, bytes); w32(e + 0x1C, rnd());
        w32(s_table + 4 * slot, e);
    };
    for (uint32_t n = rnd(3); lows < n; lows++) { const uint32_t bytes = 16 + 16 * rnd(40); if (rnd(3) == 0) low += 16; put(lows, low, bytes); low += bytes; }
    for (uint32_t n = rnd(4); highs < n && used + 1 < s_recordCount; highs++) { const uint32_t bytes = 16 + 16 * rnd(40); high -= bytes; put(s_recordCount - 1 - highs, high, bytes); if (rnd(3) == 0) high -= 16 * rnd(3); }
    if (highs) high = r32(r32(s_table + 4 * (s_recordCount - highs)) + 0x10);
    for (uint32_t k = used; k < s_recordCount; k++) w32(s_records + 32 * k + 0x1C, k + 1 < s_recordCount ? s_records + 32 * (k + 1) : 0);
    w32(s_context, s_records); w32(s_context + 4, used < s_recordCount ? s_records + 32 * used : 0); w32(s_context + 8, s_table);
    const uint32_t fields[] = {size, 3, low, high, lows, highs, s_recordCount};
    for (int k = 0; k < 7; k++) { w32(s_context + 0x10 + 8 * k, 0); w32(s_context + 0x14 + 8 * k, fields[k]); }
    const Addr sums = room(0x40);
    w32(s_context + 0x50, rnd(2) ? sums : 0); w32(sums + 0x30, rnd(30));
    const Addr manager = room(16), methods = room(32), code = room(16);
    w32(s_context + 0x48, manager); w32(manager, methods); w32(methods + 0xC, code); w32(code, 0x00361A34); w32(code + 4, 0x0078BFC0);
}
/* what the places are, not which entry describes them */
static void sayPlaces()
{
    Addr to = s_dump;
    const uint32_t lows = r32(s_context + 0x34), highs = r32(s_context + 0x3C);
    for (uint32_t k = 0; k < s_recordCount; k++) {
        const Addr e = r32(s_table + 4 * k);
        if ((k < lows || k >= s_recordCount - highs) != (e != 0)) w32(s_dump + s_recordCount * 32, 0xBAD);
        for (uint32_t i = 0; i < 0x18; i += 4, to += 4) w32(to, e ? r32(e + i) : 0);
    }
    uint32_t free = 0;
    for (Addr e = r32(s_context + 4); e && free < 1000; e = r32(e + 0x1C)) free++;
    w32(s_dump + s_recordCount * 32 + 4, free);
    memset(vm_base + s_records, 0, s_recordCount * 32);
    memset(vm_base + s_table, 0, s_recordCount * 4);
    w32(s_context + 4, 0);
}
static uint64_t s_ticks[2];
static int s_results[3];
static bool characterPc(ppu_context* c) { const uint64_t t = __rdtsc(); const bool r = game::character_commands(c); s_ticks[0] += __rdtsc() - t; if (r) sayPlaces(); return r; }
static void characterGame(ppu_context* c)
{
    const uint64_t t = __rdtsc();
    func_003FD620(c);
    s_ticks[1] += __rdtsc() - t;
    sayPlaces();
    s_results[(uint32_t)c->gpr[3] == 0 ? 0 : (uint32_t)c->gpr[3] == 0xC00A0002 ? 1 : 2]++;
}
static uint64_t poseMemory(ppu_context*, uint32_t address, int) { return address == 0x00361A34 ? 0 : kArena + 0x100000; }      /* (0: no more entries for the list of places) */
static bool silent(uint32_t) { return true; }

/* with poses left out only the places and the result have to be the same */
static bool elsewhere(Addr at, uint32_t, uint32_t)
{
    return !(at - s_context < 0x58 || at - (s_context + 0xF4) < 12 || at - s_dump < s_recordCount * 32 + 32);
}
static int characters(int rounds, bool exact)
{
    s_answer = poseMemory;
    s_silent = silent;
    const Addr holder = r32(r32(0x0078BFC0 - 31068) - 0x8000);
    for (int round = 0; round < rounds; round++) {
        clearArena();
        s_context = room(0x120);
        s_commands = room(kLists); s_entries = room(kLists); s_commandsBefore = room(kLists); s_entriesBefore = room(kLists);
        const Addr memory = room(16), methods = room(32), code = room(16);
        w32(holder, memory); w32(memory, methods); w32(methods + 8, code); w32(methods + 0x10, code); w32(code, 0x00361A30); w32(code + 4, 0x0078BFC0);
        places();
        makeJob();
        w32(s_context + 0x10C, 0); w16(s_context + 0xFC, 0); w16(s_context + 0xF4, 0); w16(s_context + 0xF6, 0);
        /* the skeleton: sets of up to 128 joints, the last of them with floats, perhaps one more with floats only */
        const uint32_t joints = rnd(10) ? 1 + rnd(rnd(2) ? 60 : 200) : 0, floats = rnd(3) ? rnd(150) : 0;
        s_skeleton = room(0x100);
        uint32_t sets = 0;
        for (uint32_t j = 0; j < joints; j += 128) w32(s_skeleton + 0x60 + 8 * sets, (joints - j > 128 ? 128 : joints - j) << 24 | 1 << 8), w32(s_skeleton + 0x64 + 8 * sets++, j << 16);
        for (uint32_t f = 0; f < floats;) {
            const uint32_t n = floats - f > 128 ? 128 : floats - f;
            if (f == 0 && sets && rnd(2)) { const Addr set = s_skeleton + 0x60 + 8 * (sets - 1); w32(set, r32(set) | n << 16 | 3 << 8); w8(set + 2, 2); }
            else w32(s_skeleton + 0x60 + 8 * sets, n << 16 | 1 << 8), w32(s_skeleton + 0x64 + 8 * sets++, f);
            f += n;
        }
        w32(s_skeleton + 0x48, 0x60);
        w8(s_skeleton + 0x14, (uint8_t)sets);
        w32(s_skeleton + 4, joints << 16 | floats); w32(s_skeleton + 0x10, joints << 16 | floats);
        w32(s_skeleton + 0x2C, 0x4000); w32(s_skeleton + 0x30, 0x9000);
        s_kind = 0;
        const Addr root = tree((int)rnd(6));
        const uint32_t depth = depthOf(root);
        w8(root + 3, (uint8_t)(rnd(30) || !exact ? depth + (rnd(6) ? 0 : rnd(3)) : depth - 1));
        ppu_context in;
        cleanContext(&in);
        in.gpr[3] = s_context; in.gpr[4] = s_skeleton; in.gpr[5] = root;
        compare("character_commands", characterPc, characterGame, in, true, false, exact ? 0 : elsewhere);

        if (rnd(2)) continue;                                    /* the places alone, byte for byte */
        clearArena();
        s_context = room(0x120);
        places();
        cleanContext(&in);
        in.gpr[3] = s_context; in.gpr[4] = 16 * rnd(rnd(2) ? 40 : 4000); for (int r = 5; r < 9; r++) in.gpr[r] = rnd(200);
        if (r32(s_context + 4)) compare("place_from_end", game::place_from_end, func_003EF048, in, true, false);
        const uint32_t which = rnd(s_recordCount);
        const Addr e = r32(s_table + 4 * (rnd(2) ? s_recordCount - 1 - rnd(3) : rnd(4)));
        in.gpr[4] = e ? r32(e + 0x10) : 16 * which;
        compare("place_free", game::place_free, func_003EEA48, in, true, false);
    }
    printf("characters: %d fine, %d without room, %d otherwise; %llu ticks instead of %llu\n", s_results[0], s_results[1], s_results[2], (unsigned long long)(s_ticks[0] / rounds), (unsigned long long)(s_ticks[1] / rounds));
    return finish("characters and places");
}

int main(int argc, char** argv)
{
    start(argc > 1 ? argv[1] : 0);
    const char* e = getenv("PS3_PC_EMPTY_POSES");
    const bool exact = e && *e == '0';
    static uint8_t was[kArenaBytes];
    s_memory[0].bytes = 0x40000;
    long commandsPc = 0, commandsGame = 0;
    uint64_t ticksPc = 0, ticksGame = 0;
    for (int round = 0; round < 30000; round++) {
        clearArena();
        s_kind = rnd(4);
        s_context = room(0x120); s_pose = room(0x20); s_set = room(16); s_places = room(2 * 2 * kDepth); s_masks = room(2 * 16 * kDepth); s_skeleton = room(0x20);
        s_commands = room(kLists); s_entries = room(kLists); s_commandsBefore = room(kLists); s_entriesBefore = room(kLists);
        const uint32_t joints = s_kind == 2 ? 0 : 1 + rnd(8), floats = s_kind > 1 ? 1 + rnd(120) : 0, parts = (joints != 0) + (floats != 0);
        w32(s_set, joints << 24 | floats << 16 | parts << 8 | (s_kind == 3 ? 0 : rnd(2)));
        w32(s_pose, s_places); w32(s_pose + 4, s_masks); w32(s_pose + 8, s_skeleton); w32(s_pose + 12, s_set);
        w32(s_pose + 0x14, s_kind == 1 || s_kind == 2); w32(s_pose + 0x1C, kDepth);
        w32(s_skeleton + 4, (s_kind == 1 ? 150u : 60u) << 16 | 40);
        w32(s_skeleton + 0x10, s_kind == 1 ? 151u << 16 | 41 : 60u << 16 | 41);
        for (uint32_t d = 0; d < kDepth; d++)
            for (uint32_t k = 0; k < parts; k++) {
                w16(s_places + 2 * (d * parts + k), (uint16_t)place(d, k));
                for (int i = 0; i < 16; i += 4) w32(s_masks + 16 * (d * parts + k) + i, rnd());
            }
        makeJob();
        const Addr root = tree((int)rnd(9));
        ppu_context in;
        cleanContext(&in);
        in.gpr[3] = s_context; in.gpr[4] = s_pose; in.gpr[5] = 0; in.gpr[6] = root;
        if (exact) { compare("tree_commands", game::tree_commands, func_003FD108, in, true, false); continue; }

        memcpy(was, vm_base + kArena, s_memory[0].bytes);
        for (Signs& s : s_signs[0]) { s.has[0] = rnd() | (uint64_t)rnd() << 32; s.has[1] = rnd() | (uint64_t)rnd() << 32; for (uint64_t& j : s.joint) j = rnd(); }
        memcpy(s_signs[1], s_signs[0], sizeof s_signs[0]);
        s_run++;
        uint8_t mask[2][32];
        uint32_t result[2];
        int n[2];
        const char* wrong = 0;
        for (int which = 0; which < 2 && !wrong; which++) {
            memcpy(vm_base + kArena, was, s_memory[0].bytes);
            ppu_context c = in;
            harness_running = &c;
            const uint64_t t = __rdtsc();
            if (which == 0) { if (!game::tree_commands(&c)) { s_declined++; break; } ticksPc += __rdtsc() - t; }
            else { func_003FD108(&c); ticksGame += __rdtsc() - t; }
            result[which] = (uint32_t)c.gpr[3];
            wrong = carryOut(which, &n[which]);
            memcpy(mask[which], vm_base + s_masks, 32);
        }
        if (!wrong && result[0] != result[1]) wrong = "the result";
        if (!wrong && result[0]) wrong = "a failure";
        if (!wrong && memcmp(mask[0], mask[1], 16 * parts)) wrong = "the game's masks";
        for (uint32_t k = 0; k < parts && !wrong; k++) {
            const Signs &p = s_signs[0][k], &g = s_signs[1][k];
            if (memcmp(p.has, g.has, 16)) wrong = "which joints";
            for (uint32_t j = 0; j < 128 && !wrong; j++) if (has(&p, j) && p.joint[j] != g.joint[j]) wrong = "a joint";
        }
        if (wrong) { if (s_failed++ < 8) fprintf(stderr, "round %d (kind %u): %s differs (%X, the PC version %X)\n", round, s_kind, wrong, result[1], result[0]); continue; }
        commandsPc += n[0];
        commandsGame += n[1];
    }
    printf("%d trees, %d clips, %d of them with nothing: %d declined, %d different; %ld commands instead of %ld, %llu ticks a tree instead of %llu\n", s_run, s_clips, s_empty, s_declined, s_failed,
           commandsPc, commandsGame, (unsigned long long)(ticksPc / (s_run ? s_run : 1)), (unsigned long long)(ticksGame / (s_run ? s_run : 1)));
    const int failed = s_failed;
    s_failed = s_run = s_declined = 0;
    return characters(30000, exact) | (failed != 0);
}
