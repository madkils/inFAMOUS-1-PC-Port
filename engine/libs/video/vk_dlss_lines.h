/* vk_dlss_lines.h -- NVIDIA's library says one line dozens of times while it starts ("NGXLoadFromPath failed" more than 50 times on
 * a PC where all is well). Each text goes to the log once and is counted; vk_dlss.cpp says at the end which came more than once.
 * It is called from one thread at a time in what was seen; two at once could only cost a line or a count. */
#ifndef VK_DLSS_LINES_H
#define VK_DLSS_LINES_H
#include <string.h>

typedef struct { unsigned long long key; unsigned times; char text[160]; } dlss_line;
typedef struct { dlss_line at[80]; int n; } dlss_lines;

/* behind the time and the thread's number: "[2026-12-29 09:35:15] [tid:13904][Function:12] text" */
static inline const char* dlss_line_text(const char* s)
{
    const char* e;
    while (*s == ' ') s++;
    if (s[0] == '[' && s[1] >= '0' && s[1] <= '9' && (e = strchr(s, ']')) != 0) for (s = e + 1; *s == ' '; s++) {}
    if (!strncmp(s, "[tid:", 5) && (e = strchr(s, ']')) != 0) for (s = e + 1; *s == ' '; s++) {}
    return s;
}

/* 1 = not said before */
static inline int dlss_line_new(dlss_lines* t, const char* msg)
{
    const char* const s = dlss_line_text(msg);
    size_t n = strlen(s);
    while (n && (unsigned char)s[n - 1] <= ' ') n--;
    unsigned long long key = 1469598103934665603ull;        /* FNV-1a */
    for (size_t i = 0; i < n; i++) key = (key ^ (unsigned char)s[i]) * 1099511628211ull;
    for (int i = 0; i < t->n; i++) if (t->at[i].key == key) { t->at[i].times++; return 0; }
    if (t->n == (int)(sizeof t->at / sizeof t->at[0])) return 1;
    dlss_line* const l = &t->at[t->n];
    l->key = key; l->times = 1;
    if (n >= sizeof l->text) n = sizeof l->text - 1;
    memcpy(l->text, s, n);
    l->text[n] = 0;
    t->n++;
    return 1;
}
#endif
