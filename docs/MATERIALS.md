# From the game's material to the shader's constants

The PS3's fragment programs have no constant registers: a constant stands in the program's code, behind the instruction that uses it.
Counts are per frame, totals of the check runs at 2 / 29 / 49 / 67 % divided by their frames (2026-12-27); draws from a run at 49 %.

## Today

| step | where | count a frame | what n is |
|---|---|---|---|
| material begin (0025E418): the whole vertex program (16 bytes an instruction), its settings and own constants, the fragment program's place, ten texture bits, the view | main thread, `draw_materials.cpp` | 367 / 352 / 357 / 359 | passes (about 5) x materials in the pass table (122 places), drawn or not |
| material draw (00260C10), the groups of it | main thread | 350 / 334 / 339 / 342, 194 to 208 groups | the same |
| patch (0025CD40): the first one after a draw copies the whole program (0025BB08, from a buffer of 1.6 MB a frame), then writes the rows into every place of the constant's list | main thread | 170 / 168 / 173 / 178 | materials with such constants, and parts for the two that change from part to part (screen +0x350, eye +0x34C) |
| the same for one row (0025BB90), about 70 places in the game call it | translated, no hook: not counted | ? | materials x their own constants |
| copy for the draw list job (0025A990), only materials with +0x1FC or +0x2C0 | `job_submit.cpp`, then job 220 patches copies of its own | not counted | materials of that kind x passes |
| the command stream is read: each word of the vertex programs is compared with the program memory | engine, walker | about 360 programs | begins x instructions |
| "is it still the last draw's program?": compares all bytes of the program in memory with a copy (`dl_prog_same`) | engine, draw thread | about 10,900 draws | **draws x program size** |
| another program: 8 kept ones compared in full; not found: size walk, copy, hash of all bytes, content table, compare again, constants taken out (`eng_fp_current`) | draw thread | 299 changes of shader; more changes of address | changes x program size |
| same instructions, other constants: all instruction blocks compared, the constants taken out again (`dl_prog_retarget`) | draw thread | up to the patches | patches x program size |
| the block for the shader (constants + alpha row) put together, compared with the last one, copied if it differs | draw thread | every draw | draws x rows |

So one changed constant (16 bytes) costs a copy of the program, a compare of the program for each draw that uses it, and at least one
walk through its instructions. In a frame with 191 pipelines in all, some 350 materials are begun and some 10,900 programs compared.

## Better: PS3_PC_MATERIALS (on by default, 0 = off)

The seam is where the game writes a constant (0025CD40, 0025BB90) and where it begins a material (0025E418): there the program and the
constant are still known by name.

* `pc_fragment_program` (`engine/include/ps3emu/pc_material.h`): made once for each program, when its material is begun first: the
  microcode, which 16-byte block of it is which row of constants, the rows as they were loaded. Never changed, never freed. The engine
  analyses it once and keeps the result (hashes, texture units, the pipeline's part).
* `pc_constant_block`: what stands in the frame's buffer instead of a patched copy: which program, a serial number, the rows. The
  command stream points to it like to a program (0x08E4), so the order of draws, the lifetime and everything between stay the game's.
  The engine sees its mark, takes the rows if the serial number is a new one, and compares no program.
* a material without own constants gets one block a frame for its program, so that its draws are not compared either.
* a patch with the values that are there already makes no new block (the chip is told the same place again, as in the game).
* the vertex program goes over as a prepared record (`pcr_vprog`, 6 words) instead of all its instructions.
* what does not fit stays on the old way, program by program, and is counted by reason (log line `[materials]`, every 1,800 frames):
  programs with a branch or without an end, constants outside the places the instructions read, materials whose program job 220 reads
  (+0x1FC, +0x2C0), a full buffer. Where a block stands already, the whole program is made from it first.
* it stays off (and says so) if one of the functions that touch a copy runs translated without its hook, or if the renderer does not
  read blocks; `PS3_PC_MAIN1_CHECK=1` turns it off, too.
* a program is looked at again only after the loader of materials ran (0025FD30).

| step | grows with |
|---|---|
| program prepared, analysed | programs loaded |
| begin | begins (as before), but 6 words for the vertex program |
| patch | rows whose values changed |
| "still the same program?" | draws, one mark and one number each |
| rows into the shader's buffer | blocks that changed; the compare of the last block stays per draw |

`PS3_PC_MATERIALS=2` is the test: behind every block stands the program patched the old way, and for each draw the constants that go to
the shader are compared with those taken out of it (`[materials-check]`: draws compared, how many differ, the first 40). Counters: group
"Materials" (pc_stats); those of the old way count with the switch off, too, so both can be compared.

## Programs that stay where they are: PS3_PC_PROGRAM_PLACES (on by default, 0 = off)

A program without constants of its own lies in the loaded data and is never written again. The renderer did not know: it compared the
program's bytes at each draw (76 to 138 KB of cold memory a picture in the busy save), and with more places in use than the eight it
remembered it copied and hashed them (150 to 240 times a picture). Now (`engine/libs/video/pc_program_places.inc`):

* a place that held the same program in three pictures gets that program's entry for good, one for each content;
* after some quiet pictures its pages are watched (`rsx_wt_same` in `rsx_wtrack.h`, as for textures): the first write to one is noticed.
  Until then a look is one number, no byte of the program. After a write near it the bytes are compared again, and the wait for the next
  try doubles. The animation jobs ask the same for their clips (6 to 9 KB a job). `PS3_PC_SAME_BYTES=0` compares at every look, for both;
  `2` compares, too, and reports a write that was missed (`[wtrack] MISSED WRITE`). Counters: group "Memory", "kept copies compared";
* a draw that changes only to another copy of the same program takes that copy's entry; nothing kept is written over.

`PS3_PC_PROGRAM_PLACES=2` compares the bytes at each look all the same and says how many differ (`[materials-check]`, once in 600
pictures; must be 0). Counters: group "Materials", "programs not touched", "programs looked at", "programs hashed". Test:
`engine/libs/video/tests/test_rsx_draw_delta_win.py` ("programs that stay").

Not done yet: the material's textures and fixed state are still found by the renderer from the registers (a change of material looks them
up again), and all materials of a pass are begun, whether anything of them is seen or not: that is known only when job 220 is done.
