/* cfl_menu.inc -- infamousCFL's own settings menu (F2, or L3+R3). Included by vk_overlay.cpp after
 * vk_overlay_menu.inc, whose rows (MRow: a value and how to set it) it reads; the tabs, the look, the presets
 * and the texts (cfl_text.inc) are its own.
 *
 *   Top: the name and the tabs (L1 / R1, Q / E). Left: the tab's settings. Right: what the focused one does,
 *   and what the game is doing right now (fps, the processor, the size it is drawn at). Bottom: the buttons.
 *
 * Beta 2: the same menu on Sami Enazi's engine. Texts that cfl_text.inc does not have are looked up while they are drawn
 * (assets/lang/pt/menu.txt). PS3_CFL_MENU=0: the engine's own menu. */

static bool menu_cfl(void) { static int v = -1; if (v < 0) { const char* e = getenv("PS3_CFL_MENU"); v = !PS3_TITLE_INF2 && !(e && *e == '0'); } return v != 0; }

/* the language of the texts: the overlay's own (PS3_MENU_LANG, else the game's or Windows') */
static void cfl_lang_update(void) { s_cl = menu_cfl() && vk_ov_lang() == VK_OV_PT ? CL_PT : CL_EN; }

/* ---- the tabs ---------------------------------------------------------------- */
enum { CT_PERF, CT_PICTURE, CT_LIGHT, CT_SCREEN, CT_CONTROLS, CT_SOUND, CT_TROPHIES, CT_ABOUT, CT_N };
static const struct { const char* name; const char* key; } kCflTab[CT_N] = {
    { "Performance", "performance" }, { "Picture", "picture" }, { "Light and effects", "light" }, { "Screen", "screen" },
    { "Controls", "controls" }, { "Sound and language", "sound" }, { "Trophies", "trophies" }, { "About", "about" } };
static int s_ct, s_ct_want = -1;
static std::string s_ct_key[CT_N];
static void cfl_tab_step(int d) { s_ct_want = ((s_ct_want >= 0 ? s_ct_want : s_ct) + d + CT_N) % CT_N; }
static bool cfl_tab_script(const char* w)
{
    for (int i = 0; i < CT_N; i++) if (!SDL_strcasecmp(w, kCflTab[i].key)) { s_ct_want = i; set_open(1); return true; }
    return false;
}

/* ---- the presets --------------------------------------------------------------- */
/* shlod: PS3RECOMP_SHADOW_LOD (0 full, 1 reduced); streets: PS3_STREETS, percent of the game's people and cars */
static const char* const kCstVal[] = { "50", "75", "100", "150", "200", "300" };
static const char* const kCstName[] = { "Half", "Three quarters", "The game's", "Half again as many", "Twice as many", "Three times as many" };
static const struct { const char* name; int up, shlod, streets; const char* desc; } kCflPreset[] = {
    { "Native",      1, 0, 2, "Full resolution, every person, car and shadow. The heaviest on the graphics card." },
    { "Quality",     3, 0, 2, "Drawn at 67% and enlarged. Lighter on the graphics card, nearly the same picture." },
    { "Balanced",    4, 1, 2, "Drawn at 59%, with lighter far shadows." },
    { "Performance", 5, 1, 2, "Drawn at 50%, with lighter far shadows." },
    { "Max FPS",     5, 1, 0, "Drawn at 50%, lighter far shadows and half the people and cars. The most fps, the plainest picture." },
    /* up 0: a fixed 720p with no upscaler, and the lighting and effects extras back to the console's */
    { "PS3 (original)", 0, 0, 2, "720p with the console's own shadows, glow and effects and no upscaler. Light on the graphics card." },
    { "Weak PC",     0, 1, 0, "720p with no upscaler, no extra effects, lighter far shadows and half the people and cars: lighter on the card and on the processor." },
};
enum { CFL_PRESET_N = 7 };   /* the row has one more in front: Automatic (the engine's own choice for this PC) */
static int cfl_streets(void)
{
    char b[16];
    const char* e = ps3_setting_read(kVar[V_STREETS], b, sizeof b);
    const int n = e && *e ? atoi(e) : 100;
    return n < 63 ? 0 : n < 88 ? 1 : n < 125 ? 2 : n < 175 ? 3 : n < 250 ? 4 : 5;
}
static bool cfl_auto(void) { const char* e = getenv(kVar[V_QUALITY]); return e && !SDL_strcasecmp(e, "auto"); }
static int cfl_preset(void)
{
    const int st = cfl_streets();
    const char* d = getenv(kVar[V_DRS]);
    if (d && *d == '1') return -1;
    for (int i = 0; i < CFL_PRESET_N; i++) if (kCflPreset[i].up == s_ui.upmode && (kCflPreset[i].up || s_ui.scale == 0) && kCflPreset[i].shlod == s_ui.shadow_lod && kCflPreset[i].streets == st) return i;
    return -1;
}
static void cfl_preset_set(int i)
{
    if (i < 0 || i >= CFL_PRESET_N) return;
    apply_setting(V_QUALITY, "custom");   /* else the engine's own preset sets it all again at the next start */
    apply_setting(V_DRS, "0");
    if (!kCflPreset[i].up) {
        if (s_ui.scale != 0) { s_ui.scale = 0; apply_setting(V_RENDER_SCALE, kScale[0]); }
        for (int id = 0; id < PS3_LFX_COUNT; id++) lfx_choose(id, atoi(lfx_off_value(id)));
        shadow_quality_set(0);
        apply_setting(V_MSAA, "off");   /* else the next start draws 720p with MSAA 4x */
        fx_set("PS3RECOMP_FX_RES", "1"); fx_set("PS3RECOMP_FX_GLOW", "1"); fx_set("PS3RECOMP_DOF_RES", "0");
    }
    if (s_ui.upmode != kCflPreset[i].up) { s_ui.upmode = kCflPreset[i].up; apply_setting(V_UPSCALE_MODE, kUpMode[s_ui.upmode]); }
    s_ui.shadow_lod = kCflPreset[i].shlod;
    apply_setting(V_SHADOW_LOD, s_ui.shadow_lod ? "20" : "1");
    apply_setting(V_STREETS, kCstVal[kCflPreset[i].streets]);
    s_ui_stale = true;
    fprintf(stderr, "[cfl] preset %s\n", kCflPreset[i].name);
}

/* ---- rows ------------------------------------------------------------------------ */
static std::vector<std::string> cfl_trs(const char* const* a, int n) { std::vector<std::string> v; for (int i = 0; i < n; i++) v.push_back(TR(a[i])); return v; }
/* rows of the settings pages, by id, in this order, their texts in the player's language */
static void cfl_take(Rows& R, int page, const char* ids)
{
    Rows A; kPageFn[page](A);
    for (const char* p = ids; p && *p;) {
        const char* e = strchr(p, ',');
        const std::string id(p, e ? (size_t)(e - p) : strlen(p));
        for (MRow& r : A) if (r.id == id && !menu_off(page, r.id.c_str())) {
            bool k;
            qp_watch(page, r);   /* changed by hand: the engine's preset leaves it alone */
            r.label = cfl_tr(r.label.c_str(), &k);
            for (std::string& o : r.opts) o = TR(o.c_str());
            { const std::string d = cfl_tr(r.desc.c_str(), &k); r.desc = d; }
            r.vtext = TR(r.vtext.c_str()); r.button = TR(r.button.c_str());
            { const std::string s = cfl_tr(r.status.c_str(), &k); r.status = (k && s_cl != CL_EN) || r.status_warn ? s : ""; }
            r.note.clear();
            R.push_back(std::move(r));
            break;
        }
        p = e ? e + 1 : NULL;
    }
}
static void cfl_extra(const char* var, const char* v) { extra_set(var, v); ps3_setting_setenv(var, v); }   /* a setting outside kVar */
static void cfl_page_perf(Rows& R)
{
    { const bool au = cfl_auto();
      const int c = au ? 0 : cfl_preset() + 1;   /* 0 = none of ours */
      std::vector<std::string> o = { TR("Automatic") }; for (const auto& p : kCflPreset) o.push_back(TR(p.name));
      MRow& r = mrow_choice(R, "preset", TR("Preset"), o, au ? 0 : c ? c : -1, [](int i) { if (i) cfl_preset_set(i - 1); else quality_preset_set(QP_AUTO); });
      if (!au && !c) r.vtext = TR("Custom");
      r.d(TR(au ? "Chosen from this PC's graphics card, processor and screen. Change anything and it stays yours."
                : !c ? "You changed one of the items below. Pick a preset to set them all together." : kCflPreset[c - 1].desc)); }
    /* resolution: the screen's (the presets and the upscaler work on it), or a fixed one drawn without an upscaler */
    { std::vector<std::string> o = { TR("Same as the screen"), "720p", "1080p", "1440p", "4K" };
      mrow_choice(R, "res", TR("Resolution"), o, s_ui.upmode ? 0 : s_ui.scale + 1, [](int i) {
          if (i > 0) { s_ui.scale = i - 1; apply_setting(V_RENDER_SCALE, kScale[i - 1]); }
          s_ui.upmode = i > 0 ? 0 : 1; apply_setting(V_UPSCALE_MODE, kUpMode[s_ui.upmode]); qp_custom("res"); qp_custom("upmode"); s_ui_stale = true; })
          .d(TR("Same as the screen: the presets, DLSS and FSR work on it. A fixed one turns DLSS, FSR and frame generation off; above your screen's it gives a cleaner picture and weighs much more on the graphics card.")); }
    { static const char* const n[] = { "Automatic", "FSR 1", "FSR 3", "DLSS" };
      MRow& r = mrow_choice(R, "uptech", TR("Upscaler"), cfl_trs(n, 4), s_ui.uptech, [](int i) { s_ui.uptech = i; apply_setting(V_UPSCALER, kUpTech[i]); qp_custom("uptech"); });
      r.d(TR("How the smaller picture is enlarged. DLSS needs an NVIDIA RTX card and is the sharpest; FSR 3 runs on any card; FSR 1 is the lightest.")).off(s_ui.upmode == 0);
      if (vk_postfx_upscaler_setting() == 2 && vk_dlss_state() != 2) r.st(TR("DLSS is not available on this PC: FSR is used."), true); }
    if (ps3_setting_applier(kVar[V_FRAMEGEN])) {
      const char* e = getenv(kVar[V_FRAMEGEN]);
      mrow_toggle(R, "framegen", TR("Frame generation"), e && *e == '1', [](bool on) { apply_setting(V_FRAMEGEN, on ? "1" : "0"); })
          .d(TR("Creates a frame between every two of the game's. Smoother to look at, with a little more input delay. While it is on, the game's own frames stop at 90.")).off(s_ui.upmode == 0); }
    cfl_take(R, 0, "fps");
    if (!R.empty() && R.back().id == "fps") R.back().d(TR("Holds the game at this rate. Unlimited lets it run free."));
    mrow_toggle(R, "vsync", "VSync", s_ui.present == 0, [](bool on) { s_ui.present = on ? 0 : 2; apply_setting(V_PRESENT, kPresent[s_ui.present]); })
        .d(TR("On: no tearing, fps up to your screen's refresh rate. Off: the most fps and the quickest answer to the controller, but the picture may tear."));
    mrow_head(R, "#fine", TR("FINE TUNING"));
    if (ps3_setting_applier(kVar[V_STREETS]))
        mrow_choice(R, "streets", TR("People and cars"), cfl_trs(kCstName, 6), cfl_streets(), [](int i) { apply_setting(V_STREETS, kCstVal[i]); qp_custom("streets"); })
            .d(TR("How many people and cars are on the streets. More of them: more work for the processor."));
    { static const char* const n[] = { "All of them", "Reduced" };
      mrow_choice(R, "shlod", TR("Far shadows"), cfl_trs(n, 2), s_ui.shadow_lod, [](int i) { s_ui.shadow_lod = i; apply_setting(V_SHADOW_LOD, i ? "20" : "1"); qp_custom("shlod"); })
          .d(TR("Reduced: the distant shadows of people and cars move 20 times a second instead of 30. Less work for the processor.")); }
    { std::vector<std::string> o = { TR("Off"), "100%", "77%", "67%", "59%", "50%" };
      mrow_choice(R, "size", TR("Drawing size"), o, s_ui.upmode, [](int i) { s_ui.upmode = i; apply_setting(V_UPSCALE_MODE, kUpMode[i]); qp_custom("upmode"); })
          .d(TR("Share of the window the game is drawn at. Eases the graphics card, not the processor.")); }
    cfl_take(R, 1, "drs,drsmin");
}
static void cfl_page_sound(Rows& R)
{
    cfl_take(R, 2, "vol,musicvol,voicevol,fxvol,speakers,subs");
    { static const char* const code[] = { "auto", "en", "pt-pt" };
      char cur[48]; lang_choice(V_LANG, cur, sizeof cur);
      int c = lang_unset(V_LANG, cur) ? 0 : !SDL_strncasecmp(cur, "en", 2) ? 1 : !SDL_strncasecmp(cur, "pt", 2) ? 2 : -1;
      MRow& r = mrow_choice(R, "lang", TR("Language"), { TR("Automatic"), "English", "Português" }, c, [](int i) { lang_set(V_LANG, code[i]); apply_setting(V_MENU_LANG, i == 1 ? "en" : i == 2 ? "pt" : "auto"); });
      if (c < 0) r.vtext = cur;
      r.d(TR("This menu changes at once; the game's texts and voices change at the next start. The disc has English and European Portuguese."))
       .wh(lang_changed(V_LANG) ? WH_PENDING : WH_RESTART); }
    cfl_take(R, 2, "voice,text");
    R.erase(std::remove_if(R.begin(), R.end(), [](const MRow& r) { return (r.id == "voice" || r.id == "text") && r.opts.size() < 2; }), R.end());   /* nothing to choose on this disc */
    for (MRow& r : R) if ((r.id == "voice" || r.id == "text") && !r.opts.empty()) r.opts[0] = s_cl == CL_PT ? "Igual ao idioma" : s_cl == CL_FR ? "Comme la langue" : "Same language";
}
static void cfl_page_trophies(Rows& R)
{
    char title[128] = "";
    const int n = ps3_trophy_ui_count(title, sizeof title);
    if (n <= 0) { mrow_info(R, "none", TR("No trophies yet")).d(TR("The trophy list shows once the game has started.")); return; }
    int got = 0, pts = 0, ptsg = 0;
    std::vector<ps3_trophy_info> v;
    for (int i = 0; i < n; i++) { ps3_trophy_info t; if (!ps3_trophy_ui_at(i, &t)) continue; v.push_back(t); pts += trophy_points(t.grade); if (t.unlocked) { got++; ptsg += trophy_points(t.grade); } }
    mrow_info(R, "progress", TR("Progress"), sfmt("%d / %d  \xC2\xB7  %d%%", got, (int)v.size(), pts ? ptsg * 100 / pts : 0));
    std::stable_sort(v.begin(), v.end(), [](const ps3_trophy_info& a, const ps3_trophy_info& b) { return a.unlocked != b.unlocked ? a.unlocked > b.unlocked : a.unlocked && a.unix_time > b.unix_time; });
    for (const auto& t : v) {
        const bool masked = t.hidden && !t.unlocked;
        const std::string id = sfmt("tro:%d", t.id);
        std::string when;
        if (t.unlocked) { when = TR("Unlocked");
            const time_t tt = (time_t)t.unix_time; struct tm* lt = tt ? localtime(&tt) : NULL; char b[32];
            if (lt && strftime(b, sizeof b, s_cl == CL_EN ? "%Y-%m-%d" : "%d/%m/%Y", lt)) when = b; }
        MRow& r = mrow_info(R, id.c_str(), masked ? TR("Secret trophy") : t.name, when);
        r.badge = masked ? '?' : t.grade; r.badge_lit = t.unlocked != 0;
        const char* g = t.grade == 'P' ? "Platinum" : t.grade == 'G' ? "Gold" : t.grade == 'S' ? "Silver" : "Bronze";
        r.d(masked ? TR("Earn it to see what it is.") : t.detail).st(sfmt("%s  \xC2\xB7  %s", TR(g), TR(t.unlocked ? "Unlocked" : "Locked")));
        if (!masked && id == s_fkey) r.pic = trophy_icon(t.id, NULL);
    }
}
static void cfl_rows(int t, Rows& R)
{
    switch (t) {
    case CT_PERF: cfl_page_perf(R); break;
    case CT_PICTURE:
        cfl_take(R, 1, "aa,sharpen,aniso,thin,dof,edge,up"); cfl_take(R, 0, "fov");
        for (MRow& r : R) if (r.id == "aa") r.d(TR("Smooths jagged edges. MSAA is not used while the game is enlarged or frame generation is on."));
                          else if (r.id == "thin") r.d(TR("Keeps wires, ropes and fences whole in the distance."));
                          else if (r.id == "sharpen") r.d(TR("Crisper picture after enlarging."));
        mrow_head(R, "#col", TR("COLOURS")); cfl_take(R, 5, "tsh,tmid,thi,clar"); break;
    case CT_LIGHT: cfl_take(R, 5, "shadowres,shdist,soft,ao,aoS"); cfl_take(R, 6, "fxres,glow,dofres"); cfl_take(R, 5, "ps3look,ps3reset"); break;
    case CT_SCREEN: cfl_take(R, 0, "full,present,aspect,hudedges,capture");
        { const char* e = getenv("PS3_SKIP_INTRO"); if (!e) e = "0";
          mrow_toggle(R, "skipintro", TR("Skip the opening logos"), e[0] == '1', [](bool on) { cfl_extra("PS3_SKIP_INTRO", on ? "1" : "0"); })
            .d(TR("On: the game opens without the companies' logo film. It counts from the next start.")).when = WH_NONE; }
        mrow_head(R, "#hud", TR("FPS COUNTER")); cfl_take(R, 4, "hud,corner,hudop,graph,cpu");
        mrow_head(R, "#sav", TR("YOUR SAVES")); cfl_take(R, 0, "mishist,ptimer"); break;
    case CT_CONTROLS: {
        static const char* const n[] = { "L3 + R3 or SELECT + START", "L3 + R3", "SELECT + START", "Keyboard only (F2)" };
        const int c = cellPad_overlay_combo();
        mrow_choice(R, "padmenu", TR("Open this menu with"), cfl_trs(n, 4), c == 3 ? 0 : c == 0 ? 3 : c, [](int i) { cfl_extra("PS3_OVERLAY_PAD", kPadMenu[i]); })
            .d(TR("Hold the two buttons on the controller for a moment. F2 on the keyboard always works.")); }
        cfl_take(R, 3, "input,icons,rumble,rumbleS,camspeed,mouse,sens,invy,aim,remap"); break;
    case CT_SOUND: cfl_page_sound(R); break;
    case CT_TROPHIES: cfl_page_trophies(R); break;
    default:
        mrow_info(R, "port", "infamousCFL", TR("inFAMOUS for PC")).d(TR("by Matheus Walysson"));
        mrow_info(R, "base", TR("Beta 2, based on the port by Sami Enazi"), "MIT");
        mrow_info(R, "engine", TR("Engine: ps3recomp, by Ned Heller"), "MIT");
        mrow_info(R, "dlss", TR("Uses NVIDIA DLSS"), "DLSS / DLAA");
        mrow_info(R, "fsr", TR("Uses AMD FidelityFX FSR"), "FSR 3.1");
        mrow_info(R, "lic", TR("Open source licences"), "MIT").d(TR("Built on open source code (MIT) by Sami Enazi, Erik Martins, Ned Heller, Noah Peterson and contributors. The full notices are in the LICENSE files."));
        mrow_action(R, "quit", TR("Quit game"), TR("Quit"), [] { s_quit_ask = 1; }).d(TR("Progress since the last autosave will be lost."));
        break;
    }
}

/* ---- drawing ------------------------------------------------------------------------ */
#define K_INK   rgba(0x0b, 0x0c, 0x0f)
#define K_SLAB  rgba(0x10, 0x11, 0x15, 0.90f)
#define K_LINE2 rgba(255, 255, 255, 0.10f)
/* the regular face with its own digits */
static ImFont* c_reg(void) { ImFont* f = vk_ov_theme_plain(); return f ? f : f_reg(); }
static void cfl_bolt(ImDrawList* dl, ImVec2 c, float s, ImU32 col)
{
    const ImVec2 a[3] = { ImVec2(c.x + s * 0.15f, c.y - s), ImVec2(c.x - s * 0.55f, c.y + s * 0.12f), ImVec2(c.x + s * 0.12f, c.y + s * 0.12f) };
    const ImVec2 b[3] = { ImVec2(c.x - s * 0.12f, c.y - s * 0.12f), ImVec2(c.x + s * 0.55f, c.y - s * 0.12f), ImVec2(c.x - s * 0.15f, c.y + s) };
    dl->AddTriangleFilled(a[0], a[1], a[2], col); dl->AddTriangleFilled(b[0], b[1], b[2], col);
}
/* a tab / a value plate: a parallelogram, the port's own shape */
static void cfl_plate(ImDrawList* dl, ImVec2 a, ImVec2 b, ImU32 col, float skew = 8.0f)
{
    const float k = S(skew);
    dl->AddQuadFilled(ImVec2(a.x + k, a.y), ImVec2(b.x, a.y), ImVec2(b.x - k, b.y), ImVec2(a.x, b.y), col);
}
static void cfl_wrap(ImDrawList* dl, ImFont* f, float px, float x, float& y, float w, ImU32 col, const std::string& s, float gap)
{
    if (s.empty()) return;
    dl->AddText(f, S(px), ImVec2(x, y), col, s.c_str(), NULL, w);
    y += f->CalcTextSizeA(S(px), FLT_MAX, w, s.c_str()).y + S(gap);
}
static void cfl_row(ImDrawList* dl, const MRow& r, ImVec2 a, ImVec2 b, bool focus, bool mouse)
{
    const bool d = r.disabled;
    const float cy = (a.y + b.y) * 0.5f;
    if (r.kind == RK_HEAD) {
        txt(dl, f_bold(), 13, ImVec2(a.x + S(14), b.y - S(22)), acc(), r.label.c_str());
        dl->AddLine(ImVec2(a.x + S(24) + tw(f_bold(), 13, r.label.c_str()), b.y - S(12)), ImVec2(b.x - S(8), b.y - S(12)), K_LINE2, S(1));
        return;
    }
    if (focus) { rect(dl, a, b, rgba(255, 255, 255, 0.09f), 3); dl->AddRectFilled(a, ImVec2(a.x + S(4), b.y), acc()); }
    const bool click = mouse && !d && ImGui::IsMouseClicked(0);
    float lx = a.x + S(18);
    if (r.badge) { trophy_badge(dl, ImVec2(lx + S(12), cy), S(12), r.badge, r.badge_lit, 1.0f); lx += S(34); }
    const float vw = S(r.kind == RK_INFO ? 170 : 250), vx1 = b.x - S(10), vx0 = vx1 - vw;
    txt_fit(dl, focus ? f_semi() : c_reg(), 18, ImVec2(lx, cy - S(12)), dim(focus ? IM_COL32_WHITE : r.badge && !r.badge_lit ? C_MUTED2 : C_LABEL, d), r.label.c_str(), vx0 - lx - S(8));
    const ImVec2 pa(vx0, cy - S(15)), pb(vx1, cy + S(15));
    const ImU32 plate = rgba(255, 255, 255, focus ? 0.13f : 0.06f), val = dim(focus ? acc() : C_TEXT, d);
    auto arrows = [&](void) {
        const bool hl = mouse && hov(pa, ImVec2(pa.x + S(34), pb.y)), hr = mouse && hov(ImVec2(pb.x - S(34), pa.y), pb);
        const ImU32 c = dim(focus ? IM_COL32_WHITE : C_MUTED, d);
        const float h = S(5);
        dl->AddTriangleFilled(ImVec2(pa.x + S(24), cy - h), ImVec2(pa.x + S(24), cy + h), ImVec2(pa.x + S(16), cy), hl ? acc() : c);
        dl->AddTriangleFilled(ImVec2(pb.x - S(24), cy + h), ImVec2(pb.x - S(24), cy - h), ImVec2(pb.x - S(16), cy), hr ? acc() : c);
        return hl ? -1 : hr ? 1 : 0;
    };
    switch (r.kind) {
    case RK_CHOICE: {
        cfl_plate(dl, pa, pb, plate);
        const std::string t = r.cur >= 0 && r.cur < (int)r.opts.size() ? r.opts[(size_t)r.cur] : r.vtext;
        const int n = (int)r.opts.size();
        txt_fit(dl, f_semi(), 16, ImVec2(vx0 + S(36), cy - S(12)), val, t.c_str(), vw - S(72), 0.5f);
        if (n > 1) { const float w = (vw - S(76)) / n;   /* the place in the list, along the plate's foot */
            for (int i = 0; i < n; i++) dl->AddRectFilled(ImVec2(vx0 + S(38) + w * i + S(1), pb.y - S(4)), ImVec2(vx0 + S(38) + w * (i + 1) - S(1), pb.y - S(2)), i == r.cur ? dim(acc(), d) : rgba(255, 255, 255, 0.14f)); }
        const int k = arrows();
        if (click && hov(pa, pb)) row_step(r, k ? k : 1);
        break; }
    case RK_TOGGLE: {
        cfl_plate(dl, pa, pb, plate);
        const float mid = (vx0 + vx1) * 0.5f;
        cfl_plate(dl, r.on ? ImVec2(mid - S(4), pa.y) : pa, r.on ? pb : ImVec2(mid + S(4), pb.y), dim(r.on ? acc() : rgba(0x5a, 0x5e, 0x68), d));
        txt_fit(dl, f_semi(), 15, ImVec2(vx0 + S(8), cy - S(11)), dim(r.on ? C_MUTED : IM_COL32_WHITE, d), TR("Off"), mid - vx0 - S(14), 0.5f);
        txt_fit(dl, f_semi(), 15, ImVec2(mid + S(6), cy - S(11)), dim(r.on ? K_INK : C_MUTED, d), TR("On"), vx1 - mid - S(14), 0.5f);
        if (click && hov(pa, pb)) row_step(r, 0);
        break; }
    case RK_SLIDER: {
        const ImVec2 ta(vx0 + S(6), cy - S(5)), tb(vx1 - S(62), cy + S(5));
        cfl_plate(dl, ta, tb, rgba(255, 255, 255, 0.13f), 4);
        const float f = r.mx > r.mn ? (r.v - r.mn) / (r.mx - r.mn) : 0.0f, z = r.bipolar ? -r.mn / (r.mx - r.mn) : 0.0f, w = tb.x - ta.x;
        const float x0 = ta.x + w * (f < z ? f : z), x1 = ta.x + w * (f < z ? z : f);
        if (x1 - x0 > S(5)) cfl_plate(dl, ImVec2(x0, ta.y), ImVec2(x1, tb.y), dim(acc(), d), 4);
        const float kx = ta.x + w * f;
        dl->AddRectFilled(ImVec2(kx - S(3), cy - S(10)), ImVec2(kx + S(3), cy + S(10)), dim(IM_COL32_WHITE, d));
        txt_fit(dl, f_semi(), 15, ImVec2(vx1 - S(58), cy - S(11)), val, r.vtext.c_str(), S(56), 1.0f);
        if (click && hov(ImVec2(ta.x - S(8), pa.y), ImVec2(tb.x + S(8), pb.y))) s_drag_id = r.id;
        if (s_drag_id == r.id && !d) {
            if (!ImGui::IsMouseDown(0)) s_drag_id.clear();
            else slider_to(r, r.mn + (r.mx - r.mn) * ((ImGui::GetIO().MousePos.x - ta.x) / w));
        }
        break; }
    case RK_ACTION:
        cfl_plate(dl, pa, pb, focus && !d ? acc() : plate);
        txt_fit(dl, f_semi(), 15, ImVec2(vx0 + S(10), cy - S(11)), dim(focus && !d ? K_INK : C_TEXT, d), r.button.c_str(), vw - S(20), 0.5f);
        if (click && hov(pa, pb)) row_step(r, 0);
        break;
    default: txt_fit(dl, f_semi(), 15, ImVec2(vx0, cy - S(11)), focus ? acc() : C_MUTED2, r.vtext.c_str(), vw, 1.0f); break;
    }
}
/* what the game is doing now */
static void cfl_live(ImDrawList* dl, float x, float y, float w)
{
    txt(dl, f_bold(), 13, ImVec2(x, y), acc(), TR("RIGHT NOW"));
    y += S(20);
    const double g = vk_fg_shown_fps();
    const std::string f = g > 0.0 ? sfmt("%.0f", g) : s_stats.valid ? sfmt("%.0f", s_stats.fps) : std::string("--");
    txt(dl, f_bold(), 40, ImVec2(x, y), IM_COL32_WHITE, f.c_str());
    const float fx = x + tw(f_bold(), 40, f.c_str()) + S(10);
    txt(dl, f_semi(), 15, ImVec2(fx, y + S(8)), C_LABEL, g > 0.0 ? "fps" : TR("real fps"));
    if (g > 0.0) txt_fit(dl, c_reg(), 13, ImVec2(fx, y + S(27)), acc(), TR("shown with frame generation"), x + w - fx);
    y += S(56);
    CpuSample cs; { std::lock_guard<std::mutex> l(s_cpu_lock); cs = s_cpu; }
    const float top = std::min(100.0f, cs.top_pct > cs.rsx_pct ? cs.top_pct : cs.rsx_pct);
    if (cs.valid) {
        txt(dl, c_reg(), 14, ImVec2(x, y), C_MUTED2, TR("Busiest thread"));
        txt_fit(dl, f_semi(), 14, ImVec2(x + w * 0.5f, y), top >= 85 ? C_AMBER : C_TEXT, sfmt("%.0f%%", top).c_str(), w * 0.5f, 1.0f);
        y += S(20);
        rect(dl, ImVec2(x, y), ImVec2(x + w, y + S(4)), rgba(255, 255, 255, 0.12f), 0);
        rect(dl, ImVec2(x, y), ImVec2(x + w * (top > 100 ? 1.0f : top / 100.0f), y + S(4)), top >= 85 ? C_AMBER : acc(), 0);
        y += S(12);
    }
    { static unsigned use, bud, card; static double at = -1; const double t = now_s();
      if (at < 0 || t - at > 0.5) { at = t; rsx_vk_vram_now(&use, &bud, &card); }
      if (card) { txt(dl, c_reg(), 14, ImVec2(x, y), C_MUTED2, TR("Video memory"));
                  txt_fit(dl, f_semi(), 14, ImVec2(x + w * 0.5f, y), C_TEXT, sfmt("%.1f / %.1f GB", use / 1024.0, card / 1024.0).c_str(), w * 0.5f, 1.0f); y += S(20); } }
    { const float rs = vk_postfx_render_scale();
      txt(dl, c_reg(), 14, ImVec2(x, y), C_MUTED2, TR("Game drawn at"));
      txt_fit(dl, f_semi(), 14, ImVec2(x + w * 0.5f, y), C_TEXT, sfmt("%u x %u", (unsigned)(1280.0f * rs * vk_postfx_aspect_k() + 0.5f), (unsigned)(720.0f * rs + 0.5f)).c_str(), w * 0.5f, 1.0f);
      y += S(26); }
    if (cs.valid) cfl_wrap(dl, c_reg(), 13, x, y, w, C_DESC, TR(top >= 85 ? "Your processor is the limit. A lighter preset draws fewer objects and shadows, and that is what adds fps."
                                                                          : "The processor has room to spare now."), 0);
}

static void cfl_draw(double now)
{
    VkOvNames names;   /* what cfl_text.inc has translated is not missing in menu.txt */
    ImGuiIO& io = ImGui::GetIO();
    const float W = io.DisplaySize.x, H = io.DisplaySize.y;
    if (s_qp_want >= 0) { const int l = s_qp_want; s_qp_want = -1; op([l] { quality_preset_set(l); }); }
    s_colfocus = false;   /* Circle closes (menu_escape): no group column here */
    if (s_ct_want >= 0) {
        if (s_ct_want != s_ct || s_sub) { remap_cancel(); s_ct_key[s_ct] = s_sub ? "" : s_fkey; s_sub = SUB_NONE; s_ct = s_ct_want; s_fkey = s_ct_key[s_ct]; s_fi = 0; s_scroll_focus = true; }
        s_ct_want = -1;
    }
    if (s_sub_want >= 0) { menu_sub(s_sub_want == SUB_REMAP ? SUB_REMAP : SUB_NONE); if (s_sub) s_ct = CT_CONTROLS; s_sub_want = -1; }
    const bool remap = s_sub == SUB_REMAP, modal = menu_modal(), nav = !modal;
    const bool moved = io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f;
    static Rows R; R.clear();
    if (!remap) cfl_rows(s_ct, R);
    const int n = (int)R.size();
    if (!s_focus_req.empty()) { s_fkey = s_focus_req; s_focus_req.clear(); s_scroll_focus = true; }
    if (!remap) {
        for (int i = 0; i < n; i++) if (R[(size_t)i].id == s_fkey) { s_fi = i; break; }
        if (s_fi >= n) s_fi = n - 1;
        if (s_fi < 0) s_fi = 0;
        while (s_fi < n && !focusable(R[(size_t)s_fi])) s_fi++;
    }
    if (nav) {
        if (kp(ImGuiKey_Q, false) || (kp(ImGuiKey_Tab, false) && io.KeyShift) || nav_scripted("l1")) cfl_tab_step(-1);
        else if (kp(ImGuiKey_E, false) || (kp(ImGuiKey_Tab, false) && !io.KeyShift) || nav_scripted("r1")) cfl_tab_step(1);
        if (nav_scripted("back")) menu_escape();
        if (kp(ImGuiKey_GamepadFaceUp, false)) s_quit_ask = 1;
        if (!remap && n) {
            if (const int dy = nav_dy()) { for (int g = 0; g < n; g++) { s_fi = (s_fi + dy + n) % n; if (focusable(R[(size_t)s_fi])) break; } s_scroll_focus = true; }
            const MRow& r = R[(size_t)s_fi];
            if (const int dx = nav_dx()) row_step(r, dx);
            if (nav_ok()) row_step(r, 0);
        }
    }
    if (!remap && s_fi < n) s_fkey = R[(size_t)s_fi].id;

    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::Begin("##cfl", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(2);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const bool mouse = !modal && ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows);
    const float LW = W < S(1280) ? W : S(1280), x0 = (W - LW) * 0.5f + S(40), x1 = (W + LW) * 0.5f - S(40);

    /* L2 / V held: the game alone, with the focused setting along the bottom (it still changes) */
    if (!remap && !modal && s_fi < n && (ImGui::IsKeyDown(ImGuiKey_GamepadL2) || ImGui::IsKeyDown(ImGuiKey_V) || nav_scripted("peek"))) {
        const ImVec2 a(W * 0.5f - S(330), H - S(76)), b(W * 0.5f + S(330), H - S(30));
        rect(dl, a, b, K_SLAB, 4);
        cfl_row(dl, R[(size_t)s_fi], a, b, true, false);
        s_card_top = a.y - S(4);
        ImGui::End();
        std::vector<std::function<void()>> ops; ops.swap(s_ops);
        for (auto& f : ops) f();
        return;
    }
    dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), rgba(0, 0, 0, 0.28f));
    /* the top bar */
    dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, S(84)), rgba(0x0b, 0x0c, 0x0f, 0.95f));
    dl->AddRectFilled(ImVec2(0, S(84)), ImVec2(W, S(86)), acc());
    cfl_bolt(dl, ImVec2(x0 + S(8), S(22)), S(13), acc());
    { VkOvNames brand(true);   /* a name: not looked up */
    txt(dl, c_reg(), 21, ImVec2(x0 + S(24), S(8)), C_TEXT, "infamous");
    txt(dl, f_bold(), 21, ImVec2(x0 + S(24) + tw(c_reg(), 21, "infamous"), S(8)), acc(), "CFL"); }
    { float need = 0; for (const auto& t : kCflTab) need += tw(f_semi(), 16, TR(t.name)) + S(34);
      const float k = need > x1 - x0 ? (x1 - x0) / need : 1.0f, px = 16.0f * k;
      float x = x0;
      for (int i = 0; i < CT_N; i++) {
          const char* t = TR(kCflTab[i].name);
          const float w = tw(f_semi(), px, t) + S(34) * k;
          const ImVec2 a(x, S(48)), b(x + w, S(84));
          const bool on = i == s_ct, h = mouse && hov(a, b);
          if (on) cfl_plate(dl, a, b, acc(), 10); else if (h) cfl_plate(dl, a, b, rgba(255, 255, 255, 0.10f), 10);
          txt(dl, f_semi(), px, ImVec2(x + S(17) * k, S(66) - S(px) * 0.66f), on ? K_INK : h ? C_TEXT : C_MUTED2, t);
          if (h && ImGui::IsMouseClicked(0)) s_ct_want = i;
          x += w;
      } }

    const float y0 = S(106), y1 = H - S(70), split = remap ? x1 - S(300) : x0 + S(740);
    rect(dl, ImVec2(x0, y0), ImVec2(split - S(12), y1), K_SLAB, 4);
    rect(dl, ImVec2(split, y0), ImVec2(x1, y1), K_SLAB, 4);
    Card cd;
    if (remap) remap_page(dl, ImVec2(x0 + S(10), y0 + S(10)), split - S(12) - x0 - S(20), y1 - y0 - S(20), now, nav, mouse, cd);
    else {
        const float rx = x0 + S(8), rw = split - S(12) - x0 - S(16), ry = y0 + S(8), rhh = y1 - y0 - S(16);
        ImGui::SetCursorScreenPos(ImVec2(rx, ry));
        ImGui::BeginChild("##cflrows", ImVec2(rw, rhh), ImGuiChildFlags_None, ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);
        ImDrawList* rl = ImGui::GetWindowDrawList();
        const ImVec2 base = ImGui::GetCursorScreenPos();
        const float sy = ImGui::GetScrollY();
        const bool rm = mouse && ImGui::IsWindowHovered();
        float off = 0;
        for (int i = 0; i < n; i++) {
            const MRow& r = R[(size_t)i];
            const float h = S(r.kind == RK_HEAD ? 36 : s_ct == CT_TROPHIES ? 38 : 46);
            const ImVec2 a(base.x, base.y + off), b(base.x + rw, a.y + h);
            if (i == s_fi && s_scroll_focus) { if (off < sy) ImGui::SetScrollY(i <= 1 ? 0 : off); else if (off + h > sy + rhh) ImGui::SetScrollY(off + h - rhh); s_scroll_focus = false; }
            if (b.y > ry - S(60) && a.y < ry + rhh + S(60)) {
                const bool hv = rm && hov(a, b);
                if (hv && moved && focusable(r)) { s_fi = i; s_fkey = r.id; }
                cfl_row(rl, r, a, b, i == s_fi, hv);
            }
            off += h + S(2);
        }
        ImGui::Dummy(ImVec2(rw, off > 0 ? off : 1.0f));
        const float ms = ImGui::GetScrollMaxY();
        ImGui::EndChild();
        if (ms > 0.5f) { const float th = rhh * rhh / (rhh + ms), ty = ry + (rhh - th) * (sy / ms); dl->AddRectFilled(ImVec2(split - S(16), ty), ImVec2(split - S(13), ty + th), acc(0.7f)); }
        if (s_fi >= 0 && s_fi < n) { const MRow& r = R[(size_t)s_fi]; cd.title = r.label; cd.desc = r.desc; cd.status = r.status; cd.warn = r.status_warn; cd.pic = r.pic;
                                     cd.when = r.kind == RK_INFO || r.kind == RK_ACTION ? WH_NONE : r.when; }
    }
    /* the right side: what it does, and right now */
    { const float px = split + S(20), pw = x1 - split - S(40);
      float y = y0 + S(18);
      if (cd.pic) { const float s = S(96) / (float)cd.pic->Height; dl->AddImage(cd.pic->GetTexRef(), ImVec2(px, y), ImVec2(px + cd.pic->Width * s, y + S(96))); y += S(106); }
      cfl_wrap(dl, f_bold(), 21, px, y, pw, C_TEXT, cd.title, 8);
      cfl_wrap(dl, c_reg(), 16, px, y, pw, C_DESC, cd.desc, 8);
      cfl_wrap(dl, c_reg(), 14, px, y, pw, cd.warn ? C_AMBER : C_MUTED2, cd.status, 6);
      cfl_wrap(dl, c_reg(), 14, px, y, pw, cd.warn ? C_AMBER : C_MUTED2, cd.note, 6);
      if (cd.when != WH_NONE) cfl_wrap(dl, f_semi(), 14, px, y, pw, cd.when == WH_INSTANT ? acc() : C_AMBER,
                                       TR(cd.when == WH_INSTANT ? "Applies at once" : cd.when == WH_PENDING ? "Restart to apply" : "At the next start"), 0);
      if (s_ct != CT_TROPHIES) { const float ly = y1 - S(230); dl->AddLine(ImVec2(px, ly), ImVec2(px + pw, ly), K_LINE2, S(1)); cfl_live(dl, px, ly + S(14), pw); } }

    /* the bottom bar */
    dl->AddRectFilled(ImVec2(0, H - S(52)), ImVec2(W, H), rgba(0x0b, 0x0c, 0x0f, 0.95f));
    { float x = x0; const float cy = H - S(26);
      auto key = [&](const char* k, const char* t) {
          const float w = tw(f_semi(), 13, k) + S(16);
          cfl_plate(dl, ImVec2(x, cy - S(11)), ImVec2(x + w, cy + S(11)), rgba(255, 255, 255, 0.15f), 4);
          txt(dl, f_semi(), 13, ImVec2(x + S(8), cy - S(9)), C_TEXT, k); x += w + S(7);
          txt(dl, c_reg(), 14, ImVec2(x, cy - S(10)), C_MUTED2, t); x += tw(c_reg(), 14, t) + S(20); };
      key("L1 / R1", TR("Tabs")); key(TR("Cross"), TR("Change")); key(TR("Circle"), TR(remap ? "Back" : "Back to the game")); key("L2 / V", TR("Hold to see the game"));
      const char* q = TR("Quit game");
      const float qw = tw(f_semi(), 14, q) + S(36);
      const ImVec2 qa(x1 - qw, cy - S(14)), qb(x1, cy + S(14));
      const bool hq = mouse && hov(qa, qb);
      cfl_plate(dl, qa, qb, hq ? acc() : rgba(255, 255, 255, 0.10f));
      txt(dl, f_semi(), 14, ImVec2(qa.x + S(18), cy - S(10)), hq ? K_INK : C_LABEL, q);
      if (hq && ImGui::IsMouseClicked(0)) s_quit_ask = 1; }
    s_card_top = H - S(56);   /* the notices sit above the bottom bar */
    vk_postfx_set_compare(0.0f);
    quit_confirm();
    restart_confirm();
    ImGui::End();
    std::vector<std::function<void()>> ops; ops.swap(s_ops);
    for (auto& f : ops) f();
}
