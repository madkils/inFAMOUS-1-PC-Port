/* Which things of the scene are where a box is.
 *
 * A scene's still things hang in a tree of boxes that is stored as a stream of commands: "go on only if this box is met",
 * "look into that stream later, too", "there is a thing". The game asks it for every object it draws (which lights reach
 * it?), with some hundred boxes a frame, each of them turned by its group's matrix. */
#include "game_functions.h"
#include "scene_nodes.h"
#include "stream_boxes.h"
#include "../spoons.h"

namespace game {
namespace {

/* the streams still to look into */
struct Rest { Mat4 matrix; Addr at; uint32_t bytes; };
enum { kDeep = 384,                                              /* as many as the game's own list has room for; it does not look whether there is any */
       kDeeper = 8192 };                                         /* room behind those (PS3_PC_SPOONS, word `lists`): asked for when it is needed, so nearly never */

struct Query {
    Vec least, greatest;
    /* 00381B88 do the boxes overlap? (touching does not count) */
    __attribute__((always_inline)) bool meets(const BoxTurn& t, Addr packed) const
    {
        Vec a, b, lo, hi;
        loadPackedBox(packed, &a, &b);
        t.turn(a, b, &lo, &hi);
        return (_mm_movemask_ps(_mm_and_ps(_mm_cmpgt_ps(greatest, lo), _mm_cmpgt_ps(hi, least))) & 7) == 7;
    }
};

/* the number at +0x1C8 of a thing has to reach all four of these */
static const Addr kLeastWorth = 0x009060E0 + 304;

/* one more for the list {things, count, -, room} */
void append(ppu_context* c, Addr list, Addr thing)
{
    if (UNLIKELY(g_rehearsal != 0)) { g_rehearsal->note(list, thing); return; }
    const uint32_t more = load32(list + 4) + 1;
    if (UNLIKELY((int32_t)load32(list + 12) < (int32_t)more)) {
        c->gpr[3] = list;
        c->gpr[4] = (uint64_t)(int64_t)(int32_t)more;
        callFunction(c, func_00497250, 0x00253920);
    }
    const uint32_t count = load32(list + 4);
    const Addr things = load32(list);
    store32(list + 4, count + 1);
    store32(things + count * 4, thing);
}

}   /* namespace */

/* 00253028 all things whose boxes a box meets, added to a list (scenes, box: least and greatest corner, list) */
static const bool s_moreThings = spoons_word("lists") != 0;     /* (the library has no locals that are set up on first use) */

bool scene_find_things(ppu_context* c)
{
    const Addr scenes = argInt(c, 3), box = argInt(c, 4), list = argInt(c, 5);
    if (UNLIKELY(load8(scenes + 8) != 0)) {                      /* something was moved: the trees are made anew */
        Suspended rehearsal;
        callFunction(c, func_002524D0, 0x00253084);
    }
    const Query query = {loadVec(box), loadVec(box + 16)};
    Rest rest[kDeep];
    const bool grows = s_moreThings && !g_checking;
    Rest* more = nullptr;
    int deeper = 0;
    for (Addr scene = load32(scenes); scene; scene = load32(scene + 0x98)) {
        const Addr tree = load32(scene + 0x70);
        if (!tree) continue;
        int deep = 0;
        Mat4 matrix = identity();
        BoxTurn turn(matrix);
        Addr at = 0, end = 0;
        const auto later = [&](const Mat4& m, Addr stream, uint32_t bytes) {
            if (LIKELY(deep < kDeep)) rest[deep++] = Rest{m, stream, bytes};
            else if (grows && deeper < kDeeper && (more || (more = (Rest*)malloc(sizeof(Rest) * kDeeper)))) more[deeper++] = Rest{m, stream, bytes};
        };
        if (load32(tree + 0x20)) later(matrix, load32(tree + 0x24), load16(tree + 0x22));
        for (;;) {
            if (at >= end) {
                if (!deep) break;
                const Rest& next = UNLIKELY(deeper) ? more[--deeper] : rest[--deep];
                at = next.at;
                end = at + next.bytes;
                matrix = next.matrix;
                turn = BoxTurn(matrix);
            }
            uint32_t bytes;
            switch (load8(at)) {
            case 0: at += load16(at + 2); break;
            case 1:                                              /* only if this box is met: else over what it holds */
                bytes = load16(at + 2);
                at += 12;
                if (!query.meets(turn, at - 8)) at += bytes;
                break;
            case 2:                                              /* a stream behind a box */
                bytes = load16(at + 2);
                if (query.meets(turn, at + 4) && bytes) later(matrix, load32(at + 12), bytes);
                at += 16;
                break;
            case 3: at += 12; break;
            case 4:
                if ((bytes = load16(at + 8)) != 0) later(matrix, load32(at + 12), bytes);
                at += 16;
                break;
            case 5: case 6:
                if ((bytes = load16(at + 8)) != 0) later(matrix, load32(at + 12), bytes);
                at += 24;
                break;
            case 9: {                                            /* a thing */
                const Addr thing = load32(at + 4);
                if (_mm_movemask_ps(_mm_cmpge_ps(lane<2>(loadVec(thing + 0x1C0)), loadVec(kLeastWorth))) == 15 && shown(thing)) append(c, list, thing);
                at += 8;
                break;
            }
            case 10:
                if ((bytes = load16(at + 2)) != 0) later(matrix, load32(at + 4), bytes);
                at += 24;
                break;
            case 11:                                             /* a stream with a matrix of its own */
                if ((bytes = load32(at + 8)) != 0) {
                    const Mat4 own = Mat4{w0(loadPoint(at + 24)), w0(loadPoint(at + 36)), w0(loadPoint(at + 48)), w1(loadPoint(at + 60))};
                    const Mat4 m = compose(matrix, own);
                    later(Mat4{flushed(m.x), flushed(m.y), flushed(m.z), flushed(m.pos)}, load32(at + 4), bytes & 0xFFFF);
                }
                at += 72;
                break;
            case 12:
                if ((bytes = load16(at + 2)) != 0) later(matrix, load32(at + 4), bytes);
                at += 20;
                break;
            case 13: case 14:
                if ((bytes = load16(at + 2)) != 0) later(matrix, load32(at + 4), bytes);
                at += 28;
                break;
            default: at = end; break;                            /* there are no others */
            }
        }
    }
    free(more);
    return true;
}

}   /* namespace game */
