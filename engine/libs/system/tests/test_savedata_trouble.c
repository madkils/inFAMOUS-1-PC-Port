/* What a PC does to a save: files that other programs hold, for a moment and for good, folders that nobody may write to, names in
 * other letters and long ones, a game that is ended in the middle, broken files beside a save. In each case: what is there
 * afterwards, and is what the player is told true.
 * gcc -std=gnu17 -I include libs/system/tests/test_savedata_trouble.c -o t.exe -ladvapi32 && t.exe      (Windows)
 * t.exe only names: one part of it, by the name of its function.
 * Real files, real waiting, real processes; every step of a save one by one is test_savedata_cut's. */
#include "savedata_test.h"
#include "../cellSaveData.c"
#undef NDEBUG
#include <assert.h>
#include <process.h>
#include <sys/utime.h>
#include <aclapi.h>
#define SAVEDATA_TEST_STUBS
#include "savedata_test.h"

/* ---- the game (as in test_savedata_cut.c): ICON0.PNG, STATE, PARAM.SFO; a load reads STATE ---- */
#define PRE "BCUS98119_INFAMOUS_"
#define MIS "BCUS98119_INF1_MISSION_"
enum { SETLIST = 0x1000, SETBUF = 0x1100, PREFIX = 0x1200, BUF = 0x1400, NAME = 0x1800, FNAME = 0x1A00, LISTED = 0x2000, PARAM = 0x10000, STATEBUF = 0x20000, ICONBUF = 0x30000,
       ICON_BYTES = 50506, STATE_BYTES = 32768 };
static int saving, at, listed_n;
static void (*in_the_middle)(void);      /* what happens after a save began and before its first file */
static ps3_savedlg_entry shown[512];
#define G(x) ((void*)(uintptr_t)(x))
static void put(u32 ea, const char* s) { memcpy(vm_base + ea, s, strlen(s) + 1); }
static void file(u32 set, u32 op, u32 type, const char* n, u32 size, u32 buf) { put(FNAME, n); vm_write32(set, op); vm_write32(set + 8, type); vm_write32(set + 28, FNAME); vm_write32(set + 36, size); vm_write32(set + 40, size); vm_write32(set + 44, buf); }
static void guest(u32 opd, u64 cb, u64 get, u64 set, u64 a, u64 b, u64 c, u64 d, u64 e)
{
    (void)a; (void)b; (void)c; (void)d; (void)e;
    if (opd == 0x700) {
        const u32 n = vm_read32(get + 4);
        memcpy(vm_base + LISTED, vm_base + vm_read32(get + 8), n * 48);
        vm_write32(set + 0, 1); vm_write32(set + 8, n); vm_write32(set + 12, LISTED); vm_write32(set + 16, 0);
    } else if (opd == 0x800) {
        listed_n = (int)vm_read32(get + 4);
        if (!listed_n) { vm_write32(cb, 1); return; }
        memcpy(vm_base + NAME, vm_base + vm_read32(get + 8), 32); vm_write32(set, NAME);
    } else if (opd == 0xA00) { vm_write32(set, saving ? PARAM : 0); vm_write32(cb, 0); at = 0; if (saving && in_the_middle) in_the_middle(); }
    else if (opd == 0xB00) {
        vm_write32(cb, 0);
        if (!saving) { if (at++) vm_write32(cb, 1); else file((u32)set, CELL_SAVEDATA_FILEOP_READ, CELL_SAVEDATA_FILETYPE_NORMALFILE, "STATE", STATE_BYTES, STATEBUF); return; }
        if (at == 0) file((u32)set, CELL_SAVEDATA_FILEOP_WRITE, CELL_SAVEDATA_FILETYPE_CONTENT_ICON0, "", ICON_BYTES, ICONBUF);
        else if (at == 1) file((u32)set, CELL_SAVEDATA_FILEOP_WRITE, CELL_SAVEDATA_FILETYPE_NORMALFILE, "STATE", STATE_BYTES, STATEBUF);
        else vm_write32(cb, 1);
        at++;
    } else assert(0);
}
static int pick = -1;
static int show(const ps3_savedlg_request* rq, ps3_savedlg_answer* an)
{
    listed_n = rq->n; assert(rq->n <= 512); memcpy(shown, rq->entries, sizeof *shown * (size_t)rq->n);
    an->action = pick < 0 ? PS3_SAVEDLG_CANCEL : PS3_SAVEDLG_PICK; an->index = pick;
    return 1;
}
static s32 save_as(int slot, int value, const char* mission)
{
    char d[32]; snprintf(d, sizeof d, PRE "%d", slot); put(NAME, d);
    memset(vm_base + PARAM, 0, 1552); put(PARAM, "inFAMOUS"); put(PARAM + 128, mission);
    memset(vm_base + STATEBUF, value, STATE_BYTES); memset(vm_base + ICONBUF, value, ICON_BYTES);
    saving = 1; const s32 r = cellSaveDataAutoSave2(0, G(NAME), 0, G(SETBUF), G(0xA00), G(0xB00), 0, 0); saving = 0;
    return r;
}
static s32 save(int slot, int value) { return save_as(slot, value, "a mission"); }
static int value_of(s32 r)
{
    if (r != CELL_OK) return -1;
    for (int i = 1; i < STATE_BYTES; i++) if (vm_base[STATEBUF + i] != vm_base[STATEBUF]) return -1;
    return vm_base[STATEBUF] ? vm_base[STATEBUF] : -1;
}
static int start_loads(void)             /* what "Continue" loads; 0 = there is no save, -1 = an error or a broken one */
{
    memset(vm_base + STATEBUF, 0, STATE_BYTES); listed_n = 0;
    const s32 r = cellSaveDataListAutoLoad(0, 0, G(SETLIST), G(SETBUF), G(0x800), G(0xA00), G(0xB00), 0, 0);
    return listed_n ? value_of(r) : 0;
}
static int list_has(const char* dir)     /* what the player loads when he picks it in the list; 0 = it is not in it */
{
    g_ps3_savedlg.show = show; pick = -1;
    memset(vm_base + STATEBUF, 0, STATE_BYTES);
    cellSaveDataListLoad2(0, G(SETLIST), G(SETBUF), G(0x700), G(0xA00), G(0xB00), 0, 0);
    for (int i = 0; i < listed_n; i++) if (!strcmp(shown[i].dir, dir)) pick = i;
    int v = 0;
    if (pick >= 0) v = value_of(cellSaveDataListLoad2(0, G(SETLIST), G(SETBUF), G(0x700), G(0xA00), G(0xB00), 0, 0));
    pick = -1; g_ps3_savedlg.show = NULL;
    return v;
}
static char told[300];                   /* what the player was told last */
static void notice(const char* t, double s) { (void)s; snprintf(told, sizeof told, "%s", t); }
static void notice_may_come(void) { s_told_at = 0; told[0] = 0; }      /* (it comes once in ten seconds, for all the files of one save) */
static void new_case(const char* what) { fprintf(stderr, "%s\n", what); told[0] = 0; }
static void said(int want, const char* part)
{
    if (!!told[0] != want || (part && !strstr(told, part))) { fprintf(stderr, "the player is told \"%s\", not \"%s\"\n", told, want ? part ? part : "something" : ""); abort(); }
}
static const char* in_root(const char* rel) { static char p[4][1100]; static int k; k = (k + 1) & 3; snprintf(p[k], sizeof p[k], "%s\\%s", s_save_root, rel); return p[k]; }
static void write_file(const char* p, const void* b, size_t n) { t_inside(p); FILE* f = fopen(p, "wb"); assert(f); assert(fwrite(b, 1, n, f) == n); fclose(f); }
static void fresh(void) { t_remove_tree(s_save_root); assert(GetFileAttributesA(s_save_root) == INVALID_FILE_ATTRIBUTES); assert(!strncmp(s_save_root, t_root, strlen(t_root))); ensure_dirs(s_save_root); }

/* ---- another program ---- */
typedef struct { char path[1100]; DWORD share; int ms; HANDLE open; } holder;
static DWORD WINAPI let_go(LPVOID x) { holder* h = x; Sleep((DWORD)h->ms); CloseHandle(h->open); return 0; }
static HANDLE hold(holder* h, const char* path, DWORD share, int ms)      /* ms 0: until CloseHandle(h->open) */
{
    snprintf(h->path, sizeof h->path, "%s", path); h->share = share; h->ms = ms;
    h->open = CreateFileA(path, GENERIC_READ, share, NULL, OPEN_EXISTING, 0, NULL);
    assert(h->open != INVALID_HANDLE_VALUE);
    return ms ? CreateThread(NULL, 0, let_go, h, 0, NULL) : NULL;
}
static const struct { const char* n; DWORD share; } kShare[] = {
    { "nobody else", 0 }, { "others may read", FILE_SHARE_READ }, { "others may read and write", FILE_SHARE_READ | FILE_SHARE_WRITE },
    { "others may do anything", FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE } };
static const char* const kFile[] = { "STATE", "PARAM.SFO", "ICON0.PNG" };
static void held_for_a_moment(void)
{
    new_case("a file of the save is held for a second: it is saved, nothing is said");
    for (int f = 0; f < 3; f++) for (int s = 0; s < 4; s += f ? 3 : 1) {
        fresh(); assert(save(0, 11) == CELL_OK);
        char p[64]; snprintf(p, sizeof p, PRE "0\\%s", kFile[f]);
        holder h; HANDLE t = hold(&h, in_root(p), kShare[s].share, 1000);
        const s32 r = save(0, 55);
        WaitForSingleObject(t, INFINITE); CloseHandle(t);
        if (r != CELL_OK || start_loads() != 55) { fprintf(stderr, "%s, %s: %d, the start loads %d\n", kFile[f], kShare[s].n, (int)r, start_loads()); abort(); }
        said(0, NULL);
    }
    new_case("STATE is held for a second while it is loaded");
    { holder h; HANDLE t = hold(&h, in_root(PRE "0\\STATE"), 0, 1000); assert(start_loads() == 55); WaitForSingleObject(t, INFINITE); CloseHandle(t); }
}
static volatile int s_scan; static char s_scan_dir[1100];
static DWORD WINAPI scanner(LPVOID x)    /* looks into every file of the save as soon as it is there, for some milliseconds */
{
    (void)x; long n = 0;
    while (s_scan) {
        WIN32_FIND_DATAA fd; char p[1400]; snprintf(p, sizeof p, "%s\\*", s_scan_dir);
        HANDLE h = FindFirstFileA(p, &fd); if (h == INVALID_HANDLE_VALUE) { Sleep(1); continue; }
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            snprintf(p, sizeof p, "%s\\%s", s_scan_dir, fd.cFileName);
            HANDLE f = CreateFileA(p, GENERIC_READ, n % 3 ? FILE_SHARE_READ : 0, NULL, OPEN_EXISTING, 0, NULL);
            if (f != INVALID_HANDLE_VALUE) { n++; Sleep(5); CloseHandle(f); }
        } while (s_scan && FindNextFileA(h, &fd));
        FindClose(h);
    }
    return (DWORD)n;
}
static void one_after_another(void)
{
    new_case("saves right after another, while a scanner opens every file it sees");
    fresh(); assert(save(0, 1) == CELL_OK);
    snprintf(s_scan_dir, sizeof s_scan_dir, "%s", in_root(PRE "0")); s_scan = 1;
    HANDLE t = CreateThread(NULL, 0, scanner, NULL, 0, NULL);
    for (int i = 2; i < 30; i++) { const s32 r = save(0, i); if (r != CELL_OK) { fprintf(stderr, "save %d: 0x%08X\n", i, (unsigned)r); abort(); } }
    s_scan = 0; WaitForSingleObject(t, INFINITE); DWORD n; GetExitCodeThread(t, &n); CloseHandle(t);
    assert(start_loads() == 29); said(0, NULL); assert(n > 10);
    assert(save(1, 31) == CELL_OK && save(2, 32) == CELL_OK && save(1, 33) == CELL_OK);
    assert(list_has(PRE "0") == 29 && list_has(PRE "1") == 33 && list_has(PRE "2") == 32);
}
static void held_for_good(void)
{
    for (int f = 0; f < 3; f++) for (int s = 0; s < 4; s++) {
        char w[200]; snprintf(w, sizeof w, "%s is held for good, %s", kFile[f], kShare[s].n); new_case(w);
        fresh(); assert(save(0, 11) == CELL_OK && save(1, 22) == CELL_OK);
        char p[64]; snprintf(p, sizeof p, PRE "0\\%s", kFile[f]);
        const int tells = f == 0 && s < 2; if (tells) notice_may_come();
        told[0] = 0; holder h; hold(&h, in_root(p), kShare[s].share, 0);
        const ULONGLONG t0 = GetTickCount64(); const s32 r = save(0, 55); const int ms = (int)(GetTickCount64() - t0);
        CloseHandle(h.open);
        const int v = list_has(PRE "0"), one = list_has(PRE "1");
        const int can = s >= 2;                             /* who lets others write does not stop a save */
        if ((r == CELL_OK) != can || (r == CELL_OK && v != 55) || (r != CELL_OK && v != 11 && !(f == 1 && v == 55)) || one != 22 || ms > 6000) {
            fprintf(stderr, "    %d after %d ms, slot 0 gives %d, slot 1 %d\n", (int)r, ms, v, one); abort(); }
        if (tells) { said(1, "in use? The save before it is still there."); assert(v == 11); }
        assert(save(0, 66) == CELL_OK && start_loads() == 66);
    }
}

/* ---- places that cannot be written to ---- */
static void deny(const char* path, int on)      /* 0: as it was before */
{
    static PACL old; static PSECURITY_DESCRIPTOR sd;
    char me[256]; DWORD n = sizeof me; PACL now = NULL; EXPLICIT_ACCESSA e;
    t_inside(path);
    if (on) {
        assert(GetNamedSecurityInfoA(path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &old, NULL, &sd) == ERROR_SUCCESS && GetUserNameA(me, &n));
        memset(&e, 0, sizeof e); e.grfAccessPermissions = FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_DELETE_CHILD | DELETE; e.grfAccessMode = DENY_ACCESS; e.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
        e.Trustee.TrusteeForm = TRUSTEE_IS_NAME; e.Trustee.TrusteeType = TRUSTEE_IS_USER; e.Trustee.ptstrName = me;
        assert(SetEntriesInAclA(1, &e, old, &now) == ERROR_SUCCESS);
    }
    assert(SetNamedSecurityInfoA((char*)path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, on ? now : old, NULL) == ERROR_SUCCESS);
    if (on) LocalFree(now); else LocalFree(sd);
}
static void not_writable(void)
{
    new_case("a folder that nobody may write to");
    fresh(); assert(save(0, 11) == CELL_OK); notice_may_come();
    deny(s_save_root, 1);
    const s32 r = save(0, 55), r1 = save(3, 55); const int v = start_loads();
    deny(s_save_root, 0);
    assert(r != CELL_OK && r1 != CELL_OK && v == 11 && list_has(PRE "0") == 11 && !list_has(PRE "3"));
    said(1, "write protected, or in use? The save before it is still there.");
    assert(save(0, 66) == CELL_OK && start_loads() == 66);
    new_case("files that are read-only");
    for (int f = 0; f < 3; f++) { char p[64]; snprintf(p, sizeof p, PRE "0\\%s", kFile[f]); assert(SetFileAttributesA(in_root(p), FILE_ATTRIBUTE_READONLY)); }
    assert(save(0, 55) != CELL_OK && start_loads() == 66);
    new_case("the first save of all fails: nothing is there, and nobody is told that there is");
    fresh(); notice_may_come();
    deny(s_save_root, 1); const s32 r2 = save(1, 55); deny(s_save_root, 0);
    assert(r2 != CELL_OK && start_loads() == 0 && !dir_exists(in_root(PRE "1"))); said(1, "write protected"); assert(!strstr(told, "still there"));
}

/* ---- names ---- */
static void lives_in(const char* root)
{
    char was[1024]; snprintf(was, sizeof was, "%s", s_save_root); snprintf(s_save_root, sizeof s_save_root, "%s", root);
    ensure_dirs(s_save_root);
    assert(save_as(0, 11, "1. First") == CELL_OK && save_as(0, 55, "2. Second") == CELL_OK && save(10, 22) == CELL_OK);
    assert(list_has(PRE "0") == 55 && list_has(PRE "10") == 22 && list_has(MIS "1") == 11 && list_has(MIS "2") == 55);
    assert(savedata_delete_dir(PRE "10") && !list_has(PRE "10"));
    snprintf(s_save_root, sizeof s_save_root, "%s", was);
}
static void names(void)
{
    char p[1100];
    new_case("a folder with letters of this PC's code page");
    { wchar_t w[8] = L"M\u00FCll\u00E9"; char a[32]; BOOL lost = FALSE;
      if (WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, w, -1, a, sizeof a, NULL, GetACP() == CP_UTF8 ? NULL : &lost) && !lost) { snprintf(p, sizeof p, "%s\\%s\\s&v (1) [2]", t_root, a); lives_in(p); }
      else fprintf(stderr, "    (not on this code page)\n"); }
    new_case("a folder in other letters, by the plain name that the start script gives it");
    { wchar_t to[1100], link[1100], line[2400]; swprintf(to, 1100, L"%hs\\\u0639\u0644\u064A \u0418\u0432\u0430\u043D", t_root); swprintf(link, 1100, L"%hs\\plain", t_root);
      assert(CreateDirectoryW(to, NULL)); swprintf(line, 2400, L"mklink /J \"%ls\" \"%ls\" >nul", link, to); assert(_wsystem(line) == 0);
      snprintf(p, sizeof p, "%s\\plain\\savedata", t_root); lives_in(p);
      wchar_t f[1200]; swprintf(f, 1200, L"%ls\\savedata\\" PRE "0\\STATE", to); assert(GetFileAttributesW(f) != INVALID_FILE_ATTRIBUTES);
      t_remove_tree(p); RemoveDirectoryW(link); RemoveDirectoryW(to); }
    new_case("the longest folder that the start script lets through (140 letters)");
    { snprintf(p, sizeof p, "%s\\", t_root); size_t n = strlen(p); assert(n < 130); while (n < 140) { p[n] = n % 10 ? 'x' : '-'; n++; } p[n] = 0;
      strcat(p, "\\gamedata\\dev_hdd0\\home\\00000001\\savedata"); lives_in(p); }
    new_case("a path of more than 260 letters: no save, and the player is told why");
    { char deep[1000], was[1024]; snprintf(deep, sizeof deep, "%s\\", t_root); size_t n = strlen(deep); while (n < 225) { deep[n] = n % 40 ? 'y' : '\\'; n++; } deep[n] = 0;
      notice_may_come(); snprintf(was, sizeof was, "%s", s_save_root); snprintf(s_save_root, sizeof s_save_root, "%s", deep);
      ensure_dirs(deep); assert(dir_exists(deep)); assert(save(0, 55) != CELL_OK && start_loads() == 0); said(1, "too long");
      snprintf(s_save_root, sizeof s_save_root, "%s", was); }
}

/* ---- ended at any moment: another process saves without a pause and is killed ---- */
static char me[1100];
static void killed(void)
{
    new_case("the game is ended at any moment, 40 times, while it saves without a pause");
    fresh(); assert(save(0, 1) == CELL_OK);
    int last = 1, mid = 0;
    HANDLE map = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, 4096, NULL); assert(map);
    SetHandleInformation(map, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    volatile LONG* n = MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, 4096);      /* [0]: being written, [1]: the game was told it is saved */
    for (int i = 0; i < 40; i++) {
        char line[2600]; snprintf(line, sizeof line, "\"%s\" child \"%s\" %llu %d", me, s_save_root, (unsigned long long)(uintptr_t)map, last);
        STARTUPINFOA si; memset(&si, 0, sizeof si); si.cb = sizeof si; PROCESS_INFORMATION pi;
        n[0] = n[1] = 0;
        assert(CreateProcessA(me, line, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi));
        while (!n[1]) { assert(WaitForSingleObject(pi.hProcess, 0) == WAIT_TIMEOUT); Sleep(1); }
        Sleep((DWORD)(i * 7 % 23)); for (volatile int k = 0; k < i * 9973 % 200000; k++) {}
        TerminateProcess(pi.hProcess, 3); WaitForSingleObject(pi.hProcess, INFINITE); CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
        const int v = start_loads(), done = n[1], begun = n[0];
        if (v != done && v != begun) { fprintf(stderr, "    told: %d is saved, %d was being written; the start loads %d\n", done, begun, v); abort(); }
        mid += begun != done; last = v;
    }
    UnmapViewOfFile((void*)n); CloseHandle(map);
    fprintf(stderr, "    %d of them in the middle of a save\n", mid);
    assert(mid > 5);
}
static int child(char** a)
{
    volatile LONG* n = MapViewOfFile((HANDLE)(uintptr_t)strtoull(a[3], NULL, 10), FILE_MAP_ALL_ACCESS, 0, 0, 4096);
    snprintf(s_save_root, sizeof s_save_root, "%s", a[2]);
    for (int v = atoi(a[4]);;) { v = v % 250 + 1; n[0] = v; if (save(0, v) != CELL_OK) return 5; n[1] = v; }
}
/* The quit waits as cellSysutil.c does: until no save is on its way */
static DWORD WINAPI one_save(LPVOID x) { (void)x; save(0, 77); return 0; }
static void while_it_quits(void)
{
    new_case("a save while the game quits");
    fresh(); assert(save(0, 11) == CELL_OK);
    holder h; HANDLE t = hold(&h, in_root(PRE "0\\STATE"), 0, 500), s = CreateThread(NULL, 0, one_save, NULL, 0, NULL);
    Sleep(100); assert(ps3_savedata_busy());                 /* it is held up: the quit has to see it */
    int waited = 0; while (ps3_savedata_busy() && waited < 10000) { Sleep(50); waited += 50; }
    assert(waited < 3000); assert(start_loads() == 77);
    WaitForSingleObject(t, INFINITE); WaitForSingleObject(s, INFINITE); CloseHandle(t); CloseHandle(s);
}

/* ---- a drive that was away when the save began ---- */
static char s_away[1100];
static void it_is_back(void) { assert(MoveFileA(s_away, in_root(PRE "1"))); assert(SetFileAttributesA(in_root(PRE "1\\STATE"), FILE_ATTRIBUTE_READONLY)); }
static void drive_comes_back(void)
{
    new_case("the old save was not to be seen when a new one began, and that one failed: the old one stays");
    fresh(); assert(save(1, 11) == CELL_OK);
    snprintf(s_away, sizeof s_away, "%s\\away", t_root); assert(MoveFileA(in_root(PRE "1"), s_away));
    in_the_middle = it_is_back; const s32 r = save(1, 55); in_the_middle = NULL;
    assert(r != CELL_OK);
    const int v = list_has(PRE "1"); if (v != 11) { fprintf(stderr, "    the list gives %d\n", v); abort(); }
}

/* ---- the files beside a save, and its own list text ---- */
static void broken_beside(void)
{
    static const char* const name[] = { "PC.INI", "PC.JPG", "ICON0.PNG", "PARAM.SFO", "PARAM.PFD" };
    static char big[200000];
    for (int f = 0; f < 5; f++) {
        char w[100]; snprintf(w, sizeof w, "%s: empty, zeros, anything, a folder of that name, held", name[f]); new_case(w);
        for (int kind = 0; kind < 6; kind++) {
            fresh(); assert(save(0, 11) == CELL_OK && save(1, 22) == CELL_OK);
            struct _utimbuf old = { time(NULL) - 100, time(NULL) - 100 }; assert(_utime(in_root(PRE "0\\PARAM.SFO"), &old) == 0);
            char p[64]; snprintf(p, sizeof p, PRE "1\\%s", name[f]); const char* path = in_root(p); holder h; h.open = NULL;
            unsigned x = 12345u + (unsigned)f; for (size_t i = 0; i < sizeof big; i++) { x = x * 1103515245u + 12345u; big[i] = kind == 1 ? 0 : (char)(x >> 16); }
            if (kind == 5 && f == 3) memcpy(big, "\0PSF", 4);
            if (kind == 4) { if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) write_file(path, "x", 1); hold(&h, path, 0, 0); }
            else if (kind == 3) { remove(path); assert(_mkdir(path) == 0); }
            else write_file(path, big, kind == 0 ? 0 : kind == 1 ? 2000 : sizeof big);
            /* it is in the list and loads; the start takes the newest one */
            const int l = list_has(PRE "1"), l0 = list_has(PRE "0"), s = start_loads();
            if (h.open) CloseHandle(h.open);
            if (l != 22 || l0 != 11 || (s != 22 && s != 11)) { fprintf(stderr, "    kind %d: the list gives %d and %d, the start %d\n", kind, l, l0, s); abort(); }
            if (kind != 3) { const s32 r = save(1, 33); if (r != CELL_OK || list_has(PRE "1") != 33) { fprintf(stderr, "    kind %d: the next save 0x%08X\n", kind, (unsigned)r); abort(); } }
        }
    }
}

/* ---- the whole one beside a file (<file>.inf2-whole): it finishes what was cut short, and never comes back over a later save ---- */
static void aged(const char* path, int age) { struct _utimbuf t = { time(NULL) - age, time(NULL) - age }; assert(_utime(path, &t) == 0); }
static int beside(int first, int second, int age, int whole, int whole_age, int held)      /* STATE's two halves and its age; the whole one's -> what the start loads */
{
    static char b[STATE_BYTES];
    char path[1100], w[1100];
    fresh(); assert(save(0, 11) == CELL_OK);
    snprintf(path, sizeof path, "%s", in_root(PRE "0\\STATE")); snprintf(w, sizeof w, "%s" SAVE_WHOLE, path);
    memset(b, first, STATE_BYTES / 2); memset(b + STATE_BYTES / 2, second, STATE_BYTES / 2); write_file(path, b, sizeof b); aged(path, age);
    memset(b, whole, sizeof b); write_file(w, b, sizeof b); aged(w, whole_age);
    holder h; h.open = NULL;
    if (held) hold(&h, w, FILE_SHARE_READ | FILE_SHARE_WRITE, 0);
    const int v = start_loads(), again = start_loads(), left = GetFileAttributesA(w) != INVALID_FILE_ATTRIBUTES;
    if (h.open) CloseHandle(h.open);
    if (v != again || left != held) { fprintf(stderr, "    the start loads %d, then %d; the whole one is %s\n", v, again, left ? "there" : "gone"); abort(); }
    if (held) assert(start_loads() == v);
    return v;
}
static void older_beside(void)
{
    enum { HOUR = 3600 };
    new_case("a whole one is left over, and STATE is a later save: that one stays");
    { const int v = beside(66, 66, 0, 55, HOUR, 0); if (v != 66) { fprintf(stderr, "    the start loads %d, not 66\n", v); abort(); } }
    new_case("the same, and a program holds the one that is left over");
    { const int v = beside(66, 66, 0, 55, HOUR, 1); if (v != 66) { fprintf(stderr, "    the start loads %d, not 66\n", v); abort(); } }
    new_case("STATE was cut short: the whole one takes its place, whatever a copy made of the times");
    assert(beside(55, 11, 0, 55, 0, 0) == 55 && beside(55, 11, 0, 55, HOUR, 0) == 55 && beside(55, 11, HOUR, 55, 0, 0) == 55);
    new_case("nothing of STATE was written over yet, and half of its beginning");
    assert(beside(11, 11, HOUR, 55, 0, 0) == 55 && beside(11, 11, 0, 55, 5, 0) == 55);
}

/* ---- the missions' folders: the last number there is ---- */
static void mission_limit(void)
{
    new_case("a mission's save when the highest number is taken: no copy, nothing written over, the save itself is there");
    fresh(); assert(save_as(0, 11, "1. First") == CELL_OK && list_has(MIS "1") == 11);
    assert(MoveFileA(in_root(MIS "1"), in_root(MIS "99998")));
    assert(save_as(0, 12, "2. Second") == CELL_OK && list_has(MIS "99999") == 12 && list_has(MIS "99998") == 11);
    assert(save_as(0, 13, "3. Third") == CELL_OK && start_loads() == 13);
    assert(list_has(MIS "99999") == 12 && list_has(MIS "99998") == 11 && !list_has(MIS "100000") && !list_has(MIS "1"));
}

/* Most of the time is waiting: the parts run side by side, each in a process and a folder of its own */
static const struct { const char* n; void (*f)(void); } kPart[] = {
#define PART(f) { #f, f }
    PART(one_after_another), PART(held_for_a_moment), PART(killed), PART(while_it_quits), PART(drive_comes_back),
    PART(broken_beside), PART(older_beside), PART(mission_limit), PART(names), PART(held_for_good), PART(not_writable) };
enum { PARTS = sizeof kPart / sizeof *kPart };
static int all_of_it(void)
{
    intptr_t p[PARTS];
    int bad = 0;
    for (int i = 0; i < PARTS; i++) p[i] = _spawnl(_P_NOWAIT, me, "trouble", "only", kPart[i].n, NULL);
    for (int i = 0; i < PARTS; i++) { int code = 9; if (p[i] < 0 || _cwait(&code, p[i], 0) < 0 || code) { bad++; fprintf(stderr, "%s: WRONG\n", kPart[i].n); } }
    fprintf(stderr, bad ? "trouble: WRONG\n" : "trouble: all right\n");
    return bad != 0;
}
int main(int argc, char** argv)
{
    GetModuleFileNameA(NULL, me, sizeof me);
    if (argc == 1) return all_of_it();
    ppu_vm_size = 0x2800000; vm_base = calloc(1, ppu_vm_size);
    g_ps3_guest_caller = guest; g_ps3_savedlg.notice = notice;
    put(PREFIX, PRE); vm_write32(SETLIST + 8, PREFIX);
    vm_write32(SETBUF, 10); vm_write32(SETBUF + 4, 8); vm_write32(SETBUF + 32, 480); vm_write32(SETBUF + 36, BUF);
    freopen("NUL", "w", stdout);
    if (argc == 5 && !strcmp(argv[1], "child") && strstr(argv[2], "ps3recomp-savedata-trouble-")) return child(argv);
    snprintf(s_save_root, sizeof s_save_root, "%s\\savedata", t_folder("savedata-trouble")); ensure_dirs(s_save_root);
    int known = 0;
    for (int i = 0; i < PARTS; i++) if (argc == 3 && !strcmp(argv[1], "only") && !strcmp(argv[2], kPart[i].n)) { known = 1; kPart[i].f(); }
    t_folder_gone();
    return known ? 0 : 2;
}
