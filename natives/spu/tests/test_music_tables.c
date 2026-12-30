/* The music job's tables (../jobmod_cbe85abb417c.c, make_tables) while two threads need them for the first time: the one that is later
 * makes them once more while the first one decodes with them already. No number of them may be another one meanwhile, not for a moment.
 * One thread makes them again and again here, another one compares what it sees with the finished tables. (Made-up constants: the module's
 * own window has numbers up to 0.98 in the place that is not used.)
 *   clang -std=gnu17 -O2 -march=x86-64-v3 -DPS3_GAME_MODULE=1 -DSPU_FLOAT_RZ_ONLY=1 -DSPU_LS_FASTPATH=1 -D_CRT_SECURE_NO_WARNINGS -w -Iengine/include
 *         -Iengine/runtime/spu -Iengine/libs/spurs -Inatives/spu -I<the port's folder with native_images.h> natives/spu/tests/test_music_tables.c
 * and with -march=x86-64-v2, which has the window as doubles, too. */
#include <stdio.h>
#include <stdlib.h>
#include "../jobmod_cbe85abb417c.c"
#include <process.h>
#include <windows.h>                /* (behind it: it has a macro `small`) */

volatile int g_spu_jobrec_mode;
void spu_native_dead_ls(uint32_t lo, uint32_t hi) { (void)lo; (void)hi; }
int spu_native_register(int image, uint32_t at, int (*fn)(spu_context*)) { (void)image; (void)at; (void)fn; return 0; }
void spu_indirect_branch(spu_context* c) { (void)c; }

enum { TIMES = 3000 };
static uint8_t s_ls[0x40000 + 64];
static spu_context s_c;
static volatile int s_over;

static unsigned __stdcall maker(void* unused)
{
    (void)unused;
    for (int i = 0; i < TIMES; i++) make_tables(&s_c);
    __atomic_store_n(&s_over, 1, __ATOMIC_RELEASE);
    return 0;
}
static uint32_t differ(const void* now, const void* then, size_t bytes)
{
    uint32_t n = 0;
    FENCE();
    for (size_t i = 0; i < bytes / 4; i++) n += ((const volatile uint32_t*)now)[i] != ((const uint32_t*)then)[i];
    return n;
}
int main(void)
{
    s_c.ls = s_ls;
    for (uint32_t i = 0; i < 8 * 4 * 16; i++) {
        const float v = 0.25f + (float)i / 1024.0f;
        uint32_t w;
        memcpy(&w, &v, 4);
        ls_put32(&s_c, T_SYNTHESIS + 4 * i, w);
    }
    make_tables(&s_c);
    static float window[8][4][16], power[sizeof g_power / 4], gain[128];
    memcpy(window, g_window, sizeof window);
    memcpy(power, g_power, sizeof power);
    memcpy(gain, g_gain, sizeof gain);
    uint32_t looks = 0, wrong = 0, not_zero = 0;
    for (uint32_t k = 0; k < 8; k++) not_zero += window[k][1][0] != 0.0f;
#if !defined(__FMA__)
    static vd window_d[8][4][8];
    memcpy(window_d, g_window_d, sizeof window_d);
#endif
    const HANDLE t = (HANDLE)_beginthreadex(0, 0, maker, 0, 0, 0);
    while (!__atomic_load_n(&s_over, __ATOMIC_ACQUIRE)) {
        wrong += differ(g_window, window, sizeof window);
#if !defined(__FMA__)
        wrong += differ(g_window_d, window_d, sizeof window_d);
#endif
        if (!(looks++ & 63)) wrong += differ(g_power, power, sizeof power) + differ(g_gain, gain, sizeof gain);
    }
    WaitForSingleObject(t, INFINITE);
    printf("music tables: made %d times, looked at %u times, %u numbers that were not the finished ones, %u places not 0\n", TIMES, looks, wrong, not_zero);
    return wrong || not_zero || !looks;
}
