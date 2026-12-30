# Other shapes than 16:9, and the field of view

By itself the picture takes the screen's shape (`PS3RECOMP_ASPECT=auto`): wider than 16:9 shows more at the sides, 16:10 and 4:3 more above and below.
Menus and films stay 16:9 in the middle; health, energy and the minimap go towards the edges. F2, Display: aspect ratio, HUD on wide screens, field of view
70 to 130 %, all at once. The engine's half is in `engine/docs/WIDESCREEN.md`.

**Played:** the world at 3440x1440, 5120x1440, 1920x1200 and 1024x768; changing the shape, the window, the resolution and DLSS while playing. The layers and the HUD at the
edges were played on 2026-12-28 and put right afterwards (icons of the small map, health, bars, dark sheets, menu backgrounds); that is not played yet.

## The world

A camera's shape is made in one place, 1280 / 720 in 0x334480; the projection, what is in view, the shaders and the way from the world to the screen all come
from it. `port/wide_view.cpp` sends the pointer to that 1280 (0x0076C160, read there only) to a number of its own, before the game runs. Four places work with
angles or a fixed field of view; they are put right in the tangent function 0x445270 by who calls it (the list is in the file). The two that matter: people
and cars may appear and vanish beside planes at `angle x shape - 0.1`, which at 32:9 is 86 degrees to the side, and past 90 with a wider field of view.

The static city on the card, job 205 and the shadows' layout take their planes from the camera, so nothing had to be done there.

## The picture on top

- What is drawn after the composite is the HUD: 16:9 in the middle, at the window's sharpness.
- What reaches from one side of that 16:9 to the other goes from edge to edge: fades, flashes, the bars of scenes, the dark layers behind messages and menus
  (`PS3RECOMP_WIDE_FILL=3`; 2 = only what covers the whole screen). Not films (two textures and more) and not the map's parts and texts, which
  the game marks as its own (`natives/main/hud_places.h`).
- A piece of the game's that has one part from side to side (the paper behind a menu, the blood round the screen) is one picture: its other parts that cross
  the 16:9's edge are made as wide, too, so that no straight line shows where the 16:9 ends.
- What stands still by itself and crosses one side edge of the 16:9 goes out to the picture's edge; if it is wider than half the 16:9, it is made wider.
- Smoke and sparks that the world's camera draws after the composite have their places in the whole picture, and are drawn there.
- A frame without a composite (menus, films, loading) has black bars beside its 16:9.
- Pieces of the HUD that follow something in the world (0x31DE98) are moved to where it is, and drawn past the edge of the middle 16:9, too.

### Health, energy and minimap at the edges

The game's layout reads 1280 and 720 through pointers of its own, as the cameras do, but films, menus and fixed pictures would move with them. So the
pieces are moved where they are drawn. A mark in the command stream (`natives/main/draw_materials.cpp`, `hud_places.h`) says of each that it may go, how far,
and which piece it is; the engine sees from the boxes what lives at a side and moves all that touches it together. Health hangs at 0, 0 in the game's tree
and its parts have places of their own, so the tree alone does not say where it is. The small map's picture and icons are told by the game: the icons are
copies of one mesh, and only the map's own matrix says where they are. The large map is in the middle and stays. Pieces that follow something in the world
never move. Texts carry no mark: one that stands in the box of the pieces at a side (the name under the health) goes with them, unless something in the world
is there.

### Pages: map, pause, powers, messages

A page stays in the middle as one thing, at every shape. Where a piece lies cannot tell a page from the HUD (the map's legend lies where the small map was), so
the time does: a page is there while the world stands, or while the paper behind it is drawn, and what was not there before it is the page's. That counts from
the page's first frame, for the game slides its pages in and out while the world still goes. The HUD's pieces that were there before keep their sides. What
sticks out of the 16:9 a little (ink round the legend, a portrait) is drawn whole. The rules are in `engine/libs/video/rsx_wide_places.inc`;
`PS3RECOMP_WIDE_PAGES=0` is the way before.

The game has a layout of its own for 4:3 (0x04F888: 3 x width = 4 x height, by its 1280 and 720). It is never taken, as those two stay; at 4:3, too, every
page is the 16:9 one, with more of the background above and below.

The limit: never further out than on a 21:9 screen (1.35 times 16:9's half-width). At 32:9 that is about a third of the free side, so nobody has to turn the
head. `PS3_HUD_EDGES=0`, or F2: in the middle.

## Another screen, another window

When the window gets another shape (dragged, moved to another screen and made full there, or by the row in F2), the engine waits until it stands still for 0.4 s and
asks for the new width. The port changes its number, gives every known view the new shape and has the game set its field of view again (0x332740); then the
engine makes its targets anew, which costs one hitch. `PS3_ASPECT_FOLLOW=0`: the shape of the start stays, with bars.

## Upscaling

DLSS, FSR and dynamic resolution work as at 16:9: the scene at its size, the HUD at the window's. `PS3RECOMP_WIDE_SPLIT=0` is the way before, a plain stretch.

## Limits

- A view is known from the moment its field of view is first set. One whose field of view is never set again after a change keeps the old shape; none is known.
- The glow and the blur of distance have targets of a fixed size, so they are as much wider as the picture is.

## Switches

| | |
|---|---|
| `PS3RECOMP_ASPECT` | `auto` (unset), `16:9`, `21:9`, `32:9`, `16:10`, `4:3`, `<w>:<h>` |
| `PS3_ASPECT_FOLLOW=0` | the shape of the start stays |
| `PS3_HUD_EDGES` | 1 (unset): health and minimap towards the edges, 0: in the middle 16:9 |
| `PS3RECOMP_WIDE_FILL` | 3 (unset), 2: only whole-screen layers fill, 0: none |
| `PS3RECOMP_WIDE_PAGES=0` | no pages: the boxes alone say what goes to a side |
| `PS3_FOV` | percent, 70 to 130 |
| `PS3_PC_WIDE=0` | 16:9 with bars, the game's field of view |
| `PS3RECOMP_VK_WINDOW_SIZE=<w>x<h>` | the window's size; `auto` then takes its shape. May be larger than the screen: pictures come from the renderer |
| `PS3RECOMP_WIDE_LOG=1` | once a second, what was taken for the HUD and what for a layer; `[hud]`: the boxes of what goes to each side, and where a page begins |

Tests run at 16:9 (`tools/run.ps1` says so); a wide one gives both variables. Tests without the game: `port/tests/test_wide_view.cpp`, `natives/main/tests/test_hud_places.cpp`, and
`engine/tests/test_wide_places.c`: the boxes of the HUD and of three pages at five shapes and five frame rates; given a run's `stderr.log` (with `PS3RECOMP_WIDE_LOG=1`),
it says which draws the rules now place otherwise.

`tools/pages_tour.ps1` plays through the map, the pause menu and its six pages at 16:9, 4:3, 21:9 and 32:9 (about 80 s a shape) and lays the pictures side by side; it also says in
numbers whether the powers' film is black and whether a line shows at the 16:9's edge.
