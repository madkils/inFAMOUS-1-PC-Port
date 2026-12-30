/* The draw list job with damaged input (../draw_lists.c): it must end, and touch nothing outside the game's memory. No game.
 *   F and differ.inc as in test_draw_list.c;   clang $F natives/spu/tests/test_draw_damaged.c -o t.exe && t.exe [rounds]
 *   and once more with -fsanitize=bounds,integer-divide-by-zero -fsanitize-trap=all */
#include <stdint.h>
#include "damaged.h"
#define main static whole_worlds
#include "test_draw_list.c"
#undef main
uint64_t draw_moved[MOVED_LINES][8], draw_picture[4];

int main(int argc, char** argv)
{
    static const struct { uint32_t at, size; } part[] = {
        { A_VIEW, 768 }, { A_CLASS, 640 }, { A_CLASS, 640 }, { A_CLASS, 640 }, { A_SHARE, 16 }, { A_SHEET, 9216 }, { A_USES, 256 }, { A_LIST, 48 },
        { A_PARAMS, 32 }, { A_COUNTER, 4 }, { A_REC_COUNTER, 4 }, { A_FP_COUNTER, 4 }, { A_DIR_END, 4 }, { A_DIR, 2048 }, { A_ITEMS, 4096 },
        { A_OBJECT, 4096 }, { A_INSTANCE, 4096 }, { A_GEOM, 3840 }, { A_PLACED, 4096 }, { A_LOCAL, 4096 }, { A_MATERIAL, 6144 },
    };
    const uint32_t rounds = argc > 1 ? (uint32_t)atoi(argv[1]) : 3000, first = argc > 2 ? (uint32_t)atoi(argv[2]) : 0;
    uint8_t* const mem = d_memory();
    uint32_t taken = 0;
    g_spu_coh_bitmap = VirtualAlloc(NULL, 1 << 26, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    memset(g_vm_page_bitmap, 0xFF, MEM >> 19);
    for (d_round = first; d_round < first + rounds; d_round++) {
        make_world(mem, d_round + 1);
        d_seed = d_round * 7919u + 13u;
        for (uint32_t n = 1 + d_rnd(6); n--;) { const uint32_t p = d_rnd(sizeof part / sizeof part[0]); d_damage(part[p].at, part[p].size); }
        s_kept_n = s_kept_bytes = s_sent = 0;
        if (pc_way(mem, (int)(d_round / 3 % 3))) taken++;
        else if (s_sent) { printf("[FAIL] round %u: handed back after it had sent something\n", d_round); return 1; }
    }
    printf("[ok] %u damaged worlds: %u drawn, %u handed back; %u pages touched for the first time\n", rounds, taken, rounds - taken, d_pages);
    return 0;
}
