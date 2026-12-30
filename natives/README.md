# natives/ -- the game's heaviest code, written for the PC

The game's PS3 code is translated instruction by instruction: it runs, but it spends many cycles and cannot be optimized. What
costs the most is written again here as ordinary C / C++ for a PC processor, takes the place of the translated function, and is then
made fast. It does what the original did, not how, and not to the last bit (`spu/njob.h` says what has to stay the same).

- `spu/`: SPU jobs. One file per job module; `spu/native.h` says how a function is taken over.
- `main/`: functions of the game's main thread (C++), through the hook slots in `titles/BCUS98119.hooks.txt`.

A native that meets something it does not know declines, and the translated code runs. `tools/check_native.py` says in a
second whether one file compiles. The replay of recorded jobs finds mistakes: whole numbers, addresses and lists have to be the same,
positions, colours and sound may differ within the limits the file names.
