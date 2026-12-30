/* Every function of the game that has a PC version in this folder, by file (main_thread.cpp has the table). */
#pragma once
#include "game_memory.h"

namespace game {

/* false = declined: nothing of the game's data was changed, its own version has to run */
typedef bool (*PcVersion)(ppu_context*);

/* The check mode (main_thread.cpp) lets the PC version of a function that starts something go first, without it: it writes
 * its results and notes what it would have started. Set only then, for the thread that checks. */
struct Rehearsal {
    enum { kRoom = 256 };
    bool methods;                                                /* the methods it calls do run (AGAIN in main_thread.cpp) */
    bool partly;                                                 /* what comes next depends on what the last call really did: compared up to it */
    int asked;
    struct { Addr list, surface; } ask[kRoom];                   /* the calls of 0011F230 */
    void note(Addr list, Addr surface) { if (asked < kRoom) { ask[asked].list = list; ask[asked].surface = surface; } asked++; }
};
extern __thread Rehearsal* g_rehearsal;
extern bool g_checking;                                          /* PS3_PC_MAIN1_CHECK=1 */
/* code of the game that runs for good, in a rehearsal too */
struct Suspended {
    Rehearsal* const was;
    Suspended() : was(g_rehearsal) { g_rehearsal = 0; }
    ~Suspended() { g_rehearsal = was; }
};

/* memory_blocks.cpp */
bool pool_make(ppu_context*);
bool particles_make(ppu_context*);
bool particles_begin(ppu_context*);
bool scene_lists_make(ppu_context*);

/* pack_loading.cpp */
bool pack_step(ppu_context*);
bool pack_add_things(ppu_context*);
bool pack_take_things(ppu_context*);

/* scene_nodes.cpp */
bool node_get_local_matrix(ppu_context*);
bool node_update_world_matrix(ppu_context*);
bool node_get_world_matrix(ppu_context*);
bool node_get_position(ppu_context*);
bool node_velocity_motion(ppu_context*);
bool node_spin_motion(ppu_context*);
bool body_get_motion(ppu_context*);
bool node_get_motion(ppu_context*);
bool parent_get_motion(ppu_context*);
bool object_get_motion(ppu_context*);
bool matrix_multiply(ppu_context*);
bool matrix_for_normals(ppu_context*);
bool box_through_matrix(ppu_context*);
bool part_get_matrix(ppu_context*);
bool matrices_close(ppu_context*);
bool matrix_decompose(ppu_context*);

/* ground_contacts.cpp */
bool tree_trace_segment(ppu_context*);
bool contact_add_below(ppu_context*);
bool character_touch(ppu_context*);
bool vehicle_touch(ppu_context*);

/* scene_boxes.cpp */
bool scene_find_things(ppu_context*);

/* draw_constants.cpp */
bool part_set_world(ppu_context*);
bool part_set_place(ppu_context*);
bool part_set_screen(ppu_context*);
bool part_set_normals(ppu_context*);
bool part_draw(ppu_context*);

/* draw_materials.cpp */
bool part_finish(ppu_context*);
bool part_draw_plain(ppu_context*);
bool part_set_parameters(ppu_context*);
bool mesh_draw(ppu_context*);
bool instance_set_values(ppu_context*);
bool group_draw(ppu_context*);
bool group_draw_lit(ppu_context*);
bool material_begin(ppu_context*);
bool material_draw(ppu_context*);
bool program_patch(ppu_context*);
bool program_patch_row(ppu_context*);
/* material_records.cpp */
bool materials_loaded(ppu_context*);
/* for the check: the bytes of commands such a call writes */
uint32_t part_command_bytes(Addr material, Addr part, bool placed, bool* last);
uint32_t parameter_command_bytes(const ppu_context*);
uint32_t mesh_command_bytes(Addr layout, Addr mesh);
uint32_t instance_command_bytes(const ppu_context*);
uint32_t material_command_bytes(Addr material);
Addr patched_program(Addr material, uint32_t* bytes);

/* object_updates.cpp */
bool attachment_follow(ppu_context*);
bool surfaces_remember(ppu_context*);
bool surfaces_follow(ppu_context*);
bool parts_update_bounds(ppu_context*);
bool animation_update(ppu_context*);
bool object_update(ppu_context*);
bool object_begin(ppu_context*);
bool object_follow(ppu_context*);
bool object_draw(ppu_context*);
bool node_begin(ppu_context*);
bool node_step(ppu_context*);
bool node_decide_state(ppu_context*);
bool world_update_lists(ppu_context*);

/* command_lists.cpp */
bool list_reserve(ppu_context*);
bool list_add_transfer(ppu_context*);

/* touch_bounds.cpp */
bool body_update_bounds(ppu_context*);

/* light_records.cpp */
bool light_write_record(ppu_context*);
bool light_follow(ppu_context*);
bool light_step(ppu_context*);

/* touch_pairs.cpp */
bool ends_follow_box(ppu_context*);
bool world_sort_ends(ppu_context*);
void touch_thing_moved(const ppu_context*, Addr world, Addr thing);      /* (from the check) */
bool world_find_in_box(ppu_context*);
bool world_find_in_sphere(ppu_context*);

/* job_polls.cpp */
bool job_is_done(ppu_context*);
bool jobs_wait_for_ring(ppu_context*);
/* what this thread asked it last */
struct JobAnswer { uint32_t questions, handle; bool done; };
extern __thread JobAnswer g_jobAnswer;
bool job_counters(const ppu_context*, uint32_t handle, Addr* row, uint32_t* target);

/* memory_blocks.cpp */
bool memory_copy(ppu_context*);
bool memory_move(ppu_context*);
bool memory_fill(ppu_context*);
bool fmod_float(ppu_context*);

/* names.cpp */
bool name_find(ppu_context*);

/* waits.cpp */
bool jobs_wait_for_group(ppu_context*);
bool jobs_wait_for_token(ppu_context*);
bool world_update_objects(ppu_context*);

/* part_order.cpp */
bool parts_sort(ppu_context*);

/* animation_commands.cpp */
bool clip_commands(ppu_context*);
bool blend_commands(ppu_context*);
bool tree_commands(ppu_context*);
bool character_commands(ppu_context*);
bool character_job(ppu_context*);
bool character_animation(ppu_context*);
bool module_command(ppu_context*);
bool place_from_end(ppu_context*);
bool place_free(ppu_context*);
bool pose_build_tree(ppu_context*);
bool layers_advance(ppu_context*);
bool animation_allocate(ppu_context*);
bool list_place(ppu_context*);
bool job_close(ppu_context*);
bool job_room(ppu_context*, Addr job, uint32_t halfwords, uint32_t bytes, uint32_t transfers, uint32_t beforeHalfwords, uint32_t beforeBytes, uint32_t beforeTransfers);
/* job_submit.cpp */
bool area_allocate(ppu_context*);
bool area_ask(ppu_context*);
bool queue_make(ppu_context*);
bool table_find16(ppu_context*);
bool job_submit(ppu_context*);
bool materials_submit(ppu_context*);

/* collision.cpp */
bool line_through_sphere(ppu_context*);
bool sphere_trace_line(ppu_context*);
bool surface_trace_line(ppu_context*);
bool world_trace_line(ppu_context*);
bool path_point(ppu_context*);
bool path_nearest(ppu_context*);
bool area_update(ppu_context*);

/* path_search.cpp */
bool path_search(ppu_context*);
/* walk_areas.cpp */
bool walk_area_at(ppu_context*);
void walk_area_changed(const ppu_context*, Addr area);          /* 001E08B8 runs for this one */

/* guest_math.cpp */
bool sine_float(ppu_context*);
bool arc_tangent2_float(ppu_context*);
bool floor_float(ppu_context*);
bool random_int(ppu_context*);
bool random_float(ppu_context*);
bool angle_wrap(ppu_context*);
bool matrix_from_axis(ppu_context*);

/* characters.cpp */
bool character_set_spot(ppu_context*);
bool characters_choose_spots(ppu_context*);
bool part_sort_key(ppu_context*);
bool sphere_is_seen(ppu_context*);
bool box_is_seen(ppu_context*);
bool view_add_part(ppu_context*);
Addr view_part_block(const ppu_context*);                       /* where the last one would write (for the check) */
bool model_draw(ppu_context*);

/* occluders.cpp */
bool view_hide(ppu_context*);
bool view_solid(ppu_context*);
bool occluder_hide(ppu_context*);
bool occluder_solid(ppu_context*);
int view_planes_after(const ppu_context*, bool outline);         /* for the check: how many planes the tree will hold; -1 declined */
int occluder_planes(const ppu_context*, bool outline);          /* how many planes a call will add; -1 no room, -2 declined (for the check) */

/* character_pieces.cpp */
bool character_draw(ppu_context*);
void character_note(const ppu_context*);                         /* for the check */

/* parts_in_box.cpp */
bool parts_in_box(ppu_context*);

/* effects_step.cpp */
bool effects_step(ppu_context*);
bool emitter_step(ppu_context*);
bool effect_place(ppu_context*);

/* scene_draw.cpp */
bool scene_draw(ppu_context*);
bool effect_draw(ppu_context*);
bool emitter_surface(ppu_context*);
bool surface_by_name(ppu_context*);

/* memory_heap.cpp */
bool heap_take(ppu_context*);
bool heap_release(ppu_context*);
bool memory_new(ppu_context*);
bool memory_new_aligned(ppu_context*);
bool memory_new_pair(ppu_context*);
bool memory_delete(ppu_context*);
bool memory_return(ppu_context*);
bool area_open(ppu_context*);
bool area_close(ppu_context*);

/* map_icons.cpp */
bool map_icons(ppu_context*);

/* effect_jobs.cpp */
bool particles_send(ppu_context*);
bool arcs_send(ppu_context*);

/* scripts.cpp */
bool script_run(ppu_context*);
bool script_find(ppu_context*);

}   /* namespace game */
