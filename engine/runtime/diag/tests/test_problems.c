/* ps3_problems.c without the game: kinds, counts, the first three in the log, a full table, many threads at once.
 *   clang -std=gnu17 -O2 -D_CRT_SECURE_NO_WARNINGS -Iengine/include engine/runtime/diag/tests/test_problems.c -o t.exe && t.exe
 *   (Linux: add -pthread) */
#include "../ps3_problems.c"

#ifdef _WIN32
typedef HANDLE thread_t;
static DWORD WINAPI worker(LPVOID p)
#else
#include <pthread.h>
typedef pthread_t thread_t;
static void* worker(void* p)
#endif
{
    static const char* const kinds[] = { "one", "two", "three", "four" };
    (void)p;
    for (int i = 0; i < 100000; i++) ps3_problem(kinds[i & 3], "number %d", i);
    return 0;
}

static int s_bad;
static void is(int ok, const char* what) { printf("[%s] %s\n", ok ? "ok" : "FAIL", what); s_bad += !ok; }

int main(void)
{
    char text[20000];
    ps3_problems_start();
    is(ps3_problems_text(text, sizeof text) == 16 && !strcmp(text, "[problems] none\n"), "nothing yet: none");

    ps3_problem("file", "%s: cannot be opened\nsecond line\n", ps3_problem_file("Games\\here/game/a.psarc"));
    ps3_problems_text(text, sizeof text);
    is(strstr(text, "file: 1, first at 0:00:0") && strstr(text, ": a.psarc: cannot be opened second line\n") && !strstr(text, "Games"), "one line, no folder, the first text");
    is(!strcmp(ps3_problem_file("plain"), "plain") && !strcmp(ps3_problem_file(NULL), ""), "a name without folders");

    thread_t t[8];
    for (int i = 0; i < 8; i++)
#ifdef _WIN32
        t[i] = CreateThread(NULL, 0, worker, NULL, 0, NULL);
    WaitForMultipleObjects(8, t, TRUE, INFINITE);
#else
        pthread_create(&t[i], NULL, worker, NULL);
    for (int i = 0; i < 8; i++) pthread_join(t[i], NULL);
#endif
    ps3_problems_text(text, sizeof text);
    is(ps3_problems_count() == 800001 && s_kinds == 5, "eight threads: every one counted, no kind twice");
    is(strstr(text, "one: 200000,") && strstr(text, "four: 200000,"), "the counts by kind");

    char name[32];
    for (int i = 0; i < 100; i++) { snprintf(name, sizeof name, "kind %d", i); ps3_problem(name, "x"); }
    is(s_kinds == KINDS && !strcmp(s_kind[KINDS - 1].name, "other") && s_kind[KINDS - 1].n == 100 - (KINDS - 1 - 5), "a full table: the rest is \"other\"");
    is(ps3_problems_text(text, 100) < 100 && strlen(text) < 100, "a short buffer is not overrun");
    is(s_printed != s_all, "something new for the minute's sum");
    ps3_problems_minute();
    is(s_printed == s_all, "said");
    printf(s_bad ? "%d failed\n" : "test_problems: ok\n", s_bad);
    return s_bad != 0;
}
