/* Two graphics cards, the first of which cannot be used: what was chosen for it goes, what others set stays (vk_overlay_card.h).
 * python -I one_file_win.py test_card_choice.cpp */
#include <stdio.h>
#include "../vk_overlay_card.h"

static int bad;
#define CK(c, ...) do { if (!(c)) { bad++; printf("FAILED line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
static std::string env(const char* k) { const char* e = getenv(k); return e ? e : "(none)"; }
static std::string module_has = "?";
static int applier(const char* v) { module_has = v; return 1; }

int main(void)
{
    static const char* const all[] = { "T_HDTEX", "T_SCALE", "T_OWN", "T_FILE", "T_LATER", "T_AA" };
    for (const char* k : all) ps3_setting_setenv(k, "");
    ps3_setting_setenv("T_OWN", "7");                    /* the player's, for this run: nobody chooses it */
    ps3_setting_setenv("T_FILE", "1.5");                 /* a launcher's default: the choice may change it */
    ps3_setting_register("T_AA", applier);
    CardChoice c;
    int each_n = 0;
    std::string order;
    auto note = [&](const char* var, const char* was) { each_n++; order += std::string(var) + "=" + was + ";"; };
    CK(c.back(note) == 0 && each_n == 0, "nothing was chosen, and something went back");
    /* the first card: Low */
    c.set("T_HDTEX", "0"); c.set("T_SCALE", "1"); c.set("T_FILE", "1"); c.set("T_LATER", "2"); c.set("T_AA", "fxaa");
    c.set("T_SCALE", "1.25");                            /* twice: what was there before the first time counts */
    CK(env("T_HDTEX") == "0" && env("T_SCALE") == "1.25" && env("T_FILE") == "1" && module_has == "fxaa" && c.size() == 5, "the choice itself");
    ps3_setting_setenv("T_LATER", "9");                  /* somebody else since */
    /* it cannot be used */
    CK(c.back(note) == 4 && each_n == 4, "%d went back", each_n);
    CK(order == "T_AA=;T_FILE=1.5;T_SCALE=;T_HDTEX=;", "order: %s", order.c_str());
    CK(env("T_HDTEX") == "(none)", "HD textures: %s", env("T_HDTEX").c_str());
    CK(env("T_SCALE") == "(none)" && env("T_FILE") == "1.5" && env("T_LATER") == "9" && env("T_OWN") == "7" && module_has == "", "not as before");
    /* the second: High leaves HD textures alone */
    c.set("T_SCALE", "1.5"); c.set("T_AA", "smaa");
    CK(env("T_HDTEX") == "(none)" && env("T_SCALE") == "1.5" && module_has == "smaa", "the second card's");
    /* and a third */
    CK(c.back(note) == 2 && env("T_SCALE") == "(none)" && c.size() == 0, "the third");
    printf(bad ? "%d FAILED\n" : "test_card_choice: ok\n", bad);
    return bad ? 1 : 0;
}
