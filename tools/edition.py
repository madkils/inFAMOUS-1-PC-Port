#!/usr/bin/env python3
"""Another edition of the game: finds the port's addresses in its program, and makes the port's sources fit it.

    python tools/edition.py --elf EBOOT.elf --title-id BCES00220 --out work/edition

The port was written with the program of titles/BCUS98119.json: its hooks, its PC functions (natives/) and what it
reads of the game's memory are addresses in that one. (The copy it came from calls itself the American disc, BCUS98119, and so it is called
"American" here and in the sources. But the disc's label beside it says BCES-00609, and the public lists of programs have it as the European
discs' 1.00. The real American disc's is another program, and comes through here like every other edition.) Another edition's program is the same source compiled again: every function
and constant may lie a little further on, and a few functions are really different.

Writes <out>/title.json (the keys of titles/BCUS98119.json) and <out>/report.txt, and for a program whose addresses moved the lists
that belong to it. <out>/program.shape says how that program is built, in hashes, as the .shape file below does: no code, no data. A report
brings it along (tools/report.ps1), so an edition that nobody of the port's makers has can be fitted all the same. tools/rebuild.py --title-file <out>/title.json does the rest: it calls mirror(), which copies engine/, natives/ and
port/ to <out>/src with the addresses in them changed, and builds the game's library from there. So the American program is built from the
sources as they are, and no address costs anything while the game runs. A program with the same bytes under another title ID is the American one.

The engine is one finished program for every edition. It looks its few hundred addresses up in a table, and <out>/edition.txt, which goes
beside it, says where this program has them (engine/include/ps3emu/ps3_edition.h, port/edition.cpp).

Exit 0 = this program can be used, 3 = it cannot (the last line says why, for the player), 1 = a fault of the port.

How an address is found
  titles/BCUS98119.shape is what is known of the American program: for every function its length, a hash over its instructions and
  what it refers to, and for every constant a hash of its bytes. No code and no data. Made by --learn from that program, once.
  The hash leaves out what the linker writes, and only that: the target of a branch out of the function, the place in the table of
  contents (a number added to r2), and the place in a source file's own table of addresses (a number added to a register that was
  loaded from the table of contents and points there). Every other number counts, so the same hash means the same places in the
  game's structures. What was left out is not lost: it names an address, and an address of the American program must be the same
  other one wherever it is used. One contradiction, and it counts as not found; so does one that only one place speaks of and that went
  another way than its neighbours. An address that is not found, in something the port
  cannot do without, stops here: nothing is ever built with a wrong one.

What is used of the port
  A PC function runs only where the game's own function, and every one whose work it does too, has the same hash (or does the
  same in another order: meaning(), titles/reviewed.txt), and where every variable it uses was found (uses_of()). Else the translated
  function runs. A part of the port in PARTS is left out when an address of it is missing. Everything else has to be there; what is not is
  in report.txt, and in Setup's log.

In the sources (natives/, port/, the engine's files with inf1 in their names) an address is written with all eight digits, 0x00286658,
or as the function's name, func_00286658. A number that looks like one but is none has to stand in titles/numbers.txt. --check looks for
mistakes.
"""
import argparse
import bisect
import collections
import difflib
import glob
import hashlib
import json
import os
import re
import shutil
import struct
import sys
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
US = "BCUS98119"                                     # the edition the port was written with
TITLES = os.path.join(ROOT, "titles")
SHAPE = os.path.join(TITLES, US + ".shape")
NUMBERS = os.path.join(TITLES, "numbers.txt")
REVIEWED = os.path.join(TITLES, "reviewed.txt")
sys.path[:0] = [os.path.join(ROOT, "engine", "tools"), os.path.join(ROOT, "port", "tools")]
BLOCK = 4096                                         # how many bytes of a constant are compared at most


class Unusable(Exception):
    """This program cannot be used; the text is for the player."""


# ---- a program ---------------------------------------------------------------------------------------------------------------
class Program:
    """A decrypted PS3 program: its parts, its functions, and what they refer to."""

    def __init__(self, data):
        self.d = data
        if data[:6] != b"\x7fELF\x02\x02" or len(data) < 64:
            raise Unusable("This is not a decrypted PS3 program.")
        entry, phoff, shoff = struct.unpack_from(">QQQ", data, 24)
        phnum, _, shnum = struct.unpack_from(">HHH", data, 56)
        heads = [struct.unpack_from(">IIQQQQQQ", data, phoff + 56 * i) for i in range(phnum)]
        self.heads = heads
        self.load = [(va, va + size, off) for t, _, off, va, _, size, _, _ in heads if t == 1 and size]
        parts = [struct.unpack_from(">IIQQQQ", data, shoff + 64 * i) for i in range(shnum)]
        parts = [(va, va + size, flags) for _, kind, flags, va, _, size in parts if kind == 1 and flags & 2 and size]
        at = next((i for i, p in enumerate(parts) if p[0] <= entry < p[1]), 0)
        code = [p for p in parts if p[2] & 4]
        if len(self.load) != 2 or not code or not 0 < at < len(parts) - 1:
            raise Unusable("This program is not built like the game's.")
        self.lo, self.code_end = code[0][0], code[-1][1]
        # the linker's three tables lie one behind the other: each source file's own addresses, function descriptors, contents
        self.own, self.descriptors, self.contents = (p[:2] for p in parts[at - 1:at + 2])
        self.toc = self.u32(entry + 4)
        self.first_end, self.data = self.load[0][1], self.load[1][0]
        self.end = max(va + size for t, _, _, va, _, _, size, _ in heads if t == 1)
        self.jumps = {a: n for n, a in self.library().items()}

    def bytes(self, va, n):
        for lo, hi, off in self.load:
            if lo <= va < hi:
                return self.d[off + va - lo:off + min(va + n, hi) - lo]
        return b""

    def u32(self, va):
        b = self.bytes(va, 4)
        return int.from_bytes(b, "big") if len(b) == 4 else None

    def library(self):
        """{ID of a function of the PS3's libraries: the code here that jumps to it}. The program lists them by ID, the same in every program; the jumps
        themselves all look alike, and which place of the list each one reads depends on what else is in it."""
        head, ids = next((self.d[off:off + 40] for t, _, off, _, _, size, _, _ in self.heads if t == 0x60000002 and size >= 40), b""), {}
        at, end = struct.unpack_from(">II", head, 24) if len(head) == 40 else (0, 0)
        while at < end:                                                        # one library after another
            h = self.bytes(at, 44)
            if len(h) < 44:
                break
            (n,), (names, places) = struct.unpack_from(">H", h, 6), struct.unpack_from(">II", h, 20)
            ids.update({places + 4 * i: self.u32(names + 4 * i) for i in range(n)})
            at += h[0] or 44
        found, words = {}, struct.unpack(">%dI" % ((self.code_end - self.lo) // 4), self.bytes(self.lo, self.code_end - self.lo))
        for i, w in enumerate(words[:-2]):                                     # li r12, 0; oris r12, r12, high; lwz r12, low(r12)
            if w == 0x39800000 and words[i + 1] >> 16 == 0x658C and words[i + 2] >> 16 == 0x818C:
                place = ((words[i + 1] & 0xFFFF) << 16) + ((words[i + 2] & 0xFFFF ^ 0x8000) - 0x8000)
                if place in ids:
                    found.setdefault(ids[place], self.lo + 4 * i)
        return found

    def in_table(self, a):
        """an address of the linker's: what lies there is another address"""
        return self.own[0] <= a < self.own[1] or self.contents[0] <= a < self.contents[1]

    def functions(self):
        """[(address, length in words, hash, [(word, what it refers to)])] in the order of the addresses"""
        lo, hi = self.lo, self.code_end
        words = struct.unpack(">%dI" % ((hi - lo) // 4), self.bytes(lo, hi - lo))
        starts = {f for f, _ in struct.iter_unpack(">II", self.bytes(self.descriptors[0], self.descriptors[1] - self.descriptors[0]))}
        for i, w in enumerate(words):
            if w & 0xFC000001 == 0x48000001:                                   # bl
                starts.add(_target(w, lo + 4 * i))
        starts = {s for s in starts | {lo, *self.jumps} if lo <= s < hi}
        while True:                                                            # and what a function jumps to at its end
            order, more = sorted(starts), set()
            for k, s in enumerate(order):
                end = order[k + 1] if k + 1 < len(order) else hi
                w = words[(end - lo) // 4 - 1]
                if w & 0xFC000001 == 0x48000000 and lo <= _target(w, end - 4) < hi and not s <= _target(w, end - 4) < end:
                    more.add(_target(w, end - 4))
            if more <= starts:
                break
            starts |= more
        # a jump to the PS3's libraries is the function it reaches, whichever place of the list it reads
        reaches = {s: (hashlib.sha1(b"library %08X" % n).hexdigest()[:10], []) for s, n in self.jumps.items()}
        return [(s, (e - s) // 4) + (reaches.get(s) or self._look(s, words[(s - lo) // 4:(e - lo) // 4])) for s, e in zip(order, order[1:] + [hi])]

    def indirect(self, f):
        """where in a function a call through a pointer stands (bctrl, blrl)"""
        return [i for i, (w,) in enumerate(struct.iter_unpack(">I", self.bytes(f[0], 4 * f[1]))) if w & 0xFC0003FF in (0x4C000421, 0x4C000021)]

    def _look(self, start, words):
        """(hash, references) of one function. known: what a register holds, where that is an address the linker gave it."""
        end, out, refs, known, later = start + 4 * len(words), list(words), [], {}, {}
        # r14 to r31 outlive calls: one that only ever gets the address of the file's table has it from there to the end
        loads = collections.defaultdict(set)
        for w in words:
            r = _written(w)
            if 14 <= r <= 31 and not (w >> 26 == 58 and w >> 16 & 31 == 1):      # (not where it is given back at the end)
                loads[r].add(w & 0xFFFF if w >> 26 == 32 and w >> 16 & 31 == 2 else None)
        stays = {r for r, v in loads.items() if len(v) == 1 and None not in v}
        held, dead = {}, False                                                   # held: what those have been given; dead: no way leads on from here
        for i, w in enumerate(words):
            if i in later:                                                       # a jump from further up comes in here
                came = later.pop(i)
                known = {**came, **held} if dead else {r: v for r, v in {**came, **known}.items() if came.get(r, v) == known.get(r, v)}
                dead = False
            elif dead:                                                           # (only from further down, or through a table)
                known, dead = dict(held), False
            op, rt, ra = w >> 26, w >> 21 & 31, w >> 16 & 31
            if op in (16, 18):
                to = _target(w, start + 4 * i)
                if not start <= to < end:
                    out[i] = w & (0xFC000003 if op == 18 else 0xFFFF0003)
                    refs.append((i, to))
                elif to > start + 4 * i and not w & 1:
                    k = (to - start) // 4
                    had = later.get(k, known)
                    later[k] = {r: v for r, v in {**had, **known}.items() if had.get(r, v) == known.get(r, v)}
                if op == 18 and not w & 1:
                    dead = True
            elif 32 <= op <= 55 or op in (14, 58, 62):
                n = (w & 0xFFFF ^ 0x8000) - 0x8000
                n &= ~3 if op in (58, 62) else ~0
                if ra == 2 and op != 14 or ra in known:
                    a = (self.toc if ra == 2 else known[ra]) + n
                    if ra == 2 or self.own[0] <= a < self.own[1]:                # the linker's number, not the source's
                        out[i] = w & 0xFFFF0000 | (w & 3 if op in (58, 62) else 0)
                    refs.append((i, a))
                    if op == 14 or op == 32 and self.in_table(a):
                        known[rt] = a if op == 14 else self.u32(a)
                        if rt in stays:
                            held[rt] = known[rt]
                        continue
            if op == 19 and w >> 1 & 0x3FF in (16, 528) and not w & 1 and rt & 20 == 20:
                dead = True                                                      # blr, bctr
            if op in (16, 18, 19, 17) and w & 1 or op == 17:                     # a call: only r14 to r31 are as before
                known = {r: v for r, v in known.items() if r > 13}
            if op == 31 and w >> 1 & 0x3FF == 444 and rt == w >> 11 & 31 and rt in known:      # mr
                known[ra] = known[rt]
            elif op == 46:                                                       # lmw
                known = {r: v for r, v in known.items() if r < rt}
            else:
                known.pop(_written(w), None)
                if op == 31 or 32 <= op <= 55 and op & 1 and op != 47:          # both that a word may write; the base moves along
                    known.pop(rt, None)
                    known.pop(ra, None)
        return hashlib.sha1(struct.pack(">%dI" % len(out), *out)).hexdigest()[:10], refs


def _target(w, at):
    n = (w & 0x3FFFFFC ^ 0x2000000) - 0x2000000 if w >> 26 == 18 else (w & 0xFFFC ^ 0x8000) - 0x8000
    return n if w & 2 else at + n


def _written(w):
    """the general register an instruction writes, -1: none"""
    op = w >> 26
    if op in (7, 8, 12, 13, 14, 15, 32, 33, 34, 35, 40, 41, 42, 43, 58):
        return w >> 21 & 31
    if 20 <= op <= 30:
        return w >> 16 & 31
    if op == 31:                                                                 # (what gives its result in rA; the others in rT)
        x = w >> 1 & 0x3FF
        return w >> 16 & 31 if x in (24, 26, 27, 28, 58, 60, 124, 284, 316, 412, 444, 476, 536, 539, 792, 794, 824, 826, 827, 922, 954, 986) else \
            -1 if x in (0, 32, 144, 467, 598, 854, 86, 246, 278, 1014, 150, 214, 151, 183, 215, 247, 407, 439, 149, 181, 663, 727, 983, 231, 487, 199, 167, 135, 103,
                        359, 7, 39, 71, 6, 38, 535, 567, 599, 631, 647, 679, 519, 551, 903, 935, 775, 807) else w >> 21 & 31
    return -1


# What an instruction does, as far as meaning() knows it. {number: the registers it reads}, the ones whose order does not matter first
_ALU = {266: "+ab", 40: "ab", 28: "+sb", 444: "+sb", 316: "+sb", 476: "+sb", 124: "+sb", 60: "sb", 412: "sb", 235: "+ab", 233: "+ab", 24: "sb", 536: "sb",
        27: "sb", 539: "sb", 954: "s", 922: "s", 986: "s", 104: "a", 26: "s", 58: "s"}
_FLOAT = {21: "+AB", 20: "AB", 18: "AB", 25: "+AC", 23: "ABC", 29: "+ACB", 28: "+ACB", 30: "+ACB", 31: "+ACB", 72: "B", 40: "B", 264: "B", 12: "B", 15: "B", 815: "B", 846: "B"}


def meaning(p, f, back):
    """A hash of what a function does that is the same when the compiler only put independent instructions in another order, or the
    two sides of a sum the other way round: what each register and the memory hold at the end of every piece of straight code.
    back(address) = the American program's address, None: not known. "--------": says nothing about this one."""
    start, n, _, refs = f
    refs, words = {i: back(a) for i, a in refs}, struct.unpack(">%dI" % n, p.bytes(start, 4 * n))
    jumps = {i: (_target(w, start + 4 * i) - start) // 4 for i, w in enumerate(words) if w >> 26 in (16, 18) and i not in refs}
    if None in refs.values() or any(w >> 26 == 19 and w >> 1 & 0x3FF == 528 and not w & 1 for w in words):      # a jump through a table
        return "-" * 8
    heads = sorted({0, *jumps.values()})
    place = {i: k for k, i in enumerate(heads)}
    done, now, chain = [], {}, ""

    def h(*x):
        return hashlib.sha1(repr(x).encode()).hexdigest()[:16]

    def get(r):
        return now.get(r) or chain + r

    def whole(*x):                                                               # everything up to here, by the registers' names
        nonlocal chain
        chain = h(chain, x, sorted(now.items()))
        now.clear()

    for i, w in enumerate(words):
        if i in place:
            whole("head", place[i])
        op, t, a, b, c, x = w >> 26, w >> 21 & 31, w >> 16 & 31, w >> 11 & 31, w >> 6 & 31, w >> 1 & 0x3FF
        base = get("r%d" % a) if a else "0"
        n16 = w & 0xFFFF
        if op in (16, 18):
            whole(w & (0xFC000003 if op == 18 else 0xFFFF0003), refs[i] if i in refs else ("jump", place[jumps[i]]))
        elif op in (14, 15, 32, 34, 40, 42, 48, 50) or op == 58 and w & 3 != 1:
            at = ("at", refs[i]) if i in refs else (base, n16)
            now[("f%d" if op in (48, 50) else "r%d") % t] = h(at) if op == 14 else h(op, w & 3 if op == 58 else 0, at, chain, now.get("memory"))
        elif op in (36, 38, 44, 52, 54) or op == 62 and not w & 3:
            now["memory"] = h(op, ("at", refs[i]) if i in refs else (base, n16), get(("f%d" if op in (52, 54) else "r%d") % t), now.get("memory"))
        elif op in (24, 25, 26, 27) or op == 21 and not w & 1:
            now["r%d" % a] = h(op, get("r%d" % t), w & 0xFFFF)
        elif op in (20, 30) and not w & 1:                                       # rotate; what keeps some of the old bits reads them too
            now["r%d" % a] = h(op, get("r%d" % t), n16 & (0xFFFF if op == 20 or w & 16 == 0 else 0x7FF), get("r%d" % b) if op == 30 and w & 16 else 0, get("r%d" % a))
        elif op in (10, 11):
            now["c%d" % (t >> 2)] = h(op, t & 1, get("r%d" % a), n16)
        elif op == 31 and x in (0, 32):
            now["c%d" % (t >> 2)] = h(op, x, t & 1, get("r%d" % a), get("r%d" % b))
        elif op == 31 and x in _ALU and not w & 1 or op in (59, 63) and not w & 1 and (x in _FLOAT or x & 31 in _FLOAT and x & 31 >= 18):
            how = _ALU[x] if op == 31 else _FLOAT[x if x in _FLOAT and x > 31 or x & 31 < 18 else x & 31]
            regs = [get(("r%d" if op == 31 else "f%d") % {"a": a, "s": t, "b": b, "A": a, "B": b, "C": c}[k]) for k in how.strip("+")]
            if how[0] == "+":
                regs[:2] = sorted(regs[:2])
            now[("r%d" if op == 31 else "f%d") % (a if "s" in how else t)] = h(op, x if op == 31 or x & 31 < 18 else x & 31, regs)
        else:
            whole(w & 0xFFFF0000 if i in refs else w, refs.get(i))
    whole("end")
    return chain[:8]


# ---- what is known of the American program ------------------------------------------------------------------------------------
def _steps(numbers):
    """each number less the one before it: small numbers, which a packed file likes"""
    return [b - a for a, b in zip([0] + numbers, numbers)]


def _sums(steps):
    out, a = [], 0
    for s in steps:
        a += s
        out.append(a)
    return out


def constant(p, starts, a, n):
    """A hash of n bytes at a, without the addresses among them. starts: where the program's functions begin."""
    a, n = a & ~3, n + (a & 3)
    b = bytearray(p.bytes(a, n))
    words = [w for w, in struct.iter_unpack(">I", b[:len(b) & ~3])]
    # a jump table's entries, counted from the table: which place in the function. Three in a row, or it is just a number
    to = [a + w - 0x100000000 for w in words]
    into = [bisect.bisect_right(starts, x) - 1 if not x & 3 and p.lo <= x < p.code_end else -1 for x in to]
    if len({w for w, k in zip(words, into) if k >= 0}) < 2:
        into = [-1] * len(into)
    for i, w in enumerate(words):
        if p.lo <= w < p.end:
            b[4 * i:4 * i + 4] = b"addr"
        elif into[i] >= 0 and any(into[max(k, 0):k + 3] == [into[i]] * 3 for k in (i - 2, i - 1, i)):
            b[4 * i:4 * i + 4] = struct.pack(">I", to[i] - starts[into[i]])
    return hashlib.sha1(b).hexdigest()[:8]


def constants(p, addresses):
    """[(address, length)]: from each one that the code uses up to the next thing, where the program brings the bytes along. The next thing
    may be one that only a table points to."""
    order = sorted(a for a in set(addresses) if p.code_end <= a < p.end and not p.in_table(a) and not p.descriptors[0] <= a < p.descriptors[1])
    ends = {p.first_end, p.load[1][1], p.own[0], p.descriptors[0], p.contents[0], p.end, *order}
    for lo, hi in ((p.code_end, p.first_end), p.load[1][:2]):
        ends |= {w for w, in struct.iter_unpack(">I", p.bytes(lo, hi - lo & ~3)) if p.code_end <= w < p.end}
    ends = sorted(ends)
    return [(a, min(ends[bisect.bisect_right(ends, a)], a + BLOCK) - a) for a in order]


def number_hash(w):
    """for a number in a file's table, where others are addresses: bigger than any address. (The number itself is the game's: not kept)"""
    return 1 << 32 | int(hashlib.sha1(b"number %d" % w).hexdigest()[:8], 16)


def learn(p):
    f = p.functions()
    tables = {a for x in f for _, a in x[3] if p.in_table(a)}
    tables = sorted(tables | {a + 4 for x in f for i, a in x[3] if a in tables and p.u32(x[0] + 4 * i) >> 26 in (50, 58)})      # (eight bytes)
    hold = [p.u32(a) or 0 for a in tables]
    kept = [w if p.lo <= w < p.end else number_hash(w) for w in hold]
    used, starts = constants(p, [a for x in f for _, a in x[3]] + hold), [x[0] for x in f]
    return {"program": hashlib.sha256(p.d).hexdigest(), "code": [p.lo, p.code_end], "first_end": p.first_end, "data": p.data, "end": p.end, "toc": p.toc,
            "starts": _steps(starts), "jumps": _steps(sorted(p.jumps)), "hash": "".join(x[2] for x in f), "alike": "".join(meaning(p, x, lambda a: a) for x in f),
            "refs": [len(x[3]) for x in f], "words": [n for x in f for n in _steps([r[0] for r in x[3]])], "to": _steps([r[1] for x in f for r in x[3]]),
            "indirect": [_steps(p.indirect(x)) for x in f], "spu": spu_parts(p), "tables": _steps(tables), "hold": _steps(kept),
            "constants": _steps([a for a, _ in used]), "bytes": "".join(constant(p, starts, a, n) for a, n in used), "lengths": [n for _, n in used]}


class Shape:
    """titles/BCUS98119.shape, unpacked"""

    def __init__(self, s):
        self.__dict__.update({k: s[k] for k in ("program", "first_end", "data", "end", "toc")})
        self.lo, self.code_end = s["code"]
        starts, words, to, at = _sums(s["starts"]), s["words"], _sums(s["to"]), 0
        self.functions = []                                                    # as Program.functions gives them
        for i, (a, b, n) in enumerate(zip(starts, starts[1:] + [self.code_end], s["refs"])):
            self.functions.append((a, (b - a) // 4, s["hash"][10 * i:10 * i + 10], list(zip(_sums(words[at:at + n]), to[at:at + n]))))
            at += n
        self.starts, self.alike = starts, [s["alike"][8 * i:8 * i + 8] for i in range(len(starts))]
        self.indirect, self.spu = [_sums(x) for x in s["indirect"]], s["spu"]
        self.blobs = {at: name for name, at, _ in self.spu}
        self.index = {a: i for i, a in enumerate(starts)}
        self.jumps = set(_sums(s.get("jumps", [])))                            # those to functions of the PS3's libraries (0.1.2's reports have none)
        self.tables = dict(zip(_sums(s["tables"]), _sums(s["hold"])))
        # A file's own table is reached through one entry of the program's: the address 32 KB behind that table's beginning. What lies there belongs
        # to another file, or is nothing. So such an entry holds no address of anything, and goes by its own file, not by what is where it points.
        # holds: what the other entries hold
        contents, aims = self.toc - 0x8000, set()
        for _, _, _, refs in self.functions:
            into = [a for _, a in refs if a in self.tables and a < contents]
            aims |= {a for _, a in refs if a >= contents and any(-0x8000 <= x - self.tables.get(a, 0) < 0x8000 for x in into)} if into else set()
        self.holds = {a: w for a, w in self.tables.items() if a not in aims}
        self.constants = {a: (n, s["bytes"][8 * i:8 * i + 8]) for i, (a, n) in enumerate(zip(_sums(s["constants"]), s["lengths"]))}

    def around(self, a):
        """the number of the function that holds this address of code"""
        return bisect.bisect_right(self.starts, a) - 1


def spu_parts(p):
    """[(name, address, hash)] of the SPU programs in the executable, with the names that tools/rebuild.py gives them; the job modules
    are named by their content already"""
    import extract_spu_images
    import lift_relocmods
    shift = p.load[0][0] - p.load[0][2]
    found = [("spu_%04d_at_%08X" % (n, at), at, size) for n, (at, size) in enumerate(extract_spu_images.find_spu_images(p.d))]
    found += [("relocmod_%08x" % (at + shift), at, size) for at, size, _ in lift_relocmods.find_blobs(p.d)]
    return [(name, at + shift, hashlib.sha1(p.d[at:at + size]).hexdigest()[:16]) for name, at, size in found]


def reviewed():
    """{(American function, hash of another edition's)}: titles/reviewed.txt"""
    with open(REVIEWED, encoding="utf-8") as f:
        return {(int(x[0], 16), x[1]) for x in (line.split() for line in f) if x and x[0][0] != "#"}


def write_shape(p, path):
    with open(path, "wb") as f:
        f.write(zlib.compress(json.dumps(learn(p), separators=(",", ":")).encode(), 9))


def shape():
    with open(SHAPE, "rb") as f:
        return Shape(json.loads(zlib.decompress(f.read())))


# ---- the two side by side -----------------------------------------------------------------------------------------------------
def most(said):
    """{answer: (are the bytes there the right ones?, sure witnesses, all witnesses)} -> the answer that counts, None: it is not certain"""
    said = {y: n for y, n in said.items() if n[0]} or said
    if len(said) == 1:
        return next(iter(said))
    first = max(said, key=lambda y: said[y])
    sure, every = (sum(n[k] for y, n in said.items() if y != first) for k in (1, 2))
    return first if said[first][1] > 4 * sure and said[first][2] > every else None


class Match:
    """Which function of another program is which of the American one, and where an address went.

    same[i]    = j: American function i is function j there, with the same hash
    like[i]    = j: the same function, which does the same in another order (meaning())
    changed[i] = j: it stands at this function's place, or is called where that one was called, and is different"""

    def __init__(self, us, p):
        self.us, self.p, self.new = us, p, p.functions()
        self.places = [x[0] for x in self.new]
        self.there = {x[0]: j for j, x in enumerate(self.new)}
        self.same, self.like, self.changed, self.more, self.unsure = {}, {}, {}, [], set()
        a, b = [x[2] for x in us.functions], [x[2] for x in self.new]
        count = collections.Counter(a), collections.Counter(b)
        alone = {h for h, n in count[0].items() if n == count[1][h] == 1}
        self.alone = {i for i, h in enumerate(a) if h in alone}                # nothing else looks like these: they are what they are taken for
        for i, j, n in difflib.SequenceMatcher(None, a, b, autojunk=False).get_matching_blocks():      # the same order
            if n > 1 or n and a[i] in alone:
                self.same.update(zip(range(i, i + n), range(j, j + n)))
        where = {h: j for j, h in enumerate(b)}                                # what lies in another order, where nothing else has this hash
        self.same.update({i: where[h] for i, h in enumerate(a) if h in alone and i not in self.same})
        for _ in range(20):
            taken = set(self.same.values())
            for way in (1, -1):                                                # its neighbours
                for i in range(len(a))[::way]:
                    j = self.same.get(i - way, -2) + way
                    if i not in self.same and 0 <= j < len(b) and a[i] == b[j] and j not in taken:
                        self.same[i] = j
                        taken.add(j)
            self._ask()                                                        # what matched functions call says which function is meant
            moved = False
            for i, (start, _, h, _) in enumerate(us.functions):
                said = self.asked.get(start)
                if not said:
                    continue
                j = self.there.get(next(iter(said))) if len(said) == 1 else None
                if j is None or b[j] != h:
                    moved |= self.same.pop(i, None) is not None
                elif self.same.get(i) != j:
                    self.same[i], moved = j, True
            if not moved:
                break
        twice = collections.Counter(self.same.values())
        # one of several that are alike, and not as many of them here, and nobody calls it: which one is it?
        self.same = {i: j for i, j in self.same.items() if twice[j] == 1 and (count[0][a[i]] == count[1][a[i]] or us.starts[i] in self.asked
                                                                             or self.same.get(i - 1) == j - 1 and self.same.get(i + 1) == j + 1)}
        self._ask()
        self.known = sorted(x for x in self.asked if x >= us.code_end)
        self.came = {next(iter(said)): x for x, said in self.asked.items() if len(said) == 1}
        self.reached = sorted(y for y in self.came if y >= p.code_end)
        taken, whole = set(self.same.values()), {**self.same}
        for i, (start, _, _, _) in enumerate(us.functions):                    # the rest: by who calls it, or by its two neighbours
            if i in self.same:
                continue
            said = self.asked.get(start, {})
            j = self.there.get(next(iter(said))) if len(said) == 1 else None
            if j is None and not said:
                j = whole[i - 1] + 1 if i - 1 in whole else None
                k = next((k for k in range(i + 1, min(i + 9, len(a))) if k in self.same), None)
                j = j if j is not None and k is not None and self.same[k] - j == k - i else None
            if j is not None and j < len(b) and j not in taken:
                if us.starts[i] not in us.jumps and self.new[j][0] not in p.jumps:
                    self.changed[i] = whole[i] = j
                taken.add(j)
        for i, j in whole.items():
            self.came.setdefault(self.new[j][0], us.starts[i])
        self.like = {i: j for i, j in self.changed.items() if us.alike[i] != "-" * 8 and meaning(p, self.new[j], self.back) == us.alike[i]}
        for i, j in self.changed.items():
            if (us.starts[i], self.new[j][2]) in reviewed():
                self.like[i] = j
        self.changed = {i: j for i, j in self.changed.items() if i not in self.like}
        self.good = {**self.same, **self.like}
        for i, j in self.like.items():                                         # these know addresses, too, that nothing else may use
            mine = {a for _, a in us.functions[i][3]}
            self.more += [(self.back(y), y) for y in {a for _, a in self.new[j][3]} if self.back(y) in mine]
        self._ask()
        # not certain: an address with two answers; one that two of the American ones would have become (the one keeps it that has the same bytes
        # there, or that far more say so of); one that nobody certain speaks of
        k = sorted(x for x, said in self.asked.items() if len(said) == 1)
        went, here = [self.data(x) - x for x in k], collections.defaultdict(dict)
        for x in k:
            here[self.data(x)][x] = (self.alike_there(x, self.data(x)), self.sure[x], self.asked[x][self.data(x)])
        self.unsure = {x for x, said in self.asked.items() if len(said) > 1 or x >= us.code_end and not self.sure[x]}
        self.unsure |= {x for xs in here.values() if len(xs) > 1 for x in xs.keys() - {most(xs)}}
        # went another way than what lies beside it, and has one witness
        lone = {x for x, a, b, c in zip(k[1:], went, went[1:], went[2:]) if b not in (a, c) and x >= us.code_end and sum(self.asked[x].values()) == 1}
        # what reads something else than the others do that read the same in the American program: another function, or one that was changed
        # (and what only looks like one of several, with nothing that says which)
        self.strays = {i for i, j in self.same.items() if i not in self.certain and not self.sure[us.starts[i]] or any(
            self.data(x) not in (None, y) for (_, x), (_, y) in zip(us.functions[i][3], self.new[j][3]))}
        # constants with other bytes, and numbers in the files' tables that are others
        self.other = {a for a, (n, h) in us.constants.items() if a < p.load[1][1] and (self.data(a) is None or constant(p, self.places, self.data(a), n) != h)}
        for a, holds in us.holds.items():
            first = a if a in self.asked else a - 4
            if holds >> 32 and (self.data(first) is None or number_hash(p.u32(self.data(first) + a - first) or 0) != holds):
                self.other.add(first)
            elif not holds >> 32 and self.data(a) is not None and self.data(holds) not in (None, p.u32(self.data(a))):
                self.other.add(a)                                              # it holds the address of something else here
        self.unsure |= lone & self.other                                       # (and what lies there is something else, too)

    def alike_there(self, x, y):
        """Does y have the bytes that the American program has at x: those of a constant, or a number in a file's table?"""
        n, h = self.us.constants.get(x, (0, None))
        if h and x < self.p.load[1][1] and constant(self.p, self.places, y, n) != h:
            return False
        holds = self.us.holds.get(x, 0)
        return not holds >> 32 or number_hash(self.p.u32(y) or 0) == holds

    def _certain(self):
        """The matched functions that cannot be taken for others: nothing else looks like them, or they stand between two such ones with as many
        functions between those as in the American program."""
        ends = sorted(i for i in self.alone if i in self.same)
        certain = set(ends)
        for a, b in zip(ends, ends[1:]):
            by = self.same[a] - a
            if self.same[b] - b == by:
                certain.update(i for i in range(a + 1, b) if self.same.get(i) == i + by)
        return certain

    def _ask(self):
        """asked[address] = {the address there: how often}, from every matched function; sure[address] = how many of them are certain.
        Where they do not agree, far more of the sure ones decide (most()). Some functions look the same and one of them was taken for another, or
        one reads something else in this program: the more read an address, the more likely that is, and it is the wrong one that has to go."""
        every, sure = collections.defaultdict(collections.Counter), collections.defaultdict(collections.Counter)
        self.certain = self._certain()
        self.asked, self.sure = collections.defaultdict(collections.Counter), collections.Counter()

        def settle(x):
            y = most({y: (len(every[x]) == 1 or self.alike_there(x, y), sure[x][y], n) for y, n in every[x].items()})
            self.asked[x] = every[x] if y is None else collections.Counter({y: every[x][y]})
            self.sure[x] = sure[x][y] if y is not None else 0

        for i, j in self.same.items():
            for (_, x), (_, y) in zip(self.us.functions[i][3], self.new[j][3]):
                every[x][y] += 1
                sure[x][y] += i in self.certain
        for x, y in self.more:
            every[x][y] += 1
            sure[x][y] += 1
        for x in list(every):
            settle(x)
        held = set()
        for x, holds in self.us.holds.items():
            if holds < 1 << 32 and len(self.asked.get(x, ())) == 1:
                y = self.p.u32(next(iter(self.asked[x])))
                if y is not None:
                    every[holds][y] += 1
                    sure[holds][y] += self.sure[x] > 0
                    held.add(holds)
        for x in held:
            settle(x)

    def back(self, y):
        """the American address of one in this program, None: not known"""
        if y in self.came or y < self.p.code_end:
            return self.came.get(y)
        k = bisect.bisect_right(self.reached, y)
        if not 0 < k < len(self.reached):
            return None
        a, b = self.reached[k - 1], self.reached[k]
        return y + self.came[a] - a if self.came[a] - a == self.came[b] - b else None

    def data(self, x):
        said = self.asked.get(x, ())
        return next(iter(said)) if len(said) == 1 and x not in self.unsure else None

    def address(self, x):
        """Where an address of the American program is here, None: not known. Code only where the function is the same or does the same."""
        us, p = self.us, self.p
        if x in (us.toc, us.first_end, us.data):
            return {us.toc: p.toc, us.first_end: p.first_end, us.data: p.data}[x]
        if us.lo <= x < us.code_end:
            i = us.around(x)
            f, into = us.functions[i], x - us.starts[i]
            if i in self.same:
                return self.new[self.same[i]][0] + into
            if i in self.like:
                g = self.new[self.like[i]]
                if not into:
                    return g[0]
                calls = [sorted([n for n, a in h[3] if q.lo <= a < q.code_end] + more) for h, q, more in ((f, us, us.indirect[i]), (g, p, p.indirect(g)))]
                if into // 4 - 1 in calls[0] and len(calls[0]) == len(calls[1]):
                    return g[0] + 4 * calls[1][calls[0].index(into // 4 - 1)] + 4
            return None
        if us.first_end <= x < us.data:                                        # the room between the program's two pieces: nobody's
            return x if p.first_end <= x < p.data else None
        if x >= us.end:                                                        # behind it: the end, rounded up to a page
            return x if p.end == us.end else (p.end + 0xFFF) & ~0xFFF if x == (us.end + 0xFFF) & ~0xFFF else None
        if self.asked.get(x):
            return self.data(x)
        k = bisect.bisect_right(self.known, x)                                 # inside something: between the two places next to it that are known
        if not 0 < k < len(self.known):
            return None
        a, b = self.known[k - 1], self.known[k]
        if a in us.constants and a not in self.other and x < a + us.constants[a][0] and a < p.load[1][1]:
            return self.data(a) + x - a
        return x + self.data(a) - a if None not in (self.data(a), self.data(b)) and self.data(a) - a == self.data(b) - b else None

    def called(self, x):
        """the same for a function that is only called: it may have changed inside. Not one that only looks like others: that would be another one"""
        i = self.us.index.get(x)
        if i in self.strays:
            return None
        return self.address(x) or (self.new[self.changed[i]][0] if i in self.changed and self.data(x) else None)


# ---- the port's sources ----------------------------------------------------------------------------------------------------------
TOKEN = re.compile(r"""//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])*'|\bfunc_(?P<f>00[0-9A-F]{6})(?![0-9A-Fa-f])|\b0[xX](?P<n>00[0-9A-Fa-f]{6})(?=[uUlL]*\b)""", re.S)
SHORT = re.compile(r"""//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])*'|\b(?P<n>0[xX][1-9A-Fa-f][0-9A-Fa-f]{4,5}|[1-9][0-9]{4,6})(?=[uUlL]*\b)""", re.S)
ROW = re.compile(r'^    \{0x(00[0-9A-F]{6}), \w+, "(\w+)", .*\},[^\n]*\n', re.M)      # main_thread.cpp: a game function and the PC function for it
TREES = ("engine", "natives", "port")
NOWHERE = 0xFF000000                                 # + an American address: one that this program does not have. A hook there never runs

# What can be left out: (its name in the engine, which asks ps3_edition_has("name"); what it is; where its addresses are: files, or addresses
# in CALLERS)
PARTS = (
    ("archive", "the PC's way to read the archives", ("engine/libs/game/inf1_archive.c",)),
    ("film-threads", "fewer wake-ups for the films on TV screens", ("engine/libs/game/inf1_film_threads.c", "engine/libs/game/inf1_film_unseen.c")),
    ("saves", "saves: play time, pictures, more slots", ("engine/libs/game/inf1_savestate.c", "port/saves.cpp")),
    ("shadows-kept", "shadows that are kept between pictures", ("engine/libs/game/inf1_shadowcache.c", "engine/libs/game/inf1_shadowstill.c", "engine/libs/game/inf1_shadow_hold.h")),
    ("city", "the city kept on the graphics card", ("engine/libs/game/pc_city_game_inf1.c", "engine/libs/video/pc_city_src_inf1.c", "engine/include/ps3emu/pc_city_inf1.h")),
    ("motion", "motion vectors for DLSS and FSR", ("port/camera_view.cpp",)),
    ("census", "counting what is on the map", ("port/census.cpp",)),
    ("cheats", "cheats", ("port/cheats.cpp",)),
    ("options", "subtitles and camera speed in the menu", ("port/game_options.cpp",)),
    ("mouse", "the mouse turns the camera itself", ("port/mouse_camera.cpp",)),
    ("volumes", "volumes of music, voices and effects in the menu", ("port/sound_volumes.cpp",)),
    ("probe", "tests of the game's limits", ("port/spoons_probe.cpp",)),
    ("streets", "fuller streets", ("port/streets.cpp",)),
    ("test-play", "tests that play by themselves", ("port/test_play.cpp", "port/test_story.cpp")),
    ("films", "films that play by themselves", ("port/film_player.cpp",)),
    ("textures-ahead", "textures loaded ahead", ("port/texture_ahead.cpp",)),
    ("shape", "pictures of another shape than 16:9", ("port/wide_view.cpp",)),
    ("shadows-far", "shadows further away", (0x00568338,)),
    ("loading", "loading that does not wait for the clock", (0x0009C9C0, 0x0009CA58, 0x0009D27C)),
    ("films-ahead", "films without waiting", (0x00760C84, 0x00762480)),
    ("load-screen", "a shorter loading screen", (0x0023F6A0, 0x007687C8)),
    ("sound-end", "the sound's end without waiting", (0x00558AE0,)),
    ("notes", "notes in the log", (0x002C31F0, 0x002C7930, 0x0041FC38, 0x00287058)),
)
MAIN_THREAD = "natives/main/main_thread.cpp"
CALLERS = ("port/title_hooks.cpp", "port/main.cpp")   # where the parts are started

# The game's languages: it has seven title IDs in a list and looks up which it is (none of them: the first), and beside it for each the
# languages of that disc. The menu (F2) offers those. The game takes English for British and the other way round.
TITLE_IDS, LANGUAGES = 0x007208A0, 0x00720868
LANGUAGE = {1: ("english", "English"), 2: ("french", "French"), 3: ("spanish", "Spanish"), 4: ("german", "German"), 5: ("italian", "Italian"), 6: ("dutch", "Dutch"),
            7: ("portuguese", "Portuguese"), 8: ("russian", "Russian"), 9: ("korean", "Korean"), 10: ("chinese", "Chinese (traditional)"),
            11: ("chinese_s", "Chinese (simplified)"), 16: ("polish", "Polish"), 17: ("english", "English")}


# Where the only call of a function returns to, and that function. The one that calls may be another one here: the call is found all the same.
ONLY_CALLS = {0x00192E30: 0x00078AA0}

# What the port only wraps: its function does something of its own, and the game's own one runs inside it as it is. So that one has to be the
# same function, but a number or a variable that it reads may be another one: what the port itself reads there is asked for by its own address.
# (The port cannot do without these: a copy is not refused for a number that only the game's own code reads)
WRAPPED = {0x00078AA0, 0x0009D0D8, 0x003AA840}

# ---- which PC functions use a variable -------------------------------------------------------------------------------------------
PIECE = re.compile(r"""//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])*'""", re.S)
ATTRIBUTE = re.compile(r"__attribute__\s*\(\((?:[^()]|\([^()]*\))*\)\)|\balignas\s*\([^()]*\)|\btemplate\s*<[^{};]*?>(?=\s*[A-Za-z_])")
SPACE = re.compile(r'\s*(?:inline\s+)?(?:namespace\b\s*([\w:]*)|extern\s*"")\s*\{')
HOOK = re.compile(r"\bppu_hook_set\(0x(00[0-9A-F]{6}), (\w+)\)")
WORD = re.compile(r"\b[A-Za-z_]\w*")
KEYWORDS = {"if", "while", "for", "switch", "return", "void", "operator", "__attribute__", "static", "const"}
ONLY_CHECKS = "checked"                               # main_thread.cpp: from here on it is PS3_PC_MAIN1_CHECK's, which is for the port's makers


def apart(text, at="", till=""):
    """text up to the first of these signs that stands in no brackets, and where that is"""
    deep = 0
    for i, c in enumerate(text):
        if not deep and c in till:
            return text[:i], i
        deep += (c in "([{") - (c in ")]}")
        if not deep and c == "}" and at:
            return text[:i + 1], i
    return text, len(text)


def definitions(text, header=False):
    """What a C++ file defines at its top: [(names, words in it, addresses in it, who sees it, runs by itself?)].
    Who: 0 = this file, 1 = files that use this namespace, 2 = everybody. Runs: "object" = when its class does something for a new one ("name()"
    stands beside such a class's name). None: it cannot be told."""
    text = PIECE.sub(lambda x: " " if x[0][0] == "/" else '""' if x[0][0] == '"' else "0", text)
    found = []

    def add(names, body, open_, starts=False):
        found.append((names, set(WORD.findall(body)), {int(x["n"], 16) for x in TOKEN.finditer(body) if x["n"]}, seen if open_ or header else 0, starts))

    seen = 2

    for x in re.finditer(r"^[ \t]*#[ \t]*define[ \t]+(\w+)((?:\\\n|[^\n])*)", text, re.M):
        add({x[1]}, x[2], False)
    text = re.sub(r"^[ \t]*#(?:\\\n|[^\n])*", "", text, flags=re.M)
    spaces = []
    while text.strip():
        text = text.lstrip()
        if text[0] in "};":
            if text[0] == "}":
                if not spaces:
                    return None
                spaces.pop()
            text = text[1:]
            continue
        x = SPACE.match(text)
        if x:
            spaces.append(x[1])                                                # "" = without a name, None = extern "C"
            text = text[x.end():]
            continue
        starts = "constructor" in text[:apart(text, till="{;")[1]]
        head = ATTRIBUTE.sub(" ", apart(text, till="{;=")[0])
        function = "(" in head and text[apart(text, till="{;=")[1]:][:1] != "="
        whole, n = apart(text, function, ";")
        text = text[n + 1:]
        seen = 1 if any(spaces) and None not in spaces and 'extern ""' not in head else 2
        inside = "" in spaces or bool(re.match(r"\s*(?:static|const|constexpr|enum|struct|class|union|typedef|using)\b", head))
        if function:
            names = re.findall(r"\(\s*\*\s*(\w+)", head)[:1] or WORD.findall(head[:head.index("(")])[-1:]        # (a pointer to a function; a function)
            if not names or names[0] in KEYWORDS or names[0].isupper() and len(names[0]) > 2:
                return None
            add({names[0]}, whole, not inside, starts)
        elif re.match(r"\s*(?:static\s+)?enum\b", head):
            begin = whole.find("{") + 1
            if not begin:
                continue
            body, end = apart(whole[begin:], till="}")
            before = ""
            while body.strip():
                one, n = apart(body, till=",")
                body = body[n + 1:]
                name = WORD.findall(one)[:1]
                add(set(name), one if "=" in one else one + " " + before, not inside)      # (one without a value counts on from the one before)
                before = name[0] if name else ""
            add(set(re.findall(r"\benum\s+(?:class\s+|struct\s+)?(\w+)", head)) | set(WORD.findall(whole[begin + end + 1:])), whole[begin + end + 1:], not inside)
        elif re.match(r"\s*(?:static\s+|const\s+|constexpr\s+)*(?:struct|class|union)\b", head) and "{" in whole:
            begin = whole.index("{")
            body, end = apart(whole[begin + 1:], till="}")
            names = set(WORD.findall(re.sub(r".*\b(?:struct|class|union)\b", "", head))[:1]) | set(WORD.findall(apart(whole[begin + end + 2:], till="={")[0]))
            # (not its functions' names: whoever calls one has the class's name, or an object that was defined with it)
            made = {n + "()" for n in names if re.search(r"(?<!~)\b%s\s*\(" % n, body)}
            add(names | made, whole, not inside)
        else:                                                                  # variables, constants: one or more in a row
            while whole.strip():
                one, n = apart(whole, till=",")
                whole = whole[n + 1:]
                names = WORD.findall(apart(re.sub(r"<[^<>;]*>", " ", one), till="=[{(")[0])[-1:]
                add(set(names), one, not inside, starts="(" in one and "const" not in one.split("=")[0] or "object")
    return None if spaces else found


def uses_of(lost, texts, gone=frozenset()):
    """Which PC functions use one of these variables or call one of these functions (gone: "func_..."), themselves or through what they call:
    ({row's name}, {(file, address, name) of a hook}). None: something that is no function for one of the game's does, too, so it cannot be left out."""
    files, hooks = {}, []
    for f, text in texts.items():
        if f.startswith("natives/main/"):
            hooks += [(f, int(x[1], 16), x[2]) for x in HOOK.finditer(text)]
            files[f] = definitions(HOOK.sub(" ", ROW.sub("", text)), f.endswith(".h"))
            if files[f] is None:
                return None
    made = {n[:-2] for found in files.values() for x in found for n in x[0] if n.endswith("()")}       # classes that do something when one is made
    everywhere, here, outside, more = set(), {f: set() for f in files}, set(), True
    while more:
        more = False
        for f, found in files.items():
            for names, words, addresses, open_, starts in found:
                starts = bool(words & made) if starts == "object" else starts
                if names <= everywhere | here[f] and not starts:
                    continue
                if addresses & lost or words & gone or (words - {ONLY_CHECKS}) & (everywhere | here[f]) - names:
                    if starts or not names:
                        return None
                    (everywhere if open_ else here[f]).update(names)
                    outside |= names if open_ == 2 else set()
                    more = True
    others = [PIECE.sub(" ", text) for f, text in texts.items() if not f.startswith("natives/")]        # does anything else know one of them?
    if any(re.search(r"\b(?:namespace\s+game\b|game::)", text) for text in others):
        outside |= everywhere
    if outside and any(re.search(r"\b(?:%s)\b" % "|".join(sorted(n for n in outside if n[-1] != ")")), text) for text in others):
        return None
    rows = {x[2] for x in ROW.finditer(texts[MAIN_THREAD]) if x[2] in everywhere}
    return rows, {x for x in hooks if x[2] in everywhere | here[x[0]]}


def numbers():
    """({numbers that only look like addresses}, {addresses that do not look like one}): titles/numbers.txt"""
    kinds = {"number": set(), "address": set()}
    with open(NUMBERS, encoding="utf-8") as f:
        for x in (line.split() for line in f):
            if x and x[0][0] != "#":
                kinds[x[1].rstrip(":")].add(int(x[0], 16))
    return kinds["number"], kinds["address"]


def source_files(root):
    """every file that is compiled, or that something compiled reads: <tree>/..., with / (the engine's tests, too: CMake asks for some)"""
    for tree in TREES:
        for at, subs, names in os.walk(os.path.join(root, tree)):
            subs[:] = [s for s in subs if s not in ("docs", "__pycache__") and (s != "tests" or tree == "engine")]
            for n in names:
                yield os.path.relpath(os.path.join(at, n), root).replace("\\", "/")


def has_addresses(path):
    """Are this file's eight-digit numbers the game's addresses? In the engine only where it says so: the rest knows no game, or the next one."""
    return path.endswith((".c", ".cpp", ".h", ".inc")) and "/tests/" not in path and (not path.startswith("engine/") or "inf1" in os.path.basename(path))


def read(root, path):
    with open(os.path.join(root, *path.split("/")), encoding="utf-8", newline="") as f:
        return f.read()


TOKEN_OR_EA = re.compile(PIECE.pattern + r"|\bEA\(0x(00[0-9A-F]{6})\)", re.S)


def of_engine(path):
    """Is this one of the files that are in the engine's program? It is built once, for every edition: an address in it stands in EA()."""
    return has_addresses(path) and not path.startswith("natives/")


def engine_addresses(root):
    """[every address that the engine asks edition.txt for], in order"""
    return sorted({int(x[1], 16) for path in source_files(root) if of_engine(path) for x in TOKEN_OR_EA.finditer(read(root, path)) if x[1]})


class Edition:
    """One program, and what the port has to be like for it. plain: the sources fit as they are. absent: American addresses of functions that the
    port's own code calls and that this program's translation turned out not to have (untranslated())"""

    def __init__(self, elf, title_id, root=ROOT, absent=frozenset()):
        with open(elf, "rb") as f:
            data = f.read()
        self.title_id, self.root, self.absent, self.calls = title_id, root, frozenset(absent), {}
        self.sha = hashlib.sha256(data).hexdigest()
        with open(os.path.join(TITLES, US + ".json"), encoding="utf-8") as f:
            self.title = json.load(f)
        self.off, self.natives_off, self.spu, self.spu_off, self.lost, self.lost_calls = [], {}, {}, [], set(), set()
        self.used, self.sites, self.nothing, self.hooks_off, self.missing, self.languages = collections.defaultdict(set), {}, {}, set(), [], []
        self.plain = self.sha == self.title["eboot_elf_sha256"]
        self.known = self.plain and title_id == US                             # the very copy the port was written with
        if self.plain:
            return
        try:
            self.us, self.p = shape(), Program(data)
        except struct.error:
            raise Unusable("The game's program is damaged: a part of it is missing.") from None
        self.m = Match(self.us, self.p)
        try:
            self._fit()
        except Unusable as x:
            x.report = self.report()                                           # what was found and what was not, for whoever adds this edition
            raise

    def _fit(self):
        self.wrong = self.m.other | self.m.unsure
        if len(self.m.good) < 0.8 * len(self.us.starts):
            raise Unusable("This is not the program of the first inFAMOUS, or one that is too different from the ones this port knows.")
        self.numbers = numbers()[0]
        self._spu()
        self._sources()
        self.languages = self._languages()
        self.plain = self.languages in ([], [LANGUAGE[n] for n in (1, 2, 3)]) and not self.off and not self.natives_off and not self.spu_off and all(self.where(x) == x for x in self.used)

    # ---- what fits
    def address_in(self, path, x):
        """Is this eight-digit number in this file an address of the game's? In the SPU's code only the SPU programs' own ones are."""
        if path.startswith("natives/spu/"):
            return x in self.us.blobs
        return self.us.lo <= x < self.us.end + 0x1000 and x not in self.numbers

    def fits(self, x):
        """Is the function at this place the one the port was written for, and is what it reads?"""
        i, wrong = self.us.around(x), self.wrong
        return i in self.m.good and i not in self.m.strays and not any(a in wrong or self.us.holds.get(a) in wrong for _, a in self.us.functions[i][3])

    def hooked(self, x):
        """Can the port's function be put around the game's at this place?"""
        return self.fits(x) or x in WRAPPED and self.us.around(x) in self.m.good

    def where(self, x):
        return self.blobs.get(x) or self.sites.get(x) or self.m.address(x)

    def _only_calls(self):
        """{American address where the only call of a function returns to: the same here}"""
        for back, callee in ONLY_CALLS.items():
            to = self.m.called(callee)
            here = [f + 4 * i for f, _, _, refs in self.m.new for i, a in refs if a == to and self.p.u32(f + 4 * i) & 0xFC000003 == 0x48000001]
            if to and len(here) == 1:
                self.sites[back] = here[0] + 4

    def _spu(self):
        """The SPU programs keep their American names, by content: natives/spu and the title file speak of them by name."""
        new = spu_parts(self.p)
        self.blobs = {}
        for name, at, h in self.us.spu:
            same = [x for x in new if x[2] == h and x[0].split("_")[0] == name.split("_")[0]]
            here = next((x for x in same if x[1] == self.m.data(at)), same[0] if same else None)
            if here:
                new.remove(here)
                self.blobs[at] = here[1]
                if here[0] != name:
                    self.spu[here[0]] = name
            else:
                self.spu_off.append(name)
        pm = self.title["policy_module"]
        va = int(pm["va"], 0)
        self.pm = self.m.address(va)
        code = self.p.bytes(self.pm, pm["size"]) if self.pm else b""
        fnv = 0xCBF29CE484222325
        for b in code:
            fnv = (fnv ^ b) * 0x100000001B3 & 0xFFFFFFFFFFFFFFFF
        if fnv != int(pm["fnv1a64"], 0):
            raise Unusable(self.sorry("the program that hands out the work on the SPUs is another one"))
        if self.pm != va:
            self.spu["wwsjob_pm_at_%08X" % self.pm] = "wwsjob_pm_at_%08X" % va

    def _languages(self):
        """[(name of its files, name)] of this disc's languages in the program's own order, [] = not known: the menu stays as it is"""
        ids, lists = self.where(TITLE_IDS), self.where(LANGUAGES)
        try:
            names = [self.p.bytes(self.p.u32(ids + 4 * i), 18).decode("utf-16-be") for i in range(7)]
            at = lists + 8 * (names.index(self.title_id) if self.title_id in names else 0)
            got = [self.p.u32(self.p.u32(at + 4) + 4 * i) for i in range(min(self.p.u32(at), 18))]
        except (TypeError, IndexError, UnicodeDecodeError, struct.error):
            return []
        return list(dict.fromkeys(LANGUAGE[n] for n in got)) if names[0] == US and all(n in LANGUAGE for n in got) else []

    def sorry(self, why):
        return "The port cannot use this edition of inFAMOUS yet (%s): %s. Please send a report, so that it can be added." % (self.title_id, why)

    def _sources(self):
        """Every address in the sources: found, or what needs it is left out, or the program cannot be used."""
        us, calls, texts = self.us, set(), {}                                  # used: {address: the files it stands in}
        for path in source_files(self.root):
            if has_addresses(path):
                texts[path] = read(self.root, path)
                for x in TOKEN.finditer(texts[path]):
                    a = int(x[x.lastgroup], 16) if x.lastgroup else 0
                    if x.lastgroup == "f":
                        calls.add(a)
                    elif a and self.address_in(path, a):
                        self.used[a].add(path)
        self._only_calls()
        code = {a for a in self.used if us.lo <= a < us.code_end}
        self.lost = {a for a in self.used if self.where(a) is None or a in code and a not in self.sites and not self.hooked(a)}
        self.lost_calls = {a for a in calls if self.m.called(a) is None or a in self.absent}
        self.calls = {int(x, 16) for f, text in texts.items() if f.startswith("natives/main/") for x in re.findall(r"\bfunc_(00[0-9A-F]{6})\b", PIECE.sub(" ", text))}
        for part in PARTS:
            if any(a in self.lost if isinstance(a, int) else any(a in self.used[b] for b in self.lost) for a in part[2]):
                self.off.append(part)
        self.off_files = {a for part in self.off for a in part[2] if isinstance(a, str)}
        self.off_here = {a for part in self.off for a in part[2] if isinstance(a, int)}
        # a PC function that contains the work of a changed one is off (below), and so is one that uses a variable that was not found
        data = {a for a in self.lost - code if any(f.startswith("natives/main/") for f in self.used[a])}
        gone = frozenset("func_%08X" % a for a in self.lost_calls & self.calls)            # (and one that calls a function that is not here; the rest are comments)
        users = uses_of(data, texts, gone) if data or gone else (set(), set())
        if users:
            self.nothing = {a: 0x1000 + 16 * i | a & 15 for i, a in enumerate(sorted(data))}      # (in functions that never run; small: it has to compile)
        self.missing = sorted({a for a in self.lost for f in self.used[a] if not (f in self.off_files or f in CALLERS and a in self.off_here or f.startswith("natives/spu/")
                                                                                 or f.startswith("natives/main/") and (a in code or users))}
                              | {a for a in self.lost_calls & self.calls if not users})
        if self.missing:
            raise Unusable(self.sorry("the port did not find everything in the program that it needs"))
        named = {int(x, 16) for f, text in texts.items() if f.startswith("natives/") for x in re.findall(r"\b(?:0x)?(00[0-9A-Fa-f]{6})\b", text)}
        self.rows = {int(x[1], 16): x[2] for x in ROW.finditer(texts[MAIN_THREAD])}
        self.hooks_off = users[1]
        for a, name in self.rows.items():
            if name in users[0]:
                self.natives_off[a] = (name, None)
                continue
            why = next((x for x in sorted(self.work_of(a, calls - named)) if not self.fits(x)), None)
            if why is not None:
                self.natives_off[a] = (name, why)

    def work_of(self, x, through):
        """The game's functions whose work the PC function for x does: x and what it calls, but not what the PC functions only call by its name"""
        us, seen = self.us, {self.us.starts[self.us.around(x)]}
        todo = list(seen)
        while todo:
            for _, y in us.functions[us.index[todo.pop()]][3]:
                if y in us.index and y not in seen and y not in through:
                    seen.add(y)
                    todo.append(y)
        return seen

    def engine_address(self, a):
        return NOWHERE | a if a in self.lost else self.where(a)

    def engine_file(self):
        """edition.txt for the engine, which is the same program for every edition (port/edition.cpp says what the lines mean)"""
        said = ["title %s" % self.title_id, "edition %s" % (self.title["edition"] if self.known else self.region())]
        if self.sha != self.title["eboot_elf_sha256"]:
            said += ["program %s" % ppu_hash(self.p)] + ["at %08X %08X" % (a, self.engine_address(a)) for a in engine_addresses(self.root)]
            said += ["off %s" % part[0] for part in self.off] + ["language %s %s" % n for n in self.languages]
        return "\n".join(said) + "\n"

    # ---- the sources with this program's addresses
    def rewritten(self, path, text):
        def one(x):
            if not x.lastgroup:                                                # a comment, a string
                return x[0]
            a = int(x[x.lastgroup], 16)
            if x.lastgroup == "f":
                return "func_%08X" % (NOWHERE | a if a in self.lost_calls else self.m.called(a))
            if not self.address_in(path, a):
                return x[0]
            if a in self.nothing and path.startswith("natives/main/"):
                return "0x%08X" % self.nothing[a]
            return "0x%08X" % self.engine_address(a)

        for f, a, name in self.hooks_off:
            if f == path:
                text = text.replace("ppu_hook_set(0x%08X, %s)" % (a, name), "ppu_hook_set(0x%08X, %s)" % (NOWHERE | a, name))
        stands = sorted({"func_%08X" % (NOWHERE | a) for a in self.lost_calls if "func_%08X" % a in text}) if path.startswith("natives/main/") else []
        if path == MAIN_THREAD:
            text = ROW.sub(lambda x: "" if int(x[1], 16) in self.natives_off else x[0], text)
            text += "".join("void func_%08X(ppu_context*) { __builtin_trap(); }   /* only functions that are off call it */\n" % (NOWHERE | a) for a in sorted(self.lost_calls))
        if path.startswith("natives/spu/") and self.spu_off:
            gone = "|".join(self.spu_off), "|".join(n.split("_")[-1] for n in self.spu_off)
            text = re.sub(r"^(?:SPU_NATIVE\((?:%s)\b|ANIM_MODULE\(0x(?:%s)\b).*\n" % gone, "", text, flags=re.M | re.I)
        text = TOKEN.sub(one, text)
        if stands:                                                             # (the lines keep their numbers)
            text = "struct ppu_context; %s\n#line 1\n" % " ".join("void %s(ppu_context*);" % n for n in stands) + text
        return text

    def untranslated(self, header):
        """The functions that the port's own code calls and that the translated program does not declare: the American addresses. header: ppu_recomp.h"""
        there = set(re.findall(r"\bfunc_([0-9A-F]{8})\(", header))
        return {a for a in self.calls - self.lost_calls if "%08X" % self.m.called(a) not in there}

    def mirror(self, to):
        """engine/, natives/ and port/ as this program needs them, in <to>. A file that comes out the same keeps its time: nothing compiles again."""
        self.list = os.path.join(to, ".made.json")
        try:
            with open(self.list, encoding="utf-8") as f:
                old = json.load(f)
        except (OSError, ValueError):
            old = {}
        with open(os.path.abspath(__file__), "rb") as f:                       # what the files are made with
            key = hashlib.sha1(f.read() + json.dumps([self.sha, self.title_id, sorted(self.numbers), sorted(self.lost), sorted(self.natives_off), sorted(self.hooks_off), self.spu_off]).encode()).hexdigest()
        had, new, changed = old.get("files", {}) if old.get("key") == key else {}, {}, 0
        for path in source_files(self.root):
            here, there = os.path.join(self.root, *path.split("/")), os.path.join(to, *path.split("/"))
            st = os.stat(here)
            new[path] = [st.st_size, st.st_mtime_ns]
            if had.get(path) == new[path] and os.path.isfile(there):
                continue
            with open(here, "rb") as f:
                data = f.read()
            if has_addresses(path):
                data = self.rewritten(path, data.decode("utf-8")).encode("utf-8")
            if os.path.isfile(there):
                with open(there, "rb") as f:
                    if f.read() == data:
                        continue
            os.makedirs(os.path.dirname(there), exist_ok=True)
            with open(there, "wb") as f:
                f.write(data)
            changed += 1
        for path in list(source_files(to)):                                    # CMake takes every source file it finds
            if path not in new:
                os.remove(os.path.join(to, *path.split("/")))
        with open(self.list, "w", encoding="utf-8", newline="\n") as f:
            json.dump({"key": key, "files": new}, f, separators=(",", ":"))
        return changed

    # ---- the title file
    def lines(self, name):
        """hooks.txt, heat.txt with this program's addresses: what is not there is not in them"""
        with open(os.path.join(TITLES, US + name), encoding="utf-8") as f:
            text = f.read()

        def one(x):
            a = int(x[1], 16)
            a = self.m.called(a) if name == ".heat.txt" else self.where(a) if self.hooked(a) else None
            return "" if a is None else "%08X%s" % (a, x[2])
        return "".join(line if line[0] == "#" else re.sub(r"\b(00[0-9A-F]{6})(\w*)", one, line.partition("#")[0]).rstrip() + "\n" for line in text.splitlines(True))

    def write(self, out):
        """title.json and what belongs to it. Returns the title file's contents."""
        os.makedirs(out, exist_ok=True)
        t = json.loads(json.dumps(self.title))
        if not self.known:
            t.update(title_id=self.title_id, edition=self.region(), heat=US + ".heat.txt")
            t["saves"].update(prefix=self.title_id + "_INFAMOUS_", missions=self.title_id + "_INF1_MISSION_")
        if self.sha != self.title["eboot_elf_sha256"]:
            p = self.p
            t.update(eboot_elf_sha256=self.sha, ppu_hash=ppu_hash(p), code_end="0x%X" % p.code_end, toc="0x%X" % p.toc, data=["0x%X" % p.data, "0x%X" % p.end])
            t["policy_module"]["va"] = "0x%X" % self.pm
            for a in t["archives"]:
                if a["path"].encode() + b"\0" not in p.d:
                    raise Unusable(self.sorry("its archives have other names"))
                a["bytes"] = 0                                                 # not known: the program does not say
            for k in ("spu_extra_entries", "spu_job_extra_entries"):
                t[k] = {n: v for n, v in t[k].items() if n not in self.spu_off}
            t["spu_names"] = self.spu
            if not self.plain:
                t.update(sources="src", hooks="hooks.txt", heat="heat.txt")
                for name in ("hooks.txt", "heat.txt"):
                    if os.path.isfile(os.path.join(TITLES, US + "." + name)):  # (the port may come without the second)
                        save(os.path.join(out, name), self.lines("." + name))
        save(os.path.join(out, "edition.txt"), self.engine_file())
        save(os.path.join(out, "title.json"), json.dumps(t, indent=1, ensure_ascii=False) + "\n")
        save(os.path.join(out, "report.txt"), self.report())
        return t

    def region(self):
        where = {"U": "US", "E": "European", "A": "Asian", "J": "Japanese", "H": "Asian", "K": "Korean"}.get(self.title_id[2:3], "other")
        return where + (" disc" if self.title_id[:1] == "B" else " download")

    def about(self, a):
        """why an address was not found: numbers only, nothing of the program"""
        us, m = self.us, self.m
        if us.lo <= a < us.code_end:
            i = us.around(a)
            what = "changed, here %08X" % m.new[m.changed[i]][0] if i in m.changed else "not found" if i not in m.good else (
                "looks like others" if i in m.same and i not in m.certain and not m.sure[us.starts[i]] else "what it reads is not the same")
            return " (in the function %08X: %s)" % (us.starts[i], what)
        said = m.asked.get(a, {})
        by = sorted({s for s, _, _, refs in us.functions for _, x in refs if x == a or us.holds.get(x) == a})
        return " (%s; %d functions name it: %s)" % (", ".join("%08X %d times" % x for x in sorted(said.items())[:4]) or "nobody says where", len(by), " ".join("%08X" % x for x in by[:4]))

    def report(self):
        """What was found: for the log of Setup, and for a report about an edition nobody has tried."""
        if self.sha == self.title["eboot_elf_sha256"]:
            return "The program is the one the port was written with.\n"
        m, us = self.m, self.us
        count = collections.Counter(x[2] for x in us.functions)
        moved = collections.Counter(self.where(a) - a for a in self.used if a not in self.lost)
        paths = sorted({x.decode() for x in re.findall(rb"/dev_[a-z0-9]+(?:/[ -~]{0,60})?(?=\0)", self.p.d)})
        said = ["%s, program %s" % (self.title_id, self.sha),
                "the program: %d functions, code %08X-%08X, data to %08X; folders it names: %s" % (len(self.p.functions()), self.p.lo, self.p.code_end, self.p.end, ", ".join(paths[:16]) or "none"),
                "functions: %d; the same: %d (of them %d that others look like, too); in another order: %d; changed: %d; not found: %d"
                % (len(us.starts), len(m.same), sum(count[us.functions[i][2]] > 1 for i in m.same), len(m.like), len(m.changed), len(us.starts) - len(m.good) - len(m.changed)),
                "addresses the port uses: %d; moved by: %s" % (len(self.used), ", ".join("%d: %d" % x for x in sorted(moved.items())))]
        said += ["not found, and the port cannot do without: %08X, for %s%s" % (a, ", ".join(sorted(self.used[a])), self.about(a)) for a in self.missing]
        said += ["not found: %08X, for %s%s" % (a, ", ".join(sorted(self.used[a])), self.about(a)) for a in sorted(self.lost - set(self.missing))]
        said += ["not found: the function %08X, which is only called%s" % (a, " (of the PS3's libraries)" if a in us.jumps else self.about(a))
                 for a in sorted(self.lost_calls)]
        said += ["the disc's languages: %s" % (", ".join(n[1] for n in self.languages) or "not found, the menu offers English, French and Spanish")]
        said += ["off: %s" % part[1] for part in self.off]
        said += ["off: the PC function %s (%08X), because %s" % (n, a, "%08X is another one here" % why if why else "a variable or a function of it was not found")
                 for a, (n, why) in sorted(self.natives_off.items())]
        said += ["off: %s's own %s (%08X), because a variable or a function of it was not found" % (f, n, a) for f, a, n in sorted(self.hooks_off)]
        said += ["off: the PC code for the SPU program %s" % n for n in self.spu_off]
        said += ["changed function: %08X, here %08X" % (us.starts[i], m.new[j][0]) for i, j in sorted(m.changed.items())]
        return "\n".join(said) + "\n"


def check(root=ROOT):
    """What is wrong with how the sources write addresses, as a list of lines. For the port's makers, after a change."""
    us, (plain, known), said = shape(), numbers(), []
    back = {s + 4 * i + 4 for s, _, _, refs in us.functions for i, a in refs if us.lo <= a < us.code_end}      # where calls come back to
    back |= {s + 4 * i + 4 for s, places in zip(us.starts, us.indirect) for i in places}
    begins = {*us.starts, *back, *us.tables, *us.constants, us.toc, us.first_end, us.data}
    callers = "".join(read(root, f) for f in CALLERS)
    asked = {n for path in source_files(root) if of_engine(path) for n in re.findall(r'\bps3_edition_has\("([^"]+)"\)', read(root, path))}
    for name, _, places in PARTS:
        gone = [a for a in places if not (os.path.isfile(os.path.join(root, a)) if isinstance(a, str) else "0x%08X" % a in callers)]
        said += ["tools/edition.py: PARTS, %s: not found: %s" % (name, a if isinstance(a, str) else "0x%08X" % a) for a in gone]
    said += ["PARTS and what the engine asks for (ps3_edition_has) are not the same: %s" % n for n in sorted(asked ^ {p[0] for p in PARTS})]
    for path in source_files(root):
        if not has_addresses(path):
            continue
        text = read(root, path)
        for x in TOKEN.finditer(text):
            a = int(x[x.lastgroup], 16) if x.lastgroup else 0
            if x.lastgroup == "f" and a in plain:
                wrong = "is in titles/numbers.txt as a number, but it is a function here"
            elif x.lastgroup == "n" and of_engine(path) and us.lo <= a < us.end + 0x1000 and a not in plain and text[x.start() - 3:x.start()] != "EA(":
                wrong = "in the engine an address of the game stands in EA(), without a u (engine/include/ps3emu/ps3_edition.h)"
            elif x.lastgroup == "n" and not path.startswith("natives/spu/") and us.lo <= a < us.end + 0x1000 and a not in begins and a not in plain and a not in known:
                wrong = "nothing in the program begins here: say in titles/numbers.txt whether it is an address"
            else:
                continue
            said.append("%s:%d: %s: %s" % (path, text.count("\n", 0, x.start()) + 1, x[0], wrong))
        for x in SHORT.finditer(text if not path.startswith("natives/spu/") else ""):
            if x.lastgroup and int(x["n"], 0) in begins and int(x["n"], 0) not in plain:
                said.append("%s:%d: %s: an address is written with eight digits, 0x%08X; a number that only looks like one stands in titles/numbers.txt"
                            % (path, text.count("\n", 0, x.start()) + 1, x[0], int(x["n"], 0)))
    return said


def ppu_hash(p):
    """the name RPCS3 gives a program in its lists of patches"""
    h = hashlib.sha1()
    for kind, flags, off, va, _, size, memory, _ in p.heads:
        h.update(struct.pack(">II", kind, flags))
        if kind == 1 and memory:
            h.update(struct.pack(">QQ", va, memory) + p.d[off:off + size])
    return "PPU-" + h.hexdigest()


def save(path, text):
    """(only when it is new: what is made from it goes by its time)"""
    if os.path.isfile(path):
        with open(path, encoding="utf-8", newline="") as f:
            if f.read() == text:
                return
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def for_report(elf, to):
    try:                                                                       # (what is no program of the PS3's has none)
        with open(elf, "rb") as f:
            p = Program(f.read())
        os.makedirs(os.path.dirname(to), exist_ok=True)
        write_shape(p, to)
    except Exception as e:                                                     # noqa: BLE001 (Setup does not stop for it)
        print("no %s: %s" % (os.path.basename(to), e))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--elf")
    ap.add_argument("--title-id", default=US)
    ap.add_argument("--out")
    ap.add_argument("--learn", action="store_true", help="for the port's makers: writes titles/%s.shape from the American program" % US)
    ap.add_argument("--check", action="store_true", help="for the port's makers: are the addresses in the sources written so that they are found?")
    a = ap.parse_args()
    if a.check:
        said = check()
        print("\n".join(said) or "every address in the sources is written as it should be")
        return 1 if said else 0
    if not a.elf:
        ap.error("--elf <decrypted program>")
    if a.learn:
        with open(a.elf, "rb") as f:
            write_shape(Program(f.read()), SHAPE)
        return 0
    if not a.out or not re.fullmatch(r"[A-Z]{4}\d{5}", a.title_id):
        ap.error("--out <folder> and --title-id like BCES00220")
    title, mine = os.path.join(a.out, "title.json"), os.path.join(a.out, "program.shape")
    for old in (title, mine):
        if os.path.isfile(old):
            os.remove(old)
    try:
        e = Edition(a.elf, a.title_id)
        e.write(a.out)
    except Unusable as x:
        if getattr(x, "report", ""):
            os.makedirs(a.out, exist_ok=True)
            save(os.path.join(a.out, "report.txt"), x.report)
        for_report(a.elf, mine)
        print(x)
        return 3
    if not e.plain:
        for_report(a.elf, mine)
    print(e.report().strip())
    print("This edition can be used: %s." % ("the program is the one the port was made for" if e.plain else "every address the port needs is there"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
