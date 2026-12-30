/* Host test of host_budget.h: clang -std=c11 -I engine/runtime/platform engine/runtime/platform/tests/test_host_budget.c */
#include "host_budget.h"
#include <stdio.h>

int main(void)
{
    static const struct { const char* pc; int logical, fast, slow, scarce, few; } t[] = {
        { "i5-3570, four cores",            4,  4,  0, 1, 1 },
        { "i7-3770, four with two threads", 8,  4,  0, 1, 1 },
        { "i5-1235U, 2 + 8",                12, 2,  8, 1, 1 },
        { "N100, small cores only",         4,  4,  0, 1, 1 },     /* one class: Windows calls them the best there are */
        { "i5-12450H, 4 + 4",               12, 4,  4, 1, 1 },
        { "i5-12600K, 6 + 4",               16, 6,  4, 0, 0 },
        { "i5-13600K, 6 + 8",               20, 6,  8, 0, 0 },
        { "Ryzen 5 3600",                   12, 6,  0, 1, 0 },
        { "Ryzen 7 5800X",                  16, 8,  0, 0, 0 },
        { "i9-13900K, 8 + 16",              32, 8, 16, 0, 0 },
    };
    int fails = 0;
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) {
        const int s = host_budget_scarce(t[i].fast, t[i].slow, 8), f = host_budget_few(t[i].logical, t[i].fast, t[i].slow);
        if (s != t[i].scarce || f != t[i].few) { printf("FAIL %s: scarce %d, few %d\n", t[i].pc, s, f); fails++; }
    }
    printf(fails ? "%d failed\n" : "test_host_budget: ok\n", fails);
    return fails != 0;
}
