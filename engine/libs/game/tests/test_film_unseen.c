/* test_film_unseen.c -- PS3_PC_TV_UNSEEN: the count (libs/video/pc_film_seen.c) and the film manager's side (inf1_film_unseen.c)
 * with a film manager made up in memory: what is decoded, drawn, held, let go, and what must never be held.
 *   python engine/libs/video/tests/one_file_win.py engine/libs/game/tests/test_film_unseen.c [-D MODE=2] */
#ifndef MODE
#define MODE 1
#endif
#define _CRT_SECURE_NO_WARNINGS
#include "../../video/pc_film_seen.c"
#include "../inf1_film_unseen.c"

static uint8_t s_mem[0x400000];
uint8_t* vm_base = s_mem;
void (*g_inf1_film_step)(ppu_context* c, uint32_t manager);
static uint64_t s_now = 5000000;
unsigned long long ilp_now_us(void) { return s_now; }
static int s_bad;
#define CHECK(x) do { if (!(x)) { s_bad++; printf("line %d: %s\n", __LINE__, #x); } } while (0)
static void put(uint32_t ea, uint32_t v) { v = __builtin_bswap32(v); memcpy(s_mem + ea, &v, 4); }

enum { MANAGER = 0x20000, ARRAY = 0x21000, FILM = 0x30000, BINK = 0x40000, BUFS = 0x50000, PICTURES = 0x100000, TOC = 0x60000, TABLE = 0x70000, GLOBALS = 0x80000 };
static int s_pauses, s_resumes;
void ps3_indirect_call_to(ppu_context* ctx, uint32_t addr)         /* the game's two functions, as they count */
{
    const uint32_t film = (uint32_t)ctx->gpr[3], n = load(film + PAUSED);
    CHECK(ctx->gpr[1] == 0x90000 - 0x400);
    if (addr == PAUSE) { if (!n && load(film + DECODER)) s_pauses++; put(film + PAUSED, n + 1); }
    else if (addr == GO_ON) { if ((int32_t)n > 0) { put(film + PAUSED, n - 1); if (n == 1 && load(film + DECODER)) s_resumes++; } }
    else CHECK(!"another function");
    ctx->gpr[3] = 0xDEAD; ctx->gpr[5] = 0xDEAD;
}
static ppu_context c;
static uint32_t s_pic;
static int s_drawn, s_clock_paused;
static void seconds(double s)                                      /* 60 pictures a second; the film at 30 */
{
    for (int k = (int)(s * 60); k > 0; k--) {
        s_now += 16667;
        const int by = s_mem[FILM + BY_CLOCK];
        if (s_clock_paused != by) { put(FILM + PAUSED, load(FILM + PAUSED) + (s_clock_paused ? 1u : -1u)); s_mem[FILM + BY_CLOCK] = (uint8_t)s_clock_paused; }
        if ((k & 1) && load(FILM + DECODER) && !load(FILM + PAUSED)) { s_pic = s_pic % 900u + 1u; put(BINK + AT_PICTURE, s_pic); }
        g_inf1_film_step(&c, MANAGER);
        CHECK(c.gpr[1] == 0x90000 && c.gpr[3] == GLOBALS + 312 && c.gpr[5] == 7);
        if (s_drawn) pc_film_drawn(1u << PC_FILM_TV, s_now + 5000);
    }
}
static struct pc_film_count tv(void) { struct pc_film_count n; pc_film_count_get(PC_FILM_TV, &n); return n; }

int main(void)
{
    const int mode = MODE;
    char e[32]; snprintf(e, sizeof e, "PS3_PC_TV_UNSEEN=%d", mode); _putenv(e);
    CHECK(pc_film_seen_mode() == mode);
    pc_film_seen_ready();
    c.gpr[1] = 0x90000; c.gpr[2] = TOC; c.gpr[3] = GLOBALS + 312; c.gpr[5] = 7;
    put(TOC - 32092, TABLE); put(TABLE - 32740, GLOBALS);
    put(MANAGER + FILMS, ARRAY); put(MANAGER + FILM_COUNT, 1); put(ARRAY, FILM);
    put(FILM + KIND, 1); put(FILM + BUFFERS, BUFS);
    put(BUFS + LINES_Y, 192); put(BUFS + LINES_C, 96);
    for (uint32_t i = 0; i < 6; i++) { const uint32_t at = BUFS + 0x1C + i / 3 * 0x30 + i % 3 * 12; put(at, PICTURES + i * 0x10000); put(at + 4, i % 3 ? 128 : 256); }

    /* no film yet */
    seconds(1); CHECK(tv().decoded == 0 && pc_film_planes_gen() == 0);
    /* it plays and is drawn */
    put(FILM + DECODER, BINK); s_pic = 0; s_drawn = 1;
    seconds(10);
    CHECK(pc_film_planes_gen() == 1);
    CHECK(pc_film_set_at(PICTURES) == PC_FILM_TV && pc_film_set_at(PICTURES + 256 * 192 - 1) == PC_FILM_TV && pc_film_set_at(PICTURES + 256 * 192) == -1);
    CHECK(pc_film_set_at(PICTURES + 0x50000 + 128 * 96 - 1) == PC_FILM_TV && pc_film_set_at(PICTURES + 0x50000 + 128 * 96) == -1 && pc_film_set_at(PICTURES - 1) == -1);
    struct pc_film_count n = tv();
    CHECK(n.decoded >= 298 && n.decoded <= 300 && n.unseen == 0 && n.drawn >= n.decoded - 1 && n.back == 0 && !s_pauses);
    /* nobody draws it: held after a second, or only counted */
    s_drawn = 0; seconds(10);
    const uint64_t more = tv().decoded - n.decoded;
    if (mode == 1) CHECK(s_pauses == 1 && more >= 25 && more <= 35 && tv().holds == 1); else CHECK(!s_pauses && more >= 298 && tv().unseen > 270);
    /* the game's own pause comes and goes meanwhile */
    s_clock_paused = 1; seconds(2); s_clock_paused = 0; seconds(2);
    if (mode == 1) CHECK(load(FILM + PAUSED) == 1 && s_pauses == 1 && !s_resumes);
    /* in view again */
    n = tv(); s_drawn = 1; seconds(3);
    CHECK(tv().back == n.back + 1 && tv().away_most > 13000000 && load(FILM + PAUSED) == 0 && tv().decoded - n.decoded >= 87);
    if (mode == 1) CHECK(s_resumes == 1);
    /* out of view, the clock stands, in view while it stands, the clock goes on: only the game's pause may stay, then none */
    s_drawn = 0; seconds(3); s_clock_paused = 1; seconds(1); s_drawn = 1; seconds(1);
    CHECK(load(FILM + PAUSED) == 1);
    s_clock_paused = 0; seconds(1); CHECK(load(FILM + PAUSED) == 0);
    /* it is taken away while it is held; another one in its place starts like new */
    s_drawn = 0; seconds(3); if (mode == 1) CHECK(load(FILM + PAUSED) == 1);
    put(MANAGER + FILM_COUNT, 0); seconds(1); put(FILM + PAUSED, 0); put(MANAGER + FILM_COUNT, 1);
    s_drawn = 1; n = tv(); seconds(2); CHECK(tv().decoded - n.decoded >= 57);
    /* asked to stop while it is held: let go */
    s_drawn = 0; seconds(3); put(FILM + STOPS, 1); seconds(1); CHECK(load(FILM + PAUSED) == 0); put(FILM + STOPS, 0);
    /* never held: with sound, a full screen, the third kind, registers that are not as expected */
    s_drawn = 1; seconds(1);
    const int before = s_pauses;
    s_drawn = 0; put(BINK + TRACKS, 1); seconds(4); CHECK(s_pauses == before);
#define SEEN_AGAIN() do { put(FILM + KIND, 0); put(BINK + TRACKS, 1); s_drawn = 1; seconds(1); s_drawn = 0; put(BINK + TRACKS, 0); } while (0)
    SEEN_AGAIN(); put(FILM + KIND, 2); seconds(4); put(FILM + KIND, 3); seconds(4); CHECK(s_pauses == before);
    SEEN_AGAIN(); put(TABLE - 32740, GLOBALS + 4); seconds(4); CHECK(s_pauses == before);
    /* every decoded picture was decided about */
    s_drawn = 1; put(TABLE - 32740, GLOBALS); put(FILM + DECODER, 0); seconds(2);
    n = tv(); CHECK(n.decoded == n.drawn + n.unseen);
    if (s_bad) printf("%d BAD\n", s_bad); else printf("ok (mode %d)\n", mode);
    return s_bad != 0;
}
