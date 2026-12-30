# Help with testing

Thank you for trying it. What the port is and how to install it stands in [README.md](../README.md). This page says what is most worth trying, how to keep
your saves safe, and how to tell us what went wrong.

**It can stop, look wrong or be slow on your PC, and a save may break.** Keep copies of the saves you care about.

## What you need

Your own copy of the game: a disc of any region as a folder with `PS3_GAME` in it or as a disc image, or the PlayStation Store version with its license. About 10 GB of free
space (Linux: 13 GB), a graphics card with Vulkan, 64-bit Windows 10 (1803 or newer) or 11, or [Linux](LINUX.md).

These numbers were measured, all on one PC (Intel Core i5-13600K, 32 GB of memory, RTX 2070 SUPER, Windows 11, SSD, fast connection):

| | |
|---|---|
| Setup, from an empty folder to the finished game | 8 minutes, downloads and shaders included |
| Disk | 5.7 GB for the game's files, 7 GB for everything; Setup asks for about 9 GB of free space |
| Downloads | 200 MB from Sony (Linux: 2.3 GB, the build tools too) |

How much memory it needs, and how long Setup takes on a slow PC, nobody has measured yet. Please tell us.

## What is most worth trying

- **The story, from the start.** Nobody has played all of it on this port. We tried a new game's opening and saves at 2, 29, 49 and 67 percent, the
  longest for an hour and a half in one go.
- **A PC that is not like ours:** an AMD card on Windows, Windows 10, a laptop, a processor with four cores, 8 GB of memory, a hard disk.
- **More than 60 pictures a second** in fights, with things that break and fly, and in the missions with a timer.
- **Any copy that is not a European disc:** American, Asian, Japanese, from the PlayStation Store. We have only a European disc. How well your game's program fits is
  in the zip that the report makes, as `edition.txt`. `edition.shape` beside it is how that program is built: lengths, addresses and hashes of its functions, no code and no
  data. With it the port can be fitted to a copy that we do not have.
- **Setup with a disc image.**
- **`inFAMOUS.exe`,** *Add to Steam*, and an update when there is one.
- **Controllers** and speakers in 5.1 or 7.1.
- **Linux.** That version is newer and less tried. What is missing there is in [LINUX.md](LINUX.md).

What else is known to be open is in the README under [Not tested yet](../README.md#not-tested-yet).

## Your saves

They are in `%APPDATA%\inFAMOUS-port\gamedata\dev_hdd0\home\00000001\savedata` (paste that into the Explorer's address line).
Installed by RecompLauncher, they are in `recompdata\gamedata\dev_hdd0\home\00000001\savedata` in the port's folder.

- **Copy them:** close the game and copy the folder `savedata` to another place.
- **Put them back:** copy the save folders (`BCUS98119_...`, another copy's begin with its own number) into `import-saves` in the port's folder and start the game.
- The port also copies them itself: at a start, when they have changed, into `%APPDATA%\inFAMOUS-port\saves-backup`. It keeps the newest 20.

## Keys for testing

| Key | |
|---|---|
| F1 | frame counter |
| F2 | the menu for the PC |
| F3 | your picture against the PS3's look |
| F4 | what the game is drawing. Ctrl+F4 saves that as a text and a picture in `work\debug-reports` in the port's folder |

F9 does nothing you can see (it sets a mark in a log of ours). There is no quick save.

## How to report

1. Close the game, and do not start it twice again: it keeps the logs of the last two starts.
2. Press **REPORT A PROBLEM** in `inFAMOUS.exe`, or double-click **`Make a report.cmd`** in the port's folder. It puts one zip file on your desktop. It sends nothing.
3. Open [Issues](../../../issues) on GitHub, choose **Problem with the port**, fill in the form and drag the zip into it.

This works after a failed Setup, too. If the trouble is at one place in the game, attach the save as well (its folder, as a zip).

**On Linux** type `./setup.sh --report` in the port's folder. It puts the same zip on the desktop, or into `work/reports`, and says where.

### What is in the report

Processor, memory, graphics cards and drivers, screen, Windows version, free space, the port's settings, and the logs of the game and of Setup. No save, no
picture, no file of the game.

The logs name folders on your PC. The tool takes that out: your user name and the PC's name, folders (only the last name of a path stays), sound devices
(they are often called after their owner), e-mail addresses, addresses in your network. It cannot know every private word, for example in the name of a
file. So **look into the zip before you attach it**: these are plain text files, and everybody can read what is on GitHub.

Please never attach files of the game, of the PS3's system software, or keys.
