# What is new

## v0.1.3: American discs build

**More copies of the game**
- **Building the game from an American disc stopped with an error** in v0.1.2 ("use of undeclared identifier `func_FF55D64C`", Setup: "compiling the game"). The game calls the
  PS3's system library through small jumps that all look the same. In the American program they lie in another order, and Setup did not know which one is which. It goes by
  the number now that every library function has on the PS3, the same in every copy. The Store version would probably have met the same.
- **What a copy's program does not have is left out, and the game still builds.** Before it compiles, Setup compares what the port's own code calls with what is there. Where something
  is missing, the game's own code does that work.
- The report says which of these jumps were not found.

**For everybody who works on the port**
- `tools/tests/test_edition_compiles.py`: the port's own code goes through the compiler for programs that differ from ours as other pressings do. Our test copies were too much alike,
  so nothing here had ever met this error.

## v0.1.2: American discs and the Store version, music at high frame rates, the right buttons

**More copies of the game**
- **Every American disc (BCUS98119) was refused** ("This file of the game is not whole", or Setup said that the game is incomplete). That was our mistake: the disc that
  the port was made with calls itself American, but is a European one, and Setup expected its exact file sizes of every American disc. Now each file says itself how long it has to be.
- **The PlayStation Store version (NPUA80480) was refused** ("the port did not find everything in the program that it needs"), although 95 of 100 functions of its program
  are the very same. What looks for the port's addresses in a program took one kind of pointer for the address of a thing. In a program whose files lie further apart these
  contradicted each other, and what is read there was given up. The American disc's program would probably have met the same.
- It believes a function that looks like others only where something says which one it is: a wrong address is worse than none.
- An American disc's own program is looked at like that of every other copy, before the 5.7 GB are copied.
- Setup still refuses your copy? The report (REPORT A PROBLEM) now brings along how its program is built, in hashes: nothing of the game, but enough to add it.

**Sound**
- **Music that comes in slowly stayed silent** above about 100 pictures a second, first of all in the crater at the very beginning. The game tells its sound driver a volume only when
  it moved by a thousandth since the picture before, and in short pictures it moves by less. That limit goes by the length of a picture now.

**Keys instead of PlayStation buttons**
- The round button that appears beside a person or a thing you can use showed the PlayStation's triangle, circle, cross and square to everybody. It shows your key, your mouse
  button or your Xbox button now, as the texts did before. So do L1, R1 and L2 there.

## v0.1.1: installs on more PCs, more copies, better logs

**Installs on more PCs**
- **The Windows download brings the finished engine.** Setup compiled it on your PC before, and that stopped on PCs with a newer Visual Studio 2022
  (`std::initializer_list was not found`). Now only your own game is compiled, with a small compiler that is in the download. No Visual Studio, no build tools, no
  license of Microsoft to accept.
- Setup downloads about 200 MB instead of 1.1 to 1.6 GB, all of it from Sony, and is done sooner.
- NVIDIA DLSS and AMD FSR 3.1 are always there. Before, you had to tick them before the install.
- After an update from v0.1.0 the old build tools are deleted. Nothing needs them any more.
- Setup had stopped? Unpack the new version over the old folder and press INSTALL.

**More copies of the game**
- The PlayStation Store version (NPUA80480) was refused at step 3 ("the port did not find everything in the program that it needs"). Setup is much less strict now: where another
  edition's program differs, only the part of the port that depends on that place is left out and the game's own code runs there. Before, any one of 152 places could
  stop everything, now 12 can. We do not have a Store copy, so please tell us how yours goes.
- A Store copy finds its files where it looks for them, in its own folder of the PS3's hard disk.

**Logs that say what is wrong**
- Setup's log names the PC, the version of the port, and every place in the game's program that did not fit.
- The game's log begins with the version, the edition of the game, the system, the processor, the memory, all graphics cards with their drivers, the screen and the settings
  that were changed. No names and no folders are in these lines.
- What goes wrong while you play (a shader that fails, memory that runs out, a picture that takes too long, sound that stops, files that cannot be read) gets a line of its
  own, and the log ends with a list of it, or with "[problems] none".
- Once a minute the log says how fast the game ran: average, 1 % low, the slowest picture.

## v0.1.0: the first version

The first inFAMOUS as a PC game, built on your PC from your own copy of the PS3 game.

**The game**
- Runs without an emulator on Windows and Linux.
- 30, 60, 72, 120 or 144 pictures a second, or no limit. The speed of the game stays the same.
- Loads in seconds. The story films can be skipped: hold START or ✕.
- English, French and Spanish text, English voices.

**Picture**
- 720p to 4K inside, dynamic resolution, 21:9, 32:9, 16:10 and 4:3, field of view from 70 to 130 %.
- FSR 1 and FSR 2 built in. On Windows also NVIDIA DLSS and DLAA and AMD FSR 3.1, if you want them.
- FXAA, SMAA, temporal SMAA, MSAA, texture filtering up to 16x, finer shadows, effects at full resolution. F3 shows the PS3's look.

**Controls**
- Mouse and keyboard with a camera made for the mouse, and controllers through SDL. Every key and button can be changed.

**Saves**
- More than nine saves, with pictures, names and notes, and one kept for every mission.
- Saves from RPCS3 are copied when you say yes. Copies of your saves are made by themselves, and a damaged one can be replaced by its newest good copy.

**Cheats** (F2, all off by themselves)
- Invincibility, infinite energy, max battery, super jump, longer glide, one-hit kills, enemies hold fire, enemy speed, XP, all powers, karma, the powers of both sides, a
  saved spot (F7), the colour of the lightning.

**Setup**
- `inFAMOUS.exe`: drop your copy of the game on it, press INSTALL, press PLAY. It is the launcher afterwards, with the main settings, updates, *Add to Steam*, shortcuts and a report. `Setup.cmd` does
  the same in a text window. Nothing is installed into the system.
- On Linux *Install inFAMOUS* and *Play inFAMOUS* to double-click, or `./setup.sh` in a terminal.
- Takes a disc of any region as a folder or an image, and the PlayStation Store version with your license. [Which copies we have tried](../README.md#which-copies-work).
- Newer versions: from the window, the F2 menu or `./setup.sh --update`. The version you had comes back when one does not work.
- The first start picks the quality for your PC.
- Ready for RecompLauncher on Windows and Linux.
- The settings menu (F2) speaks English, Arabic and Simplified Chinese.

**Known limits**
- Copies other than the US disc have hardly been tried. Nobody has played the whole story on the port yet. What else has not been tried stands in the README under
  [Not tested yet](../README.md#not-tested-yet).
