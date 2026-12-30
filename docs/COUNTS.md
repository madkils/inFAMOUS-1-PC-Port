# Counts of a training run, for every player

The compiler makes faster code when it knows which way each branch goes and which functions run all the time. A library built with
such counts drew 9 to 14 % more pictures a second where the processor is the limit (measured 2026-12-27, before the SPU jobs were
rewritten as PC code; not measured again since). Setup does not play the game to get them. They come with the port, in two files.

| File | What it holds | Who uses it | Off |
|---|---|---|---|
| `counts/library.txt` | our own functions in the game library: name, checksum of the control flow, how often each part ran | `build_module.py`, for `natives/` and the engine's files in the library | `PORT_COUNTS=0` |
| `counts/engine.txt` (not made yet) | the same for the engine | `rebuild.py --only engine` | `PORT_COUNTS=0` |
| `titles/<id>.heat.txt` | which of the game's functions run, which run all the time: addresses only | `build_module.py`: they lie together in the library instead of spread over 74 MB | `PORT_HEAT=0` |

Of everything counted in the library four fifths happen in our own functions, one fifth in translated ones. The counts of translated
functions are not in the repository; `tools/counts.py` refuses to write them, and the address list says nothing about branches in them.

## How they are used
- `llvm-profdata` turns the text into the compiler's own form on the player's PC (it comes with the fetched LLVM). An LLVM folder from
  before this has none: the build says so in a line and goes on without counts.
- A function that changed since the training has another checksum and is compiled without its counts. The build names the hottest of those.
- A function that never ran in the training has no line and is compiled as always, not as unimportant.
- One line of each text stands for everything that is not ours: how many parts ran about how often, no names. The compiler calls "hot" what
  makes up 99 % of all counts, and small what is left after 99.9999 %. Without that line both limits lay too high (4 and 24 times), and our own
  functions of the middle were inlined less or made small. With it, and with where calls through pointers go, the hot ones come out as
  in a library trained in full (the hot functions of the animation, skinning and draw list jobs within 4 instructions of it; compiled one by one, 2026-12-28).
- What is still missing against a full training: the branches in the game's own functions, 15 to 16 % of all counts.
- With another text only our own files are compiled again. With another address list all translated files are: renew it only for a release
  that translates again anyway.
- `PORT_HEAT=2` also compiles for size what never ran in the training. Off: a place nobody trained could become slower.
- `PORT_PGO=use:<file>` (counts of everything, from this PC's own training) comes before all of it.
- `PORT_ENGINE_PGO=gen|use:<file>`, `PORT_ENGINE_LTO=1`: the engine with counts of its own, and optimized across its files. `PORT_BUILD=<folder>`
  builds beside the usual folder.

## What it brings
Measured 2026-12-28 on four slow cores, four rounds, before the line for the rest was there: a dense place +0.6 % (full training +4.9 %), another
+10.8 % (+11.7 %). The engine's counts have not been measured. `-Which list,list+engine,trained` answers both. `tools/compare_counts.ps1` builds the library in five ways beside the usual folder (no counts, ours, ours and the list, also the rest
for size, counts of everything) and plays the same scenes with them in turns; `-Engine` does it with the engine, `-Isa v2` for processors without AVX2.

## Before a release
`tools/train.ps1 -Engine -Keep` under the shared lock: counts on both processor levels (the fastest functions have another control flow without
AVX2), makes the libraries and the engine again, writes the three files. Look at them, then commit.

## Why Setup does not train
- Without a save only the opening can be played: a crater with fire and smoke, no traffic, no crowds. What the city needs would count as "never ran".
- A counting library, the run and the second build make Setup longer by about 15 to 28 minutes on a PC with four slow cores (estimated from the
  processor time of the builds, not measured).
- A run on a slow disk that never gets past the title gives counts that make everything look unimportant: slower than none.
