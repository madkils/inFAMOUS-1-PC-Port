/* The first game's page of prompts (inf1_button_atlas.inc) and its separate button pictures (inf1_button_images.inc): what is not the page is left alone, and what is drawn stays inside the
 * buttons' places. PS3_BUTTON_PAGE names a file with the page's stored blocks from the player's own copy (131,072 bytes): then
 * it is recognised, replaced for a keyboard and an Xbox pad, and the original stays for a PlayStation one. PS3_BUTTON_IMAGES: the same for
 * the separate pictures (the blocks of each level 0, one behind the other in the order of kInf1Images, 9,728 bytes).
 *
 *   cc -std=gnu17 -Wall -Wextra -DPS3_TITLE_INF2=0 -I include -I libs/video -o /tmp/t \
 *      libs/video/tests/test_inf1_button_atlas.c libs/video/rsx_button_icons.c -lm && /tmp/t
 */
#include "rsx_button_icons.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
enum { BLOCKS = 512 / 4 * (256 / 4) * 16, BYTES = 512 * 256 * 4 };

int main(void)
{
    uint8_t* blocks = (uint8_t*)calloc(1, BLOCKS), * px = (uint8_t*)malloc(BYTES);
    uint32_t w = 0, h = 0;
    if (!blocks || !px) return 2;
    CHECK(rsx_button_icons_image(0x88, 512, 256, blocks, BLOCKS) == 0);
    rsx_button_icons_image_size(PS3_BTNIMG_PAGE, &w, &h);
    CHECK(w == 512 && h == 256);

    for (int mode = PS3_ICONS_XBOX; mode <= PS3_ICONS_KEYBOARD; mode++) {
        memset(px, 0x55, BYTES);
        rsx_button_icons_draw(px, 2048, mode, NULL, 1);
        int title = 0, face = 0;                         /* upright: the title at the top stays, the Cross' place changed */
        for (int y = 0; y < 100; y++) for (int x = 0; x < 407; x++) title += px[(y * 512 + x) * 4 + 3] != 0x55;
        for (int y = 166; y < 210; y++) for (int x = 224; x < 268; x++) face += px[(y * 512 + x) * 4 + 3] == 255;
        CHECK(title == 0 && face > 1000);
    }

    const char* own = getenv("PS3_BUTTON_PAGE");
    FILE* f = own && *own ? fopen(own, "rb") : NULL;
    if (f) {
        CHECK(fread(blocks, 1, BLOCKS, f) == BLOCKS);
        fclose(f);
        CHECK(rsx_button_icons_image(0x88, 512, 256, blocks, BLOCKS) == PS3_BTNIMG_PAGE);
        CHECK(rsx_button_icons_image(0x88, 512, 256, blocks, BLOCKS - 1) == 0);
        CHECK(rsx_button_icons_image(0x86, 512, 256, blocks, BLOCKS) == 0);
        for (int mode = PS3_ICONS_PLAYSTATION; mode <= PS3_ICONS_KEYBOARD; mode++) {
            ps3_button_icons_set_mode(mode);
            rsx_button_icons_frame();
            CHECK(rsx_button_icons_image_draw(PS3_BTNIMG_PAGE, px) == (mode != PS3_ICONS_PLAYSTATION));
        }
    }

    /* each separate picture is drawn for both, stays inside its buffer, clear at the edge and full in the middle */
    const char* const pics = getenv("PS3_BUTTON_IMAGES");
    FILE* p = pics && *pics ? fopen(pics, "rb") : NULL;
    memset(blocks, 0, 1024);
    CHECK(rsx_button_icons_image(0x88, 32, 32, blocks, 1024) == 0 && rsx_button_icons_image(0x88, 32, 16, blocks, 512) == 0);
    for (int i = PS3_BTNIMG_INF1; i <= PS3_BTNIMG_INF1_LAST; i++) {
        rsx_button_icons_image_size(i, &w, &h);
        CHECK(w == 128 && h == (i <= PS3_BTNIMG_INF1 + 7 ? 128u : 64u));
        if (p) {
            CHECK(fread(blocks, 1, w * h / 16, p) == w * h / 16);
            CHECK(rsx_button_icons_image(0x88, w / 4, h / 4, blocks, w * h / 16) == i);
            CHECK(rsx_button_icons_image(0x88, w / 4, h / 4, blocks, w * h / 16 - 1) == 0);
            CHECK(rsx_button_icons_image(0x86, w / 4, h / 4, blocks, w * h / 16) == 0);
        }
        for (int mode = PS3_ICONS_PLAYSTATION; mode <= PS3_ICONS_KEYBOARD; mode++) {
            memset(px, 0x55, BYTES);
            ps3_button_icons_set_mode(mode);
            rsx_button_icons_frame();
            CHECK(rsx_button_icons_image_draw(i, px) == (mode != PS3_ICONS_PLAYSTATION));
            uint32_t over = 0, edge = 0, full = 0;
            for (uint32_t k = w * h * 4; k < BYTES; k++) over += px[k] != 0x55;
            for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++) {
                const uint8_t a = px[(y * w + x) * 4 + 3];
                if (!x || !y || x == w - 1 || y == h - 1) edge += a != 0;
                full += a == 255;
            }
            CHECK(over == 0 && edge == 0 && (mode == PS3_ICONS_PLAYSTATION ? full == 0 : full > w * h / 8));
        }
    }
    if (p) fclose(p);
    if (fails) return 1;
    printf("inf1 button page: all passed%s\n", f ? "" : " (without the page itself)");
    return 0;
}
