# The static city (PS3_PC_CITY)

A mesh, its material and its textures are registered with the graphics card once, when streaming brings them in. A compute
pass culls them and writes indirect draws; the CPU does nothing for them per frame. The drawing side is shared with the
other title (`engine/libs/video/pc_city.c`, `pc_city_cull.*`, `pc_city_vk.inc`); the side that reads the game is a file of
this title's own, `engine/libs/video/pc_city_src_inf1.c`.

## What a frame costs now

| | save 49 | save 02 |
|---|---|---|
| draws a frame | 9,900 to 11,500 | about 9,000 |
| of these into shadow maps | about 8,400 (one 1024x1024 map, cleared 4 times) | about 6,600 |

Each one is an item of the scene walk (job 205), a few commands of the draw list job (220) and a draw of the draw engine.
The draw thread is the limit there (7 % idle).

## How the game holds a static object

The scene is made of the same kind of byte code streams as in the other game, in an older, smaller form. "Other" = there,
but at another place or in another form; all of it read from this game's code (functions in brackets).

| thing | here | against the other game |
|---|---|---|
| scene | list of cells S+0 (next +0x98); moving things: a node inside the scene, S+12 | other; there per cell |
| cell | three streams of 28 bytes (picture, unused, shadow maps); static things +0x74, count +0x78 (0x2520E0) | other |
| thing ("instance") | model +0, entity +4, objects +0x20, group leader +0x28, own streams +0x30, instance block +0x70, joint +0x94, mobility +0x96 (1 = static) (0x112200, 0x250340) | same fields, all at other offsets |
| model | streams +0x38 + 8 * slot | other (+0x28) |
| matrix | entity's +0xF8 + 64 * (joint + 1), four columns | same rule |
| ops 0 to 14 | sizes 12 16 12 16 24 24 8 8 8 24 72 20 28 28 | same but 7, 9; 15 to 20 are not there |
| op 7, the item | {7, bucket, u16 pass mask << 13 \| object index, material EA} | other: there {bucket, entry index} |
| object | 32 bytes: flags +0, variation +1, gloss +2, fade +3, geometry +4, 3x4 +8, 4x4 +0xC, three colours +0x14 (job 220) | other: there a 16-byte entry |
| geometry | 112 bytes: triangles +4, box +0x10, origin +0x28, streams {EA, RSX offset} from +0x34, indices EA +0x4C, offset +0x50 | other: there 80 bytes, with a scale |
| material | block in the item: {word, 44 bytes a texture, constants, animations} | same form, one word less in front |
| class | table [0x906490] + 0x3C + 4 * (122 * slot + bucket) (0x259D50); its job words +0x80.. | other |
| vertex formats | class's kind (+8) +0x4C: {u16 attribute, u8 stride, u8 size and type}, count +0x50 (0x3D6130) | other |
| distances | 400 750 1500 3500 6000 12000 1000000, times [camera+0x2E0]+0x2A8; heights count 0.6 (0x251490) | same idea, other numbers |
| hide / show | byte 0 of the instance block (0x112188 / 0x112178); bit 6 of the object (its writers end in 0x112058, r3 the thing) | other |
| passes | slot 0 = picture (camera flags +0x284 bit 0), slot 2 = shadow maps (bits 1, 2) | same slots |

## What qualifies

An object of a thing with mobility 1 in a cell's static list, drawn with a class whose constants come from the object's
matrix, the view and the material (also its colours, gloss and fade, which are part of the material here). Of the recorded
draw list jobs that is:

- shadow maps: 97 % of the draws need nothing but view-projection x world, 1 % a texture for holes; 12 % are pushed back
  by 0.0015 w (object bit 5)
- picture: world + inverse with textures 65 %, the same with the object's colours 14 %, gloss 3 %, fade 4 %

Not taken (old path): split and fragment-patching classes (kind C, 9 %), a per-object eye, barriers, classes with a depth shift
of their own (pictures on walls, class +0x30), objects that must leave a record for the triangle jobs 202 and 211 (object bit 3,
or bit 4 with hidden parts), blended ones. See "What stays with the old path".

How many of the scene's items are static differs by place: 81 % of the items in the recorded walks of save 02, 85 and 37 %
in 67, 43 % in 49, 23 % in 29. The rest hangs in the scene's node of moving things (mobility 2: cars, people, and many
props that never move).

**Things that can move but stand still** join the city when their matrix has been the same for 120 pictures, and go back when it
changes (each time they do, they wait twice as long). 0x251DE0 and 0x251398 say who joins and leaves the node; the PC version of
0x114250, which copies a thing's matrix into the node, tells of one only when it is another one (0x2527A8 for the game's own
code). Parts on another joint than the thing's own (a parked car's doors and wheels) could move alone: those joints are compared once
a picture, one that does is remembered and its parts stay with the old path. A thing that starts to move is drawn
at its old place until the next generation, a picture or two. `PS3_PC_CITY_STILL=0` leaves them all with the old path. The work is
one look in a table for each thing that moves, 1/32 of the waiting ones a picture, and 64 bytes for each joint watched.

**Near models behind a switch** (ops 6 and 14): some near models hang on one of 128 switches, whether that part of the town is
loaded in detail; off = always the far one. The streams are read as the switches stand (a vector of the game's that 0x251490 gives
every walk job), and what asked a switch is read again when it changes. It leaves at once then: the near model may be unloaded next.

## What moves is worked out on the card

A material can have up to five animations (class +0x1E8 how many, +0x1EC which; their numbers are behind the block's constants). Job 220
works them out for each object it draws (`set_animations`). In the picture the city has them this way:

| animation | what it writes | how the city has it |
|---|---|---|
| 0, 1, 2 | a texture's offset that scrolls (with rests, on a grid, without rests) | from the clock, in the vertex program |
| 3 | two lines of a matrix: swing, zoom, shift | the same |
| 7 | the cell of a sheet that plays, at the object's own speed | the same |
| 8 | a colour: white, the game's fade, the game's colour | the same |
| 5, 9 | the cell of a sheet for the object's variation; 9 with the cell's size | a row of the material, fixed |
| 6 | the thing's three colours, weighted | a row of the material, fixed |
| 10 | three textures by the object's size class | learned with the material; the size class is a part of its name |
| 4 | one of four textures of the game's own | learned with the material, and watched (below) |

What goes by the clock costs the CPU nothing per object and nothing per material: the material's rows hold the animation's numbers as
they stand in the block, the vertex program (`CITY_HLSL_ANIM`, `pc_city_hlsl.h`) does the job's arithmetic with them, with the object's
variation and with the picture's clock. The clock is two rows {time, the sheets' time, the fade, 0} {the game's colour} behind the
class's own vertex constants. They are read from the camera's block (+0x51C to +0x528), the one the draw list jobs get, and go up
with the class: once for each class and picture. `tests/test_pc_city_anim_win.py` runs the shader's text as C++ against the job's own
functions, 200,000 random cases each, up to two hours on the clock. The offsets of a scroll differ by at most 0.0024 (0.0001 in the mean),
the numbers of a swing by at most 0.02 (0.0005), the cells of a sheet are the same: late in a long session the last bits of the clock are
as large. Up to 2 random cases in 1,000 sit on the very moment something jumps (a sheet's next cell, a grid's next step) and jump a picture
earlier or later. In 8 of the million the job itself jumps for one moment at the end of a round and the program does not.

Numbers the program could not work with (a step of 0 with a rest, a sheet without cells, a negative speed of a sheet), a register that
something else writes too and a texture unit named twice are refused, as "moves its texture" was before.

**Textures of the game's own** (animation 4): 0x0BD3D8 has four; every picture's camera block gets their records. A reset
(0x0BD4C8) empties them and an empty one gets a plain texture; the code that puts the real ones there was not found, so how often they change
is for a run to show. Each picture's walk compares the records with the last ones. When one is another texture, the
city leaves nothing out and draws nothing until the pictures from before are through the draw engine and the materials that name one
are forgotten, about seven pictures; they are learned again from the game's own draws. After eight changes in 7,200 pictures these
materials stay with the old path for good.

**Lights in the object's own space** (class +0x230): the camera's three light directions (+0x4C0) times the inverse of the object's matrix,
unit length, the first two times the class's factor (+0x2B8). Both are three rows of the class and the picture; the program has the
matrix anyway.

## Steps

`PS3_PC_CITY` (3 by default, 0 = off):

| value | what | state |
|---|---|---|
| 1 | register only. The walk (native job 205, in the game only, never in recordings) asks the registry about every item it lists and counts the answers. The picture is the game's | tested |
| 2 | the city is drawn in the picture on top of the game's own draws: the same picture, more work (a trial) | tested |
| 3 | the scene walk leaves the city's items out, so everything behind it has less to do | tested, the default |

"Tested" means: four saves, standing and playing, without a fault; standing, 3 gives the same picture as 2. With the second
place (class 57) it leaves out 2,279 / 1,670 / 1,572 / 1,571 parts a frame in saves 02 / 29 / 49 / 67 standing, for 52 to 62 calls.

**Letters behind the value** turn single parts off, `PS3_PC_CITY=3-agl`: a = textures that move or are swapped (all animations but 5), g = the place
behind group 3, l = lights in the object's own space. What a part had goes back to the old path. All three are built in and were played on
2026-12-27. Three classes of group 3 read a vertex constant that the game never sends and stay with the old path.

The shadow maps hold two thirds of all draws and are the simplest ones; they come after the picture.

**The city's place in the picture** (value 2 up): the picture's classes are drawn in groups (0x0B1730, table 0x78EF98: 1 = depths only,
2 = the picture, later ones read or blend with it). 0x0BA628, group 2's set-up, binds and clears the surface; the set-up of group 3
(0x0B8310) always runs right behind group 2's last class. The city is drawn there, so behind the game's own draws of the group.
Both hooks write a NO_OPERATION with 'CITY' and a number; the draw engine meets them in stream order. The first only keeps the
pass's stencil reference and polygon offset, the second draws. Only classes of groups 2 and 3 and class 57 may be the city's; a shape that group 1
draws as well stays with the game in both (its depth would have to be the same to the last bit). View and position come from
camera + 0x400 (+0x70, +0xB0), the block every draw list job gets.

**The place behind group 3.** Group 3 ("glow" in the code) is drawn right behind group 2, into the same picture and the same depths, with a
third colour target. It is as solid as group 2: its stencil test always passes and writes the object's value, as group 2's does. 0x0B8310
sets the three targets up; the city's hook there writes one more mark that only keeps the state. The city draws the group's kinds (`CITY_SHADER_GLOW`)
at a mark behind the draws of the group's last class. Which one that is stands in the sorted list 0x0B1730 works through (camera + 0x384), so
the mark is in front of group 4. The pipelines are learned for three targets. The mark has the first one's view and generation, but no
depth pyramid: these are few parts, the frustum and the distances are enough.

**The last place.** Class 57 is the only one of group 11, behind the resolves of groups 8 and 9, and is as solid as group 2 (no blending,
writes depth, no stencil test): up to 1,400 visible parts a picture. The city draws it at a mark of its own, right behind the game's draws of the
class: same view, same generation, only the kinds marked `CITY_SHADER_LATE`, which the other marks leave out. A picture whose further mark
never came while the city holds something for it is reported; after three nothing is left out any more. The other later
groups blend (8, 9, 10, 15, 21) or read what is there, and stay with the game. The depth-first draws belong to the first mark alone: their
pipelines are made for its targets.

**The pixel programs' constants** belong to the class and the picture, not to the material: 0x25E418 empties class +0x24, then the
class's own method (+0x14) writes this camera's into a copy of the program (or into a block, docs/MATERIALS.md). That is why the
city's place is behind the classes. The hook there takes each class's rows from its copy, and they go to the card in one update of
at most 64 KB in front of the city's draws; all materials of a class share them. This grows with the number of classes (about a
hundred), not with the number of objects. With value 3 a class whose last object the walk left out would not be begun any more:
0x0B1470 takes empty classes out. The hook there keeps those the city draws; they are begun and draw nothing. A record of that list is
{class, lamp, .., first group}. One with a lamp is a pass of the game's own for that lamp, and its set-up (0x254B18) draws the lamp's shadow map
first. It must never be kept: its lamp may be gone. A lookup by eight bits of the class's address did that now and then; at the opening's
change of scene the game then drew the shadow view of a deleted lamp, found its memory damaged and called `exit(1)`.

The same method also sends **vertex constants** of the class's own (sun, eye, fog, ..). There are two dozen such methods, so they are
not told apart: a register the vertex program reads and nothing of the object's or the material's fills is the class's (`CITY_C_CLASS`),
and its value is read from the commands between the class's begin (0x25E418) and its draw (0x260C10). They lie in front of the class's
pixel rows. No material of a class is learned before they came once; a register nobody sends is named in the log.

**Learning a material**: the native draw list job (220) writes 'CITL' and the material's number in front of the first draw that has it,
in the game only. The draw engine drops the number when that draw is dropped, so no other draw can answer for it.

**The same depth in both paths.** The SPU truncates and fuses its multiply-adds, a vertex program rounds to nearest and does not.
Two surfaces close behind each other, one drawn by each path, would show through each other far away. In a picture the
city draws in, job 220 therefore makes world and view-projection as the city makes them, operation by operation (`city_axes`,
`city_place`, `city_viewproj`). A model of both orders over 4,000 random places: 0 matrices differ; with the SPU's rounding all
4,000 do. Only job 220's draws have it: what other jobs draw (skinned things) keeps the SPU's.

**What a frame leaves out** (value 3) is decided once per camera, in front of its walk (0x251490): a generation of the registry.
The walk's jobs find it by the two words the game gives them, camera and number of the walk (0x906220 + 1, kept at camera
+0x8B8), and the city's place in that camera's picture draws the same generation. If the buffer has no room for the place, the
game's own function makes some (0x3AA4C0). A walk that left something out and got no place is said in the log; after three
nothing is left out any more.

**"Static" is compared, not believed**: the guard compares the object, both its matrices, its material and the first bytes of its
shape with what they were. What changed is read again, what changed more than eight times stays with the old path.

With value 2 the log says "the city was drawn whole; from now on the game leaves it out" when the trial has worked: the game leaves
nothing out before value 3.

**An item's name** in the registry: object EA, the low five bits of the bucket mixed in, the pass on top
(`pc_city1_item`, `engine/include/ps3emu/pc_city_inf1.h`). No two objects begin in the same 32 bytes. An object listed twice
with the same five bits in one pass is refused ("listed twice").

## What value 3 takes from the main thread, and what not

The main thread does nothing for a single static object. It works per cell (0x251490: a walk job each; 0x2520E0: a cell's stream,
only when it changed) and per class (0xB0ED0: draw list jobs; 0x25E418, 0x260C10, 0x25CF00: set-up and draw).

| step | with value 3 |
|---|---|
| job 205 lists the item (op 7) | skipped for each item the city owns |
| job 220 makes its matrices, constants, commands; the engine reads them and draws | skipped with it |
| 0xB0ED0 kicks 1 + 8 w / (W + 64) jobs a class | fewer by itself: w is what the class's jobs drew the frame before |
| 0x25E418, 0x260C10 for a class with nothing left in it | done, for its constants; it has no parts to draw |
| 0xB0ED0's first job of each of the 120 classes | not skipped: whether a class is empty is known only after the walk |
| 0x251490's walk job for each cell | not skipped: a cell also holds items the city refused, and the shadow maps' |
| 0x27FDF0, 0x3243F8, 0x287058 (lists of things to update) | not touched: game state |

A walk writes nothing but its lists, and objects whose draw is recorded for the game (bits 3 and 4) are refused, so nothing the
game reads later is missing.

## What stays with the old path

The log's line `left to the old path` counts everything that is **registered**, near or far, seen or not. What costs a frame is what the walk
meets: `PS3_STATS_LOG` has the rows for that. Save 67, standing, before the three parts above (573 of its visible parts were refused):

| reason | registered | visible | what it means | now |
|---|---|---|---|---|
| moves its texture | 2,879 | 127 | the class has an animation that writes something | all but group 15 (blended): about 102 of 127 |
| split | 2,288 | 42 | class +0x88: every job of the class reads the whole list and draws the objects of its own part | stays: groups 5 and 6 come after the picture's surface was put away and have a set-up and an order of their own |
| patched per object | 2,111 | 248 | class +0x85: job 220 writes the material's numbers into the pixel program (lamps, groups 8, 9, 10, 21) | stays: blended, in the game's order, and they read the picture's depth |
| drawn at another place | 1,534 | 57 | the class is not of group 2 | group 3 is taken: all 57 |
| distances round several centres | 920 | 42 | its conditions are not one range round one point | stays: a record has one centre and one range |
| lights of its own | 480 | 44 | class +0x230 | taken: all 44 |

The "now" column is what the code should take by these counts, not a measurement.

## How to compare the pictures

Counts cannot show a missing object. In one place, with the game paused:

1. value 0 against value 3: any difference is a hole, a wrong material or a wrong order.
2. value 0 against value 2: the city lies on the game's own draws at the same depth, so a difference is a wrong constant, texture or
   order. With `PS3_PC_CITY_SHOW=1` all it draws is red. MSAA has to be off for the city to draw at all (or `PS3_PC_CITY_MSAA=1`).
3. value 3 with `PS3_PC_CITY_SHOW=1`: what the city draws has no green and no blue of its own.

## What is made when

- **When streaming links a thing into a cell** (0x250340): its items are read, its geometry is converted and sent to the card, its
  materials and records are made. All of it on a worker, for the whole cell, whether it is looked at or not.
- **When the game changes something**: a thing hidden or shown (0x112188 / 0x112178), an object hidden (0x112148), pieces hidden or shown (0x112058: what breaks, lamps on and off, scripts), a lamp's fade over (0x16C838): read again.
  Writers without a hook (colours, fade) are found by a guard that compares every item about once in two seconds.
- **At first sight, still**: a material's pipeline and textures. They are taken from the game's first draw of the material, because
  only the draw engine knows which translated programs and texture handles belong to it. Until then its objects stay with the
  old path ("waiting for a first draw"). Making them ahead needs the texture cache to make a texture from its descriptor
  alone; that belongs together with the work on textures and is not done here.
- **Before play**: the culling's programs when the device is made; the drawing programs from their recipes (`city.rcp`), which are
  written while this game runs with the city on. Until a list for this game is shipped, a new player's first run makes them in play.

## Counters

`PS3_STATS_LOG=<frames>`, group "City". n is the number of items; what should not grow with it is the CPU's work.

- `picture, items visible` / `shadows, items visible`: what the scene walk met
- `picture, ready for the city` / `waiting for a first draw` / `not registered (moves)`, and one row for each reason an item stays
  with the old path; the same for `shadows`
- `things read`, `items read`, `items read again`, `materials learned from a draw`, `bytes sent to the card`: 0 in a frame in which
  nothing streams in and nothing changes
- `picture, left out: the city's`: items the walk did not list (value 3)
- `picture, the city's: behind group 3` / `a texture that moves` / `a texture the game swaps` / `a texture or colour by the object's kind` / `lights in its
  own space`: how many of those it has by one of the newer ways (one item can be in more than one row)
- `pictures without the city, a texture was swapped`: 0 but for a few pictures each time the game sets another one
- `picture, classes the game draws`, `picture, draw list jobs`: the main thread's n for the picture, to compare between the values
- `city pieces drawn`, `city draw calls`: objects and batches the city drew
- `classes' constants sent`: classes that brought their constants with the picture; `classes not begun`: ones that kept their last
  (0 is right)
- the log has the same for everything registered, visible or not (`[city] picture: ... left to the old path: ...`), a line `of the registered
  ones` for the newer ways, and once for each class with animations or lights which ones it has and what became of it
