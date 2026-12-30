/* A save that is cut short after every single step of its writing: what the next start loads, what the player's list shows.
 * gcc -std=gnu17 -I include libs/system/tests/test_savedata_cut.c -o cut.exe && cut.exe      (Windows)
 *
 * The writing runs in a process of its own that ends itself without a word (TerminateProcess: a kill) after its n-th step: a file
 * made, half of a write, all of it, brought to the disk, closed, renamed, copied. With "power" what was not brought to the
 * disk by then is zeros afterwards, as after a power cut. With "full" the disk is full from the n-th step on: every write after it
 * fails, and the game goes on. The save is the first inFAMOUS's: ICON0.PNG, STATE, then PARAM.SFO. */
#define T_QUICK
#include "savedata_test.h"
#include <sys/stat.h>
#include <errno.h>
#include <time.h>
#include <io.h>
#include <process.h>
#include <sys/utime.h>

/* ---- the steps ---- */
static int cut_at, step_n, power, refuse, full;     /* full: 1 writes fail from step cut_at on, 2 they do */
#define FULL() (full == 2)
        /* refuse: another program holds the old files. 1: no rename over them, 2: nobody may write to them either */
static struct { FILE* f; char path[1100]; int dirty; } t_open[16];
static void step(void)
{
    if (!cut_at || ++step_n != cut_at) return;
    if (full) { full = 2; return; }
    for (int i = 0; power && i < 16; i++) if (t_open[i].dirty) {
        FILE* f = fopen(t_open[i].path, "r+b");
        if (!f) continue;
        fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
        while (n-- > 0) fputc(0, f);
        fclose(f);
    }
    TerminateProcess(GetCurrentProcess(), 3);
}
static int t_slot(const char* path) { for (int i = 0; i < 16; i++) if (t_open[i].path[0] && !strcmp(t_open[i].path, path)) return i; for (int i = 0; i < 16; i++) if (!t_open[i].path[0]) return i; for (int i = 0; i < 16; i++) if (!t_open[i].f && !t_open[i].dirty) return i; fprintf(stderr, "cut: too many files\n"); exit(9); }
static FILE* t_fopen(const char* path, const char* mode)
{
    FILE* f = fopen(path, mode);
    if (!f || !strpbrk(mode, "wa+")) return f;
    setvbuf(f, NULL, _IONBF, 0);
    const int i = t_slot(path);
    t_open[i].f = f; t_open[i].dirty = 1; snprintf(t_open[i].path, sizeof t_open[i].path, "%s", path);
    step();
    return f;
}
static size_t t_fwrite(const void* b, size_t s, size_t n, FILE* f)
{
    const size_t all = s * n, half = all / 2;
    if (FULL()) return 0;
    size_t w = fwrite(b, 1, half, f); step();
    if (FULL()) return s ? w / s : 0;
    w += fwrite((const char*)b + half, 1, all - half, f); step();
    return s ? w / s : 0;
}
static int t_fclose(FILE* f) { int w = 0; for (int i = 0; i < 16; i++) if (t_open[i].f == f) { t_open[i].f = NULL; w = 1; } const int r = fclose(f); if (w) step(); return r; }
static HANDLE t_over; static int t_over_at;                /* a file that is written over as it stands */
static BOOL t_flush(HANDLE h)
{
    if (FULL()) { step(); SetLastError(ERROR_DISK_FULL); return FALSE; }
    const BOOL r = FlushFileBuffers(h);
    for (int i = 0; i < 16; i++) if (t_open[i].f && (HANDLE)_get_osfhandle(_fileno(t_open[i].f)) == h) t_open[i].dirty = 0;
    if (h == t_over) t_open[t_over_at].dirty = 0;
    step();
    return r;
}
static HANDLE t_create(const char* p, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES x, DWORD c, DWORD f, HANDLE t)
{
    if (refuse == 2) { SetLastError(ERROR_SHARING_VIOLATION); return INVALID_HANDLE_VALUE; }
    HANDLE h = CreateFileA(p, a, s, x, c, f, t);
    t_over = h; t_over_at = t_slot(p); snprintf(t_open[t_over_at].path, sizeof t_open[t_over_at].path, "%s", p);
    return h;
}
static BOOL t_write(HANDLE h, const void* b, DWORD n, DWORD* w, LPOVERLAPPED o)      /* (in two halves, so that half of one can be seen) */
{
    DWORD a = 0, c = 0;
    if (h != t_over) { fprintf(stderr, "cut: a write to a file that was not opened here\n"); exit(9); }
    if (FULL()) { SetLastError(ERROR_DISK_FULL); return FALSE; }
    t_open[t_over_at].dirty = 1;
    if (!WriteFile(h, b, n / 2, &a, o)) return FALSE;
    step();
    if (!WriteFile(h, (const char*)b + n / 2, n - n / 2, &c, o)) return FALSE;
    *w = a + c;
    step();
    return TRUE;
}
static BOOL t_move(const char* a, const char* b, DWORD how)
{
    if (refuse && _access(b, 0) == 0) { SetLastError(ERROR_ACCESS_DENIED); return FALSE; }
    if (!MoveFileExA(a, b, how)) return FALSE;
    const int i = t_slot(a);
    if (t_open[i].dirty) { t_open[i].dirty = 0; const int k = t_slot(b); t_open[k].dirty = 1; snprintf(t_open[k].path, sizeof t_open[k].path, "%s", b); }
    step();
    return TRUE;
}
static BOOL t_copy(const char* a, const char* b, BOOL no)      /* a mission's save, file by file */
{
    if (FULL()) return FALSE;
    const int i = t_slot(b); t_open[i].dirty = 1; snprintf(t_open[i].path, sizeof t_open[i].path, "%s", b);
    FILE *f = fopen(a, "rb"), *g = fopen(b, no ? "wbx" : "wb");
    if (!f || !g) { fprintf(stderr, "cut: cannot copy %s to %s\n", a, b); exit(9); }
    static char d[65536]; const size_t n = fread(d, 1, sizeof d, f);
    fwrite(d, 1, n / 2, g); fflush(g); step();
    fwrite(d + n / 2, 1, n - n / 2, g); fclose(g); fclose(f); step();
    return TRUE;
}
static int t_remove(const char* p) { const int r = remove(p); if (r == 0) step(); return r; }
static void t_sleep(DWORD ms) { (void)ms; }
#define fopen t_fopen
#define fwrite t_fwrite
#define fclose t_fclose
#define remove t_remove
#undef FlushFileBuffers
#define FlushFileBuffers t_flush
#define CreateFileA t_create
#define WriteFile t_write
#undef MoveFileExA
#define MoveFileExA t_move
#define CopyFileA t_copy
#undef Sleep
#define Sleep t_sleep
#include "../cellSaveData.c"
#undef NDEBUG
#include <assert.h>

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
int pc_bench_save_blocked(void) { return 0; }
void pc_guns_own_slot(const char* r, const char* d, int s) { (void)r; (void)d; (void)s; }
double pc_playtime(void) { return 0; }
int pc_save_parse(const void* b, unsigned n, struct pc_save_info* o) { (void)b; (void)n; memset(o, 0, sizeof *o); return 0; }
int pc_saveshot_get(unsigned char** j, unsigned* n) { (void)j; (void)n; return 0; }
void pc_saveshot_forget(void) {}
void ps3_hle_register_ctx(uint32_t n, const char* s, void (*f)(ppu_context*)) { (void)n; (void)s; (void)f; }
ps3_guest_caller_fn g_ps3_guest_caller;

/* ---- the game: what its callbacks do (measured in a run: ICON0.PNG 50,506 bytes, STATE 32,768) ---- */
#define PRE "BCUS98119_INFAMOUS_"
enum { SETLIST = 0x1000, SETBUF = 0x1100, PREFIX = 0x1200, BUF = 0x1400, NAME = 0x1800, FNAME = 0x1A00, LISTED = 0x2000, PARAM = 0x10000, STATEBUF = 0x20000, ICONBUF = 0x30000,
       ICON_BYTES = 50506, STATE_BYTES = 32768 };
static int saving, at, listed_n;
static ps3_savedlg_entry shown[512];
#define G(x) ((void*)(uintptr_t)(x))
static void put(u32 ea, const char* s) { memcpy(vm_base + ea, s, strlen(s) + 1); }
static void file(u32 set, u32 op, u32 type, const char* n, u32 size, u32 buf) { put(FNAME, n); vm_write32(set, op); vm_write32(set + 8, type); vm_write32(set + 28, FNAME); vm_write32(set + 36, size); vm_write32(set + 40, size); vm_write32(set + 44, buf); }
static void guest(u32 opd, u64 cb, u64 get, u64 set, u64 a, u64 b, u64 c, u64 d, u64 e)
{
    (void)a; (void)b; (void)c; (void)d; (void)e;
    if (opd == 0x700) {                                         /* the list: every save it is given */
        const u32 n = vm_read32(get + 4);
        memcpy(vm_base + LISTED, vm_base + vm_read32(get + 8), n * 48);
        vm_write32(set + 0, 1); vm_write32(set + 8, n); vm_write32(set + 12, LISTED); vm_write32(set + 16, 0);
    } else if (opd == 0x800) {                                  /* the start and "Continue": the first one */
        listed_n = (int)vm_read32(get + 4);
        if (!listed_n) { vm_write32(cb, 1); return; }
        memcpy(vm_base + NAME, vm_base + vm_read32(get + 8), 32); vm_write32(set, NAME);
    } else if (opd == 0xA00) { vm_write32(set, saving ? PARAM : 0); vm_write32(cb, 0); at = 0; }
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
static s32 save(int slot, int value)
{
    char d[32]; snprintf(d, sizeof d, PRE "%d", slot); put(NAME, d);
    memset(vm_base + PARAM, 0, 1552); put(PARAM, "inFAMOUS"); put(PARAM + 128, "a mission");
    memset(vm_base + STATEBUF, value, STATE_BYTES); memset(vm_base + ICONBUF, value, ICON_BYTES);
    saving = 1; const s32 r = cellSaveDataAutoSave2(0, G(NAME), 0, G(SETBUF), G(0xA00), G(0xB00), 0, 0); saving = 0;
    return r;
}
/* What a load gave: the value the whole of STATE has; 0 = there was nothing to load; -1 = an error or a broken one */
static int value_of(s32 r)
{
    if (r != CELL_OK) return -1;
    for (int i = 1; i < STATE_BYTES; i++) if (vm_base[STATEBUF + i] != vm_base[STATEBUF]) return -1;
    return vm_base[STATEBUF] ? vm_base[STATEBUF] : -1;
}
static int start_loads(void)
{
    memset(vm_base + STATEBUF, 0, STATE_BYTES); listed_n = 0;
    const s32 r = cellSaveDataListAutoLoad(0, 0, G(SETLIST), G(SETBUF), G(0x800), G(0xA00), G(0xB00), 0, 0);
    return listed_n ? value_of(r) : 0;
}
static int list_loads(int i)
{
    memset(vm_base + STATEBUF, 0, STATE_BYTES); pick = i;
    const s32 r = cellSaveDataListLoad2(0, G(SETLIST), G(SETBUF), G(0x700), G(0xA00), G(0xB00), 0, 0); pick = -1;
    return value_of(r);
}
static void old_as(int slot, int age)
{
    char f[1100]; snprintf(f, sizeof f, "%s/" PRE "%d/PARAM.SFO", s_save_root, slot);
    struct _utimbuf t = { time(NULL) - age, time(NULL) - age }; assert(_utime(f, &t) == 0);
}
static int left_over(int slot, const char* file);
static void nothing_left(int slot)
{
    static const char* const f[] = { "STATE", "ICON0.PNG", "PARAM.SFO", SIDE_INI, SIDE_JPG };
    static const char* const after[] = { SAVE_NEW, SAVE_WHOLE, ".tmp", ".new", ".new" SAVE_WHOLE };
    for (size_t i = 0; i < sizeof f / sizeof *f; i++) for (size_t k = 0; k < sizeof after / sizeof *after; k++) {
        char n[64]; snprintf(n, sizeof n, "%s%s", f[i], after[k]);
        if (left_over(slot, n)) { fprintf(stderr, "cut: %s is left in slot %d\n", n, slot); abort(); }
    }
}
static int left_over(int slot, const char* file)
{
    char f[1100]; snprintf(f, sizeof f, "%s/" PRE "%d/%s", s_save_root, slot, file);
    return _access(f, 0) == 0;
}

/* ---- a disk that is full from the n-th step on: the save fails, the one before stays, and the next one with room is whole ---- */
static int told; static void notice(const char* t, double s) { (void)t; (void)s; told++; }
static void clear(void);
static void full_disk(const char* what, int have, int slot, int ref)
{
    const int was = have ? 11 : 0;
    int n = 1, failed = 0;
    g_ps3_savedlg.notice = notice;
    for (;; n++) {
        clear(); cut_at = 0; full = 0;
        if (was) { assert(save(0, 11) == CELL_OK); old_as(0, 100); }
        step_n = 0; cut_at = n; full = 1; refuse = ref;
        const s32 r = save(slot, 55);
        const int hit = full == 2;
        cut_at = 0; full = 0; refuse = 0;
        const int v = start_loads();
        if (r == CELL_OK && v != 55) { fprintf(stderr, "%s, full from step %d: the game was told it is saved, the start loads %d\n", what, n, v); abort(); }
        if (r != CELL_OK && v != was && !(ref && v == 55)) { fprintf(stderr, "%s, full from step %d: the start loads %d, not %d\n", what, n, v, was); abort(); }
        if (!hit) { assert(r == CELL_OK); break; }
        if (r != CELL_OK) { failed++; assert(told); }         /* (said once in ten seconds) */
        assert(save(slot, 66) == CELL_OK && start_loads() == 66);
        nothing_left(slot);
    }
    g_ps3_savedlg.notice = NULL;
    fprintf(stderr, "%-58s full   %2d places: %2d saves failed\n", what, n - 1, failed);
}

/* ---- one way a save can be cut short, at every step ---- */
static char me[1100];                                     /* this program */
static int child(const char* root, int slot, int value, int cut, int pw, int ref, int hist)      /* value 0: only a start */
{
    char a[6][16]; snprintf(a[0], 16, "%d", slot); snprintf(a[1], 16, "%d", value); snprintf(a[2], 16, "%d", cut); snprintf(a[3], 16, "%d", pw); snprintf(a[4], 16, "%d", ref); snprintf(a[5], 16, "%d", hist);
    return (int)_spawnl(_P_WAIT, me, "cut", root, "child", a[0], a[1], a[2], a[3], a[4], a[5], NULL);
}
static void clear(void)                                   /* the slots, and the copies and missions the port keeps beside them */
{
    char p[1100]; WIN32_FIND_DATAA f; snprintf(p, sizeof p, "%s\\BCUS98119_*", s_save_root);
    const HANDLE h = FindFirstFileA(p, &f); if (h == INVALID_HANDLE_VALUE) return;
    do { snprintf(p, sizeof p, "%s\\%s", s_save_root, f.cFileName); dir_remove(p); assert(!dir_exists(p)); } while (FindNextFileA(h, &f));
    FindClose(h);
}
enum { SLOT0_OLD = 1, SLOT2 = 2, HALF1 = 4 };
static void scenario(const char* what, int have, int slot, int pw, int ref, int hist)      /* hist: a mission's save is made, too */
{
    const int was = have & SLOT0_OLD ? 11 : 0, other = have & SLOT2 ? 22 : 0;
    int cut = 1, code, got_new = 0, got_old = 0, nothing = 0;
    for (;; cut++) {
        clear();
        if (other) { assert(save(2, 22) == CELL_OK); old_as(2, 200); }
        if (was) { assert(save(0, 11) == CELL_OK); old_as(0, 100); }
        if (have & HALF1) assert(child(s_save_root, 1, 33, 7, 0, 0, 0) == 3);    /* another one that was cut short before */
        code = child(s_save_root, slot, 55, cut, pw, ref, hist);
        assert(code == 0 || code == 3);
        const int v = start_loads(), before = was ? was : other;
        if (code == 0) { assert(v == 55); break; }
        if (v == 55) got_new++; else if (v && v == before) got_old++; else if (!v && !before) nothing++;
        else { fprintf(stderr, "%s, cut after step %d: the start loads %d, not 55 and not %d\n", what, cut, v, before); abort(); }
        /* the list: every line of it can be loaded, and no whole save is missing */
        g_ps3_savedlg.show = show; pick = -1; list_loads(-1);
        const int n = before || v ? listed_n : 0; int seen_other = 0;
        for (int i = 0; i < n; i++) { const int x = list_loads(i); if (x <= 0) { fprintf(stderr, "%s, cut after step %d: line %d of the list (%s) gives %d\n", what, cut, i, shown[i].dir, x); abort(); } seen_other |= x == 22; }
        assert(!other || seen_other);
        g_ps3_savedlg.show = NULL;
        /* the next save into that slot is a whole one, and nothing of the half one is left */
        assert(save(slot, 66) == CELL_OK && start_loads() == 66);
        nothing_left(slot);
    }
    fprintf(stderr, "%-58s %-6s %2d cuts: the new one %2d, the one before %2d, none there %2d\n", what, pw ? "power" : "kill", cut - 1, got_new, got_old, nothing);
}
/* Cut short while it was written over in place, and once more, at every step, while the next start mends it */
static void mending(int pw)
{
    int cuts = 0, again = 0, code = 3;
    for (int cut = 1; code; cut++) {
        for (int n = 1, c2 = 3; c2; n++) {
            clear(); assert(save(0, 11) == CELL_OK); old_as(0, 100);
            if (!(code = child(s_save_root, 0, 55, cut, pw, 1, 0))) break;
            if (!left_over(0, "STATE" SAVE_WHOLE)) break;
            if (n == 1) { cuts++; refuse = 2; assert(start_loads() == 55); refuse = 0; }      /* held so that nothing can be mended: the whole one is read */
            c2 = child(s_save_root, 0, 0, n, pw, 1, 0);
            assert(c2 == 0 || c2 == 3); again += c2 == 3;
            assert(start_loads() == 55);
            assert(!left_over(0, "STATE" SAVE_WHOLE));
            assert(save(0, 66) == CELL_OK && start_loads() == 66);
        }
    }
    assert(cuts && again);
    fprintf(stderr, "%-58s %-6s %2d cuts, %d more while it is mended: the new one\n", "written over in place, then cut short again", pw ? "power" : "kill", cuts, again);
}

/* The ways are shared out between processes that run side by side, each with a folder of its own */
enum { WORKERS = 5 };
static int all_of_it(void)
{
    intptr_t p[WORKERS];
    int bad = 0;
    for (int i = 0; i < WORKERS; i++) { char w[8]; snprintf(w, sizeof w, "%d", i); p[i] = _spawnl(_P_NOWAIT, me, "cut", w, NULL); if (p[i] < 0) bad++; }
    for (int i = 0; i < WORKERS; i++) { int code = 9; if (p[i] >= 0 && (_cwait(&code, p[i], 0) < 0 || code)) bad++; }
    fprintf(stderr, bad ? "cut: WRONG, %d of %d processes failed\n" : "cut: all right\n", bad, WORKERS);
    return bad != 0;
}
int main(int argc, char** argv)
{
    GetModuleFileNameA(NULL, me, sizeof me);
    if (argc == 1) return all_of_it();
    const int worker = atoi(argv[1]);
    ppu_vm_size = 0x2800000; vm_base = calloc(1, ppu_vm_size);
    g_ps3_guest_caller = guest;
    put(PREFIX, PRE); vm_write32(SETLIST + 8, PREFIX);
    vm_write32(SETBUF, 10); vm_write32(SETBUF + 4, 8); vm_write32(SETBUF + 32, 480); vm_write32(SETBUF + 36, BUF);
    assert(argc == 2 || (argc == 9 && strstr(argv[1], "ps3recomp-savedata-cut-")));      /* the one that is cut short gets its parent's folder */
    snprintf(s_save_root, sizeof s_save_root, "%s", argc == 2 ? t_folder("savedata-cut") : argv[1]);
    freopen("NUL", "w", stdout);
    if (argc == 9) {
        cut_at = atoi(argv[5]); power = atoi(argv[6]); refuse = atoi(argv[7]);
        if (!atoi(argv[4])) { start_loads(); return 0; }
        _putenv_s("PS3_SAVE_HISTORY", argv[8]);
        return save(atoi(argv[3]), atoi(argv[4])) == CELL_OK ? 0 : 9;
    }
    _putenv_s("PS3_SAVE_HISTORY", "0");                       /* (the copies are half of the time; two of the ways below make them) */
    int k = 0;
#define MINE (k++ % WORKERS == worker)
    for (int pw = 0; pw < 2; pw++) {
        if (MINE) scenario("the first save of all, and its mission's", 0, 0, pw, 0, 1);
        if (MINE) scenario("a slot's first save, another save is there", SLOT2, 0, pw, 0, 0);
        if (MINE) scenario("only an autosave, written again", SLOT0_OLD, 0, pw, 0, 0);
        if (MINE) scenario("the autosave again, another save is there, its mission's", SLOT0_OLD | SLOT2, 0, pw, 0, 1);
        if (MINE) scenario("the autosave again, a half save beside it", SLOT0_OLD | HALF1, 0, pw, 0, 0);
        if (MINE) scenario("a slot that a cut left half, first save into it", SLOT0_OLD | HALF1, 1, pw, 0, 0);
        if (MINE) scenario("the old files are held open by another program", SLOT0_OLD | SLOT2, 0, pw, 1, 0);
        if (MINE) mending(pw);
    }
    if (MINE) full_disk("the first save of all", 0, 0, 0);
    if (MINE) full_disk("the autosave again", 1, 0, 0);
    if (MINE) full_disk("another slot's first save", 1, 1, 0);
    if (MINE) full_disk("the autosave again, its files held open", 1, 0, 1);
    t_folder_gone();
    return 0;
}
