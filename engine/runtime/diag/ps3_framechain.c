/* ps3_framechain.c -- PS3_FRAME_CHAIN=1: which thread each picture waited for. What the threads note, and why: ps3_framechain.h.
 *
 * A helper thread looks at the notes every 60 ms, when a picture is old enough that every wait of its time has ended. For each picture it
 * goes back from its present to the present before it:
 *   - the thread it stands at ran from the end of its last wait until here: that piece is that thread's;
 *   - its wait was ended by another thread at some moment: from there to here is the wake-up ("late"), then it goes on at that
 *     thread and that moment;
 *   - a wait for the card, the window or the cap's beat has nobody to go on at: the piece is theirs, and it goes on before it.
 * Of a piece in which a thread ran, the part without processor time is told apart ("held up": it wanted a core and had none, or it was
 * in a call into Windows that nobody notes here).
 *
 * The table: "[chain]" in the log every 30 s of play and at the end. Counted are pictures while the world's clock runs, from
 * 3 s after it began on, without those over 100 ms.
 * Under it every thread of the process by name, with what it ran since the table before: the sound's, the films', the driver's own.
 *
 * PS3RECOMP_PLAYLOG_OVER_MS=<ms>: the same notes, and a CORES line in the play log for each picture that much longer than the ones
 * before it (no table without PS3_FRAME_CHAIN). For the main thread, the reader, the recording thread and the driver's thread, in ms:
 * ran / wanted a core and had none / was woken and not there yet / asleep / looked instead of sleeping. The job threads together. Then
 * how many processors the process may use, and of their time around that picture: ours %, other programs' %, idle %, and how many of
 * them Windows had parked (host_place.h: a woken thread waits for one that is not, even while a parked one stands idle).
 * Then a WAITS line: the longest waits of the main thread, the reader, the recording thread and the driver's thread in that picture, as
 * <thread>=<whose turn it was>@<which wait>:<ms until somebody ended it>+<ms until the thread ran again>/<who ended it>. */
#include "ps3emu/ps3_framechain.h"
#include "../platform/host_place.h"

#if defined(_WIN32) && (defined(__x86_64__) || defined(_M_X64))
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint64_t u64;
typedef uint32_t u32;

enum { G_MAIN, G_READER, G_RECORD, G_DRIVER, G_JOBS, G_CARD, G_WINDOW, G_LIMIT, G_SYSTEM, G_PACED, G_OTHER, GROUPS };
static const char* const s_group[GROUPS] = {
    "main thread", "command reader", "recording thread", "driver's thread", "job threads", "(the card)", "(the window)", "(the frame cap)",
    "(main: system calls)", "(a fence held back)", "(somebody else)" };
enum { RAN, HELD, LATE, KINDS };
enum { MODS = 40, PARTS = 160, FRAMES = 24576, OLD_MS = 60, PARTS_SHOWN = 24, MODS_SHOWN = 12 };

typedef struct { u64 len; u32 piece[GROUPS][KINDS], mod[MODS], part[PARTS]; } frame;     /* cycles; a frame is far below 2^32 of them */

static ps3_fc_state* const S = &g_ps3_fc;
static frame* s_frame;
static u32 s_frames, s_seen, s_left_out;
static u32 s_mod[MODS], s_mods = 1;                     /* 0 = between two jobs */
static struct { u32 who, before, behind; } s_part[PARTS];       /* the thread, the wait before and the one behind */
static u32 s_parts = 1;                                 /* 0 = the rest */
static u64 s_steps[GROUPS];                             /* how often the way went on at each */
static struct { u64 wait[PS3_FC_ROLES], awake, ran, held, waits; u32 at; } s_thr[PS3_FC_THREADS];
static u64 s_play;                                      /* cycles in the pictures counted */
static u64 s_tsc0, s_qpc0;
static SRWLOCK s_lock = SRWLOCK_INIT;
enum { PARK_LOOKS = 256, PARK_MS = 5 };                 /* Windows decides about parking every 15 ms or so */
static struct { u64 t; u32 parked, allowed; } s_park[PARK_LOOKS];
static u32 s_parks;
static u64 s_park_sum, s_park_all;                      /* since the start: parked, allowed */

static int group_of(int who) { return who < PS3_FC_JOB0 ? who : who < PS3_FC_THREADS ? G_JOBS : G_OTHER; }
static u32 mod_slot(u32 module)
{
    for (u32 i = 1; i < s_mods; i++) if (s_mod[i] == module) return i;
    if (s_mods == MODS) return MODS - 1;
    s_mod[s_mods] = module;
    return s_mods++;
}
static u32 part_slot(u32 who, u32 before, u32 behind)
{
    for (u32 i = 1; i < s_parts; i++) if (s_part[i].who == who && s_part[i].before == before && s_part[i].behind == behind) return i;
    if (s_parts == PARTS) return 0;
    s_part[s_parts].who = who; s_part[s_parts].before = before; s_part[s_parts].behind = behind;
    return s_parts++;
}
/* a wait by name: an address in the game, a line of a source file, or the number the port gave it */
static const char* wait_name(char* buf, size_t size, u32 what)
{
    if (what & PS3_FC_LINE) snprintf(buf, size, "line %u", what & ~(u32)PS3_FC_LINE);
    else snprintf(buf, size, what < 0x10000u ? "%u" : "%08X", what);
    return buf;
}

/* ---- the notes, read backwards ---- */
static struct { int64_t w, end, low, j, jlow; } s_at[PS3_FC_THREADS];
static const ps3_fc_wait* wait_of(int who, int64_t i) { return &S->t[who].w[(u64)i & (PS3_FC_WAITS - 1u)]; }
static const ps3_fc_job* job_of(int who, int64_t i) { return &S->t[who].j[(u64)i & (PS3_FC_JOBS_KEPT - 1u)]; }
static void rewind_all(void)
{
    for (int i = 0; i < PS3_FC_THREADS; i++) {
        const int64_t n = __atomic_load_n(&S->t[i].nw, __ATOMIC_ACQUIRE), j = __atomic_load_n(&S->t[i].nj, __ATOMIC_ACQUIRE);
        s_at[i].end = n; s_at[i].w = n - 1; s_at[i].low = n > PS3_FC_WAITS - 2048 ? n - (PS3_FC_WAITS - 2048) : 0;
        s_at[i].j = j - 1; s_at[i].jlow = j > PS3_FC_JOBS_KEPT - 4096 ? j - (PS3_FC_JOBS_KEPT - 4096) : 0;
    }
}
/* the last wait of `who` that was over at t. Asked for ever earlier times */
static const ps3_fc_wait* last_wait(int who, u64 t)
{
    while (s_at[who].w >= s_at[who].low && wait_of(who, s_at[who].w)->t1 > t) s_at[who].w--;
    return s_at[who].w >= s_at[who].low ? wait_of(who, s_at[who].w) : NULL;
}
/* how much of from..to went into jobs on that thread */
static u64 jobs_in(frame* f, int who, u64 from, u64 to)
{
    u64 sum = 0;
    int64_t i = s_at[who].j;
    while (i >= s_at[who].jlow && job_of(who, i)->t0 >= to) i--;
    for (; i >= s_at[who].jlow; i--) {
        const ps3_fc_job* const j = job_of(who, i);
        if (j->t1 <= from) break;
        const u64 a = j->t0 > from ? j->t0 : from, b = j->t1 < to ? j->t1 : to;
        if (b <= a) continue;
        sum += b - a;
        f->mod[mod_slot(j->module)] += (u32)(b - a);
        if (j->t0 < from) break;
    }
    s_at[who].j = i;
    return sum;
}
/* the job thread whose job ended last before t (a moment of grace: the counter is seen before the note is written) */
static int last_job(u64 t, u64 not_before, u64* end)
{
    int best = -1;
    for (int k = PS3_FC_JOB0; k < PS3_FC_THREADS; k++) {
        int64_t i = s_at[k].j;
        while (i >= s_at[k].jlow && job_of(k, i)->t1 > t + 9000u) i--;
        if (i < s_at[k].jlow) continue;
        const u64 e = job_of(k, i)->t1;
        if (e >= not_before && (best < 0 || e > *end)) { best = k; *end = e; }
    }
    return best;
}
/* the part of the time between two waits in which the thread had a core */
static double had_core(const ps3_fc_wait* before, const ps3_fc_wait* behind)
{
    if (!before || !behind || behind->t0 <= before->t1) return 1.0;
    const double r = (double)(int64_t)(behind->c0 - before->c1) / (double)(behind->t0 - before->t1);
    return r < 0.0 ? 0.0 : r > 1.0 ? 1.0 : r;
}

static void way_back(frame* f, u64 from, u64 to, int who)
{
    u64 t = to;
    rewind_all();
    for (int steps = 0; t > from; steps++) {
        if (steps > 5000 || who >= PS3_FC_THREADS) { f->piece[G_OTHER][RAN] += (u32)(t - from); return; }
        const int g = group_of(who);
        const ps3_fc_wait* const b = last_wait(who, t);
        const ps3_fc_wait* const a = s_at[who].w + 1 < s_at[who].end && s_at[who].w + 1 >= s_at[who].low ? wait_of(who, s_at[who].w + 1) : NULL;
        if (a && a->t0 < t) {                           /* it had done its part and waited again already */
            const u64 s = a->t0 > from ? a->t0 : from;
            f->piece[g][LATE] += (u32)(t - s);
            t = s;
            continue;
        }
        const u64 s = b && b->t1 > from ? b->t1 : from;
        if (s < t) {
            const double core = had_core(b, a);
            const u32 ran = (u32)((double)(t - s) * core), jobs = (u32)jobs_in(f, who, s, t), rest = (u32)(t - s) > jobs ? (u32)(t - s) - jobs : 0;
            f->piece[g][RAN] += ran; f->piece[g][HELD] += (u32)(t - s) - ran;
            if (g == G_JOBS) f->mod[0] += rest;
            else f->part[part_slot((u32)who, b ? b->what : 0, a ? a->what : 0)] += rest;
            t = s;
        }
        if (t <= from || !b) { if (t > from) f->piece[G_OTHER][RAN] += (u32)(t - from); return; }
        /* that wait: who ended it? */
        const u64 began = b->t0 > from ? b->t0 : from, rung = b->rung >> 4;
        const int by = (int)(b->rung & 15u);
        if (b->on == PS3_FC_CARD || b->on == PS3_FC_WINDOW || b->on == PS3_FC_LIMIT || b->on == PS3_FC_SYSTEM) {
            const int h = b->on == PS3_FC_CARD ? G_CARD : b->on == PS3_FC_WINDOW ? G_WINDOW : b->on == PS3_FC_LIMIT ? G_LIMIT : G_SYSTEM;
            f->piece[h][RAN] += (u32)(t - began);
            s_steps[h]++;
            t = began;
            continue;
        }
        if (rung > b->t0 && rung <= b->t1) {
            const u64 r = rung > from ? rung : from;
            f->piece[g][LATE] += (u32)(t - r);
            t = r;
            if (by < PS3_FC_THREADS && by != who) { who = by; s_steps[group_of(by)]++; continue; }
            const int h = by == who ? G_PACED : G_OTHER;
            f->piece[h][RAN] += (u32)(t - began);
            s_steps[h]++;
            t = began;
            continue;
        }
        if (b->on < PS3_FC_THREADS) { who = (int)b->on; s_steps[group_of(who)]++; continue; }        /* nobody had to wake it: it saw it at once */
        if (g != G_JOBS) {
            u64 end = 0;
            const int k = last_job(t, b->t0, &end);
            if (k >= 0) { who = k; if (end < t) t = end > from ? end : from; s_steps[G_JOBS]++; continue; }
        }
        f->piece[g == G_JOBS ? G_JOBS : G_OTHER][LATE] += (u32)(t - began);                          /* work was there, and it found it late */
        t = began;
    }
}

/* what each thread did meanwhile */
static void threads(u64 from, u64 to)
{
    for (int i = 0; i < PS3_FC_THREADS; i++) {
        const u32 n = __atomic_load_n(&S->t[i].nw, __ATOMIC_ACQUIRE);
        if (n - s_thr[i].at > PS3_FC_WAITS - 2048) s_thr[i].at = n - (PS3_FC_WAITS - 2048);
        while (s_thr[i].at != n && wait_of(i, s_thr[i].at)->t1 <= from) s_thr[i].at++;
        const ps3_fc_wait* before = s_thr[i].at ? wait_of(i, (int64_t)s_thr[i].at - 1) : NULL;
        for (u32 k = s_thr[i].at; k != n; k++) {
            const ps3_fc_wait* const w = wait_of(i, k);
            if (before) {
                const u64 a = before->t1 > from ? before->t1 : from, b = w->t0 < to ? w->t0 : to;
                if (b > a) { const u64 ran = (u64)((double)(b - a) * had_core(before, w)); s_thr[i].ran += ran; s_thr[i].held += b - a - ran; }
            }
            if (w->t0 >= to) break;
            const u64 a = w->t0 > from ? w->t0 : from, b = w->t1 < to ? w->t1 : to;
            if (b > a) {
                const double busy = (double)(int64_t)(w->c1 - w->c0) / (double)(w->t1 - w->t0);
                s_thr[i].wait[w->on < PS3_FC_ROLES ? w->on : PS3_FC_SYSTEM] += b - a;
                s_thr[i].awake += (u64)((double)(b - a) * (busy < 0.0 ? 0.0 : busy > 1.0 ? 1.0 : busy));
                s_thr[i].waits++;
            }
            before = w;
        }
    }
}

/* ---- the table ---- */
static int by_len(const void* a, const void* b) { const u64 x = ((const frame*)a)->len, y = ((const frame*)b)->len; return x < y ? -1 : x > y; }
typedef struct { double all, slow; u32 i; } row;
static int by_all(const void* a, const void* b) { const double x = ((const row*)a)->all, y = ((const row*)b)->all; return x > y ? -1 : x < y; }

static void print_table(const char* when)
{
    static frame* f;                                    /* a sorted copy: the pictures go on */
    const u32 n = s_frames;
    if (n < 20) { fprintf(stderr, "[chain] %s: only %u pictures of the running world, no table\n", when, n); return; }
    if (!f && !(f = (frame*)malloc(sizeof(frame) * FRAMES))) return;
    memcpy(f, s_frame, sizeof(frame) * n);
    qsort(f, n, sizeof *f, by_len);
    LARGE_INTEGER q, hz; QueryPerformanceCounter(&q); QueryPerformanceFrequency(&hz);
    const double us = (double)(__rdtsc() - s_tsc0) / ((double)((u64)q.QuadPart - s_qpc0) * 1e6 / (double)hz.QuadPart);     /* cycles */
    const u32 slow = n - n / 10u;                       /* from here on: the slowest tenth */
    double piece[2][GROUPS][KINDS] = { { { 0 } } }, len[2] = { 0 }, mod[2][MODS] = { { 0 } }, part[2][PARTS] = { { 0 } };
    u32 most[GROUPS] = { 0 };
    for (u32 i = 0; i < n; i++) {
        u32 best = 0, top = 0;
        for (int g = 0; g < GROUPS; g++) {
            u32 sum = 0;
            for (int k = 0; k < KINDS; k++) { sum += f[i].piece[g][k]; piece[0][g][k] += f[i].piece[g][k]; if (i >= slow) piece[1][g][k] += f[i].piece[g][k]; }
            if (sum > top) { top = sum; best = (u32)g; }
        }
        most[best]++;
        for (int m = 0; m < MODS; m++) { mod[0][m] += f[i].mod[m]; if (i >= slow) mod[1][m] += f[i].mod[m]; }
        for (int m = 0; m < PARTS; m++) { part[0][m] += f[i].part[m]; if (i >= slow) part[1][m] += f[i].part[m]; }
        len[0] += (double)f[i].len; if (i >= slow) len[1] += (double)f[i].len;
    }
    const double per[2] = { 1.0 / (us * n), 1.0 / (us * (n - slow)) };
    fprintf(stderr, "[chain] ===== %s: %u pictures of the running world, %.2f ms each (middle %.2f, slowest tenth %.2f); %u over 100 ms left out\n",
            when, n, len[0] * per[0] / 1e3, (double)f[n / 2].len / us / 1e3, len[1] * per[1] / 1e3, s_left_out);
    fprintf(stderr, "[chain] The way back from each picture to the one before: only what is on it makes the picture late. us a picture\n");
    fprintf(stderr, "[chain] %-22s %8s %5s %8s %8s %8s %7s %9s | slowest tenth: %8s %5s %8s %8s\n", "at", "in all", "%", "worked", "held up", "woke up",
            "times", "most in", "in all", "%", "held up", "woke up");
    for (int g = 0; g < GROUPS; g++) {
        double a[2] = { 0 };
        for (int k = 0; k < KINDS; k++) { a[0] += piece[0][g][k]; a[1] += piece[1][g][k]; }
        if (a[0] * per[0] < 0.05 && !most[g]) continue;
        fprintf(stderr, "[chain] %-22s %8.0f %5.1f %8.0f %8.0f %8.0f %7.1f %8.1f%% |                %8.0f %5.1f %8.0f %8.0f\n", s_group[g], a[0] * per[0],
                100.0 * a[0] / len[0], piece[0][g][RAN] * per[0], piece[0][g][HELD] * per[0], piece[0][g][LATE] * per[0], (double)s_steps[g] / n,
                100.0 * most[g] / n, a[1] * per[1], 100.0 * a[1] / len[1], piece[1][g][HELD] * per[1], piece[1][g][LATE] * per[1]);
    }
    row r[PARTS];
    u32 k = 0;
    for (u32 i = 0; i < s_parts; i++) { r[k].all = part[0][i] * per[0]; r[k].slow = part[1][i] * per[1]; r[k++].i = i; }
    qsort(r, k, sizeof *r, by_all);
    fprintf(stderr, "[chain] The threads' shares of it, by the waits around them (an address in the game, a line of the source, or the port's number for it):\n");
    for (u32 i = 0; i < k && i < PARTS_SHOWN && r[i].all >= 1.0; i++) {
        char x[24], y[24], name[80];
        if (!r[i].i) snprintf(name, sizeof name, "the rest");
        else snprintf(name, sizeof name, "%s from %s to %s", s_group[s_part[r[i].i].who], wait_name(x, sizeof x, s_part[r[i].i].before), wait_name(y, sizeof y, s_part[r[i].i].behind));
        fprintf(stderr, "[chain]   %-50s %8.0f | slowest tenth %8.0f\n", name, r[i].all, r[i].slow);
    }
    k = 0;
    for (u32 i = 0; i < s_mods; i++) { r[k].all = mod[0][i] * per[0]; r[k].slow = mod[1][i] * per[1]; r[k++].i = i; }
    qsort(r, k, sizeof *r, by_all);
    fprintf(stderr, "[chain] The jobs' share of it, by module (\"between\" = taking the next one):\n");
    for (u32 i = 0; i < k && i < MODS_SHOWN && r[i].all >= 1.0; i++) {
        char name[24];
        if (r[i].i) snprintf(name, sizeof name, "module %u", s_mod[r[i].i]); else snprintf(name, sizeof name, "between");
        fprintf(stderr, "[chain]   %-50s %8.0f | slowest tenth %8.0f\n", name, r[i].all, r[i].slow);
    }
    fprintf(stderr, "[chain] What each thread does in an average picture, on the way or not (us; \"awake\" = of its waits, looking instead of sleeping):\n");
    fprintf(stderr, "[chain] %-18s %7s %7s | %5s %7s  waits for: main  reader  record.  driver    jobs    card  window     cap  system\n", "thread", "works", "held up", "waits", "awake");
    const double p = (double)n / (double)(s_play ? s_play : 1) * (len[0] * per[0]) / n;       /* cycles of all pictures -> us a picture */
    for (int i = 0; i < PS3_FC_THREADS; i++) {
        if (!s_thr[i].ran && !s_thr[i].waits) continue;
        char name[24];
        if (i < PS3_FC_JOB0) snprintf(name, sizeof name, "%s", s_group[i]); else snprintf(name, sizeof name, "job thread %d", i - PS3_FC_JOB0);
        const u64* const w = s_thr[i].wait;
        fprintf(stderr, "[chain] %-18s %7.0f %7.0f | %5.1f %7.0f        %7.0f %7.0f  %7.0f %7.0f %7.0f %7.0f %7.0f %7.0f %7.0f\n", name, s_thr[i].ran * p, s_thr[i].held * p,
                (double)s_thr[i].waits / n, s_thr[i].awake * p, w[PS3_FC_MAIN] * p, w[PS3_FC_READER] * p, w[PS3_FC_RECORD] * p, w[PS3_FC_DRIVER] * p,
                w[PS3_FC_JOBS] * p, w[PS3_FC_CARD] * p, w[PS3_FC_WINDOW] * p, w[PS3_FC_LIMIT] * p, w[PS3_FC_SYSTEM] * p);
    }
    if (s_park_all) fprintf(stderr, "[chain] processors this process may use: %.1f, of them parked by Windows: %.1f (idle ones that no woken thread is given)\n", (double)s_park_all / s_parks, (double)s_park_sum / s_parks);
    fflush(stderr);
}

/* ---- every thread of the process: what the table above has no name for ---- */
#define ALL_MOST 320
typedef LONG (NTAPI *next_thread_fn)(HANDLE, HANDLE, ACCESS_MASK, ULONG, ULONG, HANDLE*);
typedef LONG (NTAPI *thread_info_fn)(HANDLE, int, void*, ULONG, ULONG*);
static struct { DWORD id; u32 round; u64 was, ran; char name[44]; } s_all[ALL_MOST];
static u32 s_all_n, s_all_round, s_all_marks;
static u64 s_all_t, s_all_ours;
/* its own name, or else the file it began in (the graphics driver's threads have no name) */
static void all_name(HANDLE h, thread_info_fn info, char* to, size_t cap)
{
    PWSTR w = NULL;
    size_t k = 0;
    if (SUCCEEDED(GetThreadDescription(h, &w)) && w) {
        for (; w[k] && k < cap - 1; k++) to[k] = w[k] > 31 && w[k] < 127 ? (char)w[k] : '?';
        LocalFree(w);
    }
    to[k] = 0;
    void* at = NULL; HMODULE m = NULL; char path[MAX_PATH];
    if (k || !info || info(h, 9 /* its start address */, &at, sizeof at, NULL) < 0 || !at) return;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)at, &m) || !GetModuleFileNameA(m, path, sizeof path)) return;
    const char* const file = strrchr(path, '\\');
    snprintf(to, cap, "(%.24s + %llX)", file ? file + 1 : path, (unsigned long long)((u64)at - (u64)m));
}
static int by_ran(const void* a, const void* b)
{
    const u64 x = s_all[*(const u32*)a].ran, y = s_all[*(const u32*)b].ran;
    return x < y ? 1 : x > y ? -1 : 0;
}
/* since the last time here; the first time only looks */
static void all_threads(void)
{
    static next_thread_fn next; static thread_info_fn info;
    HMODULE const nt = GetModuleHandleA("ntdll.dll");
    if (!next) { next = (next_thread_fn)(void*)GetProcAddress(nt, "NtGetNextThread"); info = (thread_info_fn)(void*)GetProcAddress(nt, "NtQueryInformationThread"); }
    if (!next) return;
    const u64 t = __rdtsc(), was_t = s_all_t;
    const u32 marks = __atomic_load_n(&S->n_marks, __ATOMIC_ACQUIRE), pictures = marks - s_all_marks;
    u64 ours = 0, named = 0;
    QueryProcessCycleTime(GetCurrentProcess(), &ours);
    s_all_round++;
    HANDLE h = NULL, then = NULL;
    while (next(GetCurrentProcess(), h, THREAD_QUERY_INFORMATION | THREAD_QUERY_LIMITED_INFORMATION, 0, 0, &then) >= 0) {
        if (h) CloseHandle(h);
        h = then;
        const DWORD id = GetThreadId(h);
        ULONG64 c = 0;
        if (!id || !QueryThreadCycleTime(h, &c)) continue;
        u32 i = 0, room = ALL_MOST;
        for (; i < s_all_n && s_all[i].id != id; i++) if (room == ALL_MOST && s_all[i].round + 1u < s_all_round) room = i;
        if (i == s_all_n) {                             /* a new one, in the place of one that ended */
            if (room != ALL_MOST) i = room; else if (s_all_n < ALL_MOST) s_all_n++; else continue;
            s_all[i].id = id; s_all[i].was = 0;
        }
        if (c < s_all[i].was) s_all[i].was = 0;         /* (the number of one that ended) */
        s_all[i].ran = c - s_all[i].was; s_all[i].was = c; s_all[i].round = s_all_round;
        named += s_all[i].ran;
        all_name(h, info, s_all[i].name, sizeof s_all[i].name);
    }
    if (h) CloseHandle(h);
    const u64 all = ours - s_all_ours;
    s_all_t = t; s_all_ours = ours; s_all_marks = marks;
    if (!was_t || !pictures || t <= was_t) return;
    LARGE_INTEGER q, hz; QueryPerformanceCounter(&q); QueryPerformanceFrequency(&hz);
    const double us = (double)(t - s_tsc0) / ((double)((u64)q.QuadPart - s_qpc0) * 1e6 / (double)hz.QuadPart);
    const double per = 1.0 / (us * pictures), core = 100.0 / (double)(t - was_t);
    static u32 order[ALL_MOST];
    u32 n = 0; double rest = 0.0; u32 few = 0;
    for (u32 i = 0; i < s_all_n; i++) if (s_all[i].round == s_all_round && s_all[i].ran) order[n++] = i;
    qsort(order, n, sizeof *order, by_ran);
    fprintf(stderr, "[chain] Every thread of the process in the last %.0f s, %u pictures (us a picture, %% of one processor; waiting awake counts as work here):\n", (double)(t - was_t) / us / 1e6, pictures);
    for (u32 i = 0; i < n; i++) {
        const double r = (double)s_all[order[i]].ran;
        if (r * per < 5.0) { rest += r; few++; continue; }
        fprintf(stderr, "[chain]   %-44s %6lu %8.0f %6.1f%%\n", s_all[order[i]].name[0] ? s_all[order[i]].name : "(no name)", (unsigned long)s_all[order[i]].id, r * per, r * core);
    }
    fprintf(stderr, "[chain]   %u more, under 5 us each: %.0f; ended since: %.0f; in all %.0f us, %.1f%% of one processor\n", few, rest * per, all > named ? (double)(all - named) * per : 0.0, (double)all * per, (double)all * core);
    fflush(stderr);
}

/* ---- the helper thread ---- */
static void look(u64 until)
{
    const u32 n = __atomic_load_n(&S->n_marks, __ATOMIC_ACQUIRE);
    if (n - s_seen > PS3_FC_MARKS - 256) s_seen = n - (PS3_FC_MARKS - 256);
    for (; s_seen != n; s_seen++) {
        const ps3_fc_mark* const m = &S->mark[s_seen & (PS3_FC_MARKS - 1u)];
        if (m->t > until) return;
        if (!s_seen) continue;
        const ps3_fc_mark* const was = &S->mark[(s_seen - 1u) & (PS3_FC_MARKS - 1u)];
        if (m->world < 2 || was->world < 2 || m->t <= was->t || s_frames == FRAMES) continue;
        if (m->t - was->t > 300000000ull) { s_left_out++; continue; }         /* 100 ms at 3 GHz */
        frame* const f = &s_frame[s_frames];
        memset(f, 0, sizeof *f);
        f->len = m->t - was->t;
        way_back(f, was->t, m->t, (int)m->role);
        threads(was->t, m->t);
        s_play += f->len;
        s_frames++;
    }
}

/* ---- PS3RECOMP_PLAYLOG_OVER_MS: who had a core in a long picture ---- */
extern void rsx_vk_log_lines(const char* err_line, unsigned err_n, const char* pl_line, unsigned pl_n);
extern double rsx_vk_playlog_t0(void);
enum { LOOKS = 16, OVER_MOST = 20000 };
typedef struct { double ran, held, late, asleep, awake; } share;
static double s_over_ms, s_usual;
static u32 s_over_seen, s_over_lines, s_looks;
static struct { u64 t, idle, ours; } s_look[LOOKS];     /* the processors' idle time and the process's own, at each look */
static u64 s_mask;                                      /* the processors it may use */
static void look_at_parking(void)
{
    unsigned long long may = 0;
    const u64 parked = ps3_host_parked(&may);
    const u32 k = s_parks % PARK_LOOKS;
    s_park[k].t = __rdtsc(); s_park[k].parked = (u32)__builtin_popcountll(parked); s_park[k].allowed = (u32)__builtin_popcountll(may);
    s_park_sum += s_park[k].parked; s_park_all += s_park[k].allowed;
    s_parks++;
}
/* how many were parked between two moments, on average; -1 = nobody looked */
static double parked_in(u64 from, u64 to)
{
    u32 n = 0, sum = 0, last = 0; int have = 0;
    for (u32 k = s_parks > PARK_LOOKS ? s_parks - PARK_LOOKS : 0; k < s_parks; k++) {
        const u32 i = k % PARK_LOOKS;
        if (s_park[i].t > to) break;
        last = s_park[i].parked; have = 1;
        if (s_park[i].t >= from) { n++; sum += last; }
    }
    return n ? (double)sum / n : have ? (double)last : -1.0;
}

static void look_at_cores(void)
{
    static u64 idle[256];
    ULONG len = sizeof idle;
    u64 sum = 0, ours = 0;
    DWORD_PTR pm = 0, sm = 0;                           /* (PS3_HOST_AFFINITY is applied after the start) */
    if (GetProcessAffinityMask(GetCurrentProcess(), &pm, &sm) && (u64)pm != s_mask) { s_mask = (u64)pm; s_looks = 0; }
    if (!s_mask || !QueryIdleProcessorCycleTime(&len, idle) || !QueryProcessCycleTime(GetCurrentProcess(), &ours)) return;
    const u64 t = __rdtsc();
    for (u32 i = 0; i < len / sizeof *idle && i < 64; i++) if (s_mask >> i & 1) sum += idle[i];
    s_look[s_looks % LOOKS].t = t; s_look[s_looks % LOOKS].idle = sum; s_look[s_looks % LOOKS].ours = ours;
    s_looks++;
}
/* what thread i did between two moments */
static void share_of(int i, u64 from, u64 to, share* s)
{
    const u32 n = __atomic_load_n(&S->t[i].nw, __ATOMIC_ACQUIRE);
    const u32 low = n > PS3_FC_WAITS - 2048 ? n - (PS3_FC_WAITS - 2048) : 0;
    const ps3_fc_wait* behind = NULL;                   /* backwards: the wait after the piece */
    for (u32 k = n; ; k--) {
        const ps3_fc_wait* const w = k > low ? wait_of(i, (int64_t)k - 1) : NULL;
        const u64 a = w && w->t1 > from ? w->t1 : from, b = behind && behind->t0 < to ? behind->t0 : to;
        if (b > a) {
            const double core = had_core(w, behind);
            s->ran += (double)(b - a) * core; s->held += (double)(b - a) * (1.0 - core);
        }
        if (!w || w->t1 <= from) return;
        if (w->t0 < to) {
            const u64 x = w->t0 > from ? w->t0 : from, y = w->t1 < to ? w->t1 : to, rung = w->rung >> 4;
            const double all = (double)(y - x), busy = (double)(int64_t)(w->c1 - w->c0) / (double)(w->t1 - w->t0);
            const double awake = all * (busy < 0.0 ? 0.0 : busy > 1.0 ? 1.0 : busy);
            double late = rung > w->t0 && rung < y ? (double)(y - (rung > x ? rung : x)) : 0.0;
            if (late > all - awake) late = all - awake;
            s->awake += awake; s->late += late; s->asleep += all - awake - late;
        }
        behind = w;
    }
}
/* the longest waits of one thread between two moments, longest first */
static int long_waits(char* l, int o, int cap, int i, u64 from, u64 to, double per_ms)
{
    static const char* const on[PS3_FC_ROLES] = { [PS3_FC_MAIN] = "main", [PS3_FC_READER] = "reader", [PS3_FC_RECORD] = "record", [PS3_FC_DRIVER] = "driver",
        [PS3_FC_JOBS] = "jobs", [PS3_FC_CARD] = "card", [PS3_FC_WINDOW] = "window", [PS3_FC_LIMIT] = "limit", [PS3_FC_SYSTEM] = "system" };
    static const char* const names[] = { "main", "reader", "record", "driver" };
    enum { SHOWN = 4 };
    const ps3_fc_wait* top[SHOWN] = { 0 };
    const u32 n = __atomic_load_n(&S->t[i].nw, __ATOMIC_ACQUIRE), low = n > PS3_FC_WAITS - 2048 ? n - (PS3_FC_WAITS - 2048) : 0;
    for (u32 k = n; k > low; k--) {
        const ps3_fc_wait* w = wait_of(i, (int64_t)k - 1);
        if (w->t1 <= from) break;
        if (w->t0 >= to || (double)(w->t1 - w->t0) < 0.2 * per_ms) continue;
        for (int j = 0; j < SHOWN; j++)
            if (!top[j] || w->t1 - w->t0 > top[j]->t1 - top[j]->t0) { const ps3_fc_wait* const x = top[j]; top[j] = w; w = x; if (!w) break; }
    }
    for (int j = 0; j < SHOWN && top[j] && o < cap - 96; j++) {
        const ps3_fc_wait* const w = top[j];
        char at[24];
        const u64 rung = w->rung >> 4;
        const int known = rung > w->t0 && rung <= w->t1, by = (int)(w->rung & 15u);
        const u64 mid = known ? rung : w->t1;
        o += snprintf(l + o, (size_t)(cap - o), "%s%s@%s:%.1f+%.1f", j ? "," : "\t", w->on < PS3_FC_ROLES && on[w->on] ? on[w->on] : "job", wait_name(at, sizeof at, w->what),
                      (double)(mid - w->t0) / per_ms, (double)(w->t1 - mid) / per_ms);
        if (known) o += by < PS3_FC_JOB0 ? snprintf(l + o, (size_t)(cap - o), "/%s", names[by]) : by < PS3_FC_THREADS ? snprintf(l + o, (size_t)(cap - o), "/job%d", by - PS3_FC_JOB0) : snprintf(l + o, (size_t)(cap - o), "/other");
        if (!j) {                                       /* (the thread's name in front of its first) */
            char* const at0 = strrchr(l, '\t') + 1;
            const size_t len = strlen(names[i]), tail = strlen(at0) + 1;
            if (o + (int)len + 1 < cap) { memmove(at0 + len + 1, at0, tail); memcpy(at0, names[i], len); at0[len] = '='; o += (int)len + 1; }
        }
    }
    return o;
}
static void long_picture(u64 from, u64 to, double per_ms, double t_s)
{
    static const char* const names[] = { "main", "reader", "record", "driver" };
    char l[640];
    int o = snprintf(l, sizeof l, "CORES\t%.3f\t%.1f", t_s, (double)(to - from) / per_ms);
    share jobs = { 0 };
    for (int i = 0; i < PS3_FC_THREADS; i++) {
        share one = { 0 }, * const s = i < PS3_FC_JOB0 ? &one : &jobs;
        if (!S->t[i].nw) continue;
        share_of(i, from, to, s);
        if (i < PS3_FC_JOB0) o += snprintf(l + o, sizeof l - (size_t)o, "\t%s=%.1f/%.1f/%.1f/%.1f/%.1f", names[i], s->ran / per_ms, s->held / per_ms, s->late / per_ms, s->asleep / per_ms, s->awake / per_ms);
    }
    o += snprintf(l + o, sizeof l - (size_t)o, "\tjobs=%.1f/%.1f/%.1f/%.1f/%.1f", jobs.ran / per_ms, jobs.held / per_ms, jobs.late / per_ms, jobs.asleep / per_ms, jobs.awake / per_ms);
    u32 a = 0, b = 0; int have = 0;                     /* the looks around it */
    for (u32 k = s_looks > LOOKS ? s_looks - LOOKS : 0; k < s_looks; k++) {
        const u64 t = s_look[k % LOOKS].t;
        if (t <= from) { a = k; have |= 1; }
        if (t >= to && !(have & 2)) { b = k; have |= 2; }
    }
    if (have == 3 && b > a) {
        const int n = __builtin_popcountll(s_mask);
        const double all = (double)(s_look[b % LOOKS].t - s_look[a % LOOKS].t) * n;
        const double idle = 100.0 * (double)(s_look[b % LOOKS].idle - s_look[a % LOOKS].idle) / all, ours = 100.0 * (double)(s_look[b % LOOKS].ours - s_look[a % LOOKS].ours) / all;
        const double others = 100.0 - idle - ours;
        o += snprintf(l + o, sizeof l - (size_t)o, "\tcores=%d:%.0f/%.0f/%.0f", n, ours, others > 0.0 ? others : 0.0, idle);
    }
    const double parked = parked_in(from, to);
    if (parked >= 0.0) o += snprintf(l + o, sizeof l - (size_t)o, "\tparked=%.1f", parked);
    l[o++] = '\n';
    rsx_vk_log_lines("", 0, l, (unsigned)o);
    char w[1200];
    const int head = snprintf(w, sizeof w, "WAITS\t%.3f\t%.1f", t_s, (double)(to - from) / per_ms);
    o = head;
    for (int i = 0; i < PS3_FC_JOB0; i++) if (S->t[i].nw) o = long_waits(w, o, (int)sizeof w - 1, i, from, to, per_ms);
    if (o == head) return;
    w[o++] = '\n';
    rsx_vk_log_lines("", 0, w, (unsigned)o);
}
static void look_for_long(u64 until)
{
    const u32 n = __atomic_load_n(&S->n_marks, __ATOMIC_ACQUIRE);
    if (n - s_over_seen > PS3_FC_MARKS - 256) s_over_seen = n - (PS3_FC_MARKS - 256);
    LARGE_INTEGER q, hz; QueryPerformanceCounter(&q); QueryPerformanceFrequency(&hz);
    const u64 now = __rdtsc();
    const double per_ms = (double)(now - s_tsc0) / ((double)((u64)q.QuadPart - s_qpc0) * 1e3 / (double)hz.QuadPart);
    const double t0 = rsx_vk_playlog_t0(), now_s = (double)q.QuadPart / (double)hz.QuadPart - t0;
    for (; s_over_seen != n; s_over_seen++) {
        const ps3_fc_mark* const m = &S->mark[s_over_seen & (PS3_FC_MARKS - 1u)];
        if (m->t > until) return;
        if (!s_over_seen) continue;
        const u64 from = S->mark[(s_over_seen - 1u) & (PS3_FC_MARKS - 1u)].t;
        if (m->t <= from) continue;
        const double ms = (double)(m->t - from) / per_ms;
        if (s_usual > 0.0 && ms > s_usual + s_over_ms && t0 > 0.0 && s_over_lines < OVER_MOST) {
            long_picture(from, m->t, per_ms, now_s - (double)(now - m->t) / per_ms / 1e3);
            s_over_lines++;
        }
        const double d = ms < 100.0 ? ms : 100.0;
        s_usual = s_usual > 0.0 ? s_usual * 0.95 + d * 0.05 : d;
    }
}
static DWORD WINAPI helper(LPVOID none)
{
    (void)none;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    ULONGLONG said = GetTickCount64();
    for (;;) {
        const u64 now = __rdtsc();
        if (s_over_ms > 0.0) look_at_cores();
        for (int ms = 0; ms < OLD_MS; ms += PARK_MS) { look_at_parking(); Sleep(PARK_MS); }
        AcquireSRWLockExclusive(&s_lock);
        if (!S->on) { ReleaseSRWLockExclusive(&s_lock); return 0; }
        if (s_over_ms > 0.0) look_for_long(now);
        if (s_frame) {
            look(now);
            if (GetTickCount64() - said >= 30000u) { said = GetTickCount64(); if (s_frames >= 20) { print_table("so far"); all_threads(); } }
            else if (s_frames && !s_all_t) all_threads();
        }
        ReleaseSRWLockExclusive(&s_lock);
    }
}
static void at_exit(void)
{
    for (int i = 0; i < 200 && !TryAcquireSRWLockExclusive(&s_lock); i++) { Sleep(1); if (i == 199) return; }
    if (s_frame) { print_table("at the end"); if (s_all_t) all_threads(); }
    S->on = 0;
    ReleaseSRWLockExclusive(&s_lock);
}

void ps3_fc_start(void)
{
    const char* const e = getenv("PS3_FRAME_CHAIN"), * const over = getenv("PS3RECOMP_PLAYLOG_OVER_MS"), * const pl = getenv("PS3RECOMP_PLAYLOG");
    const int table = e && *e && *e != '0';
    s_over_ms = over && pl && *pl && !(e && *e == '0') ? atof(over) : 0.0;
    if ((!table && s_over_ms <= 0.0) || S->on) return;
    if (table) s_frame = (frame*)malloc(sizeof(frame) * FRAMES);
    int ok = !table || s_frame;
    for (int i = 0; i < PS3_FC_THREADS; i++) {
        S->t[i].w = (ps3_fc_wait*)calloc(PS3_FC_WAITS, sizeof(ps3_fc_wait));
        S->t[i].j = (ps3_fc_job*)calloc(PS3_FC_JOBS_KEPT, sizeof(ps3_fc_job));
        ok &= S->t[i].w && S->t[i].j;
    }
    if (!ok) { fprintf(stderr, "[chain] no memory (PS3_FRAME_CHAIN)\n"); return; }
    LARGE_INTEGER q; QueryPerformanceCounter(&q);
    s_qpc0 = (u64)q.QuadPart; s_tsc0 = __rdtsc();
    __atomic_store_n(&S->on, 1, __ATOMIC_RELEASE);
    HANDLE const h = CreateThread(NULL, 0, helper, NULL, 0, NULL);
    if (!h) { S->on = 0; return; }
    CloseHandle(h);
    atexit(at_exit);
    if (table) fprintf(stderr, "[chain] on: what each picture waits for, a table every 30 s and at the end (PS3_FRAME_CHAIN)\n");
    if (s_over_ms > 0.0) fprintf(stderr, "[chain] on: a CORES line in the play log for every picture %.1f ms over the usual one, who had a processor in it (PS3RECOMP_PLAYLOG_OVER_MS)\n", s_over_ms);
}
#endif
