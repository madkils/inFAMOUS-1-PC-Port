/* Who writes a line of the scene's lists tells the boxes that are kept of them (../spu/kept_boxes.h).
 *
 * The scene (r3 of all but the last): +12 the lists of what can move, for the picture, +68 the same for the shadow maps; each {addresses of its
 * chunks, how many, ..}. A thing: +68 its line in both, or -1. A part of the city has three such lists, 28 bytes each, at its start.
 *
 * The functions stay the game's own and are only listened to: the mark is made after the line is written. What moves goes the PC way
 * (attachment_follow in object_updates.cpp), which tells by itself; its hook here is for the game's own version.
 * Without PS3_PC_WALK_KEPT nothing is listened to. */
#include <stdio.h>
#include "game_functions.h"
#include "../spu/kept_boxes.h"

namespace game {
namespace {

enum : uint32_t { kPicture = 12, kShadow = 68, kLineOf = 68, kListBytes = 28, kLists = 3, kNone = ~0u };
enum { JOINS, LEAVES, MOVES, ANEW, HOOKS };
constexpr uint32_t kAt[HOOKS] = {0x00251DE0, 0x00251398, 0x002527A8, 0x002520E0};
ppu_hook_fn s_next[HOOKS];                                       /* who listened before */

PC_INLINE void goOn(int which, ppu_context* c, ppu_hook_body body)
{
    if (s_next[which]) { s_next[which](c, body); return; }
    body(c);
    finishJumps(c);
}
/* the chunk a line of a list is in, or 0 */
PC_INLINE Addr chunkOf(Addr list, uint32_t line)
{
    return line / KEPT_LINES < load32(list + 4) ? load32(load32(list) + line / KEPT_LINES * 4) : 0;
}
void joins(ppu_context* c, ppu_hook_body body)
{
    const Addr scene = argInt(c, 3), thing = argInt(c, 4);
    const uint32_t pictures = load32(scene + kPicture + 4), shadows = load32(scene + kShadow + 4);
    goOn(JOINS, c, body);
    /* a list was full and got one more chunk: whatever that memory held before is over */
    if (load32(scene + kPicture + 4) != pictures) kept_boxes_anew(chunkOf(scene + kPicture, pictures * KEPT_LINES));
    if (load32(scene + kShadow + 4) != shadows) kept_boxes_anew(chunkOf(scene + kShadow, shadows * KEPT_LINES));
    const uint32_t line = load32(thing + kLineOf);
    if (line == kNone) return;
    kept_boxes_anew(chunkOf(scene + kPicture, line));
    kept_boxes_anew(chunkOf(scene + kShadow, line));
}
void leaves(ppu_context* c, ppu_hook_body body)
{
    const Addr scene = argInt(c, 3), thing = argInt(c, 4);
    const uint32_t line = load32(thing + kLineOf);
    goOn(LEAVES, c, body);
    if (line == kNone) return;
    kept_boxes_anew(chunkOf(scene + kPicture, line));
    kept_boxes_anew(chunkOf(scene + kShadow, line));
}
void moves(ppu_context* c, ppu_hook_body body)
{
    const Addr scene = argInt(c, 3), thing = argInt(c, 4);
    goOn(MOVES, c, body);
    const uint32_t line = load32(thing + kLineOf);
    if (line == kNone) return;
    kept_boxes_line(chunkOf(scene + kPicture, line), line);
    kept_boxes_line(chunkOf(scene + kShadow, line), line);
}
void anew(ppu_context* c, ppu_hook_body body)
{
    const Addr cell = argInt(c, 3);
    const bool changed = load8(cell + 148) != 0;                 /* (nothing is done otherwise) */
    goOn(ANEW, c, body);
    if (!changed) return;
    for (uint32_t k = 0; k < kLists; k++) {
        const Addr list = cell + k * kListBytes, chunks = load32(list);
        for (uint32_t i = 0, n = load32(list + 4); i < n; i++) kept_boxes_anew(load32(chunks + i * 4));
    }
}

__attribute__((constructor)) void listen()
{
    if (!kept_boxes_begin()) return;
    constexpr ppu_hook_fn kFn[HOOKS] = {joins, leaves, moves, anew};
    for (int i = 0; i < HOOKS; i++) { s_next[i] = ppu_hook_get(kAt[i]); ppu_hook_set(kAt[i], kFn[i]); }
    fprintf(stderr, "[scene walk] the boxes of the scene's lists are kept between pictures (PS3_PC_WALK_KEPT)\n");
}

}   /* namespace */
}   /* namespace game */
