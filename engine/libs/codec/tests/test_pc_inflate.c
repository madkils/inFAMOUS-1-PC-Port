/* pc_inflate.c against every block of the archives named on the command line (PSARC, zlib): each must give its size and its checksum.
 * Then the same blocks damaged at random places, with a page nobody may touch right behind the input and the output: any answer
 * is fine, a fault is not.
 *   clang -O2 -msse4.2 -o test_pc_inflate test_pc_inflate.c ../pc_inflate.c && ./test_pc_inflate <file.psarc>...
 */
#include "../../../include/ps3emu/pc_inflate.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

static uint64_t be(const uint8_t* p, int n) { uint64_t v = 0; while (n--) v = v << 8 | *p++; return v; }
static double now(void) { LARGE_INTEGER a, f; QueryPerformanceCounter(&a); QueryPerformanceFrequency(&f); return (double)a.QuadPart / (double)f.QuadPart; }
static uint8_t* guarded(size_t n, uint8_t** end)            /* n bytes that end where a page without access begins */
{
    const size_t all = (n + 4095) & ~(size_t)4095;
    uint8_t* p = VirtualAlloc(NULL, all + 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    DWORD was;
    VirtualProtect(p + all, 4096, PAGE_NOACCESS, &was);
    *end = p + all;
    return p;
}

int main(int argc, char** argv)
{
    uint8_t *in_end, *out_end;
    guarded(1 << 17, &in_end); guarded(1 << 16, &out_end);
    uint64_t blocks = 0, bad = 0, raw = 0, bytes = 0, hurt = 0, passed = 0;
    double t = 0, best = 0;
    srand(1);
    for (int a = 1; a < argc; a++) {
        FILE* f = fopen(argv[a], "rb");
        if (!f) { printf("cannot open %s\n", argv[a]); return 1; }
        uint8_t h[32];
        if (fread(h, 1, 32, f) != 32 || memcmp(h, "PSAR", 4) || memcmp(h + 8, "zlib", 4)) { printf("%s: no zlib PSARC\n", argv[a]); return 1; }
        const uint32_t toc_n = (uint32_t)be(h + 12, 4) - 32, es = (uint32_t)be(h + 16, 4), n = (uint32_t)be(h + 20, 4), bs = (uint32_t)be(h + 24, 4);
        uint8_t* toc = malloc(toc_n); if (fread(toc, 1, toc_n, f) != toc_n) return 1;
        const uint8_t* tab = toc + (size_t)es * n;
        for (uint32_t i = 0; i < n; i++) {
            const uint8_t* e = toc + (size_t)es * i;
            uint64_t len = be(e + 20, 5), at = be(e + 25, 5); uint32_t b = (uint32_t)be(e + 16, 4);
            _fseeki64(f, (long long)at, SEEK_SET);
            for (; len; b++) {
                const uint32_t want = len < bs ? (uint32_t)len : bs, v = (uint32_t)be(tab + 2 * b, 2), size = v ? v : 65536;
                uint8_t *in = in_end - size, *out = out_end - want;
                if (fread(in, 1, size, f) != size) { printf("short read\n"); return 1; }
                len -= want; blocks++;
                if (!v || (len == 0 && v == want)) { raw++; continue; }
                const double t0 = now();
                int ok = pc_inflate_zlib(in, size, out, want, 0);
                t += now() - t0; bytes += want;
                if (ok) ok = pc_inflate_zlib(in, size, out, want, 1);
                if (!ok) { if (bad++ < 5) printf("block %u of file %u: wrong\n", b, i); continue; }
                if (blocks % 4 == 0)
                    for (int k = 0; k < 4; k++) {
                        const uint32_t p = 2 + (uint32_t)(((uint32_t)rand() << 15 | (uint32_t)rand()) % (k & 1 ? size - 2 : size < 300 ? size - 2 : 298));
                        const uint8_t was = in[p];
                        in[p] ^= (uint8_t)(1 << (rand() & 7));
                        hurt++; passed += pc_inflate_zlib(in, size, out, want, 0);
                        const uint32_t cut = (uint32_t)rand() % size;   /* and cut off: the rest ends at the guard */
                        memmove(in + cut, in, size - cut);
                        hurt++; passed += pc_inflate_zlib(in + cut, size - cut, out, want, 0);
                        if (k == 3) break;
                        in[p] = was;                                    /* (what follows is damaged anyway) */
                    }
            }
        }
        fclose(f); free(toc);
    }
    (void)best;
    printf("%llu blocks: %llu packed, %llu wrong, %llu stored as they are; %.0f MB in %.3f s = %.0f MB/s | damaged %llu, of them read without a complaint %llu\n",
           (unsigned long long)blocks, (unsigned long long)(blocks - raw), (unsigned long long)bad, (unsigned long long)raw, bytes / 1048576.0, t,
           bytes / 1048576.0 / t, (unsigned long long)hurt, (unsigned long long)passed);
    return bad != 0;
}
