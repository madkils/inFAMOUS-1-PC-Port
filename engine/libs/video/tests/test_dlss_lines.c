/* vk_dlss_lines.h: a line of NVIDIA's library is new once, whatever its time and thread, and the rest are counted.
 *   clang -std=gnu17 -O2 -Wall engine/libs/video/tests/test_dlss_lines.c -o t.exe && t.exe */
#include "../vk_dlss_lines.h"
#include <stdio.h>

static int s_bad;
#define CHECK(x) do { if (!(x)) { printf("[FAIL] line %d: %s\n", __LINE__, #x); s_bad++; } } while (0)

int main(void)
{
    static dlss_lines t;
    CHECK(dlss_line_new(&t, "[2026-12-29 09:35:15] [load:713] NGXLoadFromPath failed: -1160773628\n"));
    CHECK(!dlss_line_new(&t, "[2026-12-29 09:35:16] [load:713] NGXLoadFromPath failed: -1160773628"));
    CHECK(!dlss_line_new(&t, "[2026-12-29 09:35:17] [tid:13904][load:713] NGXLoadFromPath failed: -1160773628\r\n"));
    CHECK(dlss_line_new(&t, "[2026-12-29 09:35:17] [load:713] NGXLoadFromPath failed: -1160773629\n"));
    CHECK(t.n == 2 && t.at[0].times == 3 && t.at[1].times == 1);
    CHECK(!strcmp(t.at[0].text, "[load:713] NGXLoadFromPath failed: -1160773628"));
    CHECK(dlss_line_new(&t, "[2026") && dlss_line_new(&t, "") && !dlss_line_new(&t, "\n"));      /* nothing to skip, nothing at all */
    char s[400];
    memset(s, 'a', sizeof s - 1); s[sizeof s - 1] = 0;
    CHECK(dlss_line_new(&t, s) && strlen(t.at[t.n - 1].text) == sizeof t.at[0].text - 1);
    for (int i = 0; i < 200; i++) { snprintf(s, sizeof s, "line %d", i); CHECK(dlss_line_new(&t, s)); }     /* no room: said, not counted */
    CHECK(t.n == 80 && !dlss_line_new(&t, "line 3") && dlss_line_new(&t, "line 199"));
    printf("%s\n", s_bad ? "FAILED" : "all ok");
    return s_bad != 0;
}
