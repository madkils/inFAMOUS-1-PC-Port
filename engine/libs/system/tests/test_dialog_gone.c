/* The overlay takes its dialogs' functions away when the game quits, while threads of the game still call them.
 * python -I libs/video/tests/one_file_win.py libs/system/tests/test_dialog_gone.c      (Windows; not with gcc: its weak objects do not hold)
 * -D BEFORE: "is it there? then call it", read twice, as it was: it calls nothing and stops the game (the test ends with a fault). */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include "ps3emu/ps3_savedlg.h"
#include "ps3emu/ps3_msgdlg.h"
#include "ps3emu/ps3_oskdlg.h"

static unsigned long long said, shown;
static int  sd_show(const ps3_savedlg_request* r, ps3_savedlg_answer* a) { (void)r; a->index = 7; shown++; return 1; }
static void sd_close(void) { said++; }
static void sd_notice(const char* t, double s) { said += t[0] == 'x' && s == 15.0; }
static int  md_open(unsigned id, const char* t, int b, int n, int c, int e, ps3_msgdlg_answer_fn f) { (void)t; (void)b; (void)n; (void)c; (void)e; (void)f; said += id == 3; return 1; }
static void md_close(unsigned id) { said += id == 3; }
static void md_notice(const char* t) { said += t[0] == 'x'; }
static int  os_open(unsigned id, const char* t, const char* i, unsigned l, ps3_oskdlg_done_fn d) { (void)t; (void)i; (void)l; (void)d; said += id == 3; return 1; }
static void os_close(unsigned id) { said += id == 3; }

static int stop;
#define PUT(at, fn) __atomic_store_n(&(at), fn, __ATOMIC_RELEASE)
static DWORD WINAPI quitter(void* u)
{
    (void)u;
    while (!__atomic_load_n(&stop, __ATOMIC_RELAXED)) {
        PUT(g_ps3_savedlg.show, sd_show); PUT(g_ps3_savedlg.close, sd_close); PUT(g_ps3_savedlg.notice, sd_notice);
        PUT(g_ps3_msgdlg.open, md_open); PUT(g_ps3_msgdlg.close, md_close); PUT(g_ps3_msgdlg.notice, md_notice);
        PUT(g_ps3_oskdlg.open, os_open); PUT(g_ps3_oskdlg.close, os_close);
        PUT(g_ps3_savedlg.show, NULL); PUT(g_ps3_savedlg.close, NULL); PUT(g_ps3_savedlg.notice, NULL);
        PUT(g_ps3_msgdlg.open, NULL); PUT(g_ps3_msgdlg.close, NULL); PUT(g_ps3_msgdlg.notice, NULL);
        PUT(g_ps3_oskdlg.open, NULL); PUT(g_ps3_oskdlg.close, NULL);
    }
    return 0;
}

int main(void)
{
    ps3_savedlg_request rq = { 0 };
    ps3_savedlg_answer an;
    unsigned long long yes = 0, no = 0;
    ps3_savedlg_notice("x", 15.0); ps3_savedlg_close(); ps3_msgdlg_close(3); ps3_msgdlg_notice("x"); ps3_oskdlg_close(3);
    if (said || ps3_savedlg_there() || ps3_msgdlg_there() || ps3_savedlg_show(&rq, &an) || ps3_msgdlg_open(3, "", 1, 0, 0, 0, NULL) ||
        ps3_oskdlg_open(3, "", "", 1, NULL)) { printf("FAILED: something is there before it was given\n"); return 1; }
    HANDLE t = CreateThread(NULL, 0, quitter, NULL, 0, NULL);
    for (int i = 0; i < 20000000; i++) {
#ifdef BEFORE
        void (*volatile* at)(const char*, double) = (void (*volatile*)(const char*, double))&g_ps3_savedlg.notice;
        if (*at) (*at)("x", 15.0);
#else
        an.index = 0;
        if (ps3_savedlg_show(&rq, &an)) { yes++; if (an.index != 7) { printf("FAILED: an answer that is none\n"); return 1; } } else no++;
        ps3_savedlg_notice("x", 15.0); ps3_savedlg_close(); ps3_msgdlg_open(3, "", 1, 0, 0, 0, NULL); ps3_msgdlg_close(3);
        ps3_msgdlg_notice("x"); ps3_oskdlg_open(3, "", "", 1, NULL); ps3_oskdlg_close(3);
#endif
    }
    __atomic_store_n(&stop, 1, __ATOMIC_RELAXED);
    WaitForSingleObject(t, INFINITE);
    printf("ok: %llu times shown, %llu times gone, %llu calls\n", yes, no, said);
    return yes && no ? 0 : 1;
}
