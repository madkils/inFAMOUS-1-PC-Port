/* "Install inFAMOUS" and "Play inFAMOUS" at the top of the Linux folder: a double-click starts tools/install_gui.sh, which does the rest
 * ("Play", this file with -DPLAY: with --play in front). Programs, because GNOME's file manager starts a program on a double-click but not a
 * .desktop file that lies in a folder; the Steam Deck's, KDE's and Xfce's start programs, too.
 *
 * Only Linux' own system calls, no C library and no loader, so one file runs on every 64-bit Linux and on the Steam Deck. At a fixed address
 * (not PIE): GNOME takes a PIE for a library and does not start it. tools/launcher/build.py compiles both, here or on Windows.
 */
#ifdef PLAY
#define WHO "Play inFAMOUS: "
#else
#define WHO "Install inFAMOUS: "
#endif
enum { WRITE = 1, ACCESS = 21, EXECVE = 59, EXIT = 60, CHDIR = 80, READLINK = 89, MOST = 4096 };

static long call(long n, long a, long b, long c)
{
    long r;
    __asm__ volatile("syscall" : "=a"(r) : "a"(n), "D"(a), "S"(b), "d"(c) : "rcx", "r11", "memory");
    return r;
}

static long length(const char* s)
{
    long n = 0;
    while (s[n]) n++;
    return n;
}

__attribute__((noreturn)) static void stop(const char* why)
{
    call(WRITE, 2, (long)why, length(why));
    for (;;) call(EXIT, 1, 0, 0);
}

__attribute__((used, noreturn)) void start(long* stack)
{
    static const char script[] = "tools/install_gui.sh";
    static char here[MOST];
    static const char* args[256];
    long argc = stack[0], n = call(READLINK, (long)"/proc/self/exe", (long)here, MOST - 1), k = 0;
    const char** argv = (const char**)(stack + 1);
    const char** env = argv + argc + 1;

    while (n > 0 && here[n - 1] != '/') n--;
    if (n <= 0) stop(WHO "cannot tell which folder it is in\n");
    here[n] = 0;
    if (call(CHDIR, (long)here, 0, 0) || call(ACCESS, (long)script, 4, 0))
        stop(WHO "the port's other files are not beside it. Unpack the whole zip, then start it there.\n");
    args[k++] = "bash";
    args[k++] = script;
#ifdef PLAY
    args[k++] = "--play";
#endif
    for (long i = 1; i < argc && k < 255; i++) args[k++] = argv[i];
    call(EXECVE, (long)"/bin/bash", (long)args, (long)env);
    stop(WHO "there is no /bin/bash on this system\n");
}

__attribute__((naked, noreturn)) void _start(void)
{
    __asm__ volatile("xor %ebp, %ebp\n\tmov %rsp, %rdi\n\tand $-16, %rsp\n\tcall start");
}
