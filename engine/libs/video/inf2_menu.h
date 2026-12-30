/* inf2_menu.h -- the F2 menu in inFAMOUS 2 (vk_overlay_title.h): all of it. */
static const MenuOff kMenuOff[] = { { 0, NULL, NULL } };
static const MenuTitle kMenuTitle = {
    kMenuOff, NULL, NULL, NULL, NULL,
    "Automatic: Arabic when the game's text is Arabic, Chinese when the PC is, else English.",
    "https://github.com/SamiEnazi/infamous2-port",
    "Play inFAMOUS 2",
    "Sets resolution, anti-aliasing, texture filtering, detail, crowd, shadows, AO and effects together. Change one of them: Custom.",
    { "Low: 720p, FXAA, 4x filtering, 70% detail, 50% crowd, reduced far shadows, the PS3's shadows, AO and effects. For 4-core PCs and GTX 1050-class cards.",
      "Medium: 1080p, SMAA, 8x filtering, 100% detail, 75% crowd, High shadows, Full AO, High effects.",
      "High: 1080p, SMAA, 16x filtering, 100% detail and crowd, High shadows, Full high AO, Full effects (the port's defaults).",
      "Ultra: 1440p, SMAA + MSAA 2x, 16x filtering, 150% detail, Ultra shadows, Full high AO, Full effects. For strong PCs.",
      "Custom: your own mix. Pick a level to set them all.",
      "Auto: the level for this PC, from its graphics memory, graphics type, processor cores and screen. A setting you change stays yours." },
};
