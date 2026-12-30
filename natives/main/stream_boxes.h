/* The boxes in a scene's streams of commands (scene_boxes.cpp, occluders.cpp). */
#pragma once
#include "math3d.h"

namespace game {

/* 00389A30 a box in 8 bytes: {shift, middle x, y, z (signed), shift, half its size x, y, z}; the fourth lanes repeat z */
PC_INLINE void loadPackedBox(Addr a, Vec* least, Vec* greatest)
{
    uint64_t raw;
    memcpy(&raw, vm_base + a, 8);
    const __m128i v = _mm_cvtsi64_si128((long long)raw), none = _mm_setzero_si128();
    const __m128i middle = _mm_srai_epi32(_mm_shuffle_epi8(v, _mm_setr_epi8(-1, -1, -1, 1, -1, -1, -1, 2, -1, -1, -1, 3, -1, -1, -1, 3)), 24);
    const __m128i half = _mm_unpacklo_epi16(_mm_shuffle_epi8(v, _mm_setr_epi8(5, -1, 6, -1, 7, -1, 7, -1, -1, -1, -1, -1, -1, -1, -1, -1)), none);
    const Vec m = _mm_cvtepi32_ps(_mm_sll_epi32(middle, _mm_cvtsi32_si128((int)(raw & 63))));
    const Vec h = _mm_cvtepi32_ps(_mm_sll_epi32(half, _mm_cvtsi32_si128((int)(raw >> 32 & 63))));
    *least = sub(m, h);
    *greatest = add(m, h);
}

}   /* namespace game */
