/* (hitch20) rsx_wtrack.c alone, on real memory: PS3RECOMP_WTRACK_ARM_MAX, the most protect calls in one frame.
 * argv[1]: the limit the environment holds (0 = none). Built and run by test_rsx_wtrack_win.py. */
#include "../rsx_wtrack.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
uint8_t* vm_base;
void (*g_vm_host_io_hook)(uint32_t ea, uint32_t len, int end);
void* g_active_ctx;
void ps3_sf_wtfault(uint64_t t) { (void)t; }
__declspec(thread) int ps3_sf_t_main; int g_ps3_sf_on;
uint32_t cellGcmResolveLocated(int l, uint32_t o) { (void)l; return o; }
void rsx_wt_totals(uint64_t* faults, uint64_t* arms);

static int bad;
#define CHECK(c, ...) do { if (!(c)) { bad++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define SPANS 1000u
static uint8_t* span(unsigned i) { return vm_base + 0x100000u + i * 0x5000u + 0x123u; }   /* its own 4 pages, one between */
#define LEN 0x3000u
static uint64_t arms(void) { uint64_t f, a; rsx_wt_totals(&f, &a); return a; }

/* rsx_wt_same with a writer and several askers: the place holds the content seq / 2 & 1 whenever seq is even */
static volatile LONG s_seq, s_stop, s_wrong, s_asked, s_untouched;
static uint8_t* s_place;
static uint8_t s_kept[2][0x1800];
static rsx_wt_seen s_note[2];                               /* shared by all askers, as a clip's is */
static DWORD WINAPI asker(void* arg)
{
    uint32_t r = 12345u + (uint32_t)(uintptr_t)arg;
    while (!s_stop) {
        r = r * 1664525u + 1013904223u;
        const int k = (int)(r >> 20 & 1u);
        const LONG a = InterlockedCompareExchange(&s_seq, 0, 0);
        const int same = rsx_wt_same(&s_note[k], s_place, s_kept[k], sizeof s_kept[k]);
        const LONG b = InterlockedCompareExchange(&s_seq, 0, 0);
        if (a != b || (a & 1)) continue;
        if ((same != 0) != ((a / 2 & 1) == k)) InterlockedIncrement(&s_wrong);
        InterlockedIncrement(&s_asked);
        if (same == 2) InterlockedIncrement(&s_untouched);
    }
    return 0;
}
static void same_test(uint32_t frame)
{
    static uint8_t kept[LEN];
    uint8_t* const p = vm_base + 0x3800000u + 0x40u;            /* a block of its own */
    rsx_wt_seen w; memset(&w, 0, sizeof w);
    memset(p, 7, LEN); memcpy(kept, p, LEN);
    unsigned until = 0;
    rsx_wt_frame(frame);
    for (; until < 50 && rsx_wt_same(&w, p, kept, LEN) == 1; until++) rsx_wt_frame(++frame);
    CHECK(until > 4 && until < 20, "watched after %u frames", until);
    for (int i = 0; i < 100; i++) { rsx_wt_frame(++frame); CHECK(rsx_wt_same(&w, p, kept, LEN) == 2, "it is not called untouched"); }
    p[LEN + 1] = 1;                                         /* beside it, on its last page */
    CHECK(rsx_wt_same(&w, p, kept, LEN) == 1, "a write beside it has to be looked at");
    p[LEN / 2] = 8;
    CHECK(rsx_wt_same(&w, p, kept, LEN) == 0, "other bytes were missed");
    p[LEN / 2] = 7;
    until = 0;
    for (; until < 50 && rsx_wt_same(&w, p, kept, LEN) == 1; until++) rsx_wt_frame(++frame);
    CHECK(until > 8 && until < 40, "watched again after %u frames", until);
    g_vm_host_io_hook((uint32_t)(p - vm_base) + 0x100u, 16, 0); p[0x100] = 9;
    CHECK(rsx_wt_same(&w, p, kept, LEN) == 0, "a kernel write was missed");
    g_vm_host_io_hook((uint32_t)(p - vm_base) + 0x100u, 16, 1);
    CHECK(rsx_wt_same(&w, p, kept, LEN) == 0, "a kernel write was missed after its end");
    { rsx_wt_seen o; memset(&o, 0, sizeof o); for (int i = 0; i < 30; i++) { rsx_wt_frame(++frame); CHECK(rsx_wt_same(&o, kept, kept, LEN) == 1, "memory that is not the guest's is compared"); } }

    s_place = vm_base + 0x3A00000u + 0x7F0u;
    for (int k = 0; k < 2; k++) for (unsigned i = 0; i < sizeof s_kept[k]; i++) s_kept[k][i] = (uint8_t)(i * 7u + (k && i % 97u == 5u));
    memcpy(s_place, s_kept[0], sizeof s_kept[0]);
    HANDLE t[3];
    for (int i = 0; i < 3; i++) t[i] = CreateThread(NULL, 0, asker, (void*)(uintptr_t)(i + 1), 0, NULL);
    uint32_t r = 99;
    LARGE_INTEGER q, a, b; QueryPerformanceFrequency(&q); QueryPerformanceCounter(&a);
    unsigned writes = 0;
    do {
        r = r * 1664525u + 1013904223u;
        for (uint32_t i = 0, n = r >> 22; i < n; i++) { rsx_wt_frame(++frame); for (int k = 0; k < 200; k++) YieldProcessor(); }
        const LONG was = InterlockedIncrement(&s_seq) - 1;
        const int to = (was / 2 + 1) & 1;
        if (r >> 21 & 1u) { const uint32_t ea = (uint32_t)(s_place - vm_base); g_vm_host_io_hook(ea, sizeof s_kept[0], 0); memcpy(s_place, s_kept[to], sizeof s_kept[0]); g_vm_host_io_hook(ea, sizeof s_kept[0], 1); }
        else for (unsigned i = 5; i < sizeof s_kept[0]; i += 97) s_place[i] = s_kept[to][i];
        InterlockedIncrement(&s_seq);
        writes++;
        QueryPerformanceCounter(&b);
    } while (b.QuadPart - a.QuadPart < q.QuadPart);
    s_stop = 1;
    WaitForMultipleObjects(3, t, TRUE, INFINITE);
    printf("one writer, three askers: %u changes, asked %ld times, %ld without a look, %ld wrong\n", writes, (long)s_asked, (long)s_untouched, (long)s_wrong);
    CHECK(!s_wrong && s_untouched > s_asked / 10, "wrong answers, or never without a look");
}

/* A page is written, watched anew and looked at in the same moment, as rsx_wt_same does it: the sum of the blocks kept by such a look must
 * not go on being right while the page can be written without a fault, or nothing written there is noticed any more */
static volatile LONG s_go, s_done;
static uint8_t* s_page;
static DWORD WINAPI page_writer(void* arg)
{
    (void)arg;
    for (LONG n = 1;; n++) {
        while (s_go < n) { if (s_go < 0) return 0; YieldProcessor(); }
        *(volatile uint8_t*)s_page = (uint8_t)n;
        InterlockedExchange(&s_done, n);
    }
}
static void again_test(uint32_t frame)
{
    s_page = vm_base + 0x3C00000u;
    HANDLE t = CreateThread(NULL, 0, page_writer, NULL, 0, NULL);
    LARGE_INTEGER q, a, b; QueryPerformanceFrequency(&q); QueryPerformanceCounter(&a);
    unsigned lost = 0, met = 0; LONG n = 0;
    do {
        uint64_t st = 0;
        rsx_wt_frame(frame += 1000);                            /* (it never rests) */
        rsx_wt_arm(s_page, 64, &st);
        InterlockedExchange(&s_go, ++n);
        uint32_t kept = 0;
        while (s_done < n) {
            uint64_t now = 0;
            st = 0;
            if (!rsx_wt_arm(s_page, 64, &st)) continue;
            const uint32_t sum = rsx_wt_blk_sum(s_page, 64);
            if (rsx_wt_query(s_page, 64, &now) && now == st) { kept = sum; met++; }
        }
        MEMORY_BASIC_INFORMATION m; VirtualQuery(s_page, &m, sizeof m);
        if (kept && kept == rsx_wt_blk_sum(s_page, 64) && m.Protect == PAGE_READWRITE) lost++;
        QueryPerformanceCounter(&b);
    } while (b.QuadPart - a.QuadPart < q.QuadPart);
    InterlockedExchange(&s_go, -1);
    WaitForSingleObject(t, INFINITE);
    printf("written and watched anew at once: %ld times (%u looks), %u pages lost\n", (long)n, met, lost);
    CHECK(!lost, "a page counts as watched and is not");
}

int main(int argc, char** argv)
{
    const unsigned lim = argc > 1 ? (unsigned)atoi(argv[1]) : 256u;
    vm_base = (uint8_t*)VirtualAlloc(NULL, 1ull << 32, MEM_RESERVE, PAGE_READWRITE);
    if (!vm_base || !VirtualAlloc(vm_base, 64u << 20, MEM_COMMIT, PAGE_READWRITE)) { printf("no memory\n"); return 2; }
    memset(vm_base, 1, 64u << 20);
    if (rsx_wt_mode() != 1) { printf("tracking is off\n"); return 2; }
    static uint64_t st[SPANS];
    static uint8_t ok[SPANS];
    unsigned left = SPANS, frames = 0;
    for (uint32_t f = 1; left && f < 100; f++, frames++) {
        rsx_wt_frame(f);
        const uint64_t a0 = arms();
        unsigned now = 0;
        for (unsigned i = 0; i < SPANS; i++) {
            if (ok[i]) {                                   /* armed in an earlier frame: still clean, no call */
                uint64_t s = 0;
                CHECK(rsx_wt_query(span(i), LEN, &s) && s == st[i], "span %u lost its protection", i);
                s = 0;
                CHECK(rsx_wt_arm(span(i), LEN, &s) == 1 && s == st[i], "span %u: protected pages need no room", i);
                continue;
            }
            st[i] = 0;
            ok[i] = (uint8_t)rsx_wt_arm(span(i), LEN, &st[i]);
            now += ok[i]; left -= ok[i];
            uint64_t s = 0;
            CHECK(rsx_wt_query(span(i), LEN, &s) == ok[i], "span %u: armed %d, but the query says otherwise", i, ok[i]);
        }
        const unsigned calls = (unsigned)(arms() - a0);
        if (lim) CHECK(calls <= lim, "%u calls in frame %u, the limit is %u", calls, f, lim);
        CHECK(calls == now, "%u calls for %u spans", calls, now);
    }
    CHECK(!left, "%u spans never armed", left);
    CHECK(frames == (lim ? (SPANS + lim - 1u) / lim : 1u), "%u frames", frames);
    /* a write is seen, by a store and by the kernel's bracket, whatever the room */
    { uint64_t s = 0; span(7)[5] = 9; CHECK(!rsx_wt_query(span(7), LEN, &s), "a store was missed"); }
    { uint64_t s = 0; g_vm_host_io_hook((uint32_t)(span(8) - vm_base), 16, 0); g_vm_host_io_hook((uint32_t)(span(8) - vm_base), 16, 1);
      CHECK(!rsx_wt_query(span(8), LEN, &s), "a kernel write was missed"); }
    /* the unwritten part of a span that found no room is not called clean, and the next frame arms the rest */
    rsx_wt_frame(500);
    for (unsigned i = 0; i < SPANS; i++) span(i)[LEN - 1u] = 3;      /* one page of every span */
    { uint64_t s = 0; unsigned n = 0;
      for (unsigned i = 0; i < SPANS; i++) { s = 0; n += (unsigned)rsx_wt_arm(span(i), LEN, &s); uint64_t q = 0; CHECK(!rsx_wt_query(span(i), LEN, &q) || q == s, "span %u", i); }
      CHECK(n >= (lim ? lim : SPANS) - 2u && n <= (lim ? lim + 2u : SPANS), "%u armed again", n); }
    /* the ring of written pages that the draw thread owns: after an overflow its slots hold old pages. A writer that has
     * taken its place and not written it yet must not be read as one of those (the page would stay owned for good) */
    { const uint32_t pg = 0x3000000u >> 12, oldp = 0x3400000u >> 12;
      __atomic_store_n(&g_rsx_wt_owned[oldp], 1, __ATOMIC_SEQ_CST);
      while (g_rsx_wt_dirty_head < 3u * RSX_WT_DIRTY_N / 2u) { g_vm_host_io_hook(oldp << 12, 16, 0); g_vm_host_io_hook(oldp << 12, 16, 1); }
      uint32_t tail = g_rsx_wt_dirty_head;                             /* overflow: the owner drops all it has and starts here */
      __atomic_store_n(&g_rsx_wt_owned[pg], 1, __ATOMIC_SEQ_CST);
      const uint32_t i = __atomic_fetch_add(&g_rsx_wt_dirty_head, 1u, __ATOMIC_SEQ_CST);   /* the writer's first step */
      CHECK(rsx_wt_dirty_take(i) == 0u, "a slot nobody has written in this lap was taken for one");
      __atomic_store_n(&g_rsx_wt_dirty[i & (RSX_WT_DIRTY_N - 1u)], (pg + 1u) | RSX_WT_DIRTY_LAP(i), __ATOMIC_RELEASE);   /* its second */
      CHECK(rsx_wt_dirty_take(i) == pg + 1u, "the entry was lost");
      tail = i + 1u;
      const uint32_t n0 = g_rsx_wt_dirty_head;
      g_vm_host_io_hook(pg << 12, 16, 0); g_vm_host_io_hook(pg << 12, 16, 1);              /* the tracker's own writer */
      CHECK(g_rsx_wt_dirty_head > n0, "a kernel write into an owned page was not noted");
      for (; tail != g_rsx_wt_dirty_head; tail++) CHECK(rsx_wt_dirty_take(tail) == pg + 1u, "entry %u is not the page written", tail); }
    /* what one call costs on this machine, one thread (more with every core that runs the game) */
    { LARGE_INTEGER q, a, b; DWORD old; QueryPerformanceFrequency(&q); QueryPerformanceCounter(&a);
      for (unsigned i = 0; i < 1000; i++) VirtualProtect(vm_base + 0x2000000u + i * 0x3000u, 0x2000, PAGE_READONLY, &old);
      QueryPerformanceCounter(&b);
      printf("limit %u: %u spans armed in %u frames; one VirtualProtect here, one thread: %.1f us\n", lim, SPANS, frames, (double)(b.QuadPart - a.QuadPart) * 1e3 / (double)q.QuadPart); }
    if (!lim || lim >= 64) same_test(2000);
    again_test(1000000);
    printf("%s\n", bad ? "FAILED" : "ok");
    return bad != 0;
}
