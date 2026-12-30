# What a frame costs, as counts

Counts hardly depend on the PC, so they say what a change does everywhere; milliseconds only rank things on the PC they were measured on.
For each system: what is n, what does the work grow with today, and what should it grow with. Three saves are too few to prove a law of
growth: that needs the same scene at several sizes of n (more objects, lights, people), which is still to be done.

Counts a frame, from check runs of the saves at 2, 49 and 67 % (2026-12-27; approximate where they come from totals).

| work | count a frame | grows with today | should grow with | who changes it |
|---|---|---|---|---|
| shadow casters drawn | 6,659 / 8,402 / - (up to 4 passes) | passes x all visible objects | what moved (178 to 248 object updates) | kept shadow maps |
| draws of the picture | about 3,100 (49 %) | visible objects, on the CPU | materials; the GPU decides what is visible | static city |
| `material_begin` | about 300 for 315 to 336 parts | parts | different materials | materials made once |
| `program_patch` | about 140 | draws: constants written into the program's code | nothing: constants in a buffer | constants in buffers |
| scene walk, hidden parts (jobs 205, 211) | 50 and 30, always | nothing: a split for 5 SPUs | cores | job dispatcher |
| draw lists (job 220) | about 270 jobs | visible objects; writes PS3 commands the engine reads again | what changed | static city, then direct drawing |
| `list_reserve` + `list_add_transfer` | 1,550 to 2,740 | what an animation job fetches, cut to 256 KB | nothing: a PC core reads memory itself | animation |
| "is it done?" passes of the main thread | objects x passes; more on a slower PC | n x m | one wake-up | waits |
| textures uploaded | 1 the game rewrites every frame, 3 a video frame; new ones 0 to 0.7, but 639 in the world's first frame (docs/TEXTURES.md) | frames; what is seen for the first time | the same, but new ones before they are seen | textures ahead |

## The graphics card, pass by pass (2026-12-27)

Standing in four saves, 1280x720, RTX 2070 SUPER, everything that is on by default. Milliseconds of the card for one frame: 3.05 / 2.81 / 2.98 / 3.12 in
saves 02 / 29 / 49 / 67. A GTX 1050 Ti has about a quarter to a third of the speed, so about 11 ms: under the 16.7 of 60 frames a second.

| what | ms a frame | remark |
|---|---|---|
| shadow maps, all together | about 1.1 (save 02) | three large passes 0.13 to 0.29 each; the pauses between their passes 0.25 and their resolve 0.18 to 0.19 are nearly half |
| main picture | 0.25 / 0.51 (02 / 29) | 640 draws a frame and 75 to 80 indirect calls with about 1,300 draws in them |
| 23 to 25 pauses between passes of the picture | 0.38 to 0.41 | the card waits for one pass before the next reads its picture; see below |
| last copy to the window | 0.18 to 0.23 | nearly all of it is anti-aliasing and sharpening, the copy itself about 0.02 |
| decals | 0.20 (02) | 167 draws with a barrier each |
| all lamp volumes | 0.03 to 0.05 | see docs/LIGHTS.md |

The same while playing (90 s in each save, without a limit, windows of 5 s, after the changes below): 3.00 / 3.07 / 2.66 / 2.61 on average and 3.14 / 3.58 / 3.10 / 2.81 in the
dearest window, so playing costs the card no more than standing. In save 29's dearest window: 25 passes of the picture 1.47, six of the shadow maps 0.66, the pauses
between them 0.51 and 0.24, the shadow maps' decoding 0.17, the last pass 0.20. With a card of a quarter of the speed that window is about 14 ms.

What the pauses are (read from the raw frames of the same runs). No picture ever changes its layout, all are kept in GENERAL: a pause is a barrier the
card runs empty for, or work done outside a render pass. The numbers above are from before the changes in the last column; those are not measured yet.

| pause | ms | what it is | since then |
|---|---|---|---|
| before the backend's own passes | 0.002 to 0.004 for each barrier | up to three barriers in a row, one of which does the whole work | one (`PS3_VK_ONEBAR`) |
| two of the shadow maps' | 0.10 each | the still map laid into the depth of cascade 2 and of the far one: 2048 x 2048 depths written | only where the cascade is looked at (`PS3_PC_SHADOW_STILL_CUT`) |
| the shadow maps' resolve | 0.04 to 0.07 each, four | the depth turned into the colour bytes the game reads, all of the map | only the part drawn into since the clear, the rest is the pass's clear (`PS3_VK_ZPART`) |
| last copy | about 0.02 | the finished picture copied into the window's | the last pass draws into the window's picture when it fills the window (`PS3_VK_DIRECT_OUT`) |
| four around the static city | 0.17 together | its culling and depth pyramid: work, not waiting | |
| two copies of the picture | 0.02 each | a full-screen pass (glow, tone) reads the picture it draws to, and not at its own pixel: it needs the copy | |
| texture uploads | 0.02 | six textures, eight barriers | |
| clears | 0.004 to 0.010 each | done between two passes, with a barrier on both sides | |
| the frame copied for the present | 0.02 to 0.035 | the game's picture into the one the filters read | |
| decals | 1.2 us a draw (0.26 without) | the pixel program blends by itself: it reads the pixel it is about to write, so each draw waits for the one before. The card's own blending cannot do it: the common program writes two pictures and a separate factor for alpha | |

Switches at 0 are the way it was. `[pauses]` lines (every 1200 frames with `PS3RECOMP_VK_MERGE_STATS=1` or `PS3RECOMP_VK_GPU_PROF`) count each of them;
`PS3_VK_BARSITE=1` counts the barriers by the place in the code.

## The processor at a steady 60 frames a second (2026-12-27)

All threads sampled for 20 s, save 29, standing (i5-13600K). Everything the game and the engine do adds up to about 1.3 times one thread:

| thread | of one thread | what |
|---|---|---|
| sound | 27 to 34 % | an SPU of its own with the translated job manager; the largest single thread, and it costs the same at any frame rate |
| draw thread | 20 % | |
| main thread | 19 % | flat: no item above 1 % |
| five job threads together | 42 % | |
| window and driver | 10 % | |
| command reader | 9 % | |

Later the same day (save 29, about 1.5 times one thread in all while playing): the sound's 27.5 % were 11.5 module 204, 2.4 module 203, 2.1 module 206, 0.4 module
208, 2.5 finding the function to jump to, the rest the translated job manager. The five job threads: 9.6 looking for work, 3.4 starting jobs, 3.3 copies,
then the jobs themselves, none above 2.8 %. Of the 11.8 % of the present thread about 7 were spent awake before the deadline.

Modules 203 and 206 after that, with their loops over the samples in PC code (recorded jobs replayed on a slow core, best time of a job, copies and job
manager included): 53.9 -> 38.8 and 92.1 -> 51.7 us. What is left is spread thin over the code that controls them.

Counted by the processor's own cycle counters (`tools/host_sample.py --times`; samples and Windows' thread times both happen on a timer tick and
see a thread that wakes by a timeout far too often or not at all), standing at a held 60, in % of one thread:

| thread | save 29 before | save 29 now | save 67 before | save 67 now | |
|---|---|---|---|---|---|
| command reader | 24.8 | 6.6 | 26.4 | 8.6 | looked for new commands 300 us of every 1.3 ms; now the game rings when it has written some |
| sound | 27.5 (samples) | 11 | | 11 | its jobs on the job dispatcher, its MP3 decoding in PC code |
| main thread | 26 | 25 | 27 | 27 | 4 % of it was the wait for the beat, which sleeps since |
| five job threads | 46 | 45 | 48 | 48 | about 25 are jobs, up to 9 is one thread that waits awake |
| all threads | 138 | 119 | 147 | 126 | |

Without a limit the same scene draws 2 to 5 % more frames with the bell: commands are read the moment they are there.

What a job costs outside its own code (`tools/job_gaps.py` on a timeline, save 29 at 60): from the end of one job to the start of the next of the same queue
0.3 to 0.5 us, about 750 jobs a frame. On two job threads all these gaps are 1.7 % of one core, and the threads are idle two thirds of the time. What the
job threads use beyond that with five threads is waiting awake and being woken, not the taking of jobs.

A job thread with nothing to do waits awake for up to 100 us (`PS3_NATIVE_JOBS_POOL_SPIN_US`) before it sleeps. In save 29 that is 300 to 370 waits a picture,
1.5 to 1.9 ms: more than all animation jobs. Eight or nine of them end without work, and these are nearly half of the time; the others take 3 us on average on fast cores and
30 us on four slow ones. So the right limit depends on the processor. `PS3_NATIVE_JOBS_STATS` says how long the waits took that ended with work, and what a limit of
5, 10, 20, 30 or 50 us would have cost and saved. The dispatcher's test, a model of a picture: 1,037 us awake with 100, 628 with 20, the picture as long as before.

## From the start to the world (2026-12-27)

Before the archive reader was PC code (`PS3_PC_ARCHIVE`, the same day): saves 29 and 67 took 4.2 / 4.3 s then and 1.75 s with it.

6.8 to 7.0 s with the film skipped, save 29. The main loop runs 1.5 to 1.9 s of that: about 50 frames of 30 ms, the time the game gives its loader in each
frame. The rest is before the first turn of the main loop (`PS3_FRAME_LOG`, last column).
