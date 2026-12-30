/* The boxes of the scene's own lists, kept between pictures: the table and who may add to it (kept_boxes.h says what for).
 *
 *   PS3_PC_WALK_KEPT=1   on. Not set: off, every walk reads the lists and the nodes (draw_walk.h). */
#include <stdlib.h>
#include "kept_boxes.h"

uint32_t   g_kept_on;
uint32_t   g_kept_key[KEPT_MAX];
kept_boxes g_kept[KEPT_MAX];
static uint32_t s_adding;

__attribute__((constructor)) uint32_t kept_boxes_begin(void)
{
    const char* const e = getenv("PS3_PC_WALK_KEPT");
    return g_kept_on = e && e[0] && !(e[0] == '0' && !e[1]);
}

/* A key is never taken away: the game gives a chunk back to its pool and takes it again, and tells of it then. */
void kept_boxes_anew(uint32_t chunk)
{
    if (!g_kept_on || !chunk) return;
    kept_boxes* r = kept_find(chunk);
    if (!r) {
        while (__atomic_exchange_n(&s_adding, 1u, __ATOMIC_ACQUIRE)) __builtin_ia32_pause();
        r = kept_find(chunk);                           /* (somebody else was faster) */
        for (uint32_t i = kept_place(chunk), k = 0; !r && k < KEPT_NEAR; k++, i = (i + 1u) & (KEPT_MAX - 1u))
            if (!g_kept_key[i]) {
                r = &g_kept[i];
                __atomic_store_n(&r->anew, 1u, __ATOMIC_RELEASE);
                __atomic_store_n(&g_kept_key[i], chunk, __ATOMIC_RELEASE);
            }
        __atomic_store_n(&s_adding, 0u, __ATOMIC_RELEASE);
        if (!r) return;                                 /* no room near its place: it is walked as before */
    }
    __atomic_store_n(&r->anew, 1u, __ATOMIC_RELEASE);
}
