/* The space a view sees, as a tree of planes (occluders.cpp builds it, characters.cpp asks it, too): is some of a box in it?
 * The space: +4 its first plane. A plane: +0 it, +0x10 what comes next behind it (0 = nothing is seen there), +0x14 before it
 * (0 = all is seen there). */
#pragma once
#include "math3d.h"

namespace game {

enum { kMostOpen = 64 };                                         /* places still to look into */

/* 00337030 is some of a box seen? -1 = not for this code */
PC_INLINE int boxSeen(Addr space, Vec least, Vec greatest)
{
    Addr open[kMostOpen];
    int n = 0;
    Addr at = load32(space + 4);
    if (!at || !finite(w0(least)) || !finite(w0(greatest))) return -1;
    for (;;) {
        const Vec plane = loadVec(at), a = mul(plane, least), b = mul(plane, greatest);
        const Vec lo = _mm_min_ps(a, b), hi = _mm_max_ps(a, b), xy = _mm_unpacklo_ps(lo, hi);
        /* the nearest and the farthest corner: (x + y) + z, less the plane's distance */
        const Vec d = sub(add(add(xy, _mm_movehl_ps(xy, xy)), _mm_unpackhi_ps(lo, hi)), lane<3>(plane));
        const uint32_t behindIt = (uint32_t)_mm_movemask_ps(_mm_cmplt_ps(d, zero()));
        if (!(first(d) > 0.0f)) {
            const Addr behind = load32(at + 0x10);
            if (behindIt & 2) {                                  /* all of it */
                if (behind) { at = behind; continue; }
                if (!n) return 0;
                at = open[--n];
                continue;
            }
            if (behind) {
                if (n == kMostOpen) return -1;
                open[n++] = behind;
            }
        }
        at = load32(at + 0x14);
        if (!at) return 1;
    }
}

}   /* namespace game */
