/* A disk that is full, for the game's writes (ps3emu/host_write.h). The full disk is a file whose handle is exchanged for one that cannot be
 * written to: what the C library hands on fails, what it keeps does not.
 *   clang -std=gnu17 -O2 -D_CRT_SECURE_NO_WARNINGS engine/runtime/syscalls/tests/test_host_write.c -o t.exe && t.exe <an empty folder> */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <io.h>
#define dup2 _dup2
#define fileno _fileno
#else
#include <unistd.h>
#endif
#include "../../../include/ps3emu/host_write.h"

static int s_bad, s_done;
#define CHECK(x) do { s_done++; if (!(x)) { s_bad++; printf("line %d: %s\n", __LINE__, #x); } } while (0)
static char s_from[300000];
static char s_at[2][1024];

static long length(const char* at)
{
    FILE* f = fopen(at, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    const long n = ftell(f);
    fclose(f);
    return n;
}
/* -> what host_write says on a disk without room; *old: what fwrite alone says */
static size_t full(size_t bytes, size_t* old, size_t buffer)
{
    size_t n[2];
    for (int k = 0; k < 2; k++) {
        FILE *const f = fopen(s_at[0], "wb"), *const r = fopen(s_at[1], "rb");
        if (!f || !r || dup2(fileno(r), fileno(f))) { printf("cannot make the full disk\n"); exit(2); }
        if (buffer) setvbuf(f, NULL, _IOFBF, buffer);
        n[k] = k ? fwrite(s_from, 1, bytes, f) : host_write(f, s_from, bytes);
        fclose(f); fclose(r);
    }
    *old = n[1];
    return n[0];
}

int main(int argc, char** argv)
{
    if (argc < 2) return printf("test_host_write <an empty folder>\n"), 2;
    snprintf(s_at[0], sizeof s_at[0], "%s/a.bin", argv[1]); snprintf(s_at[1], sizeof s_at[1], "%s/b.bin", argv[1]);
    for (size_t i = 0; i < sizeof s_from; i++) s_from[i] = (char)(i * 7u);
    static const size_t sizes[] = { 0, 1, 100, 4095, 4096, 4097, 131072, 131072 + 5, 299999 };
    long all = 0;
    FILE* f = fopen(s_at[1], "wb");
    if (!f) return printf("cannot write there\n"), 2;
    for (size_t k = 0; k < sizeof sizes / sizeof *sizes; k++) { CHECK(host_write(f, s_from, sizes[k]) == sizes[k]); all += (long)sizes[k]; }
    fclose(f);
    CHECK(length(s_at[1]) == all);
    int unsaid = 0;
    for (size_t k = 0; k < sizeof sizes / sizeof *sizes; k++) {
        for (int keeps = 0; keeps < 2; keeps++) {       /* 1: all of it stays in the buffer, as the last bytes of any large write do */
            size_t old; const size_t n = full(sizes[k], &old, keeps ? 1u << 20 : 0);
            unsaid += sizes[k] >= 4096 && old == sizes[k];
            if (sizes[k] >= 4096) CHECK(n < sizes[k]);  /* (smaller ones are told with the next, as on any system with a buffer) */
            else CHECK(n == sizes[k]);
        }
    }
    remove(s_at[0]); remove(s_at[1]);
    printf("host_write: %d checks, %d failed; fwrite alone said nothing about %d of the large ones\n", s_done, s_bad, unsaid);
    return s_bad != 0;
}
