/* Hidden parts (../draw_hidden.h): the runs named by a draw's batches, and the shorter list, against one triangle at a time. No game.
 *   clang -std=gnu17 -O2 -march=x86-64-v2 -D_CRT_SECURE_NO_WARNINGS natives/spu/tests/test_draw_hidden.c -o t.exe && t.exe */
#include "../draw_hidden.h"
#include <stdio.h>
#include <stdlib.h>

static uint32_t s_seed = 1;
static uint32_t rnd(uint32_t n) { s_seed = s_seed * 1664525u + 1013904223u; return (uint32_t)((uint64_t)s_seed * n >> 32); }

int main(void)
{
    static uint8_t parts[HIDDEN_TRIANGLES_MAX + 16], got[HIDDEN_INDICES_MAX * 2 + 256];
    static uint16_t list[HIDDEN_INDICES_MAX + 16], want[HIDDEN_INDICES_MAX], ran[HIDDEN_INDICES_MAX + 256];
    int bad = 0, in_room = 0, all = 0;
    for (int r = 0; r < 20000; r++) {
        const uint32_t triangles = r & 1 ? 1 + rnd(200) : 1 + rnd(HIDDEN_TRIANGLES_MAX);
        const uint32_t long_ = 1 + rnd(rnd(4) ? 300 : 3), kinds = 1 + rnd(66);
        for (uint32_t i = 0, part = 0; i < triangles; i++) { if (!rnd(long_)) part = rnd(kinds); parts[i] = (uint8_t)part; }
        for (uint32_t i = triangles; i < sizeof parts; i++) parts[i] = (uint8_t)rnd(256);
        for (uint32_t i = 0; i < triangles * 3; i++) list[i] = (uint16_t)rnd(65536);
        uint64_t visible = (uint64_t)rnd(~0u) << 32 | rnd(~0u), keep[HIDDEN_KEEP_WORDS];
        if (!rnd(8)) visible = rnd(2) ? ~0ull : 0;
        uint32_t n = 0;
        for (uint32_t i = 0; i < triangles; i++)
            if (parts[i] < 64 && visible >> parts[i] & 1) { memcpy(want + n, list + i * 3, 6); n += 3; }
        const int whole = hidden_visible(keep, parts, triangles, visible);
        const uint32_t copied = hidden_copy(got, (const uint8_t*)list, keep, triangles);
        if (whole != (n == triangles * 3) || copied != n || hidden_count(keep, triangles) * 3 != n || memcmp(got, want, n * 2)) bad++;

        uint32_t batch[HIDDEN_INDICES_MAX], at = 0;
        const int b = hidden_batches(keep, triangles, batch, HIDDEN_INDICES_MAX), room = (int)((triangles * 3 + 255) >> 8);
        for (int i = 0; i < b; i++) {
            const uint32_t first = batch[i] & 0xFFFFFF, count = (batch[i] >> 24) + 1;
            if (first + count > triangles * 3 || at + count > n) { bad++; break; }
            memcpy(ran + at, list + first, count * 2);
            at += count;
        }
        if (at != n || memcmp(ran, want, n * 2)) bad++;
        if ((hidden_batches(keep, triangles, batch, room) < 0) != (b > room)) bad++;
        in_room += b <= room; all++;
    }
    printf("[%s] %d objects, %d of them within the room of their draw, %d wrong\n", bad ? "FAIL" : "ok", all, in_room, bad);
    return bad != 0;
}
