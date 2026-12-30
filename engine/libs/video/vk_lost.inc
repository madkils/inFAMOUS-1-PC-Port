/* vk_lost.inc -- the graphics driver stopped under the game (included by rsx_vulkan_backend.c; GitHub #201).
 *
 * After VK_ERROR_DEVICE_LOST (a shader or a pass the driver hung on; Windows then resets the graphics chip) every submit
 * fails for the rest of the run: the picture stands still for ever, the sound and the game go on behind it, and nothing
 * told the player. Now the log says which call failed with which result and on which driver, a message box says it to the
 * player, and the game is closed the normal way (ps3_host_quit: a save being written is finished) once the box is
 * answered, or after two minutes. The same after 300 failed submits in a row, whatever their result.
 * PS3_VK_LOST=0: only the log lines (the run goes on without a picture, as before). PS3_NO_MSGBOX=1: no box.
 * PS3_TEST_GPU_LOST=<s> (test): from then on, <s> seconds after the first submit, every one of these calls is taken for one that said
 * "device lost". The card itself goes on, so nothing outside this program notices. */
static struct {
    volatile int told; volatile u32 bad;
    char gpu[256], drv[600];                            /* vk_start_lines.inc fills in these four */
    VkPhysicalDeviceDriverPropertiesKHR props; int have_props;
} s_lost;

extern void ps3_host_quit(const char* why);     /* libs/system/cellSysutil.c */

#ifdef _WIN32
static DWORD WINAPI vk_lost_box(LPVOID unused)
{
    (void)unused;
    static char msg[1600];
    snprintf(msg, sizeof msg,
             "The graphics driver of this PC stopped working, so the game can no longer draw anything and has to close.\n\n"
             "Graphics: %s\nDriver: %s\n\n"
             "The driver may be old, or the port has a fault that this graphics card trips over. If your driver is not the "
             "newest, install the newest one from the maker's own site (Intel, AMD or NVIDIA). If you overclock the "
             "graphics card, try it without.\n\n"
             "If it happens again, please report it with the game's log (game.log, in the folder \"logs\" of its settings): it says what the "
             "graphics card was doing.",
             s_lost.gpu[0] ? s_lost.gpu : "(unknown)", s_lost.drv[0] ? s_lost.drv : "(unknown)");
    MessageBoxA(NULL, msg, PS3_TITLE_PORT, MB_OK | MB_ICONERROR | MB_SETFOREGROUND | MB_TOPMOST);
    return 0;
}
static DWORD WINAPI vk_lost_main(LPVOID unused)
{
    (void)unused;
    const char* quiet = getenv("PS3_NO_MSGBOX");
    if (s_vk.windowed && !(quiet && *quiet == '1')) {
        HANDLE h = CreateThread(NULL, 0, vk_lost_box, NULL, 0, NULL);
        if (h) { WaitForSingleObject(h, 120000); CloseHandle(h); }
    }
    ps3_host_quit("the graphics driver stopped");
    return 0;
}
#else
static void* vk_lost_main(void* unused)
{
    (void)unused;
    ps3_host_quit("the graphics driver stopped");
    return NULL;
}
#endif

static void vk_lost(VkResult r, const char* what)
{
    if (__atomic_exchange_n(&s_lost.told, 1, __ATOMIC_ACQ_REL)) return;
    ps3_problem("graphics driver", "it stopped: %s returned VkResult %d%s", what, (int)r, r == VK_ERROR_DEVICE_LOST ? " (device lost)" : "");
    fprintf(stderr, "[RSX vulkan] GRAPHICS DRIVER STOPPED: %s returned VkResult %d%s; nothing can be drawn any more "
                    "(graphics: %s; driver: %s)\n",
            what, (int)r, r == VK_ERROR_DEVICE_LOST ? " (device lost)" : "",
            s_lost.gpu[0] ? s_lost.gpu : "unknown", s_lost.drv[0] ? s_lost.drv : "unknown");
    fflush(stderr);
    if (r == VK_ERROR_DEVICE_LOST) vk_ci_report();
    const char* e = getenv("PS3_VK_LOST");
    if (e && *e == '0') return;
#ifdef _WIN32
    HANDLE h = CreateThread(NULL, 0, vk_lost_main, NULL, 0, NULL);
    if (h) CloseHandle(h);
#else
    pthread_t t;
    if (pthread_create(&t, NULL, vk_lost_main, NULL) == 0) pthread_detach(t);
#endif
}

static volatile int s_lost_test;                /* 0 not read, 1 no test, 2 waits for its time, 3 lost */
static VkResult vk_lost_test(VkResult r)
{
    extern unsigned long long ps3_ms_now(void);
    static u64 at;
    static volatile int first;
    if (s_lost_test == 0 && !__atomic_exchange_n(&first, 1, __ATOMIC_ACQ_REL)) {
        const char* e = getenv("PS3_TEST_GPU_LOST");
        const double s = e ? atof(e) : 0.0;
        at = ps3_ms_now() + (u64)(s * 1000.0);
        __atomic_store_n(&s_lost_test, s > 0.0 ? 2 : 1, __ATOMIC_RELEASE);
    }
    if (__atomic_load_n(&s_lost_test, __ATOMIC_ACQUIRE) == 2 && ps3_ms_now() >= at && __atomic_exchange_n(&s_lost_test, 3, __ATOMIC_ACQ_REL) == 2)
        fprintf(stderr, "[test] PS3_TEST_GPU_LOST: the graphics device counts as lost from here on\n");
    return s_lost_test == 3 ? VK_ERROR_DEVICE_LOST : r;
}

/* the result of a fence wait, an acquire or a present, passed through */
static inline VkResult vk_dev(VkResult r, const char* what)
{
    if (__builtin_expect(s_lost_test != 1, 0)) r = vk_lost_test(r);
    if (__builtin_expect(r == VK_ERROR_DEVICE_LOST, 0)) vk_lost(r, what);
    return r;
}

/* the result of a queue submit, passed through; any thread that submits */
static VkResult vk_dev_submit(VkResult r, const char* what)
{
    if (__builtin_expect(s_lost_test != 1, 0)) r = vk_lost_test(r);
    if (__builtin_expect(r == VK_SUCCESS, 1)) {
        if (__atomic_load_n(&s_lost.bad, __ATOMIC_RELAXED)) __atomic_store_n(&s_lost.bad, 0u, __ATOMIC_RELAXED);
        return r;
    }
    const u32 n = __atomic_add_fetch(&s_lost.bad, 1u, __ATOMIC_RELAXED);
    ps3_problem("vulkan", "%s failed (VkResult %d)", what, (int)r);
    if (n <= 5u || (n & (n - 1u)) == 0u) fprintf(stderr, "[RSX vulkan] %s failed (VkResult %d, %u in a row)\n", what, (int)r, n);
    if (r == VK_ERROR_DEVICE_LOST || n >= 300u) vk_lost(r, what);
    return r;
}
