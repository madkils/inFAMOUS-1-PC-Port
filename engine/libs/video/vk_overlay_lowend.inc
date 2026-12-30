/* ---- (lowend) small graphics cards: the automatic choice and the presets ----
 * Included by vk_overlay.cpp after its page helpers (section, hint, extra_set,
 * apply_setting). The settings are kLowEnd's (top of vk_overlay.cpp).
 *
 * Automatic (vk_overlay_lowend_auto, from the Vulkan backend once it knows the
 * GPU, before anything reads these settings): a card with at most
 * LOWEND_VRAM_MB of its own memory (the 4 GB class: GTX 1650, RTX 3050 laptop,
 * RX 6500) or integrated graphics starts with the low-end values -- only for
 * the settings the player has not chosen (no variable set when the game
 * started, no line in the settings file; the launcher's PS3_OVERLAY_DEFAULTS
 * are not a choice). Nothing is written to the file. Windowed runs only (a
 * headless run is a test). PS3RECOMP_LOWEND=0: never, =1: as if the card were
 * small (tests). What the set saves was measured on an RTX 2070 Super (the
 * kLowEnd comment): ~20% of the GPU frame and ~0.25 GB; a 4 GB card itself
 * was not available.
 * [lod] Integrated graphics only (not a small card, not PS3RECOMP_LOWEND=1
 * alone): Detail distance starts at Low too, by the same rule (the player's
 * own choice, a variable or a line in the file, is kept). It is not part of
 * the presets' buttons.
 *
 * lowend_preset sets all of them at once, as the player's choice (live where
 * the module takes it, saved): the timed script's preset=low|standard. */

#define LOWEND_VRAM_MB 4608u                  /* 4.5 GB: a 4 GB card reports 4096 (some 3840..4095) */

static bool s_auto_first;                     /* nobody has picked a level yet: auto_first_start */
static int s_le_auto = -1;                    /* -1 not decided, 0 standard, 1 low-end */
static unsigned s_le_mb;
static int s_le_changed;   /* (s_le_integrated: vk_overlay.cpp, the menu's anti-aliasing row asks for it too) */

static const char* le_std(int i) { return s_le_def[i][0] ? s_le_def[i] : kLowEnd[i].std_; }
/* the value in effect: the variable, else what the module uses without it */
static const char* le_now(int i)
{
    const char* e = getenv(kLowEnd[i].var);
    return (e && *e) ? e : kLowEnd[i].unset;
}
static bool le_same(int i, const char* a, const char* b)   /* "" = unset */
{
    return !strcmp(*a ? a : kLowEnd[i].unset, *b ? b : kLowEnd[i].unset);
}
static bool le_players(int i)
{
    if (overlay_off()) return getenv(kLowEnd[i].var) != NULL;   /* no preload: the environment is all there is */
    return s_le_src[i] == LE_ENV || s_le_src[i] == LE_FILE;
}
/* A [light] value straight into its module too: seeded before this ran, it
 * would not read the environment again. */
static void le_lightfx_store(const char* var, const char* v)
{
    for (int id = 0; id < PS3_LFX_COUNT; id++)
        if (!strcmp(var, ps3_lightfx_name(id))) { ps3_lightfx_seed(); ps3_lightfx_store(id, ps3_lightfx_parse(id, v)); }
}

/* What the choice for a card sets, and how it was before (vk_overlay_card.h). */
static CardChoice s_card;
static struct { char start[V_N][48]; int aa, aniso; float scale; } s_card_was;
static void card_first(void)                  /* before the first choice */
{
    memcpy(s_card_was.start, s_start, sizeof s_start);
    s_card_was.aa = vk_postfx_aa(); s_card_was.aniso = vk_postfx_aniso(); s_card_was.scale = vk_postfx_render_scale_wanted();
}
/* `start`: it is the value in effect at start, so the menu asks for no restart */
static void card_set(const char* var, const char* v)
{
    s_card.set(var, v);
    le_lightfx_store(var, v);
    if (!strcmp(var, "PS3RECOMP_RENDER_SCALE")) vk_postfx_set_render_scale((float)atof(v));
    if (!strcmp(var, "PS3RECOMP_UPSCALE_MODE")) vk_postfx_set_named(var, v);   /* nobody takes it live yet, and it has been read by now */
    const int x = var_index(var);
    if (x >= 0) snprintf(s_start[x], sizeof s_start[x], "%s", v);
}
static void card_back(void)                   /* that card cannot be used */
{
    const int n = s_card.back([](const char* var, const char* was) {
        le_lightfx_store(var, was);
        /* these know no "not set" */
        if (!strcmp(var, "PS3RECOMP_RENDER_SCALE")) vk_postfx_set_render_scale(s_card_was.scale);
        if (!strcmp(var, "PS3RECOMP_UPSCALE_MODE")) vk_postfx_set_named(var, was);
        if (!strcmp(var, "PS3RECOMP_ANISO")) vk_postfx_set_aniso(s_card_was.aniso);
        if (!strcmp(var, "PS3RECOMP_AA")) vk_postfx_set_aa(s_card_was.aa);
        const int x = var_index(var);
        if (x >= 0) memcpy(s_start[x], s_card_was.start[x], sizeof s_start[x]);
    });
    pc_ls_preset(PC_LS_NONE);
    s_auto_first = false; s_le_changed = 0;
    fprintf(stderr, "[preset] another graphics card: %d setting(s) chosen for the one before are as they were\n", n);
}

/* [preset] Auto: what this machine gets. No benchmark: memory, kind of card, cores, the screen (pc_auto_choose). */
extern "C" int ps3_host_fast_cores(void);
extern "C" int ps3_host_slow_cores(void);
extern "C" int ps3_host_avx2(void);
static pc_auto_pick s_auto;
static bool s_auto_known;
static int s_le_half = -1;                    /* the card's shaders know 16 bit numbers (vk_overlay_lowend_auto) */
static const pc_auto_pick& auto_pick(void)
{
    if (!s_auto_known) {
        const SDL_DisplayMode* dm = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay());
        const float d = dm && dm->pixel_density > 0.0f ? dm->pixel_density : 1.0f;
        pc_auto_pc pc;
        pc.vram_mb = s_le_mb; pc.integrated = s_le_integrated; pc.half_floats = s_le_half;
        pc.fast = ps3_host_fast_cores(); pc.slow = ps3_host_slow_cores(); pc.threads = ps3_host_cpus();
        pc.avx2 = ps3_host_avx2();
        pc.w = dm ? (int)((float)dm->w * d + 0.5f) : 0; pc.h = dm ? (int)((float)dm->h * d + 0.5f) : 0;
#ifdef _WIN32
        if (!pc.h) {                          /* --prepare-shaders has no window: the same choice as play's */
            DEVMODEA m; memset(&m, 0, sizeof m); m.dmSize = sizeof m;
            if (EnumDisplaySettingsA(NULL, ENUM_CURRENT_SETTINGS, &m)) { pc.w = (int)m.dmPelsWidth; pc.h = (int)m.dmPelsHeight; }
        }
#endif
        pc_auto_choose(&pc, &s_auto);
        s_auto_known = true;
        fprintf(stderr, "[preset] this PC: %u MB%s%s, %d + %d cores, %d threads%s, screen %dx%d\n", s_le_mb, s_le_integrated ? " (integrated)" : "",
                s_le_half == 1 ? ", 16 bit shaders" : "", pc.fast, pc.slow, pc.threads, pc.avx2 ? "" : ", no AVX2", pc.w, pc.h);
    }
    return s_auto;
}
static int auto_level(void) { return auto_pick().card; }
/* the value Auto gives a setting; NULL: it leaves it alone */
static const char* auto_value(int i)
{
    static char size[8];
    const pc_auto_pick& a = auto_pick();
    if (!strcmp(kAuto[i].var, "PS3RECOMP_RENDER_SCALE")) { snprintf(size, sizeof size, "%g", a.q / 12.0); return size; }
    if (!strcmp(kAuto[i].var, "PS3RECOMP_MSAA")) return a.msaa ? "2" : "off";
    if (!strcmp(kAuto[i].var, "PS3_PC_DRS")) return a.drs ? "1" : "0";
    return kAuto[i].v[kAuto[i].by == BY_CPU ? a.cpu : a.card];
}
/* is `row` in PS3_QUALITY_HAND (a comma list)? */
static bool auto_hand(const char* row)
{
    const char* h = getenv("PS3_QUALITY_HAND");
    const size_t n = strlen(row);
    for (const char* p = h; p && n && *p; ) {
        const char* c = strchr(p, ',');
        const size_t len = c ? (size_t)(c - p) : strlen(p);
        if (len == n && !strncmp(p, row, n)) return true;
        p = c ? c + 1 : NULL;
    }
    return false;
}
/* Nobody has picked a level yet (the first start): the same choice as Auto's, and every setting that stands in the player's file, or was
 * set for this run, stays. PS3_QUALITY_FIRST=0: the engine's defaults, the same on every PC (the tests).
 * Nothing goes into the file until the player changes something. */
static bool auto_first_start(void)
{
    const char* q = getenv(kVar[V_QUALITY]);
    const char* on = getenv("PS3_QUALITY_FIRST");
    const char* low = getenv("PS3RECOMP_LOWEND");
    if ((q && *q) || (on && *on == '0') || (low && *low) || overlay_off() || !s_preload_done) return false;
    std::string hand;
    for (int i = 0; i < AUTO_N; i++)
        if (*kAuto[i].row && s_au_src[i] == LE_FILE && ("," + hand + ",").find("," + std::string(kAuto[i].row) + ",") == std::string::npos)
            hand += (hand.empty() ? "" : ",") + std::string(kAuto[i].row);
    card_set(kVar[V_QUALITY], "auto");
    card_set("PS3_QUALITY_HAND", hand.c_str());
    return s_auto_first = true;
}
static int auto_apply_at_start(const char* gpu)
{
    static const char* const kName[4] = { "Low", "Medium", "High", "Ultra" };
    char list[1200];
    int k = 0, n = 0;
    list[0] = 0;
    for (int i = 0; i < AUTO_N; i++) {
        const char* var = kAuto[i].var;
        const char* v = auto_value(i);
        if (!v || menu_off(kAuto[i].row)) continue;
        /* a variable set for this run, a row the player changed by hand and a line of their own in the file win */
        if (s_au_src[i] == LE_ENV || (s_au_src[i] == LE_FILE && (!*kAuto[i].row || auto_hand(kAuto[i].row)))) continue;
        card_set(var, v);
        if (k < (int)sizeof list - 80) k += snprintf(list + k, sizeof list - (size_t)k, " %s=%s", var, v);
        n++;
    }
    pc_ls_preset(auto_level());
    fprintf(stderr, "[preset] Auto%s: %s -> the graphics card's settings %s, the processor's %s, %dp (%d setting(s):%s)\n",
            s_auto_first ? " (nothing picked yet; PS3_QUALITY_FIRST=0: the same on every PC)" : "", gpu ? gpu : "GPU",
            kName[auto_pick().card], kName[auto_pick().cpu], auto_pick().q * 60, n, list);
    return n;
}

extern "C" int vk_overlay_lowend_auto(unsigned vram_mb, int integrated, int half_floats, const char* gpu)
{
    const char* f = getenv("PS3RECOMP_LOWEND");
    int low;
    if (f && f[0] == '0' && !f[1]) low = 0;
    else if (f && f[0] == '1' && !f[1]) low = 1;
    else low = integrated || (vram_mb && vram_mb <= LOWEND_VRAM_MB);
    s_le_mb = vram_mb; s_le_integrated = integrated; s_le_half = half_floats; s_le_auto = low;
    s_auto_known = false;                      /* (asked again for the next card when the first could not be used) */
    { static bool again; if (again) card_back(); else card_first(); again = true; }
    rsx_hdtex_set_vram(vram_mb, integrated);   /* (hdtex) the pack's size limit for this card */
    (void)auto_first_start();
    { const char* q = getenv(kVar[V_QUALITY]);                                        /* [preset] */
      if (q && !SDL_strcasecmp(q, "auto")) { s_le_auto = auto_level() == 0; auto_apply_at_start(gpu); return 0; }
      /* the level picked in an earlier game: its rows are in the settings file, the lights' and shadows' knobs are not */
      static const char* const kLevel[PC_LS_LEVELS] = { "low", "medium", "high", "ultra" };
      int level = low ? PC_LS_LOW : -1;
      for (int l = 0; l < PC_LS_LEVELS; l++) if (q && !SDL_strcasecmp(q, kLevel[l])) level = l;
      if (level >= 0) pc_ls_preset(level); }
    if (!low) {
        fprintf(stderr, "[lowend] %s, %u MB of video memory: the standard settings%s\n", gpu ? gpu : "GPU", vram_mb,
                f && f[0] == '0' && !f[1] ? " (PS3RECOMP_LOWEND=0)" : "");
        return 0;
    }
    char list[640];
    int k = 0, n = 0;
    list[0] = 0;
    for (int i = 0; i < LOWEND_N; i++) {
        const char* var = kLowEnd[i].var;
        const char* lo = kLowEnd[i].low;
        if (le_players(i)) {
            if (k < (int)sizeof list - 80) k += snprintf(list + k, sizeof list - (size_t)k, " %s=%s (yours, kept)", var, le_now(i));
            continue;
        }
        char was[24];
        snprintf(was, sizeof was, "%s", le_now(i));
        if (le_same(i, was, lo)) continue;
        card_set(var, lo);
        if (k < (int)sizeof list - 80) k += snprintf(list + k, sizeof list - (size_t)k, " %s=%s (was %s)", var, lo, was);
        n++;
    }
    if (integrated && !menu_off("detail")) { /* [lod] fewer detailed models: the draws an integrated GPU has no time for */
        const int v = V_DETAIL;
        const bool players = overlay_off() ? getenv(kVar[v]) != NULL : (s_env_set[v] || s_saved[v][0] != 0);
        const char* now = getenv(kVar[v]);
        if (players) {
            if (k < (int)sizeof list - 80) k += snprintf(list + k, sizeof list - (size_t)k, " %s=%s (yours, kept)", kVar[v], now ? now : "");
        } else if (!(now && !strcmp(now, "low"))) {
            card_set(kVar[v], "low");
            if (k < (int)sizeof list - 80) k += snprintf(list + k, sizeof list - (size_t)k, " %s=low (was %s)", kVar[v], now && *now ? now : "normal");
            n++;
        }
    }
    s_le_changed = n;
    fprintf(stderr, "[lowend] %s, %u MB of video memory%s%s: low-end defaults for %d setting(s):%s\n",
            gpu ? gpu : "GPU", vram_mb, integrated ? " (integrated)" : "",
            f && f[0] == '1' && !f[1] ? " (PS3RECOMP_LOWEND=1)" : "", n, list[0] ? list : " none");
    return n;
}

extern "C" int vk_overlay_lowend_state(void) { return s_le_auto; }   /* (specs) the [specs] line */

/* At attach: say so once. */
static void lowend_attach(void)
{
    if (s_auto_first) {                      /* the first starts, until the player changes something */
        static const char* const kName[4] = { "Low", "Medium", "High", "Ultra" };
        char b[200];
        snprintf(b, sizeof b, "Picture set for this PC: %s, %dp (F2 > Performance to change)", kName[auto_pick().card], auto_pick().q * 60);
        notice_for(b, 10.0);
        return;
    }
    if (s_le_auto != 1 || s_le_changed <= 0) return;
    /* what it means for the picture, and where to change it (GitHub #73: "the game uses 1920x1080", the
     * resolution row not found) */
    char b[200], what[40];
    if (vk_postfx_render_scale() <= 1.01f) snprintf(what, sizeof what, "lighter settings, 720p picture");
    else snprintf(what, sizeof what, "lighter settings");
    if (s_le_integrated) snprintf(b, sizeof b, "Integrated graphics: %s (F2 > Performance to change)", what);
    else snprintf(b, sizeof b, "%.1f GB graphics card: %s (F2 > Performance to change)", (double)s_le_mb / 1024.0, what);
    notice_for(b, 10.0);
}

/* The old Low-end PC / Standard buttons' sets (the timed script's preset=low|standard); the menu's
 * Quality preset row (vk_overlay_menu.inc [preset]) took the buttons' place. */
static void lowend_preset(bool low)
{
    for (int i = 0; i < LOWEND_N; i++) {
        const char* var = kLowEnd[i].var;
        const char* v = low ? kLowEnd[i].low : le_std(i);
        const int k = var_index(var);
        if (k >= 0) apply_setting(k, v);     /* the internal resolution: saved, used at the next start */
        else { ps3_setting_apply(var, v); extra_set(var, v); }
    }
    s_ui_stale = true;
    const char* rs = getenv("PS3RECOMP_RENDER_SCALE");
    const bool restart = fabs((rs ? atof(rs) : 1.0) - (double)vk_postfx_render_scale()) > 0.01;
    char b[160];
    snprintf(b, sizeof b, "%s settings on%s", low ? "Low-end PC" : "Standard",
             restart ? " (the internal resolution changes at the next start)" : "");
    notice_for(b, 5.0);
}

extern "C" int rsx_vk_vram_now(unsigned* use_mb, unsigned* budget_mb, unsigned* card_mb);
