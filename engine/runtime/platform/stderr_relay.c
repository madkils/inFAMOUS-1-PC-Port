/*
 * stderr relay (fix/open-stall, 2026-12-07): the game's stderr never makes a game
 * thread wait for whoever reads it.
 *
 * play.ps1 and the test runner (native_run.ps1) give the game a pipe as stderr and
 * copy it to a log file on disk. A Windows pipe holds about 4 KB. When that reader
 * stops for a while -- the disk is busy, an antivirus scans the log, the PC is
 * loaded -- the pipe fills, and the next fprintf(stderr) blocks inside WriteFile
 * until the reader reads again. Most of the engine's reports are printed by the
 * thread that does the work: every 600 frames the present prints ~8 KB of
 * [pcr-native] / [spoonfix] / [gpuskin] lines. The suite's open route (refresh 10,
 * r064r10) stood still for 12.6 s that way: the reader's live log got nothing from
 * +9 s to +23 s, rsx_backend_present sat in a write for 12.6 s, and the main thread
 * polled the flip in a million 3 us sleeps (freezes.json us=1022128/12247).
 * fix/stutter-171's open run: the same at frame 31800, 615 ms.
 *
 * Here stderr becomes a pipe of our own (1 MB) read at once by a thread of ours into
 * memory (up to 64 MB); a second thread writes that to the real stderr at the
 * reader's pace. A slow reader now delays the log, not the game. 64 MB behind (hours
 * of log), our reader stops reading and the writers wait, as before: nothing is ever
 * dropped. At exit (and before ExitProcess / a restart, ps3_stderr_relay_flush) the
 * game waits up to 1 s for the bytes still held to be written.
 *
 * The log is what a player sends when something is wrong, and most installs and all settings lie in the user's own folder: its path, which
 * holds the user's name, goes out as "<home>" (rl_leave_out). PS3_LOG_PATHS=1: as it is.
 *
 * stdout (game-out.log) goes through a relay of its own for the same two reasons: it names folders, too, and a print waited for the disk there.
 *
 * PS3_LOG_MAX_MB=<n>: a log on the disk stays below that (tools/start_game.ps1 sets it; without it a log grows as long as the game runs, 6 to
 * 17 MB an hour). The start is kept (an eighth) and the newest part (at least half); a line says how much is missing between them. It is done
 * in place, by the relay's writer, with the end of the old part still in the file until the new one is complete.
 *
 * PS3_STDERR_RELAY=0: off (stderr as before), PS3_STDOUT_RELAY=0: the same for stdout. A console is left alone.
 * PS3_STDERR_RELAY_TEST_STALL=<s>:<ms> (test aid): <s> seconds after the start the
 * relay's writer stops for <ms> ms, as a stuck reader of the log would.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <io.h>
#include <fcntl.h>

void ps3_stderr_relay_start(void);
void ps3_stderr_relay_flush(unsigned ms);
void* ps3_stderr_relay_original(void);
void* ps3_stdout_relay_original(void);
static void rl_atexit(void);

#define RL_PIPE_BYTES (1u << 20)
#define RL_HOLD_MAX   (64u << 20)
#define RL_PART       (256u << 10)

static struct relay {
    volatile LONG on;                /* 1: the stream goes through the relay */
    int fd;                          /* 1 stdout, 2 stderr */
    HANDLE orig;                     /* the stderr handle the game was started with */
    int orig_fd;                     /* a C runtime fd on it (keeps the handle open) */
    int mode;                        /* the stream's text/binary mode */
    HANDLE rd;                       /* our pipe's read end */
    HANDLE th_r, th_w;
    SRWLOCK lock;
    CONDITION_VARIABLE cv_data, cv_room;
    char* buf; size_t n, cap;        /* read, not written yet (under the lock) */
    int eof;                         /* the reader saw every write end close */
    volatile LONG writing;           /* the writer has bytes out of the buffer */
    volatile LONG said_end;          /* the totals line was queued (ps3_stderr_relay_flush) */
    volatile LONG in_read;           /* the reader is inside ReadFile (blocked there = the pipe is empty) */
    volatile LONG reads;             /* ReadFiles that returned bytes */
    char tmp[65536];                 /* the reader's */
    int dead;                        /* the real stderr refused a write: what follows is dropped */
    size_t held_max;                 /* most bytes ever held */
    unsigned long long write_ns_max; /* longest WriteFile on the real stderr (what a game thread would have waited) */
    unsigned long long slow_writes;  /* WriteFiles over 50 ms */
    unsigned long long t0_ms;        /* start (GetTickCount64) */
    unsigned long long stall_at_ms, stall_ms;   /* PS3_STDERR_RELAY_TEST_STALL */
    HANDLE back;                     /* PS3_LOG_MAX_MB: the log, to read what is moved; NULL = it may grow */
    char* part;                      /* RL_PART bytes for that */
    unsigned long long most, start, left_out;   /* its longest size; where the kept start ends (0 not known yet); what is missing */
} s_rl[2];                           /* stdout, stderr */

static unsigned long long rl_now_ns(void)
{
    static LARGE_INTEGER f;
    LARGE_INTEGER c;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (unsigned long long)((double)c.QuadPart * 1e9 / (double)f.QuadPart);
}

/* Append bytes to the held buffer; the caller holds the lock. 0: no memory. */
static int rl_put_locked(struct relay* r, const char* s, size_t k)
{
    if (r->n + k > r->cap) {
        size_t c = r->cap ? r->cap : (size_t)65536u;
        while (c < r->n + k) c *= 2u;
        char* b = (char*)realloc(r->buf, c);
        if (!b) return 0;
        r->buf = b; r->cap = c;
    }
    memcpy(r->buf + r->n, s, k);
    r->n += k;
    if (r->n > r->held_max) r->held_max = r->n;
    return 1;
}

static DWORD WINAPI rl_reader(LPVOID relay)
{
    struct relay* const r = relay;
    char* const tmp = r->tmp;
    for (;;) {
        DWORD got = 0;
        InterlockedExchange(&r->in_read, 1);
        const BOOL ok = ReadFile(r->rd, tmp, sizeof r->tmp, &got, NULL);
        InterlockedExchange(&r->in_read, 0);
        if (!ok) break;                                     /* every write end closed */
        if (!got) continue;
        InterlockedIncrement(&r->reads);
        AcquireSRWLockExclusive(&r->lock);
        /* 64 MB behind: stop reading, so the writers wait (nothing is dropped) */
        while (r->n && r->n + got > RL_HOLD_MAX)
            SleepConditionVariableSRW(&r->cv_room, &r->lock, INFINITE, 0);
        while (!rl_put_locked(r, tmp, got))   /* no memory: wait for the writer to free some */
            SleepConditionVariableSRW(&r->cv_room, &r->lock, 100, 0);
        WakeConditionVariable(&r->cv_data);
        ReleaseSRWLockExclusive(&r->lock);
    }
    AcquireSRWLockExclusive(&r->lock);
    r->eof = 1;
    WakeConditionVariable(&r->cv_data);
    ReleaseSRWLockExclusive(&r->lock);
    return 0;
}

/* The user's folder as the log may spell it: the PC's code page, UTF-8, the short form (TEMP has that one). */
static char s_home[3][400];
static void rl_home(void)
{
    WCHAR w[300], k[300];
    const char* const e = getenv("PS3_LOG_PATHS");
    if (e && *e == '1') return;
    const DWORD n = GetEnvironmentVariableW(L"USERPROFILE", w, 300);
    if (n < 6 || n >= 300 || w[1] != L':') return;
    if (!WideCharToMultiByte(CP_ACP, 0, w, -1, s_home[0], sizeof s_home[0], NULL, NULL)) s_home[0][0] = 0;
    if (!WideCharToMultiByte(CP_UTF8, 0, w, -1, s_home[1], sizeof s_home[1], NULL, NULL)) s_home[1][0] = 0;
    const DWORD m = GetShortPathNameW(w, k, 300);
    if (m < 6 || m >= 300 || !WideCharToMultiByte(CP_ACP, 0, k, -1, s_home[2], sizeof s_home[2], NULL, NULL)) s_home[2][0] = 0;
}
static int rl_sep(char c) { return c == '\\' || c == '/'; }
static char rl_low(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
/* how many of the n bytes at p are that folder (either slash, one or two of them); 0 = another path */
static size_t rl_is_home(const char* p, size_t n, const char* home)
{
    size_t i = 0;
    if (!*home) return 0;
    for (; *home; home++) {
        if (i == n) return 0;
        if (rl_sep(*home)) { if (!rl_sep(p[i])) return 0; i++; if (i < n && rl_sep(p[i])) i++; }
        else if (rl_low(p[i++]) != rl_low(*home)) return 0;
    }
    const unsigned char c = i < n ? (unsigned char)p[i] : 0;      /* a longer name that begins the same */
    return c >= 0x80 || c == '_' || c == '-' || (c >= '0' && c <= '9') || (rl_low((char)c) >= 'a' && rl_low((char)c) <= 'z') ? 0 : i;
}
/* In place: what comes out is never longer. (A path cut in two by the end of the bytes at hand stays: a line is written at once, so that
 * takes 64 KB in one go.) */
static size_t rl_leave_out(char* b, size_t len)
{
    size_t from = 0, to = 0;
    for (size_t at = 1; at < len && s_home[1][0]; at++) {
        const char* const c = (const char*)memchr(b + at, ':', len - at);
        if (!c) break;
        at = (size_t)(c - b);
        if (at - 1 < from) continue;
        size_t k = 0;
        for (int i = 0; i < 3 && !k; i++) k = rl_is_home(b + at - 1, len - at + 1, s_home[i]);
        if (!k) continue;
        memmove(b + to, b + from, at - 1 - from); to += at - 1 - from;
        memcpy(b + to, "<home>", 6); to += 6;
        from = at - 1 + k;
        at = from;                                              /* (the loop's step: nothing begins at its first byte) */
    }
    memmove(b + to, b + from, len - from);
    return to + len - from;
}

/* ---- PS3_LOG_MAX_MB ---- */
/* the first byte of a line after `at`, in the next 256 KB; `at` when there is none */
static unsigned long long rl_line(const struct relay* r, unsigned long long at)
{
    LARGE_INTEGER p;
    DWORD got = 0;
    p.QuadPart = (LONGLONG)at;
    if (!SetFilePointerEx(r->back, p, NULL, FILE_BEGIN) || !ReadFile(r->back, r->part, RL_PART, &got, NULL) || !got) return at;
    const char* const c = (const char*)memchr(r->part, '\n', got);
    return c ? at + (unsigned long long)(c - r->part) + 1 : at;
}
/* The log is as long as it may be: its newest part moves up behind its start. The old bytes stay where they are until all is copied, so a
 * game killed in the middle leaves a log with a part twice, never one without its end. */
static void rl_shorten(struct relay* r)
{
    LARGE_INTEGER zero, p, end;
    zero.QuadPart = 0;
    if (!SetFilePointerEx(r->orig, zero, &end, FILE_CURRENT) || (unsigned long long)end.QuadPart < r->most) return;
    if (!r->start) r->start = rl_line(r, r->most / 8);
    unsigned long long from = rl_line(r, (unsigned long long)end.QuadPart - r->most / 2), to = r->start;
    char line[200];
    r->left_out += from - to;
    int k = snprintf(line, sizeof line, "[stderr] about %.1f MB of the log are left out here (PS3_LOG_MAX_MB=%llu keeps its start and its newest part)\n",
                     (double)r->left_out / 1048576.0, r->most >> 20);
    p.QuadPart = (LONGLONG)to;
    int ok = SetFilePointerEx(r->orig, p, NULL, FILE_BEGIN);
    DWORD w = 0;
    if (ok) { ok = WriteFile(r->orig, line, (DWORD)k, &w, NULL) && w == (DWORD)k; to += (unsigned)k; }
    while (ok && from < (unsigned long long)end.QuadPart) {
        const unsigned long long rest = (unsigned long long)end.QuadPart - from;
        DWORD got = 0;
        p.QuadPart = (LONGLONG)from;
        ok = SetFilePointerEx(r->back, p, NULL, FILE_BEGIN) && ReadFile(r->back, r->part, rest < RL_PART ? (DWORD)rest : RL_PART, &got, NULL) && got &&
             WriteFile(r->orig, r->part, got, &w, NULL) && w == got;
        from += got; to += got;
    }
    if (ok && SetEndOfFile(r->orig)) return;
    SetFilePointerEx(r->orig, end, NULL, FILE_BEGIN);            /* the disk refuses: it goes on as a log without a limit */
    CloseHandle(r->back);
    r->back = NULL;
}
static void rl_limit(struct relay* r)
{
    WCHAR name[1100];
    const char* const e = getenv("PS3_LOG_MAX_MB");
    const unsigned long long mb = e ? strtoull(e, NULL, 10) : 0;
    if (!mb || GetFileType(r->orig) != FILE_TYPE_DISK) return;
    const DWORD n = GetFinalPathNameByHandleW(r->orig, name, 1100, 0);
    if (!n || n >= 1100) return;
    const HANDLE f = CreateFileW(name, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    r->part = malloc(RL_PART);
    if (!r->part) { CloseHandle(f); return; }
    r->most = mb << 20;
    r->back = f;
}

static DWORD WINAPI rl_writer(LPVOID relay)
{
    struct relay* const r = relay;
    char* mine = NULL; size_t mcap = 0;
    for (;;) {
        AcquireSRWLockExclusive(&r->lock);
        while (!r->n && !r->eof)
            SleepConditionVariableSRW(&r->cv_data, &r->lock, INFINITE, 0);
        if (!r->n && r->eof) { ReleaseSRWLockExclusive(&r->lock); break; }
        /* take the bytes, leave the other buffer */
        char* b = r->buf; size_t len = r->n; const size_t cap = r->cap;
        r->buf = mine; r->cap = mcap; r->n = 0;
        mine = b; mcap = cap;
        InterlockedExchange(&r->writing, 1);
        WakeConditionVariable(&r->cv_room);
        ReleaseSRWLockExclusive(&r->lock);

        if (r->stall_ms && GetTickCount64() - r->t0_ms >= r->stall_at_ms) {
            const unsigned long long ms = r->stall_ms;
            r->stall_ms = 0;
            Sleep((DWORD)ms);                  /* (test) a reader of the log that stopped */
        }
        len = rl_leave_out(mine, len);
        const unsigned long long t0 = rl_now_ns();
        size_t off = 0;
        while (off < len && !r->dead) {
            DWORD w = 0;
            const DWORD part = (DWORD)((len - off) > (1u << 30) ? (1u << 30) : (len - off));
            if (!WriteFile(r->orig, mine + off, part, &w, NULL)) {      /* a full disk: these lines are lost, later ones may find room */
                const DWORD why = GetLastError();
                r->dead = why != ERROR_DISK_FULL && why != ERROR_HANDLE_DISK_FULL;
                break;
            }
            off += w;
        }
        if (r->back && !r->dead) rl_shorten(r);
        const unsigned long long d = rl_now_ns() - t0;
        if (d > r->write_ns_max) r->write_ns_max = d;
        if (d > 50000000ull) {
            r->slow_writes++;
            /* said through the relay itself (into the buffer, not fprintf: never wait on our own pipe) */
            char line[200];
            const int k = snprintf(line, sizeof line,
                "[stderr] the log's reader took %.0f ms to take %llu KB (the game did not wait: relay, PS3_STDERR_RELAY)\n",
                (double)d / 1e6, (unsigned long long)(len / 1024u));
            AcquireSRWLockExclusive(&r->lock);
            if (k > 0) rl_put_locked(r, line, (size_t)k);
            ReleaseSRWLockExclusive(&r->lock);
        }
        InterlockedExchange(&r->writing, 0);
    }
    free(mine);
    return 0;
}

static int rl_start(struct relay* r, int fd, FILE* stream)
{
    if (r->on) return 0;
    const char* e = getenv(fd == 2 ? "PS3_STDERR_RELAY" : "PS3_STDOUT_RELAY");
    if (e && e[0] == '0') return 0;
    const intptr_t h = _get_osfhandle(fd);    /* the stream's own (a launcher's freopen may have moved it) */
    if (h == -1 || h == -2) return 0;
    const DWORD type = GetFileType((HANDLE)h);
    if (type != FILE_TYPE_PIPE && type != FILE_TYPE_DISK) return 0;   /* a console (or nothing): as it is */

    fflush(stream);
    r->fd = fd;
    r->orig_fd = _dup(fd);                                         /* keeps the original open */
    if (r->orig_fd < 0) return 0;
    r->orig = (HANDLE)_get_osfhandle(r->orig_fd);
    HANDLE wr = NULL;
    if (!CreatePipe(&r->rd, &wr, NULL, RL_PIPE_BYTES)) { _close(r->orig_fd); return 0; }
    r->mode = _setmode(fd, _O_BINARY);                             /* its mode, kept on the new fd */
    if (r->mode != -1) _setmode(fd, r->mode);
    const int nfd = _open_osfhandle((intptr_t)wr, _O_WRONLY | (r->mode == -1 ? _O_TEXT : r->mode));
    if (nfd < 0) { CloseHandle(wr); CloseHandle(r->rd); _close(r->orig_fd); return 0; }

    rl_limit(r);
    InitializeSRWLock(&r->lock);
    InitializeConditionVariable(&r->cv_data);
    InitializeConditionVariable(&r->cv_room);
    r->t0_ms = GetTickCount64();
    const char* st = getenv("PS3_STDERR_RELAY_TEST_STALL");
    if (fd == 2 && st && *st) {
        const char* c = strchr(st, ':');
        r->stall_at_ms = (unsigned long long)(atof(st) * 1000.0);
        r->stall_ms = c ? strtoull(c + 1, NULL, 10) : 0;
    }
    r->th_r = CreateThread(NULL, 0, rl_reader, r, 0, NULL);
    r->th_w = r->th_r ? CreateThread(NULL, 0, rl_writer, r, 0, NULL) : NULL;
    if (!r->th_w) {   /* no threads: stderr stays as it was */
        if (r->th_r) { CloseHandle(wr); _close(nfd); WaitForSingleObject(r->th_r, 1000); CloseHandle(r->th_r); }
        else _close(nfd);
        CloseHandle(r->rd); _close(r->orig_fd);
        if (r->back) CloseHandle(r->back);
        memset(r, 0, sizeof *r);
        return 0;
    }
    /* the reader drains the pipe at once: above the game's threads, which only ever fill it */
    SetThreadPriority(r->th_r, THREAD_PRIORITY_ABOVE_NORMAL);
    if (_dup2(nfd, fd) != 0) {
        _close(nfd);                          /* the only write end: the reader sees the end */
        WaitForSingleObject(r->th_r, 1000); WaitForSingleObject(r->th_w, 1000);
        CloseHandle(r->th_r); CloseHandle(r->th_w); CloseHandle(r->rd); _close(r->orig_fd);
        if (r->back) CloseHandle(r->back);
        memset(r, 0, sizeof *r);
        return 0;
    }
    _close(nfd);                              /* the stream's fd holds its own handle on the write end */
    SetStdHandle(fd == 2 ? STD_ERROR_HANDLE : STD_OUTPUT_HANDLE, (HANDLE)_get_osfhandle(fd));
    InterlockedExchange(&r->on, 1);
    return type == FILE_TYPE_PIPE ? 2 : 1;
}

void ps3_stderr_relay_start(void)
{
    static int s_atexit;
    rl_home();
    if (!s_atexit) { s_atexit = 1; atexit(rl_atexit); }
    rl_start(&s_rl[0], 1, stdout);
    const int type = rl_start(&s_rl[1], 2, stderr);
    BY_HANDLE_FILE_INFORMATION a, b;                     /* both in one file: neither may move the other's lines */
    if (s_rl[0].back && s_rl[1].back && GetFileInformationByHandle(s_rl[0].orig, &a) && GetFileInformationByHandle(s_rl[1].orig, &b) &&
        a.nFileIndexLow == b.nFileIndexLow && a.nFileIndexHigh == b.nFileIndexHigh) s_rl[0].most = s_rl[1].most = ~0ull;
    if (!type) return;
    fprintf(stderr, "[stderr] relay on: the log goes through a %u KB pipe and up to %u MB of memory, so a slow reader "
                    "(a busy disk, an antivirus scan) no longer stops the game's threads (PS3_STDERR_RELAY=0: off; stderr is a %s)%s\n",
            RL_PIPE_BYTES / 1024u, RL_HOLD_MAX >> 20, type == 2 ? "pipe" : "file",
            s_rl[1].stall_ms ? " -- TEST: its writer stops once (PS3_STDERR_RELAY_TEST_STALL)" : "");
}

/* Until what was printed so far has reached the real stderr, at most `ms` (1 s by
 * default: at exit, before ExitProcess -- which ends our threads with the bytes they
 * hold -- and before the in-game restart). Any thread, any number of times. Nothing is
 * closed or swapped back: the relay keeps running until the process ends, so a
 * thread still printing during exit never meets a closed stderr. */
static void rl_flush(struct relay* r, ULONGLONG until)
{
    if (r->on != 1) return;
    if (r->fd == 2 && InterlockedExchange(&r->said_end, 1) == 0) {   /* the totals, once, through the relay */
        char line[200];
        const int k = snprintf(line, sizeof line,
            "[stderr] relay at its end: most held %llu KB, the log's reader's longest take %.1f ms, %llu over 50 ms\n",
            (unsigned long long)(r->held_max / 1024u), (double)r->write_ns_max / 1e6, r->slow_writes);
        fflush(stderr);
        AcquireSRWLockExclusive(&r->lock);
        if (k > 0) rl_put_locked(r, line, (size_t)k);
        WakeConditionVariable(&r->cv_data);
        ReleaseSRWLockExclusive(&r->lock);
    }
    fflush(r->fd == 2 ? stderr : stdout);
    /* Drained = the reader sits in ReadFile (which returns at once while the pipe holds
     * anything), nothing is held, the writer is idle -- seen twice 2 ms apart with no read
     * in between. NOT PeekNamedPipe on the read end: on this synchronous handle it waits
     * behind the reader's ReadFile until more log arrives (the exit hang of suite
     * openstall2 boat / openstall3 fly, cdb: host_quit_thread in PeekNamedPipe). */
    int calm = 0;
    LONG seen = -1;
    for (;;) {
        AcquireSRWLockExclusive(&r->lock);
        const int busy = r->n || r->writing;   /* both under the lock: the writer takes the bytes and says so at once */
        ReleaseSRWLockExclusive(&r->lock);
        const LONG now = r->reads;
        if (!busy && r->in_read && now == seen) { if (++calm >= 2) break; }
        else calm = 0;
        seen = now;
        if (GetTickCount64() >= until) break;
        Sleep(2);
    }
}
void ps3_stderr_relay_flush(unsigned ms)
{
    const ULONGLONG until = GetTickCount64() + (ms ? ms : 1000);
    rl_flush(&s_rl[0], until);
    rl_flush(&s_rl[1], until);
}
static void rl_atexit(void) { ps3_stderr_relay_flush(1000); }

/* The stderr the game was started with (a restart hands it to the new game, not our
 * pipe, which ends with this process); NULL when the relay is off. */
void* ps3_stderr_relay_original(void) { return s_rl[1].on == 1 ? (void*)s_rl[1].orig : NULL; }
void* ps3_stdout_relay_original(void) { return s_rl[0].on == 1 ? (void*)s_rl[0].orig : NULL; }

#else   /* not Windows: stderr as it is (play.sh writes its own log) */
void ps3_stderr_relay_start(void) {}
void ps3_stderr_relay_flush(unsigned ms) { (void)ms; }
void* ps3_stderr_relay_original(void) { return NULL; }
void* ps3_stdout_relay_original(void) { return NULL; }
#endif
