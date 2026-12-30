# Fonts

Open fonts the port carries, so the F2 menu (and the Windows installer) looks the same on every Windows edition, under Wine/Proton and on Linux. Each
folder holds the font files and their license (`OFL.txt`, SIL Open Font License 1.1). They are not the game's.

| Folder | Font | Version | Used by | Source |
|---|---|---|---|---|
| `NotoSans/` | Noto Sans Regular, SemiBold, Bold (unhinted, unmodified) | 2.015 | F2 menu (Latin, Latin Extended, Greek, Cyrillic) | [notofonts.github.io `fonts/NotoSans/unhinted/ttf`](https://github.com/notofonts/notofonts.github.io/tree/main/fonts/NotoSans/unhinted/ttf) (project: [notofonts/latin-greek-cyrillic](https://github.com/notofonts/latin-greek-cyrillic)) |
| `NotoSansArabic/` | Noto Sans Arabic Regular, SemiBold, Bold ("Noto Sans Arabic Menu") | 2.004, **modified** | F2 menu in Arabic | the variable [Noto Sans Arabic](https://github.com/notofonts/arabic), made static, cut down to the letters a menu needs and given Noto Sans's line height (`tools/make_arabic_font.py` of the inFAMOUS 2 port) |
| `Anton/` | Anton Regular (unmodified) | 2.116 | `inFAMOUS.exe`: headings, buttons (`tools/installer`) | [google/fonts `ofl/anton`](https://github.com/google/fonts/tree/main/ofl/anton) |
| `ComicNeue/` | Comic Neue Regular, Bold (unmodified) | 2.003 | `inFAMOUS.exe`: texts | [google/fonts `ofl/comicneue`](https://github.com/google/fonts/tree/main/ofl/comicneue) |

The game looks for `assets/fonts/NotoSans` (and `NotoSansArabic` when the menu is in Arabic) beside its program or up to four
folders above it (`PS3_FONTS_DIR` overrides); without it, it uses the PC's own fonts.
Chinese letters come from the PC's own fonts (`engine/libs/video/vk_overlay_cn.h` lists them): none is here.
