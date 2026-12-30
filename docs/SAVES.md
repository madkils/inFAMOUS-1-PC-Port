# Saves

What a save of the game is made of, how the game chooses one, and what the port adds to it. The port's saves can go back to a PS3 or
RPCS3 as they are, and the other way round.

## The folder

`<title id>_INFAMOUS_<n>`: 0 is the autosave, 1 to 9 are the player's. In it: `PARAM.SFO`, `STATE`, `ICON0.PNG`.

### PARAM.SFO: what a list can show without reading STATE

| field | what is in it |
|---|---|
| TITLE | the game's name |
| SUB_TITLE | the mission with its number ("20. An Old Friend"); the autosave has a word in brackets before it |
| DETAIL | a line each, in the game's language: reputation (one of seven names), completion in percent, powers and upgrades, districts of 84, dead drops of 32, blast shards of 350, stunts of 21. A line whose number is 0 is left out |

Not in it: the time played, the difficulty, experience, karma as a number. The completion, the districts and the shards need tables that only the
running game has (the list of shards in STATE also holds those a mission gave, which do not count): these three are taken from DETAIL.

### STATE

32,768 bytes, big-endian, fields one after the other without gaps, zeros after the end. There is no checksum. The slot's number is nowhere in it.

| bytes | what |
|---|---|
| 4 | version, 46. The game also reads 37 to 45, which lack some of the fields below; no such save is known, the list shows only its text |
| 4 | a number, 1 to 3 (not known what) |
| 4 float | karma, -800 to 800. Up to 200 / 500 / 800 on either side: Guardian, Champion, Hero; Thug, Outlaw, Infamous |
| 4 + 4 | experience to spend, experience earned in all |
| 20 x 4 | powers and upgrades, a bit each; the number of bits is the number the game shows |
| 4, then 8 each | things taken once: how many (at most 1000), then what and which. What: 1 a dead drop, 2 a blast shard, 3 and 4 others |
| 4 + 4 float | two values between 0 and 1 |
| 4 | the mark 0xBADBAD13 |
| 4 + 2 | the story: the form of the list (1), a node's number |
| 4, then 6 each | its nodes: how many, then state (1), a byte, its name and its parent's name (2 + 2, a place in the names, -1 none) |
| 4, then 2 each | the names |
| 4 | the mark 0xBADBAD13 |
| 1 + 1 | two flags |
| 1 | difficulty: 0 easy, 1 medium, 2 hard |
| 1 | the camera's speed |
| 3 x 4 float | the player's place |
| 4 float, 8 x 4, 4 x 4 float | counters, not known one by one |
| 3 x 4 float | seconds played on easy, medium, hard. They only run once the difficulty was chosen or the first missions are over: "at least" |
| 1 + 1 + 1 | subtitles, an option of the HUD, whether the difficulty was chosen |
| 4, then 1 each | stunts: 21, done or not |
| 4 | 0xDEADFEED |

Read by `engine/libs/game/inf1_savestate.c`; a file that does not fit this to its last byte is not used, and the list shows the save's text instead.
`engine/libs/game/tests/test_savestate1.c` compares real saves with their own text.

## What the game does with them

- The number is read back out of the folder's name and only 0 to 9 are taken. Its save list shows 1 to 9 and offers a new one with the lowest free number,
  none when all nine are used. Its load list shows all, the autosave too.
- "Continue" takes the newest folder.
- It loads by STATE alone: whether the folder has a PARAM.SFO is never asked. A PS3 would not list such a folder, so this only happens on a PC.
- The autosave goes to 0. The game asks for it when something worth keeping has changed: a script at once, else 5 minutes after the change.
- A save writes down the story and the player's place at that moment. After a load the world begins again.

## What the port adds (`engine/libs/system/savedata_slots.h`, `savedata_pc.h`)

Built and tried with made-up and copied files without the game (2026-12-28); **not yet played**.

| what | where | off |
|---|---|---|
| more than nine saves: folders 10, 11, ... The game is told a number it knows | save and load list | `PS3_SAVE_SLOTS=9` |
| name, note, favourite, lock, copy, sorting, what a save holds | the same list, "More" | `PS3_SAVE_NOTES=0` |
| a picture of the world and the time played | the same list; `PC.JPG`, `PC.INI` in the save's folder | `PS3_SAVE_PICTURES=0` |
| the first save of every mission, `<title id>_INF1_MISSION_<n>` | load list, page "Missions" | `PS3_SAVE_HISTORY=0`, F2 menu: Keep a save of every mission |

- A full disk: the save fails, the one before stays whole, and a line in the corner says so with the reason, whatever the game shows. `test_savedata_cut` fills the disk at every step of a
  save. Settings, controls, trophies, own weapons and shaders are written beside the old file too and only then take its place; the log leaves out what found no room.
- A file that another program holds (an antivirus, a cloud folder) is waited for, up to 1.8 s in one save. One that is held for good fails the save, and the one before stays; if the other
  program lets others write to it, it is written over as it stands, with the whole new one beside it as `<file>.inf2-whole` until that is done: the next start finishes what was cut short. It never takes the place of a later save.
  `test_savedata_trouble` tries this with real files, and folders without write rights, long and foreign names, kills, broken files beside a save. `settings.ini`, `input.toml` and `mods.ini` are waited for
  the same way and are never written anew when they could not be read (`ps3_small_file.h`).
- The missions' folders are numbered up to 99999. After that no more copies are made; none is written over, and the save itself is not touched by it.
- The game never sees the two files, the mission folders or a number above 9. Without the port's features it shows the saves 0 to 9 and loads them as before.
  To load a save with a higher number on a PS3 or in RPCS3, its folder gets a free number from 1 to 9 there (and PARAM.SFO's SAVEDATA_DIRECTORY the same name).
- Nothing is written over unless the player chooses that save and says yes; a locked one is refused. A new save never takes a folder that is there, not even an
  empty one. A folder without PARAM.SFO is offered for loading when its STATE is whole, never for saving.
- The time is real time while the game's clock runs and a game is loaded. For a save from before, the game's own count is the start: "at least".

## Quick save, quick load: not in this game

They are off (`engine/libs/video/inf1_menu.h`). Known: the game's own autosave has no test for a scene, a death or a mission, so a save at any moment is
something the game does itself. Not known, and it needs the running game: where the player stands after such a load (the game may look for a start point near
the saved place), what a load does in the middle of a mission or a scene, and whether the script counts on its autosave not coming twice.
