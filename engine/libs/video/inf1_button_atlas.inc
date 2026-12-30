/*
 * inf1_button_atlas.inc -- the first inFAMOUS' button prompts, a part of rsx_button_icons.c (only in a build for that game).
 *
 * Its prompts are letters of a font too (U+F080..F08D, F090..F094 in its texts), but the page of that font is another one: 512x256 DXT5,
 * one level, stored upside down, the same in each of the twelve language packages (lang_*.xpp; the letters' table there gives each one's
 * place, counted from the lower edge). Its buttons are pictures in colour: dark plates with a light rim and white names, the D-pad's
 * pressed arm yellow. So what is drawn over them is of that kind (render(), DARK) and not the second game's white shape with a hole.
 * U+F095, the large title at the top, stays.
 *
 * The page is compressed, so it goes the way of the "separate button pictures": known by its stored blocks, replaced by an RGBA8 picture.
 * The original is kept unpacked (512 KB) and every redraw starts from it, so whatever no input is bound to keeps its own picture.
 */

static const IconBox kInf1Boxes[] = {                    /* upright, inclusive; what the original's picture covers */
    { 224, 166, 267, 209, PIM_CROSS,    K_FACE },        /* U+F083 */
    {  65, 166, 108, 209, PIM_CIRCLE,   K_FACE },        /* U+F080 */
    { 118, 166, 161, 209, PIM_SQUARE,   K_FACE },        /* U+F081 */
    { 171, 166, 214, 209, PIM_TRIANGLE, K_FACE },        /* U+F082 */
    { 412,   8, 463,  42, PIM_L1,       K_SHOULDER },    /* U+F084 */
    {   4, 117,  55, 151, PIM_L2,       K_SHOULDER },    /* U+F085 */
    {  65, 117, 116, 151, PIM_R1,       K_SHOULDER },    /* U+F086 */
    { 126, 117, 177, 151, PIM_R2,       K_SHOULDER },    /* U+F087 */
    { 185, 114, 241, 159, PIM_START,    K_STARTSEL },    /* U+F088 */
    { 246, 114, 302, 159, PIM_SELECT,   K_STARTSEL },    /* U+F089 */
    { 307, 110, 360, 159, PIM_LS_UP,    K_STICK },       /* U+F08A */
    { 367, 110, 424, 159, PIM_L3,       K_STICK_CLICK }, /* U+F08B */
    { 431,  54, 485, 103, PIM_RS_UP,    K_STICK },       /* U+F08C */
    {   1, 163,  58, 212, PIM_R3,       K_STICK_CLICK }, /* U+F08D */
    { 277, 165, 321, 209, -1,           K_DPAD_ALL },    /* U+F090; the D-pads a little larger than the original's, for a key's name */
    { 330, 165, 374, 209, PIM_RIGHT,    K_DPAD_DIR },    /* U+F091 */
    { 383, 165, 427, 209, PIM_UP,       K_DPAD_DIR },    /* U+F092 */
    { 436, 109, 480, 153, PIM_LEFT,     K_DPAD_DIR },    /* U+F093 */
    { 436, 162, 480, 206, PIM_DOWN,     K_DPAD_DIR },    /* U+F094 */
};

/* FNV-1a of two rows of blocks (stored lines 40 to 47: the round buttons and the lower D-pads) */
#define INF1_PAGE_BYTES (ATLAS_W / 4u * (ATLAS_H / 4u) * 16u)
#define INF1_PAGE_AT    0x5000u
#define INF1_PAGE_LEN   0x1000u
#define INF1_PAGE_FNV   0xed84e54du

static uint8_t* s_inf1_page;                             /* the original, upright RGBA8 */

static void inf1_unpack(const uint8_t* b, uint8_t* out)  /* DXT5, stored upside down */
{
    for (uint32_t by = 0; by < ATLAS_H / 4u; by++) for (uint32_t bx = 0; bx < ATLAS_W / 4u; bx++, b += 16) {
        int al[8] = { b[0], b[1] }, col[4][3];
        for (int i = 1; i < 7; i++) al[i + 1] = b[0] > b[1] ? ((7 - i) * b[0] + i * b[1]) / 7 : i < 5 ? ((5 - i) * b[0] + i * b[1]) / 5 : i == 5 ? 0 : 255;
        uint64_t ai = 0;
        for (int i = 0; i < 6; i++) ai |= (uint64_t)b[2 + i] << (8 * i);
        const uint32_t ci = (uint32_t)b[12] | (uint32_t)b[13] << 8 | (uint32_t)b[14] << 16 | (uint32_t)b[15] << 24;
        for (int i = 0; i < 2; i++) {
            const int c = b[8 + 2 * i] | b[9 + 2 * i] << 8;
            col[i][0] = (c >> 11) * 255 / 31; col[i][1] = (c >> 5 & 63) * 255 / 63; col[i][2] = (c & 31) * 255 / 31;
        }
        for (int i = 0; i < 3; i++) { col[2][i] = (2 * col[0][i] + col[1][i]) / 3; col[3][i] = (col[0][i] + 2 * col[1][i]) / 3; }
        for (uint32_t i = 0; i < 16; i++) {
            uint8_t* d = out + ((ATLAS_H - 1u - (by * 4u + i / 4u)) * ATLAS_W + bx * 4u + i % 4u) * 4u;
            const int* c = col[ci >> (2 * i) & 3u];
            d[0] = (uint8_t)c[0]; d[1] = (uint8_t)c[1]; d[2] = (uint8_t)c[2]; d[3] = (uint8_t)al[ai >> (3 * i) & 7u];
        }
    }
}

/* level 0 of a 512x256 DXT5 texture as stored: is it the page? */
static int inf1_page_is(const uint8_t* blocks, uint32_t bytes)
{
    if (bytes < INF1_PAGE_BYTES) return 0;
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < INF1_PAGE_LEN; i++) { h ^= blocks[INF1_PAGE_AT + i]; h *= 16777619u; }
    if (h != INF1_PAGE_FNV) return 0;
    if (!s_inf1_page) {
        s_inf1_page = (uint8_t*)malloc(ATLAS_W * ATLAS_H * 4u);
        if (!s_inf1_page) return 0;
        inf1_unpack(blocks, s_inf1_page);
        fprintf(stderr, "[button icons] prompt page found (mode %s)\n",
                ps3_button_icons_effective() == PS3_ICONS_XBOX ? "xbox" : ps3_button_icons_effective() == PS3_ICONS_KEYBOARD ? "keyboard" : "playstation");
    }
    return 1;
}

/* the page for a mode, stored as the original is */
static int inf1_page_draw(uint8_t* rgba, int mode, const PadInputMap* m, int mouse_camera)
{
    const size_t row = ATLAS_W * 4u;
    uint8_t line[ATLAS_W * 4u];
    if (!s_inf1_page || (mode != PS3_ICONS_XBOX && mode != PS3_ICONS_KEYBOARD)) return 0;
    memcpy(rgba, s_inf1_page, row * ATLAS_H);
    rsx_button_icons_draw(rgba, (uint32_t)row, mode, m, mouse_camera);
    for (uint32_t y = 0; y < ATLAS_H / 2u; y++) {
        uint8_t* const a = rgba + y * row, * const b = rgba + (ATLAS_H - 1u - y) * row;
        memcpy(line, a, row); memcpy(a, b, row); memcpy(b, line, row);
    }
    return 1;
}
