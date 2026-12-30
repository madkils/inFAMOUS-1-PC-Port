/* stderr_relay.c leaves the user's folder out of the two logs and keeps them below PS3_LOG_MAX_MB.
 *   clang -std=gnu17 -O2 -D_CRT_SECURE_NO_WARNINGS engine/runtime/platform/tests/test_stderr_relay_home.c -o t.exe && t.exe <result.txt >out.txt 2>log.txt
 * It looks at the two files itself: the exit status is 0 when all is well, else out.txt or log.txt say what is not. */
#include "../stderr_relay.c"
#include <stdint.h>

static int s_bad;
static void is(const char* in, const char* out)
{
    char b[600];
    const size_t n = strlen(in);
    memcpy(b, in, n);
    const size_t k = rl_leave_out(b, n);
    if (k != strlen(out) || memcmp(b, out, k)) { s_bad++; printf("[FAIL] %s -> %.*s\n", in, (int)k, b); }
}
int main(void)
{
    SetEnvironmentVariableW(L"USERPROFILE", L"C:\\Users\\Ann L\u00e9e");
    rl_home();
    is("nothing: here", "nothing: here");
    is("C:", "C:"); is(":", ":"); is("", "");
    is("C:\\Users\\Ann L\xc3\xa9" "e", "<home>");
    is("open c:/users/ann l\xc3\xa9" "e/AppData/x and C:\\\\Users\\\\Ann L\xc3\xa9" "e\\\\y: ok", "open <home>/AppData/x and <home>\\\\y: ok");
    is("C:\\Users\\Ann L\xc3\xa9" "eC:\\Users\\Ann L\xc3\xa9" "e\\z", "C:\\Users\\Ann L\xc3\xa9" "e<home>\\z");
    is("C:\\Users\\Ann L\xc3\xa9" "e2\\z D:\\Users\\Ann L\xc3\xa9" "e", "C:\\Users\\Ann L\xc3\xa9" "e2\\z D:\\Users\\Ann L\xc3\xa9" "e");
    is("C:\\Users\\Ann L\xc3\xa9", "C:\\Users\\Ann L\xc3\xa9");
    is(":::C:\\Users\\Ann L\xc3\xa9" "e:::", ":::<home>:::");
    char* const big = malloc(8u << 20);
    size_t n = 0;
    while (n < (8u << 20) - 64) n += (size_t)sprintf(big + n, "[a] 12:34:56 value: %08X\n", (unsigned)n);
    const unsigned long long t = rl_now_ns();
    const size_t k = rl_leave_out(big, n);
    printf("[%s] user's folder left out of the log; 8 MB without one in %.1f ms\n", s_bad || k != n ? "FAIL" : "ok", (double)(rl_now_ns() - t) / 1e6);
    /* what goes to the disk: 10 MB with 2 allowed, twice */
    _putenv_s("PS3_LOG_MAX_MB", "2");
    ps3_stderr_relay_start();
    printf("out C:\\Users\\Ann L\xc3\xa9" "e\\x\n");
    fprintf(stderr, "one C:\\Users\\Ann L\xc3\xa9" "e\\x two C:/Users/Ann L\xc3\xa9" "e/y\n");
    enum { LINES = 200000 };
    for (int i = 0; i < LINES; i++) {
        fprintf(stderr, "line %07d ........................................\n", i);
        if (i % 20000 == 19999) ps3_stderr_relay_flush(5000);
    }
    ps3_stderr_relay_flush(5000);
    LARGE_INTEGER size;
    GetFileSizeEx(s_rl[1].orig, &size);
    const size_t len = (size_t)size.QuadPart;
    char* const all = malloc(len + 1);
    DWORD got = 0;
    LARGE_INTEGER from;
    from.QuadPart = 0;
    SetFilePointerEx(s_rl[1].back, from, NULL, FILE_BEGIN);
    ReadFile(s_rl[1].back, all, (DWORD)len, &got, NULL);
    all[got] = 0;
    int last = -1, holes = 0, wrong = 0, told = 0;
    for (const char* p = all; *p; ) {
        int n, used = 0;
        if (sscanf(p, "line %7d ........................................%n", &n, &used) == 1 && used == 53) { if (n != last + 1) { holes++; if (n < last) wrong++; } last = n; }
        else if (strstr(p, "are left out here") && strstr(p, "are left out here") < strchr(p, '\n')) told++;
        else if (strncmp(p, "[stderr]", 8) && strncmp(p, "one <home>\\x two <home>/y", 25)) wrong++;
        p = strchr(p, '\n');
        if (!p) { wrong++; break; }
        p++;
    }
    const int ok = got == len && len <= (3u << 20) && last == LINES - 1 && holes == 1 && told == 1 && !wrong && strstr(all, "one <home>\\x two <home>/y") && strstr(all, "line 0000000");
    if (!ok) { s_bad++; fprintf(stderr, "[FAIL] %zu bytes, last line %d, %d holes, %d told, %d wrong\n", len, last, holes, told, wrong); }
    fprintf(stderr, "[%s] the log's limit: %zu KB of about 10 MB kept\n", ok ? "ok" : "FAIL", len >> 10);
    ps3_stderr_relay_flush(1000);
    return s_bad != 0;
}
