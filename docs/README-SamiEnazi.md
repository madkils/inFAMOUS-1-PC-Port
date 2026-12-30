<div align="center">

![inFAMOUS native PC port for Windows and Linux](social-preview.png)

# inFAMOUS: native PC port

**Your own PS3 copy of the first inFAMOUS, rebuilt as a real PC game for Windows and Linux.**<br>
No emulator. Native resolution up to 4K, any frame rate, DLSS, FSR, ultrawide, mouse aiming and any controller.

[![Latest release](https://img.shields.io/github/v/release/SamiEnazi/infamous-port?label=latest&color=f2b200)](https://github.com/SamiEnazi/infamous-port/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/SamiEnazi/infamous-port/total?label=downloads&color=1baf7a)](https://github.com/SamiEnazi/infamous-port/releases)
[![Visitors](https://komarev.com/ghpvc/?username=SamiEnazi-infamous-port&label=visitors&color=3fa9ff&style=flat)](https://github.com/SamiEnazi/infamous-port)
[![Windows 10/11](https://img.shields.io/badge/Windows-10%20%7C%2011-0078D6?logo=windows&logoColor=white)](#what-you-need)
[![Linux](https://img.shields.io/badge/Linux-native-FCC624?logo=linux&logoColor=black)](#install-on-linux-and-steam-deck)
[![DLSS + DLAA](https://img.shields.io/badge/NVIDIA-DLSS%20%2B%20DLAA-76B900?logo=nvidia&logoColor=white)](#new-in-v010-rebuilt-not-emulated)
[![AMD FSR](https://img.shields.io/badge/AMD-FSR-ED1C24?logo=amd&logoColor=white)](#new-in-v010-rebuilt-not-emulated)
[![Ultrawide](https://img.shields.io/badge/ultrawide-21%3A9%20%2B%2032%3A9-0aa5a5)](#new-in-v010-rebuilt-not-emulated)
[![Older CPUs welcome](https://img.shields.io/badge/CPU-no%20AVX2%20needed-6250d6)](#what-you-need)
[![Any controller](https://img.shields.io/badge/controllers-plug%20%26%20play-1baf7a?logo=steamdeck&logoColor=white)](#playing)
[![License: MIT](https://img.shields.io/badge/license-MIT-1baf7a)](../LICENSE)

<a href="https://github.com/SamiEnazi/infamous-port/releases/latest"><img alt="Download for Windows" src="https://img.shields.io/badge/Download-Windows%20zip-f2b200?style=for-the-badge&logo=windows&logoColor=black" height="48"></a>
<a href="https://github.com/SamiEnazi/infamous-port/releases/latest"><img alt="Download for Linux" src="https://img.shields.io/badge/Download-Linux%20zip-FCC624?style=for-the-badge&logo=linux&logoColor=black" height="48"></a>
<a href="https://paypal.me/samiEnazi"><img alt="Support the port on PayPal" src="https://img.shields.io/badge/Support%20the%20port-PayPal-00457C?style=for-the-badge&logo=paypal&logoColor=white" height="48"></a>

</div>

![Cole on a 32:9 screen, lightning in his hand](lightning-ultrawide.jpg)

## New in v0.1.0: rebuilt, not emulated

**An emulator pretends to be a PS3. This port does without one.** The game's heaviest parts were written again for the PC, the rest is compiled for your own processor,
and your graphics card draws it all with Vulkan. The result runs as fast as your PC can draw it, starts in seconds and behaves like a PC game.

![The opening on a 21:9 screen: Cole between the fires of the blast](opening.jpg)

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="speed-dark.svg">
  <img src="speed-light.svg" width="760" alt="Frames per second without a limit at 1080p: 248 to 278 on the whole test PC, 153 to 200 on four slow cores only">
</picture>

### ⚡ 60, 120, 144, no limit. Same game.
The PS3 gave you about 30 frames a second. Here you pick 30, 60, 72, 120, 144 or **no limit at all**, and it stays the same game: from 30 to 240 fps
Cole runs, turns, jumps and falls the same, within half a percent. We measured it, and corrected what counted frames instead of time.

### 💎 Sharp at any size
- **720p, 1080p, 1440p or 4K,** changed while you play.
- **NVIDIA DLSS and DLAA** on RTX cards, **AMD FSR 3.1** on any card (Windows). FSR 1 and FSR 2 are built in, on Linux too.
- **Shadows up to four times as fine** as on the PS3, and soft. Fire, smoke and sparks at full resolution, no longer at 512 x 288.
- **Resolution that follows the action,** so that a big fight stays smooth. **Quality → Auto** picks the right look for your PC.

Hold **F3** at any time and you see what the PS3 made of the same moment.

![720p with the PS3's settings (left), 4K with the port's (right)](feat-ps3.jpg)

*The same spot, close up: 720p with the PS3's settings on the left, 4K with the port's on the right. Both drawn by the port.*

### 🖥️ The whole screen, whatever its shape
**21:9, 32:9, 16:10 and 4:3.** You see more at the sides, and nothing is stretched. Health and the minimap move out to the edges, or stay in the middle
if you like that better. Field of view from 70 to 130 %.

![The park on a 32:9 screen](park-ultrawide.jpg)

### 🚶 Streets as full as you like
The PS3 had room for only so many. Turn *People and cars* up to **three times as many**, or down to half if your processor is an old one.

### 🎮 Made for a mouse. Ready for any controller.
- **Direct mouse aiming:** the mouse turns the camera itself, as in a PC game, not a stick in disguise. Aiming has a sensitivity of its own.
- **Any controller, plug and play:** Xbox, DualShock 4, DualSense, Switch Pro and every pad that **SDL3** and the community's
  [SDL_GameControllerDB](https://github.com/mdqinc/SDL_GameControllerDB) know, with vibration.
- **The right buttons on the screen:** keys, Xbox or PlayStation, whatever you touched last. Every key and button can be changed.

### 💾 Saves the way you always wanted them
**No limit of nine.** Every new save has a picture of the moment and the time you played. Name it, note something down, copy it, lock it. And
**every mission is kept**, so you can go back to any of them. Saves from RPCS3 come along when you say yes.

### 🚀 Blink, and you're in
On our test PC the game starts and puts you back into the city in **1.75 seconds**, the opening film and the title screen not counted. The shaders are made
while you install, so the first minutes don't stutter. Films can be skipped: hold a button.

### 🛠️ Drop your game. Press Install. Done.
**`inFAMOUS.exe` does it all:** drop your copy on it, press INSTALL, press PLAY. It builds the game for your processor and your graphics card. No administrator, no Git,
no Python, no Visual Studio, nothing installed into Windows. On Linux and the Steam Deck you double-click, too.

<p align="center">
  <img alt="The installer: choose your copy of the game, press INSTALL" src="window-install.jpg" width="49%">
  <img alt="The same window afterwards: PLAY, settings, updates, Add to Steam" src="window-play.jpg" width="49%">
</p>

- **It looks at your copy at once** and tells you which one it is, or exactly what is missing.
- **Updates with one click,** in the window or in the F2 menu. Your saves are copied first, and if anything goes wrong, the version you had comes back.
- **Something broke?** One button makes the report, without your name in it.

### And there's more
- **All 50 trophies,** with a popup and a page of their own.
- **Volume** for music, voices and effects. Stereo, 5.1 or 7.1.
- **Anti-aliasing** to choose from: FXAA, SMAA, temporal SMAA, MSAA. Texture filtering up to 16x.
- **The menu speaks your language:** English, العربية and 简体中文.
- **OBS and Lossless Scaling** can grab the window.

<p align="center">
  <img alt="The city by night" src="city-night.jpg" width="49%">
  <img alt="The city by day" src="city-day.jpg" width="49%">
</p>
<p align="center">
  <img alt="People on the street" src="people.jpg" width="49%">
  <img alt="Cole climbs a ladder to the roofs" src="climbing.jpg" width="49%">
</p>

Every picture on this page was made by the port.

## The PS3 against your PC

| | PlayStation 3 | This port |
|---|:-:|:-:|
| **Picture** | 720p | up to **4K**, DLSS, DLAA, FSR |
| **Frames a second** | about 30 | 30 to 144, or **no limit** |
| **Screen** | 16:9 | 21:9, **32:9**, 16:10, 16:9, 4:3 |
| **Sun shadows** | 1024 lines | up to **4096**, soft |
| **Fire and smoke** | 512 x 288 | full resolution |
| **People and cars** | as they are | half to **three times** as many |
| **Saves** | 9 | **as many as you like**, with pictures |
| **Aiming** | stick | mouse, or any controller |

## Less work, more game

For one picture, the PS3's program sends 9,000 to 11,500 orders to the graphics chip. Doing all of that again on a PC would waste most
of it. So we tore those parts out and wrote them new: the city now **lives on your graphics card**, which finds out by itself what you can see. Animation, particles, sound, water
and loading are PC code, too. That is work gone on every machine, from a small laptop to a big rig.

| Frames per second, no limit | The whole test PC | Four slow cores only |
|---|:-:|:-:|
| A rooftop by the water, at night | **253** | 200 |
| The waterfront, at night | **248** | 153 |
| Narrow streets in fog, at night | **265** | 185 |
| The same streets, by day | **278** | 187 |

Test PC: i5-13600K, RTX 2070 SUPER, Windows 11, 1920 x 1080, the settings the port picks by itself there (High). Averages over a minute of running, jumping and
shooting, two rounds each. For the second column the same PC was held to four of its slow cores. That is **not** a real
old PC: if you play on one, your numbers are welcome.

> **No game content is included, and none is offered.** You need your own copy of the game: Setup builds the PC version from it, on your PC. Builds of the
> game are never shared.

## What you need

- **Your own copy of the first inFAMOUS for the PS3,** from any region: a **folder** (the one that holds `PS3_GAME`), a **disc image** (`.iso`; an encrypted one also
  needs your disc's key, a `.dkey` or `.ird` file), or the **PlayStation Store version** (its folder, or the `.pkg`, with your license, the `.rap` file).
  [Which copies we have tried](#which-copies-work)
- **Windows 10 or 11** (64-bit), or [64-bit Linux](#install-on-linux-and-steam-deck), and a graphics card with a current Vulkan driver.
- **A 64-bit processor with SSE4.2** (Intel from 2009, AMD from 2011 on). AVX2 is faster, but not needed: Setup builds the right version for yours.
- **About 10 GB of free space** while it installs (about 7 GB afterwards; on Linux 13 GB and 8 GB) and an internet connection: Setup gets about 200 MB from Sony
  (on Linux 2.3 GB, the build tools too).

## Install in 3 steps

1. Download **`inFAMOUS-port-v…-Windows-x64.zip`** from the [latest release](https://github.com/SamiEnazi/infamous-port/releases/latest) and unpack the whole zip into a folder of its own, for example
   `C:\Games\inFAMOUS`. Not into *Program Files*, OneDrive or a network drive.
2. Double-click **`inFAMOUS.exe`** and drop your copy of the game on it, or choose it. Press **INSTALL!**
3. Press **PLAY!**

That's all. The first start picks the quality for your PC. **Alt+Enter** makes it fullscreen, **F2** opens the menu.

**You want it in Steam?** Open `inFAMOUS.exe` and press **ADD TO STEAM**. It asks before it closes Steam for a moment, and makes the pictures from your own copy. By hand: in Steam *Games* >
*Add a Non-Steam Game* > *Browse*, then `Play inFAMOUS.cmd`. On Linux and the Steam Deck: *Install inFAMOUS* > *Add to Steam*.

**You use [RecompLauncher](https://recomplauncher.com)?** Every release is made for it, on Windows and Linux: it asks for your game, runs Setup with a progress bar,
has the main settings on the game's page and keeps your saves through updates. As long as the port is not in its list, take the three steps above.

**You would rather not start an unsigned program?** `Setup.cmd` does the same in a plain text window, and `Play inFAMOUS.cmd` starts the game. The source of `inFAMOUS.exe` is in
[tools/installer](tools/installer).

On the test PC, Setup took **8 minutes** from an empty folder to the finished game, downloads and shaders included. A slower PC
needs longer. If you close the window or something fails, start it again: it goes on where it stopped.

<details>
<summary>What Setup does, step by step</summary>

1. It looks at your PC, your game and the free space.
2. It copies the game (5.7 GB) into the port's folder. Your copy stays as it is. For the European disc it also gets the game's official update from Sony (8 MB).
3. It decrypts the game's program. Three small files of the PS3's system software are needed, too. They come from Sony's own servers (197 MB,
   deleted again).
4. It puts the engine in place. That one is finished in the download, with NVIDIA DLSS and AMD FSR 3.1 beside it. You need no Visual Studio and no
   build tools.
5. It translates the game and compiles it for your processor, with a small compiler that is in the download, and makes the shaders for your graphics card.

- **An encrypted disc image:** put its key beside it with the same name (`game.iso` and `game.dkey`), otherwise Setup asks for it. The
  port has no keys.
- **The PlayStation Store version:** its program only opens with your own license, a `.rap` file. Put it beside the `.pkg` or into the game's folder, otherwise Setup asks for it.
- **The system software by hand:** if Sony's servers cannot be reached from your PC, put `PS3UPDAT.PUP` of version 4.93 into a folder
  `Sony files` beside `Setup.cmd`. It is checked, used and left as it is.
- `Setup.cmd -CheckOnly` only says whether everything is there. The other options are at the top of [tools/setup.ps1](tools/setup.ps1).

</details>

## Install on Linux and Steam Deck

The port runs natively on Linux, without Wine or Proton. We built and played it on one Linux PC: Ubuntu 22.04, a Radeon RX 550 with Mesa's driver, on X11 and on
Wayland. It is made to work the same on any 64-bit Linux from 2022 or later (glibc 2.35: Ubuntu 22.04, Debian 12, Fedora 36, SteamOS 3.5 and newer). It needs a graphics driver
with Vulkan (Mesa's or NVIDIA's; desktops have it already) and about 13 GB of space. Nothing has to be installed, and no password is asked: everything that
is needed is downloaded into the port's own folder.

**Bazzite, SteamOS and other systems that can't be changed** should be fine: the finished program needs nothing from the system but its C library and
the graphics driver, and brings its own SDL3 for windows, sound and controllers. Nobody has told us yet how it runs there: be the first.

1. Download **`inFAMOUS-port-v…-Linux-x64.zip`** from the [latest release](https://github.com/SamiEnazi/infamous-port/releases/latest) and unpack it into a folder of its own, for
   example `~/Games/inFAMOUS`. The drive needs a Linux file system. On a Steam Deck, switch to Desktop Mode first.
2. Double-click **Install inFAMOUS** and follow its windows: they find or ask for your copy of the game, build it and can add it to Steam. If nothing happens, open a
   terminal in the folder and type `bash tools/install_gui.sh`.
3. Double-click **Play inFAMOUS**. The game is in your desktop's menu, too.

**You prefer a terminal?** `./setup.sh` does it all there and starts the game, and later just plays.

On our test PC, held to one processor core and with pauses against the heat, the build took about 35 minutes without the downloads (about 2.3 GB, most of it the
compiler). Normally all cores but one work, which should be much faster.

<details>
<summary>More about Linux: your files, saves, a report, what has not been tried</summary>

- `./setup.sh --setup --link-game` uses the game where it is instead of copying it (5.7 GB less). It has to stay there.
- Upscalers on Linux are FSR 1 and FSR 2. DLSS and FSR 3.1 are only in the Windows version.
- Your files: `~/.config/infamous-port` (settings and controls), `~/.local/share/infamous-port` (saves, copies of them, logs),
  `~/.cache/infamous-port` (shaders).
- **Saves from RPCS3 or another PC** are not asked for on Linux, and `import-saves` is not read. Close the game and copy the save's folder
  (`BCUS98119_INFAMOUS_0` and so on) into `~/.local/share/infamous-port/gamedata/dev_hdd0/home/00000001/savedata`.
- Something went wrong: `./setup.sh --report` puts the logs into one file, without the names and folders of your PC.
- **Add to Steam** closes Steam for a moment, after asking. A Steam from Flatpak or Snap is not found: there choose *Add a Non-Steam Game* and pick `tools/play.sh`.
- **Not tried yet:** the Steam Deck, Bazzite, starting it from Steam, NVIDIA's and Intel's drivers on Linux, any other distribution.

More: [docs/LINUX.md](LINUX.md)

</details>

## Playing

| Key | |
|---|---|
| **F1** | frame counter |
| **F2** (or hold L3 + R3) | the port's menu |
| **F3** | your picture against the PS3's look |
| **F7** | back to the spot you saved (F2 → Cheats) |
| **Esc** | the game's own pause menu, with the powers |
| **Alt+Enter** or **F11** | fullscreen |

A click into the game holds the mouse. F2 or Alt+Tab frees it.

<details>
<summary>The keys in the game</summary>

| Keys | Controller | What it does |
|---|---|---|
| W A S D | left stick | move, steer the Lightning Storm |
| mouse | right stick | look |
| right button | L1 | aim (hold) |
| left button | R1 | shoot, lock on, glide in the air |
| Space | ✕ | jump. While aiming: Shockwave |
| Shift, Ctrl | ○ | roll, take cover, drop |
| F, G | □ | melee, Thunder Drop in the air. While aiming: Shock Grenade |
| E | △ | use. With R1 held: heal. While aiming: Megawatt Hammer |
| Q, forward button | L2 | drain energy (hold) |
| R, back button | R2 | Polarity Wall (hold). While aiming: Arc Lightning |
| V | L3 | Radar Pulse |
| X, middle button | R3 | change the shoulder |
| 1 2 3 4 | D-pad up, right, down, left | Precision, Gigawatt Blades, Lightning Storm, Karmic Overload |
| M, Tab | SELECT | map, telephone |
| Esc | START | pause and powers |

Change them in **F2 → Controls → Buttons and keys**.

</details>

## The F2 menu

<p align="center">
  <img alt="The F2 menu over the running game: the Quality page" src="menu.jpg" width="49%">
  <img alt="The same menu in Arabic: the World page" src="menu-ar.jpg" width="49%">
</p>

The game goes on behind it. Use it with a controller, the keyboard or the mouse: nearly everything changes at once, and each row says in one line what it does.

| Page | What is on it |
|---|---|
| **Display** | frame rate limit, V-Sync, fullscreen, aspect ratio, HUD at the edges or in the middle, field of view, a window that OBS and Lossless Scaling can grab |
| **Quality** | the preset (Low, Medium, High, Ultra, Auto), resolution, dynamic resolution, upscaler, anti-aliasing, texture filtering, sharpening |
| **World** | people and cars: from half to three times as many |
| **Lighting and effects** | shadows, their softness, glow, resolution of effects, shadows / midtones / highlights, the PS3's look |
| **Controls** | input, button pictures, vibration, camera speed, the mouse, every key and button |
| **Audio and language** | volumes, speakers, subtitles, languages |
| **Interface** | a save of every mission, the play time on the screen, the performance display |
| **Cheats** | [the list](#cheats) |
| **Trophies** | all 50, unlocked and locked |
| **About** | the version and what is in it |

**The game itself** has the languages of your copy. The European disc with its update has English, French, Italian, German, Spanish and Dutch.

## Cheats

All of them are off until you switch them on.

| | |
|---|---|
| **Cole** | Invincibility. Infinite energy. Max battery. Super jump, up to 5 times as high. Longer glide, up to 4 times |
| **Enemies** | One-hit kills. Enemies hold fire. Enemy speed: frozen, slower or double |
| **Karma and powers** | Add XP. Unlock all powers. Karma rank. Karma lock. Karma powers of both sides: he can use all he owns, whatever his karma |
| **Extras** | Save this spot, and **F7** goes back to it. Lightning colour |

- **Add XP, Unlock all powers, Karma rank and Karma lock change your save** the next time the game saves. Keep a copy of it. The others leave it alone.
- **Unlock all powers** brings the trophies for the upgrades, too. **Karma rank** goes only as far as the story allows at that point.
- **Invincibility** does not stop everything: water, falls out of the world and what the story does to Cole still count.
- **If the story waits for somebody,** or a boss fight does not go on, switch *One-hit kills* and *Enemy speed* off. Nobody has tried the cheats in every mission.

## Saves

The game's own lists take as many saves as you like. *More* there names, copies, locks or deletes one. The first save of every mission is on a page of its own when loading
(F2 → Interface → *Keep a save of every mission*). There is no quick save. More in [docs/SAVES.md](SAVES.md).

<details>
<summary>Saves from RPCS3, a PS3 or another PC, copies, and where your files are</summary>

- **From RPCS3:** the first start asks. Later, or from another place: put the save's folder (`BCUS98119_INFAMOUS_0` and so on) into `import-saves` in the port's folder
  and start the game. Saves are always copied, never moved.
- **From a PS3:** the console encrypts them. Decrypt them with a save tool for the PS3 first, then do the same.
- **To another PC:** copy the folders in `%APPDATA%\inFAMOUS-port\gamedata\dev_hdd0\home\00000001\savedata` into `import-saves` there.
- **Back to an older one:** `%APPDATA%\inFAMOUS-port\saves-backup` has a folder for each day and time, the newest 20. Copy the save you want into `import-saves` and start
  the game. The save it replaces goes to `saves-backup`. A damaged save is named at the start, and you are asked whether its newest good copy may take its place.

Your own files are in `%APPDATA%\inFAMOUS-port` (paste that into the Explorer's address line):

| | |
|---|---|
| `gamedata` | saves and trophies |
| `saves-backup` | copies of the saves |
| `settings.ini`, `input.toml` | settings and controls. Delete one to get its defaults back |
| `logs` | what happened at the last start: `start.log`, `game.log` |

Installed by RecompLauncher, all of this is in the folder `recompdata` in the port's folder instead, on Linux, too. Then the paths above begin there.

**"Continue your story" in inFAMOUS 2:** the [inFAMOUS 2 port](https://github.com/SamiEnazi/infamous2-port) finds this port's trophies when its `settings.ini` has the line
`PS3_TROPHY_RPCS3_READ=C:\Users\<you>\AppData\Roaming\inFAMOUS-port\gamedata`. It only reads there.

</details>

## A newer version

**F2 → Updates and About** says when there is one and installs it when you quit, or press **Update** in `inFAMOUS.exe`. On Linux: **Install inFAMOUS**, or `./setup.sh --update`.

The port gets the release from this page, checks it, copies your saves and settings, puts the new files in place and builds the game again. If that does not work, or the power goes in the
middle, the version you had comes back. Nothing of yours is changed. It asks GitHub at most every 6 hours; *Check automatically* on the same page turns that off. The log is
`work/logs/update.log`.

- Changes you made to the port's own files are replaced. Files of yours in `engine`, `natives`, `port` or `titles` go to `work/left-over`.
- Installed by RecompLauncher, it updates the port itself.
- The folder can be moved or renamed: press *Install again* once at the new place (Linux: just start it there).

## Problems and answers

**Windows warns about an unknown publisher.**
The port is not signed. Right-click the zip file, *Properties*, *Unblock*, before you unpack it, and the question does not come. Get the zip only
from this project's [Releases page](https://github.com/SamiEnazi/infamous-port/releases/latest). If you do not want to start `inFAMOUS.exe`, use `Setup.cmd` and `Play inFAMOUS.cmd`: they do the same.

**Smart App Control (Windows 11).**
It lets no program start that was made on the same PC, and the game is one. Setup says so before it starts to work.

**The game's program vanished, or Play says that a part is missing.**
Antivirus programs sometimes remove a program that was built on the same PC. Let yours leave the port's folder alone and press *Install again*.

**I have the disc. How do I get the game onto my PC?**
You need a Blu-ray drive that can read PS3 discs, and only some can: [RPCS3's guide](https://rpcs3.net/quickstart#dumping_drives) lists them and shows how to copy
a disc. The port can't give you the game, and please don't ask for it in the issues.

<a name="which-copies-work"></a>
**Which copies work?**

| Your copy | |
|---|---|
| **European disc** (`BCES00220`, `BCES00609`) | Works. It is the one we play and test with. For `BCES00220` Setup adds the game's official update 01.02 by itself (8 MB, from Sony). |
| **US disc** (`BCUS98119`) | v0.1.1 refused it, and in v0.1.2 building the game stopped with an error. Both were our mistakes and are fixed since v0.1.3. We do not have this disc and wait for somebody to confirm that it plays. |
| **PlayStation Store version** (`NPUA80480`) | Up to v0.1.1 Setup refused it by mistake ("did not find everything in the program"). That is fixed since v0.1.3. We do not have this copy either and wait for somebody to confirm it. |
| **Asian and Japanese discs** | Nobody has tried one yet. Setup takes them and looks at the game's program first. If the port does not fit it, it says so and builds nothing. |

A folder has to be decrypted. The license of a Store copy (`.rap`) is in RPCS3's `dev_hdd0/home/00000001/exdata`. Saves belong to their edition: a European copy does not see the saves of an American one.

**Setup refuses your copy, or it is not a European disc?** Tell us how it went, please, and attach the report (**REPORT A PROBLEM**). It says which places in your game's program did not fit, and nothing of the game is in it. That is enough for us to add your copy.

**The game uses the wrong one of two graphics cards.**
Add the line `PS3RECOMP_VK_DEVICE=0` (or 1, 2) to `settings.ini`. `game.log` lists the cards.

**It is too slow.**
F2 → Quality → *Low*. If your processor is the limit, F2 → World → *People and cars* → *Half* helps more than a lower resolution.

**Are there mods or HD textures, as in the inFAMOUS 2 port?**
Not in this version.

**The bonus weapon that came with some copies.**
The game looks for `super_melee_sentinel.edat` in `game\dev_hdd0\game\BCUS98119\USRDIR` in the port's folder. In RPCS3 it lies under the same name in the same folder of
`dev_hdd0`. With another edition the folder has that edition's number instead of `BCUS98119`. Nobody has tried this yet.

**How do I uninstall?**
Delete the port's folder. `%APPDATA%\inFAMOUS-port` has your saves and settings, `%LOCALAPPDATA%\inFAMOUS-port` the shader cache: delete them too if you do not want to come back
(and `%ProgramData%\inFAMOUS-port`, if it is there: only links). Nothing else was installed. On Linux: the port's folder, the three folders named in
[Install on Linux](#install-on-linux-and-steam-deck), and `~/.local/share/applications/infamous-port.desktop` (the entry in the menu). Installed by RecompLauncher, everything is
in the port's folder, your saves in `recompdata`, too: copy them first if you want to keep them.

**Does it send anything?**
No. The port tells the game that there is no network, and sends nothing about you or your PC. Setup downloads from Sony and GitHub, on Linux also from the makers of the build
tools, and the start of the game asks GitHub whether there is a newer version (F2 turns that off).

## The first version: play it, and tell us

It is stable in our tests. But few people have played it so far, and nobody has played the whole story on it yet. We would rather tell you than let you find out:

<a name="not-tested-yet"></a>
<details>
<summary><b>What has not been tested yet</b></summary>

- **The whole story, played by a person.** We tested a new game's opening and saves at 2, 29, 49 and 67 % of the story, the longest for an
  hour and a half in one go, with a script at the controller. Many missions have not been played.
- **Fights, debris and effects above 60 pictures a second.** What we found is corrected, and in what we measured nothing is
  left that differs, but nobody has looked at all of it.
- **Other graphics cards on Windows.** We test on an NVIDIA RTX 2070 SUPER; Intel's built-in graphics (UHD 770) ran well in short tests. A player runs it
  on an RTX 5080. Nobody has told us of an AMD card or an RTX 40 yet. The fault in NVIDIA's driver that stopped the inFAMOUS 2 port on some RTX 40 cards is avoided here, too.
- **Windows 10,** a PC with 8 GB of memory, a slow hard disk, a real processor without AVX2, a real old PC with four cores. The port is
  prepared for all of them, but none has tried it.
- **Every copy but the European disc:** see [Which copies work?](#which-copies-work)
- **Setup with a real disc image.**
- **The new save list,** with pictures and more than nine saves: tested with many saves, but little in the game itself.
- **Speakers in 5.1 and 7.1,** and most kinds of controllers.
- **Starting it from Steam.**

</details>

**Did something go wrong, or right?** Both help. Press **REPORT A PROBLEM** in `inFAMOUS.exe`, or double-click **`Make a report.cmd`**: it puts one zip with the logs and your PC's
parts on your desktop, takes out your name and folders, and sends nothing. On Linux, `./setup.sh --report` does the same. Then open an [issue](../../issues),
say what you did, and attach the zip. Look inside before you send it. What is most worth trying stands in [docs/TESTING.md](TESTING.md).
Never post game files, keys or builds of the game.

## The inFAMOUS 2 port

Made the same way, and further along: the **[inFAMOUS 2 port](https://github.com/SamiEnazi/infamous2-port)** also has first person, mods and HD textures.

## How it works

- The game's own program is **translated** from the PS3's machine code into C++ on your PC, from your copy, and compiled there. No line of it is in
  this repository.
- What costs the most time is **not translated but written again** for the PC: animation, particles, sound, water, the list of what is
  in view, materials, loading. The city's buildings and streets stay on the graphics card.
- An **engine** stands in for the PS3's system (files, threads, sound, input, saves) and draws with Vulkan. Windows, sound and
  controllers go through [SDL3](https://libsdl.org), on Windows and Linux alike.

| Folder | What it is |
|---|---|
| [`engine/`](engine/) | the engine: the translator and the runtime. It began as [ps3recomp](https://github.com/sp00nznet/ps3recomp) and is the one of the inFAMOUS 2 port, developed further. MIT, [`engine/LICENSE`](engine/LICENSE) |
| [`natives/`](natives/) | the parts of the game written again for the PC |
| [`port/`](port/) | what ties the game and the engine together: camera, mouse, wide screens, saves, the game's clock |
| [`titles/`](titles/) | what the port has to know about this edition of the game: addresses and settings |
| `tools/` | Setup, the start script, the build and the tests |

**Work on the port** is welcome: pull requests are read before they are merged. The documents in [`docs/`]() say how each part works and what was measured.
With the source alone, `Setup.cmd -FromSource` compiles the engine on your PC, too. It downloads the build tools for that (about 1.6 GB) and asks for Microsoft's license. The finished
engine is in the Windows zip, `ready/`.

## Thanks and licences

- **[ps3recomp](https://github.com/sp00nznet/ps3recomp)** and its contributors: the translator and the runtime this port's engine began with (MIT). Its licence
  is in [`engine/LICENSE`](engine/LICENSE), its contributors are in [`engine/CONTRIBUTORS.md`](engine/CONTRIBUTORS.md).
- **[The inFAMOUS 2 port](https://github.com/SamiEnazi/infamous2-port)** and everyone who helped there: the engine as it is today, the menu, and what was
  learned. The full list is on its page.
- **[infamous2-pc](https://github.com/ThiagoFraga761/infamous2-pc)**: the engine's Linux memory map, and work that came with the inFAMOUS 2 port's engine (MIT).
- **[RPCS3](https://github.com/RPCS3/rpcs3)** and its wiki, for what the world knows about the PS3. No RPCS3 code is in here.
- **Libraries,** each under its own licence (in `engine/third_party/`): [Dear ImGui](https://github.com/ocornut/imgui), [SMAA](https://github.com/iryoku/smaa), AMD FSR 1, FSR 2 and CAS,
  NVIDIA FXAA, [SDL_GameControllerDB](https://github.com/mdqinc/SDL_GameControllerDB), at3_standalone (LGPL-2.1), [Lua](https://www.lua.org),
  [Recomp Achievements](https://recomplauncher.com/achievements) (its own licence).
- **In the Windows download, in `ready/`,** under their own licences, which lie beside them: [SDL3](https://libsdl.org), [glslang](https://github.com/KhronosGroup/glslang), NVIDIA DLSS,
  AMD FSR 3.1, [LLVM](https://llvm.org) (the part that compiles your game), [Python](https://www.python.org) and pycryptodome. DLSS and FSR 3.1 are their makers', not this project's.
- **Downloaded by Setup on Linux:** LLVM, CMake, Ninja, SDL3, [Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers) and glslang, each under its own licence.
- **Fonts:** [Noto Sans](https://github.com/notofonts/latin-greek-cyrillic), [Noto Sans Arabic](https://github.com/notofonts/arabic), [Anton](https://github.com/googlefonts/AntonFont) and
  [Comic Neue](https://github.com/crozynski/comicneue), under the SIL Open Font License 1.1
  ([`assets/fonts/`](assets/fonts/)).

The code in this repository is under the MIT licence (see [`LICENSE`](../LICENSE)). The engine and the libraries keep their own licences and copyright notices.

## Legal

This is a fan project for people who own the game. It is not affiliated with or endorsed by Sony Interactive Entertainment or Sucker Punch Productions. *inFAMOUS*
is a trademark of Sony Interactive Entertainment LLC. The screenshots show the game running on this port.

This repository holds no game files, no system software, no keys and no copy of the game's program, translated or not: that is read and translated from your
own copy, on your own PC. What it does hold is what a port has to know about the game: addresses, memory layouts, constants and fingerprints. `natives/` and parts of `engine/libs` replace
functions of the game with PC code that was written for these projects, by studying how the original works. Do not share builds of the game, or files taken from it.
