/* savedata_test.h -- what the tests of the save code share: a folder of their own, and (after cellSaveData.c, with
 * SAVEDATA_TEST_STUBS) the engine's parts that they do without.
 *
 * A test writes and deletes only in the folder that it has made itself in this run: t_folder ends the test when the folder is
 * there already, and t_inside ends it before anything outside of it is touched. No test takes a folder from its command line.
 *
 * T_QUICK, before the include: nothing is really brought to the disk and nobody waits for a file that is held. What a power cut
 * would leave is test_savedata_cut's, which follows the calls; real waiting is test_savedata_trouble's. */
#ifndef SAVEDATA_TEST_H
#define SAVEDATA_TEST_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#include <direct.h>
#ifdef T_QUICK
static BOOL t_no_flush(HANDLE h) { (void)h; return TRUE; }
static BOOL t_quick_move(const char* a, const char* b, DWORD how) { return MoveFileExA(a, b, how & ~(DWORD)MOVEFILE_WRITE_THROUGH); }
static void t_no_sleep(DWORD ms) { (void)ms; SwitchToThread(); }
#define FlushFileBuffers t_no_flush
#define MoveFileExA t_quick_move
#define Sleep t_no_sleep
#endif
#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#undef st_atime          /* names of the console's own members, too (cellSaveData.h) */
#undef st_mtime
#undef st_ctime
#endif

static char t_root[700];
static void t_end(const char* why, const char* what) { fprintf(stderr, "test: %s: %s\n", why, what); exit(9); }
static void t_inside(const char* p)
{
    const size_t n = strlen(t_root);
    if (!n || strncmp(p, t_root, n) || (p[n] && p[n] != '/' && p[n] != '\\') || strstr(p, "..")) t_end("outside of the test's own folder", p);
}
static const char* t_folder(const char* name)
{
#ifdef _WIN32
    char tmp[MAX_PATH];
    if (!GetTempPathA(sizeof tmp, tmp)) t_end("no temporary folder", "");
    snprintf(t_root, sizeof t_root, "%sps3recomp-%s-%lu", tmp, name, (unsigned long)GetCurrentProcessId());
    if (_mkdir(t_root) != 0) t_end("not a new folder", t_root);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);      /* a failed assert ends the test, no window asks */
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#else
    snprintf(t_root, sizeof t_root, "/tmp/ps3recomp-%s-XXXXXX", name);
    if (!mkdtemp(t_root)) t_end("not a new folder", t_root);
#endif
    return t_root;
}
/* A folder in the test's own, with everything in it */
static void t_remove_tree(const char* dir)
{
    char p[1400];
    t_inside(dir);
#ifdef _WIN32
    WIN32_FIND_DATAA fd;
    snprintf(p, sizeof p, "%s\\*", dir);
    const HANDLE h = FindFirstFileA(p, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
        snprintf(p, sizeof p, "%s\\%s", dir, fd.cFileName);
        SetFileAttributesA(p, FILE_ATTRIBUTE_NORMAL);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) t_remove_tree(p); else DeleteFileA(p);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    RemoveDirectoryA(dir);
#else
    DIR* d = opendir(dir);
    if (!d) return;
    for (struct dirent* e; (e = readdir(d)) != NULL;) {
        struct stat st;
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        if (lstat(p, &st) == 0 && S_ISDIR(st.st_mode)) t_remove_tree(p); else unlink(p);
    }
    closedir(d);
    rmdir(dir);
#endif
}
static void t_folder_gone(void)
{
    t_remove_tree(t_root);
#ifdef _WIN32
    if (GetFileAttributesA(t_root) != INVALID_FILE_ATTRIBUTES) t_end("could not be removed", t_root);
#endif
}
#endif

#if defined(SAVEDATA_TEST_STUBS) && !defined(SAVEDATA_TEST_STUBBED)
#define SAVEDATA_TEST_STUBBED
uint8_t* vm_base;
void (*g_vm_host_io_hook)(uint32_t ea, uint32_t len, int end);
uint32_t ppu_vm_size;
int g_resv_store_active;
uint32_t g_ww_lo, g_ww_hi;
void ppu_resv_break_store(uint64_t ea) { (void)ea; }
void ps3_ww_report_inline(uint32_t a, uint64_t v, int w) { (void)a; (void)v; (void)w; }
int spu_coh_is_reserved(uint32_t a) { (void)a; return 0; }
void spu_coh_notify_write(uint32_t a) { (void)a; }
void spu_lockline_lock(void) {}
void spu_lockline_unlock(void) {}
void spu_lockline_lock_mask(uint64_t m) { (void)m; }
void spu_lockline_unlock_mask(uint64_t m) { (void)m; }
void spu_coh_notify_write_from_ppu(uint32_t a) { (void)a; }
uint64_t spu_lockline_mask_range(uint32_t a, uint32_t n) { (void)a; (void)n; return 0; }
void pc_guns_own_slot(const char* r, const char* d, int n) { (void)r; (void)d; (void)n; }
int pc_bench_save_blocked(void) { return 0; }
double pc_playtime(void) { return 0.0; }
int pc_save_parse(const void* b, unsigned n, pc_save_info* o) { (void)b; (void)n; memset(o, 0, sizeof *o); return 0; }
int pc_saveshot_get(unsigned char** j, unsigned* n) { (void)j; (void)n; return 0; }
void pc_saveshot_forget(void) {}
void ps3_hle_register_ctx(uint32_t n, const char* s, void (*f)(ppu_context*)) { (void)n; (void)s; (void)f; }
ps3_guest_caller_fn g_ps3_guest_caller;
#endif
