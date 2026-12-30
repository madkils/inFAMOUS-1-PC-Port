/* ps3_start_block.c -- the first lines of the log (ps3emu/ps3_start_block.h). Everything here is asked of the system, nothing is timed,
 * and nothing says whose PC it is: no names of the PC, its user or its folders. */
#include "ps3emu/ps3_start_block.h"
#include "ps3emu/ps3_cpu.h"
#include "ps3emu/ps3_title.h"
#include "../platform/host_place.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#  include <winreg.h>
#  include <process.h>
#  define own_pid() ((int)_getpid())
#  define environ _environ
#else
#  include <sys/utsname.h>
#  include <unistd.h>
#  ifdef __linux__
#    include <sys/sysinfo.h>
#  endif
#  define own_pid() ((int)getpid())
extern char** environ;
#endif

static void put_env(const char* name, const char* value)
{
#ifdef _WIN32
    _putenv_s(name, value);
#else
    setenv(name, value, 1);
#endif
}

/* ---- the system ---- */
#ifdef _WIN32
static int reg_text(const char* name, char* to, DWORD size)
{
    if (RegGetValueA(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", name, RRF_RT_REG_SZ, NULL, to, &size) != ERROR_SUCCESS) to[0] = 0;
    return to[0] != 0;
}
static void system_text(char* to, size_t size)
{
    typedef LONG (WINAPI *version_fn)(OSVERSIONINFOW*);
    typedef const char* (CDECL *wine_fn)(void);
    typedef void (CDECL *host_fn)(const char**, const char**);
    const HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    const version_fn version = nt ? (version_fn)(void*)GetProcAddress(nt, "RtlGetVersion") : NULL;      /* GetVersionEx says what the program was made for */
    const wine_fn wine = nt ? (wine_fn)(void*)GetProcAddress(nt, "wine_get_version") : NULL;
    const host_fn wine_host = nt ? (host_fn)(void*)GetProcAddress(nt, "wine_get_host_version") : NULL;
    OSVERSIONINFOW v;
    memset(&v, 0, sizeof v);
    v.dwOSVersionInfoSize = sizeof v;
    if (!version || version(&v)) { snprintf(to, size, "Windows (its version is not known)"); return; }
    char edition[64], name[32];
    DWORD fix = 0, n = sizeof fix;
    reg_text("EditionID", edition, sizeof edition);
    if (!strcmp(edition, "Core")) strcpy(edition, "Home");
    if (!strcmp(edition, "Professional")) strcpy(edition, "Pro");
    if (!reg_text("DisplayVersion", name, sizeof name)) reg_text("ReleaseId", name, sizeof name);
    if (RegGetValueA(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", "UBR", RRF_RT_REG_DWORD, NULL, &fix, &n) != ERROR_SUCCESS) fix = 0;
    char which[16];
    if (v.dwMajorVersion == 10) snprintf(which, sizeof which, "%d", v.dwBuildNumber >= 22000 ? 11 : 10);     /* 11 still calls itself 10.0 */
    else snprintf(which, sizeof which, "%lu.%lu", v.dwMajorVersion, v.dwMinorVersion);
    int k = snprintf(to, size, "Windows %s%s%s%s%s, build %lu.%lu", which, edition[0] ? " " : "", edition, name[0] ? " " : "", name, v.dwBuildNumber, fix);
    if (wine && k > 0 && (size_t)k < size) {
        const char *sys = "", *release = "";
        if (wine_host) wine_host(&sys, &release);
        snprintf(to + k, size - (size_t)k, " as %s %s shows it%s%s %s", getenv("STEAM_COMPAT_DATA_PATH") ? "Proton, Wine" : "Wine", wine(), sys[0] ? ", on " : "", sys, release);
    }
}
#else
/* one line of a small file, without its end; "" = not there */
static void first_line(const char* path, const char* begins, char* to, size_t size)
{
    char line[256];
    FILE* const f = fopen(path, "r");
    to[0] = 0;
    while (f && fgets(line, sizeof line, f)) {
        const size_t b = strlen(begins);
        if (strncmp(line, begins, b)) continue;
        char* s = line + b;
        s[strcspn(s, "\r\n")] = 0;
        const size_t n = strlen(s);
        if (n >= 2 && *s == '"' && s[n - 1] == '"') { s[n - 1] = 0; s++; }
        snprintf(to, size, "%s", s);
        break;
    }
    if (f) fclose(f);
}
static void system_text(char* to, size_t size)
{
    char name[128];
    struct utsname u;                   /* (nodename in it is the PC's name: not used) */
    if (uname(&u)) { snprintf(to, size, "not known"); return; }
    first_line("/etc/os-release", "PRETTY_NAME=", name, sizeof name);
    int k = snprintf(to, size, "%s, %s %s", name[0] ? name : "(no name)", u.sysname, u.release);
    if (k > 0 && (size_t)k < size && !access("/.flatpak-info", R_OK)) k += snprintf(to + k, size - (size_t)k, ", inside Flatpak");
    if (k > 0 && (size_t)k < size && getenv("PRESSURE_VESSEL_RUNTIME")) k += snprintf(to + k, size - (size_t)k, ", inside Steam's runtime");
    const char* const wl = getenv("WAYLAND_DISPLAY");
    const char* const x = getenv("DISPLAY");
    const char* const desk = getenv("XDG_CURRENT_DESKTOP");
    if (k > 0 && (size_t)k < size) snprintf(to + k, size - (size_t)k, ", %s%s%s", wl && *wl ? "Wayland" : x && *x ? "X11" : "no display", desk && *desk ? ", " : "", desk && *desk ? desk : "");
}
#endif

/* a Steam Deck and its like by the maker's name for the model; NULL = none of them */
static const char* handheld(void)
{
    const char* const e = getenv("SteamDeck");
#ifndef _WIN32
    char model[64];
    first_line("/sys/devices/virtual/dmi/id/product_name", "", model, sizeof model);
    if (!strcmp(model, "Jupiter")) return "Steam Deck (LCD)";
    if (!strcmp(model, "Galileo")) return "Steam Deck (OLED)";
#endif
    return e && *e == '1' ? "Steam Deck" : NULL;
}

/* ---- the memory, in MB ---- */
static void memory_text(char* to, size_t size)
{
    unsigned long long all = 0, left = 0, room = 0;
#ifdef _WIN32
    MEMORYSTATUSEX m;
    m.dwLength = sizeof m;
    if (GlobalMemoryStatusEx(&m)) { all = m.ullTotalPhys >> 20; left = m.ullAvailPhys >> 20; room = m.ullAvailPageFile >> 20; }
#elif defined(__linux__)
    struct sysinfo si;
    if (!sysinfo(&si)) {
        all = ((unsigned long long)si.totalram * si.mem_unit) >> 20;
        left = ((unsigned long long)si.freeram * si.mem_unit) >> 20;
        room = left + (((unsigned long long)si.freeswap * si.mem_unit) >> 20);
    }
    char kb[64];                        /* "free" leaves out what the system only keeps files in: a PC that has run for a day has next to none */
    first_line("/proc/meminfo", "MemAvailable:", kb, sizeof kb);
    if (kb[0]) { const unsigned long long more = strtoull(kb, NULL, 10) >> 10; room += more - left; left = more; }
#endif
    if (!all) { snprintf(to, size, "not known"); return; }
    snprintf(to, size, "%.1f GB, %.1f GB free; programs can still ask for %.1f GB (page file and all)", all / 1024.0, left / 1024.0, room / 1024.0);
}

static void processor_text(char* to, size_t size)
{
    const ps3_cpu_info* const c = ps3_cpu_get();
    const int fast = ps3_host_fast_cores(), slow = ps3_host_slow_cores();
    char cores[64], less[192] = "";
    if (slow) snprintf(cores, sizeof cores, "%d cores (%d fast, %d small)", fast + slow, fast, slow);
    else snprintf(cores, sizeof cores, "%d cores", ps3_host_cores());
    if (c->level < 3) snprintf(less, sizeof less, " (x86-64-v%d%s%s)", c->level, c->missing_v3[0] ? ", without " : ", PS3_CPU_LEVEL", c->missing_v3);
    snprintf(to, size, "%s, %s, %d threads, AVX2 %s%s", c->brand, cores, ps3_host_cpus(), ps3_host_avx2() ? "yes" : "no", less);
}

void ps3_start_block(const ps3_start_facts* f)
{
    char text[400], when[32] = "?";
    const char* const again = getenv("PS3_START_BLOCK_OF");
    if (again && atoi(again) == own_pid()) return;
    snprintf(text, sizeof text, "%d", own_pid());
    put_env("PS3_START_BLOCK_OF", text);

    const char* const nth = getenv("PS3_RESTARTED");
    const time_t now = time(NULL);
    struct tm tm;
#ifdef _WIN32
    if (!gmtime_s(&tm, &now)) strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", &tm);
#else
    if (gmtime_r(&now, &tm)) strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", &tm);
#endif
    fprintf(stderr, "[port] version: " PS3_TITLE_PORT " %s%s%s\n", f->version, f->what ? ", " : "", f->what ? f->what : "");
    fprintf(stderr, "[port] game: " PS3_TITLE_NAME ", %s (%s), program %s\n", f->edition[0] ? f->edition : "edition not known", f->title_id[0] ? f->title_id : "?", f->program[0] ? f->program : "?");
    fprintf(stderr, "[port] started: %s UTC%s%s\n", when, nth ? ", by the game itself, restart " : "", nth ? nth : "");
    system_text(text, sizeof text);
    const char* const hand = handheld();
    fprintf(stderr, "[port] system: %s%s%s\n", text, hand ? ", " : "", hand ? hand : "");
    processor_text(text, sizeof text);
    fprintf(stderr, "[port] processor: %s\n", text);
    memory_text(text, sizeof text);
    fprintf(stderr, "[port] memory: %s\n", text);
}

/* ---- the settings ---- */
/* what the launchers set at every start (tools/start_game.ps1, tools/start_linux.py) and the program tells itself */
static int is_ours(const char* name, size_t n)
{
    static const char* const k[] = {
        "PS3_VFS_ROOT", "PS3_HDD0_ROOT", "PS3_DEV_FLASH", "PS3_GAMEDATA_ROOT", "PS3_OVERLAY_INI", "PS3_INPUT_MAP", "PS3RECOMP_VK_SHADER_CACHE",
        "PS3_ARABIC_DIR", "PS3_TITLE", "PS3RECOMP_VK_WINDOW", "PS3RECOMP_VK_GUEST_PROGRAMS", "PS3_VERBOSE", "PS3_LAUNCHER_RESTART", "PS3_LAUNCHER_PID",
        "PS3_LAUNCHER_UPDATE", "PS3_LOG_MAX_MB", "PS3_UPDATE_BY", "PS3_UPDATE_DIR", "PS3_OVERLAY_DEFAULTS", "PS3_RESTARTED", "PS3_RESTART_WAIT_PID",
        "PS3_START_BLOCK_OF", "PS3_PORT_VERSION", "PS3_PREPARE_FD", "PS3_NO_MSGBOX", "PS3_STATIC_TLS_RETRY",
    };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) if (strlen(k[i]) == n && !memcmp(k[i], name, n)) return 1;
    return 0;
}
static int begins(const char* s, const char* with) { return !strncmp(s, with, strlen(with)); }
/* the value may name a person: a sound device is often called after its owner */
static int is_private(const char* name, size_t n)
{
    char b[64];
    snprintf(b, sizeof b, "%.*s", (int)(n < sizeof b ? n : sizeof b - 1), name);
    return strstr(b, "DEVICE") || strstr(b, "NICK") || strstr(b, "USER_NAME");
}
static int by_name(const void* a, const void* b) { return strcmp(*(const char* const*)a, *(const char* const*)b); }

void ps3_start_block_settings(void)
{
    enum { MOST = 160 };
    const char* set[MOST];
    int n = 0, more = 0;
    for (char** p = environ; p && *p; p++) {
        const char* const e = *p;
        const char* const eq = strchr(e, '=');
        if (!eq || !eq[1] || !(begins(e, "PS3_") || begins(e, "PS3RECOMP_") || begins(e, "GCM_") || begins(e, "RSX_") || begins(e, "SPU_") || begins(e, "PPU_"))) continue;
        if (is_ours(e, (size_t)(eq - e)) || begins(e, "GCM_INTERACTIVE=") || begins(e, "GCM_CREDENTIAL")) continue;      /* (git has a GCM of its own) */
        if (n < MOST) set[n++] = e; else more++;
    }
    qsort(set, (size_t)n, sizeof set[0], by_name);
    char line[6000];
    size_t at = 0;
    for (int i = 0; i < n; i++) {
        const char* const eq = strchr(set[i], '=');
        const size_t name = (size_t)(eq - set[i]);
        const char* const v = is_private(set[i], name) ? "<set>" : strpbrk(eq + 1, "/\\") ? "<a path>" : eq + 1;
        const int k = snprintf(line + at, sizeof line - at, "%s%.*s=%.60s", i ? ", " : "", (int)name, set[i], v);
        if (k < 0 || (size_t)k >= sizeof line - at) { line[at] = 0; more += n - i; break; }
        at += (size_t)k;
    }
    line[at] = 0;
    for (char* c = line; *c; c++) if ((unsigned char)*c < ' ') *c = ' ';
    fprintf(stderr, "[port] settings that were changed: %s", n ? line : "none");
    if (more) fprintf(stderr, " and %d more", more);
    fputc('\n', stderr);
}
