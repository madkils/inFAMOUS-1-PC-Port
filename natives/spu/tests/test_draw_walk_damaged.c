/* The scene walk with damaged input (../draw_walk.h): trees with bad words, nodes that lead back to themselves. It must end, and touch
 * nothing outside the game's memory. No game. Flags as in test_draw_walk.c;   t.exe [rounds]
 *   and once more with -fsanitize=bounds -fsanitize-trap=all */
#include <stdint.h>
#include "damaged.h"
#define main static whole_trees
#include "test_draw_walk.c"
#undef main

static uint32_t s_written;
static void drop(walk* w) { s_written += w->count; w->count = 0; memset(w->per_key, 0, sizeof w->per_key); }
/* as the job has it: nothing for a node that cannot be read */
static void one_or_none(walk* w, slot* s, uint32_t ea, uint32_t size) { (void)w; s->p = size && ea >= 0x10000 && (uint64_t)ea + size <= MEMORY ? s_mem + ea : NULL; }

int main(int argc, char** argv)
{
    const uint32_t rounds = argc > 1 ? (uint32_t)atoi(argv[1]) : 1000, first_round = argc > 2 ? (uint32_t)atoi(argv[2]) : 0;
    uint32_t longest = 0, refused = 0;
    s_mem = d_memory();
    memset(g_vm_page_bitmap, 0xFF, MEMORY >> 19);
    _mm_setcsr(_mm_getcsr() | SPU_MXCSR_RZFZ);
    for (d_round = first_round; d_round < first_round + rounds; d_round++) {
        s_seed = d_round * 7919u + 1u; s_end = FIRST; s_item = 0; s_flat = 0;
        const made first = list_of(1 + (int)rnd(120), 3);
        const uint32_t par = s_end + 16, planes = par + P_FIRST_PLANE, n = 4 + rnd(8);
        memset(s_mem + par, 0, P_FIRST_PLANE + PLANE_SIZE * 16);
        for (uint32_t i = 0; i < n; i++) {
            for (int k = 0; k < 3; k++) wf(s_mem + planes + 32 * i + 4 * k, rndf(-1, 1));
            wf(s_mem + planes + 32 * i + 12, rndf(-9000, 1000));
            w32(s_mem + planes + 32 * i + 16, i > 3 && !rnd(3) ? 1 + rnd(3) : 0);
            w32(s_mem + planes + 32 * i + 20, i + 1 < n ? 1 + (i > 3 && !rnd(3)) : 0);
        }
        w32(s_mem + par + P_PLANES, n); w32(s_mem + par + P_FLAGS, 1 + rnd(16)); w16(s_mem + par + P_STRIDE, 32);
        for (int i = 0; i < LEVELS; i++) wf(s_mem + par + P_DISTANCE + 4 * i, 4000.0f * (float)(1 << i));
        wf(s_mem + par + P_Z_SCALE, 0.7f);

        d_seed = d_round * 104729u + 13u;
        for (uint32_t k = 1 + d_rnd(30); k--;) d_damage(FIRST, s_end - FIRST);
        if (d_rnd(2)) d_damage(par, P_FIRST_PLANE);
        if (d_rnd(2)) d_damage(planes, PLANE_SIZE * n);
        for (uint32_t k = d_rnd(4); k--;) {             /* a node somewhere names one of the lists above it */
            uint32_t a = FIRST + (d_rnd(s_end - FIRST) & ~3u);
            for (uint32_t t = 0; t < 4000 && a + 72 < s_end; t++, a += 4)
                if (s_mem[a] == 11 && s_mem[a + 1] == 0) { d_set(a + 4, d_rnd(2) ? first.ea : a & ~15u); d_set(a + 8, d_rnd(2) ? first.size : 72); break; }
        }

        for (int how = 0; how < WAYS; how++) {
            walk w;
            w.room = walk_room_get();
            w.user = NULL; w.mem = how & WAY_MEMORY ? s_mem : NULL; w.at_once = (how & WAY_AT_ONCE) != 0; w.gaps = (how & WAY_MEMORY) != 0; w.kept = 0; w.first = 0; w.fetch = one_or_none; w.arrive = arrive; w.write = drop;
            slot s[2];
            s_written = 0;
            if (!walk_begin(&w, s_mem + par, s_mem + planes, 0)) { refused++; continue; }
            walk_all(&w, s, s_mem + first.ea, first.size);
            if (s_written > longest) longest = s_written;
        }
    }
    printf("[ok] %u damaged trees, %u walks refused; at most %u items; %u pages touched for the first time\n", rounds, refused, longest, d_pages);
    return 0;
}
