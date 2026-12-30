# inFAMOUS.exe, the window for Windows

The program at the top of the Windows zip. The first time it asks for the player's copy of the game and builds the port from it; after that it
starts the game, changes a few settings, gets updates and makes a report.

It is only a window. The work is done by the scripts that also work without it, and it shows what they say:

| It starts | for |
|---|---|
| `tools\check_game.ps1` | a quick look at the chosen copy: which one is it, what is missing |
| `tools\recomplauncher.ps1 --prepare --own-folders` | INSTALL (Setup without questions) |
| `tools\start_game.ps1` | PLAY |
| `tools\update_port.ps1` | UPDATE, also `inFAMOUS.exe --update` |
| `tools\report.ps1` | REPORT A PROBLEM |
| `tools\shortcut.ps1`, `tools\steam_shortcut.py` | a shortcut, the entry in Steam: only when the button is pressed |

What can be ticked, the settings and the meaning of the exit codes come from `recomplauncher.json`. The program itself downloads nothing, packs
nothing and changes nothing in Windows; it writes the same `settings.ini` as the game's F2 menu. It is not signed.

## Building it

    python -I tools/installer/build.py             work/installer: inFAMOUS.exe, SDL3.dll, its license, built-from.txt
    python -I tools/installer/build.py --test      work/installer-test: the same with a test's options (main.cpp, "for tests")
    powershell -NoProfile -ExecutionPolicy Bypass -File tools\tests\test_window.ps1

It needs the compiler and the SDL3 that the port's own build has. `tools/make_release_zip.py` puts the first one into the Windows zip and refuses
one that was made from other files than those that go out: build it again after every change in this folder and for every new version.

## The files

`main.cpp` the pages and what the buttons do; `script.cpp` starts a script and reads its lines; `settings.cpp` settings.ini; `comic.cpp` boxes, text
and the burst; `picture.cpp` the picture on the left, drawn in code; `render_sdl.cpp` Dear ImGui's draw lists through SDL's renderer; `fonts.cpp` the
fonts in the program; `json.h` a small reader. `build.py` draws the icon.

In the program: Dear ImGui (MIT, `engine/third_party/imgui/LICENSE.txt`), the fonts Anton and Comic Neue (SIL Open Font License,
`assets/fonts/*/OFL.txt`). Beside it: SDL3 (zlib license, `SDL3-LICENSE.txt` in this folder of the zip).
