/* rsx_fp_dump.inc -- diagnosis: every new fragment program a draw comes with, as it stood in memory (PS3_FP_DUMP=<file>[,<address>]).
 *
 * Included by rsx_draw_engine.c, draw thread only, one test when it is off. A record: 16 u32 {'FPD1', the frame, the draw, where (location,
 * offset), its size, the hash of its instructions (2), SHADER_CONTROL, how many bytes were other ones 0.3 ms later, the four words at
 * <address> (a game's own pointers into the buffer its programs are copied to), 0, 0}, then the program, then the later copy if it is another. */
enum { FP_DUMP_MOST = 6000 };
static void eng_fp_dump(const eng_fp_memo* m)
{
    static int on = -1;
    static FILE* f;
    static u32 note, n, setn;
    static u64 set[16384];
    if (__builtin_expect(on < 0, 0)) {
        const char* e = getenv("PS3_FP_DUMP");
        on = e && *e;
        if (on) {
            char p[512];
            snprintf(p, sizeof p, "%s", e);
            char* c = strrchr(p, ',');
            if (c) { *c = 0; note = (u32)strtoul(c + 1, NULL, 16); }
            f = fopen(p, "wb");
            on = f != NULL;
        }
    }
    if (__builtin_expect(!on, 1) || n >= FP_DUMP_MOST) return;
    for (u32 i = (u32)(m->structural * 0x9E3779B97F4A7C15ull >> 50);; i = (i + 1) & 16383u) {
        if (set[i] == m->structural) return;
        if (!set[i]) { if (setn >= 12000u) return; set[i] = m->structural; setn++; break; }
    }
#ifdef _WIN32
    LARGE_INTEGER a, b, q;
    QueryPerformanceFrequency(&q); QueryPerformanceCounter(&a);
    do { YieldProcessor(); QueryPerformanceCounter(&b); } while ((b.QuadPart - a.QuadPart) * 10000 < q.QuadPart * 3);
#else
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    do clock_gettime(CLOCK_MONOTONIC, &b); while ((b.tv_sec - a.tv_sec) * 1000000000ll + (b.tv_nsec - a.tv_nsec) < 300000);
#endif
    static u8 late[ENG_FP_MAX_BYTES];
    const u8* now = eng_guest_ptr(NULL, m->loc, m->off, m->size);
    u32 other = 0;
    if (now) { memcpy(late, now, m->size); for (u32 i = 0; i < m->size; i++) other += late[i] != m->bytes[i]; }
    u32 h[16] = { 0x31445046u, (u32)g.frames, s_draw_serial, m->loc, m->off, m->size, (u32)m->structural, (u32)(m->structural >> 32), rsx_dsp_reg(&g.rsx, 0x1D60), other };
    if (note) for (u32 i = 0; i < 4; i++) { const u8* w = vm_base + note + 4 * i; h[10 + i] = (u32)w[0] << 24 | (u32)w[1] << 16 | (u32)w[2] << 8 | w[3]; }
    fwrite(h, sizeof h, 1, f);
    fwrite(m->bytes, 1, m->size, f);
    if (other) fwrite(late, 1, m->size, f);
    n++;
    if (!(n & 15u)) fflush(f);
}
