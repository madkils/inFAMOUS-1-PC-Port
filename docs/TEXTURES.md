# Textures: what is made when, and what is prepared

What the PS3 did: a texture lies in the graphics memory as the disc has it, and the RSX reads it there. Nothing is ever "uploaded".
The PC needs its own copy of every texture (put in order, some formats converted), and so far made it in the frame that drew the
texture first.

## What the "uploads" of a session are

From the logs of four play runs (saves at 2, 29, 49 and 67 %, 25,000 to 34,000 frames each) and one long log of the 29 % save. The
line `[tex-prep]` counts what the draw engine makes and whether the driver had to make a new image for it.

| what | how many | of all | can it be prepared? |
|---|---|---|---|
| one small texture the game rewrites every frame | 1 a frame, 600 of 600 frames | 80 to 95 % | no, it is new every frame; about 22 KB |
| video: the logos at the start, televisions in the city | 3 a video frame (brightness and two colour planes) | 2 to 19 % | no |
| textures seen for the first time (images the driver had to make: a few more took over a released one) | 1,730 to 1,860 a session; 639 (52 MB) in the world's first frame, then 10 to 390 every 600 frames | about 5 % | yes |
| the same picture again | 3 taken back without an upload, none thrown out | about 0 | is already kept |

So a count that rises to 12,752 is the number of frames, not of textures. The rewritten one is very probably the water's normal map
(64x64, seven sizes, written by SPU job 200 every frame, natives/spu/jobmod_0308a0f1346d.c): size and rhythm fit, the address is not
compared yet. The `[textures] rewritten` line names it.

Since 2026-12-28 the waves are worked out 30 times a second at most and not at all for water in no view; the texture of a picture lies between the last two
(natives/main/water_steps.cpp, `PS3_PC_WATER`: 1 = on, 0 = the game's way, 2 = compared). It is still written, and so uploaded, in every picture that shows water.

What was to be repaired is therefore not the repetition but the moment: 639 textures in the first picture and up to 390 in 10 s of
play, all made while a frame waited for them.

What already works in this game: `PS3_TEX_RESIDENT` (a texture that leaves the cache stays in video memory, found again by its
contents) and `PS3_PRELOAD` (the archives in RAM). What did not: `PS3_PC_TEXPREP`, the converter on a background thread; it is fed by a
hook of the second game, so here it never got a texture.

## Where this game's textures come from

| address | what it does |
|---|---|
| 0x0009D0D8 / 0x0009C9C0 | the loader, once a frame until a deadline / until everything is in (loader+4 = 1). The loader is at [0x0076205C] |
| 0x000A84F8 | one step of a package (r3), by its state (byte +0xA8) |
| state 8, 0x000A7A58 | waits for all reads of the package and puts the addresses into its data |
| state 9, 0x000A7980 | waits for the SPUs that unpack it |
| state 10, 0x000A7778 | hands every entry of the package to its kind; kind 3 is a texture: 0x000A43A8 (package, entry) |
| state 12, 0x000A7720 | waits until the packages it needs are in ([package+180]); only later states make objects from it |
| 0x000A57C0 | the package goes; its textures' memory is freed by 0x0025C868 |

A texture is [[[entry+0xC]]]: +0x10 the hash of its name, +0xC the address of its 11 words as the RSX gets them (offset, format,
wrapping, control, channel order, filter, size, border, pitch). 0x00259B08 copies the same words into a material and changes only the
filter, wrapping and anisotropy, which do not matter for the picture.

So at 0x000A43A8 every texture of a package passes once, its pixels are complete, and no object that uses it exists yet.

## PS3_TEX_AHEAD (on by default, 0 = off)

The two addresses are new in titles/BCUS98119.hooks.txt, so the game module has to be built again. With an older module nothing is handed
over: the switch says "on", and `made ahead` stays 0.

1. Prepare. port/texture_ahead.cpp hands each texture to the draw engine at 0x000A43A8. A background thread converts it.
2. Wait. The package stays in state 12 until its textures are ready, as it does for a package it needs. With the clock running
   "ready" is uploaded; on a loading screen it is converted, and the upload follows at the next frame's end. Never longer than half a
   second, and not at all while the game itself waits for everything (loader+4 = 1).
3. Deliver. The draw thread uploads at the end of a frame, between two pictures: without a limit what came in on a loading screen,
   else 2 MB a frame (`PS3_TEX_AHEAD_FRAME_MB`) or a quarter of what is waiting, whichever is more. The upload goes through the same function as before, which compares the bytes in the
   game's memory with those converted: if they changed meanwhile, the converted copy is thrown away.

Kept by contents: besides the textures that left the cache, one whose place in the game's memory holds something else now is taken over by
the new address with the same contents, without an upload. If the game still has the same bytes at the old place and drew them in the last 1,800
frames, both places need their own, and the second is made (counted as `made before`). The limit for all of it is the card's: memory less 1.5 GB above 2 GB (4 GB
card: 2.5 GB; 8 GB: about 6.5 GB), a quarter up to 2 GB, less when the driver reports that memory runs short (vk_vram.inc). While it runs short nothing
is made ahead.

Still made at the draw: textures the game rewrites, video, textures in main memory and volumes (counted: `left to the draw`), and what
was not ready after half a second. There is no transfer queue in the Vulkan part yet: the copy itself runs on the graphics queue.

## Counting

Always, in the group "Textures" of the debug tool (F4) and of `PS3_STATS_LOG`:

| row | what it should be |
|---|---|
| made at a draw: new | near 0 with PS3_TEX_AHEAD=1; without it 639 in the world's first frame, then 10 to 390 every 600 frames |
| made at a draw: again | 0: the same contents made a second time |
| made at a draw: own pictures | button icons, texture packs |
| rewritten by the game | 1 a frame and 3 a video frame; stays |
| found in video memory | came back without an upload |
| made ahead / made ahead, never drawn | what the loader brought / what of it went without being drawn |
| left to the draw | loaded, but in main memory or a volume |
| packages kept back / kept back too long / not kept back | waited for their textures / longer than half a second (0) / more than 64 at once (0) |
| different textures, in use, kept, room for kept | levels: how many contents so far, MB |

`PS3_TEX_LOG=1` (or PS3_TEX_AHEAD=1) also writes a `[textures] frame N, last 600: ...` line with the same numbers every 600 frames, and up to four
lines `[textures] rewritten N times: graphics memory 0x..., format, size` with the places rewritten most.

engine/libs/video/tests/test_rsx_tex_ahead_win.py runs the draw engine without a game or a graphics card, with the switch off and on: the same pixels at every
draw, and what is made at the draws.

## What must not run full

| table | room | most used so far | when full |
|---|---|---|---|
| textures the draws can reach | 4,096 | 1,123 bound in one frame, about 1,850 in all | the longest unused goes to the kept ones; ahead only takes the place of what no draw used for 600 frames |
| kept textures | 6,144 and the card's budget | 6 | the oldest is let go |
| textures of all kinds in the Vulkan part | 16,383 | 1,884 | - |
| requests to the converter | 8,192 | - | counted as dropped in `[texprep]`, made at the draw |
| converted, not uploaded yet | 1,024 and 256 MB | - | the converter waits |
| packages kept back | 64 | - | the oldest is not kept back, counted |
| upload memory of a frame | 128 MB | 57 MB (the world's first frame) | the frame waits for the graphics card; ahead stays under 64 MB |

Nothing is allocated for it on the draw thread but the picture itself: the converted pixels are allocated and freed by the converter's thread, which starts
before the game does.
