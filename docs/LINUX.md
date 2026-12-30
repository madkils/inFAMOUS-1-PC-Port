# Linux

The port builds and runs on Linux itself, without Wine or Proton. *Install inFAMOUS* (windows) or `./setup.sh` (a terminal) builds the game on your PC from
your own copy, then starts it.

## Install

**You need:** a 64-bit Linux from 2022 or later (glibc 2.35: Ubuntu 22.04, Debian 12, Fedora 36, SteamOS 3.5 and newer), a processor with SSE4.2, a
graphics driver with Vulkan (Mesa or NVIDIA's), about 13 GB of space, and your own copy of inFAMOUS: a disc of any region as a folder with
`PS3_GAME` in it or as an `.iso`, or the PlayStation Store version with its license ([which copies we have tried](../README.md#which-copies-work)). Nothing is installed on the system and no root password is asked for: all tools go into the port's folder.

1. Unpack `inFAMOUS-port-v…-Linux-x64.zip` into a folder of its own, on a drive that can hold programs (not one formatted for Windows).
2. Double-click *Install inFAMOUS* in that folder. On a Steam Deck switch to Desktop Mode first. When nothing happens (some file managers start no programs), or you prefer a
   terminal: `./setup.sh` there, or `bash tools/install_gui.sh` for the windows.
3. It looks for your game (also in RPCS3's folders) and asks for it. In a terminal it can be named, too: `./setup.sh --game <folder, .iso or .pkg>`.
4. Wait while it builds. A step that was finished is not done again: after a break, it goes on from there.
5. Play. Later: *Play inFAMOUS*, `./setup.sh`, `tools/play.sh`, or "inFAMOUS (PC port)" in the desktop's menu.

A newer version: *Install inFAMOUS*, F2 → Updates and About, or `./setup.sh --update`. What it does stands in the [README](../README.md#a-newer-version).

| Option | What it does |
|---|---|
| `--setup` | only setup, do not start the game. The options below can follow it |
| `--play` | only start the game |
| `--update` | get the newest version and build the game with it |
| `--report` | put the logs into one zip for a report, without the names and folders of your PC |
| `--check` | only look at this PC and the game: which one it is, the space that is needed and free. (It downloads Python first when that is not there, 35 MB) |
| `--link-game` | leave a game in a folder where it is instead of copying it (saves 6 GB) |
| `--disc-key <file>` | the key of an encrypted `.iso` (`.dkey` or `.ird`) or the license of a store copy (`.rap`), when it does not lie beside it |
| `--jobs <n>` | how many files are compiled at once (fewer: cooler and less memory) |
| `--no-menu`, `--no-shaders`, `--yes` | no entry in the menu, do not prepare the shaders, ask nothing |

**Your files:** settings in `~/.config/infamous-port`, saves, their copies and the log in `~/.local/share/infamous-port`, shaders in
`~/.cache/infamous-port` (the folders of `XDG_CONFIG_HOME`, `XDG_DATA_HOME`, `XDG_CACHE_HOME` when they are set). Deleting the port's folder leaves them. Installed by
RecompLauncher, all of it is in `recompdata` in the port's folder.

**Steam and the Steam Deck's Game Mode:** *Install inFAMOUS* → *Add to Steam* does it, and closes Steam for a moment after asking. By hand, or when Steam came from Flatpak or Snap: in Steam, "Add a
Non-Steam Game", "Browse", choose `tools/play.sh`. No compatibility tool is needed.

**When it does not work:** the last lines on the screen say why; setup's log is `work/logs/setup.log`, the game's `~/.local/share/infamous-port/logs/game.log`.
`./setup.sh --report` puts both into one file for a report on GitHub.

| What you see | What helps |
|---|---|
| No window, or a black one, on Wayland | it starts again through X11 by itself; `SDL_VIDEODRIVER=x11 tools/play.sh` does so at once |
| Very slow, the log names `llvmpipe` | the graphics driver has no Vulkan: install Mesa's Vulkan driver (`mesa-vulkan-drivers`, `vulkan-radeon`, `vulkan-intel`) or NVIDIA's |
| "Permission denied" for `./setup.sh` | the drive does not allow programs, or the zip was unpacked by a tool that forgets it: `bash setup.sh` |

## Building by hand

`./setup.sh --setup` is `tools/setup_linux.py`; these are its parts for whoever works on the port:

| Step | Command | It worked when |
|---|---|---|
| Tools | `python3 tools/fetch_linux.py`: CMake, Ninja, LLVM 22, SDL3, the C and C++ headers of Ubuntu 22.04, Vulkan's headers, glslang, each by its SHA-256 | `python3 tools/fetch_linux.py --list` prints nothing after "missing:" |
| Libraries | `python3 tools/build_deps.py` | `deps/glslang-install-linux/lib/cmake/glslang` is there |
| Build | `python3 tools/rebuild.py` | `work/port/build` has `InfamousRecomp`, `libInfamousGame.so`; the last line says `done` |
| Test | `python3 tools/run_linux.py first --seconds 60`; from a save: `--save <folder> --play` | pictures in `work/runs/first`, no line that names a fault |

Tools that lie somewhere else are named with `PORT_LLVM`, `PORT_CMAKE`, `PORT_NINJA`, `PORT_SDL3_DIR` (the folder of its CMake file), `PORT_SDL3_RUNTIME`
(`libSDL3.so.0`), `PORT_GLSLANG_DIR`, `PORT_JOBS` (how many compilers at once). `tools/linux_build.py` and `tools/port_paths.py` say more.

On Windows `python -P tools/linux_check.py --port <work/port> --sysroot <a Linux system's headers>` has clang read every file as Linux would, in a minute. It also
finds included files with wrong capitals and names without a body. Run it before a release: work done on Windows alone breaks Linux without anybody seeing it.
`python -I tools/tests/test_linux.py` checks the build and start scripts from any system.

## What is there

| Part | Where |
|---|---|
| Windows' threads, events, timers, memory protection and exception handlers on Linux' own | `engine/runtime/platform/win32_compat.c`; its test: `platform/tests/test_win32_compat.c` |
| A fault that ends the game is written to `crash.txt` and the log: place, registers, calls, the game's functions among them | `engine/runtime/diag/ps3_crash.c` |
| Waiting for a number: a futex, one wake wakes one thread (`PS3_FUTEX=0`: the older way) | the same file |
| The game library with its order of what runs, for processors with and without AVX2 | `tools/build_module.py`, `engine/runtime/module/ps3_module_host.c` |
| Room for the library's per-thread variables: the start script asks the C library for it, else the program starts itself once more | `tools/start_linux.py`, `ps3_module_host.c` |
| Window, controllers and sound through SDL3; more than 64 window formats (Wayland) | `rsx_vulkan_backend.c`, `cellPad.c`, `cellAudio.c` |
| No window on Wayland: once more through X11. An X screen without DRI3 (remote, virtual): the driver copies the pictures | `tools/start_linux.py` |
| Fullscreen on a Steam Deck and in Game Mode, unless the menu says otherwise | `tools/start_linux.py`, `handheld()` |
| The menu's "restart" (exit status 84 on Linux), copies of the saves, folders by the XDG rules | `tools/start_linux.py` |

## What is missing, in order of worth

1. **Saves at the start.** Windows' start asks about saves of an RPCS3, takes in what lies in `import-saves` and offers the good copy of a damaged save.
   Here only the copies are made (`saves-backup`); the rest is copied by hand into `gamedata/dev_hdd0/home/00000001/savedata`.
2. **The size of the log.** `PS3_LOG_MAX_MB` is Windows only (`stderr_relay.c`). In the test runs it grew by about 7 MB an hour.
3. **Message boxes of the game itself.** What it says in a window on Windows (no card, no library, wrong processor) is in the log here; the start script
   then shows a window that names the log's folder.
4. **Upscalers.** AMD's FSR 3.1 and 4 come as Windows files; Linux has FSR 2.2. DLSS needs NVIDIA's Linux library beside the program.
5. **Program code read ahead** (`PS3_CODE_PREFETCH`, for hard disks), the battery's state in the menu.
6. **Tuning for the Steam Deck.** Not measured with this game; what helped another game on it is no proof here.
7. **Counts for the C++ parts** (`counts/library.txt`): their names are Microsoft's, clang on Linux does not find them. The C parts fit. Nothing breaks, it is a
   little slower.
8. **Diagnosis**: chains of waits (`PS3_FRAMECHAIN`), the threads in a slow-frame report, a fault of a thread that has no stack left.

## Rules that keep it working

- `long` has 64 bits on Linux: `LONG`, `DWORD` or `int32_t` for what is 32 bits wide.
- `#include` with the file's real capitals and `/`.
- A new `#ifdef _WIN32` has an `#else` that does the same or says in one line why not.
- No start code in `natives/` that needs the engine's variables: on Linux it runs while the library is loaded, before the engine has handed them over.

## What was seen

On 28 December 2026, on one PC: Ubuntu 22.04, a Core i9-10900, a Radeon RX 550 (4 GB) with Mesa 23.2, X11 without DRI3.

- **Setup** out of the release's zip in an empty folder: 35 minutes with one processor core at work, of which about 19 were pauses against the heat; most of it is the game's
  library (24 minutes). The downloads are not in that time: the archives lay in `tools-cache/downloads` already, so only their checksums were
  tried, not the addresses. It took 7.8 GB, 5.7 of it the game's copy; while it builds it wants more. Broken off in the middle, it went on from there. A folder without the
  game, a game that stays where it is (`--link-game`) and a PC without a network: tried, each ends or goes on with a plain sentence.
- **The game:** title screen, a save from the middle of the story, minutes of play by a timed script, saving, "restart" out of the game, quitting, a second start, six
  cheats switched on and off while it ran, FSR 2. No fault, no Vulkan error, the pictures looked right. Settings, saves, copies and logs were where this page says.
- **A fault on purpose** ends the game with a sentence, `crash.txt` names the place, and `--report` held no name or folder of the PC.
- **Not tried:** a Steam Deck, Steam, KDE's Wayland (GNOME's was: played, saved and started again without any X11), NVIDIA's and Intel's drivers, another distribution, a controller, sound by ear, an hour in one go, the downloads
  themselves. How fast it is was not measured: that PC was slowed down against the heat (20 to 40 pictures a second at 1280x720).
