/* The port's own small files (ps3_small_file.h), and with it the controls' input.toml (pad_input_map.h): held by another program for a
 * second and for good, in a folder nobody may write to, empty, broken, cut short. What was in the file stays, or is replaced whole.
 * gcc -std=gnu17 -I include libs/system/tests/test_small_file.c -o t.exe && t.exe      (Windows; 5 s of waiting) */
#include "savedata_test.h"
#include "../../input/pad_input_map.h"
#undef NDEBUG
#include <assert.h>

static char s_file[1100], s_tmp[1100];
static void put_file(const char* p, const void* b, size_t n) { t_inside(p); FILE* f = fopen(p, "wb"); assert(f && fwrite(b, 1, n, f) == n); fclose(f); }
static size_t get_file(const char* p, char* b, size_t cap) { FILE* f = fopen(p, "rb"); if (!f) return (size_t)-1; const size_t n = fread(b, 1, cap - 1, f); b[n] = 0; fclose(f); return n; }
static int is(const char* want) { static char b[4096]; return get_file(s_file, b, sizeof b) == strlen(want) && !strcmp(b, want); }
static int gone(const char* p) { return GetFileAttributesA(p) == INVALID_FILE_ATTRIBUTES; }
static int put_new(const char* text, int tries) { FILE* f = fopen(s_tmp, "wb"); if (!f) return 0; fputs(text, f); return ps3_small_done(f, s_tmp, s_file, tries); }
static HANDLE hold(const char* p, DWORD share) { HANDLE h = CreateFileA(p, GENERIC_READ, share, NULL, OPEN_EXISTING, 0, NULL); assert(h != INVALID_HANDLE_VALUE); return h; }
static DWORD WINAPI let_go(LPVOID h) { Sleep(1000); CloseHandle((HANDLE)h); return 0; }
static void after_a_second(HANDLE h) { CloseHandle(CreateThread(NULL, 0, let_go, h, 0, NULL)); }

int main(void)
{
    static char big[2u << 20], back[2u << 20];
    int held;
    FILE* f;
    snprintf(s_file, sizeof s_file, "%s\\input.toml", t_folder("small-file"));
    snprintf(s_tmp, sizeof s_tmp, "%s.tmp", s_file);

    /* none there; one there */
    assert(!ps3_small_open(s_file, &held) && !held);
    assert(put_new("one", 1) && is("one") && gone(s_tmp));
    assert((f = ps3_small_open(s_file, &held)) && !held); fclose(f);

    /* held for a second: waited for */
    after_a_second(hold(s_file, 0)); assert((f = ps3_small_open(s_file, &held)) && !held); fclose(f);
    after_a_second(hold(s_file, FILE_SHARE_READ)); assert(put_new("two", 60) && is("two") && gone(s_tmp));

    /* held for good: said, and the old one stays */
    { HANDLE h = hold(s_file, 0); assert(!ps3_small_open(s_file, &held) && held); assert(!put_new("three", 3) && gone(s_tmp)); CloseHandle(h); assert(is("two")); }
    assert(SetFileAttributesA(s_file, FILE_ATTRIBUTE_READONLY)); assert(!put_new("three", 1) && gone(s_tmp) && is("two")); assert(SetFileAttributesA(s_file, FILE_ATTRIBUTE_NORMAL));

    /* the controls: a changed key, saved; then the file is held while the game starts, and while it saves */
    PadInputMap m, n;
    remove(s_file); assert(pim_load_file(&m, s_file, NULL) == 0);
    pim_rebind(&m, PIM_SEC_KEYBOARD, PIM_CROSS, 0x23); assert(pim_save_file(&m, s_file) && gone(s_tmp));
    const size_t size = get_file(s_file, big, sizeof big); assert(size > 100 && size < 100000);
    assert(pim_load_file(&n, s_file, NULL) == 1 && !memcmp(m.key, n.key, sizeof m.key));
    { HANDLE h = hold(s_file, 0); assert(pim_load_file(&n, s_file, NULL) == -1); assert(!pim_save_file(&n, s_file)); CloseHandle(h); }
    assert(get_file(s_file, back, sizeof back) == size && !memcmp(big, back, size) && gone(s_tmp));

    /* empty, zeros, anything, cut short at every length: it loads, and saves again */
    static char text[100000]; memcpy(text, big, size);
    unsigned x = 1;
    for (int kind = 0; kind < 6; kind++) {
        for (size_t i = 0; i < sizeof big; i++) { x = x * 1103515245u + 12345u; big[i] = kind == 1 ? 0 : kind == 5 ? "[]=\"\n #,"[x >> 16 & 7] : (char)(x >> 16); }
        put_file(s_file, big, kind == 0 ? 0 : kind == 3 ? sizeof big : 60000);
        assert(pim_load_file(&n, s_file, NULL) == 1);
        const int ok = pim_save_file(&m, s_file); assert(ok || kind == 3);      /* (over 1 MB: it is left alone) */
        if (ok && kind < 2) assert(pim_load_file(&n, s_file, NULL) == 1);
        if (ok && kind == 0) assert(!memcmp(m.key, n.key, sizeof m.key));
    }
    for (size_t cut = 0; cut < size; cut += 1 + cut / 40) { put_file(s_file, text, cut); assert(pim_load_file(&n, s_file, NULL) == 1); assert(pim_save_file(&m, s_file) && pim_load_file(&n, s_file, NULL) == 1); if (memcmp(m.key, n.key, sizeof m.key)) { fprintf(stderr, "cut at %u of %u: the keys do not come back\n", (unsigned)cut, (unsigned)size); return 1; } }
    t_folder_gone();
    fprintf(stderr, "small files: all right\n");
    return 0;
}
