/*
 * How close the game comes to its fixed caps, and what its work grows with. Counts only: nothing in the game is changed.
 * The caps and where they stand in the game's code: docs/SPOONS.md.
 *
 * PS3_SPOONS_PROBE=1       every 10 s a "[spoons]" table in the log: for each cap its peak, how often and in how many frames it
 *                          was reached; the loader's longest pieces; blocking loads and searches with a full list by their caller.
 * PS3_COUNTS_LOG=1         counts.tsv in the folder the game was started in (tools/run.ps1: the run's own, so runs side by side
 *                          do not meet), or a file's name: one line per 100 frames, tab separated: how much there was (objects,
 *                          people, cars, lights, ..) and how much work was done for it, both a frame. tools/counts_fit.py reads it.
 * Both off: no hook is set. The same numbers are counters of pc_stats.h, groups "Spoons" and "Counts" (PS3_STATS_LOG).
 *
 * Each hook goes around the one that is there (natives/main has PC versions for many of these addresses). A PC function that
 * calls another one directly passes no hook: job_is_done inside the pass over all objects is not in "asked if done".
 * A frame is one turn of the main loop: it begins at the loader's slice, 0x9D0D8. Files and the log are written by a thread of
 * its own.
 */
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <thread>

#include "ps3emu/ps3_edition.h"
#include "ppu_recomp.h"
#include "ps3emu/ppu_hooks.h"
#include "ps3emu/pc_stats.h"
#include "spoons_probe.h"
#include "streets.h"

namespace {

using Count = std::atomic<uint64_t>;
constexpr auto relaxed = std::memory_order_relaxed;

void add(Count& c, uint64_t n) { c.fetch_add(n, relaxed); }
void raise(Count& c, uint64_t v)
{
    uint64_t old = c.load(relaxed);
    while (old < v && !c.compare_exchange_weak(old, v, relaxed)) {}
}
uint64_t microseconds()
{
    using namespace std::chrono;
    return (uint64_t)duration_cast<std::chrono::microseconds>(steady_clock::now().time_since_epoch()).count();
}

/* guest memory; a pointer that cannot be one reads as 0, and so does one to a stack (from 0xD0000000 on) */
uint32_t at32(uint32_t a) { return a >= 0x10000u && a < 0xD0000000u ? vm_read32(a) : 0; }
uint32_t arg(const ppu_context* c, int r) { return (uint32_t)c->gpr[r]; }

Count s_frame{1};

/* ---- the caps --------------------------------------------------------------------------------------------------- */

enum Cap {
    PEOPLE, CARS, DRIVERS, TRAFFIC_TABLE, PARKED, PARTICLES, PARTICLES_VIDEO, PROGRAMS, LAYER, LIGHTNING, CELL_SLOTS, CHARACTER_SLOTS, MISSION_SLOTS,
    SLICE, PIECE, SOLVED, PILE, CONTACTS, BODIES, NEAR_SHAPE, SEARCH, PATH, BLOW, MOMENTS, QUEUE, JOB_BYTES, MATERIALS, PARKED_PLACES,
    VOICES, VOICES_2, KINDS, WALKS, WALK_THINGS, COMMANDS, RECORDS, INDICES, CAPS
};
struct CapRow {
    const char *name, *full;                                     /* full: what "reached" counts */
    Count cap, peak, hits, hitFrames, lastHit, seen, now;        /* now: the highest of this frame */
    uint64_t *level, *count;                                     /* pc_stats.h */
    char fullName[64];
};
CapRow s_caps[CAPS] = {
    {.name = "people on the streets", .full = "at their number"},
    {.name = "cars in traffic", .full = "at their number"},
    {.name = "cars with a real driver", .full = "at their number"},
    {.name = "cars and characters in the traffic job", .full = "too many: some are left out"},
    {.name = "parked cars", .full = "at their number"},
    {.name = "particle bytes", .full = "too many: blocks thrown away"},
    {.name = "particle bytes, video memory", .full = "too many"},
    {.name = "shader program copies, bytes", .full = "too many"},
    {.name = "screen layer bytes", .full = "too many"},
    {.name = "effects of lightning", .full = "full"},
    {.name = "city cell slots", .full = "a cell was refused"},
    {.name = "character pack slots", .full = "a pack was refused"},
    {.name = "mission pack slots", .full = "a pack was refused"},
    {.name = "loader's time in a frame, us", .full = "ended with packs queued"},
    {.name = "one piece of loading, us", .full = "longer than the whole slice"},
    {.name = "contacts solved together", .full = "piles made smaller"},
    {.name = "objects in one pile", .full = "full"},
    {.name = "contacts in one pile", .full = "full"},
    {.name = "physics objects", .full = "full"},
    {.name = "objects near a shape", .full = "full"},
    {.name = "objects of a class", .full = "the caller's list was full"},
    {.name = "places visited for a path", .full = "full"},
    {.name = "objects in a blow", .full = "full"},
    {.name = "moments of a blow", .full = "oldest used again"},
    {.name = "jobs in a queue", .full = "refused"},
    {.name = "bytes read by a job", .full = "refused"},
    {.name = "materials in a pass", .full = "full"},
    {.name = "places for parked cars", .full = "more than the list holds: memory behind it is overwritten"},
    {.name = "voices of sounds, first kind", .full = "all taken: a new sound ends a less important one or stays away"},
    {.name = "voices of sounds, second kind", .full = "all taken: a new sound ends a less important one or stays away"},
    {.name = "kinds of characters asked for by name", .full = "full: a further kind is not found"},
    {.name = "walks through the scene, all views of a frame", .full = "too many: what they found is not drawn"},
    {.name = "bytes for what the walks found", .full = "too many: it is not drawn"},
    {.name = "bytes of draw commands", .full = "too many: the whole picture is left out"},
    {.name = "bytes for draws with hidden parts", .full = "too many: their parts stay visible"},
    {.name = "bytes of index lists without hidden parts", .full = "too many"},
};

void note(Cap id, uint64_t value, uint64_t cap, bool hit)
{
    CapRow& r = s_caps[id];
    r.cap.store(cap, relaxed);
    add(r.seen, 1);
    raise(r.peak, value);
    raise(r.now, value);
    if (!hit) return;
    add(r.hits, 1);
    pc_stat_add(r.count, 1);
    const uint64_t f = s_frame.load(relaxed);
    if (r.lastHit.exchange(f, relaxed) != f) add(r.hitFrames, 1);
}

/* The room a list has: the PC version says it (natives/, group "Room" of pc_stats.h); 0 = it does not run, so the PS3's number */
struct Room {
    const char* name;
    uint32_t ps3;
    uint64_t* slot;
    uint32_t get()
    {
        if (!slot) slot = pc_stat_slot("Room", name, "", PC_STAT_LEVEL);
        const uint64_t n = __atomic_load_n(slot, __ATOMIC_RELAXED);
        return n ? (uint32_t)n : ps3;
    }
};
Room s_nearRoom = {"surfaces near a shape, places", 512}, s_pathRoom = {"paths, places", 512}, s_parkedRoom = {"places for parked cars, room", 512};

/* ---- how much there is, how much work it makes --------------------------------------------------------------------- */

enum Column {
    /* how much there is */
    N_OBJECTS, N_MOVED, N_PARTS, N_MODELS, N_MATERIALS, N_PEOPLE, N_CARS, N_PARKED, N_LIGHTS, N_SHADOW_VIEWS, N_POSED, N_NEW_PARTICLES,
    N_BODIES,
    /* work */
    W_PARTICLE_BYTES, W_CONTACTS, W_MATERIAL_BEGIN, W_PROGRAM_PATCH, W_MESH_DRAW, W_JOBS, W_JOB_ITEMS, W_JOB_BYTES,
    W_KIND0, W_KIND_LAST = W_KIND0 + 12,
    W_POSE_JOBS, W_POSE_FETCHES, W_POSE_BYTES, W_GROUP_WAITS, W_TOKEN_WAITS, W_ASKED, W_LOAD_US, W_LOAD_PIECES, W_SEARCHES, W_POOL_GROWN,
    OWN_COLUMNS,
    /* counters other parts of the engine keep */
    E_GAME_DRAWS = OWN_COLUMNS, E_PASSES, E_JOBS_PC, E_JOBS_PS3, E_BYTES_READ, COLUMNS
};
constexpr const char* kColumns[COLUMNS] = {
    "n_objects_updated", "n_nodes_moved", "n_parts_seen", "n_models_drawn", "n_materials", "n_people", "n_cars", "n_parked", "n_lights",
    "n_shadow_views", "n_characters_posed", "n_new_particles", "n_physics_objects",
    "w_particle_bytes", "w_contacts", "w_material_begin", "w_program_patch", "w_mesh_draw", "w_jobs", "w_job_items", "w_job_bytes",
    "w_jobs_kind0", "w_jobs_kind1", "w_jobs_kind2", "w_jobs_kind3", "w_jobs_kind4", "w_jobs_kind5", "w_jobs_kind6", "w_jobs_kind7",
    "w_jobs_kind8", "w_jobs_kind9", "w_jobs_kind10", "w_jobs_kind11", "w_jobs_kind12",
    "w_pose_jobs", "w_pose_fetches", "w_pose_bytes", "w_group_waits", "w_token_waits", "w_asked_if_done", "w_load_us", "w_load_pieces",
    "w_searches", "w_pools_grown",
    "w_game_draws", "w_object_passes", "w_jobs_as_pc_code", "w_jobs_translated", "w_bytes_read",
};
constexpr const char* kEngine[COLUMNS - OWN_COLUMNS][2] = {
    {"Drawing", "game draws"}, {"Waits", "object passes without a wait"}, {"Jobs", "as PC code"}, {"Jobs", "as translated code"}, {"Loading", "bytes read"},
};
constexpr bool isLevel(int c) { return c >= N_PEOPLE && c <= N_LIGHTS; }        /* as it stands; the others count up */
Count s_columns[OWN_COLUMNS];
uint64_t* s_columnStats[OWN_COLUMNS];

void work(int column, uint64_t n) { add(s_columns[column], n); }

/* ---- hooks ---------------------------------------------------------------------------------------------------------- */

enum Hook {
    H_SLICE, H_PIECE, H_BLOCKING, H_SLOT, H_PEOPLE, H_CARS, H_PARKED, H_PARTICLES, H_PROGRAMS, H_LIGHTNING, H_BLOW, H_PILE, H_CONTACTS, H_SMALLER,
    H_BODIES, H_NEAR1, H_NEAR2, H_SEARCH, H_PATH, H_JOB, H_MATERIALS, H_POOL, H_POOL_GROWS, H_NEW_PARTICLES, H_POSE_FETCH, H_PRESENT, H_PLAIN, HOOKS = H_PLAIN + 12
};
ppu_hook_fn s_before[HOOKS];                                     /* what was in the slot */

void go(int h, ppu_context* c, ppu_hook_body body)
{
    if (s_before[h]) s_before[h](c, body);
    else ppu_hook_call(c, body);
}

/* functions of which only the calls count */
const struct { uint32_t address; Column column; } kPlain[HOOKS - H_PLAIN] = {
    {EA(0x0027FDF0), N_OBJECTS},                                     /* one object's step */
    {EA(0x000B0880), N_PARTS},                                       /* a part is put on a view's list */
    {EA(0x00114F60), N_MODELS},
    {EA(0x00257790), N_SHADOW_VIEWS},                                /* one map of one light */
    {EA(0x00026970), N_POSED},                                       /* a character's tree of animations */
    {EA(0x0025E418), W_MATERIAL_BEGIN},
    {EA(0x0025CD40), W_PROGRAM_PATCH},                               /* constants written into a program */
    {EA(0x002995F0), W_MESH_DRAW},
    {EA(0x003F22E0), W_POSE_JOBS},
    {EA(0x0041FC38), W_GROUP_WAITS},
    {EA(0x002CFFE0), W_TOKEN_WAITS},
    {EA(0x004015D8), W_ASKED},
};
template <int I> void plain(ppu_context* c, ppu_hook_body body)
{
    work(kPlain[I].column, 1);
    go(H_PLAIN + I, c, body);
}

/* ---- who calls: the callers of blocking loads (time) and of searches that filled their list (objects) ------------------- */

struct Callers {
    struct { Count from, calls, sum, most; } row[24];
    void note(uint32_t from, uint64_t value)
    {
        for (auto& r : row) {
            uint64_t who = r.from.load(relaxed);
            if (!who && r.from.compare_exchange_strong(who, from, relaxed)) who = from;
            if (who != from) continue;
            add(r.calls, 1);
            add(r.sum, value);
            raise(r.most, value);
            return;
        }
    }
    void print(const char* what, const char* unit) const
    {
        for (const auto& r : row)
            if (const uint64_t from = r.from.load(relaxed))
                fprintf(stderr, "[spoons] %s, from %08X: %llu times, %llu %s in all, most %llu\n", what, (unsigned)from,
                        (unsigned long long)r.calls.load(relaxed), (unsigned long long)r.sum.load(relaxed), unit, (unsigned long long)r.most.load(relaxed));
    }
};
Callers s_blocking, s_fullSearches;

/* ---- loading -------------------------------------------------------------------------------------------------------- */

const uint32_t kLoader = EA(0x007BD5D0), kSlotTypes = EA(0x005656F8), kClock = EA(0x00761F1C);
constexpr const char* kPackTypes[13] = {"-", "TestWorld", "Core", "World", "Hex", "Imposter", "Heap", "Language", "Character", "Skybox", "Mission", "Soundbank", "Shaders"};

/* the longest piece that began in each state of a pack */
struct Longest { Count calls, sum, most, what; } s_pieces[20];   /* what: kind of pack << 8 | state after it */

/* 000A84F8 one step of a pack (r3): +0xA8 its state, +0xAB its kind. It goes on while the state changes */
void piece(ppu_context* c, ppu_hook_body body)
{
    const uint32_t pack = arg(c, 3), from = vm_read8(pack + 0xA8), kind = vm_read8(pack + 0xAB);
    const uint64_t start = microseconds();
    go(H_PIECE, c, body);
    const uint64_t took = microseconds() - start;
    work(W_LOAD_PIECES, 1);
    note(PIECE, took, 3333, took > 3333);
    if (from >= 20) return;
    Longest& l = s_pieces[from];
    add(l.calls, 1);
    add(l.sum, took);
    if (took <= l.most.load(relaxed)) return;
    l.most.store(took, relaxed);
    l.what.store(kind << 8 | vm_read8(pack + 0xA8), relaxed);
}

/* 0009C9C0 loads everything that is queued, however long it takes */
void blocking(ppu_context* c, ppu_hook_body body)
{
    const uint32_t from = (uint32_t)c->lr;
    const uint64_t start = microseconds();
    go(H_BLOCKING, c, body);
    s_blocking.note(from, microseconds() - start);
}

Cap slotRow(uint32_t kind) { return kind == 8 ? CHARACTER_SLOTS : kind == 10 ? MISSION_SLOTS : CELL_SLOTS; }

/* 000A0648 a slot for a pack (r4), the size of what it got goes to r10: 0 = none was free, it asks again later */
void slot(ppu_context* c, ppu_hook_body body)
{
    const uint32_t kind = vm_read8(arg(c, 4) + 0xAB), size = arg(c, 10);
    go(H_SLOT, c, body);
    if (vm_read32(size) || (kind != 4 && kind != 8 && kind != 10)) return;
    const Cap id = slotRow(kind);
    note(id, s_caps[id].peak.load(relaxed), s_caps[id].cap.load(relaxed), true);
}

/* how many slots of a kind are taken: per class two lists, +0 the taken ones, +0x10 the free ones */
void countSlots(uint32_t kind)
{
    const auto length = [](uint32_t node) {
        uint32_t n = 0;
        for (; node && n < 256; node = at32(node)) n++;
        return n;
    };
    const uint32_t lists = kLoader + 16 + 24 * vm_read32(kSlotTypes + 52 * kind + 24);
    const uint32_t taken = length(vm_read32(lists));
    note(slotRow(kind), taken, taken + length(vm_read32(lists + 16)), false);
}

/* ---- people, cars ------------------------------------------------------------------------------------------------------ */

uint32_t countSet(uint32_t list, uint32_t stride, uint32_t offset)      /* entries of a list {data, count} that hold something */
{
    const uint32_t data = at32(list), count = at32(list + 4);
    uint32_t n = 0;
    if (data && count < 4096) for (uint32_t i = 0; i < count; i++) n += at32(data + i * stride + offset) != 0;
    return n;
}

/* 00248BF0 the spawner of people (r3): +0x164 how many at most, +0x1F0 the list of them. The scenario may want fewer */
void people(ppu_context* c, ppu_hook_body body)
{
    const uint32_t self = arg(c, 3);
    go(H_PEOPLE, c, body);
    int32_t most = (int32_t)vm_read32(self + 0x164);
    if (const uint32_t scenario = test_people() < 0 ? at32(EA(0x00915DB0) + 0x68) : 0) {
        const int32_t its = (int32_t)at32(scenario + 0x90);
        if (its >= 0 && its < most) most = its;
    }
    const uint32_t n = countSet(self + 0x1F0, 4, 0);
    s_columns[N_PEOPLE].store(n, relaxed);
    if (most > 0) note(PEOPLE, n, (uint32_t)most, (int32_t)n >= most);
}

/* 00306370 traffic (r3): +0x60 cars at most, +0x64 of them with a real driver, +0x140 the cars on their lanes, +0x190 those
 * that have left them. A car's driver is at +0x1730 */
void cars(ppu_context* c, ppu_hook_body body)
{
    const uint32_t self = arg(c, 3);
    go(H_CARS, c, body);
    uint32_t n = 0, driven = 0;
    const auto look = [&](uint32_t data, uint32_t count) {
        if (data && count < 1024)
            for (uint32_t i = 0; i < count; i++)
                if (const uint32_t car = at32(data + i * 4)) { n++; driven += at32(car + 0x1730) != 0; }
    };
    look(vm_read32(self + 0x140), vm_read32(self + 0x134));      /* (as many as there are lane records) */
    look(vm_read32(self + 0x190), vm_read32(self + 0x194));
    s_columns[N_CARS].store(n, relaxed);
    /* the job takes the lanes' records that are in use (+0x130, 816 bytes each, +0x180 not -1) and the characters */
    uint32_t places = traffic_characters(self);
    const uint32_t records = at32(self + 0x130), all = at32(self + 0x134);
    if (records && all < 1024) for (uint32_t i = 0; i < all; i++) places += at32(records + i * 816 + 0x180) != 0xFFFFFFFFu;
    note(TRAFFIC_TABLE, places, (uint32_t)traffic_places(), places > (uint32_t)traffic_places());
    const int32_t most = (int32_t)vm_read32(self + 0x60), drivers = (int32_t)vm_read32(self + 0x64);
    if (most > 0) note(CARS, n, (uint32_t)most, (int32_t)n >= most);
    if (drivers > 0) note(DRIVERS, driven, (uint32_t)drivers, (int32_t)driven >= drivers);
}

/* 00249A30 parked cars (r3): +0xA0 how many at most, +0xA8 when it looks again. The places: groups from 008FA4D0 on, the next one
 * at +0xB0, their places at +0xA0 {-, car} */
void parked(ppu_context* c, ppu_hook_body body)
{
    const uint32_t self = arg(c, 3), when = vm_read32(self + 0xA8);
    go(H_PARKED, c, body);
    if (vm_read32(self + 0xA8) == when) return;
    uint32_t n = 0, places = 0, left = 4096;
    for (uint32_t group = vm_read32(EA(0x008FA4D0)); group && left; group = at32(group + 0xB0), left--) {
        n += countSet(group + 0xA0, 8, 4);
        places += vm_read32(group + 0xA4);
    }
    if (places < 1u << 20) note(PARKED_PLACES, places, s_parkedRoom.get(), places > s_parkedRoom.get());
    s_columns[N_PARKED].store(n, relaxed);
    const int32_t most = (int32_t)vm_read32(self + 0xA0);
    if (most > 0) note(PARKED, n, (uint32_t)most, (int32_t)n >= most);
}

/* ---- memory given out front to back for one frame: {begin, used up to, end, the most so far}. Asking for more than there is
 * moves "used up to" past the end all the same ---- */

uint32_t arena(Cap id, uint32_t a)
{
    const uint32_t begin = vm_read32(a), used = vm_read32(a + 4), end = vm_read32(a + 8);
    if (!begin || used < begin || end <= begin) return 0;        /* not in use */
    note(id, used - begin, end - begin, used > end);
    return used - begin;
}

/* 0021A020 the end of a frame's particles (r3) */
void particles(ppu_context* c, ppu_hook_body body)
{
    const uint32_t self = arg(c, 3);
    work(W_PARTICLE_BYTES, arena(PARTICLES, self + 8) + arena(PARTICLES_VIDEO, self + 24));
    go(H_PARTICLES, c, body);
}

/* 001167C8 the end of a frame's drawing (r3): memory filled front to back by the draw lists' jobs. Commands: +0x64 the two halves, +0x6C which,
 * +0x70 used up to, +0x868 limit; index lists: +0x58 two halves of 8 MB, +0x80 used up to, +0x90 limit; draws with hidden parts: +0x934
 * begin, limit, used up to */
void present(ppu_context* c, ppu_hook_body body)
{
    const uint32_t self = arg(c, 3), half = vm_read32(self + 0x6C) & 1;
    const auto look = [](Cap id, uint32_t begin, uint32_t used, uint32_t limit) {
        if (begin && used >= begin && limit > begin) note(id, used - begin, limit - begin, used > limit);
    };
    look(COMMANDS, vm_read32(self + 0x64 + half * 4), vm_read32(self + 0x70), vm_read32(self + 0x868));
    look(INDICES, vm_read32(self + 0x58) + (half << 23), vm_read32(self + 0x80), vm_read32(self + 0x90));
    look(RECORDS, vm_read32(self + 0x934), vm_read32(self + 0x93C), vm_read32(self + 0x938));
    go(H_PRESENT, c, body);
}

/* 0032D608 the end of a frame's program copies (r3 the video memory's manager) */
void programs(ppu_context* c, ppu_hook_body body)
{
    arena(PROGRAMS, arg(c, 3) + 0x2028);
    go(H_PROGRAMS, c, body);
}

/* 002223C8 an emitter (r3) lets go of new particles: r4 */
void newParticles(ppu_context* c, ppu_hook_body body)
{
    const uint32_t n = arg(c, 4);
    if (n < 1u << 20) work(N_NEW_PARTICLES, n);
    go(H_NEW_PARTICLES, c, body);
}

/* 00232650 the effects at the ends of lightning: two lists taking turns, 008F9740 says which is this frame's */
void lightning(ppu_context* c, ppu_hook_body body)
{
    go(H_LIGHTNING, c, body);
    const uint32_t n = vm_read32(EA(0x008F9740) + 16 + 528 * (vm_read32(EA(0x008F9740)) & 1) + 4);
    if (n <= 128) note(LIGHTNING, n, 128, n >= 128);
}

/* ---- physics, searches -------------------------------------------------------------------------------------------------- */

/* 002A9B78 one moment of a blow (r3): +0x2A10 its number of 16, +0x2A14 how many there are; +0x54 in a moment: objects near it */
void blow(ppu_context* c, ppu_hook_body body)
{
    const uint32_t self = arg(c, 3);
    go(H_BLOW, c, body);
    const uint32_t moments = vm_read32(self + 0x2A14), n = vm_read32(self + 608 * (vm_read32(self + 0x2A10) & 15) + 1040 + 84);
    note(MOMENTS, moments, 16, moments >= 16);
    note(BLOW, n, 16, n >= 16);
}

/* 00204F68 the objects that lean on each other: list r5 */
void pile(ppu_context* c, ppu_hook_body body)
{
    const uint32_t list = arg(c, 5);
    go(H_PILE, c, body);
    const uint32_t n = vm_read32(list + 4);
    note(PILE, n, 512, n >= 512);
}

/* 002050F8 their contacts: list r7. More than 76 are not solved together */
void contacts(ppu_context* c, ppu_hook_body body)
{
    const uint32_t list = arg(c, 7);
    go(H_CONTACTS, c, body);
    const uint32_t n = vm_read32(list + 4);
    work(W_CONTACTS, n);
    note(CONTACTS, n, 512, n >= 512);
    note(SOLVED, n, 76, false);
}

/* 00206F28 takes objects out of a pile with more than 76 contacts */
void smaller(ppu_context* c, ppu_hook_body body)
{
    note(SOLVED, 0, 76, true);
    go(H_SMALLER, c, body);
}

/* 00209DD8 a round of the physics (r3): its objects from +0x134 on, the next one at +0xA0 */
void bodies(ppu_context* c, ppu_hook_body body)
{
    uint32_t n = 0;
    for (uint32_t o = vm_read32(arg(c, 3) + 0x134); o && n < 8192; o = at32(o + 0xA0)) n++;
    work(N_BODIES, n);
    note(BODIES, n, 2048, n > 2048);
    go(H_BODIES, c, body);
}

/* 00208E90 (list r9), 00208300 (list: the ninth argument) what is near a shape */
void near1(ppu_context* c, ppu_hook_body body)
{
    const uint32_t list = arg(c, 9);
    go(H_NEAR1, c, body);
    const uint32_t n = vm_read32(list + 4);
    note(NEAR_SHAPE, n, s_nearRoom.get(), n >= s_nearRoom.get());
}
void near2(ppu_context* c, ppu_hook_body body)
{
    const uint32_t list = vm_read32(arg(c, 1) + 0x74);           /* (on the caller's stack) */
    go(H_NEAR2, c, body);
    const uint32_t n = vm_read32(list + 4);
    note(NEAR_SHAPE, n, s_nearRoom.get(), n >= s_nearRoom.get());
}

/* 000F0FA0 the objects of a class: r7 how many the caller has room for -> how many it got; with 0x200 in r4 how many there are.
 * Without it a full list may or may not have been cut: it counts as reached. Room for one is a caller that wants any one */
void search(ppu_context* c, ppu_hook_body body)
{
    const int32_t room = (int32_t)arg(c, 7);
    const bool all = arg(c, 4) & 0x200;
    const uint32_t from = (uint32_t)c->lr;
    go(H_SEARCH, c, body);
    const int32_t n = (int32_t)arg(c, 3);
    work(W_SEARCHES, 1);
    if (n < 0 || room <= 0) return;
    const bool full = n > room || (!all && n == room && room > 1);
    if (room > 1) note(SEARCH, (uint32_t)n, (uint32_t)room, full);
    if (full) s_fullSearches.note(from, (uint32_t)n);
}

/* 001D8140 a path from place to place; the search's memory: +0x4BD4 how many places it has seen */
void path(ppu_context* c, ppu_hook_body body)
{
    go(H_PATH, c, body);
    const uint32_t n = at32(vm_read32(EA(0x00766EF0)) + 0x4BD4);
    note(PATH, n, s_pathRoom.get(), n >= s_pathRoom.get());
}

/* ---- jobs ------------------------------------------------------------------------------------------------------------------ */

/* 002CF5C8 (natives/main/job_submit.cpp): r3 where its number goes, 0 = refused; r4 the queue, r5 the kind, r7 r6 entries */
void job(ppu_context* c, ppu_hook_body body)
{
    const uint32_t out = arg(c, 3), queue = arg(c, 4), kind = arg(c, 5), entries = arg(c, 6), list = arg(c, 7);
    uint32_t bytes = 0;
    if (entries < 64) for (uint32_t i = 0; i < entries; i++) if (vm_read32(list + i * 12 + 8) & 1) bytes += vm_read32(list + i * 12);
    const uint32_t used = vm_read32(queue + 0x4C), room = vm_read32(queue + 0x48) - 1;
    go(H_JOB, c, body);
    const bool refused = vm_read16(out) == 0;
    work(W_JOBS, 1);
    work(W_JOB_ITEMS, entries);
    work(W_JOB_BYTES, bytes);
    if (kind <= W_KIND_LAST - W_KIND0) work(W_KIND0 + (int)kind, 1);
    if (room + 1) note(QUEUE, used + 1, room, refused && used >= room);
    note(JOB_BYTES, bytes, 0x40000, refused && used < room);
}

/* 000B0ED0 (the same file): r5 the pass; 122 places for materials each, -1 .. 120 = none */
void materials(ppu_context* c, ppu_hook_body body)
{
    const uint32_t places = at32(EA(0x00768F88)) + 0x3C + arg(c, 5) * 122 * 4;
    uint32_t n = 0;
    for (uint32_t i = 0; i < 120; i++) n += at32(places + i * 4) + 1 > 121;
    work(N_MATERIALS, n);
    note(MATERIALS, n, 120, n >= 120);
    go(H_MATERIALS, c, body);
}

/* 003F0A90 something the animation job has to fetch: r6 bytes */
void poseFetch(ppu_context* c, ppu_hook_body body)
{
    work(W_POSE_FETCHES, 1);
    work(W_POSE_BYTES, arg(c, 6));
    go(H_POSE_FETCH, c, body);
}

/* ---- pools ------------------------------------------------------------------------------------------------------------------- */

/* +0xC how many more it gets when it is empty (0: it stays as it is; five of the game's pools, natives/main/memory_blocks.cpp gives them a number), +0x20 the first free one, +0x38 how many there are,
 * +0x3C how many are taken, +0x40 its name (UTF-16) */
struct Pool { std::atomic<uint32_t> at; uint32_t namedAt; char name[40]; bool fixed; Count size, step, peak, dryFrames, grown; };
Pool s_pools[128];
std::atomic<int> s_poolCount;
thread_local bool s_making;

Pool* poolAt(uint32_t at)
{
    for (int i = 0, n = s_poolCount.load(std::memory_order_acquire); i < n; i++) if (s_pools[i].at.load(relaxed) == at) return &s_pools[i];
    return nullptr;
}

/* 0037DCD0 a pool (r3) is made */
void poolMade(ppu_context* c, ppu_hook_body body)
{
    const uint32_t at = arg(c, 3);
    const bool fixed = !arg(c, 6);                               /* the game wants it to stay as it is */
    s_making = true;
    go(H_POOL, c, body);
    s_making = false;
    Pool* p = poolAt(at);
    if (!p) {
        const int i = s_poolCount.load(relaxed);                 /* (all of them are made by the main thread, one after the other) */
        if (i >= 128) return;
        p = &s_pools[i];
        p->namedAt = vm_read32(at + 0x40);
        p->fixed = fixed;
        for (uint32_t k = 0; k + 1 < sizeof p->name && p->namedAt; k++) {
            const uint32_t letter = vm_read16(p->namedAt + k * 2);
            if (!letter) break;
            p->name[k] = letter < 127 ? (char)letter : '?';
        }
        p->at.store(at, relaxed);
        s_poolCount.store(i + 1, std::memory_order_release);
    }
    p->step.store(vm_read32(at + 0xC), relaxed);
}

/* 0037DB58 a pool (r3) gets more, r4 of them: memory from the heap */
void poolGrows(ppu_context* c, ppu_hook_body body)
{
    if (!s_making) {
        if (Pool* p = poolAt(arg(c, 3))) add(p->grown, 1);
        work(W_POOL_GROWN, 1);
    }
    go(H_POOL_GROWS, c, body);
}

void lookAtPools()
{
    for (int i = 0, n = s_poolCount.load(std::memory_order_acquire); i < n; i++) {
        Pool& p = s_pools[i];
        const uint32_t at = p.at.load(relaxed);
        if (at32(at + 0x40) != p.namedAt) continue;              /* gone, its memory is something else now */
        const uint32_t size = vm_read32(at + 0x38);
        p.size.store(size, relaxed);
        raise(p.peak, vm_read32(at + 0x3C));
        if (size && !vm_read32(at + 0x20) && !vm_read32(at + 0xC)) add(p.dryFrames, 1);
    }
}

/* the sound library's voices: how many of each kind (009DC61C), how many of them are free (009DC628) */
void lookAtVoices()
{
    for (uint32_t kind = 0; kind < 2; kind++) {
        const uint32_t all = vm_read32(EA(0x009DC61C) + kind * 4), free = vm_read32(EA(0x009DC628) + kind * 4);
        if (all && all < 256 && free <= all) note(kind ? VOICES_2 : VOICES, all - free, all, !free);
    }
}

/* 00914E80 what the walks of the last frame found (natives/main/memory_blocks.cpp, scene_lists_make): {end so far, begin, limit} twice. A walk
 * that finds no room has moved the end all the same */
void lookAtWalks()
{
    const auto look = [](Cap id, uint32_t a, uint32_t each) {
        const uint32_t used = vm_read32(a), begin = vm_read32(a + 4), limit = vm_read32(a + 8);
        if (begin && limit > begin && used >= begin) note(id, (used - begin) / each, (limit - begin) / each, used > limit);
    };
    look(WALKS, EA(0x00914F80), 256);
    look(WALK_THINGS, EA(0x00915000), 1);
}

/* ---- a frame -------------------------------------------------------------------------------------------------------------------- */

constexpr int kRowFrames = 100;
struct Row { uint64_t frame; double seconds, ms, column[COLUMNS]; };
Row s_rows[8];                                                   /* from the main thread to the writing one */
std::atomic<uint32_t> s_rowsMade, s_rowsWritten;
FILE* s_file;

void endOfFrame()
{
    static uint64_t was[COLUMNS], windowStart, begun;
    static double sum[COLUMNS];
    static int stat[COLUMNS - OWN_COLUMNS], frames;

    const uint64_t frame = s_frame.load(relaxed);
    lookAtPools();
    lookAtVoices();
    lookAtWalks();
    if (const uint32_t n = vm_read32(EA(0x007BBED0) + 1548); n && n <= 32) note(KINDS, n, 32, n == 32);
    if (frame % 8 == 0) for (uint32_t kind : {4u, 8u, 10u}) countSlots(kind);
    arena(LAYER, EA(0x00922FA0) + 40);
    s_columns[N_LIGHTS].store(vm_read32(EA(0x008E9290) + 0x444), relaxed);          /* the lights near the camera: a list {data, count} */
    static uint32_t serial;                                      /* one more for every world matrix made */
    const uint32_t made = vm_read32(EA(0x009151A0));
    if (serial) work(N_MOVED, made - serial);
    serial = made;

    for (CapRow& r : s_caps) pc_stat_set(r.level, r.now.exchange(0, relaxed));
    for (int i = 0; i < COLUMNS; i++) {
        uint64_t total = 0;
        if (i < OWN_COLUMNS) total = s_columns[i].load(relaxed);
        else {
            int& row = stat[i - OWN_COLUMNS];                    /* the place in the table + 1, once it is there */
            pc_stat_view v;
            const bool isNew = !row && frame % kRowFrames == 1;
            if (isNew) row = pc_stats_find(kEngine[i - OWN_COLUMNS][0], kEngine[i - OWN_COLUMNS][1]) + 1;
            total = row && pc_stats_get(row - 1, &v) ? v.total : was[i];
            if (isNew) was[i] = total;
        }
        const uint64_t n = isLevel(i) ? total : total - was[i];
        was[i] = total;
        sum[i] += (double)n;
        if (i >= OWN_COLUMNS) continue;
        if (isLevel(i)) pc_stat_set(s_columnStats[i], n);
        else pc_stat_add(s_columnStats[i], n);
    }
    const uint64_t now = microseconds();
    if (!begun) begun = windowStart = now;
    if (++frames >= kRowFrames) {
        const uint32_t rowsMade = s_rowsMade.load(relaxed);
        if (s_file && rowsMade - s_rowsWritten.load(std::memory_order_acquire) < 8) {
            Row& r = s_rows[rowsMade % 8];
            r.frame = frame;
            r.seconds = (double)(now - begun) / 1e6;
            r.ms = (double)(now - windowStart) / 1e3 / frames;
            for (int i = 0; i < COLUMNS; i++) r.column[i] = sum[i] / frames;
            s_rowsMade.store(rowsMade + 1, std::memory_order_release);
        }
        memset(sum, 0, sizeof sum);
        windowStart = now;
        frames = 0;
    }
    add(s_frame, 1);
}

/* 0009D0D8 the loader's slice (r3 the loader: +0x300, +0x308, +0x310 its three queues), the first thing of a frame */
void slice(ppu_context* c, ppu_hook_body body)
{
    const uint32_t self = arg(c, 3), clock = at32(kClock);
    endOfFrame();
    const uint64_t start = microseconds();
    go(H_SLICE, c, body);
    const uint64_t took = microseconds() - start;
    work(W_LOAD_US, took);
    const bool stopped = !(at32(clock + 0x44) & 0x7FFFFFFF);
    const bool left = vm_read32(self + 0x300) || vm_read32(self + 0x308) || vm_read32(self + 0x310);
    float tenth;                                                 /* port/title_hooks.cpp sets it anew for each frame */
    const uint32_t bits = vm_read32(EA(0x00761F20));
    memcpy(&tenth, &bits, 4);
    if (!stopped) note(SLICE, took, (uint64_t)(tenth * 33333.f), left);     /* (30 ms while the clock stands: a loading screen) */
}

/* ---- the writing thread ----------------------------------------------------------------------------------------------------------- */

void printTable()
{
    const auto n = [](const Count& c) { return (unsigned long long)c.load(relaxed); };
    fprintf(stderr, "[spoons] after %llu frames: cap | peak | reached | in frames | looked at | what\n", n(s_frame) - 1);
    for (const CapRow& r : s_caps)
        if (n(r.seen)) fprintf(stderr, "[spoons] %llu | %llu | %llu | %llu | %llu | %s (%s)\n", n(r.cap), n(r.peak), n(r.hits), n(r.hitFrames), n(r.seen), r.name, r.full);
    for (int i = 0, count = s_poolCount.load(std::memory_order_acquire); i < count; i++) {
        const Pool& p = s_pools[i];
        if (p.fixed && n(p.step)) fprintf(stderr, "[spoons] pool %08X %s: %llu taken at most, of %llu; gets %llu more when it is empty (the PS3: none); grew %llu times\n", p.at.load(relaxed), p.name, n(p.peak), n(p.size), n(p.step), n(p.grown));
        else if (n(p.step)) { if (n(p.grown)) fprintf(stderr, "[spoons] pool %08X %s: %llu taken at most, of %llu; grew %llu times\n", p.at.load(relaxed), p.name, n(p.peak), n(p.size), n(p.grown)); }
        else if (n(p.peak)) fprintf(stderr, "[spoons] pool %08X %s: %llu taken at most, of %llu, never more; empty in %llu frames\n", p.at.load(relaxed), p.name, n(p.peak), n(p.size), n(p.dryFrames));
    }
    for (int s = 0; s < 20; s++) {
        const Longest& l = s_pieces[s];
        const uint64_t what = l.what.load(relaxed), kind = what >> 8;
        if (n(l.most) >= 500) fprintf(stderr, "[spoons] loading from state %d: %llu pieces, %llu us in all, longest %llu us (%s, to state %u)\n", s, n(l.calls), n(l.sum), n(l.most),
                                      kind < 13 ? kPackTypes[kind] : "?", (unsigned)(what & 255));
    }
    s_blocking.print("blocking load", "us");
    s_fullSearches.print("search with a full list", "objects");
}

void writer(bool table)
{
    for (uint64_t turn = 1, printed = 1;; turn++) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        uint32_t next = s_rowsWritten.load(relaxed);
        for (; s_file && next != s_rowsMade.load(std::memory_order_acquire); s_rowsWritten.store(++next, std::memory_order_release)) {
            const Row& r = s_rows[next % 8];
            fprintf(s_file, "%llu\t%.1f\t%.3f", (unsigned long long)r.frame, r.seconds, r.ms);
            for (double v : r.column) fprintf(s_file, "\t%.2f", v);
            fputc('\n', s_file);
            fflush(s_file);
        }
        if (!table || turn % 20 || s_frame.load(relaxed) == printed) continue;
        printed = s_frame.load(relaxed);
        printTable();
    }
}

bool isSet(const char* name)
{
    const char* e = getenv(name);
    return e && *e && !(e[0] == '0' && !e[1]);
}

template <int... I> void setPlain(void (*set)(int, uint32_t, ppu_hook_fn), std::integer_sequence<int, I...>)
{
    (set(H_PLAIN + I, kPlain[I].address, plain<I>), ...);
}

}   /* namespace */

void spoons_probe_init(void)
{
    const bool table = isSet("PS3_SPOONS_PROBE"), counts = isSet("PS3_COUNTS_LOG");
    if (!table && !counts) return;
    const char* name = counts ? getenv("PS3_COUNTS_LOG") : "";
    if (name[0] == '1' && !name[1]) name = "counts.tsv";
    if (counts) {
        if (!(s_file = fopen(name, "w"))) fprintf(stderr, "[spoons] cannot write %s\n", name);
        else {
            fputs("frame\tseconds\tms", s_file);
            for (const char* column : kColumns) fprintf(s_file, "\t%s", column);
            fputc('\n', s_file);
        }
    }
    for (CapRow& r : s_caps) {
        snprintf(r.fullName, sizeof r.fullName, "%s: %s", r.name, r.full);
        r.level = pc_stat_slot("Spoons", r.name, "the most in the last frame", PC_STAT_LEVEL);
        r.count = pc_stat_slot("Spoons", r.fullName, "how often this cap was reached", PC_STAT_COUNT);
    }
    for (int i = 0; i < OWN_COLUMNS; i++)
        s_columnStats[i] = pc_stat_slot("Counts", kColumns[i], "a column of PS3_COUNTS_LOG", isLevel(i) ? PC_STAT_LEVEL : PC_STAT_COUNT);

    static int missing;
    const auto set = [](int h, uint32_t address, ppu_hook_fn fn) {
        if (!ppu_hook_exists(address)) {
            fprintf(stderr, "[spoons] no hook slot at %08X: this game module was built from an older hooks.txt\n", address);
            missing++;
            return;
        }
        s_before[h] = ppu_hook_get(address);
        ppu_hook_set(address, fn);
    };
    static const struct { Hook h; uint32_t address; ppu_hook_fn fn; } kHooks[] = {
        {H_SLICE, EA(0x0009D0D8), slice}, {H_PIECE, EA(0x000A84F8), piece}, {H_BLOCKING, EA(0x0009C9C0), blocking}, {H_SLOT, EA(0x000A0648), slot},
        {H_PEOPLE, EA(0x00248BF0), people}, {H_CARS, EA(0x00306370), cars}, {H_PARKED, EA(0x00249A30), parked},
        {H_PARTICLES, EA(0x0021A020), particles}, {H_PROGRAMS, EA(0x0032D608), programs}, {H_LIGHTNING, EA(0x00232650), lightning},
        {H_BLOW, EA(0x002A9B78), blow}, {H_PILE, EA(0x00204F68), pile}, {H_CONTACTS, EA(0x002050F8), contacts}, {H_SMALLER, EA(0x00206F28), smaller},
        {H_BODIES, EA(0x00209DD8), bodies}, {H_NEAR1, EA(0x00208E90), near1}, {H_NEAR2, EA(0x00208300), near2}, {H_SEARCH, EA(0x000F0FA0), search},
        {H_PATH, EA(0x001D8140), path}, {H_JOB, EA(0x002CF5C8), job}, {H_MATERIALS, EA(0x000B0ED0), materials}, {H_POOL, EA(0x0037DCD0), poolMade},
        {H_POOL_GROWS, EA(0x0037DB58), poolGrows}, {H_NEW_PARTICLES, EA(0x002223C8), newParticles}, {H_POSE_FETCH, EA(0x003F0A90), poseFetch},
        {H_PRESENT, EA(0x001167C8), present},
    };
    static_assert(sizeof kHooks / sizeof kHooks[0] == H_PLAIN);
    for (const auto& k : kHooks) set(k.h, k.address, k.fn);
    setPlain(set, std::make_integer_sequence<int, HOOKS - H_PLAIN>{});
    fprintf(stderr, "[spoons] counting (%d of %d hooks set)%s%s\n", HOOKS - missing, (int)HOOKS, s_file ? ", counts go to " : "", s_file ? name : "");
    std::thread(writer, table).detach();
}
