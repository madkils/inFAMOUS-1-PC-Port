/* inf1_menu.h -- the F2 menu in inFAMOUS (vk_overlay_title.h): what of it does nothing in this game, and why. Delete a line when
 * the game has got what its row sets. */
static const MenuOff kMenuOff[] = {
    /* Display */
    { 0, "fpv",      "first person is written on inFAMOUS 2's hero and camera" }, { 0, "fpfov", "" }, { 0, "fpmove", "" }, { 0, "fpspeed", "" },
    { 0, "hudscale", "finds the HUD by a program only inFAMOUS 2 has" },
    { 0, "qsnow",    "quick saves are made by inFAMOUS 2's save code" }, { 0, "qlnow", "" }, { 0, "qsave", "" },
    /* Quality, World */
    { 1, "hdtex",    "the pack is made of inFAMOUS 2's textures" },
    { 1, "bench",    "a tour of inFAMOUS 2's city" },
    { 1, "detail",   "sets inFAMOUS 2's distances" }, { 1, "crowd", "" }, { 1, "trim", "" },
    { 1, "dof",      "a pass of inFAMOUS 2's; its program is not in this game" }, { 1, "edge", "" }, { 6, "dofres", "" },
    /* Lighting: this game's lights are the SPUs' */
    { 5, "shdist",   "inFAMOUS 2's shadow maps" },
    { 5, "ao",       "belongs to the lights on the graphics card" }, { 5, "aoS", "" }, { 5, "dither", "" },
    /* Audio and language: one folder a language in inFAMOUS 2; here the game takes both from PS3_LANG */
    { 2, "voice",    "the disc has one dub" }, { 2, "text", "" },
    /* Controls */
    { 3, "trigger",  "follows what inFAMOUS 2's hero does" },
    { 3, "mapspd",   "inFAMOUS 2's map script; nothing here takes PS3_MAP_*, and the mouse is a right stick on the map: the game's zoom" }, { 3, "mapkey", "" }, { 3, "mapalt", "" }, { 3, "mapmouse", "" },
    /* whole pages */
    { 7, "*",        "mods change inFAMOUS 2's files" },
    { 11, "discord", "there is no Discord application for this game" },
    { 11, "#sup",    "no list comes with the port" }, { 11, "#nolist", "" },
    /* the debug tool */
    { 12, "world",   "shows inFAMOUS 2's world clock" },
    { 12, "time",    "stops inFAMOUS 2's clock" },
    { 0, NULL, NULL }
};

/* Every disc carries more, but the program has a list for each edition, by the title ID (a table in its data), and shows the first of it
 * for any other language. An edition that it does not name, a copy from the PlayStation Store too, gets the American list. Europe's is the
 * one of the update 01.02. */
static const MenuLang kMenuText[] = { { "english", "English" }, { "french", "French" }, { "spanish", "Spanish" }, { NULL, NULL } };
static const MenuLang kTextEurope1[] = { { "british", "English" }, { "french", "French" }, { "italian", "Italian" }, { "german", "German" },
                                         { "spanish", "Spanish" }, { "dutch", "Dutch" }, { NULL, NULL } };
static const MenuLang kTextEurope2[] = { { "polish", "Polish" }, { NULL, NULL } };
static const MenuLang kTextEurope3[] = { { "british", "English" }, { "portuguese", "Portuguese" }, { "russian", "Russian" }, { NULL, NULL } };
static const MenuLang kTextAsia[] = { { "english", "English" }, { "korean", "Korean" }, { "chinese_s", "Chinese" }, { NULL, NULL } };
static const MenuEdition kMenuEditions[] = {
    { "BCES00220", kTextEurope1 }, { "BCES00591", kTextEurope2 }, { "BCES00609", kTextEurope3 }, { "BCAS20074", kTextAsia }, { NULL, NULL }
};
/* The American disc has this one (dialog/archive/english.psarc). Other discs' are not known; the row "voice" is off. */
static const MenuLang kMenuVoice[] = { { "english", "English" }, { NULL, NULL } };

static const MenuTitle kMenuTitle = {
    kMenuOff, NULL, kMenuText, kMenuEditions, kMenuVoice,
    "Automatic: Portuguese or Chinese when the game or the PC is, else English.",
    "https://github.com/madkils/inFAMOUS-1-PC-Port",
    "Play inFAMOUS",
    "Sets resolution, anti-aliasing, texture filtering, shadows and effects together. Change one of them: Custom.",
    { "Low: 720p, FXAA, 4x filtering, the PS3's shadows and effects, a quarter fewer people and cars. For 4-core PCs and GTX 1050-class cards.",
      "Medium: 1080p, SMAA, 8x filtering, High shadows, High effects.",
      "High: 1080p, SMAA, 16x filtering, High shadows, Full effects.",
      "Ultra: 1440p, SMAA + MSAA 2x, 16x filtering, Ultra shadows, Full effects. For strong PCs.",
      "Custom: your own mix. Pick a level to set them all.",
      "Auto: what fits this PC, from its graphics card, processor and screen. A setting you change stays yours." },
};
