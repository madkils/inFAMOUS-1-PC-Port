# Lights

What the game does with its lamps, read from its code and from counts, and what could go to the graphics card. **Measured on 2026-12-27: there is
nothing to win on the card, so none of the four ideas below is built.**

## What the game does

There is no light list as in the second game. Every lamp is an object with a volume, and its volume is drawn over the finished depth and
normals: a deferred light, one draw or more for each lamp. The kinds (class number, group, second number):

| class | group | begin, draw | what its state says |
|---|---|---|---|
| 14 | 9/1 | 0xC6268, 0xC56C0 | colour + alpha, sums up (one, one) |
| 13 | 9/1 | 0xC61E8, 0xC5628 | colour + alpha, sums up or weighted by alpha (0x302, 0x303) |
| 10 | 9/1 | 0xC61E8, 0xC5628 | as 13, rare |
| 23, 37 | 8/1 | 0xC5B50, 0xC5190 | alpha only: a shadow of one lamp, drawn in front of the lamp itself |
| 15 | 21/1 | 0xC6268, 0xC5880 | no colour: depth and stencil only |
| 41 | 10/1 | 0xC6268, 0xC5A50 | colour + alpha, sums up |

Visible parts in one picture, standing: save 02 432 (119 + 101 + 101 + 69 + 42), save 29 367 (135 + 91 + 46 + 38 + 36 + 21). A picture has 850 to
1,230 draw calls while playing, so lamps are a third or more of them.

**Who pays for a lamp.** Not the main thread: it begins a kind once for each view (a frame has 262 constant writes and 405 begins in save 02 with
432 lamp parts in sight, 396 begins in save 29 with 367). The begin functions stand on each other: 0xC5B50 (common) < 0xC61E8 (+ the eye's place) <
0xC6268 (+ one row of its own). They write what is the same for all lamps of the kind: the way from the picture back into the world (4 rows), for some
kinds two more matrices, the eye's place. Which of these a kind has stands in the class: a slot number of -1 at +0x36C to +0x3D8 means that it has
none.

What belongs to one lamp comes from the draw list job (220): its third kind of object pass (SPU code 0xC2F8, PC code since 2026-12-27: the
part "Lamps" of `natives/spu/jobmod_e8de8458194f.c`) writes the values into vertex constants or into a copy of the whole pixel program, one copy
a lamp. The draw thread then finds a program at a new place for every lamp and has to
compare it with the ones it knows: 689 programs a frame in save 02, 265 in save 29, about 300 and 200 bytes each until the first difference. Then one draw.
On the graphics card neighbouring draws are merged already (`PS3_PC_DMERGE`, `vk_dmerge.inc`).

**Since 2026-12-28** a lamp's values that belong in the program go to the draw engine as a block of constants; no copy of the program is made (`PS3_PC_LAMP_BLOCKS=0`: copies,
as below; they also stay for a program with a branch or a constant without a place among its own). The ticks further down are from before.

## What the job does for one lamp

An item of the list is {material, object, instance}. The object has the volume (geometry, 3x4, 4x4), the instance the lamp, 32 bytes:

| at | what |
|---|---|
| 0 | hidden |
| 1 | stencil: 0 not used, 1 draw where the lowest bit is clear, 2 where it is set |
| 2 | colour, three half floats |
| 8 | half: a scale for the two radii |
| 0xC, 0x10 | inner and outer radius; for a box: three half floats, its size |
| 0x14, 0x18, 0x1C | a number, the cone's cosine, its shadow map's near plane. They go to the program as they are, as one vector from 0x14 and one from 0x1C on (what these have behind the 32 bytes is not the lamp's) |

1. The distance of its place (the matrix is relative to the camera) takes the colour down between two distances of the job's block: 15,000 and 21,000 units in the
   recordings. Beyond the second one nothing is written at all.
2. The matrix, if it is not the one of the lamp before.
3. What the class wants. Each value has a pair of slots in the job's block (0x4C4 to 0x530): a vertex register, or the number of a program constant,
   or -1 twice. Seen in 1,200 recorded jobs of save 29 (30 with lamps, 2,223 of them drawn):

| classes | values | where |
|---|---|---|
| 13, 10 | colour, place, {1 / (outer - inner), outer} | program (10: colour in a register) |
| 14, 27, 68 | the same, both vectors of numbers, the cone's direction | registers |
| 36 | the same and the cone's second axis | program |
| 23, 18, 55 | colour, the vector from 0x14 on, the way into the box and back (3 rows each) | program |
| 15, 47 | the visible beam: cone at unit size turned to the viewer, the way back, the viewer in it, angle, turn; colour behind the fog | registers |

   There is code for a fourth thing, the way from the picture into a cone's shadow map (0x518, 0x51C). No recorded job uses it.
4. With a place: the depths its reach touches, for the depth bounds test.
5. Is the viewer's near plane outside of the volume's box? Then the front of the volume is drawn, tested as usual; else its back, where it lies
   behind the surfaces. Beams always draw the front.
6. If a value went into the program: memory for a copy, the copy (576 to 1,504 bytes), the command that points to it.
7. The draw; then the states back.

In PC code a lamp costs 1,220 ticks instead of 8,410 (the 2,223 recorded ones, everything in the caches; 1,360 instead of 9,610 with the lamps' data
and the output out of them; on efficiency cores, so only the ratio counts). That includes the items that are not drawn, more than half in some classes. What is left grows with
the number of lamps: their matrices, the values, about 150 ticks for a copy.

## What could be done

1. **Built** (2026-12-28, above): the job hands over a block (`pc_constant_block`, docs/MATERIALS.md) instead of a patched copy. `PS3_PC_MATERIALS=2` puts the patched copy
   behind each block and compares the two at every draw.
2. **Lamps without a shadow in one call** (kinds 14 and 41: 166 parts in save 02, 154 in save 29). They sum up, so their order does not matter: the volume once, one
   instance per lamp, its rows in a buffer.
3. Lamps with a shadow (23 then 13) need the alpha of the draw in front of them, so they keep their order until the shadow maps can all be read
   at once.
4. The tiled pass of the engine (`vk_light_cluster.inc`) wants the lamp's formula in its own shader. Only worth it if the volumes cover
   the picture several times; count that first.

How much there is to win: the comparing does not show up among the largest items of the thread samples. (The job's pass, while it was translated, took
56 to 70 % of the time of all draw list jobs, 16 or 17 of about 260 a frame.) On the
card all lamp volumes together are one pass of 57 / 120 / 161 draws in saves 02 / 29 / 49, and it takes 0.029 / 0.046 / 0.042 ms of about 3 ms a
frame (RTX 2070 SUPER, `PS3RECOMP_VK_GPU_PROF=3`). One call instead of 160 could save a part of 0.04 ms. What was open then was the draw thread's share: idea 1.
