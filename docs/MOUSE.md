# Mouse and keyboard

## The mouse turns the camera itself

As a right stick the mouse goes through the stick's dead zone, the game's squared curve, a top speed of 2.5 to 5 rad/s that it needs time
to reach, and one step per game frame. Now the counts of a frame become an angle in that frame: `port/mouse_camera.cpp`, fed by the
engine's `cellPad_host_mouse_direct_take`. The same movement is the same angle at every frame rate, and nothing turns on after the hand
stopped.

| | on foot | aiming |
|---|---|---|
| camera (function run each frame) | 0x73AB8 | 0x85440 |
| angle | target yaw/pitch +0x1C0/+0x1C4, taken over by the view +0x180 | yaw/pitch +0x234/+0x238 |
| per count | 0.0008 rad (0.046 degrees) x `PS3_MOUSE_SENS` | the same x `PS3_MOUSE_AIM_SENS` x how much narrower the picture is (view +0x2A4) |
| limits that stay | pitch 0x565440/0x565444 (+-81 degrees), axes a level switched off (+0x290) | pitch +0x140 (as a rule -57 to 40 degrees), the role of the stick (+0x1B0) |
| the player's | view +0x308 is this camera and 0x6D8E8 was called from 0x73FBC | view +0x308 is this camera and the clock runs |

These two are the only callers of the function that reads the camera's stick (0x152240), so there is no third camera to serve. In a
cutscene, a menu, the map or a pause neither runs for the player: the engine's claim ends after 150 ms and the mouse is a right stick again,
which is what the map's zoom listens to.

The function that turns the view (0x72E30) goes at most 5 rad/s; while the mouse turns it, that limit is lifted for this one camera and
this one frame. The help for aiming (0x83DE0) turns and slows the stick only, so it does nothing to the mouse; following a target that
moves (+0x28C) stays the game's.

A controller's way is untouched: with no motion of the mouse the hooks write nothing (`port/tests/test_mouse_camera.cpp` compares every byte).

| switch | default | |
|---|---|---|
| `PS3_MOUSE_CAM_HOOK` | 1 | 0: no hooks, the mouse is a right stick |
| `PS3_MOUSE_MODE` | direct | `stick`: the same from the menu, at any time |
| `PS3_MOUSE_SENS`, `PS3_MOUSE_AIM_SENS` | 1.0 | factors |
| `PS3_MOUSE_VIEW_LIMIT` | 0 | 1: the view keeps its 5 rad/s |
| `PS3_MOUSE_LOG` | 0 | 1: a line for each turn: counts, angle before and after |

## Keys

`engine/libs/input/inf1_controls.h` has the table, what each control does in this game and why the keys lie where they do. The menu (F2,
Controls, Buttons and keys) changes them. In short: W A S D, mouse, left shoots, right aims, middle switches the shoulder, thumb buttons
R2 and L2; Space jumps, Shift or Ctrl rolls, takes cover and drops, F or G is melee and with the right button held a grenade, E uses and
heals, Q drains, R the wall, V the radar, 1 to 4 the D-pad clockwise, Esc pause and powers, M or Tab the map. The Lightning Storm is
steered with A and D (they stand in for tilting the controller).

An `input.toml` that the menu saved before this keeps its keys; "Reset to defaults" there brings the new ones.

## Button pictures

The prompts are letters of a font (U+F080 to U+F094); their page is a 512x256 DXT5 texture, the same in all twelve language packages.
`engine/libs/video/inf1_button_atlas.inc` knows it by its contents and draws keys, mouse buttons or an Xbox pad's buttons in their places,
for the device used last (`PS3_BUTTON_ICONS=auto|playstation|xbox|keyboard`; `playstation` is the game's page as it is).
Eleven more pictures are textures of their own in `core.xpp`: the four round buttons beside what can be used, as plates and as bare symbols, and
L1, R1 and L2 (`inf1_button_images.inc`, known by their contents as well, drawn at four times the size). The picture of a
whole controller on the game's controls page is another texture and stays.

## Who has the mouse

The engine's: a click into the window takes it; F2 (the port's menu), Alt+Tab and any loss of the focus give it back, with every key and
button released. The game's own pause, powers and map have no pointer, so they keep it. `PS3_MOUSE_CAPTURE=0`: never taken.
