/* The first game's built-in controls (inf1_controls.h): every PS3 control has an input, none has two owners, the menu's list has a row
 * for each, and a saved file reads back as the same map.
 *
 *   cc -std=gnu17 -Wall -Wextra libs/input/tests/test_inf1_controls.c -o /tmp/test_inf1_controls && /tmp/test_inf1_controls
 */
#undef PS3_TITLE_INF2
#define PS3_TITLE_INF2 0
#pragma GCC diagnostic ignored "-Wunused-function"   /* the headers' other helpers */
#include "../pad_remap.h"

static int fails;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

int main(void)
{
    PadInputMap m;
    pim_defaults(&m);
    CHECK(PRM_N_ROWS == PIM_N_CONTROLS - 1 && prm_rows[PRM_N_ROWS].ctl == PIM_VIEW);
    for (int c = 0; c < PIM_N_CONTROLS; c++) {
        const int keys = !!(m.key[c][0] | m.key[c][1] | m.key[c][2] | m.key[c][3]);
        CHECK(keys == (c != PIM_VIEW));                  /* all of it without a mouse button or a controller */
        CHECK(prm_row_of(c)->ctl == c && prm_row_of(c)->does[0]);
        int order[2] = { -1, -1 }, shown[2];
        CHECK(prm_key_slots(&m, c, order, shown) == 0);  /* the menu shows two keys of each: none has more */
        if (c < PIM_LS_UP) CHECK(m.pad[c]);
    }
    for (unsigned vk = 0; vk < 128; vk++) {
        int n = 0;
        for (int c = 0; c < PIM_N_CONTROLS; c++) n += (int)(m.key[c][vk >> 5] >> (vk & 31) & 1u);
        CHECK(n <= 1);
    }
    uint32_t seen = 0;
    for (int c = 0; c < PIM_N_CONTROLS; c++) { CHECK(!(seen & m.mouse[c])); seen |= m.mouse[c]; }
    CHECK(seen == 31u);                                  /* the five buttons, not the wheel */

    char* text = pim_render(&m, "");
    CHECK(text != NULL);
    PadInputMap back;
    pim_defaults(&back);
    CHECK(text && pim_parse(&back, text, stderr, "saved") == 0 && prm_bindings_equal(&m, &back));
    CHECK(!pim_migrate_layout(&back));
    free(text);
    m.key[PIM_CROSS][0] = 0xFFFFu;
    prm_reset(&m);
    CHECK(prm_bindings_equal(&m, &back));
    if (fails) return 1;
    printf("inf1 controls: all passed\n");
    return 0;
}
