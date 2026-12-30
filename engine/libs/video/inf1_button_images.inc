/*
 * inf1_button_images.inc -- the first inFAMOUS' button pictures that are not on its page of prompts, a part of rsx_button_icons.c (only in a
 * build for that game).
 *
 * Eleven textures of core.xpp, the same in every language: what is shown beside a thing or a person that can be used (the four round buttons,
 * each as a plate and as the bare symbol) and L1, R1 and L2 on low plates. DXT5, stored upside down, known by all blocks of level 0.
 */

/* They are drawn in units of half a texel (so a plate is about as large as on the page and is drawn the same way) and
 * INF1_ZOOM pixels to the unit: four times the original's size. */
#define INF1_ZOOM 2
typedef struct { unsigned char w, h; IconBox box; uint32_t fnv; const char* name; } Inf1Image;
#define ROUND(ctl) { 6, 6, 57, 57, ctl, K_FACE }
#define LOW(ctl)   { 10, 6, 53, 25, ctl, K_SHOULDER }     /* (a mouse takes 5 more above and below, and one for the edge: 0 to 31) */
static const Inf1Image kInf1Images[PS3_BTNIMG_INF1_LAST - PS3_BTNIMG_INF1 + 1] = {
    { 32, 32, ROUND(PIM_CROSS),    0xc469f320u, "Cross" },
    { 32, 32, ROUND(PIM_CIRCLE),   0x91e6365fu, "Circle" },
    { 32, 32, ROUND(PIM_SQUARE),   0x57c37eeau, "Square" },
    { 32, 32, ROUND(PIM_TRIANGLE), 0xe63e1afcu, "Triangle" },
    { 32, 32, ROUND(PIM_CROSS),    0x7ab1192bu, "Cross, bare" },
    { 32, 32, ROUND(PIM_CIRCLE),   0x0db44d7fu, "Circle, bare" },
    { 32, 32, ROUND(PIM_SQUARE),   0xf854f1c2u, "Square, bare" },
    { 32, 32, ROUND(PIM_TRIANGLE), 0x8b6b5b3au, "Triangle, bare" },
    { 32, 16, LOW(PIM_L1),         0xdcf9b61cu, "L1" },
    { 32, 16, LOW(PIM_R1),         0x85182224u, "R1" },
    { 32, 16, LOW(PIM_L2),         0x2e6178eau, "L2" },
};
#undef ROUND
#undef LOW

static int inf1_image_is(uint32_t w, uint32_t h, const uint8_t* blocks, uint32_t bytes)
{
    static uint32_t logged;
    if (w != 32u || (h != 32u && h != 16u) || bytes < w * h) return 0;
    uint32_t f = 2166136261u;
    for (uint32_t i = 0; i < w * h; i++) { f ^= blocks[i]; f *= 16777619u; }
    for (int i = 0; i <= PS3_BTNIMG_INF1_LAST - PS3_BTNIMG_INF1; i++) {
        if (kInf1Images[i].fnv != f || kInf1Images[i].h != h) continue;
        if (!(logged & (1u << i))) fprintf(stderr, "[button icons] button picture found: %s\n", kInf1Images[i].name);
        logged |= 1u << i;
        return PS3_BTNIMG_INF1 + i;
    }
    return 0;
}

static int inf1_image_draw(int image, uint8_t* rgba, int mode, const PadInputMap* m, int mouse_camera)
{
    const Inf1Image* const im = &kInf1Images[image - PS3_BTNIMG_INF1];
    const uint32_t w = im->w * 2u * INF1_ZOOM, h = im->h * 2u * INF1_ZOOM, row = w * 4u;
    uint8_t line[32 * 2 * INF1_ZOOM * 4];
    for (uint32_t i = 0; i < w * h; i++) {                 /* clear, in the plate's colour: no fringe where it is filtered */
        for (int k = 0; k < 3; k++) rgba[i * 4u + (uint32_t)k] = (uint8_t)(kPlate[k] * 240.0f + 0.5f);
        rgba[i * 4u + 3u] = 0;
    }
    s_zoom = INF1_ZOOM;
    const int drawn = mode == PS3_ICONS_XBOX ? draw_xbox_box(rgba, row, &im->box, m) :
                      mode == PS3_ICONS_KEYBOARD ? draw_keyboard_box(rgba, row, &im->box, m, mouse_camera) : 0;
    s_zoom = 1;
    for (uint32_t y = 0; y < h / 2u; y++) {
        uint8_t* const a = rgba + y * row, * const b = rgba + (h - 1u - y) * row;
        memcpy(line, a, row); memcpy(a, b, row); memcpy(b, line, row);
    }
    return drawn;                                          /* 0: nothing is bound to it, the original stays */
}
