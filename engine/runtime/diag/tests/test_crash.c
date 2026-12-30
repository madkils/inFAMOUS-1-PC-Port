/* ps3_crash.c without the game: each fault made on purpose has to leave a crash.txt that says what and where, and the fault's own exit code.
 *   clang -std=gnu17 -O2 -g -D_CRT_SECURE_NO_WARNINGS -Iengine/include engine/runtime/diag/tests/test_crash.c -o t.exe && t.exe <an empty folder> */
#include "../ps3_crash.c"

uint8_t* vm_base;
static char s_dir[600];
int ps3_savedata_busy(void) { return 0; }
void ps3_stderr_relay_flush(unsigned ms) { (void)ms; }
int ps3_problems_text(char* to, int size) { return snprintf(to, (size_t)size, "[problems] none\n"); }
uint32_t ppu_function_of(uintptr_t code) { (void)code; return 0; }
void ppu_crash_where(char* to, int size) { snprintf(to, (size_t)size, "a thread of the port"); }
const char* ps3_stopped_dir_get(void) { return s_dir; }

static int one(const char* self, const char* what, DWORD code, const char* says)
{
    char line[1400], file[700], text[8192];
    STARTUPINFOA si = { .cb = sizeof si };
    PROCESS_INFORMATION pi;
    DWORD got = 0;
    snprintf(line, sizeof line, "%s:0", what);
    SetEnvironmentVariableA("PS3_CRASH_TEST", line);
    snprintf(line, sizeof line, "\"%s\" \"%s\" child", self, s_dir);
    if (!CreateProcessA(self, line, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) return 1;
    const DWORD w = WaitForSingleObject(pi.hProcess, 20000);
    GetExitCodeProcess(pi.hProcess, &got);
    if (w) TerminateProcess(pi.hProcess, 1);
    snprintf(file, sizeof file, "%s/crash.txt", s_dir);
    FILE* const f = fopen(file, "rb");
    const size_t n = f ? fread(text, 1, sizeof text - 1, f) : 0;
    text[n] = 0;
    if (f) fclose(f);
    char user[128] = "";
    GetEnvironmentVariableA("USERPROFILE", user, sizeof user);
    const int ok = !w && got == code && strstr(text, says) && strstr(text, "the calls that led there") && strstr(text, "files in the process") && strstr(text, "[problems] none") &&
                   (!user[0] || !strstr(text, user));
    printf("[%s] %-6s exit %08lX, %u bytes\n", ok ? "ok" : "FAIL", what, got, (unsigned)n);
    return !ok;
}
int main(int argc, char** argv)
{
    char self[MAX_PATH];
    if (argc < 2) return 2;
    snprintf(s_dir, sizeof s_dir, "%s", argv[1]);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    if (argc > 2) { ps3_crash_arm(); Sleep(15000); return 0; }
    GetModuleFileNameA(NULL, self, sizeof self);
    return one(self, "read", 0xC0000005u, "reading 0000000000001234") + one(self, "write", 0xC0000005u, "writing 0000000000001234") +
           one(self, "run", 0xC0000005u, "running 0000000000001234") + one(self, "stack", 0xC00000FDu, "no stack left") + one(self, "abort", 0xC0000409u, "gave up");
}
