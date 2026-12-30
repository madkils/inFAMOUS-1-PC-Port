# The sun's shadows: what the game does, what the PC does instead

## What the PS3 does, every frame

One depth map (0x0F340000, 1024x1024, read as DEPTH24_D8, outside it counts as lit) is cleared and drawn four times, and each
time read at once by a full screen pass that puts that part's light into the picture. The PS3 had no memory for four maps.

| pass | what | casters (saves 49 / 02 / 67) | size of the box |
|---|---|---|---|
| own view (object at `*0x906230`, set up by 0x257F90) | the figure near the camera, a perspective map of its own | 40 / 120 / 30 | - |
| cascade 1, 3 - 9.1 m | view `light+0x1F0[1]` | 240 / 700 / 290 | 19 m |
| cascade 2, 9.1 - 30 m | view `light+0x1F0[2]` | 1,540 / 1,870 / 2,070 | 70 m |
| cascade 3, 30 - 200 m | view `light+0x1F0[3]` | 6,630 / 6,010 / 7,460 | 390 m, 38 cm a texel |

(Highest numbers seen; counted from the lists the draw list jobs read, `work/jobrec*/ovl220`, item totals per view. For save 49
their sum is the 8,340 - 8,400 caster draws the engine's log has.) Cascade 0 (0 - 3 m) is left out while the figure has its own view
(0x254100). **The far cascade is three quarters of all casters.**

Settings at 0x789954: {float 20000 far end in cm, 4 cascades, 1024 texels}; the splits 300, 910, 3000 cm at 0x568338.

### In order

1. Main thread, inside the scene render 0x24B2B0: the sun's update 0x168750 -> **0x2579F8** (r3 light, r4 main view), for every cascade:
   - **0x257790** (r3 cascade view, r4 light, r5 main view, r9 texels) fits the box round this cascade's part of the camera's view
     (0x255F90): the light's matrix at view+0x130 (a copy at +0x180, its inverse at +0x1C0), the receivers' bounds in the map
     at +0xA50 / +0xA60 (-1..1), the planes of their outline as seen from the sun at +0x800 (a tree, nodes of 32 bytes in the array at
     +0x80C; inside: n.p >= d). Then **0x255D70** makes the matrix the readers use, +0xA10: camera position (main view +0x170) x +0x130 x bias.
     It is relative to the camera, so it has to be made anew in every frame, also for a kept map. 0x337540 makes the planes flat for the SPUs.
   - **0x2541E8** (r3 scene, r4 view, r5 light) kicks the view: every moving object adds itself (scene+0xB800, main thread, 0x114F60), then
     0x252538: one scene walk job (205) for each cell, the draw list jobs (220) for each material, and the pass goes on the list
     0x0B20D0 waits for and patches. The game itself leaves this call out when a cascade has no receivers.
2. While the main view's commands are written (0x0B1730), at each step of the light: 0x254B18 -> **0x254900** (r3 view): bind the map,
   scissor = the receivers' bounds, clear (0x197B60, only inside the scissor: outside is the pass before), **0x253CF8** = viewport and
   the casters' lists, unbind. The light's quad follows at once (0xC5190, reads view+0xA10).
3. Later in the frame materials with their own light read the last map with the same matrix (0xAA1F8, 0xAAB00).

## How far the sharp ones reach

`PS3_PC_SHADOW_RINGS=1` lets `PS3_SHADOW_DISTANCE` (F2 > Shadow distance, 1 to 3) work in this game: the splits at 0x568338 are multiplied by it, at 2 the
cascades end at 6, 18.2 and 60 m. 0x2579F8 reads the three numbers for every cascade of a frame (no other reader was found), and the fit of the box, the lists and the light's
quads follow from what it writes. The still maps notice the other box and start new ones. **Off when not set, until it is tested**: more ground in a cascade
means more casters in it, and nobody has counted them. (Tried once on 2026-12-28 at twice the reach: 3 % fewer pictures in that run, no difference seen where it was looked at.) Without the switch the row in the menu is grey.

## What the PC does: the far cascade is drawn 30 times a second at most

`engine/libs/game/inf1_shadowcache.c`, together with the still maps below. On when nothing is set; not yet looked at in motion.
`PS3_PC_SHADOW_FAR_HZ=<n>`: n maps a second at most (30, as often as on the PS3; 20 with "Far shadow detail: Reduced", which the level Low
sets, `PS3RECOMP_SHADOW_LOD` above 1; 0 = in every picture). `PS3_PC_SHADOW_CACHE=0`: off. `PS3_PC_SHADOW_CACHE=<n>`, n from 2 on: every n-th picture,
whatever the time, for tests. The drawing side is the shared `[shcache]` in `rsx_draw_engine.c`.

By the clock, not by pictures (`inf1_shadow_hold.h`): at 60 pictures a second every second one draws the map, at 144 every fifth, and a game that
runs at 30 to 50 draws it in every picture, as before. So a slow PC never sees far shadows move less often than its own pictures would at 30.

With the still maps a picture that draws the map lays the still casters and draws what moves on top (`inf1_shadowstill.c`, whose hooks come first
and hand on to this file); the copy its readers get is kept. In the pictures between, nothing is done for the far cascade: no walk, no lists, no
passes of its own, nothing laid. What the still maps do every other time (tiles ahead, older forms) goes by the maps drawn, not by pictures.

The host test `engine/libs/game/tests/test_shadow_hold.c` runs the hooks of both files over a made-up scene at 24 to 300 pictures a second: how many maps, how
old they get, that a picture between starts nothing, has the map's own matrix, and shows nothing the map was not made for. `PS3_PC_SHADOW_CACHE_KICK=1`
does the same in the game: all is drawn as without this, and only the readers get the kept map.

- A drawn frame: the box is the game's. The scissor and the planes are opened by a margin, so the map also holds what a moved
  camera sees next: 1.5 x (n - 1) x the movement of the last frame, n = the pictures a map lasts, 4 to 64 texels (`_TEXELS`), and 2 for the readers' filter. The
  whole view is kicked and listed, nothing of an older list is used. A word in the command stream says "keep the copy the readers get".
- A reused frame: the matrix of the kept map goes back into the view before 0x255D70, which then makes the readers' matrix from it and
  the camera's position of this frame. 0x2541E8 is left out. The pass itself runs, empty, with a word that says "readers get the
  kept copy".
- Drawn at once when: the camera or a corner of its view (200 m away) moved more than the margin over the map; the receivers reach
  more than 4 texels over the kept map's border (outside counts as lit); the sun turned; the light, the view or the camera is
  another one; the draw engine reports that it did not have the map.
- The decision never looks at command words or lists, so a word that changes every frame (the list numbers of `PS3_PC_GPUSKIN`) does
  not make a map "changed".

### What a reused frame leaves out

| step | where | left out |
|---|---|---|
| fit of the box, planes, bounds | 0x257790, 0x255F90, 0x337540 | no: says how far the camera moved |
| readers' matrix | 0x255D70 | no: relative to the camera |
| moving objects ask whether they are in the view, and add their parts | main thread, 0x114F60 -> 0x0B0880 for each entry of scene+0xB800 | yes |
| scene walk, a job 205 for each cell | 0x251490 -> 0x338680 | yes |
| sorting into groups, draw list jobs 220 | 0x0B1D28, 0x0B0ED0 -> 0x298A50 | yes |
| hidden parts, six jobs 211 | 0x0B2468 -> 0x2A49A0 -> 0x2A48A8 | yes |
| wait for these jobs, patching their lists in | 0x0B20D0 (looks only at views that were kicked) | yes |
| geometry jobs 202 of characters in the map | 0x14D858, called while a view's lists are written | yes |
| the pass: bind, clear, viewport | 0x254900, 0x2539B0 | no, but without a list |
| the same for cascades 1 and 2 and the figure's own view | | no: about 1,800 to 2,700 casters |

### Counts

Counters (`pc_stats.h`, group "Shadows"): views kept, casters not listed, jobs not started, objects not asked; and beside them casters
listed (far), jobs started (far), far maps drawn. Every ten seconds a line `[shcache]` with the reasons for drawing.

Without the still maps: the far cascade's work was all its casters in every frame. Now it is all its casters x (frames that draw it): 1/n while the
camera is slow, up to 1 while it turns. How far the view's far corner moves over the map, computed for a recorded camera of save 49, a
frame at 30 a second: running 0.5 texels, a car 1.5, turning 30 degrees a second 11, 90 degrees 34. Faster than the widest margin the
game's own frame is drawn, without a margin. So turning is what still costs, and the frame that draws the map costs what it did.

Checked without the game: in the recorded walks the five points (camera, four corners at 200 m) give the far view's planes to the
centimetre, but for the side where the game cuts off the first 30 m, so all the cascade shows lies between them; 13,895 random movements of up to 24 texels all stayed inside an outline
opened by as much as the camera had moved.

What is lost: things that move in the far part (30 - 200 m) have shadows that move 30 times a second (Low: 20). A car at 15 m/s is at most 25 to 45 cm ahead of
its shadow then, about one texel of the map.

## Still maps: only what is new or moves is drawn

Switch `PS3_PC_SHADOW_STILL=1` (far cascade), `2` (cascade 2 as well, the default), `0` (off). Own files (`engine/libs/game/inf1_shadowstill.c`; draw
engine: `rsx_shadow_still.inc`, `vk_shadow_still.inc`, `ps3emu/shadow_still.h`), so the version above stays as it is and is what this one falls
back to; without that one, the game's own way. Run in four saves, standing and playing, without a fault.

The kept map is laid into the frame's depth only inside the rectangle the game draws the cascade's casters in (its scissor, opened by 4 texels):
outside of it the depth stays as cleared, as it does without the kept maps (`PS3_PC_SHADOW_STILL_CUT=0`: the whole map). In the same way the depth is
turned into the bytes the game reads only where something was drawn since the clear (`PS3_VK_ZPART=0`: the whole map; docs/COST.md, "What the pauses are").

**Goal**: a frame costs its moving casters + the still ones that newly come into sight. No frame draws the whole map again, and none draws
more than the game would.

### What really moves

"Moving" is what changed its place against the last frame, compared number by number, never a type, a list or a flag. All the game's
things that *can* move hang in one cell (scene+0xB880+12) with the static cells. Entries of its shadow list with another matrix
in a later recorded frame:

| save | entries | that moved |
|---|---|---|
| 49 | about 900 | 109 to 134 |
| 02 | about 1,310 | 27 to 75 |
| 67 | about 880 | 89 to 121 |
| 29 | about 1,216 | 85 to 105 |

A thing's pieces can also hang on another joint than the entry's: 322 of 757 drawn pieces of the moving cell did (object+12 -> 4 x 4). So the
place compared is the entry's **and** that of every joint its casters hang on. Differences below 0.2 mm do not count.

In no other cell did one ever move. So nine of ten belong to the still ones. Characters come from another list (scene+0xB800), are
posed anew in every frame and are few (13 of 197 recorded pieces went to a shadow map): they are drawn every frame as ever.

### The still map

- The game snaps every cascade's box to whole texels of a grid that is fixed to the world (translation x 512 was a whole number in all 160
  recorded matrices), and its depth is the height in the world. So a map fixed to the world holds the very texels the game would draw, moved by
  whole texels and by one number in depth. The readers keep the game's own matrix and the game's own resolution.
- One map for each cascade and each of the two box sizes the game uses, 2048 x 2048 of the game's texels where the card has the memory (1536 or
  1152 else), addressed with wrap-around: scrolling moves nothing. It lies round the camera, not round today's window: 790 m for the far cascade,
  139 m for cascade 2, so that every direction the camera can turn to is in it. Heights are stored eight times as high as the game's box, so that a
  caster above today's box is there when the box moves up.
- Tiles of 64 x 64 texels. A tile is good, or lacks something. **A frame looks only at the tiles under what the cascade shows** (the outline
  of the camera's view as seen from the sun, the same planes the game culls with; its shadow walks have 4 or 6 planes and no
  hiding shapes). Turning back to a place already seen costs nothing.

### A frame

1. The moving cell's entries are compared with their copies: who moved, came, went.
2. The game fits the cascade's box as ever. Tiles under it that lack something: the still things over them are put into a private list (entries of 72 bytes,
   the walk's own format), nothing else. No such tile: nothing at all is started for still casters.
3. That list is walked and drawn with a view of its own, made and fitted by the game's own functions with the same arguments, so with the same
   matrix, moved by whole texels to the tiles in question (in the matrix: the geometry job throws away what is off the screen; the heights are the
   viewport's, because the draw list job moves some objects back by a part of the box). Its pass runs just before the cascade's (0x254900). A
   word at its end stores the result into the still map: the nearer depth stays, a tile to be made anew is cleared first.
   The view has no job manager of its own, since each takes one of SPURS's 16 workloads and the opening of a new game needs 15. Its jobs
   lie in the list of the cascade's manager, in front of the cascade's, with counters of their own; both start together (`walk_own`). Such a list
   has 432 places, up to 113 were used.
4. The cascade's own kick gets a list with the moving things only. Its pass begins with a word that lays the still map into the depth
   buffer; they are drawn on top.
5. In every other frame with little to do, up to four tiles nearest to the camera are made ahead, in the same way.

**The first map** is made beside the frames of the version above (or the game's), six tiles in each, and is used from the frame on in which nothing is
missing. The same happens when more than 60 % of the tiles in sight are missing (another place in the world): the game's own frame costs as much then. So no
frame costs more than the game's and a few tiles (six; twelve at most in the last one).

**What a thing draws** is found out by walking its commands as job 205 does, over the recorded lists: all 3,851 casters of save 49, 5,343 of 02,
2,642 of 67 and 6,060 of 29 came out the same, none more (77 others were not in the recordings).

**The numbers' way** (matrix moved by whole texels, heights stored and laid with another frame's box), worked out in 32 bits for the 96
recorded shadow matrices: at most 0.008 texels and 8e-7 of the depth away from the game's own.

**What a new row of tiles costs**, recorded views, casters over one row of tiles across the outline against all of the view's: far (24.7 m a
tile) 48 of 537, 99 of 820, 205 of 1,862, 92 of 864, 105 of 1,062: about one in ten, once every 24.7 m of way. Cascade 2 (4.4 m a tile): 12 to 22 %, once
every 4.4 m.

A still caster always goes the same way (walk 205, draw list 220, the same program and constants), once, into the still map. It is never drawn
a second time beside its kept copy, so two ways never have to agree in the last bit.

### What a frame of walking makes anew

Standing, a frame drew almost nothing; walking, about half of the game's own casters were drawn again. Three causes, and what is done
since (`PS3_PC_SHADOW_STILL_BLOCKS=0`: as before, to compare):

| cause | now |
|---|---|
| a tile that holds an older detail level of one thing was cleared and drawn with all that stands on it | only what is new is drawn on top. The older form goes when the tile's turn comes |
| one rectangle round all tiles of a frame: two tiles at opposite ends made everything between them | parts by kind (empty tiles; a thing is missing; an older form), each with its own rectangle |
| tiles made ahead lay all round the camera | up to four in one compact block, every second frame; the frames between take the block with the oldest form in sight |

At 60 pictures a second, two runs of 60 s in each save, casters drawn in % of what the game draws:

| save | far, before | far, now | cascade 2, before | cascade 2, now |
|---|---|---|---|---|
| 67 | 52 / 42 | 12 / 13 | 55 / 55 | 10 / 14 |
| 49 | 56 / 50 | 12 / 11 | 48 / 49 | 12 / 12 |
| 29 | 56 / 58 | 19 / 18 | 59 / 59 | 22 / 17 |
| 02 | 21 / 24 | 8 / 8 | 19 / 22 | 8 / 7 |

Before, the guard ("more than the game would have") had switched the kept maps off in three of these eight runs; now in none. What is left are mostly the older
forms, 170 to 380 casters a frame in the far cascade.

**Cascade 1** (3 - 9 m) can be kept too (`PS3_PC_SHADOW_STILL=3`): 30 to 66 casters instead of the game's 150 to 580. No difference in processor time could be
measured, and its maps want 64 MB of video memory each, so it stays off.

### How things enter and leave the still map

| event | where in the game | what happens |
|---|---|---|
| gets another place | 0x114250 (0x2527A8) writes the entry | taken out: its tiles are drawn anew; from now on on top |
| comes to rest | no other place for 90 frames (4 for a thing just seen for the first time) | drawn once, on top of what the tiles hold |
| enters or leaves the moving cell | 0x251DE0 -> 0x251BD0; 0x251398 | its slot appears or is empty in the comparison |
| breaks, gets another model | 0x251BD0 writes another node; parts switched off: words +0x18, +0x1C of its block | comparison; the guard below |
| streamed in, out | 0x250340 / 0x250230 mark the cell, 0x2520E0 makes its lists anew; the cell leaves the list | the cell's entries are compared (one in another slot is the same thing): new ones drawn once, tiles of lost ones anew |
| hidden, shown | 0x112188, 0x112178 (block byte 0), 0x112148, 0x112058 (object bit 6) | taken out; drawn once |
| other detail level, too far to be seen | the walk's distance tests | the same tests here, for each thing with the distance the camera has to travel before one can turn out differently; only then it is asked again. Its tiles hold both forms until they are drawn anew, two a frame (`PS3_PC_SHADOW_STILL_LATE=<tiles>`; 0: at once, to compare pictures) |
| the sun turns | light+0xB0, copied by 0x334D18 | the maps are of no use: the version above, until it stands still. Constant within every recording |
| a writer without a hook | | a guard asks every thing again in turns, 40 a frame, and compares 8 chunks of the static cells a frame |

### Falling back

- More casters drawn than the game would have (counted: draws of all things under the outline) over 600 frames: off, with a line in the log.
- The draw engine reports a map it did not have: the game's own way for 120 frames, then everything anew; five times: off.
- The walk of the game lists over 1.6 times what is counted here: something is not among the things found, off.
- The outline, the matrix, the scene's chain or a cell's list is not as described: the game's frame, or off, with a line in the log.

### Counters

Group "Shadows": still casters kept / newly drawn / taken out (each reason), moving casters, texels drawn anew, whole maps, casters the game would have
drawn beside casters drawn. `[shstill]` lines every ten seconds have the same and why a frame was not ours (`PS3_PC_SHADOW_STILL_LOG=0`: none).
What the game would have drawn is an estimate: the casters of all still things under the outline, times what the game's own lists and that
count had in common while the map was made.

### With the static city (native/city)

Its registry holds the same static things (0x250340). It could draw a tile's static things by itself; then step 2 only lists the still ones of the
moving cell. Not waited for. Both want hooks at 0x112188, 0x112178 and 0x112148.
