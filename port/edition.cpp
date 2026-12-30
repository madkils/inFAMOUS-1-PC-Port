/* Which edition of the game this is, and where that one has the addresses that the engine uses (ps3emu/ps3_edition.h).
 *
 * edition.txt beside the program, which Setup writes for the player's copy (tools/edition.py, engine_file). A line each:
 *   title <title ID>            edition <its name>            program <the program's hash>
 *   at <address in the edition the port was made with> <the same here>      for every address the engine uses, or the file is not used
 *   off <part>                  a part of the port that this edition cannot have
 *   language <the name of its files> <name>
 * No file: the edition that the port was made with. */
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include "edition.h"
#include "ps3emu/ps3_edition.h"
#include "title_values.h"

#define NUMBER(a) a,
extern "C" { uint32_t ps3_ea[] = { PS3_EA_LIST(NUMBER) }; }
static const uint32_t kMade[] = { PS3_EA_LIST(NUMBER) };          /* in order */

static char s_title[16] = TITLE_ID, s_name[64] = TITLE_EDITION, s_program[64] = TITLE_PROGRAM, s_off[1024] = "|", s_wrong[160];
static char s_words[24][2][24];
static ps3_edition_language s_languages[25];

static void take(char* line)
{
    static int languages;
    line[strcspn(line, "\r\n")] = 0;
    char* rest = strchr(line, ' ');
    if (!rest || *line == '#') return;
    *rest++ = 0;
    const auto is = [line](const char* w) { return !strcmp(line, w); };
    if (is("title")) snprintf(s_title, sizeof s_title, "%s", rest);
    else if (is("edition")) snprintf(s_name, sizeof s_name, "%s", rest);
    else if (is("program")) snprintf(s_program, sizeof s_program, "%s", rest);
    else if (is("off")) { const size_t n = strlen(s_off); snprintf(s_off + n, sizeof s_off - n, "%s|", rest); }
    else if (is("language") && languages < 24) {
        char* name = strchr(rest, ' ');
        if (!name) return;
        *name++ = 0;
        snprintf(s_words[languages][0], 24, "%s", rest);
        snprintf(s_words[languages][1], 24, "%s", name);
        s_languages[languages] = { s_words[languages][0], s_words[languages][1] };
        languages++;
    }
}

static bool addresses(FILE* f)
{
    constexpr int kCount = PS3_EA_COUNT;
    static uint32_t here[kCount];
    static bool have[kCount];
    int found = 0, named = 0;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        unsigned made, now;
        if (sscanf(line, "at %x %x", &made, &now) != 2) { take(line); continue; }
        named++;
        int lo = 0, hi = kCount;
        while (lo < hi) { const int mid = (lo + hi) / 2; if (kMade[mid] < made) lo = mid + 1; else hi = mid; }
        if (lo == kCount || kMade[lo] != made || have[lo]) continue;
        here[lo] = now; have[lo] = true; found++;
    }
    if (!named) return true;                                      /* the same program under another title ID */
    if (found != kCount) {
        snprintf(s_wrong, sizeof s_wrong, "edition.txt has %d of the %d addresses that this version of the port needs", found, kCount);
        return false;
    }
    memcpy(ps3_ea, here, sizeof here);
    return true;
}

/* before the constructors of the other files, whose variables take their values from ps3_ea */
struct Early {
    Early()
    {
#ifdef _WIN32
        wchar_t path[1024];
        const DWORD n = GetModuleFileNameW(nullptr, path, 1000);
        wchar_t* slash = n && n < 1000 ? wcsrchr(path, L'\\') : nullptr;
        if (!slash) return;
        wcscpy(slash + 1, L"edition.txt");
        FILE* f = _wfopen(path, L"rb");
#else
        char path[4096];
        const ssize_t n = readlink("/proc/self/exe", path, sizeof path - 16);
        if (n <= 0) return;
        path[n] = 0;
        char* slash = strrchr(path, '/');
        if (!slash) return;
        strcpy(slash + 1, "edition.txt");
        FILE* f = fopen(path, "rb");
#endif
        if (!f) return;
        addresses(f);
        fclose(f);
    }
};
#ifdef _WIN32
#pragma init_seg(lib)
static Early s_early;
#else
static Early s_early __attribute__((init_priority(101)));
#endif

const char* ps3_edition_title(void) { return s_title; }
const char* ps3_edition_name(void) { return s_name; }
const char* ps3_edition_program(void) { return s_program; }
extern "C" const ps3_edition_language* ps3_edition_languages(void) { return s_languages[0].name ? s_languages : nullptr; }

extern "C" int ps3_edition_has(const char* part)
{
    char word[64];
    snprintf(word, sizeof word, "|%s|", part);
    return !strstr(s_off, word);
}

void ps3_edition_say(void)
{
    int moved = 0;
    for (int i = 0; i < PS3_EA_COUNT; i++) moved += ps3_ea[i] != kMade[i];
    std::string off;
    for (const char* p = s_off + 1; *p; p++) off += *p == '|' ? (p[1] ? ", " : "") : std::string(1, *p);
    fprintf(stderr, "[edition] %s: %d of %d addresses are elsewhere%s%s\n", s_title, moved, (int)PS3_EA_COUNT, off.empty() ? "" : "; left out: ", off.c_str());
    if (*s_wrong) fprintf(stderr, "[edition] %s\n", s_wrong);
}

bool ps3_edition_fits(const uint8_t* policy_module)
{
    uint64_t h = 0xCBF29CE484222325ull;
    for (uint32_t i = 0; i < TITLE_PM_SIZE; i++) h = (h ^ policy_module[i]) * 0x100000001B3ull;
    return !*s_wrong && h == TITLE_PM_FNV;
}
