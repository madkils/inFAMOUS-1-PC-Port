/* Pieces of the HUD on a screen that is not 16:9.
 *
 * The game lays its HUD out for 1280 x 720, from the middle: x -640 .. 640 to the right, y -360 .. 360 up. The engine keeps that 16:9 in
 * the middle of a wider (or taller) picture. It sees where every draw is, but not what it is a part of. That is told here, with a mark in
 * the commands before a part whose word is another one than the last (ps3emu/title_hud.h):
 *
 *   - the small map's picture and the icons on it: which way they go. The icons come as copies of one mesh, their places in a list, so
 *     only the game knows where they are: at the map's own matrix. The large map lies in the middle and stays;
 *   - of everything else, that it may go, how far, and a number for its piece: the engine finds out from the boxes what lives at a side
 *     (health, energy, name, the map's frame) and moves all of that together (rsx_draw_engine.c, ens_side);
 *   - which parts stand still: when one of them crosses the edge of the 16:9 (blood, dirt in a menu's corner), it belongs to the
 *     screen's edge. What slides in from beyond the edge does not;
 *   - pictures and texts, which are never made wider.
 *
 * What the game puts over something in the world (0x31DE98) is not moved.
 *
 * port/wide_view.cpp says whether and how far, in two words of memory between the program's segments. Nothing of this runs at 16:9. */
#pragma once

#ifndef HUD_PLACES_OWN_MEMORY               /* (tests/test_hud_places.cpp brings its own) */
#include "game_memory.h"
#endif
#include "ps3emu/title_hud.h"

namespace game {
namespace hud {

/* 0 = 16:9, 1 = wider, 2 = taller, +0x100: a log is wanted; the word behind it: how much of the free side the pieces go, 0 .. 32767 */
static const Addr kWish = 0x0071FFE0;
static const Addr kMarkers = 0x0071FF80;    /* sixteen words: pieces that the game puts where something in the world is */
static const Addr kMapNow = 0x00922FA0 + 0x17E4;                                /* the map that shows (map_icons.cpp) */
enum : uint32_t { WIDER = 1, TALLER = 2 };
enum : uint32_t { kTextGroup = 24, kMapGroup = 26, kGroup = 27 };               /* the groups of materials that are drawn last, on the screen */
enum : uint32_t { kMapPart = 0x00347A50, kMapFrame = 0x003481B0, kText = 0x00323460 };              /* how icons, the map's picture and texts are drawn */
enum : uint32_t { NONE = 0, LOW = 1, HIGH = 2 };                                /* left or below; right or above */

PC_INLINE bool onScreen(uint32_t group, uint32_t code) { return group == kGroup || group == kMapGroup || (group == kTextGroup && code == kText); }

struct Spot { float x, y; };
PC_INLINE bool gamePointer(Addr a) { return a >= 0x00720000u && a < 0xC0000000u && !(a & 3); }

/* a third of the screen at each end is a side */
PC_INLINE uint32_t sideOf(float v, float edge) { return v < -edge ? LOW : v > edge ? HIGH : NONE; }
PC_INLINE uint32_t side(Spot s, bool taller) { return taller ? sideOf(s.y, 120.0f) : sideOf(s.x, 213.0f); }

/* where the icons of the map that shows are drawn around: one of the map's matrices, the same that 0x34CD78 takes for them */
inline Spot iconsAt()
{
    const Addr map = load32(kMapNow), all = gamePointer(map) ? load32(map + 0xF8) : 0, at = all + ((load32(map + 0x2D8) + 1) << 6) + 48;
    return gamePointer(all) && gamePointer(at) ? Spot{loadFloat(at), loadFloat(at + 4)} : Spot{0.0f, 0.0f};
}

/* by a node's table of methods: one of the fifteen classes of HUD pieces (0x28 .. 0x36)? */
inline bool isPiece(Addr node)
{
    switch (load32(node)) {
    case 0x0072F3E0: case 0x0072F558: case 0x0072F6D0: case 0x007308C0: case 0x00730A20: case 0x0072F9C0: case 0x007287F8: case 0x00724118:
    case 0x0072ECB0: case 0x0072F848: case 0x0072F268: case 0x0072F108: case 0x0072EF90: case 0x0072BC00: case 0x007290D8: return true;
    default: return false;
    }
}

/* does it stand on something in the world, or hang on a piece that does? */
inline bool marker(Addr node)
{
    for (int i = 0; i < 16 && gamePointer(node); i++, node = load32(node + 0x1C))
        for (Addr m = kMarkers; m < kMarkers + 64; m += 4)
            if (load32(m) == node) return true;
    return false;
}

class Places {
    enum : uint32_t { kParts = 512 };
    struct Part { Addr node, mesh; Spot at; };                                  /* where a part was when it was drawn last */
    Part parts[kParts] = {};
    Addr asked = 0;                         /* the node asked about last, and what was found: its parts mostly come one after the other */
    uint32_t number = 0;
    bool stays = false;

    static uint32_t spread(Addr a) { return a >> 4 ^ a >> 12; }

    /* is it where it was? (its owner's place and its own; not where that is on the screen) */
    bool still(Addr part, Addr node)
    {
        const Addr mesh = load32(part + 0xC), pose = load32(part + 0x14);
        const Addr own = gamePointer(pose) ? load32(pose + 8) : 0, owner = own ? load32(pose + 0xC) : 0;
        if (!gamePointer(own) || !gamePointer(owner)) return false;
        const Spot now = {loadFloat(owner + 48) + loadFloat(own + 12), loadFloat(owner + 52) + loadFloat(own + 28)};
        Part& p = parts[(spread(node) ^ spread(mesh) * 5) % kParts];
        const bool same = p.node == node && p.mesh == mesh && __builtin_fabsf(now.x - p.at.x) < 1.0f && __builtin_fabsf(now.y - p.at.y) < 1.0f;
        p = {node, mesh, now};
        return same;
    }

public:
    uint32_t last = 0;                      /* the word written last */

    /* the word for a part (its record; how it is drawn) */
    uint32_t word(Addr part, uint32_t code, uint32_t wish, int32_t reach)
    {
        const bool taller = (wish & 0xFF) == TALLER;
        const uint32_t w = THUD_TOLD | (code == kMapPart || code == kMapFrame || code == kText ? THUD_WHOLE : 0u);
        const auto towards = [&](uint32_t s) { return s ? w | ((uint32_t)(s == HIGH ? reach : -reach) & 0xFFFFu) : w; };
        if (code == kMapPart) return towards(side(iconsAt(), taller));
        const Addr shown = load32(part + 4), node = gamePointer(shown) ? load32(shown + 4) : 0;
        if (!gamePointer(node)) return w;
        if (code == kMapFrame) return towards(side(Spot{loadFloat(node + 0xE0), loadFloat(node + 0xE4)}, taller));

        if (node != asked) {
            asked = node;
            stays = marker(node);
            const Addr parent = isPiece(node) ? 0 : load32(node + 0x1C);        /* a text goes with the piece it hangs on */
            number = spread(gamePointer(parent) && isPiece(parent) ? parent : node) & THUD_ID_MASK;
        }
        if (stays) return w;
        return w | (reach > 0 ? THUD_ASK | number << THUD_ID_SHIFT | (uint32_t)reach : 0u) | (code != kText && still(part, node) ? THUD_EDGE : 0u);
    }
    void begin() { asked = 0; }             /* a group of parts: what was found may be another by now */
};

inline Places g_places;                     /* (the game's main thread draws) */

}   /* namespace hud */
}   /* namespace game */
