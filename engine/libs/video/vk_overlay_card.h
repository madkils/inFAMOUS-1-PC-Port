/* What the port sets by itself for the graphics card it is about to use (vk_overlay_lowend.inc). When that card cannot be used after
 * all (an old driver beside a newer card's), the choice for the next one has to start from what the player, the file and the
 * launcher had set, not from the first card's: Low for the one must not leave HD textures off for the other. */
#ifndef VK_OVERLAY_CARD_H
#define VK_OVERLAY_CARD_H

#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>
#include "ps3emu/ps3_settings.h"

class CardChoice {
    struct Set { const char* var; std::string was, now; };   /* "" = not set */
    std::vector<Set> sets;
    static std::string value(const char* var) { const char* e = getenv(var); return e ? e : ""; }
public:
    /* `var` (a string that stays) becomes `v`: the environment, then the module that takes it, as ps3_setting_apply */
    void set(const char* var, const char* v)
    {
        Set* s = nullptr;
        for (Set& k : sets) if (!strcmp(k.var, var)) s = &k;
        if (!s) { sets.push_back({ var, value(var), "" }); s = &sets.back(); }
        s->now = v ? v : "";
        ps3_setting_apply(var, s->now.c_str());
    }
    /* All of it back, the last first; each(var, the value it has again, "" = none) for what is kept elsewhere. One that somebody else has
     * changed since stays as it is. How many went back. */
    template <class F> int back(F each)
    {
        int n = 0;
        for (size_t i = sets.size(); i-- > 0; ) {
            const Set& s = sets[i];
            if (value(s.var) != s.now) continue;
            ps3_setting_apply(s.var, s.was.c_str());
            each(s.var, s.was.c_str());
            n++;
        }
        sets.clear();
        return n;
    }
    size_t size() const { return sets.size(); }
};

#endif
