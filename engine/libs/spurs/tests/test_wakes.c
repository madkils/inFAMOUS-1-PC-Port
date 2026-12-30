/* The job dispatcher (wws_dispatch.c) and the wait for its jobs (../../game/pc_line_wait.c) with real threads: is a wake-up lost, is a job
 * done twice or never? Everything around them is a stand-in: the line's lock, the jobs (they count and burn time), the logs.
 *
 *   test_wakes.exe [seconds] [seed]          random bursts, cells and pauses. The 50 ms after which a sleeper looks by itself are ten minutes
 *                                            here: a job nobody was woken for lies there, and after 3 s the test says so and ends with 1
 *   test_wakes.exe bench [pictures] [mask]   bursts like the game's in a picture: how long the picture takes, what the calls that wake cost
 * The dispatcher's switches (PS3_PC_WAKES, PS3_NATIVE_JOBS_WAKE, ...) count here, too. Four threads: the game's and three for the jobs
 * (bench: two, and one that stands for the drawing). Three jobs' managers; a third of the bursts waits behind a cell another job opens.
 *
 *   clang-cl /O2 /MT /DPS3_TITLE_INF2=0 /DWWS_NET_MS=600000 -D_CRT_SECURE_NO_WARNINGS /I engine/include /I engine/runtime/ppu test_wakes.c ../../game/pc_line_wait.c */
#include <stdint.h>
static void here(void);
#define WWS_HERE() here()
#include "../wws_dispatch.c"
#ifdef _WIN32
#pragma comment(lib, "winmm.lib")
#include <mmsystem.h>
#endif

/* Where the order of two steps counts, a thread waits now and then: a hole of a few nanoseconds would hardly ever be met otherwise */
static int s_pauses;
static void here(void)
{
    static __declspec(thread) uint32_t x;
    if (!s_pauses) return;
    if (!x) x = (uint32_t)__rdtsc() | 1u;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    if (x & 15) return;
    const uint64_t end = __rdtsc() + ((x >> 8) % ((x & 0xF0) ? 9000u : 200000u));      /* up to 3 us, one in 16 up to 60 */
    while (__rdtsc() < end) CPU_PAUSE();
}

/* ---- stand-ins ---- */
uint8_t* vm_base;
wws_pm_layout g_wws_pm;
volatile int g_spu_jobrec_mode;
uint32_t g_ps3_host_main_tid;
static uint32_t s_waiters;
uint32_t* const g_spu_line_waiters = &s_waiters;
uint32_t (*volatile g_spu_line_note)(uint32_t line);
void (*volatile g_spu_line_wake)(uint32_t who);
void (*volatile g_gcm_wake_hook)(void);
static int s_scarce = 1;
int  spu_overlay_match_sig(const uint8_t h[16]) { return h[0]; }
void ppu_lean_st64(uint32_t ea, uint64_t v) { (void)ea; (void)v; }
void ppu_gcm_pump(void) {}
void pc_ref_wait_site(uint32_t lo, uint32_t hi) { (void)lo; (void)hi; }
void wws_native_verify_stats(uint64_t* a, uint64_t* b, uint64_t* c) { *a = *b = *c = 0; }
void spu_coh_reserve(struct spu_context* c, uint32_t ea) { (void)c; (void)ea; }
/* every fourth cell lies in a line somebody has reserved, every eighth gets reserved between two looks at it: both ways of counting down run */
int spu_coh_is_reserved(uint32_t ea) { static volatile LONG n; const uint32_t k = ea >> 7 & 7u; return k == 1 || k == 5 || (k == 3 && (InterlockedIncrement(&n) & 1)); }
void wws_native_api_register(void) {}
void wws_njob_say(void) {}
int  wws_njob_note(int m, char* to, int room) { (void)m; (void)room; *to = 0; return 0; }
wws_worker* wws_worker_create(uint32_t n) { (void)n; return NULL; }
void wws_worker_set_spu_num(wws_worker* w, uint32_t n) { (void)w; (void)n; }
uint32_t wws_worker_spu_num(const wws_worker* w) { (void)w; return 0; }
void wws_worker_park(wws_worker* w) { (void)w; }
static volatile LONG s_resets, s_stopped;
void wws_worker_reset(wws_worker* w) { (void)w; InterlockedIncrement(&s_resets); }
void wws_native_run(wws_worker* w, const wws_job* j, wws_result* r) { (void)w; (void)j; r->ok = 0; r->why = "no translated jobs here"; }
static uint64_t s_slot[64]; static int s_slots;
uint64_t* pc_stat_slot(const char* g, const char* n, const char* w, int k) { (void)g; (void)n; (void)w; (void)k; return &s_slot[s_slots++ & 63]; }
void pc_switch_add(const char* e, const char* g, const char* w, int on, pc_switch_fn f) { (void)e; (void)g; (void)w; (void)on; (void)f; }
static uint64_t s_pictures;
uint64_t pc_stats_frames(void) { return s_pictures; }
void ps3_host_place_self(int role) { (void)role; }
int  ps3_host_cpus(void) { return 4; }
int ps3_host_few_cpus(void) { return 1; }
int  ps3_host_cores(void) { return 4; }
int  ps3_host_fast_cores(void) { return 4; }
int  ps3_host_core_scarce(void) { return s_scarce; }
void ps3_hc_thread_begin(int kind, unsigned id, const char* name, const ps3_hc_spu_view* v) { (void)kind; (void)id; (void)name; (void)v; }

/* the line's lock, and the order of spu_coherency.c: line stored, full fence, who sleeps for it; the call after the lock */
static SRWLOCK s_line[64];
int wws_line_try(uint32_t ea, int (*fn)(uint8_t*, void*), void* arg)
{
    const uint32_t line = ea & ~127u;
    SRWLOCK* const l = &s_line[(line >> 7) & 63];
    AcquireSRWLockExclusive(l);
    const int r = fn(vm_base + line, arg);
    uint32_t who = 0;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (r && __atomic_load_n(&s_waiters, __ATOMIC_SEQ_CST) && g_spu_line_note) who = g_spu_line_note(line);
    ReleaseSRWLockExclusive(l);
    if (who) g_spu_line_wake(who);
    return r;
}

uint64_t spu_lockline_mask_ea(uint32_t ea) { return 1ull << (ea >> 7 & 63); }
void spu_lockline_lock_mask(uint64_t m) { AcquireSRWLockExclusive(&s_line[__builtin_ctzll(m)]); }
void spu_lockline_unlock_mask(uint64_t m) { ReleaseSRWLockExclusive(&s_line[__builtin_ctzll(m)]); }
static volatile LONG s_told;
void spu_coh_notify_write(uint32_t ea) { (void)ea; InterlockedIncrement(&s_told); }

/* ---- the jobs ---- */
enum { JOBS = 48000, LISTS = 3, SPURS = 0x10000, PM = 0x20000, CTRL = 0x30000, CELLS = 0x40000, CODE = 0x50000, LIST = 0x100000, DESC = 0x400000, DESC_BYTES = 64 };
static volatile uint8_t s_done[LISTS][JOBS + 1];
static volatile LONG s_twice;
static void burn(double us) { const uint64_t e = tsc() + (uint64_t)(us * s_tsc_us); while (tsc() < e) CPU_PAUSE(); }
static int job_run(wws_njob* nj) { (void)nj; return 1; }
static const wws_nmod s_mod = { .module = 200, .name = "test", .run = job_run };
const wws_nmod* wws_njob_direct(int image, int* verify) { *verify = 0; return image == 200 ? &s_mod : NULL; }
int wws_njob_run(const wws_nmod* m, wws_njob* nj, wws_worker* w, wws_result* out)
{
    (void)m; (void)w;
    const uint32_t which = P32(nj->params), tenths = P32(nj->params + 4) & 0xFFFFu, stops = P32(nj->params + 4) >> 31;
    burn(tenths * 0.1);
    if (__atomic_fetch_add(&s_done[which >> 24][which & 0xFFFFFF], 1, __ATOMIC_SEQ_CST)) InterlockedIncrement(&s_twice);
    memset(out, 0, sizeof *out);
    out->ok = 1; out->module = 200; out->n_deps = nj->n_deps;
    memcpy(out->dep_ea, nj->dep_ea, sizeof out->dep_ea);
    if (stops) { out->ok = 0; out->why = "the test wants it"; InterlockedIncrement(&s_stopped); }     /* left out, but its cells open and the list goes on */
    return 1;
}

/* ---- the game's side ---- */
static uint32_t s_n[LISTS], s_cell;                 /* entries written, by list */
static int s_stops;                                 /* one job in 50 stops half-way (once cells were opened: one that has named its cell) */
static struct ppu_context* s_c;
static uint32_t s_rand = 1;
static uint32_t rnd(uint32_t n) { s_rand ^= s_rand << 13; s_rand ^= s_rand >> 17; s_rand ^= s_rand << 5; return s_rand % n; }
static uint32_t ctrl(uint32_t l) { return CTRL + 0x100 * l; }
static uint32_t entry_at(uint32_t l, uint32_t i) { return LIST + l * 0x80000 + 8 * i; }
static void entry(uint32_t l, uint32_t hi, uint32_t lo)
{
    const uint64_t v = __builtin_bswap64((uint64_t)hi << 32 | lo);
    __atomic_store_n((uint64_t*)(vm_base + entry_at(l, s_n[l])), v, __ATOMIC_RELEASE);
    s_n[l]++;
}
static void tell(uint32_t l) { s_c->gpr[3] = SPURS; s_c->gpr[4] = l; s_c->gpr[5] = 4; if (!wws_dispatch_import(NID_READY_STORE, s_c)) { printf("the dispatcher does not take list %u\n", l); exit(2); } }
static void job(uint32_t l, uint32_t tenths, uint32_t cell)
{
    const uint32_t i = s_n[l], d = DESC + (l * JOBS + i) * DESC_BYTES;
    uint8_t* const p = vm_base + d;
    uint32_t n = 0;
    memset(p, 0, DESC_BYTES);
    S32(p, 1u << 9); S32(p + 4, 16u << 24 | 1u << 16 | 1u << 8); n++;                          /* room for the code */
    S32(p + 8, 2u << 9 | 0x8000u | 1u << 18); S32(p + 12, CODE); n++;
    if (cell) { S32(p + 16, 4u << 9); S32(p + 20, cell); n++; }
    S32(p + 8 * n, 5u << 9); n++;
    const uint32_t q = 8 * n + (8 * n & 8);
    S32(p + q, l << 24 | i); S32(p + q + 4, tenths | (s_stops && (cell || !s_cell) && !rnd(50) ? 0x80000000u : 0));
    entry(l, (q + 16) << 16 | 1u, d);
}
/* a barrier in list l, closed until `opens` jobs have counted its cell down */
static int wait_all(uint32_t l, int ask, const pc_wait_host* host);
static uint32_t barrier(uint32_t l, uint32_t opens)
{
    for (uint32_t k = 0; !s_cell && k < LISTS; k++) wait_all(k, 0, NULL);       /* those that may stop without a cell are through */
    const uint32_t cell = CELLS + 128 * (s_cell++ & 511);
    uint8_t* const p = vm_base + cell;
    p[2] = (uint8_t)l; p[3] = 4; S16(p, opens);
    entry(l, 2, cell);
    return cell;
}
static uint32_t row_of(uint32_t l) { return ctrl(l) + 0x40; }
static int all_done(uint32_t l) { const uint32_t r = row_of(l); if (G16(r + 2) < s_n[l]) return 0; for (uint32_t k = 4; k < 16; k += 2) if (G16(r + k) < s_n[l]) return 0; return 1; }
static int lost(const char* how, uint32_t l)
{
    const pool* const P = pool_find(SPURS);
    const uint32_t v = P->idle, x = P->word[l];
    printf("LOST (%s): list %u, taken %u of %u; asleep %u, on their way %u, looking %u; inside %u, wanted %u\n", how, l, G16(row_of(l) + 2), s_n[l], ASLEEP(v), ONWAY(v), LOOKING(v), INSIDE(x), READY(x));
    return 1;
}
/* ask = the game's wait may help (it makes up for calls left out); else only look, so that nothing hides a lost one */
static int wait_all(uint32_t l, int ask, const pc_wait_host* host)
{
    const uint64_t end = tsc() + us_ticks(3000000);
    while (!all_done(l)) {
        if (ask) host->counters(row_of(l), s_n[l], 0); else { CPU_PAUSE(); if (!rnd(64)) SwitchToThread(); }
        if (tsc() > end) return lost(ask ? "the game waits" : "nobody helps", l);
    }
    return 0;
}
static int check_and_empty(void)
{
    pool* const P = pool_find(SPURS);
    int bad = 0;
    for (uint32_t l = 0; l < LISTS; l++) {
        const uint64_t end = tsc() + us_ticks(3000000);
        while (P && word(P, l) & 0xFFFFu) { SwitchToThread(); if (tsc() > end) return lost("they do not leave", l); }
        for (uint32_t i = 0; i < s_n[l]; i++) {
            const int is_job = (P32(vm_base + entry_at(l, i)) & 0xFFFF) == 1;
            if (s_done[l][i] != is_job) { if (bad++ < 5) printf("job %u of list %u was done %d times\n", i, l, s_done[l][i]); }
            s_done[l][i] = 0;
        }
        memset(vm_base + entry_at(l, 0), 0, 8 * (size_t)(s_n[l] + 32));
        memset(vm_base + ctrl(l) + 0x40, 0xFF, 64);
        for (int s = 0; s < 4; s++) S32(vm_base + ctrl(l) + 0x40 + 16 * s, 0);
        s_n[l] = 0;
    }
    return bad;
}
static void world(void)
{
    vm_base = (uint8_t*)VirtualAlloc(NULL, 0x2000000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    s_c = (struct ppu_context*)calloc(1, sizeof *s_c);
    g_wws_pm.pm_ea = PM; g_wws_pm.pm_size = 64;
    uint64_t h = 0xCBF29CE484222325ull;
    for (uint32_t i = 0; i < 64; i++) { vm_base[PM + i] = (uint8_t)(i * 7 + 1); h = (h ^ vm_base[PM + i]) * 0x100000001B3ull; }
    g_wws_pm.fnv = h;
    vm_base[CODE] = 200;
    vm_base[SPURS + SPURS_NSPUS] = 5;
    for (uint32_t l = 0; l < LISTS; l++) {
        vm_base[SPURS + SPURS_WKL_STATE1 + l] = WKL_STATE_RUNNABLE;
        vm_base[SPURS + SPURS_WKL_MAXCONT + l] = 4;
        S32(vm_base + SPURS + SPURS_WKL_ENABLED, G32(SPURS + SPURS_WKL_ENABLED) | 0x80000000u >> l);
        const uint32_t i = SPURS + SPURS_WKL_INFO1 + SPURS_WKL_INFO_SZ * l;
        S32(vm_base + i + 4, PM); S32(vm_base + i + 12, ctrl(l));
        memset(vm_base + i + 0x18, 1 + (int)l, 8);
        S32(vm_base + ctrl(l), PM); S32(vm_base + ctrl(l) + 4, 64); S32(vm_base + ctrl(l) + 0x30, entry_at(l, 0));
    }
    check_and_empty();
}
static void print_all(uint64_t pictures)
{
    const pool* const P = pool_find(SPURS);
    const double f = pictures ? (double)pictures : 1.0;
    uint64_t sleeps = 0;
    for (int i = 0; i < P->threads; i++) sleeps += P->thr[i]->sleeps;
    printf("  each time: calls of the game's thread %.1f (%.0f us, %.2f over 50 us), of the job threads %.1f; came %.1f, found nothing %.1f; sleeps %.1f; left out: looking %.1f, on its way %.1f, soon free %.1f, all busy %.1f\n",
           (double)P->n_called[1] / f, (double)P->called[1] / s_tsc_us / f, (double)P->n_long[1] / f, (double)P->n_called[0] / f, (double)P->n_came / f, (double)P->n_vain / f, (double)sleeps / f,
           (double)P->n_saved[SV_LOOKING] / f, (double)P->n_saved[SV_ONWAY] / f, (double)P->n_saved[SV_SOON] / f, (double)P->n_saved[SV_BUSY] / f);
    uint64_t spins = 0, spun = 0, n = 0, ticks = 0;         /* each wait awake is in one step of the report, or was in vain */
    for (int i = 0; i < P->threads; i++) {
        const thr* const t = P->thr[i];
        spins += t->spins; spun += t->spun; n += t->spins_vain; ticks += t->spun_vain;
        for (int k = 0; k < AWAKE_STEPS; k++) { n += t->awake_n[k]; ticks += t->awake_t[k]; }
    }
    if (n != spins || ticks != spun) { printf("waits awake: %llu of %llu counted, %llu of %llu ticks\n", (unsigned long long)n, (unsigned long long)spins, (unsigned long long)ticks, (unsigned long long)spun); exit(1); }
    print_counters((pool*)P, "at the end");
}

/* ---- the search for lost wake-ups ---- */
static int torture(double seconds)
{
    const pc_wait_host* const host = pc_wait_host_table();
    LARGE_INTEGER f, a, b; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&a);
    uint64_t bursts = 0, jobs = 0;
    int bad = 0;
    for (;;) {
        QueryPerformanceCounter(&b);
        if ((double)(b.QuadPart - a.QuadPart) / (double)f.QuadPart > seconds || bad) break;
        for (int k = 0; k < 200 && !bad; k++, bursts++) {
            if (rnd(4)) {                                   /* the moment that counts: they fall asleep, and one or two jobs come. No later call makes up for a lost one */
                const uint32_t l = rnd(LISTS), n = 1 + rnd(2);
                burn(rnd(rnd(4) ? 250 : 900) * 0.1);
                for (uint32_t i = 0; i < n; i++) { job(l, rnd(30), 0); tell(l); if (rnd(2)) burn(rnd(60) * 0.1); }
                jobs += n;
                bad |= wait_all(l, 0, host);
                continue;
            }
            const uint32_t l = rnd(LISTS), n = 1 + rnd(rnd(4) ? 6 : 60), kind = rnd(3), slow = rnd(20) ? 30 : 600;
            if (kind == 0) {                                /* jobs behind a barrier of another list, opened by jobs of this one */
                const uint32_t other = (l + 1 + rnd(LISTS - 1)) % LISTS, opens = 1 + rnd(3), cell = barrier(other, opens);
                for (uint32_t i = 0; i < n; i++) { job(other, rnd(slow), 0); if (rnd(2)) tell(other); }
                if (rnd(2)) tell(other);
                for (uint32_t i = 0; i < opens; i++) { job(l, rnd(slow), cell); tell(l); if (rnd(3) == 0) burn(rnd(80)); }
                jobs += opens;
                bad |= wait_all(other, (int)rnd(2), host);
            } else
                for (uint32_t i = 0; i < n; i++) {
                    job(l, rnd(slow), 0);
                    tell(l);
                    if (kind == 1) burn(rnd(rnd(8) ? 6 : 150) * 0.5);      /* the game goes on for a while between two of them */
                }
            jobs += n;
            const uint32_t then = rnd(8);
            if (then < 4) bad |= wait_all(l, then & 1, host);
            else if (then == 4) burn(rnd(400));             /* long enough for all of them to fall asleep */
        }
        for (uint32_t l = 0; l < LISTS && !bad; l++) bad |= wait_all(l, (int)rnd(2), host);
        if (!bad) bad |= check_and_empty();
    }
    if (s_resets != s_stopped) bad = 1;
    printf("%llu bursts, %llu jobs, %ld done twice, %ld stopped half-way, %ld of them left out: %s\n", (unsigned long long)bursts, (unsigned long long)jobs, s_twice, s_stopped, s_resets, bad || s_twice ? "WRONG" : "ok");
    print_all(bursts);
    return bad || s_twice;
}

/* ---- pictures like the game's ---- */
static volatile LONG s_end;
static DWORD WINAPI drawing(LPVOID a) { (void)a; SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL); while (!s_end) { burn(1500); Sleep(1); } return 0; }
static int cmp(const void* a, const void* b) { const double d = *(const double*)a - *(const double*)b; return d < 0 ? -1 : d > 0; }
static int bench(int pictures, DWORD_PTR mask)
{
    const pc_wait_host* const host = pc_wait_host_table();
    double* const t = (double*)calloc((size_t)pictures, sizeof *t);
    if (mask) SetProcessAffinityMask(GetCurrentProcess(), mask);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);       /* host_place.c on few cores */
    HANDLE d = CreateThread(NULL, 0, drawing, NULL, 0, NULL);
    for (int p = 0; p < pictures; p++) {
        const uint64_t from = tsc();
        s_rand = 77 + (uint32_t)(p & 7) * 1001;
        for (int part = 0; part < 6; part++) {              /* long jobs first (the scene), then many short ones (draw lists) */
            const uint32_t l = (uint32_t)part % LISTS, n = part & 1 ? 60 : 12;
            for (uint32_t i = 0; i < n; i++) { burn(part & 1 ? 2.0 + rnd(5) : 6.0 + rnd(20)); job(l, part & 1 ? 8 + rnd(20) : 200 + rnd(200), 0); tell(l); }
            burn(150);
            while (!all_done(l)) host->counters(row_of(l), s_n[l], 0);
        }
        t[p] = (double)(tsc() - from) / s_tsc_us;
        s_pictures++;
        if (s_n[0] > JOBS - 2000 || s_n[1] > JOBS - 2000) check_and_empty();
        if (!(p & 15)) Sleep(1);
    }
    s_end = 1; WaitForSingleObject(d, 1000);
    double sum = 0; for (int i = 0; i < pictures; i++) sum += t[i];
    qsort(t, (size_t)pictures, sizeof *t, cmp);
    printf("%d pictures: mean %.0f us, middle %.0f, 90 %% %.0f, 99 %% %.0f\n", pictures, sum / pictures, t[pictures / 2], t[pictures * 9 / 10], t[pictures * 99 / 100]);
    print_all((uint64_t)pictures);
    return 0;
}
int main(int argc, char** argv)
{
    const int is_bench = argc > 1 && !strcmp(argv[1], "bench");
    _putenv("PS3_NATIVE_JOBS_STATS=0"); _putenv("PS3_FRAME_LOG=");
    if (!getenv("PS3_NATIVE_JOBS_THREADS")) _putenv(is_bench ? "PS3_NATIVE_JOBS_THREADS=2" : "PS3_NATIVE_JOBS_THREADS=3");
    if (!is_bench && !getenv("PS3_NATIVE_JOBS_POOL_SPIN_US")) _putenv("PS3_NATIVE_JOBS_POOL_SPIN_US=4");       /* asleep soon, and often */
    setvbuf(stdout, NULL, _IONBF, 0);
    timeBeginPeriod(1);
    g_ps3_host_main_tid = GetCurrentThreadId();
    world();
    if (is_bench) return bench(argc > 2 ? atoi(argv[2]) : 600, argc > 3 ? strtoul(argv[3], 0, 16) : 0);
    s_rand = argc > 2 ? (uint32_t)atoi(argv[2]) | 1u : 12345;
    s_pauses = s_stops = 1;
    return torture(argc > 1 ? atof(argv[1]) : 5);
}
#ifdef _MSC_VER
#pragma comment(lib, "synchronization.lib")
#endif
