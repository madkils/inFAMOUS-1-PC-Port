/*
 * Host thread placement on hybrid CPUs -- see host_place.h.
 */
#include "host_place.h"
#include "host_budget.h"

#include <stdint.h>
uint32_t g_ps3_host_main_tid;     /* the thread placed as PS3_PLACE_MAIN, as GetCurrentThreadId names it; 0 = none yet */

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { PL_OFF = 0, PL_P, PL_PE, PL_DED, PL_DEDX, PL_OWN };
enum { PL_MAXCPU = 256 };
enum { PARKED_CPUS = 4 };                                   /* PS3_PLACE_PARKED: on by itself up to so many processors */

static INIT_ONCE s_once = INIT_ONCE_STATIC_INIT;
static int   s_mode = PL_OFF;
/* CPU set ids per role; n == 0 = leave the thread to the OS */
/* [5] = (mainperf) "rsx2": the second RSX-role thread, the split's draw-engine exec thread (rsx_split.c),
 * which own/ded used to put on the walker's core -- two threads that spin-wait on each other on the two
 * hyperthreads of one core: m08 55 fps instead of 168 */
static ULONG s_ids[6][PL_MAXCPU];
static ULONG s_n[6];
static volatile LONG s_rsx_placed;   /* RSX-role threads placed so far */
static __declspec(thread) int t_placed;

static const char* role_name(int r)
{
    static const char* const n[] = { "main", "rsx", "spu", "ppu", "other", "rsx2" };
    return (r >= 0 && r < 6) ? n[r] : "?";
}

static void add(int role, ULONG id) { if (s_n[role] < PL_MAXCPU) s_ids[role][s_n[role]++] = id; }

static void fmt_ids(char* out, size_t cap, int role)
{
    size_t o = 0; out[0] = 0;
    for (ULONG i = 0; i < s_n[role] && o + 8 < cap; i++)
        o += (size_t)snprintf(out + o, cap - o, "%s%lu", i ? "," : "", (unsigned long)s_ids[role][i]);
}

/* ---- core budget (perf60) -------------------------------------------------
 * How many CPUs this process may really use: the process affinity mask (set by
 * the user, a launcher, or PS3_HOST_AFFINITY=<hex mask> for tests that emulate
 * a smaller CPU on a big one), counted as logical CPUs and as physical cores.
 * GetSystemInfo's dwNumberOfProcessors ignores the mask, so every "how many
 * workers / may I spin" decision asks here instead. */
static INIT_ONCE s_bud_once = INIT_ONCE_STATIC_INIT;
static int s_bud_logical = 1, s_bud_physical = 1, s_bud_scarce = 0, s_bud_few = 0;

static BOOL CALLBACK budget_init(PINIT_ONCE once, PVOID p, PVOID* ctx)
{
    (void)once; (void)p; (void)ctx;
    const char* af = getenv("PS3_HOST_AFFINITY");
    if (af && *af && strcmp(af, "0")) {
        const DWORD_PTR want = (DWORD_PTR)_strtoui64(af, NULL, 16);
        if (want && SetProcessAffinityMask(GetCurrentProcess(), want))
            fprintf(stderr, "[place] PS3_HOST_AFFINITY: process affinity mask 0x%llx\n", (unsigned long long)want);
        else
            fprintf(stderr, "[place] PS3_HOST_AFFINITY=%s FAILED (%lu)\n", af, GetLastError());
    }
    DWORD_PTR pm = 0, sm = 0;
    if (!GetProcessAffinityMask(GetCurrentProcess(), &pm, &sm) || !pm) pm = ~(DWORD_PTR)0;
    int logical = 0, physical = 0, slow = 0;
    BYTE emax = 0;
    ULONG len = 0;
    GetSystemCpuSetInformation(NULL, 0, &len, GetCurrentProcess(), 0);
    unsigned char* buf = (unsigned char*)malloc(len ? len : 1);
    if (buf && len && GetSystemCpuSetInformation((PSYSTEM_CPU_SET_INFORMATION)buf, len, &len, GetCurrentProcess(), 0)) {
        unsigned char seen[256]; memset(seen, 0, sizeof seen);
        unsigned char eff[256];
        for (ULONG off = 0; off < len;) {
            PSYSTEM_CPU_SET_INFORMATION s = (PSYSTEM_CPU_SET_INFORMATION)(buf + off);
            if (s->Type == CpuSetInformation && s->CpuSet.Group == 0 && s->CpuSet.LogicalProcessorIndex < 64 &&
                ((pm >> s->CpuSet.LogicalProcessorIndex) & 1)) {
                logical++;
                if (!seen[s->CpuSet.CoreIndex]) {
                    seen[s->CpuSet.CoreIndex] = 1;
                    eff[physical++ & 255] = s->CpuSet.EfficiencyClass;
                    if (s->CpuSet.EfficiencyClass > emax) emax = s->CpuSet.EfficiencyClass;
                }
            }
            off += s->Size ? s->Size : len;
        }
        for (int i = 0; i < physical && i < 256; i++) slow += eff[i] < emax;
    }
    free(buf);
    if (logical <= 0) { SYSTEM_INFO si; GetSystemInfo(&si); logical = (int)si.dwNumberOfProcessors; physical = logical > 1 ? logical / 2 : 1; }
    s_bud_logical = logical; s_bud_physical = physical > 0 ? physical : 1;
    /* "scarce": fewer real cores than the game's ~7 busy threads (main, RSX, 5 SPURS
     * workers) plus the helpers. PS3_CORE_SCARCE=0/1 forces it; PS3_CORE_SCARCE_BELOW=<n>
     * moves the line (default 8 physical cores). */
    int below = 8;
    { const char* e = getenv("PS3_CORE_SCARCE_BELOW"); if (e && atoi(e) > 0) below = atoi(e); }
    s_bud_scarce = host_budget_scarce(s_bud_physical - slow, slow, below);      /* a small core counts half */
    s_bud_few = host_budget_few(s_bud_logical, s_bud_physical - slow, slow);
    { const char* e = getenv("PS3_FEW_CPUS"); if (e && *e) s_bud_few = atoi(e) != 0; }
    { const char* e = getenv("PS3_CORE_SCARCE"); if (e && *e) s_bud_scarce = atoi(e) != 0; }
    /* (said in the log by the start block, runtime/diag/ps3_start_block.c, and by the "[specs]" line) */
    return TRUE;
}

/* Core parking: Windows stops giving work to processors it thinks are not needed (it decides anew every 15 ms or so). A thread that
 * wakes up is then queued on one of the others, although the parked one stands idle. The mask of those this process may use. */
unsigned long long ps3_host_parked(unsigned long long* allowed)
{
    static __declspec(align(8)) __declspec(thread) unsigned char buf[4096];     /* 128 processors; with more of them the answer is "none" */
    DWORD_PTR pm = 0, sm = 0;
    ULONG len = 0;
    uint64_t parked = 0;
    if (!GetProcessAffinityMask(GetCurrentProcess(), &pm, &sm)) pm = 0;
    if (allowed) *allowed = (unsigned long long)pm;
    if (!GetSystemCpuSetInformation((PSYSTEM_CPU_SET_INFORMATION)buf, sizeof buf, &len, GetCurrentProcess(), 0)) return 0;
    for (ULONG off = 0; off + sizeof(SYSTEM_CPU_SET_INFORMATION) <= len;) {
        const SYSTEM_CPU_SET_INFORMATION* const s = (const SYSTEM_CPU_SET_INFORMATION*)(buf + off);
        if (s->Type == CpuSetInformation && s->CpuSet.Group == 0 && s->CpuSet.LogicalProcessorIndex < 64 && s->CpuSet.Parked) parked |= 1ull << s->CpuSet.LogicalProcessorIndex;
        off += s->Size ? s->Size : len;
    }
    return parked & (uint64_t)pm;
}

/* (spoons2) physical cores of the highest efficiency class in the affinity mask (the OS's core map) */
static int s_fast_cores = -1, s_slow_cores = 0;
int ps3_host_slow_cores(void) { extern int ps3_host_fast_cores(void); (void)ps3_host_fast_cores(); return s_slow_cores; }
int ps3_host_fast_cores(void)
{
    int c = __atomic_load_n(&s_fast_cores, __ATOMIC_ACQUIRE);
    if (c >= 0) return c;
    int slow = 0;
    (void)ps3_host_cpus();   /* PS3_HOST_AFFINITY first */
    DWORD_PTR pm = 0, sm = 0;
    if (!GetProcessAffinityMask(GetCurrentProcess(), &pm, &sm) || !pm) pm = ~(DWORD_PTR)0;
    int n = 0;
    ULONG len = 0;
    GetSystemCpuSetInformation(NULL, 0, &len, GetCurrentProcess(), 0);
    unsigned char* buf = (unsigned char*)malloc(len ? len : 1);
    if (buf && len && GetSystemCpuSetInformation((PSYSTEM_CPU_SET_INFORMATION)buf, len, &len, GetCurrentProcess(), 0)) {
        BYTE emax = 0;
        for (int pass = 0; pass < 2; pass++) {
            unsigned char seen[256]; memset(seen, 0, sizeof seen);
            for (ULONG off = 0; off < len;) {
                PSYSTEM_CPU_SET_INFORMATION s = (PSYSTEM_CPU_SET_INFORMATION)(buf + off);
                if (s->Type == CpuSetInformation && s->CpuSet.Group == 0 && s->CpuSet.LogicalProcessorIndex < 64 &&
                    ((pm >> s->CpuSet.LogicalProcessorIndex) & 1)) {
                    if (pass == 0) { if (s->CpuSet.EfficiencyClass > emax) emax = s->CpuSet.EfficiencyClass; }
                    else if (!seen[s->CpuSet.CoreIndex]) {
                        seen[s->CpuSet.CoreIndex] = 1;
                        if (s->CpuSet.EfficiencyClass == emax) n++; else slow++;
                    }
                }
                off += s->Size ? s->Size : len;
            }
        }
    }
    free(buf);
    if (n <= 0) { n = ps3_host_cores(); slow = 0; }
    s_slow_cores = slow;
    __atomic_store_n(&s_fast_cores, n, __ATOMIC_RELEASE);
    return n;
}
int ps3_host_cpus(void)       { InitOnceExecuteOnce(&s_bud_once, budget_init, NULL, NULL); return s_bud_logical; }
int ps3_host_cores(void)      { InitOnceExecuteOnce(&s_bud_once, budget_init, NULL, NULL); return s_bud_physical; }
int ps3_host_core_scarce(void) { InitOnceExecuteOnce(&s_bud_once, budget_init, NULL, NULL); return s_bud_scarce; }
int ps3_host_few_cpus(void)   { InitOnceExecuteOnce(&s_bud_once, budget_init, NULL, NULL); return s_bud_few; }

static BOOL CALLBACK place_init(PINIT_ONCE once, PVOID p, PVOID* ctx)
{
    (void)once; (void)p; (void)ctx;
    (void)ps3_host_cpus();   /* PS3_HOST_AFFINITY before any placement */
    const char *hq = getenv("PS3_HIGHQOS"), *tr = getenv("PS3_KEEP_TIMER");
    const int fast = (hq && *hq) ? atoi(hq) > 0 : ps3_host_core_scarce();      /* default on with scarce cores (place_thread_knobs) */
    /* Windows 11 forgets a program's timeBeginPeriod(1) while its window is covered or minimized and it makes no sound: every
     * Sleep(1) and every wait with a limit then lasts up to 15.6 ms. PS3_KEEP_TIMER=0 lets it. */
    const int keep = !(tr && *tr == '0');
#ifndef PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION
#define PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION 0x4
#endif
    if (fast || keep) {
        PROCESS_POWER_THROTTLING_STATE st;
        memset(&st, 0, sizeof st);
        st.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
        st.ControlMask = (fast ? PROCESS_POWER_THROTTLING_EXECUTION_SPEED : 0) | (keep ? PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION : 0);
        st.StateMask = 0;   /* controlled, not throttled = high QoS; the timer's resolution is not ignored */
        BOOL ok = SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &st, sizeof st);
        int timer = ok && keep;
        if (!ok && keep && fast) {                          /* Windows 10 does not know the timer's bit (and does not need it) */
            st.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
            ok = SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &st, sizeof st);
        }
        if (fast) fprintf(stderr, "[place] PS3_HIGHQOS: process power throttling off %s\n", ok ? "ok" : "FAILED");
        fprintf(stderr, "[place] PS3_KEEP_TIMER: a covered window keeps the 1 ms timer: %s\n", timer ? "yes" : keep ? "this Windows does not know it" : "off");
    }

    const char* e = getenv("PS3_CPU_PLACE");
    if (!e || !*e || !strcmp(e, "0")) return TRUE;
    if (!strcmp(e, "p")) s_mode = PL_P;
    else if (!strcmp(e, "pe")) s_mode = PL_PE;
    else if (!strcmp(e, "ded")) s_mode = PL_DED;
    else if (!strcmp(e, "dedx")) s_mode = PL_DEDX;
    else if (!strcmp(e, "own")) s_mode = PL_OWN;
    else { fprintf(stderr, "[place] PS3_CPU_PLACE=%s: unknown mode (p|pe|ded|dedx|own)\n", e); return TRUE; }

    ULONG len = 0;
    GetSystemCpuSetInformation(NULL, 0, &len, GetCurrentProcess(), 0);
    unsigned char* buf = (unsigned char*)malloc(len ? len : 1);
    if (!buf || !GetSystemCpuSetInformation((PSYSTEM_CPU_SET_INFORMATION)buf, len, &len, GetCurrentProcess(), 0)) {
        fprintf(stderr, "[place] GetSystemCpuSetInformation failed (%lu): placement off\n", GetLastError());
        free(buf); s_mode = PL_OFF; return TRUE;
    }
    struct { ULONG id; BYTE core, eff; } cpu[PL_MAXCPU];
    int n = 0;
    BYTE emax = 0, emin = 255;
    for (ULONG off = 0; off < len && n < PL_MAXCPU;) {
        PSYSTEM_CPU_SET_INFORMATION s = (PSYSTEM_CPU_SET_INFORMATION)(buf + off);
        if (s->Type == CpuSetInformation && s->CpuSet.Group == 0) {
            cpu[n].id = s->CpuSet.Id; cpu[n].core = s->CpuSet.CoreIndex; cpu[n].eff = s->CpuSet.EfficiencyClass;
            if (cpu[n].eff > emax) emax = cpu[n].eff;
            if (cpu[n].eff < emin) emin = cpu[n].eff;
            n++;
        }
        off += s->Size ? s->Size : len;
    }
    free(buf);
    const int hybrid = emax != emin;
    if (!hybrid && (s_mode == PL_P || s_mode == PL_PE)) {
        fprintf(stderr, "[place] PS3_CPU_PLACE=%s: one efficiency class only, nothing to do\n", e);
        s_mode = PL_OFF; return TRUE;
    }
    /* the two highest-numbered performance cores for main and RSX (core 0
     * takes most of the device interrupts and DPCs) */
    int pcores[64], npc = 0;
    for (int i = 0; i < n; i++) {
        if (cpu[i].eff != emax) continue;
        int seen = 0;
        for (int k = 0; k < npc; k++) seen |= pcores[k] == cpu[i].core;
        if (!seen && npc < 64) pcores[npc++] = cpu[i].core;
    }
    const int core_main = npc >= 3 ? pcores[npc - 1] : -1;
    const int core_rsx  = npc >= 3 ? pcores[npc - 2] : -1;
    const int core_rsx2 = npc >= 4 ? pcores[npc - 3] : core_rsx;   /* (mainperf) the exec thread's own, else the walker's */
    for (int i = 0; i < n; i++) {
        const int isp = cpu[i].eff == emax;
        const ULONG id = cpu[i].id;
        switch (s_mode) {
        case PL_P:
            if (isp) { add(PS3_PLACE_MAIN, id); add(PS3_PLACE_RSX, id); add(5, id); add(PS3_PLACE_SPU, id); }
            break;
        case PL_PE:
            if (isp) { add(PS3_PLACE_MAIN, id); add(PS3_PLACE_RSX, id); add(5, id); add(PS3_PLACE_SPU, id); }
            else     { add(PS3_PLACE_PPU, id); add(PS3_PLACE_OTHER, id); }
            break;
        case PL_OWN:   /* main and RSX own a P-core each; nothing else is confined */
            if (core_main < 0) break;
            if (isp && cpu[i].core == core_main) add(PS3_PLACE_MAIN, id);
            else if (isp && cpu[i].core == core_rsx) { add(PS3_PLACE_RSX, id); if (core_rsx2 == core_rsx) add(5, id); }
            else if (isp && cpu[i].core == core_rsx2) add(5, id);
            else { add(PS3_PLACE_SPU, id); add(PS3_PLACE_PPU, id); add(PS3_PLACE_OTHER, id); }
            break;
        case PL_DED: case PL_DEDX:
            if (core_main < 0) break;
            if (isp && cpu[i].core == core_main) add(PS3_PLACE_MAIN, id);
            else if (isp && cpu[i].core == core_rsx) { add(PS3_PLACE_RSX, id); if (core_rsx2 == core_rsx) add(5, id); }
            else if (isp && cpu[i].core == core_rsx2) add(5, id);
            else if (isp) {   /* uniform CPU: the rest share the other cores */
                add(PS3_PLACE_SPU, id);
                if (!hybrid) { add(PS3_PLACE_PPU, id); add(PS3_PLACE_OTHER, id); }
            } else {
                if (s_mode == PL_DEDX) add(PS3_PLACE_SPU, id);
                add(PS3_PLACE_PPU, id); add(PS3_PLACE_OTHER, id);
            }
            break;
        }
    }
    if ((s_mode == PL_DED || s_mode == PL_DEDX || s_mode == PL_OWN) && core_main < 0) {
        fprintf(stderr, "[place] PS3_CPU_PLACE=%s: fewer than 3 performance cores, placement off\n", e);
        s_mode = PL_OFF; return TRUE;
    }

    /* Threads nobody places (driver, audio, Win32 pool) follow the process
     * default, which is the "other" set. */
    if (s_n[PS3_PLACE_OTHER]) {
        BOOL ok = SetProcessDefaultCpuSets(GetCurrentProcess(), s_ids[PS3_PLACE_OTHER], s_n[PS3_PLACE_OTHER]);
        if (!ok) fprintf(stderr, "[place] SetProcessDefaultCpuSets failed (%lu)\n", GetLastError());
    }
    char a[512];
    for (int r = 0; r < 6; r++) {
        fmt_ids(a, sizeof a, r);
        fprintf(stderr, "[place] PS3_CPU_PLACE=%s %-5s -> %s\n", e, role_name(r), s_n[r] ? a : "(OS)");
    }
    return TRUE;
}

/* Per-thread knobs for the frame-critical roles, independent of PS3_CPU_PLACE:
 * PS3_HIGHQOS=1 also turns the thread's own power throttling off
 * (ThreadPowerThrottling, EcoQoS), PS3_PLACE_PRIO=1 raises main and RSX to
 * THREAD_PRIORITY_ABOVE_NORMAL (=2: HIGHEST) so a poller or a driver thread
 * cannot preempt them on their core. */
static void hot_thread(HANDLE thread, int home);
/* PS3_PLACE_SEAT: the main thread keeps its processor (off by default, not measured yet).
 * On four busy cores a call of the main thread that wakes another one sometimes lasts 0.6 to 0.9 ms: most likely it has lost its
 * processor to the thread it woke. It stands one level above the job threads, but Windows raises a thread for a moment when its wait is
 * over (one level for most objects, up to two more in the program in front), and the main thread, which seldom waits, has no such
 * raise left. The command reader, the recording and the driver's thread and a dozen of the game's own even stand on the main thread's level.
 *   2 = those raises are off for the whole program
 *   3 = the main thread alone stands one level above all others, and it and the job threads are told different processors to prefer
 *   1 = both: of this program only the sound's clock and mixer, which stand above everything, can take the main thread's processor.
 *       When it sleeps, the job threads have that one, too: no thread is tied to a processor. */
static int seat_mode(void)
{
    static int v = -1;
    if (v < 0) { const char* e = getenv("PS3_PLACE_SEAT"); v = e && *e ? atoi(e) : 0; }
    return v;
}
static void place_thread_knobs(HANDLE thread, int role)
{
    static int qos = -1, prio = -1;
    /* (cpu-big-bites-2, 2026-12-04) default 1 when cores are scarce (fewer than 8 physical: 4C/8T, 6C/6T), 0
     * otherwise; the environment still wins (=0 turns either off). Measured together with the RSX split being on
     * there too (rsx_tc.c): 4C/8T m08 +6% fps, 6C/6T m07 +9%, p99 -11..-18%. */
    if (qos < 0) { const char* e = getenv("PS3_HIGHQOS"); qos = (e && *e) ? atoi(e) : ps3_host_core_scarce(); }
    if (prio < 0) { const char* e = getenv("PS3_PLACE_PRIO"); prio = (e && *e) ? atoi(e) : ps3_host_core_scarce(); }
    const int hot = role == PS3_PLACE_MAIN || role == PS3_PLACE_RSX || role == PS3_PLACE_SPU;
    if (qos > 0 && hot) {
        THREAD_POWER_THROTTLING_STATE st;
        memset(&st, 0, sizeof st);
        st.Version = THREAD_POWER_THROTTLING_CURRENT_VERSION;
        st.ControlMask = THREAD_POWER_THROTTLING_EXECUTION_SPEED;
        st.StateMask = 0;
        if (!SetThreadInformation(thread, ThreadPowerThrottling, &st, sizeof st))
            fprintf(stderr, "[place] ThreadPowerThrottling(%s) failed (%lu)\n", role_name(role), GetLastError());
    }
    const int seat = role == PS3_PLACE_MAIN && (seat_mode() == 1 || seat_mode() == 3);
    if (seat || (prio > 0 && (role == PS3_PLACE_MAIN || role == PS3_PLACE_RSX))) {
        const int p = seat || prio >= 2 ? THREAD_PRIORITY_HIGHEST : THREAD_PRIORITY_ABOVE_NORMAL;
        if (!SetThreadPriority(thread, p))
            fprintf(stderr, "[place] SetThreadPriority(%s) failed (%lu)\n", role_name(role), GetLastError());
        else
            fprintf(stderr, "[place] thread %lu (%s) priority %d\n", GetThreadId(thread), role_name(role), p);
    }
}
/* The driver's thread (vk_threaded_rec.h): it is made before the RSX threads get their priority, so it was the only one of the
 * picture's threads left below them, and they wait for it. On four cores it had work and no core for 0.9 ms of an average picture,
 * 3.6 ms of the slowest tenth. The same rule as theirs; PS3_PLACE_DRIVER=0 leaves it where it was. */
void ps3_host_place_driver(void* thread)
{
    hot_thread((HANDLE)thread, 3);
    const char* e = getenv("PS3_PLACE_DRIVER");
    if (!(e && *e == '0')) place_thread_knobs((HANDLE)thread, PS3_PLACE_RSX);
}

/* ---- the picture's threads while some of the processors are parked ----
 * Seen with this game on four processors (tools/parked.py): in two thirds of all looks one of its threads had work and no processor
 * while an allowed one stood idle, and every such idle one was parked. In a late picture the main thread sleeps until jobs are done, and
 * the job threads stand in a queue. Windows keeps to the affinity of a thread even where that means a parked processor, so
 * while there are parked ones each of these threads gets one processor. When none was parked for a while they are free again.
 * A model of a picture's threads with 1.5 to 3 of 4 processors parked: 1 to 7 % of the pictures 4 ms late as it was, none in this way.
 * In the game, held to 60 on four small cores of a large PC that is otherwise idle (3.4 to 3.8 of them parked): 85 s of play had 458 to 819
 * late pictures as it was, 14 to 57 in this way, in six pairs of runs. That is the worst case: a PC that has only four parks fewer of
 * them while they work. Without a limit it lost nothing on four processors (one pair each: four cores +5 %, two cores with two threads
 * +0.5 %). With eight (four cores with two threads, whose second threads are parked nearly always) it was slower in all six pairs, by 4 % on
 * average, and had no fewer late pictures: there it only counts. */
enum { HOT_MOST = 12, LOOK_MS = 5, CALM_LOOKS = 20, FEW_CPUS = 8 };
static struct { HANDLE h; int home; } s_hot[HOT_MOST];
static volatile LONG s_hots, s_rsx_seen, s_jobs_seen, s_watching;
static SRWLOCK s_hot_lock = SRWLOCK_INIT;
static int s_hot_pinned;                                    /* under the lock */
static unsigned long long s_look_n, s_look_parked, s_look_any, s_look_pinned;
static unsigned s_pin_times;
static int s_order[64], s_orders;                           /* the allowed processors: a core each first, then the second threads of the cores */

static int park_mode(void)
{
    static int v = -1;
    if (v < 0) { const char* e = getenv("PS3_PLACE_PARKED"); v = e && *e ? atoi(e) : ps3_host_cpus() <= PARKED_CPUS ? 2 : 1; }
    return v;
}
static void find_order(void)
{
    struct { int i, eff, second; } c[64];
    unsigned char seen[256];
    int n = 0;
    DWORD_PTR pm = 0, sm = 0;
    ULONG len = 0;
    memset(seen, 0, sizeof seen);
    if (!GetProcessAffinityMask(GetCurrentProcess(), &pm, &sm)) return;
    GetSystemCpuSetInformation(NULL, 0, &len, GetCurrentProcess(), 0);
    unsigned char* const buf = (unsigned char*)malloc(len ? len : 1);
    if (buf && GetSystemCpuSetInformation((PSYSTEM_CPU_SET_INFORMATION)buf, len, &len, GetCurrentProcess(), 0))
        for (ULONG off = 0; off < len && n < 64;) {
            const SYSTEM_CPU_SET_INFORMATION* const x = (const SYSTEM_CPU_SET_INFORMATION*)(buf + off);
            const int i = x->CpuSet.LogicalProcessorIndex;
            if (x->Type == CpuSetInformation && x->CpuSet.Group == 0 && i < 64 && (pm >> i & 1)) {
                c[n].i = i; c[n].eff = x->CpuSet.EfficiencyClass; c[n++].second = seen[x->CpuSet.CoreIndex];
                seen[x->CpuSet.CoreIndex] = 1;
            }
            off += x->Size ? x->Size : len;
        }
    free(buf);
    /* the fast cores first, of these the last one first: the devices' interrupts go to processor 0 */
    for (int second = 0; second < 2; second++)
        for (int eff = 255; eff >= 0; eff--)
            for (int k = n - 1; k >= 0; k--) if (c[k].second == second && c[k].eff == eff) s_order[s_orders++] = c[k].i;
}
/* the k-th thread that runs jobs: beside the other four where there is room, else not on the main thread's processor */
static int job_home(int k)
{
    const int n = ps3_host_cpus();
    return n >= 8 ? 4 + (k + 1) % 4 : n > 4 ? 4 + k % (n - 4) : n > 1 ? 1 + k % (n - 1) : 0;
}
/* the lock is held */
static void hot_pin(int i, int on)
{
    DWORD_PTR all = 0;
    for (int k = 0; k < s_orders; k++) all |= (DWORD_PTR)1 << s_order[k];
    SetThreadAffinityMask(s_hot[i].h, on ? (DWORD_PTR)1 << s_order[s_hot[i].home % s_orders] : all);
}
static DWORD WINAPI park_watch(LPVOID arg)
{
    (void)arg;
    ps3_host_name_self("ps3-parked");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);       /* it must not stand in that queue itself; 5 us every 5 ms */
    for (int calm = 0;;) {
        const int parked = __builtin_popcountll(ps3_host_parked(NULL));
        s_look_n++; s_look_parked += (unsigned)parked; s_look_any += parked > 0; s_look_pinned += s_hot_pinned != 0;
        calm = parked ? 0 : calm + 1;
        if (park_mode() >= 2 && s_hot_pinned != (parked > 0) && (parked || calm > CALM_LOOKS)) {
            AcquireSRWLockExclusive(&s_hot_lock);
            s_hot_pinned = parked > 0;
            for (int i = 0; i < s_hots; i++) hot_pin(i, s_hot_pinned);
            s_pin_times += s_hot_pinned;
            ReleaseSRWLockExclusive(&s_hot_lock);
        }
        Sleep(park_mode() >= 2 ? LOOK_MS : 100);
    }
}
static void park_said(void)
{
    if (!s_look_n) return;
    fprintf(stderr, "[place] Windows had parked %.1f of the %d processors on average, at least one %.0f %% of the time", (double)s_look_parked / s_look_n, s_orders, 100.0 * s_look_any / s_look_n);
    if (park_mode() >= 2) fprintf(stderr, "; the picture's threads had one processor each %.0f %% of the time (%u times)", 100.0 * s_look_pinned / s_look_n, s_pin_times);
    fprintf(stderr, " (PS3_PLACE_PARKED)\n");
}
/* PS3_PLACE_SEAT: which processor a thread is put on if there is a choice. The lock is not held. */
static void seat(int home)
{
    static volatile LONG done;
    const int mode = seat_mode();
    if (mode < 1 || mode > 3) return;
    if (mode != 3 && !InterlockedExchange(&done, 1)) {           /* also for the threads that are made later */
        const BOOL ok = SetProcessPriorityBoost(GetCurrentProcess(), TRUE);
        fprintf(stderr, "[place] Windows raises no thread of the program after a wait: %s (PS3_PLACE_SEAT=%d)\n", ok ? "ok" : "FAILED", mode);
    }
    if (mode == 2 || ps3_host_cpus() > FEW_CPUS) return;
    AcquireSRWLockExclusive(&s_hot_lock);
    if (!s_orders) find_order();
    const int cpu = s_orders > 1 ? s_order[home % s_orders] : -1;
    ReleaseSRWLockExclusive(&s_hot_lock);
    if (cpu >= 0) SetThreadIdealProcessor(GetCurrentThread(), (DWORD)cpu);
}
/* one of the picture's threads: main 0, the RSX threads 1 and 2, the driver's 3, the jobs' beside the main thread's processor */
static void hot_thread(HANDLE thread, int home)
{
    if (!park_mode() || ps3_host_cpus() > FEW_CPUS) return;
    AcquireSRWLockExclusive(&s_hot_lock);
    if (!s_orders) find_order();
    if (s_orders > 1 && s_hots < HOT_MOST && DuplicateHandle(GetCurrentProcess(), thread, GetCurrentProcess(), &s_hot[s_hots].h, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
        s_hot[s_hots].home = home;
        if (s_hot_pinned) hot_pin(s_hots, 1);
        s_hots++;
    }
    const int begin = s_orders > 1 && !s_watching;
    if (begin) s_watching = 1;
    ReleaseSRWLockExclusive(&s_hot_lock);
    if (!begin) return;
    HANDLE const h = CreateThread(NULL, 1u << 16, park_watch, NULL, 0, NULL);
    if (h) CloseHandle(h);
    atexit(park_said);
    fprintf(stderr, "[place] parked processors: %s (PS3_PLACE_PARKED=%d)\n", park_mode() >= 2 ? "meanwhile the picture's threads get one each" : "only counted", park_mode());
}

/* (mainperf) a name per role for the HUD's "top" thread and profilers, on the first placement
 * only and never over a name the thread already has (rsx_exec is named by its creator). */
void ps3_host_name_self(const char* nm)
{
    typedef HRESULT (WINAPI *sd_fn)(HANDLE, PCWSTR);
    typedef HRESULT (WINAPI *gd_fn)(HANDLE, PWSTR*);
    static sd_fn sd; static gd_fn gd; static int looked;
    if (!looked) {
        HMODULE k = GetModuleHandleW(L"kernel32.dll");
        sd = (sd_fn)(void*)GetProcAddress(k, "SetThreadDescription");
        gd = (gd_fn)(void*)GetProcAddress(k, "GetThreadDescription");
        looked = 1;
    }
    if (!sd || !nm) return;
    if (gd) {
        PWSTR cur = NULL;
        const int have = SUCCEEDED(gd(GetCurrentThread(), &cur)) && cur && cur[0];
        if (cur) LocalFree(cur);
        if (have) return;
    }
    WCHAR w[64]; int i = 0;
    for (; nm[i] && i < 63; i++) w[i] = (WCHAR)(unsigned char)nm[i];
    w[i] = 0;
    sd(GetCurrentThread(), w);
}

void ps3_host_place_self(int role)
{
    InitOnceExecuteOnce(&s_once, place_init, NULL, NULL);
    if (!t_placed) {
        const int home = role == PS3_PLACE_MAIN ? 0 : role == PS3_PLACE_RSX ? (InterlockedIncrement(&s_rsx_seen) == 1 ? 2 : 1)      /* the reader, then the recording thread */
                       : role == PS3_PLACE_JOB ? job_home((int)InterlockedIncrement(&s_jobs_seen) - 1) : -1;
        if (home >= 0) { hot_thread(GetCurrentThread(), home); seat(home); }
    }
    if (role == PS3_PLACE_JOB) role = PS3_PLACE_SPU;
    if (!t_placed && (role == PS3_PLACE_MAIN || role == PS3_PLACE_RSX || role == PS3_PLACE_SPU)) {
        static volatile LONG s_spu_n;
        char nm[16];
        if (role == PS3_PLACE_SPU) snprintf(nm, sizeof nm, "ps3-spu%ld", InterlockedIncrement(&s_spu_n) - 1);
        else snprintf(nm, sizeof nm, "%s", role == PS3_PLACE_MAIN ? "ps3-main" : "ps3-rsx");
        ps3_host_name_self(nm);
    }
    const int first = !t_placed;
    t_placed = 1;
    if (role == PS3_PLACE_MAIN) g_ps3_host_main_tid = GetCurrentThreadId();
    if (role >= 0 && role <= 4) place_thread_knobs(GetCurrentThread(), role);
    if (s_mode == PL_OFF || role < 0 || role > 4) return;
    if (role == PS3_PLACE_RSX && first && InterlockedIncrement(&s_rsx_placed) == 2) role = 5;   /* (mainperf) the exec thread */
    if (!s_n[role]) {
        /* a role with no set of its own: drop any earlier selection so the
         * thread follows the process default */
        SetThreadSelectedCpuSets(GetCurrentThread(), NULL, 0);
        return;
    }
    if (!SetThreadSelectedCpuSets(GetCurrentThread(), s_ids[role], s_n[role]))
        fprintf(stderr, "[place] SetThreadSelectedCpuSets(%s) failed (%lu)\n", role_name(role), GetLastError());
    else
        fprintf(stderr, "[place] thread %lu -> %s\n", GetCurrentThreadId(), role_name(role));
}

void ps3_host_place_self_once(int role)
{
    if (!t_placed) ps3_host_place_self(role);
}
int ps3_host_place_rsx_sibling(void) { return 0; }   /* (deck) Linux rsxcore only */
int ps3_host_place_main_live(int mode) { (void)mode; return 0; }

#else  /* !_WIN32 */
void ps3_host_place_driver(void* thread) { (void)thread; }
#include <stdlib.h>
#include <unistd.h>
#ifdef __linux__
#include <sched.h>
#endif
static int bud_logical(void)
{
    /* the process's CPU budget as it started: cached, so a thread that PS3_CPU_PLACE confined to fewer
     * CPUs (the RSX thread: one) still sizes its decisions for the whole budget */
    static int s_n;
    int c = __atomic_load_n(&s_n, __ATOMIC_RELAXED);
    if (c > 0) return c;
#ifdef __linux__
    cpu_set_t set;
    if (sched_getaffinity(0, sizeof set, &set) == 0) { const int n = CPU_COUNT(&set); if (n > 0) c = n; }
#endif
    if (c <= 0) { const long n = sysconf(_SC_NPROCESSORS_ONLN); c = n > 0 ? (int)n : 1; }
    __atomic_store_n(&s_n, c, __ATOMIC_RELAXED);
    return c;
}
int ps3_host_cpus(void)  { return bud_logical(); }
/* (specs, 2026-12-07) physical cores = the distinct (package, core id) pairs /sys lists for the CPUs in the affinity
 * mask (ps3_host_fast_cores counts them: fast + efficiency), as Windows counts them from its CPU sets. Before, half
 * the logical CPUs ("SMT assumed"): right on the Steam Deck (4C/8T), but an 8-core CPU without SMT counted as 4 and
 * so as scarce. Only when /sys says nothing: half the logical CPUs, as before. */
static int s_lx_total = -1;
int ps3_host_fast_cores(void);
int ps3_host_cores(void)
{
    if (__atomic_load_n(&s_lx_total, __ATOMIC_ACQUIRE) < 0) (void)ps3_host_fast_cores();
    const int t = __atomic_load_n(&s_lx_total, __ATOMIC_ACQUIRE);
    if (t > 0) return t;
    const int n = bud_logical(); return n > 1 ? n / 2 : 1;   /* SMT assumed */
}
/* (spoons2) fast cores from /sys: physical cores (package, core id) in the affinity mask; on a hybrid Intel CPU
 * only those listed in /sys/devices/cpu_core/cpus (the P-cores) */
#include <stdio.h>
#include <string.h>
static int s_lx_slow;
int ps3_host_fast_cores(void);
int ps3_host_slow_cores(void) { (void)ps3_host_fast_cores(); return s_lx_slow; }
int ps3_host_fast_cores(void)
{
    static int s_fc = -1;
    int c = __atomic_load_n(&s_fc, __ATOMIC_ACQUIRE);
    if (c >= 0) return c;
    int n = 0;
#ifdef __linux__
    unsigned char pcore[1024]; int hybrid = 0;
    memset(pcore, 1, sizeof pcore);
    { FILE* f = fopen("/sys/devices/cpu_core/cpus", "r");   /* e.g. "0-11" */
      if (f) {
          char line[512];
          if (fgets(line, sizeof line, f)) {
              hybrid = 1; memset(pcore, 0, sizeof pcore);
              for (char* t = strtok(line, ",\n"); t; t = strtok(NULL, ",\n")) {
                  int a = 0, b = 0;
                  const int k = sscanf(t, "%d-%d", &a, &b);
                  if (k == 1) b = a;
                  for (int i = a; k >= 1 && i <= b && i < 1024; i++) if (i >= 0) pcore[i] = 1;
              }
          }
          fclose(f);
      } }
    cpu_set_t set; CPU_ZERO(&set);
    if (sched_getaffinity(0, sizeof set, &set) == 0) {
        int keys[1024], nk = 0, skeys[1024], ns = 0;
        for (int i = 0; i < CPU_SETSIZE && i < 1024; i++) {
            if (!CPU_ISSET(i, &set)) continue;
            char p[128]; int pk = 0, co = i;
            snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/topology/physical_package_id", i);
            FILE* f = fopen(p, "r"); if (f) { if (fscanf(f, "%d", &pk) != 1) pk = 0; fclose(f); }
            snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/topology/core_id", i);
            f = fopen(p, "r"); if (f) { if (fscanf(f, "%d", &co) != 1) co = i; fclose(f); }
            const int key = pk * 4096 + co;
            int* K = pcore[i] ? keys : skeys; int* nn = pcore[i] ? &nk : &ns;
            int seen = 0;
            for (int k = 0; k < *nn; k++) seen |= K[k] == key;
            if (!seen && *nn < 1024) K[(*nn)++] = key;
        }
        n = nk; s_lx_slow = ns;
    }
    (void)hybrid;
#endif
    __atomic_store_n(&s_lx_total, n > 0 ? n + s_lx_slow : 0, __ATOMIC_RELEASE);   /* (specs) ps3_host_cores */
    if (n <= 0) { const int l = bud_logical(); n = l > 1 ? l / 2 : 1; s_lx_slow = 0; }   /* SMT assumed (not ps3_host_cores: it asks here) */
    __atomic_store_n(&s_fc, n, __ATOMIC_RELEASE);
    return n;
}
int ps3_host_core_scarce(void)
{
    const char* e = getenv("PS3_CORE_SCARCE");
    if (e && *e) return atoi(e) != 0;
    int below = 8;
    e = getenv("PS3_CORE_SCARCE_BELOW"); if (e && atoi(e) > 0) below = atoi(e);
    const int fast = ps3_host_fast_cores();
    return host_budget_scarce(fast, ps3_host_slow_cores(), below);
}
int ps3_host_few_cpus(void)
{
    const char* e = getenv("PS3_FEW_CPUS");
    if (e && *e) return atoi(e) != 0;
    const int fast = ps3_host_fast_cores();
    return host_budget_few(ps3_host_cpus(), fast, ps3_host_slow_cores());
}
#ifdef __linux__
#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/syscall.h>
/* PS3_CPU_PLACE=rsxcore (Linux): the RSX thread runs alone on the first hardware thread of the last core
 * (its sibling stays idle); every other thread of the process runs on the other cores. Measured on the
 * Steam Deck (4 cores / 8 threads, 7 busy game threads; 2026-11-16, city street, external taskset): 30.5 ->
 * 33.0 fps, 34.6 with the job 210 native. A helper thread re-applies the split once a second, because the
 * threads created later (driver, Vulkan workers) inherit their creator's CPU set. Other values: off. */
static pthread_once_t s_pl_once = PTHREAD_ONCE_INIT;
static int s_pl_mode;                       /* 1 = rsxcore */
static cpu_set_t s_rsx_set, s_rsx2_set, s_core_set;
static pid_t s_rsx_tid, s_rsx2_tid;     /* the RSX thread; with PS3RECOMP_RSX_SPLIT, its exec thread (the core's other CPU) */
/* (main1, ft1) PS3_CPU_PLACE_MAIN=core|cpu (with rsxcore; default off; bench only): the guest's main PPU thread pinned
 * to the first CPU of the next core down: `core` keeps that core's other CPU free of everything else (the main thread
 * runs without an SMT neighbour; the rest get the remaining cores), `cpu` gives that other CPU to the rest (only the
 * main thread's own CPU is taken out). Measured on the street (mt2, 2026-11-19): -1 to -2 % (`cpu`), -3.6 % (`core`).
 * The sets of all three modes are made at start, so PS3_LIVEAB can switch the mode while the game runs
 * (ps3_host_place_main_live). Off: s_rest_m[0] is the rest set as before, nothing else changes. */
static volatile int s_main_mode;            /* 0 off, 1 core, 2 cpu: the one in force */
static int s_main_ok[3];                    /* that mode's sets exist */
static cpu_set_t s_rest_m[3], s_main_set, s_main_core_m[3];
static pid_t s_main_tid;                    /* the thread placed as PS3_PLACE_MAIN (the process thread) */
static const cpu_set_t* pl_rest(void) { return &s_rest_m[__atomic_load_n(&s_main_mode, __ATOMIC_ACQUIRE)]; }
static _Thread_local int t_placed;

static int pl_siblings(int cpu, cpu_set_t* out)
{
    char path[96], buf[128];
    snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/topology/thread_siblings_list", cpu);
    FILE* f = fopen(path, "r");
    if (!f) return 0;
    const int ok = fgets(buf, sizeof buf, f) != NULL;
    fclose(f);
    if (!ok) return 0;
    CPU_ZERO(out);
    for (char* p = buf; *p && *p != '\n';) {           /* "6-7" or "6,7" or "6" */
        char* q; const long a = strtol(p, &q, 10); if (q == p) break;
        long b = a; p = q;
        if (*p == '-') { b = strtol(p + 1, &q, 10); p = q; }
        for (long c = a; c <= b && c < CPU_SETSIZE; c++) CPU_SET((int)c, out);
        if (*p == ',') p++;
    }
    return CPU_COUNT(out) > 0;
}

static void pl_init(void)
{
    (void)bud_logical();                            /* cache the whole budget before anything is confined */
    const char* e = getenv("PS3_CPU_PLACE");
    /* (deck) rsxcpu: the RSX thread alone on its CPU, but the core's other hardware thread is shared by the
     * rest (rsxcore leaves it idle) -- for scenes bound by the SPU / main threads, not the RSX thread */
    const int cpu_only = e && strcmp(e, "rsxcpu") == 0;
    if (!e || (strcmp(e, "rsxcore") != 0 && !cpu_only)) return;
    cpu_set_t all;
    if (sched_getaffinity(0, sizeof all, &all) != 0) return;
    int last = -1;
    for (int c = 0; c < CPU_SETSIZE; c++) if (CPU_ISSET(c, &all)) last = c;
    if (last < 0) return;
    if (!pl_siblings(last, &s_core_set)) { CPU_ZERO(&s_core_set); CPU_SET(last, &s_core_set); }
    int first = -1;
    for (int c = 0; c < CPU_SETSIZE; c++) if (CPU_ISSET(c, &s_core_set) && CPU_ISSET(c, &all)) { first = c; break; }
    if (first < 0) return;
    CPU_ZERO(&s_rsx_set); CPU_SET(first, &s_rsx_set);
    s_rsx2_set = s_core_set; CPU_CLR(first, &s_rsx2_set);
    if (!CPU_COUNT(&s_rsx2_set)) s_rsx2_set = s_rsx_set;          /* no SMT sibling: both share the one CPU */
    s_rest_m[0] = all;
    for (int c = 0; c < CPU_SETSIZE; c++) if (CPU_ISSET(c, &s_core_set)) CPU_CLR(c, &s_rest_m[0]);
    if (cpu_only) {           /* only the RSX thread's own CPU is taken out; the sweeper keeps others off it */
        s_rest_m[0] = all; CPU_CLR(first, &s_rest_m[0]);
        s_core_set = s_rsx_set;
    }
    if (CPU_COUNT(&s_rest_m[0]) < 4) {
        fprintf(stderr, "[place] PS3_CPU_PLACE=rsxcore: only %d CPUs would be left for the rest, off\n", CPU_COUNT(&s_rest_m[0]));
        return;
    }
    s_main_ok[0] = 1;
    {   /* (main1, ft1) PS3_CPU_PLACE_MAIN: the sets of modes 1 (core) and 2 (cpu) */
        int mlast = -1;
        for (int c = 0; c < CPU_SETSIZE; c++) if (CPU_ISSET(c, &s_rest_m[0])) mlast = c;
        cpu_set_t mcore;
        if (mlast >= 0 && pl_siblings(mlast, &mcore)) {
            int mfirst = -1;
            for (int c = 0; c < CPU_SETSIZE; c++) if (CPU_ISSET(c, &mcore) && CPU_ISSET(c, &s_rest_m[0])) { mfirst = c; break; }
            for (int m = 1; m <= 2 && mfirst >= 0; m++) {
                cpu_set_t rest2 = s_rest_m[0];
                if (m == 1) { for (int c = 0; c < CPU_SETSIZE; c++) if (CPU_ISSET(c, &mcore)) CPU_CLR(c, &rest2); }
                else CPU_CLR(mfirst, &rest2);
                if (CPU_COUNT(&rest2) < 3) continue;
                s_rest_m[m] = rest2;
                if (m == 1) s_main_core_m[1] = mcore; else { CPU_ZERO(&s_main_core_m[2]); CPU_SET(mfirst, &s_main_core_m[2]); }
                s_main_ok[m] = 1;
            }
            CPU_ZERO(&s_main_set); if (mfirst >= 0) CPU_SET(mfirst, &s_main_set);
        }
        const char* me = getenv("PS3_CPU_PLACE_MAIN");
        const int mm = me && !strcmp(me, "core") ? 1 : me && !strcmp(me, "cpu") ? 2 : 0;
        if (mm && s_main_ok[mm]) {
            int mc = -1;
            for (int c = 0; c < CPU_SETSIZE; c++) if (CPU_ISSET(c, &s_main_set)) { mc = c; break; }
            fprintf(stderr, "[place] PS3_CPU_PLACE_MAIN=%s: the main thread alone on CPU %d (%s), the rest on %d CPUs\n",
                    me, mc, mm == 1 ? "its core's other CPU idle" : "its core's other CPU shared", CPU_COUNT(&s_rest_m[mm]));
            __atomic_store_n(&s_main_mode, mm, __ATOMIC_RELEASE);
        }
    }
    s_pl_mode = 1;
    fprintf(stderr, "[place] PS3_CPU_PLACE=%s: the RSX thread alone on CPU %d (kept clear: CPUs", cpu_only ? "rsxcpu" : "rsxcore", first);
    for (int c = 0; c < CPU_SETSIZE; c++) if (CPU_ISSET(c, &s_core_set)) fprintf(stderr, " %d", c);
    fprintf(stderr, "), every other thread on the other %d CPUs\n", CPU_COUNT(pl_rest()));
}

static void* pl_sweeper(void* arg)
{
    (void)arg;
    sched_setaffinity(0, sizeof(cpu_set_t), pl_rest());
    for (;;) {
        sleep(1);
        DIR* d = opendir("/proc/self/task");
        if (!d) continue;
        const pid_t rsx = __atomic_load_n(&s_rsx_tid, __ATOMIC_ACQUIRE), rsx2 = __atomic_load_n(&s_rsx2_tid, __ATOMIC_ACQUIRE);
        struct dirent* de;
        while ((de = readdir(d)) != NULL) {
            const pid_t tid = (pid_t)atoi(de->d_name);
            if (tid <= 0 || tid == rsx || tid == rsx2) continue;
            const int mm = __atomic_load_n(&s_main_mode, __ATOMIC_ACQUIRE);   /* (main1, ft1) PS3_CPU_PLACE_MAIN */
            if (mm && tid == __atomic_load_n(&s_main_tid, __ATOMIC_ACQUIRE)) continue;
            cpu_set_t cur, x, y;
            if (sched_getaffinity(tid, sizeof cur, &cur) != 0) continue;
            CPU_AND(&x, &cur, &s_core_set);
            CPU_AND(&y, &cur, &s_main_core_m[mm]);
            if (CPU_COUNT(&x) || (mm && CPU_COUNT(&y))) sched_setaffinity(tid, sizeof s_rest_m[mm], &s_rest_m[mm]);
        }
        closedir(d);
    }
    return NULL;
}

void ps3_host_place_self(int role)
{
    pthread_once(&s_pl_once, pl_init);
    if (role == PS3_PLACE_JOB) role = PS3_PLACE_SPU;
    if (role == PS3_PLACE_MAIN) g_ps3_host_main_tid = (uint32_t)syscall(SYS_gettid);
    /* (deck) a name per role for profilers and work/bench/budget.py (the first placement only). Never the
     * process's own thread: its name is the process name tools look the game up by (pgrep -x). */
    if (!t_placed && (role == PS3_PLACE_MAIN || role == PS3_PLACE_RSX || role == PS3_PLACE_SPU) &&
        (pid_t)syscall(SYS_gettid) != getpid()) {
        static int s_spu_n;
        char nm[16];
        if (role == PS3_PLACE_SPU) snprintf(nm, sizeof nm, "ps3-spu%d", __atomic_fetch_add(&s_spu_n, 1, __ATOMIC_RELAXED));
        else snprintf(nm, sizeof nm, "%s", role == PS3_PLACE_MAIN ? "ps3-main" : "ps3-rsx");
        pthread_setname_np(pthread_self(), nm);
    }
    t_placed = 1;
    if (!s_pl_mode) return;
    if (role == PS3_PLACE_RSX) {
        pid_t none = 0;
        const pid_t me = (pid_t)syscall(SYS_gettid);
        if (__atomic_compare_exchange_n(&s_rsx_tid, &none, me, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            sched_setaffinity(0, sizeof s_rsx_set, &s_rsx_set);
            pthread_t t;
            if (pthread_create(&t, NULL, pl_sweeper, NULL) == 0) pthread_detach(t);
            fprintf(stderr, "[place] RSX thread %d placed alone\n", (int)me);
            return;
        }
        none = 0;
        if (__atomic_compare_exchange_n(&s_rsx2_tid, &none, me, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            sched_setaffinity(0, sizeof s_rsx2_set, &s_rsx2_set);
            fprintf(stderr, "[place] second RSX-role thread %d (the split's exec thread) on the RSX core's other CPU\n", (int)me);
            return;
        }
    }
    if (role == PS3_PLACE_MAIN) {   /* (main1, ft1) PS3_CPU_PLACE_MAIN: the main thread is remembered in every mode */
        pid_t none = 0;
        const pid_t me = (pid_t)syscall(SYS_gettid);
        if (__atomic_compare_exchange_n(&s_main_tid, &none, me, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) &&
            __atomic_load_n(&s_main_mode, __ATOMIC_ACQUIRE)) {
            sched_setaffinity(0, sizeof s_main_set, &s_main_set);
            fprintf(stderr, "[place] main thread %d placed alone\n", (int)me);
            return;
        }
    }
    sched_setaffinity(0, sizeof(cpu_set_t), pl_rest());   /* every other role, and a second RSX-role thread */
}
void ps3_host_place_self_once(int role) { if (!t_placed) ps3_host_place_self(role); }
void ps3_host_name_self(const char* nm) { if (nm) pthread_setname_np(pthread_self(), nm); }
/* (ft1) PS3_LIVEAB: PS3_CPU_PLACE_MAIN's mode while the game runs. The main thread goes to its CPU (or back to the
 * rest's set); every other thread that has the old mode's rest set, or a CPU the new mode keeps for the main thread,
 * gets the new rest set (threads placed elsewhere -- the RSX core -- keep theirs); the sweeper keeps it so. */
int ps3_host_place_main_live(int mode)
{
    pthread_once(&s_pl_once, pl_init);
    if (!s_pl_mode || mode < 0 || mode > 2 || !s_main_ok[mode]) return __atomic_load_n(&s_main_mode, __ATOMIC_ACQUIRE);
    const int old = __atomic_exchange_n(&s_main_mode, mode, __ATOMIC_ACQ_REL);
    if (old == mode) return mode;
    const pid_t mt = __atomic_load_n(&s_main_tid, __ATOMIC_ACQUIRE);
    const pid_t rsx = __atomic_load_n(&s_rsx_tid, __ATOMIC_ACQUIRE), rsx2 = __atomic_load_n(&s_rsx2_tid, __ATOMIC_ACQUIRE);
    if (mt) sched_setaffinity(mt, sizeof s_main_set, mode ? &s_main_set : &s_rest_m[0]);
    DIR* d = opendir("/proc/self/task");
    if (d) {
        struct dirent* de;
        while ((de = readdir(d)) != NULL) {
            const pid_t tid = (pid_t)atoi(de->d_name);
            if (tid <= 0 || tid == mt || tid == rsx || tid == rsx2) continue;
            cpu_set_t cur, y;
            if (sched_getaffinity(tid, sizeof cur, &cur) != 0) continue;
            CPU_AND(&y, &cur, &s_main_core_m[mode]);
            if (CPU_EQUAL(&cur, &s_rest_m[old]) || (mode && CPU_COUNT(&y))) sched_setaffinity(tid, sizeof s_rest_m[mode], &s_rest_m[mode]);
        }
        closedir(d);
    }
    return mode;
}
/* (deck) the calling thread on the RSX core's other hardware thread (rsxcore mode only), kept there by the
 * sweeper; 0 = not placed (another thread holds that slot, or rsxcore is off). */
int ps3_host_place_rsx_sibling(void)
{
    pthread_once(&s_pl_once, pl_init);
    t_placed = 1;
    if (!s_pl_mode) return 0;
    pid_t none = 0;
    const pid_t me = (pid_t)syscall(SYS_gettid);
    if (!__atomic_compare_exchange_n(&s_rsx2_tid, &none, me, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return 0;
    sched_setaffinity(0, sizeof s_rsx2_set, &s_rsx2_set);
    fprintf(stderr, "[place] thread %d on the RSX core's other CPU\n", (int)me);
    return 1;
}
#else
void ps3_host_place_self(int role) { (void)role; }
void ps3_host_name_self(const char* nm) { (void)nm; }
void ps3_host_place_self_once(int role) { (void)role; }
int ps3_host_place_rsx_sibling(void) { return 0; }
int ps3_host_place_main_live(int mode) { (void)mode; return 0; }
#endif
#endif

/* (spoons2) "small CPU": 6 fast cores or fewer (the maintainer's line for the far-work cuts, small-spoons item 9);
 * PS3_SMALL_CPU=0/1 forces it. From the core map only (no timing). */
#include <stdio.h>
#include <stdlib.h>
int ps3_host_small_cpu(void)
{
    static int s_small = -1;
    int v = __atomic_load_n(&s_small, __ATOMIC_ACQUIRE);
    if (v >= 0) return v;
    /* an efficiency core counts as half a performance core: a 6P + 8E desktop chip (13600K: 6 + 4 = 10) is not
     * small; a 6-core chip with no E-cores (6), a 4P + 4E laptop chip (6) and the test masks 6C/6T and 4C/8T are */
    const int fc = ps3_host_fast_cores(), sc = ps3_host_slow_cores();
    const char* e = getenv("PS3_SMALL_CPU");
    const int forced = e && *e;
    v = forced ? atoi(e) != 0 : 2 * fc + sc <= 12;
    __atomic_store_n(&s_small, v, __ATOMIC_RELEASE);
    fprintf(stderr, "[place] small CPU: %s (%d fast + %d efficiency cores in the mask%s; the far-work cuts follow it)\n",
            v ? "yes" : "no", fc, sc, forced ? ", forced by PS3_SMALL_CPU" : "; line: 6 fast cores or fewer, an E-core counts half");
    return v;
}

/* ---- (specs, 2026-12-07) the machine as the CPU and the OS report it -- never a timing ------------------------
 * The maintainer's rule (work/maps/specs-not-gauges/AUDIT.md): a choice about the machine comes from what the OS or
 * the CPU reports, not from timing something at start-up (a busy PC makes any timing follow whatever else runs).
 *
 * ps3_host_tsc_per_us: the TSC's rate, for the spin-then-sleep waits that count TSC ticks (rsx_split.c,
 * vk_threaded_rec.h). Each used to time it against QueryPerformanceCounter for 2 ms at start-up; one preemption in
 * that window put it up to ~50% off, and every spin length with it. Now, in order:
 *   1. CPUID leaf 15h, when it names the crystal (Intel from Ice Lake / Alder Lake on): exact;
 *   2. Windows: the processor's ~MHz in the registry (HKLM\HARDWARE\DESCRIPTION\System\CentralProcessor\0, written
 *      by Windows at boot: the nominal clock, which an invariant TSC runs at on Intel and AMD);
 *      Linux: /sys/devices/system/cpu/cpu0/cpufreq/base_frequency (intel_pstate) when it is there;
 *   3. CPUID leaf 16h (the base MHz, Intel);
 *   4. the brand string's "@ 3.50GHz" (Intel);
 *   5. 3000 ticks/us, said as "assumed".
 * PS3_TSC_CALIB=1: the old timed 2 ms instead (comparison only).
 *
 * ps3_host_specs_line: one "[specs]" line on stderr (the session's stderr.log): what follows from the machine. Which machine it is
 * stands in the "[port]" lines (runtime/diag/ps3_start_block.c). The Vulkan backend calls it once the GPU is known. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
#  define HS_X86 1
#  if defined(_MSC_VER)
#    include <intrin.h>
static void hs_cpuid(unsigned leaf, unsigned sub, unsigned r[4])
{ int x[4]; __cpuidex(x, (int)leaf, (int)sub); r[0] = (unsigned)x[0]; r[1] = (unsigned)x[1]; r[2] = (unsigned)x[2]; r[3] = (unsigned)x[3]; }
#  else
#    include <cpuid.h>
#    include <x86intrin.h>
static void hs_cpuid(unsigned leaf, unsigned sub, unsigned r[4]) { __cpuid_count(leaf, sub, r[0], r[1], r[2], r[3]); }
#  endif
static unsigned long long hs_rdtsc(void) { return __rdtsc(); }
#endif
#ifdef _WIN32
#  include <winreg.h>
#  include <winioctl.h>
#  pragma comment(lib, "advapi32.lib")
#else
#  include <fcntl.h>
#  include <unistd.h>
#  include <sys/stat.h>
#  ifdef __linux__
#    include <sys/sysmacros.h>
#  endif
#endif

#ifdef HS_X86
static unsigned hs_max_leaf(unsigned base) { unsigned r[4]; hs_cpuid(base, 0, r); return r[0]; }
static void hs_brand(char out[49])
{
    out[0] = 0;
    if (hs_max_leaf(0x80000000u) < 0x80000004u) return;
    unsigned r[12];
    for (unsigned i = 0; i < 3; i++) hs_cpuid(0x80000002u + i, 0, r + 4 * i);
    memcpy(out, r, 48); out[48] = 0;
    char* s = out; while (*s == ' ') s++;
    if (s != out) memmove(out, s, strlen(s) + 1);
    for (size_t n = strlen(out); n && out[n - 1] == ' '; n--) out[n - 1] = 0;
}
#endif

static double s_hs_tsc;                /* ticks per microsecond; 0 = not read yet */
static const char* volatile s_hs_tsc_src = "";
static int s_hs_tsc_inv = -1;          /* CPUID 80000007h EDX bit 8: invariant TSC (-1 unknown) */

static double hs_tsc_timed(void)       /* PS3_TSC_CALIB=1 only: the old way */
{
#if defined(HS_X86) && defined(_WIN32)
    LARGE_INTEGER f, a, b; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&a);
    const unsigned long long c0 = hs_rdtsc();
    do { QueryPerformanceCounter(&b); } while ((b.QuadPart - a.QuadPart) * 500 < f.QuadPart);
    const double us = (double)(b.QuadPart - a.QuadPart) * 1e6 / (double)f.QuadPart;
    return us > 0 ? (double)(hs_rdtsc() - c0) / us : 0.0;
#elif defined(HS_X86)
    struct timespec a, b; clock_gettime(CLOCK_MONOTONIC, &a);
    const unsigned long long c0 = hs_rdtsc();
    do { clock_gettime(CLOCK_MONOTONIC, &b); } while ((b.tv_sec - a.tv_sec) * 1000000000ll + (b.tv_nsec - a.tv_nsec) < 2000000ll);
    const double us = ((b.tv_sec - a.tv_sec) * 1000000000ll + (b.tv_nsec - a.tv_nsec)) / 1000.0;
    return us > 0 ? (double)(hs_rdtsc() - c0) / us : 0.0;
#else
    return 0.0;
#endif
}

double ps3_host_tsc_per_us(void)
{
    double v; __atomic_load(&s_hs_tsc, &v, __ATOMIC_ACQUIRE);
    if (v > 0) return v;
    const char* src = "assumed";
    const char* e = getenv("PS3_TSC_CALIB");
    if (e && e[0] == '1') { v = hs_tsc_timed(); if (v > 0) src = "timed 2 ms, PS3_TSC_CALIB=1"; }
#ifdef HS_X86
    if (s_hs_tsc_inv < 0 && hs_max_leaf(0x80000000u) >= 0x80000007u) { unsigned r[4]; hs_cpuid(0x80000007u, 0, r); s_hs_tsc_inv = (r[3] >> 8) & 1; }
    const unsigned maxl = hs_max_leaf(0);
    if (v <= 0 && maxl >= 0x15) {
        unsigned r[4]; hs_cpuid(0x15, 0, r);   /* eax denominator, ebx numerator, ecx crystal Hz */
        if (r[0] && r[1] && r[2]) { v = (double)r[2] * (double)r[1] / (double)r[0] / 1e6; src = "CPUID 15h"; }
    }
#endif
#ifdef _WIN32
    if (v <= 0) {
        DWORD mhz = 0, sz = sizeof mhz;
        if (RegGetValueA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", "~MHz",
                         RRF_RT_REG_DWORD, NULL, &mhz, &sz) == ERROR_SUCCESS && mhz >= 200 && mhz <= 20000) {
            v = (double)mhz; src = "Windows ~MHz";
        }
    }
#elif defined(__linux__)
    if (v <= 0) {
        FILE* f = fopen("/sys/devices/system/cpu/cpu0/cpufreq/base_frequency", "r");   /* kHz */
        if (f) { long k = 0; if (fscanf(f, "%ld", &k) == 1 && k >= 200000 && k <= 20000000) { v = k / 1000.0; src = "/sys base_frequency"; } fclose(f); }
    }
#endif
#ifdef HS_X86
    if (v <= 0 && maxl >= 0x16) {
        unsigned r[4]; hs_cpuid(0x16, 0, r);
        if ((r[0] & 0xFFFF) >= 200) { v = (double)(r[0] & 0xFFFF); src = "CPUID 16h"; }
    }
    if (v <= 0) {
        char b[49]; hs_brand(b);
        const char* at = strstr(b, "@ ");
        double g = 0;
        if (at && sscanf(at + 2, "%lfGHz", &g) == 1 && g > 0.2 && g < 20) { v = g * 1000.0; src = "brand string"; }
    }
#endif
    if (v <= 0) { v = 3000.0; src = "assumed"; }
    s_hs_tsc_src = src;
    __atomic_store(&s_hs_tsc, &v, __ATOMIC_RELEASE);   /* a race writes the same value */
    return v;
}

/* the disk class of a folder's volume, from the OS: 1 solid state, 2 hard disk, 0 unknown (as ppu_fs_cache.h) */
static int hs_disk_class(const char* dir)
{
    if (!dir || !*dir) return 0;
#ifdef _WIN32
    HANDLE h = CreateFileA(dir, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    wchar_t p[MAX_PATH + 8];
    const DWORD n = GetFinalPathNameByHandleW(h, p, MAX_PATH, VOLUME_NAME_GUID);
    CloseHandle(h);
    if (!n || n >= MAX_PATH || wcsncmp(p, L"\\\\?\\Volume{", 11) != 0) return 0;
    wchar_t* end = wcschr(p + 11, L'}');
    if (!end) return 0;
    end[1] = 0;
    p[2] = L'.';
    HANDLE v = CreateFileW(p, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (v == INVALID_HANDLE_VALUE) return 0;
    STORAGE_PROPERTY_QUERY q; memset(&q, 0, sizeof q);
    q.PropertyId = StorageDeviceSeekPenaltyProperty; q.QueryType = PropertyStandardQuery;
    DEVICE_SEEK_PENALTY_DESCRIPTOR d; memset(&d, 0, sizeof d); DWORD got = 0;
    const BOOL ok = DeviceIoControl(v, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof q, &d, sizeof d, &got, NULL);
    CloseHandle(v);
    if (!ok || got < sizeof d) return 0;
    return d.IncursSeekPenalty ? 2 : 1;
#elif defined(__linux__)
    struct stat st;
    if (stat(dir, &st) != 0) return 0;
    for (int up = 0; up < 2; up++) {
        char path[128];
        snprintf(path, sizeof path, up ? "/sys/dev/block/%u:%u/../queue/rotational" : "/sys/dev/block/%u:%u/queue/rotational",
                 major(st.st_dev), minor(st.st_dev));
        FILE* f = fopen(path, "r");
        if (!f) continue;
        int r = -1;
        if (fscanf(f, "%d", &r) != 1) r = -1;
        fclose(f);
        if (r == 0) return 1;
        if (r == 1) return 2;
    }
    return 0;
#else
    return 0;
#endif
}

int ps3_host_avx2(void)
{
#ifdef HS_X86
    const char* e = getenv("PS3_CPU_LEVEL");              /* test: a processor of level 2 (ps3_cpu_check.c) */
    unsigned r7[4] = { 0, 0, 0, 0 };
    if (e && (*e == '1' || *e == '2')) return 0;
    if (hs_max_leaf(0) >= 7) hs_cpuid(7, 0, r7);
    return (r7[1] >> 5) & 1;
#else
    return 1;
#endif
}

void ps3_host_specs_line(int lowend)
{
    static int s_done;
    if (__atomic_exchange_n(&s_done, 1, __ATOMIC_ACQ_REL)) return;
    const int scarce = ps3_host_core_scarce(), few = ps3_host_few_cpus(), small = ps3_host_small_cpu();
    const int disk = hs_disk_class(getenv("PS3_VFS_ROOT"));
    const double tpu = ps3_host_tsc_per_us();
    fprintf(stderr,
            "[specs] game disk %s; TSC %.1f ticks/us (%s%s) -> cores %s%s, small CPU %s (far-work cuts %s), low-end GPU defaults %s. "
            "All read from the OS / CPU, no timing.\n",
            disk == 1 ? "solid state" : disk == 2 ? "hard disk" : "unknown", tpu, s_hs_tsc_src,
            s_hs_tsc_inv == 1 ? ", invariant" : s_hs_tsc_inv == 0 ? ", NOT invariant" : "",
            scarce ? "scarce (waits block, high QoS + priority)" : "plenty (waits spin first)", few ? ", waits sleep soon" : "", small ? "yes" : "no",
            small ? "on" : "off", lowend < 0 ? "not asked (headless)" : lowend ? "yes" : "no");
}
