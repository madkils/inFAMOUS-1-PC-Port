/* Which pieces of the HUD go where on a wide screen (../hud_places.h), on a small tree of pieces made here. No game and no port needed:
 *     clang++ -std=c++20 -Wall -mavx2 -Iengine/include -Inatives/main natives/main/tests/test_hud_places.cpp */
#define HUD_PLACES_OWN_MEMORY
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#define PC_INLINE static inline
#define LIKELY(x) (x)
#define UNLIKELY(x) (x)
namespace game {
typedef uint32_t Addr;
static std::map<Addr, uint32_t> s_memory;
static uint32_t s_loads;
static inline uint32_t load32(Addr a) { s_loads++; const auto i = s_memory.find(a); return i == s_memory.end() ? 0u : i->second; }
static inline float loadFloat(Addr a) { const uint32_t v = load32(a); float f; memcpy(&f, &v, 4); return f; }
}
#include "hud_places.h"
using namespace game;

static Addr s_next = 0x40000000;
static void put(Addr a, uint32_t v) { s_memory[a] = v; }
static void put(Addr a, float f) { uint32_t v; memcpy(&v, &f, 4); s_memory[a] = v; }

/* a node: its class's table, its parent, its place on the screen */
static Addr node(uint32_t table, Addr parent, float x, float y)
{
    const Addr n = s_next;
    s_next += 0x1000;
    put(n, table); put(n + 0x1C, parent); put(n + 0xE0, x); put(n + 0xE4, y);
    return n;
}
/* a part of a node, at x, y in it */
static Addr part(Addr n, float x = 0, float y = 0)
{
    const Addr p = s_next, shown = p + 0x100, mesh = p + 0x200, pose = p + 0x300, own = p + 0x400;
    s_next += 0x1000;
    put(p + 4, shown); put(shown + 4, n); put(p + 0xC, mesh); put(p + 0x14, pose);
    put(pose + 8, own); put(pose + 0xC, n + 0xB0);              /* the owner's matrix: its place is at n + 0xE0 */
    put(own + 12, x); put(own + 28, y);
    return p;
}
static int s_bad;
static void want(const char* what, uint32_t word, int move, uint32_t flags)
{
    const int m = (int16_t)(word & 0xFFFF);
    const uint32_t f = word & (THUD_EDGE | THUD_WHOLE | THUD_ASK);
    const bool ok = (word & THUD_TOLD) && m == move && f == flags;
    if (!ok) s_bad++;
    printf("%s %-62s move %6d flags %05X%s\n", ok ? "ok  " : "BAD ", what, m, f, ok ? "" : "  <- wanted other");
}

int main()
{
    enum : uint32_t { PIECE = 0x0072F9C0, MAP = 0x00730A20, WORDS = 0x0072FC00, PLAIN = 0x00323E40 };
    const int32_t reach = 11468;
    const uint32_t wide = hud::WIDER;

    /* health hangs at 0, 0 and its parts have places of their own, as in the game */
    const Addr health = node(PIECE, 0, 0, 0), name = node(WORDS, health, 0, 0), loose = node(WORDS, 0, 0, 0), map = node(MAP, 0, 480, -242), blood = node(PIECE, 0, 0, 0),
               mark = node(PIECE, 0, -480, 240), below = node(WORDS, mark, 0, 0), slide = node(PIECE, 0, 420, 100);
    put(hud::kMarkers + 4, mark);
    /* the map that shows: its matrices, the second of them (number 0 + 1) is the icons' */
    const Addr shows = node(0x007308C0, 0, 0, 0), matrices = s_next; s_next += 0x1000;
    put(hud::kMapNow, shows); put(shows + 0xF8, matrices); put(shows + 0x2D8, 0u);
    const auto mapAt = [&](float x, float y) { put(matrices + 64 + 48, x); put(matrices + 64 + 52, y); };
    mapAt(479, -243);
    const Addr picture = s_next; s_next += 0x1000;               /* an icon's picture is no part: it has no node */
    const Addr pRing = part(health, -495, 259), pLine = part(health, -300, 259), pName = part(name), pLoose = part(loose), pMap = part(map), pBlood = part(blood, -620, 50),
               pMark = part(mark), pBelow = part(below), pSlide = part(slide);

    hud::Places& p = hud::g_places;
    enum { RING, LINE, NAME, LOOSE, DISC, ICONS, BLOOD, MARK, BELOW, SLIDE, N };
    const Addr all[N] = {pRing, pLine, pName, pLoose, pMap, picture, pBlood, pMark, pBelow, pSlide};
    const uint32_t code[N] = {PLAIN, PLAIN, hud::kText, hud::kText, hud::kMapFrame, hud::kMapPart, PLAIN, PLAIN, hud::kText, PLAIN};
    uint32_t w[N];
    const auto frame = [&](uint32_t wish, int32_t r) { p.begin(); for (int i = 0; i < N; i++) w[i] = p.word(all[i], code[i], wish, r); };
    for (int k = 0; k < 40; k++) {
        put(slide + 0xE0, 900.0f - 12.0f * (float)k);            /* past the edge at first, then where it belongs */
        frame(wide, reach);
        if (k == 0) want("blood, the first time: nobody knows yet that it stands still", w[BLOOD], reach, THUD_ASK);
        if (k == 10) want("a message on its way in", w[SLIDE], reach, THUD_ASK);
    }
    want("the ring round the health", w[RING], reach, THUD_ASK | THUD_EDGE);
    want("the energy's line", w[LINE], reach, THUD_ASK | THUD_EDGE);
    want("the name below the ring", w[NAME], reach, THUD_ASK | THUD_WHOLE);
    want("the small map", w[DISC], reach, THUD_WHOLE);
    want("the icons on it", w[ICONS], reach, THUD_WHOLE);
    want("blood that stands still", w[BLOOD], reach, THUD_ASK | THUD_EDGE);
    want("a marker that passes the health", w[MARK], 0, 0);
    want("the words at a marker", w[BELOW], 0, THUD_WHOLE);
    const auto number = [](uint32_t word) { return word >> THUD_ID_SHIFT & THUD_ID_MASK; };
    const bool numbers = number(w[RING]) == number(w[LINE]) && number(w[RING]) == number(w[NAME]) && number(w[RING]) != number(w[LOOSE]);
    printf("%s one number for a piece and the words that hang on it\n", numbers ? "ok  " : "BAD ");
    s_bad += !numbers;

    s_loads = 0;
    for (int k = 0; k < 1000; k++) frame(wide, reach);
    printf("     %.1f loads a part\n", s_loads / (1000.0 * N));

    /* the large map lies in the middle */
    mapAt(0, 16); put(map + 0xE0, 0.0f); put(map + 0xE4, 16.0f);
    frame(wide, reach);
    want("the large map", w[DISC], 0, THUD_WHOLE);
    want("the icons on it", w[ICONS], 0, THUD_WHOLE);
    mapAt(479, -243); put(map + 0xE0, 480.0f); put(map + 0xE4, -242.0f);
    frame(wide, 0);
    want("in the middle, as the player wants it: the small map", w[DISC], 0, THUD_WHOLE);
    want("in the middle: the icons", w[ICONS], 0, THUD_WHOLE);
    want("in the middle: the ring", w[RING], 0, THUD_EDGE);
    /* a picture taller than 16:9: up and down */
    frame(hud::TALLER, reach);
    want("taller: the small map goes down", w[DISC], -reach, THUD_WHOLE);
    want("taller: the icons, too", w[ICONS], -reach, THUD_WHOLE);
    put(hud::kMapNow, 0u);
    frame(wide, reach);
    want("no map: no icons", w[ICONS], 0, THUD_WHOLE);
    printf(s_bad ? "%d wrong\n" : "all as wanted\n", s_bad);
    return s_bad != 0;
}
