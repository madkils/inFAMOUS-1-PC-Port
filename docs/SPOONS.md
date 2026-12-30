# Small spoons: caps and portions made for a PS3

Every fixed cap, budget and portion size found so far, sorted by what a player would see. Addresses and numbers are this
game's (BCUS98119), read in its code. `PS3_SPOONS_PROBE=1` counts how often each one is reached. The first table says which are
bigger here, the tables after it what the PS3 had, and the end what was looked at and left as it is.

- **Sure?** code = cap and what happens when it is full were both read in the code; likely = the cap was read, the effect or
  the name is inferred; guess = a lead.
- A cap hit in play counts as a bug until shown otherwise. New sizes come from the machine or the running frame.
- "Default" is what the constructor writes; a level's data may set another number, the probe reads the live one.

## Bigger here

`PS3_PC_SPOONS=<words>`: not set or 1 = all, 0 = the PS3's numbers, or a list of the words in the first column (natives/spoons.h).
Four saves and new games were played with all of them on
(2026-12-28) without a fault; whether any of the new room was used there was not looked at. "checked" says what was done without the game.

| word | what | the PS3 | here | memory | checked |
|---|---|---|---|---|---|
| `traffic` | people and cars in the traffic's job; roads; cars | 128 together, number 129 is written over the next table; 16; 48 | 1,024 together; 128; 256 | the PC job's own, none of the game's | against the translated job, 83,218 checks, 0 failed |
| `paths` | faces of the floor a path may look at (0x1D8140, now PC code) | 512, then a straight line through whatever is there; a way of more than 124 faces keeps its end and can be written past the caller's list | 4,096; it keeps its beginning | the PC's | 3,600 searches equal to the translated ones |
| `lists` | eleven lists the game fills without looking whether there is room: free places for parked cars (512), marks of a blow on walls (256), things along a line (256), names, obstacles (natives/main/job_submit.cpp, `kLonger`) | what is found beyond is written over the next thing | 2 to 8 times as long; parked cars: as many as the city has places | the frame's, 128 KB at most, given back each frame | read; no test |
| `lists` | streams of the scene waiting in a search for things (0x253028) | 384, not checked | 8,576 | the PC's, only when needed | compiles |
| `scene` | what the walks through the scene find, all views of a frame together (0x250638) | 100 lists and 30,720 things (25,600 and 368,640 bytes); what comes after is not drawn. 50 walks were seen with three shadow views | 400 lists, 122,880 things | 1.2 MB | read; no test |
| `near` | surfaces near a shape (0x208300, 0x208E90) | 512, the rest is not touched, not hurt | grows to 2,048 | the frame's, 16 KB at most | 22,948 rounds equal below 512 |
| `pools` | sound effects 2,500, water 8 sets and 512 contacts, experience events 384 and details 1,536 | never more; four of the five write through address 0 once empty (sound effects do not) | a quarter more each time one is empty (the 8 sets: 8) | only when it happens | read; no test |
| `queue` | jobs in a picture's queue | 430, the next one is refused and its work is missing | 1,280, as the game's largest | 6.8 KB a queue | read; no test |
| `particles` | bytes of particles a frame, in main memory and in what the graphics chip reads | 1,572,864 and 1,835,008 | 4,194,304 each | 13 MB | main memory: runs (2,371,712 asked for); the chip's: compiles, no run yet |

What it can change in play: people find a way where they stood or walked at a wall; a blow reaches everything near it; cars mind all people. Numbers
that are rules of the game (attackers, thugs, snipers) are not touched.

**Loading in play**, `PS3_PC_LOAD_STEPS` (bits, 7 = all, 0 = as before):

| bit | the PS3 | here |
|---|---|---|
| 1 | a pack runs from "read" to "in the world" in one go, up to 13 ms | the time is looked at between its states; "all objects into the world" (state 17) only begins in a young slice |
| 2 | all objects of a pack are taken out in one go | may stop after each object and go on in the next frame |
| 4 | 3.33 ms of every frame: 100 ms a second at 30 pictures, 800 at 240 | a quarter of the frame, 0.5 ms at least, 3.33 ms at most |

Checked with 4,000 random packs against the translated step: same end, 0 of 128,006 frames in play too long. State 17 is still one piece, 7 ms by estimate.
`PS3_LOAD_LOG=1` names every piece of 2 ms or more.

**More people and cars** are a choice, off by default: F2, World, "People and cars", or `PS3_STREETS=<50 .. 300>` percent of the level's own numbers
(port/streets.cpp). At most 75 people, 45 cars and 100 parked cars, as many as were played with. A mission with a number of people of its own
keeps the game's. Fewer, 50 or 75, are for slow processors (Quality's Low has 75): people and moving cars, never under six; parked cars stay.

## Caps

| what | cap | where | when it is full | sure? |
|---|---|---|---|---|
| people on the streets | PED_MAX, default 50, and at most the scenario's own number (`[0x915E18]+0x90`); PED_MAX_POWER_OUT, default 3 | spawner made in 0x2465C8 (+0x164, +0x168), step 0x248BF0, list +0x1F0 with room for 128 | nobody new comes | code |
| people: how fast they come | one look every 216 ticks (0.15 s), at most area x 0.000016 + 1 new ones a look, out of at most 150 places | 0x248BF0 | streets fill slowly after fast travel | code |
| cars in traffic | VEHICLE_MAX, default 25; drivers that are real people DRIVER_MAX, default 3; radius 14000 and 2500 units | manager made in 0x303748 (+0x60, +0x64, +0xA0, +0xA4), step 0x306370, cars +0x130 / +0x140 / +0x190 | no new car; the others have no real driver | code |
| cars and characters (people, enemies, the player) the traffic works with | 128 together | the traffic's job, overlay 213 (module c4539324c102): its board +0x90 .. +0x490, filled at 0xCB5C; characters come through 0x303620 | not checked: number 129 is written over the table behind it | cap and missing check code, effect likely |
| parked cars | AUTO_MAX, default 50; one look every 360 ticks (0.25 s) | manager made in 0x245F70 (+0xA0), step 0x249A30 | places stay empty | code |
| particles, system memory | 1,572,864 bytes a frame | two halves, swapped in 0x21A020 / 0x21A080; object 0x8F8D60, used +0xC, end +0x10 | the block and all its particles are thrown away: 0x2288F8, and the same in 0x221C80, 0x22C7F0, 0x231D20, 0x23A310 | code |
| particles, video memory | 1,835,008 bytes a frame | the same object, used +0x1C, end +0x20; taken in 0x21A110 | the block and all its particles are thrown away, as above. Seen at the start of a new game: 2,515,440 bytes asked for, 150 frames too full | code, runs |
| effects at the ends of lightning | 128 at once | 0x232070, two lists of 128 at 0x8F9740 | further ends get no effect | code (name likely) |
| city cells | 8 slots of 0x689400 + 0x700000 bytes | slot table 0x5656F8, taken in 0xA0648 / 0xA0478 | the cell waits: seen as missing or coarse city | code |
| kinds of characters in memory | 5 slots of 0x133400 + 0x380000 bytes | the same table | the pack waits; whoever needs it is not there yet | code |
| missions in memory | 2 slots of 0x180000 + 0x180000 bytes | the same table | the mission waits | code |
| streaming, time in play | 0.1 x 1/30 s = 3.33 ms a frame (30 ms while the clock stands) | 0x9D0D8, factor at 0x761F20 | goes on in the next frame | code |
| physics: contacts solved together | 76 | 0x209DD8 (compares at 0x20A01C, 0x20A084), cut in 0x206F28 | each round takes up to a quarter of the objects out of the pile, those of class 29, from the end of the list; with none of these left the pile is sorted and cut in half | code (that class 29 is debris: likely) |
| physics: objects in one pile, contacts in one pile | 512 each | 0x204F68, 0x2050F8 | the rest is left out of the step | code |
| physics: objects looked at | 2,048 | 0x209DD8 | the rest is left out | code |
| who is hit: objects near a shape | 512 | 0x208300, 0x208E90 | the rest is not found | code |
| "give me the objects of this class" | the caller's own list, mostly 64 or 128 | 0xF0FA0 (r7 = room; the answer is never more than that, only with 0x200 in r4 it is how many there are) | the rest is ignored, most callers cannot even tell | code |
| paths of people | 512 places visited in one search; a path of at most 128 points | 0x1D8140 (`[0x766EF0]+0x4BD4`), 0x1DDBE0 | the search looks no further: no path or a worse one | cap code, effect likely |
| what a blow meets | the last 16 moments, 16 objects in each | 0x2A9B78 (+0x2A10, +0x2A14, moments of 608 bytes) | the oldest moment is used again; further objects are left out | code (that it is the blow: likely) |
| jobs in one queue | 430 (one queue 1,280) | 0x2CF5C8, queue +0x48 room, +0x4C used; size at 0x78A884 | the job is refused: its work is missing in that frame | code |
| one job | 256 KB in, 3 results | 0x2CF5C8 | refused as well | code |
| materials in one pass | 120 | 0xB0ED0 | not drawn | likely |
| copies of shader programs with their constants | 1,605,632 bytes a frame | 0x32D5C8, arena 0x91A148 | the draw has no program of its own: wrong look | cap code, effect likely |
| sound effects | 2,500 | pool made in 0x28A678 | no further sound | cap code, effect likely |
| water contacts | 8 sets, 512 contacts | pools made in 0x33D728 | no further splash or ripple | cap code, effect likely |
| experience events | 384, details 1,536 | pools made in 0xE46C0 | not read further | cap code |
| kinds of characters asked for by name | 32 | 0x76DA0 (list +0x60C) | returns -1 | cap code |
| draw commands | 5,242,880 bytes a frame, 2,478,080 while the upper half is lent out | 0x1160E0, 0x116570; blocks of 4 KB taken by the draw lists' jobs | the jobs write over the last block, and the frame is shown without its picture (0x1167C8) | code |
| draws with hidden parts | 1,048,544 bytes a frame, 112 a draw | 0x1160E0 (+0x934) | their hidden parts stay visible | code, effect likely |
| index lists without hidden parts | 8 MB a frame, video memory | 0x116AE0 (+0x80, +0x90) | not read further | cap code |
| memory of one screen layer | 44,928 bytes a frame | 0x34E1B8, arena 0x922FC8 | not read further | guess |

Pools (0x37DCD0 makes one: r5 how many, r6 how many more when it is empty): of the 71 places that make one only five have r6 = 0
and stayed as they were, all in the table above (word `pools`). The others (particle blocks 280 to 954, pointer lists 5,300 to 6,500, physics pairs
845, packs 160, sound streams 32, ...) drop nothing, but growing in play is an allocation in the middle of a frame: 0x37DB58.

Looked for and not there: **a cut of the light list.** The lights near the camera go into a list that grows by itself
(0x168DA8, list at 0x8E96D0, made longer in 0x497250). The list lengths in fights (attackers, thugs, snipers) are game rules,
not PS3 limits, and stay as they are.

## Portions

| what | portion today | where | what waits for it | sure? |
|---|---|---|---|---|
| one step of a pack | runs through its states without looking at the clock as long as the state changes; some do all of a pack in one go: taking all objects out of the world (state 18), entering a state (0xA5520) | 0xA84F8 | the main thread | code |
| loading without a limit | drains the queue in one call | 0x9C9C0, 16 callers | the main thread: a standing picture | code |
| building draw commands | per material 8 x its share of the draws + 1 jobs (8 for some); each job is given 10,640 bytes or more again | 0xB0ED0, 0x298A50 | the picture | code |
| data of a job | pieces of 16 KB | 0x2CF5C8 | the job | code |
| particles | blocks of 507, one job a block; blocks are copied to the frame's half every frame | 0x2223C8 | the picture | block size code, job likely |
| walk through the scene | one job for each loaded part of the world and view, 50 with three views: not a split for 5 SPUs | job 205, 0x338680 from 0x251490 | the picture | code |
| hidden parts | 6 jobs a view, each with a result of its own, 5 to 10 us each | job 211, loop in 0x2A49A0 | the picture | code |
| sun shadow | 4 maps of 1,024 | 0x789954: +4 maps, +8 size (at +0 a 20,000 nobody was seen to read) | the picture | numbers code, meaning likely |

Jobs a frame in a fight (recording of the 67 % save, 74.6 s, about 4,400 frames): job 220 255, job 202 202, job 218 142,
job 205 49, job 209 45, job 211 29, job 201 27, about 750 in all.

## Counting

`PS3_SPOONS_PROBE=1` prints a `[spoons]` table every 10 s: peak against cap, how often and in how many frames it was reached;
the loader's longest pieces with the state and kind of pack; the longest blocking loads with their caller.
`PS3_COUNTS_LOG=1` writes how much there was and how much work it made to `counts.tsv` in the run's own folder (or to the file
named), one line per 100 frames, tab separated;
`tools/counts_fit.py <file> ...` says what each kind of work grows with. With both off no hook is set.

What makes the numbers larger or smaller in one and the same scene, to vary one at a time:

| what | how |
|---|---|
| place, crowd | the save: `tools/play.ps1 -Saves work\saves\02` (29, 49, 67) |
| standing or running about | `-Stand` or without |
| people | `PS3_TEST_PEOPLE=<0..128>` (districts without power keep their own 3) |
| cars in traffic | `PS3_TEST_TRAFFIC=<0..240>`, real drivers in the level's proportion |
| parked cars | `PS3_TEST_PARKED=<0..512>`, at most as many as the level has places |

The three test values (`port/streets.cpp`) are for tests only and go before `PS3_STREETS`. People and cars share the 1,024 places above (128 with
`PS3_PC_SPOONS=0`), 16 of them are kept free, so the number in force can be lower than asked; the log says so (`[test]`). `tools/growth.ps1` plays a save with a list of
values and fits all runs. No knob for the shadows' reach and the view distance: SHADOW_MAP_DISTANCE belongs to each light (+0x260,
set in 0x4E1150), FAR_CLIP to each camera (+0x28C, read in 0x4D5020), and which of them count for the picture is not shown yet.

The table prints the size in force for each cap, so a run shows whether a bigger one is there. The five pools that grow now are always listed.

## Measured: four saves, 90 s of running, climbing and shooting each (2026-12-27)

These runs were made before anything was bigger.

No cap was overrun: nothing was refused, thrown away or cut in 59,000 frames. Peaks, highest of the four saves:

| what | peak | cap | note |
|---|---|---|---|
| people on the streets | 20 | 20 | the level's number, reached in nearly every frame: the game keeps it full |
| cars in traffic | 15 | 15 | the same |
| cars with a real driver | 3 | 3 | reached in 8 % of save 29's looks |
| parked cars | 21 | 30 | |
| city cells / character packs / mission packs | 8 / 5 / 2 | 8 / 5 / 2 | all slots taken, no pack was refused one |
| places visited for a path | 497 | 512 | the closest to being cut short |
| particle bytes a frame, system / video memory | 427,632 / 207,472 | 1,572,864 / 1,835,008 | |
| shader program copies, bytes a frame | 396,160 | 1,605,632 | |
| materials in a pass | 70 | 120 | |
| physics objects | 41 | 2,048 | |
| contacts solved together | 2 | 76 | no pile of objects fell in these runs |
| objects near a shape | 18 | 512 | |
| bytes read by a job | 55,856 | 262,144 | |
| jobs in a queue | 472 | 430, one queue 1,280 | nothing was refused; the probe shows the small cap for all queues, so 472 was in the large one |
| moments of a blow | 16 | 16 | a ring: the oldest is used again, by design |

The loader is asked 1.5 to 1.9 million times a session. That is the loading screen, where the main thread has nothing else to do. In play it looks
once a frame and gives the time back (PS3_PC_LOAD_ONCE, engine/libs/game/inf2_iowait.c): save 29 ended 24 slices early and saved 63 ms of waiting.
Longest single pieces: 32 ms at the start (the Core pack), 13 ms for a piece of the city.

What grows with what, one line fitted through all of it (standing and moving, 772 x 100 frames; only fits with R2 of 0.9 and more):

| work a frame | grows with | by |
|---|---|---|
| materials begun | views of a shadow map | 119 a view |
| program constants patched | views of a shadow map | 67 a view |
| scene walk jobs (kind 2; 50 with three views, so job 205) | views | 16.7 a view |
| jobs of kind 10 (30 with three views, so job 211) | views | 10 a view |
| draw list jobs (kind 6, by their number job 220) | materials | 1.15 a material |
| bytes given to jobs | materials | 16 KB a material |
| waits for a group of jobs | views | 3.7 a view |

People and cars were at their fixed numbers in all four saves, so nothing can be said about them from these runs: that needs the test knobs
(tools/growth.ps1). A fit is a hint, not a proof: views and materials rise together when the camera sees more of the city.

## Looked at and left

| what | why |
|---|---|
| contacts 76 and 512, objects in a pile 512 | peaks 52, 52 and 5 in 20 million piles of 155 runs, never cut (0x206F28 never ran); every bound is checked; the solver's matrices grow with the square, and its functions (0x204F68 to 0x209DD8) would have to be PC code first |
| copies of shader programs, screen layer, materials in a pass | 25 %, 14 %, 58 % full at most |
| effects at the ends of lightning, 128 | peak 29 in 169 runs, checked; one over is only not moved along in this frame. The lists name their memory by a pointer (0x8F9740 + 16 + 528 * list), so more needs 0x232070 as PC code and two larger lists. Not needed |
| "objects of this class", 64 or 128 | peaks 25 to 102; the caller's own list |
| slots for city cells, characters, missions | all taken, nobody waited for one; a ninth cell costs 13.9 MB |
| moments of a blow, 16 | a ring by design |
| people come one look in 0.15 s | the rate of the game |
| 16 KB pieces of job data | a copy in steps costs nearly what one copy costs |
| voices of sounds: 104 and 32 in force | the library ends the least important one; peaks 32 and 10 in 117 runs. Not needed |
| kinds of characters asked for by name, 32 | 21 in every run, whatever the save: the list is made from the packs on the disc when the game starts (0x2C5A70), and a pack that is loaded later is already in it. Cannot be reached with the game's own data |
| draw commands, draws with hidden parts, index lists | peaks 1.46 of 5.24 MB, 0 of 1.05 MB, 0.73 of 8.39 MB in 117 runs. While a film plays the upper half of the commands' memory is the film's (2.48 MB are left), and little is drawn then. More means a larger pair of buffers at 0x1160E0 and both numbers in 0x116570. Not needed; look again when people or cars are raised |
| other places a thug keeps in mind when it chooses its cover 32 (0x2DBFF0), things kept with a time 32 (0x13B690), entries of the map display 16 (0x31E148), copies begun in one frame 64 (0x200F70) | all checked, the rest is left out; what they are is inferred, and they were never counted. Open |

**This port's own tables.** Fixed arrays in natives/spu and natives/main that are filled from the game's numbers were searched for their bounds (a
search, not a reading of every line): no array was found that is written without one, and a job or call with more goes to the translated code. In the engine nothing came near its cap in the long runs of four saves
(`[limits] at exit`). The city's tables for shaders (512), vertex layouts (64) and kinds (1,536) are never emptied: when one is full the game's own way draws the
rest and the log says `[city] FULL` once.
