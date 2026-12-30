/*
 * port/census.cpp without the game: a small world in memory, two stays, what the table says about it. Whether the addresses are right needs the
 * game: tools/census.ps1.
 *
 *   clang++ -std=c++20 -Iport/tests -Iengine/include port/tests/test_census.cpp -o t.exe && t.exe
 */
#include "ppu_recomp.h"
#include <stdio.h>
#include <string.h>
static bool from_test(uint32_t a, void* to, uint32_t n)
{
    if (a < 0x10000u || a >= 0x1000000u || n > 0x1000000u - a) return false;
    memcpy(to, g_mem + a, n);
    return true;
}
#define CENSUS_TEST_MEMORY from_test
#include "../census.cpp"

uint8_t* g_mem;
int g_writes;

namespace {

int s_fail;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); s_fail++; } } while (0)
std::unordered_map<uint32_t, ppu_hook_fn> s_hook;
std::string s_asked;
bool s_quitted;
uint32_t s_free = 0x200000;
uint32_t take(uint32_t n) { const uint32_t at = s_free; s_free += (n + 63) & ~63u; memset(g_mem + at, 0, n); return at; }
void putF(uint32_t a, float f) { uint32_t u; memcpy(&u, &f, 4); vm_write32(a, u); }
uint32_t form(int cls, uint32_t name) { const uint32_t f = take(0x140); vm_write32(f, (uint32_t)cls); vm_write32(f + 0xC, name); return f; }
void place(uint32_t t, float x, float y, float z, float degrees = 0)
{
    const float s = sinf(degrees / 57.29578f), c = cosf(degrees / 57.29578f), m[16] = { c, s, 0, 0, -s, c, 0, 0, 0, 0, 1, 0, x, y, z, 1 };
    for (uint32_t i = 0; i < 16; i++) putF(t + 0xB0 + 4 * i, m[i]);
}
uint32_t thing(int cls, uint32_t name, float x, float y, float z)
{
    const uint32_t t = take(0x800), list = kLists + 8 * (uint32_t)cls, last = vm_read32(list + 4);
    vm_write32(t + 0x14, form(cls, name));
    vm_write32(t + 0xA8, 0xFFFFFFFFu);
    vm_write32(t + 0xF8, t + 0xB0);
    place(t, x, y, z);
    if (last) vm_write32(last + 0x38, t); else vm_write32(list, t);
    vm_write32(list + 4, t);
    return t;
}
void frame(float dt)
{
    ppu_context c = {};
    c.thread_id = 1;
    putF(kClock + 8, dt);
    s_hook[kStep](&c, [](ppu_context*) {});
}
std::vector<std::vector<std::string>> rows(const char* file)
{
    std::vector<std::vector<std::string>> all;
    FILE* f = fopen(file, "rb");
    if (!f) return all;
    char line[4096];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\n")] = 0;
        std::vector<std::string> r(1);
        for (const char* p = line; *p; p++) { if (*p == '\t') r.emplace_back(); else r.back() += *p; }
        all.push_back(r);
    }
    fclose(f);
    return all;
}

}   /* namespace */

extern "C" {
int ppu_hook_exists(uint32_t) { return 1; }
ppu_hook_fn ppu_hook_get(uint32_t) { return nullptr; }
int ppu_hook_set(uint32_t a, ppu_hook_fn f) { s_hook[a] = f; return 1; }
void ppu_hook_call(ppu_context* c, ppu_hook_body b) { b(c); }
void ps3_host_quit(const char*) { s_quitted = true; }
}
void test_story_ask(const char* mission, const char* where) { s_asked = std::string(mission) + "|" + where; }

int main(int argc, char** argv)
{
    const char* out = argc > 1 ? argv[1] : "census_test.tsv";
    g_mem = (uint8_t*)calloc(1, 0x1000000);
#ifdef _WIN32
    const auto set = [](const char* n, const char* v) { _putenv_s(n, v); };
#else
    const auto set = [](const char* n, const char* v) { setenv(n, v, 1); };
#endif
    census_init();
    CHECK(s_hook.empty());                       /* switched off: nothing is there */
    set("PS3_CENSUS", "0.25"); set("PS3_CENSUS_PLAN", "stand=10;water=5=1,2,3"); set("PS3_CENSUS_FILE", out); set("PS3_TEST_STEP", "300");
    census_init();
    CHECK(s_hook.size() == 4);

    vm_write32(kStory, 1); vm_write32(kPlayTimes, 0x42000000u);
    for (int i = 0; i < 50; i++) frame(1.0f / 300);
    CHECK(rows(out).empty());                    /* no hero: nothing begins */
    const uint32_t hero = thing(10, 7, 0, 0, 0);
    putF(hero + 0x754, 100); putF(hero + 0x750, 100);
    const uint32_t train = thing(66, 77, 5000, 0, 0), lamp = thing(113, kNobody, 0, 0, 0), fan = thing(5, 88, 0, 100, 0), goes = thing(29, 99, 1, 2, 3);
    vm_write32(train + 0xA8, 1);
    vm_write32(lamp + 0x1C, train); g_mem[lamp + 0x64] = 1; vm_write32(lamp + 0x60, 0xFFFFFFFFu); putF(lamp + 0x90, 10);
    /* without a name of its own: that of its model, over a pack */
    const uint32_t pack = take(0x40), all = take(0x40), entry = take(0x40), link = take(0x40);
    vm_write32(vm_read32(lamp + 0x14) + 0x20, link); vm_write32(link, pack); g_mem[vm_read32(lamp + 0x14) + 0x25] = 2;
    vm_write32(pack + 0x10, all); vm_write32(all + 8, entry); vm_write32(entry, form(113, 55));
    /* an animation */
    const uint32_t animation = take(0x700), layer = take(0x40), state = take(0x40);
    vm_write32(fan + 0x160, animation); vm_write32(animation + 0x618, layer); vm_write32(layer + 4, state); vm_write32(state + 0x14, form(300, 66));
    /* a script that ends, an emitter, a wrong address at the end of a list */
    const uint32_t script = take(0x100), emitter = take(0x100), effect = thing(103, 44, 9, 9, 9), wrong = thing(40, 12, 0, 0, 0);
    vm_write32(wrong + 0x38, 0x5);
    vm_write32(kScripts, 500); vm_write32(script + 0x78, 500); vm_write32(script + 4, train);
    vm_write32(emitter + 0x34, effect); vm_write32(emitter + 0x14, form(217, kNobody)); vm_write32(vm_read32(emitter + 0x14) + 0xC4, 45);
    vm_write32(effect + 0x170, emitter); g_mem[effect + 0x1AC] = 1; putF(effect + 0x150, 9);
    for (int i = 0; i < 3000; i++) {
        const float t = (float)(i + 1) / 300;
        place(train, 5000 + 1788 * t, 0, 0);
        place(fan, 0, 100, 0, 90 * t);
        putF(layer + 0x28, t);
        if (i == 1500) { vm_write32(kLists + 8 * 29, 0); vm_write32(kLists + 8 * 29 + 4, 0); putF(hero + 0x754, 60); vm_write32(train + 0xA8, 0); }
        ppu_context c = {};
        c.thread_id = 1;
        if (i == 100) { vm_write32(kScripts, 501); c.gpr[3] = script; s_hook[kScriptRuns](&c, [](ppu_context*) {}); }
        if (i == 200) { c.gpr[3] = script; s_hook[kScriptRuns](&c, [](ppu_context* x) { vm_write32(x->gpr[3] + 0x6C, 5); }); }
        if (i == 300 || i == 301 || i == 900) { c.gpr[3] = emitter; c.gpr[4] = 30; vm_write32(emitter + 0x3C, i > 600 ? 9 : 8); s_hook[kBirths](&c, [](ppu_context*) {}); }
        frame(1.0f / 300);
    }
    /* the second stay: asked for, the world changes, he is there, a death, again */
    frame(1.0f / 300);
    CHECK(s_asked == "|1,2,3");
    for (int i = 0; i < 10; i++) frame(1.0f / 300);
    vm_write32(kChanges, 1); frame(0); vm_write32(kChanges, 0);
    for (int i = 0; i < 300; i++) frame(1.0f / 300);
    vm_write32(kChanges, 1); frame(0); vm_write32(kChanges, 0);
    for (int i = 0; i < 1600; i++) frame(1.0f / 300);

    std::unordered_map<std::string, std::vector<std::string>> t;
    int stays = 0, end = 0;
    size_t columns = 0;
    for (const auto& r : rows(out)) {
        if (r[0] == "# thing") columns = r.size();
        if (r[0] == "thing") CHECK(r.size() == columns);
        if (r[0] == "stay") { stays++; CHECK(r[4] == "1"); CHECK(fabs(atof(r[2].c_str()) - atof(r[3].c_str())) < 0.02); if (r[1] == "water") CHECK(r[5] == "1"); }
        if (r[0] == "end") end++;
        if (r[0] == "thing" && r[1] == "stand") t[r[5]] = r;
        if (r[0] == "count" && r[1] == "stand") t[r[2] + r[3]] = r;
    }
    CHECK(stays == 2 && end == 1);
    const auto is = [&](const char* who, size_t column, double want, double within) {
        const double v = t.count(who) ? atof(t[who][column].c_str()) : -12345;
        if (fabs(v - want) > within) { printf("%s, column %u: %g, wanted %g\n", who, (unsigned)column, v, want); s_fail++; }
    };
    /*  0 kind 1 stay 2 row 3 on 4 class 5 name 6 kind 7 pack 8 first 9 last 10 gone 11 placed 12-14 from 15-17 end 18 way 19 turned 20 jumps 21 fastest 22 moving
     * 23 turning 24 state 25 states 26 hidden 27 shows 28 animation 29 animations 30 animated 31 health 32 most 33 lost 34 seen from 35 nearest 36 near */
    is("#77", 18, 17880, 8); is("#77", 21, 1788, 3); is("#77", 22, 10, 0.05); is("#77", 25, 1, 0); is("#77", 24, 0, 0);
    is("#55", 18, 17880, 8); is("#55", 12, 5016, 8);                                                        /* the lamp goes with the train */
    CHECK(t.count("#55") && t.count("#77") && t["#55"][3] == t["#77"][2]);
    is("#88", 19, 900, 3); is("#88", 18, 0, 0); is("#88", 30, 10, 0.05); CHECK(t["#88"][28] == "#66");
    is("#99", 10, 1, 0); is("#99", 9, 5, 0.3); is("#7", 33, 40, 0.01); is("#44", 24, 1, 0); is("#44", 12, 9, 0);
    is("script#77", 4, 1, 0); is("script#77", 5, 1, 0); is("effect#44/#45", 4, 2, 0); is("effect#44/#45", 5, 90, 0);
    CHECK(!s_quitted);
    printf(s_fail ? "%d wrong\n" : "all ok\n", s_fail);
    return s_fail != 0;
}
