# The size the picture is drawn at

The game draws 1280x720. `PS3RECOMP_RENDER_SCALE` (1 to 4 in twelfths; 1.5 = 1080p, 2 = 1440p, 3 = 4K) makes its screen targets larger. This page
says which targets the game has, what scales, and what of the engine's upscaling holds for this game. Read from the program and from logs; what
only a run can show is marked.

## The targets

Made by 0xB91F0 (sizes from the screen's width W and height H), bound and unbound as a stack (0x197BD0 push, 0x196558 pop). The passes stand in
the group table 0x78EF98 that 0xB1730 walks. The bottom of the stack is
the display buffer (0xAAB00, the frame's start; that it is this buffer is read from the order of the calls, a run has to show it).

| target | size | scales | why |
|---|---|---|---|
| display buffers (0x013B0000, 0x01734000), scene colour and its depth (0x01010000) | W x H | yes | `vk_res_fits`: up to 1280x720 and not on the kept list |
| glow and depth-of-field chain | 1280x180, 320x180 (two), 160x90 (two) | no | the engine's kept list has these sizes already; the blur's width is in texels |
| exposure | 1x1 (two) | in name only | a pass of its own over the 160x90 picture |
| particles, colour and depth | 512x288 (0x01AB8000; depth in the shadow map's memory, 0x0F340000) | yes | with the picture, times `PS3RECOMP_FX_RES` |
| shadow maps | 1024x1024 | no | `PS3RECOMP_SHADOW_RES` alone |
| 256x256 (0x021C0000) | 256x256 | yes | the minimap (a guess from its size and place in the frame) |

The depth for the particles is a screen pass (group 18, 0xB9F28) into the memory of a shadow map. The map itself does not scale, so that pass drew a
large rectangle into a small image and was read back at the wrong size: smoke and fire would have been cut off by walls that are not there.
`PS3_VK_ZRES` (on; 0 = as before) keeps the scale such a pass was drawn at with the depth buffer, for every reader, and gives it a larger image
when the pass does not fit. It ends when the buffer is cleared as a shadow map again.

No pixel program of the 290 known ones reads its own place on the screen (WPOS) or derivatives. Their texel steps come as constants for 1280x720, which
on a larger picture means the same share of the screen, as wanted.

## Where the HUD begins

One full-screen pass puts the frame together (0xBCAB8, called by 0xBE968: scene, particles, glow, grain), pixel program `56b69a2acc7664b4`, into the display
buffer; what follows is HUD and text. `port/picture.cpp` tells the engine (`PS3_ASPECT_HUD_AFTER`; `PS3_PC_COMPOSITE=0` = not told). With it

- smoothing and sharpening run at that pass and leave the HUD alone. At 720p that is one more copy of the picture a frame than smoothing on the way to the window;
- `PS3RECOMP_UPSCALE_MODE` and `PS3_PC_DRS` enlarge the picture there and draw the HUD at the window's size.

Without an upscaler the HUD's text is drawn at the size of the picture, so it is as sharp as the picture is large.

Movies, menus and loading screens have no such pass: they are drawn at the size in effect and fitted to the window once. The dynamic size goes back to
the setting after half a second of such frames. An upscaler that draws less than 720p shows movies with less than 720p, too.

## Upscalers

FSR 1 needs nothing of the game. DLSS, DLAA, FSR 2 / 3 and temporal SMAA put several frames together, so they need the camera of this and the last frame, a
small shift of the picture that is another one in each frame (the jitter), and to know what moved by itself. All of it is off until the player picks one of
them in the menu, or by `PS3RECOMP_UPSCALE_MODE` (`100` = DLAA / native, `ultra`, `quality`, `balanced`, `performance`) with `PS3RECOMP_UPSCALER`
(`auto`, `fsr1`, `fsr3`, `dlss`), or `PS3RECOMP_AA=smaat`. Looked at on 2026-12-27 in saves 29 and 67, standing
and running (RTX 2070 SUPER, 1080p): a sharp HUD, thin wires whole, no trail behind Cole; FSR at half the size leaves his outline a little rough.

**The camera.** `port/camera_view.cpp` stands where the commands of a view begin (0x0B1470) and puts a mark into them; the draw engine takes the camera
that belongs to the mark with the first scene draw behind it (`ps3emu/title_camera.h`). Of the view it reads +0x470 (place minus eye to clip space), +0x4B0
the eye, +0x288 / +0x28C near and far, +0x2A0 / +0x2A4 the tangents. A new history begins where the game says that the view does not go on from where it was
(0x3321B8, with 1), where the numbers say so (less than half of the picture left after a turn, or 5 m in a frame), after a picture without a scene (a menu, a loading screen), after a load and
after pictures that were not made with the method (`PS3RECOMP_UP_GAP_RESET=0`: not then). DLSS and FSR 3 are told the time between two pictures in milliseconds from a fine clock, FSR 3 also how
many units a metre has (`PS3_UP_METER`, here 100).

**The jitter** goes into every draw at the picture's size with a depth test, whichever way it is drawn: translated programs, the city, people, sky, decals. Not into
shadow maps, the glow chain, the minimap, the HUD and movies. The particles' own smaller target gets it too (`PS3_UP_FX_JITTER=512x288`, `0` = not): its depth is
made of the jittered scene's, and where the mask tells an upscaler to trust the last frames less, smoke would tremble against the scene by up to half a pixel.
With the scene first (below) nothing would take the jitter out of the layer again, so there it goes without (`PS3_UP_FX_JITTER_AFTER=1`: with it, as before).

**The depth.** The composite is drawn into the display buffer, which has no depth buffer. So the engine names the one of the scene's first draw. The
composite's program reads the scene from texture unit 1 and the particles' layer from unit 2 (`PS3_UP_FX_UNITS=2,1`).

**What has motion vectors:**

| | from | switch, 0 = the camera's only |
|---|---|---|
| everything that stands still | the camera and the depth | `PS3_PC_CAMERA` (0 = no temporal method at all) |
| people | their bones now and a frame ago, each piece drawn once more into the vectors | `PS3_PC_SKIN_MV` |
| their pieces without bones | the matrix that puts them in their place, now and a frame ago, the same way | `PS3_PC_PLACE_MV` |
| cars, crates, doors, trains: what the draw list job draws with a matrix of its own | the matrix now and a frame ago, for the pixels whose depth lies in the thing's box; 512 a picture, the smallest on the screen go without | `PS3_PC_MOVER_MV` |
| debris that flies (chips of stone, wood, glass) | the place from before the job's step, which the job lays in front of the pieces' matrices; a box for each of the first 64 of a cloud that moved by about half a pixel or more. How they tumble is not in it. Not seen in the game yet | `PS3_PC_DEBRIS_MV` |
| smoke, lightning, fire | none: where the particles' layer covers or lights the picture strongly the upscalers trust the last frames less | `PS3RECOMP_UP_REACT_FX=<by its alpha>,<by its light>`; `1,0` = by the alpha alone |
| light that comes and goes, wherever it is drawn | none: a pixel brighter than all around its place in the last frame, or the other way round, is treated the same way (FSR 2 / 3) | `PS3RECOMP_UP_REACT_LIGHT`; how far for all light: `PS3RECOMP_UP_REACT_MAX` (0 to 1), how soon: `PS3RECOMP_UP_REACT_RAMP` |

**The same thing as in the last picture?** A mover's name is its object's place in the memory, which the next object may get; a person's pieces have no name, so the nearest with
the same mesh is taken. What got farther than 90 m/s allow in the time of a picture was put there or is somebody else and keeps the camera's vectors for one picture: 3 m at 30
pictures a second, 1.5 m at 60, 1 m from 90 on (`engine/libs/video/same_reach.h`; `PS3_PC_SAME_SPEED=<m/s>`, 0 = 3 m always, as it was).

**Things that stand still while their texture moves** (signs, screens, what scrolls or plays a sheet of pictures) have the vectors of something that stands still, so the
upscalers lay the texture's old places over the new one. `PS3_PC_MOVING_TEX=<0 to 1>` puts them into the same mask, so strongly; 0, the default, does not (written on
2026-12-28, not seen in the game yet). Which they are is known by the class of the material: its animations 0 to 3 and 7 (docs/CITY.md). The draw list job and
the city write a bit more into the stencil for them (0x40, `TITLE_STENCIL_SLIDES`), where the game writes each object's own value anyway; the game's tests read the
bits below it. A material of such a class that happens to stand still is in the mask, too, and is smoothed less. Not in it: what is drawn without a stencil value of its own.
The game's write mask lets only its own three bits into the buffer, so until 2026-12-28 this bit never got there and the switch did nothing:
`PS3RECOMP_STENCIL_MARKS=<all bits of this kind>,<those that every solid draw writes>`, set from the switches, lets it in.

**Televisions, and textures the game writes anew again and again**: `PS3_PC_FILM_MASK=<0 to 1>`, 0 = not (the default: not seen in the game yet), 0.6 is the value to try. They are
known by what they are drawn with, not by the material: `engine/libs/video/rsx_film_seen.inc` stands between the draw engine and Vulkan, sees which draws bind a
film's picture (or a texture that was written twice within 60 frames) and adds the same bit 0x40 to their stencil value. The share is the larger one of this switch and
`PS3_PC_MOVING_TEX`. Not in it: televisions the static city draws, and draws without a stencil value. Every 1800 pictures the log says how many draws had the bit (`[tv] marked`).

**Water** has a bit (0x20, `TITLE_STENCIL_WATER`) and a switch of its own: `PS3_PC_WATER_MASK=<0 to 1>`, 0.5 by default, 0 = not marked. Its surface is flat and stands
still, so the camera's vectors are right for it, but its waves are a small texture (64x64, two channels) that the CPU makes anew for each picture, and what it mirrors
runs over it. The main thread draws it, neither the draw list job nor the city: some kinds of material put what is seen in the water and the lamps on it into a picture
of its own, one lays that into the scene, behind all solid things and without a stencil value. `natives/main/draw_materials.cpp` writes the bit with that last one.
The game clears the scene's depth without its stencil; the first clear behind the composite takes the stencil along now, or the water would still be marked a picture later.
It needs `PS3_PC_MOVER_MV` (on), whose question for a temporal method it shares. Not seen in the game yet; fountains are particles and in the mask by their layer.

Temporal SMAA has no such mask; it reads the same bits and takes at least that share of the new picture there (`PS3RECOMP_SMAAT_SLIDES`, and for the upscalers
`PS3RECOMP_UP_FSR2_REACT`: `<bits>,<share>[,<other bits>,<their share>]`, both set from the two switches).
The error in `tools/upscale_lab.py`, running text / water, by the switch's value (temporal SMAA: 0, 0.5, 0.9):

| | 0 | 0.3 | 0.6 | 0.9 |
|---|---|---|---|---|
| FSR 2, Quality | 9.2 / 11.5 | 8.9 / 9.2 | 8.4 / 7.0 | 7.4 / 5.5 |
| FSR 3.1, Quality | 8.4 / 9.2 | 7.8 / 8.2 | 7.2 / 6.3 | 6.0 / 4.6 |
| FSR 3.1, native | 5.7 / 6.9 | 5.2 / 6.3 | 4.7 / 4.8 | 3.8 / 3.8 |
| temporal SMAA | 5.1 / 8.7 | | 4.8 / 3.4 (0.5) | 4.1 / 2.2 |

No other column gets worse. What the lab does not show is how much a marked thing trembles that stands still, so the switch for signs stays off until that was looked at; 0.6
is the value to try. Water never stands still, so it is on, at a middle value: far away its waves may glitter more. DLSS has 6.6 / 6.1 at Quality and does not read the mask.

DLSS is not told about smoke and light: its model K, which this port uses nearly everywhere, does not read such a mask (the pictures are the same to the last bit), so
none is made for it. Nor does M, which NVIDIA's library takes for Performance on an RTX 40 and later, nor L (Ultra Performance): NVIDIA's guide says since 310.4 that only the old model F does.
`PS3RECOMP_UP_DLSS_MASK=1` / `0` = always / never.
What helps DLSS with smoke and lightning is the scene first (below): they are then not in its picture at all.
**Lightning that is drawn into the scene itself** (which of the game's effects are: `PS3_PC_FX_WHERE=1`) stays in it. For that DLSS can be told by the vectors:
`PS3RECOMP_UP_DLSS_NEW=<0.9 to 1>` gives the pixels where a light has just come or gone a vector that ends a quarter of a picture beyond the side, where there is no last
picture, from that strong a mark on (0.93: 0.37 brighter than all around it before). AMD's upscalers drop the history of such a pixel by their source; NVIDIA's guide
neither forbids it nor promises anything, but every turn of the camera makes such vectors at the side. Off by default, not measured yet: the lab's
`--sweep new=0,0.91,0.93,0.97` decides. FSR 2 / 3 have the mask for this and temporal SMAA sees a flash by itself (vk_smaat.inc).
AMD's own dials of FSR 3: `PS3RECOMP_FFX_TUNE=<velocity|reactive|shading|added|disocclusion>=<value>[,...]`, none is set.

On Intel's cards, and on every card without `VK_EXT_vertex_input_dynamic_state`, the general conversion of vertices on the card stays off. People need only a part
of it, which is done without that extension there, so they are skinned by the card and have their vectors like everywhere else. `PS3_PC_RAW_PEOPLE=0`: the jobs skin
them on such a card, with the camera's vectors; `=1`: that way on any card, to try it.

Nothing in this game is moved by a vertex program: none of those looked at (363 different ones of the game's shader file, 71 of a run) moves its vertices by the time.
Plants stand still, so the camera's vectors are right for them; there is no simulated cloth, and what hangs or swings on people are joints, so it has the bones' vectors.

None at all, so the camera's: moving textures, people whose pieces the job still puts together itself, shadows that move over the ground, things with a box larger than 15 m from its middle, and the first picture or two of anything that comes into view. The
people's last bones are found by the mesh and the nearest first bone (`vk_skin_match.h`); two alike who pass through each other may swap for a frame. The part
of the street that sticks into a car's box moves with the car. A thing that the game moves less often than pictures are drawn has no motion in the pictures between (the job sends a number for the
matrix it had and for the one it has, so a lost picture is noticed). A thing is known by its place in the memory; if another one gets that place at once, near by, it would
have the first one's way for a picture: a box with an edge more than half as long again is taken for another thing (`PS3_PC_MOVER_SAME=0`: not looked at). Temporal SMAA treats what has motion of its own like people (`PS3RECOMP_SMAAT_OWN=0`: not).

**When the history starts anew:** after a camera cut (the game says it, or a turn that leaves less than half of the picture, or more than 5 m from one picture to the next), after pictures without a scene
(menus that cover it, loading), after a frame that no temporal method took, after a scene whose composite never came (`PS3RECOMP_UP_GAP_RESET=0`: not after these two), after a change of the settings, and with every step of the dynamic size, except for FSR 3:
it is made for a size that changes, so it goes on (`PS3RECOMP_UP_DRS_KEEP=0`: it starts anew as well).

**The scene first** (`PS3RECOMP_UP_SCENE_FIRST=1`, off: written on 2026-12-28, measured in the lab, not seen in the game yet). The pass that puts the frame together reads all its parts as
textures: the scene (unit 1, a target of its own, eight bits a colour, so nothing about HDR has to be told to anybody), the particles' layer (2), the glow (3), the grain (4) and the heat's
distortion (0). It moves the place it reads by the distortion, takes scene x (1 - a) + layer + glow, then a tone curve with the grain and a little less colour. As it is, the
upscaler gets the finished result, with thin bright lightning in it that is new in every frame and has no vectors. With the switch the scene alone goes through the upscaler when that pass is about to
be drawn, and the pass itself is drawn at the window's size, reading the large scene. What is in the layer, the glow, the grain and the distortion then cannot smear or go missing. It holds for DLSS, FSR 1, 2
and 3, the dynamic size and temporal SMAA (that one works in place), for every shape of the window, and changes with the next frame while playing. Without any of them nothing is different.

- It costs that pass at the window's size instead of the picture's, and one more image of the window's size (4K: 33 MB, and about 0.25 ms on an RTX 2070, an estimate).
- The error in the lab, smoke / light / what has just gone, the old order and then the scene first: DLSS Quality 3.1 / 14.0 / 4.6 and 1.7 / 11.1 / 2.5, DLAA 2.7 / 7.7 / 2.9 and 1.5 / 5.6 / 2.0,
  FSR 3.1 Quality 3.2 / 12.7 / 5.2 and 2.5 / 11.7 / 3.7, temporal SMAA 2.5 / 6.8 / 3.1 and 1.8 / 5.7 / 2.2. With the jitter left in the layer light is worse by about 2.
- What an effect gains depends on where the game's data put it: into the layer or into the scene itself. `PS3_PC_FX_WHERE=1` writes every 600 frames which kind of effect (arcs, sparks, particles, decals,
  pieces) went into which buffer: `draw_to_particle_buffer` gains, `draw_to_light_buffer` is the scene and does not.
- The layer keeps its size, 0.4 of the picture's, and is stretched to the window. `PS3RECOMP_FX_RES=1.5` gives it at Quality about the detail that it has without an upscaler, for more than twice the smoke to fill.
- To look at: the edges of smoke behind an outline while standing. The layer is cut off by the scene's depth, which has the jitter, and nothing smooths the layer over time any more.
- When the pass does not read a scene of the picture's size and format, or there is no memory for the image, the old order runs and the log says so (`[up] the scene first: ...`).

**What it costs**, only while such a method runs: one pass over the picture for the vectors; the people's pieces drawn once more without textures; a small
rectangle for each moving thing (512 at most); on the processor about 15 ns for each object the draw list jobs draw, spread over them, a hook and 12 bytes of
commands a picture, 104 bytes for each moving thing.

Measured on 2026-12-27, save 67 standing, no frame limit, one run at a time, RTX 2070 SUPER, the graphics card's milliseconds a frame:

| drawn at | 1920x1080 window | 2560x1440 window |
|---|---|---|
| 720p, no upscaler | 2.9 to 3.3 | |
| the window's size, no upscaler | 4.2 to 4.3 | 6.1 |
| temporal SMAA at 720p | 3.9 | |
| FSR 1, Quality | 3.6 | |
| FSR 3.1: native / Quality / Performance | 5.8 / 4.5 / 4.1 | - / 6.5 / 5.4 |
| DLSS: DLAA / Quality / Performance | 6.5 / 5.5 / 5.4 | - / 7.9 / 7.4 |

This game's picture is so cheap that DLSS and FSR 3.1 take about what the smaller picture saves: on this card they are for the look, FSR 1 and the dynamic
resolution are for the speed. For Performance NVIDIA's library takes a later model by itself (M), 6.6 ms here; cards before the RTX 40 get the one of the
other modes (K) instead (`PS3RECOMP_DLSS_PRESET=<letter>`, `0` = the library's choice).

**To measure it without the game:** `tools/upscale_lab.py` runs the same passes, NVIDIA's and AMD's libraries included, over a computed street and prints how far each method is from the truth: on what
stands, on what moves, behind it, on wires, smoke and lightning, in a fast turn and after a cut. `--selftest` puts faults in to see that the numbers show them,
`--sweep mask=0.5,0.7,0.9,1` tries the values of one setting and says which is best, `--order` holds the particles' layer before the upscaler against the layer after it. The game's side (which draws
have a jitter, what has vectors, when a cut is seen) is not in it: for that the game has to run.

**To look at it:** `PS3RECOMP_UP_MV_DEBUG=2` shows the vectors, `=1` what they get wrong (red), `=3` the depth they are made from. `PS3RECOMP_UP_CAMLOG=1` writes a line for
each picture's camera. Tests without the game: `test_title_camera_win.py`, `test_pc_skin_motion_win.py`, `test_skin_match.c` (engine/libs/video/tests), `port/tests/test_camera_view.cpp`.

### The libraries

FSR 1 and FSR 2.2 are in the engine. The others belong to their makers, are not in this repository, and nothing is missing without them but their entry in "Auto".
`tools/rebuild.py` looks for them in the `deps` folder, or where `config.local.json` says:

| | folder (`config.local.json`) | needed to build | beside the program |
|---|---|---|---|
| NVIDIA DLSS SDK 310.x | `dlss` in deps (`"dlss"`) | `include/`, `lib/win/nvsdk_ngx_khr_s.lib` | `nvngx_dlss.dll` (59 MB), its licence as `nvngx_dlss_LICENSE.txt` |
| AMD FidelityFX SDK 2.4.0 | `fidelityfx-sdk-2.4.0` in deps (`"fidelityfx"`) | `Kits/FidelityFX/api/include`, `Kits/FidelityFX/upscalers/include` | `amd_fidelityfx_loader_vk.dll`, `amd_fidelityfx_upscaler_vk.dll` (36 MB), `amd_fidelityfx_LICENSE.md` |

The build copies the files in the last column. NVIDIA's licence lets the DLL go out as part of an application only, under terms at least as strict as its own, and
asks for a credit with NVIDIA's mark on the splash screen, in the about box and in the credits; the SDK may not come under an open source licence. AMD's lets the
DLLs go out in binary form with its notice. Read both before a release. Setup asks the player, with links to both licences, and on a yes `tools/fetch_tools.py --upscalers` fetches the files in this
table (96 MB) from the makers' own repositories on GitHub at one fixed version, each checked by its SHA-256 (`tools/upscalers.json`). On a no, or when the
servers do not answer, the game is built without them. "Auto" takes DLSS where NVIDIA's library says the card can do it,
AMD's upscaler where its DLLs are there and start, else FSR 2.2.

NVIDIA's library would start the driver's own updater (`nvngx_update.exe`) at every start of the game, to look on the internet for newer models. The port turns that off
for its own process (`__NGX_DISABLE_UPDATER=1`) and uses the DLL beside the program; `PS3RECOMP_DLSS_UPDATES=1` leaves it on. Nothing on the PC is changed.

## What a PC gets by itself

Until the player picks a level in F2, Quality, the port picks for them, at every start: "Auto" (`pc_auto_choose`, engine/libs/video/pc_drs.c, with a test). It asks what the PC is and measures nothing.
The graphics card's memory and kind choose the settings the card pays for, the processor's cores those the processor pays for, the screen the size:

| card | settings | drawn at, at most |
|---|---|---|
| integrated, up to 3 GB, 4 GB of the older kind (GTX 960, 1050 Ti) | Low | 720p |
| 4 GB with 16 bit shaders (GTX 1650, RX 570), 6 GB | Medium | 1080p |
| 8 GB and more (RX 580, RTX 3060) | High | 1440p |
| 16 GB and more, on a screen of 1440 lines or more | Ultra | 4K, with 2x MSAA up to 1440p |

Never more lines than the screen has, and less on a very wide one, where the dynamic size does not run. `PS3_PC_DRS=1` goes with everything but MSAA: the picture stays while the card's time is
under the frame's and goes down to two thirds (`PS3_PC_DRS_FLOOR`, 67 %) in the frames where it is not. A processor with four threads or fewer, without AVX2, or beside integrated
graphics gets Low's part for the processor: three quarters of the people and cars. By docs/COST.md a GTX 1050 Ti needs about 11 ms at 720p, 14 in the dearest window, of 16.7.

A line in `settings.ini` or a variable of the start always wins. `PS3_QUALITY_FIRST=0` turns the choice off: every PC gets the engine's own values, 720p; tools/run.ps1 sets it, so that
tests compare. `[preset]` in the log says what was found and chosen.

The geometry job's own test for triangles that cover no pixel counts in pixels of the size drawn (`PS3RECOMP_EDGE_VP`, on), below 720p too. While a method shifts
the picture inside its pixels it counts in thirds of a pixel: a triangle between the pixel centres of one picture covers some of the next, and dropped it is a
hole there, dots and grains in fine things far away (`PS3RECOMP_EDGE_VP_FINE=0`: as before). Only the pieces the job still puts together itself pass this test.
