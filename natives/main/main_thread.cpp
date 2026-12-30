/* The game's main-thread functions that are PC code, and how they get into the game.
 *
 * The translated game has a slot at the entry of every function listed in titles/BCUS98119.hooks.txt; the table below
 * fills them when the module is loaded (a function needs a line there, too).
 *   PS3_PC_MAIN1=0                          off: the translated functions run
 *   PS3_PC_MAIN1_OFF=<address>[,<address>]  these stay translated (to find a fault). A PC function that contains another
 *                                           one's work keeps its own copy of it.
 *   PS3_PC_MAIN1_CHECK=1                    runs both versions of every call on the same input and compares, to the bit,
 *                                           what they return and write; the game goes on with the translated version's
 *                                           results where they differ. A table every ten seconds, on stderr.
 * An address of the game is written with all eight digits, everywhere: tools/edition.py finds it in another edition's program
 * by that and puts the other one there. tools/edition.py --check says what it would not find. */
#include <stdio.h>
#include <stdlib.h>
#include <x86intrin.h>

#include "game_functions.h"
#include "scene_nodes.h"

namespace game {

__thread Rehearsal* g_rehearsal = 0;
bool g_checking = false;

void call(ppu_context* c, Method m, uint32_t returnAddress)
{
    const uint64_t toc = c->gpr[2];
    c->gpr[2] = m.toc;
    c->ctr = m.code;
    c->lr = returnAddress;
    const uint64_t e = __atomic_load_n(&g_ppu_icall_tbl[(m.code >> 2) & 8191u], __ATOMIC_RELAXED);
    if (LIKELY((uint32_t)(e >> 32) == m.code))
        ((void (*)(ppu_context*))(void*)((const char*)(const void*)function_table + (int32_t)(uint32_t)e))(c);
    else
        ps3_indirect_call(c);
    finishJumps(c);
    c->gpr[2] = toc;
}

namespace {

/* What a function gives back, for the check: r3, v2, f1, memory at (argument register + offset).
 * LIVE: it looks at counters the SPUs write; a call during which they moved is not compared.
 * STARTS: it calls game code that must not run twice: the PC version goes first without that (Rehearsal), its results are
 * taken back, then the game's version runs.
 * ASKS: it only calls 0011F230 (or what checked() listens to), for some of many: the calls are compared (their work has its
 * own check), and r3 with RET_INT. */
/* AGAIN: a method it calls may change its results: the game's version goes first, then the PC version with that method, but
 * without what it tells others. QUIET: it never moves a node: that count is left alone (other threads move theirs).
 * APPENDS: it appends to a list (appendedTo): the PC version only notes what, the game's version appends, and the two are
 * compared; they take turns in going first.
 * ALONE: it runs much of the game, which must not run twice: it cannot be compared. With the check on its PC version runs
 * all the same (counted as skipped), and calls those of its parts that can be compared through their hooks. */
enum : uint32_t { RET_INT = 1, RET_VEC = 2, RET_FLOAT = 4, LIVE = 8, STARTS = 16, ASKS = 32, AGAIN = 64, QUIET = 128, APPENDS = 256, ALONE = 512 };
struct Output { uint8_t reg; uint16_t offset, bytes; };          /* bytes 0 = none */
struct PcFunction {
    uint32_t address;
    PcVersion pc;
    const char* name;
    uint32_t returns;
    Output out[3];
};

constexpr PcFunction kFunctions[] = {
    /* scene nodes: where they are, how they move */
    {0x003559D0, node_get_local_matrix, "node_get_local_matrix", RET_INT, {{3, 0, 64}}},
    {0x00355420, node_update_world_matrix, "node_update_world_matrix", 0, {{3, 0xB0, 68}}},
    {0x003576C8, node_get_world_matrix, "node_get_world_matrix", RET_INT, {{3, 0, 64}}},
    {0x00355188, node_get_position, "node_get_position", RET_VEC, {}},
    {0x00355D00, node_velocity_motion, "node_velocity_motion", RET_INT, {{3, 0, 64}}},
    {0x00356820, node_spin_motion, "node_spin_motion", RET_INT, {{3, 0, 64}}},
    {0x00351AA8, body_get_motion, "body_get_motion", RET_INT, {{3, 0, 64}}},
    {0x00355B10, node_get_motion, "node_get_motion", RET_INT, {{3, 0, 64}}},
    {0x003566D8, parent_get_motion, "parent_get_motion", RET_INT, {{3, 0, 64}}},
    {0x00286658, object_get_motion, "object_get_motion", RET_INT, {{3, 0, 64}}},
    /* matrices */
    {0x00470238, matrix_multiply, "matrix_multiply", RET_INT, {{3, 0, 64}}},
    {0x00487530, matrix_for_normals, "matrix_for_normals", RET_INT, {{3, 0, 64}}},
    {0x00385700, box_through_matrix, "box_through_matrix", RET_INT, {{3, 0, 32}}},
    {0x004B8B58, part_get_matrix, "part_get_matrix", RET_INT, {{3, 0, 64}}},
    {0x0037EFA8, matrices_close, "matrices_close", RET_INT, {}},
    {0x003814A0, matrix_decompose, "matrix_decompose", 0, {{4, 0, 16}, {5, 0, 64}, {6, 0, 16}}},
    /* what things stand on, and their bounds */
    {0x00369118, tree_trace_segment, "tree_trace_segment", RET_INT, {}},
    {0x0011F230, contact_add_below, "contact_add_below", STARTS, {{3, 16, 8}}},
    {0x002AF2F8, character_touch, "character_touch", ASKS, {}},
    {0x003305E0, vehicle_touch, "vehicle_touch", ASKS, {}},
    {0x00204138, body_update_bounds, "body_update_bounds", AGAIN, {{3, 0, 48}}},
    /* what is where, and what follows a joint */
    {0x00253028, scene_find_things, "scene_find_things", APPENDS, {}},
    {0x00114250, attachment_follow, "attachment_follow", 0, {{3, 0x98, 1}}},
    {0x00114BC0, parts_update_bounds, "parts_update_bounds", 0, {{3, 0x50, 32}, {3, 0x98, 1}}},
    {0x00202D00, surfaces_remember, "surfaces_remember", AGAIN, {}},
    {0x00202E98, surfaces_follow, "surfaces_follow", STARTS, {}},
    /* an object's step, the world's lists: only their parts are compared */
    {0x000285A0, animation_update, "animation_update", RET_INT | ALONE, {}},
    {0x0027FDF0, object_update, "object_update", RET_INT | ALONE, {}},
    {0x003243F8, world_update_lists, "world_update_lists", ALONE, {}},
    {0x003546A0, node_begin, "node_begin", RET_INT | ALONE, {}},
    {0x00280E28, object_begin, "object_begin", RET_INT | ALONE, {}},
    {0x00354F20, node_step, "node_step", RET_INT | ALONE, {}},
    {0x00354D88, node_decide_state, "node_decide_state", ALONE, {}},
    {0x00280FB0, object_follow, "object_follow", ALONE, {}},
    {0x0031F6B8, object_draw, "object_draw", ALONE, {}},
    {0x000C1620, light_write_record, "light_write_record", 0, {{4, 0, 32}}},
    {0x00166660, light_follow, "light_follow", ALONE, {}},
    {0x00166708, light_step, "light_step", RET_INT | ALONE, {}},
    /* which things may touch */
    {0x002075F0, ends_follow_box, "ends_follow_box", 0, {{3, 0x13C, 1}}},
    {0x0020A930, world_sort_ends, "world_sort_ends", ALONE, {}},
    {0x00208300, world_find_in_box, "world_find_in_box", APPENDS, {}},
    {0x00208E90, world_find_in_sphere, "world_find_in_sphere", APPENDS, {}},
    /* drawing: compared is what stands in the command buffer (not the constants written into a shader, 0025CD40) */
    {0x00261360, part_set_world, "part_set_world", STARTS, {}},
    {0x00261438, part_set_place, "part_set_place", STARTS, {}},
    {0x00261598, part_set_screen, "part_set_screen", STARTS, {}},
    {0x00261748, part_set_normals, "part_set_normals", STARTS, {}},
    {0x00261910, part_draw, "part_draw", STARTS, {}},
    {0x00323E40, part_draw_plain, "part_draw_plain", STARTS, {}},
    {0x0025B9C8, part_finish, "part_finish", STARTS, {}},
    {0x0029B460, part_set_parameters, "part_set_parameters", STARTS, {}},
    {0x002995F0, mesh_draw, "mesh_draw", STARTS, {}},
    {0x00299AF8, instance_set_values, "instance_set_values", STARTS, {}},
    {0x0025CD40, program_patch, "program_patch", STARTS, {}},
    {0x0025E418, material_begin, "material_begin", STARTS, {}},
    {0x0025CF00, group_draw, "group_draw", ALONE, {}},
    {0x0031E090, group_draw_lit, "group_draw_lit", ALONE, {}},
    {0x00260C10, material_draw, "material_draw", ALONE, {}},
    {0x0025BB90, program_patch_row, "program_patch_row", ALONE, {}},                                          /* (only with PS3_PC_MATERIALS, which the check turns off) */
    {0x0025FD30, materials_loaded, "materials_loaded", ALONE, {}},                                            /* (it only counts; the game's version always runs) */
    /* the lists of the animation job */
    {0x003F2EA0, list_reserve, "list_reserve", RET_INT | STARTS, {{3, 0x78, 4}}},
    {0x003F0A90, list_add_transfer, "list_add_transfer", RET_INT, {{4, 4, 8}}},
    /* jobs, the C library */
    {0x004015D8, job_is_done, "job_is_done", RET_INT | LIVE, {}},
    {0x0044A5A8, parts_sort, "parts_sort", 0, {}},
    {0x00447DAC, memory_copy, "memory_copy", RET_INT | QUIET, {}},
    {0x00448368, memory_move, "memory_move", RET_INT | QUIET, {}},
    {0x00452AB0, memory_fill, "memory_fill", RET_INT | QUIET, {}},
    {0x004447C0, fmod_float, "fmod_float", RET_FLOAT, {}},
    {0x00195E68, name_find, "name_find", RET_INT | QUIET, {}},
    /* waits: they end when the SPUs are done, nothing to compare */
    {0x0041FC38, jobs_wait_for_group, "jobs_wait_for_group", ALONE, {}},
    {0x002CFFE0, jobs_wait_for_token, "jobs_wait_for_token", ALONE, {}},
    {0x003F3B28, jobs_wait_for_ring, "jobs_wait_for_ring", ALONE, {}},
    {0x00287058, world_update_objects, "world_update_objects", ALONE, {}},
    /* the commands of the animation job */
    {0x003FAE70, clip_commands, "clip_commands", RET_INT | STARTS, {{3, 0x58, 0xB4}}},
    {0x003FA538, blend_commands, "blend_commands", RET_INT | STARTS, {{3, 0x58, 0xB4}}},
    {0x003FD108, tree_commands, "tree_commands", RET_INT | ALONE, {}},
    {0x003FD620, character_commands, "character_commands", RET_INT | ALONE, {}},
    {0x003F6FB8, character_animation, "character_animation", RET_INT | ALONE, {}},
    {0x003F6C28, character_job, "character_job", RET_INT | ALONE, {}},
    {0x003F33A8, module_command, "module_command", RET_INT | ALONE, {}},
    {0x003EF048, place_from_end, "place_from_end", RET_INT | STARTS, {{3, 0, 0x58}}},
    {0x003EEA48, place_free, "place_free", RET_INT | STARTS, {{3, 0, 0x58}}},
    {0x00026970, pose_build_tree, "pose_build_tree", RET_INT | STARTS, {{3, 0, 0x6A0}}},
    {0x00024A10, layers_advance, "layers_advance", STARTS, {{3, 0, 0x230}}},
    {0x003FF4E8, animation_allocate, "animation_allocate", RET_INT | STARTS, {{3, 0, 0x7C}}},
    {0x003F0800, list_place, "list_place", RET_INT | STARTS, {{3, 0x8C, 8}}},
    {0x003F22E0, job_close, "job_close", RET_INT | STARTS, {{3, 0x14, 0x8C}}},
    /* handing jobs to the SPUs, the memory for it */
    {0x00361A30, area_ask, "area_ask", RET_INT | ALONE, {}},
    {0x00361CE0, area_ask, "area_ask", RET_INT | ALONE, {}},
    {0x0037DCD0, pool_make, "pool_make", ALONE, {}},
    {0x0021A268, particles_make, "particles_make", RET_INT | ALONE, {}},
    {0x0021A080, particles_begin, "particles_begin", RET_INT | ALONE, {}},
    {0x00250638, scene_lists_make, "scene_lists_make", RET_INT | ALONE, {}},
    {0x000A84F8, pack_step, "pack_step", ALONE, {}},
    {0x000A5F68, pack_add_things, "pack_add_things", ALONE, {}},
    {0x000A5C58, pack_take_things, "pack_take_things", ALONE, {}},
    {0x00362680, area_allocate, "area_allocate", RET_INT, {{3, 0, 0x24}}},
    {0x004841F0, table_find16, "table_find16", RET_INT, {}},
    {0x002CEE48, queue_make, "queue_make", ALONE, {}},
    {0x002CF5C8, job_submit, "job_submit", RET_INT | STARTS, {}},
    {0x000B0ED0, materials_submit, "materials_submit", STARTS, {{3, 0x384, 4}}},                               /* (compared: how many jobs) */
    /* lines through the world, paths */
    {0x00383008, line_through_sphere, "line_through_sphere", RET_INT, {{9, 0, 8}}},
    {0x00383290, sphere_trace_line, "sphere_trace_line", RET_INT, {{10, 0, 112}}},
    {0x00202598, surface_trace_line, "surface_trace_line", RET_INT, {}},
    {0x002065C0, world_trace_line, "world_trace_line", RET_INT, {}},
    {0x001E5040, path_point, "path_point", 0, {{5, 0, 16}, {6, 0, 16}}},
    {0x001E56B8, path_nearest, "path_nearest", 0, {{7, 0, 4}, {8, 0, 16}}},
    {0x001D7E50, walk_area_at, "walk_area_at", RET_INT, {}},
    {0x001D8140, path_search, "path_search", RET_INT, {{7, 0, 504}}},
    {0x001E08B8, area_update, "area_update", 0, {{3, 0xB0, 68}, {3, 0x110, 64}}},
    /* numbers */
    {0x00445BB0, sine_float, "sine_float", RET_FLOAT, {}},
    {0x00444270, arc_tangent2_float, "arc_tangent2_float", RET_FLOAT, {}},
    {0x00444738, floor_float, "floor_float", RET_FLOAT, {}},
    {0x00387640, random_int, "random_int", RET_INT, {}},
    {0x003876A8, random_float, "random_float", RET_FLOAT, {}},
    {0x003885C0, angle_wrap, "angle_wrap", RET_FLOAT, {}},
    {0x0037F948, matrix_from_axis, "matrix_from_axis", RET_INT, {{3, 0, 64}}},
    /* people: compared is which spot everybody gets (001F2AC0) */
    {0x001F2AC0, character_set_spot, "character_set_spot", ALONE, {}},
    {0x002BA8B0, characters_choose_spots, "characters_choose_spots", ASKS, {}},
    /* what a view draws: compared is what it takes, in which order (000B0880) */
    {0x00324160, part_sort_key, "part_sort_key", RET_INT, {}},
    {0x00337878, sphere_is_seen, "sphere_is_seen", RET_INT, {}},
    {0x00337030, box_is_seen, "box_is_seen", RET_INT, {}},
    {0x000B0880, view_add_part, "view_add_part", 0, {}},
    {0x00114F60, model_draw, "model_draw", RET_INT | ASKS, {{3, 0x50, 32}, {3, 0x98, 1}}},
    /* what hides behind walls: trees of planes */
    {0x00252D78, view_hide, "view_hide", 0, {{4, 0, 20}}},
    {0x00252AC0, view_solid, "view_solid", 0, {{4, 0, 20}}},
    {0x00194238, occluder_hide, "occluder_hide", 0, {{5, 0, 20}}},
    {0x00193EC0, occluder_solid, "occluder_solid", 0, {{5, 0, 20}}},
    {0x0014D858, character_draw, "character_draw", ALONE, {}},                                                /* (with the check on its jobs compare: character_note) */
    {0x001C5E30, parts_in_box, "parts_in_box", APPENDS, {}},
    /* the effects: what they start starts once, so their steps are compared by tests/test_effects_step.cpp only */
    {0x0021D4B0, effects_step, "effects_step", ALONE, {}},
    {0x0021FB90, emitter_step, "emitter_step", ALONE, {}},
    {0x0021D210, effect_place, "effect_place", RET_VEC, {}},
    {0x0024B2B0, scene_draw, "scene_draw", ALONE, {}},           /* (tests/test_scene_draw.cpp) */
    {0x0021A610, effect_draw, "effect_draw", ALONE, {}},
    {0x0021A4E0, emitter_surface, "emitter_surface", RET_INT, {}},
    {0x0025B7D8, surface_by_name, "surface_by_name", RET_INT, {}},
    {0x004541D0, heap_take, "heap_take", ALONE, {}},                /* other threads use it meanwhile (tests/test_memory_heap.cpp) */
    {0x00453480, heap_release, "heap_release", ALONE, {}},
    {0x003624D0, memory_new, "memory_new", ALONE, {}},
    {0x003622E0, memory_new_aligned, "memory_new_aligned", ALONE, {}},
    {0x003622B8, memory_new_pair, "memory_new_pair", ALONE, {}},
    {0x003621E0, memory_delete, "memory_delete", ALONE, {}},
    {0x00361FD8, memory_delete, "memory_delete", ALONE, {}},
    {0x00361B78, memory_return, "memory_return", ALONE, {}},
    {0x00362588, area_open, "area_open", ALONE, {}},
    {0x00362820, area_close, "area_close", ALONE, {}},
    {0x0034CE38, map_icons, "map_icons", ALONE, {}},                /* (tests/test_map_icons.cpp) */
    {0x002235C0, particles_send, "particles_send", ALONE, {}},      /* (tests/test_effect_jobs.cpp) */
    {0x0022E680, arcs_send, "arcs_send", ALONE, {}},
    /* the scripts: compared by tests/test_scripts.cpp only, a run calls half the game */
    {0x000DF220, script_run, "script_run", ALONE, {}},
    {0x000DB480, script_find, "script_find", RET_INT, {}},
};
constexpr int kCount = (int)(sizeof kFunctions / sizeof kFunctions[0]);

/* the game's own version, from its hook */
void runGame(ppu_context* c, ppu_hook_body body)
{
    body(c);
    finishJumps(c);
}

/* ---- the check ------------------------------------------------------------------------------------------------ */

struct Tally {
    uint64_t calls, different, declined, skipped, ticksGame, ticksPc, timed;
    struct { uint64_t ticks, n; } as[2][2];                      /* [game's, PC's][first: on cold memory, second: the first one has fetched it] */
    int shown, moved;
};
Tally s_tally[kCount];
uint64_t s_nextReport;
__thread int s_inside;             /* 1 / 2 = inside the check of a call, its translated / its PC pass: calls made there follow */
__thread Rehearsal* s_heard;       /* set while the game's version of an ASKS function runs: what it calls */

struct Region { Addr at; uint32_t bytes; };
struct Results { uint32_t bytes; uint64_t r3; uint8_t v2[16]; double f1; uint32_t serial; uint8_t mem[33 * 1024]; };
Results s_before, s_game, s_pc, s_again;    /* one check at a time (s_busy) */
int s_busy;
Rehearsal s_asksPc, s_asksGame;

/* the next bytes of the command buffer; -1: they do not fit (the game's functions get a new buffer then) */
int nextCommands(uint32_t bytes, Region* r)
{
    const Addr buffer = load32(0x009689A4), now = load32(buffer + 8);
    if (!bytes) return 0;
    if ((uint64_t)now + bytes > load32(buffer + 4)) return -1;
    *r = Region{now, bytes};
    return 1;
}

/* What an animation node adds to the job, beside the job's fields: more places than a check keeps, so they take turns. (Both
 * versions write all of them; only the fields and the statistics are added to, and those are always kept.) */
int nodeRegions(const ppu_context* at, uint32_t depth, uint32_t masks, Region* r, int n)
{
    static uint32_t turn;
    const Addr job = argInt(at, 3) + 0x58, pose = argInt(at, 4), before = load32(job + 0x60);
    if (const Addr sums = load32(job + 0x98)) r[n++] = Region{sums, 12};
    const Region all[5] = {
        {load32(job + 0x24), 36},                                /* commands, */
        {load32(job + 0x28) + load32(job + 0x20), 32},           /* transfers: of this job, */
        {before ? load32(job + 0x54) : 0, 16},                   /* of the one before it */
        {before ? load32(job + 0x58) + load32(job + 0x50) : 0, 24},
        {load32(pose + 4) + load8(load32(pose + 12) + 2) * depth * 16, masks * 16},
    };
    for (uint32_t k = 0, first = turn++; k < 5 && n < 4; k++)
        if (const Region& one = all[(first + k) % 5]; one.at && one.bytes) r[n++] = one;
    return n;
}

/* the memory a call writes: the table's, and what hangs on its arguments. -1: too much to keep */
int regions(const PcFunction& f, const ppu_context* at, Region* r)
{
    int n = 0;
    for (const Output& o : f.out)
        if (const Addr base = o.bytes ? argInt(at, o.reg) : 0) r[n++] = Region{base + o.offset, o.bytes};
    switch (f.address) {
    case 0x00369118: case 0x00202598: {                          /* the records */
        const uint32_t most = argInt(at, 9);
        if (most > 64) return -1;
        if (most) r[n++] = Region{argInt(at, 10), most * 112};
        break;
    }
    case 0x0011F230:                                             /* the entries of the list */
        if (const Addr entries = load32(argInt(at, 3) + 16)) r[n++] = Region{entries, 9 * 64};
        break;
    case 0x004015D8: r[n++] = Region{load32(load32(load32(argInt(at, 2) - (kToc - 0x00784670)) - (0x007781C8 - 0x007701D0))) + 0xC0, 12}; break;
    case 0x00447DAC: case 0x00448368: case 0x00452AB0:                            /* the block */
        if (at->gpr[5] > 4096) return -1;
        if (at->gpr[5]) r[n++] = Region{argInt(at, 3), argInt(at, 5)};
        break;
    case 0x00114250: {                                           /* the matrices in the two tables */
        const Addr self = argInt(at, 3);
        if (load8(self + 0x9B) || load8(self + 0x96) != 2 || !(load8(self + 0x97) & 1)) break;
        const int32_t index = (int32_t)load32(self + 0x44);
        for (Addr table = 0x00914E80 + 12; table <= 0x00914E80 + 68; table += 56)
            r[n++] = Region{load32(load32(table) + (uint32_t)(index / 128) * 4) + (uint32_t)(index % 128) * 72 + 24, 48};
        break;
    }
    case 0x002075F0: {                                           /* both ends on one axis, in turns */
        static uint32_t turn;
        const uint32_t axis = turn++ % 3;
        const Addr ends = load32(argInt(at, 3) + 220 + 16 * axis), places = argInt(at, 4) + 112 + 4 * axis;
        for (uint32_t e = 0; e < 2; e++) r[n++] = Region{ends + (uint32_t)((int16_t)load16(places + 2 * e) * 12), 12};
        break;
    }
    case 0x00202D00: case 0x00202E98: {                          /* the surfaces */
        const Addr owner = argInt(at, 3);
        const int32_t count = (int32_t)load32(owner + 28);
        if (count > 42) return -1;
        if (count > 0) r[n++] = Region{load32(owner + 24), (uint32_t)count * 192};
        break;
    }
    case 0x00261360: case 0x00261438: case 0x00261598: return nextCommands((int32_t)argInt(at, 4) < 0 ? 0 : 72, r);
    case 0x00261748: return nextCommands((int32_t)argInt(at, 4) < 0 ? 0 : 56, r);
    case 0x00261910: {
        const Addr material = argInt(at, 3);
        const auto wanted = [&](uint32_t field) { return (int32_t)load32(material + field) >= 0; };
        uint32_t bytes = (wanted(0x33C) ? 72 : 0) + (wanted(0x330) ? 72 : 0) + (wanted(0x340) ? 56 : 0);
        if (!wanted(0x350)) bytes += (wanted(0x344) ? 24 : 0) + (wanted(0x338) ? 24 : 0);      /* (else 0025CD40 runs in between, which may write there, too) */
        const int k = nextCommands(248, r);                      /* the PC version asks for room for all */
        if (k > 0) r->bytes = bytes;
        return k < 0 ? -1 : bytes ? 1 : 0;
    }
    case 0x00323E40: case 0x0025B9C8: {                          /* up to the part's own method, if it has one */
        const Addr material = argInt(at, 3);
        bool last;
        const uint32_t bytes = part_command_bytes(material, load32(argInt(at, 4)), f.address == 0x00323E40, &last);
        if (bytes > 8000 || (n = nextCommands(bytes, r)) < 0) return -1;
        r[n++] = Region{material + 0x28, 1};
        if (last) r[n++] = Region{load32(0x009689A4) + 8, 4};    /* the buffer's new end */
        break;
    }
    case 0x0029B460: case 0x002995F0: case 0x00299AF8: {
        const uint32_t bytes = f.address == 0x0029B460 ? parameter_command_bytes(at) : f.address == 0x002995F0 ? mesh_command_bytes(argInt(at, 3), argInt(at, 4)) : instance_command_bytes(at);
        if (bytes > 8000 || (n = nextCommands(bytes, r)) < 0) return -1;
        r[n++] = Region{load32(0x009689A4) + 8, 4};
        if (const Addr lastTexture = f.address == 0x0029B460 ? argInt(at, 9) : 0) r[n++] = Region{lastTexture, 4};
        break;
    }
    case 0x0025E418: {                                           /* the commands, the program's copy and its settings */
        const Addr material = argInt(at, 3);
        const uint32_t bytes = material_command_bytes(material);
        if (bytes > 8000 || (n = nextCommands(bytes, r)) < 0) return -1;
        r[n++] = Region{load32(0x009689A4) + 8, 4};
        r[n++] = Region{material + 0x24, 5};
        r[n++] = Region{load32(material + 0x1C) + 8, 4};
        break;
    }
    case 0x0025CD40: {                                           /* the program's copy */
        uint32_t bytes;
        const Addr copy = patched_program(argInt(at, 3), &bytes);
        if (!copy || !bytes || bytes > 8000) return -1;
        r[n++] = Region{copy, bytes};
        r[n++] = Region{argInt(at, 3) + 0x24, 5};
        break;
    }
    case 0x003F0A90: {                                           /* what the job fetches, and the new entries */
        const Addr list = argInt(at, 4);
        const uint32_t pieces = (argInt(at, 6) + 0x3FFF) >> 14, used = load32(list + 8);
        if (pieces > 500 || load32(list + 0x14) < used + pieces * 8) return -1;
        if (const Addr sums = load32(argInt(at, 3) + 0x98)) r[n++] = Region{sums, 12};
        r[n++] = Region{load32(list + 0x10) + used, (pieces + 1) * 8};      /* (one more than it counts, now and then) */
        break;
    }
    case 0x003FAE70: {
        const Addr counts = load32(argInt(at, 4) + 12);
        return nodeRegions(at, argInt(at, 5), (load8(counts) != 0) + (load8(counts + 1) != 0), r, n);
    }
    case 0x003FA538: return nodeRegions(at, argInt(at, argInt(at, 7) ? 6 : 5), load8(load32(argInt(at, 4) + 12) + 2), r, n);
    case 0x00026970: {                                           /* the nodes, at the front of the memory manager's free memory; its fields */
        const Addr memory = load32(0x009A2238);
        const uint32_t left = load32(memory + 0x14);
        r[n++] = Region{memory, 0x7C};
        if (left) r[n++] = Region{load32(memory + 0x10), left < 4096 ? left : 4096};
        r[n++] = Region{0x009B6B24, 4};
        break;
    }
    case 0x00024A10: r[n++] = Region{load32(argInt(at, 3)), 0x6A0}; r[n++] = Region{0x007B88B0, 4}; break;      /* the character with its layers */
    case 0x003FF4E8:                                             /* the block of the tree under construction */
        if (const Addr block = argInt(at, 6) == 9 ? load32(argInt(at, 3) + 0x5C) : 0) r[n++] = Region{block, 16};
        break;
    case 0x003F0800: r[n++] = Region{load32(argInt(at, 3) + 0x14), 0x7C}; break;                                /* the memory manager */
    case 0x0044A5A8:                                             /* the list */
        if (argInt(at, 4) * argInt(at, 5) > 8000) return -1;
        if (argInt(at, 4)) r[n++] = Region{argInt(at, 3), argInt(at, 4) * argInt(at, 5)};
        break;
    case 0x003EF048: {                                           /* the new entry, where the table has it, the statistics */
        const Addr list = argInt(at, 3), entry = load32(list + 4), sums = load32(list + 0x50);
        if (!entry) return -1;
        r[n++] = Region{entry, 32};
        r[n++] = Region{load32(list + 8) + 4 * (load32(list + 0x44) - load32(list + 0x3C) - 1), 4};
        if (sums) r[n++] = Region{sums + 0x30, 8};
        break;
    }
    case 0x003EEA48: {                                           /* the table, the entry that goes */
        const Addr table = load32(argInt(at, 3) + 8);
        const uint32_t room = load32(argInt(at, 3) + 0x44);
        if (room > 1000) return -1;
        r[n++] = Region{table, 4 * room};
        for (uint32_t k = 0; k < room; k++) {
            const Addr entry = load32(table + 4 * k);
            if (!entry || load32(entry + 0x10) != argInt(at, 4)) continue;
            r[n++] = Region{entry, 32};
            break;
        }
        break;
    }
    case 0x003F22E0: {                                           /* that, the statistics, and in turns the finished list and the transfers it takes over */
        static uint32_t turn;
        const Addr job = argInt(at, 3), manager = load32(job + 0x14), sums = load32(job + 0x98);
        const uint32_t used = load32(job + 0x50), taken = 16 + load32(job + 0x20);
        r[n++] = Region{manager, 0x7C};
        if (sums) r[n++] = Region{sums, 0x30};
        if (used && (turn++ & 1)) {
            const uint32_t bytes = (used + 15 + 16 + 12 + 16 + 15) & ~15u, most = bytes < 4096 ? bytes : 4096, left = load32(manager + 0x14);
            if (left >= bytes) r[n++] = Region{load32(manager + 0x10) + left - most, most};
        } else {
            Addr commands = load32(job + 0x60);
            const uint32_t end = (load32(job + 0x54) - commands + 15) & ~15u, buffers = load32(manager + 0x20) & 7;
            if (!commands && buffers) commands = load32(load32(manager + 0x38 + (uint32_t)__builtin_ctz(buffers) * 4) + 12);
            if (commands) r[n++] = Region{commands + end, taken < 4096 ? taken : 4096};
        }
        break;
    }
    case 0x00362680: {                                           /* the blocks from the one at work to the one with room; a new one is made only once */
        const Addr area = argInt(at, 3);
        const uint32_t bytes = argInt(at, 4), alignment = argInt(at, 5);
        const int32_t first = (int32_t)load32(area + 0x1C), count = (int32_t)load32(area + 16);
        for (int32_t i = first; i < count && i < first + 64; i++) {
            const Addr block = load32(area + 12) + (uint32_t)i * 12;
            if (load32(block + 4) < ((load32(block + 8) + alignment - 1) & (0u - alignment)) + bytes) continue;
            r[n++] = Region{block, 12};
            return n;
        }
        return -1;
    }
    case 0x002CF5C8: {                                           /* the area the job's lists come from: its fields, the block at work, its free part */
        const Addr area = 0x00915C28;
        const int32_t index = (int32_t)load32(area + 0x1C);
        r[n++] = Region{area, 0x24};
        if (index < 0 || index >= (int32_t)load32(area + 16)) break;
        const Addr block = load32(area + 12) + (uint32_t)index * 12, end = load32(block + 4), from = (load32(block + 8) + 127) & ~127u;
        r[n++] = Region{block, 12};
        if (from < end) r[n++] = Region{from, end - from < 1024 ? end - from : 1024};
        break;
    }
    case 0x002065C0: {                                           /* what the arguments on the stack point to */
        static const uint8_t kAt[4] = {0x74, 0x7C, 0x84, 0x8C}, kBytes[4] = {16, 16, 4, 2};
        for (int k = 0; k < 4; k++)
            if (const Addr to = load32(argInt(at, 1) + kAt[k])) r[n++] = Region{k < 2 ? to & ~15u : to, kBytes[k]};
        break;
    }
    case 0x001E08B8: {                                           /* the planes on the edges */
        const Addr self = argInt(at, 3), sides = load32(load32(self + 0x14) + 0xE4) ? load32(self + 0x104) : 0;
        const int32_t count = sides ? (int32_t)load32(sides + 4) : 0;
        if (count > 480) return -1;
        if (count > 0) r[n++] = Region{load32(sides), (uint32_t)count * 16};
        break;
    }
    case 0x000B0880: {                                           /* the block of parts; none: the game makes one, which must not happen twice */
        const Addr block = view_part_block(at);
        if (!block) return -1;
        r[n++] = Region{block + 4, 4};
        r[n++] = Region{load32(block) + load32(block + 4) * 4, 4};
        break;
    }
    case 0x00252D78: case 0x00252AC0: {                          /* the whole tree as it will be */
        const int planes = view_planes_after(at, f.address == 0x00252D78);
        if (planes < 0) return -1;
        if (planes) r[n++] = Region{load32(argInt(at, 4) + 0xC), (uint32_t)planes * 32};
        break;
    }
    case 0x00194238: case 0x00193EC0: {                          /* the new planes, and the open places before the old ones */
        const Addr tree = argInt(at, 5), all = load32(tree + 0xC);
        const uint32_t count = load32(tree + 0x10);
        const int more = occluder_planes(at, f.address == 0x00194238);
        const uint32_t planes = count + (more > 0 ? (uint32_t)more : 0);
        if (more < -1 || planes > 1024) return -1;
        if (planes) r[n++] = Region{all, planes * 32};
        break;
    }
    case 0x00387640: case 0x003876A8: case 0x002BA8B0: r[n++] = Region{0x00967BB0, 0x810}; break;       /* the state of the random numbers */
    default: break;
    }
    return n;
}
void keep(const Region* r, int n, const ppu_context* after, Results* k)
{
    k->bytes = 0;
    for (int i = 0; i < n; i++) { memcpy(k->mem + k->bytes, vm_base + r[i].at, r[i].bytes); k->bytes += r[i].bytes; }
    k->r3 = after->gpr[3];
    memcpy(k->v2, &after->vr[2], 16);
    k->f1 = after->fpr[1];
    k->serial = load32(kTransformSerial);
}
void putBack(const Region* r, int n, const Results& k, bool serial = true)
{
    uint32_t p = 0;
    for (int i = 0; i < n; i++) { memcpy(vm_base + r[i].at, k.mem + p, r[i].bytes); p += r[i].bytes; }
    if (serial && load32(kTransformSerial) != k.serial) store32(kTransformSerial, k.serial);
}

/* Only "1st" against "1st" and "2nd" against "2nd" says which version is faster: the second one finds everything in the cache. */
void took(Tally& t, bool pc, bool second, uint64_t ticks) { t.as[pc][second].ticks += ticks; t.as[pc][second].n++; }
const char* average(char (&to)[16], const Tally& t, bool pc, bool second)
{
    const auto& a = t.as[pc][second];
    if (a.n) snprintf(to, sizeof to, "%.0f", (double)a.ticks / (double)a.n); else { to[0] = '-'; to[1] = 0; }
    return to;
}
void report()
{
    fprintf(stderr, "[main1-check] %-26s %10s %10s %9s %8s %11s %11s | %9s %9s %9s %9s\n", "function", "calls", "different", "declined", "skipped", "game ticks", "pc ticks",
            "game 1st", "pc 1st", "game 2nd", "pc 2nd");
    for (int i = 0; i < kCount; i++) {
        const Tally& t = s_tally[i];
        if (!t.calls) continue;
        const double n = t.timed ? (double)t.timed : 1.0;
        char a[4][16];
        fprintf(stderr, "[main1-check] %-26s %10llu %10llu %9llu %8llu %11.0f %11.0f | %9s %9s %9s %9s\n", kFunctions[i].name, (unsigned long long)t.calls, (unsigned long long)t.different,
                (unsigned long long)t.declined, (unsigned long long)t.skipped, (double)t.ticksGame / n, (double)t.ticksPc / n,
                average(a[0], t, false, false), average(a[1], t, true, false), average(a[2], t, false, true), average(a[3], t, true, true));
    }
    fflush(stderr);
}

bool equal(const PcFunction& f, const Results& g, const Results& p)
{
    return !memcmp(g.mem, p.mem, g.bytes) && (!(f.returns & RET_INT) || g.r3 == p.r3) && (!(f.returns & RET_VEC) || !memcmp(g.v2, p.v2, 16)) &&
           (!(f.returns & RET_FLOAT) || !memcmp(&g.f1, &p.f1, 8)) && g.serial == p.serial;
}

/* -> are they the same? A line for the first differences of each function. */
bool same(const PcFunction& f, const ppu_context& entry, const Region* r, int n, Tally& t)
{
    const Results &g = s_game, &p = s_pc;
    const bool mem = !memcmp(g.mem, p.mem, g.bytes), r3 = !(f.returns & RET_INT) || g.r3 == p.r3, v2 = !(f.returns & RET_VEC) || !memcmp(g.v2, p.v2, 16);
    const bool f1 = !(f.returns & RET_FLOAT) || !memcmp(&g.f1, &p.f1, 8), serial = g.serial == p.serial;
    if (mem && r3 && v2 && f1 && serial) return true;
    t.different++;
    if (t.shown >= 8) return false;
    t.shown++;
    fprintf(stderr, "[main1-check] %s(%08X, %08X, %08X, %08X) from %08X:", f.name, argInt(&entry, 3), argInt(&entry, 4), argInt(&entry, 5), argInt(&entry, 6), (uint32_t)entry.lr);
    if (!r3) fprintf(stderr, " r3 game %llX, pc %llX;", (unsigned long long)g.r3, (unsigned long long)p.r3);
    if (!f1) fprintf(stderr, " f1 game %.9g, pc %.9g;", g.f1, p.f1);
    if (!serial) fprintf(stderr, " serial game %u, pc %u;", g.serial, p.serial);
    if (!v2) for (int k = 0; k < 16; k += 4) {
        uint32_t a, b;
        memcpy(&a, g.v2 + k, 4); memcpy(&b, p.v2 + k, 4);
        fprintf(stderr, " v2[%d] game %08X, pc %08X;", k / 4, __builtin_bswap32(a), __builtin_bswap32(b));
    }
    int words = 0;
    uint32_t at = 0;
    for (int i = 0; i < n && !mem; i++)
        for (uint32_t w = 0; w < r[i].bytes; w++, at++) {
            if (g.mem[at] == p.mem[at] || words >= 6) continue;
            words++;
            const uint32_t k = w & ~3u, m = at - (w - k);
            uint32_t a = 0, b = 0;
            memcpy(&a, g.mem + m, 4); memcpy(&b, p.mem + m, 4);
            fprintf(stderr, " %08X+%X game %08X, pc %08X;", r[i].at, k, __builtin_bswap32(a), __builtin_bswap32(b));
            const uint32_t rest = k + 3 < r[i].bytes ? k + 3 - w : r[i].bytes - 1 - w;
            w += rest; at += rest;
        }
    fprintf(stderr, "\n");
    return false;
}

void runBoth(const PcFunction& f, ppu_context* c, ppu_hook_body body, Tally& t)
{
    const ppu_context entry = *c;
    Region where[4];
    const int n = regions(f, &entry, where);
    if (n < 0) { t.skipped++; if (!f.pc(c)) runGame(c, body); return; }
    uint8_t counters[64];
    const Addr live = f.returns & LIVE ? load32(where[0].at - 0xC0) + 64 : 0;
    if (live) memcpy(counters, vm_base + live, 64);
    /* on another thread the count of moved nodes is the main thread's, and goes on meanwhile: neither compared nor put back */
    const bool moves = !(f.returns & QUIET) && mainThread(c);
    keep(where, n, c, &s_before);
    const bool pcFirst = t.calls & 1;                            /* the second one finds the data in the cache: take turns */
    bool taken = false;
    uint64_t ticks[2] = {0, 0};
    for (int pass = 0; pass < 2; pass++) {
        const bool pc = pcFirst == (pass == 0);
        if (pass) { *c = entry; putBack(where, n, s_before, moves); }
        s_inside = pc ? 2 : 1;
        const uint64_t t0 = __rdtsc();
        if (pc) taken = f.pc(c); else runGame(c, body);
        ticks[pc] = __rdtsc() - t0;
        s_inside = 0;
        keep(where, n, c, pc ? &s_pc : &s_game);
    }
    if (!moves) s_pc.serial = s_game.serial = s_before.serial;
    bool good;
    if (!taken) {                                                /* a declined call must have changed nothing */
        t.declined++;
        good = !memcmp(s_pc.mem, s_before.mem, s_pc.bytes) && s_pc.serial == s_before.serial;
        if (!good) { t.different++; if (t.shown++ < 8) fprintf(stderr, "[main1-check] %s(%08X, %08X, %08X): declined, but wrote something\n", f.name, argInt(&entry, 3), argInt(&entry, 4), argInt(&entry, 5)); }
    } else if (live && memcmp(counters, vm_base + live, 64)) {
        t.skipped++;
        good = true;
    } else {
        t.timed++; t.ticksGame += ticks[0]; t.ticksPc += ticks[1];
        took(t, false, pcFirst, ticks[0]); took(t, true, !pcFirst, ticks[1]);
        good = equal(f, s_game, s_pc);
        if (!good) {
            /* An SPU job may have written what the function reads (a joint, a scale) between the two. Then the version that
             * ran first gives the second one's answer when it runs again; if the two really differ, it cannot. */
            *c = entry;
            putBack(where, n, s_before, moves);
            s_inside = pcFirst ? 2 : 1;
            if (pcFirst) f.pc(c); else runGame(c, body);
            s_inside = 0;
            keep(where, n, c, &s_again);
            if (!moves) s_again.serial = s_game.serial;
            if (equal(f, s_again, pcFirst ? s_game : s_pc)) {
                if (t.moved++ < 4)
                    fprintf(stderr, "[main1-check] %s(%08X, %08X, %08X): what it reads changed between the two runs, the same when run again (%d)\n",
                            f.name, argInt(&entry, 3), argInt(&entry, 4), argInt(&entry, 5), t.moved);
                return;                                          /* (the state is the last pass's, and that is the game's) */
            }
            same(f, entry, where, n, t);
            putBack(where, n, s_game, moves);
            c->gpr[3] = s_game.r3; memcpy(&c->vr[2], s_game.v2, 16); c->fpr[1] = s_game.f1;
            return;
        }
    }
    if (pcFirst || (good && taken)) return;                      /* the last pass was the game's, or gave the same */
    putBack(where, n, s_game, moves);
    c->gpr[3] = s_game.r3; memcpy(&c->vr[2], s_game.v2, 16); c->fpr[1] = s_game.f1;
}

/* STARTS: the PC version without what it starts, then the game's, which always finds the data in the cache. To compare with that,
 * the PC version rehearses twice in every other call (not those that take a new copy of a program: each takes the next place). */
void rehearse(const PcFunction& f, ppu_context* c, ppu_hook_body body, Tally& t)
{
    const ppu_context entry = *c;
    Region where[4];
    const int n = regions(f, &entry, where);
    if (n < 0) { t.skipped++; if (!f.pc(c)) runGame(c, body); return; }
    static Rehearsal unused;
    keep(where, n, c, &s_before);
    g_rehearsal = &unused;
    s_inside = 2;
    const bool twice = (t.calls & 1) && f.address != 0x0025CD40 && f.address != 0x0025E418;
    if (twice) {
        f.pc(c);
        putBack(where, n, s_before);
        *c = entry;
    }
    const uint64_t t0 = __rdtsc();
    const bool taken = f.pc(c);
    const uint64_t t1 = __rdtsc();
    g_rehearsal = 0;
    keep(where, n, c, &s_pc);
    putBack(where, n, s_before);
    *c = entry;
    s_inside = 1;
    const Addr nextCopy = f.address == 0x0025CD40 ? load32(0x0091A14C) : 0;
    const uint64_t t2 = __rdtsc();
    runGame(c, body);
    const uint64_t t3 = __rdtsc();
    s_inside = 0;
    if (f.address == 0x0025CD40 && load32(argInt(&entry, 3) + 0x24) != where[0].at) {      /* a new copy: the same contents, each in its own place */
        const Addr trial = where[0].at;
        uint32_t told;
        memcpy(&told, s_pc.mem + where[0].bytes, 4);
        where[0].at = load32(argInt(&entry, 3) + 0x24);
        static uint32_t others;                                  /* another thread took the next place first */
        if (where[0].at != nextCopy && !(++others & (others - 1))) fprintf(stderr, "[main1-check] program_patch: %u new copies were not at the next free place\n", others);
        keep(where, n, c, &s_game);
        if (__builtin_bswap32(told) == trial) memcpy(s_pc.mem + where[0].bytes, s_game.mem + where[0].bytes, 4);
    } else
        keep(where, n, c, &s_game);
    s_pc.serial = s_game.serial;                                 /* (what it starts may move nodes) */
    if (!taken) { t.declined++; return; }
    t.timed++; t.ticksPc += t1 - t0; t.ticksGame += t3 - t2;
    took(t, true, twice, t1 - t0); took(t, false, true, t3 - t2);
    same(f, entry, where, n, t);
}

/* AGAIN: the game's version for good, then the PC version up to where it tells others */
void repeat(const PcFunction& f, ppu_context* c, ppu_hook_body body, Tally& t)
{
    const ppu_context entry = *c;
    Region where[4];
    const int n = regions(f, &entry, where);
    if (n < 0) { t.skipped++; if (!f.pc(c)) runGame(c, body); return; }
    static Rehearsal withMethods;
    withMethods.methods = true;
    keep(where, n, c, &s_before);
    s_inside = 1;
    const uint64_t t0 = __rdtsc();
    runGame(c, body);
    const uint64_t t1 = __rdtsc();
    keep(where, n, c, &s_game);
    const ppu_context after = *c;
    *c = entry;
    s_before.serial = load32(kTransformSerial);
    putBack(where, n, s_before);
    g_rehearsal = &withMethods;
    s_inside = 2;
    const uint64_t t2 = __rdtsc();
    const bool taken = f.pc(c);
    const uint64_t t3 = __rdtsc();
    s_inside = 0;
    g_rehearsal = 0;
    keep(where, n, c, &s_pc);
    s_pc.serial = s_game.serial = load32(kTransformSerial);
    putBack(where, n, s_game);
    *c = after;
    if (!taken) { t.declined++; return; }
    t.timed++; t.ticksGame += t1 - t0; t.ticksPc += t3 - t2;
    took(t, false, false, t1 - t0); took(t, true, true, t3 - t2);
    same(f, entry, where, n, t);
}

/* ASKS: which calls of 0011F230 would the PC version make, which ones does the game's make? */
void compareAsks(const PcFunction& f, ppu_context* c, ppu_hook_body body, Tally& t)
{
    const ppu_context entry = *c;
    static Results before;                                       /* (random numbers it has used) */
    Region where[4];
    const int n = regions(f, &entry, where);
    keep(where, n, c, &before);
    s_asksPc.asked = s_asksGame.asked = 0;
    s_asksPc.partly = false;
    g_rehearsal = &s_asksPc;
    s_inside = 2;
    const bool taken = f.pc(c);
    const uint64_t answer = c->gpr[3];
    s_inside = 0;
    g_rehearsal = 0;
    *c = entry;
    before.serial = load32(kTransformSerial);
    putBack(where, n, before);
    s_heard = &s_asksGame;
    runGame(c, body);                                            /* (the calls it makes are checked themselves) */
    s_heard = 0;
    if (!taken) { t.declined++; return; }
    bool good = s_asksPc.partly ? s_asksPc.asked <= s_asksGame.asked : s_asksPc.asked == s_asksGame.asked && (!(f.returns & RET_INT) || answer == c->gpr[3]);
    for (int k = 0; good && k < s_asksPc.asked && k < Rehearsal::kRoom; k++)
        good = s_asksPc.ask[k].list == s_asksGame.ask[k].list && s_asksPc.ask[k].surface == s_asksGame.ask[k].surface;
    if (good) return;
    t.different++;
    if (t.shown++ < 8)
        fprintf(stderr, "[main1-check] %s(%08X, %08X, %08X): the game asks for %d surfaces, the PC version for %d\n", f.name, argInt(&entry, 3), argInt(&entry, 4), argInt(&entry, 5), s_asksGame.asked, s_asksPc.asked);
}

/* APPENDS: what would the PC version put into the list {things, how many}, what does the game's? */
Addr appendedTo(const PcFunction& f, const ppu_context* c)
{
    return f.address == 0x00208E90 ? argInt(c, 9) : f.address == 0x00208300 ? load32(argInt(c, 1) + 0x74) : f.address == 0x001C5E30 ? argInt(c, 7) : argInt(c, 5);
}
void compareAppended(const PcFunction& f, ppu_context* c, ppu_hook_body body, Tally& t)
{
    const ppu_context entry = *c;
    const Addr list = appendedTo(f, c);
    static Rehearsal noted;
    noted.asked = 0;
    const uint32_t before = load32(list + 4);
    const bool pcFirst = t.calls & 1;                            /* in turns: the first one fetches the data, and brings what moved up to date */
    bool taken = false;
    uint64_t ticks[2] = {0, 0};
    ppu_context after = entry;
    for (int pass = 0; pass < 2; pass++) {
        const bool pc = pcFirst == (pass == 0);
        *c = entry;
        g_rehearsal = pc ? &noted : 0;                           /* (it only notes: the list stays the game's) */
        s_inside = pc ? 2 : 1;
        const uint64_t t0 = __rdtsc();
        if (pc) taken = f.pc(c); else runGame(c, body);
        ticks[pc] = __rdtsc() - t0;
        s_inside = 0;
        g_rehearsal = 0;
        if (!pc) after = *c;
    }
    *c = after;
    if (!taken) { t.declined++; return; }
    t.timed++; t.ticksPc += ticks[1]; t.ticksGame += ticks[0];
    took(t, false, pcFirst, ticks[0]); took(t, true, !pcFirst, ticks[1]);
    const uint32_t more = load32(list + 4) - before;
    const uint32_t each = f.address == 0x001C5E30 ? 12 : 4;       /* bytes an entry; the last word is compared */
    const Addr added = load32(list) + before * each + each - 4;
    bool good = more == (uint32_t)noted.asked;
    for (uint32_t k = 0; good && k < more && k < Rehearsal::kRoom; k++) good = load32(added + k * each) == noted.ask[k].surface;
    if (good) return;
    t.different++;
    if (t.shown++ < 8)
        fprintf(stderr, "[main1-check] %s(%08X, %08X, %08X) from %08X: the game finds %u, the PC version %d, or others\n", f.name, argInt(&entry, 3), argInt(&entry, 4), list, (uint32_t)entry.lr, more, noted.asked);
}

void checked(int i, ppu_context* c, ppu_hook_body body)
{
    static int asking;
    const PcFunction& f = kFunctions[i];
    Tally& t = s_tally[i];
    if (s_heard && f.address == 0x0011F230) s_heard->note(argInt(c, 3), argInt(c, 9));
    if (s_heard && f.address == 0x001F2AC0) s_heard->note(argInt(c, 3), argInt(c, 4));
    if (s_heard && f.address == 0x000B0880) {                    /* material and part, piece and sort key */
        s_heard->note(load32(argInt(c, 4)), load32(argInt(c, 6)));
        s_heard->note(load32(argInt(c, 5)), load32(argInt(c, 4) + 4));
    }
    if (f.address == 0x001E08B8) walk_area_changed(c, argInt(c, 3));
    if (f.address == 0x002075F0) touch_thing_moved(c, argInt(c, 3), argInt(c, 4));    /* (whichever version runs) */
    if (f.address == 0x0014D858) {                               /* its jobs compare, and each of them asks for a note: also when the caller is being checked */
        t.calls++; t.skipped++;
        character_note(c);
        runGame(c, body);
        return;
    }
    if (s_inside == 1) { runGame(c, body); return; }
    if (s_inside == 2) { if (!f.pc(c)) runGame(c, body); return; }
    if (f.returns & ALONE) { t.calls++; t.skipped++; if (!f.pc(c)) runGame(c, body); return; }
    if (f.returns & ASKS) {
        if (__atomic_exchange_n(&asking, 1, __ATOMIC_ACQUIRE)) { if (!f.pc(c)) runGame(c, body); return; }
        t.calls++;
        compareAsks(f, c, body, t);
        __atomic_store_n(&asking, 0, __ATOMIC_RELEASE);
        return;
    }
    if (__atomic_exchange_n(&s_busy, 1, __ATOMIC_ACQUIRE)) { if (!f.pc(c)) runGame(c, body); return; }     /* another thread checks just now */
    t.calls++;
    if (f.returns & STARTS) rehearse(f, c, body, t);
    else if (f.returns & AGAIN) repeat(f, c, body, t);
    else if (f.returns & APPENDS) compareAppended(f, c, body, t);
    else runBoth(f, c, body, t);
    const uint64_t now = __rdtsc();
    if (now > s_nextReport) {
        if (s_nextReport) report();
        s_nextReport = now + 35000000000ull;                     /* about ten seconds */
    }
    __atomic_store_n(&s_busy, 0, __ATOMIC_RELEASE);
}

/* ---- the hooks: one small function per line of the table ------------------------------------------------------- */
/* A PC version that always declines looks like one that works: the game's own code gives the right result. So it is said. */
uint32_t s_declined[kCount];
__attribute__((noinline, cold)) void declined(int i)
{
    const uint32_t n = __atomic_add_fetch(&s_declined[i], 1, __ATOMIC_RELAXED);
    if (n >= 4096 && !(n & (n - 1))) fprintf(stderr, "[main1] %s (%08X) declined %u times: the game's own code ran\n", kFunctions[i].name, kFunctions[i].address, n);
}
template <int I> void hookPc(ppu_context* c, ppu_hook_body body)
{
    if (UNLIKELY(!kFunctions[I].pc(c))) { declined(I); runGame(c, body); }
}
template <int I> void hookCheck(ppu_context* c, ppu_hook_body body) { checked(I, c, body); }

/* is the address in a list like 3559D0,0x00355420 ? */
bool listed(const char* list, uint32_t address)
{
    for (const char* p = list; p && *p;) {
        if (strtoul(p, 0, 16) == address) return true;
        while (*p && *p != ',') p++;
        if (*p) p++;
    }
    return false;
}
template <int I> struct Install {
    static int run(const char* off, bool check)
    {
        int n = 0;
        if (!listed(off, kFunctions[I].address)) { ppu_hook_set(kFunctions[I].address, check ? hookCheck<I> : hookPc<I>); n = 1; }
        return n + Install<I + 1>::run(off, check);
    }
};
template <> struct Install<kCount> { static int run(const char*, bool) { return 0; } };

__attribute__((constructor)) void install()
{
    const char *on = getenv("PS3_PC_MAIN1"), *ck = getenv("PS3_PC_MAIN1_CHECK");
    if (on && on[0] == '0' && !on[1]) { fprintf(stderr, "[main1] off (PS3_PC_MAIN1=0): the main thread's functions run translated\n"); return; }
    const bool check = ck && *ck && *ck != '0';
    g_checking = check;
    const int n = Install<0>::run(getenv("PS3_PC_MAIN1_OFF"), check);
    fprintf(stderr, "[main1] %d of the game's main-thread functions run as PC code%s\n", n, check ? ", checked against the translated ones" : "");
}

}   /* namespace */
}   /* namespace game */
