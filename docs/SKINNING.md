# Characters: skinning on the graphics card

On by default, on every card (`PS3_PC_RAW_PEOPLE` in docs/RESOLUTION.md); `PS3_PC_GPUSKIN=0` turns it off. `PS3_PC_GPUSKIN_SHADOW=0` leaves the shadow
maps' pieces with the job. `PS3_PC_SKIN_FORMS=0` leaves the unusual pieces with the job (below; drawn by the card since 2026-12-28, not yet seen in the game).

## What the PS3 does

The main thread puts one job per character piece into the queue (`0x14D858` -> `0x3E0400`). The job (module
`2e6aac472eee`, number 202 in the logs) runs a small command stream: unpack vertices and indices, skin with the piece's own
bones, throw away the triangles that are not seen, pack the rest into a ring in video memory, fill a gap ("hole") the main
thread left in the command buffer. The graphics chip waits at the hole (jumps to itself) until it is filled.

Counted in 197 recorded jobs of four saves (02, 29, 49, 67):

| Piece | Jobs | Time | Vertices | Triangles | Left after the tests |
|---|---|---|---|---|---|
| Picture, 1280x720: position, normal, tangent | 184 | 96.3 % | 586 | 894 | 281 (31 %) |
| Shadow map, 1024x1024: position | 13 | 3.7 % | 571 | 812 | 84 (10 %) |

- One command sequence for each of the two kinds in these recordings. No reflections, no morphs, no offsets, no callbacks.
- In longer play about one piece in 25 has other commands. They were taken for other outputs at first; the triangle tests (`0xF400`) say what
  they are:
  - `05`: a byte that makes the tests keep the triangles that face away. Hair, cloth: a material that is seen from both sides.
  - `0F`: a matrix the tests put before the view's. The vertices are not bent (no `18`, `19`, `21`) and go out in the thing's own space;
    its vertex program moves them.
  - two attributes (position, normal), in one stream or in two.
- Input: bit-packed streams (position 9 to 13 bits an axis, normal and tangent 8), plain 16-bit indices, a bone list of at
  most 36 matrices. Influences: at most 4 a vertex; by time 74 % of the pieces use 4, 6 % 3, 11 % 2, 9 % 1.
- Output: position 3 floats; normal and tangent as 11-11-10 bits (64 % of the time) or half floats (32 %). With half floats
  the tangent has a fourth number, always -1; without it the chip reads 1.
- The job always drops the triangles that face away, in the shadow maps those that face the light.
- Nobody else reads the output: its address is only in the hole. Job 211 changes only what job 220 draws.
- Cost: 40 to 55 us a piece on the test PC (a quarter of all job time). In save 49 the main thread waits 1.2 ms a frame at
  `0x1164E8`, and job 202 is the last one it waits for in every frame.

## inFAMOUS 2 beside it

| | inFAMOUS 2 | here |
|---|---|---|
| Geometry job | one per batch, takes segments from a queue | one per piece, everything in its input |
| Triangles | packed | plain, usable as they are |
| Output | position + two 11-11-10, or position | also half floats, tangent with a fourth number |
| Who tests the triangles | the chip can (culling is on) | the job; the chip's setting is not to be relied on |
| Mesh found by | addresses, learned from the job's own run | content; built from the input the first time |
| Bones | per character, blended between two poses | per piece, as the game made them |

The same: at most 4 influences, weights in bytes, normals by the cofactors of the blended matrix, both made unit length. So
the drawing side (`PCR_OP_MESH`, the vertex shader's skinning twin, the executor) is shared.

## What the PC does instead

`natives/spu/j2e6aac_gpu.h`, called at the start of the job, before anything is changed:

1. Do the commands ask only for what the card can do, and is every format known? If not: the CPU version, as before. A piece that is seen from
   both sides is drawn without turning the culling on (the material's own setting holds, as it did for the job's triangles). One without bones is a
   mesh with a single matrix that moves nothing. The matrix its vertex program puts it in its place with (command `0F`) goes along in the list, for the
   motion vectors alone (`PS3_PC_PLACE_MV=0`: not, then it has the camera's). What is turned down has a line in the log, each kind once:
   its commands, and with a format that is not known, the layout.
2. The piece's mesh by the content of its streams (128 bits). New: unpacked once, kept in main memory; the renderer uploads it
   once. Least recently used ones leave when the budget is full (1/32 of the PC's memory).
3. A draw list: the mesh, the bones (copied, so a later pose cannot reach a draw that waits), one draw. The hole gets the
   list's number, written backwards, so that the walker sees nothing half done.
4. The job tells the job manager what it would have told it. It asks for no output memory.

The vertex shader blends. The card culls: the list turns culling on for this one draw, whatever the material says (the game
chooses the side itself: `0x419E00` with 1028 for shadow maps, 1029 otherwise).

Depth: a piece that is on the card is there in all passes, because only its content and the switch decide.

## No job at all for a mesh that is there

`natives/main/character_pieces.cpp` (`0x14D858`) with `natives/spu/skin_main.h`; off unless `PS3_PC_SKIN_MAIN=1`, until a run with the check (below) says `clean`.

A piece is a job only as long as its mesh has to be made. After that the main thread itself reads the piece's record (a few
numbers and nine addresses), finds the mesh by them, and sends the same draw list the job would have sent; its number goes straight into the
command buffer. What falls away for each piece: the job's packing (its commands, a list of 14 to 50
places, a kilobyte copied from the stack), pushing it, waking a helper thread, the gap with its waiting graphics chip, 128 bytes
of matrix memory for a thing without joints. Also gone: when the queue of jobs was nearly full, the game left out the whole character.

- All pieces of a character or none; one that is unknown makes the character go the old way, and a job makes the mesh.
- A name is read again in full after 64 pictures, as in the job: about 15 KB in one of 64 pieces.
- It counts on the matrices being finished when the piece is drawn, and on nobody writing them before its job would have read them. The
  game's own order says so (main loop `0x192C90`):
  1. `0x287058`, the pass over all objects. The only starter of animation jobs is `0x282C8`: it turns to the older of the object's two poses
     (`+0x188`) and has it made. The object is not done before that job is (`0x285A0`), the pass not before all objects are, and at its end
     it waits until the ring of these jobs is empty (`0x401628`). The physics that may write a pose (`0x202068` -> `0x285418`) comes after that,
     inside the same pass.
     With `PS3_PC_UNSEEN_POSES=1` (`natives/main/pose_rate.cpp`, off unless set) a person in no view has no job in some pictures: the joints of
     the last pose go along with the node there, in the same place of the pass, as the game does it for one who stands still.
  2. `0x24B2B0`, the draw: every call of `0x14D858`. No chain of direct calls leads from there to the functions above
     (calls through method tables were not followed: that is what the check is for).
  3. `0x1164E8` waits for the pieces' jobs; only then does the next frame begin.
- The matrices are copied into the list, as the job does it: a character that is gone in the next frame, or a later pose, cannot reach it. The
  motion vectors find last picture's matrices by the mesh and the place of its first joint (`vk_skin_match.h`), not by who sent the list.

The check: `PS3_PC_MAIN1_CHECK=1` (`PS3_PC_SKIN_MAIN` does not matter then). Every piece is a job. The main thread notes the mesh and the
matrices it would have sent, or why it would have left the piece to its job; each job takes the note for its piece. In the log:

    [skin] the main thread's way, checked: N pieces the same, 0 with other matrices, U it did not know (up to V may be), L left to their jobs: clean

`U` are things without joints that were left to their jobs: their matrix gets its place only with the job, so they are counted, not found.
`NOT CLEAN`: other matrices, or more unknown ones than that; the first 16 of each kind have a line of their own.

Until 2026-12-28 this check was wrong and said "414,542 with other matrices, 344,010 it did not know". A part is drawn by functions that are checked
themselves (`0x261910`, `0x25B9C8`), and within such a check the game's version of `0x14D858` ran without a note: in that run 20,179 calls were seen for
786,432 pieces. A job without a note was compared with whatever older note there was for the same mesh: another character, or another picture.

## Checked without the game

`natives/main/tests/test_character_pieces.cpp`: 16,163 made-up pieces through the game's own packing and the PC version; every array, matrix
and vertex input is the one the job was given. `natives/spu/tests/test_draw_skin.c`: the list sent is the job's to the bit. Both also try the
check itself: a pose changed after the note, a piece without a note, one that was left to its job.

A model of the shader in 32-bit floats against all 109,045 recorded vertices: largest distance 0.047 units with coordinates of
71,277 (one step of a float there is 0.008), normals 0.0044, tangents 0.0045 (the packing's own error).

The conditions for taking a piece, written again in Python, accept all 197 recorded pieces and find the same vertex attributes
as the job wrote into the hole. The 197 pieces are 42 meshes (1.5 MB); a piece had the same content every time.

`PS3_PC_GPUSKIN_VERIFY=1`: the CPU version draws, and the mesh and bones that would have gone to the card are blended by the
same model and compared with the vertices the job skinned. Works on replayed jobs as well. In the log, every 16384 pieces:
pieces, vertices, largest distances; at once: the first 16 pieces more than 0.1 units off.

The other lines to read: `[skin]` (pieces on the card, on the CPU and why), `[gpuskin]` (the renderer: draws it could not skin
are missing in the picture).

## Later

- One set of bones per character instead of one per piece, and with it motion between two poses.
