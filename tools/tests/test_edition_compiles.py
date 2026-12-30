"""Does the port's own code still compile for a program that is another one? What Setup does on a player's PC, without the hour of translating: programs
are made here out of the one the port was written with (test_edition.py: Moved, and Imports below), tools/edition.py writes the sources for each, and
the compiler that players get reads every file of natives/ as it would there, for Windows and for Linux. Before every release.
A function that is only declared where the translated program has one: what a source calls and this program does not have is an error here, too.
Needs the program (eboot/EBOOT.elf) and one translation of it (work/port/recompiled/ppu_recomp.h: only the part before the functions is taken).
    python -P tools/tests/test_edition_compiles.py
"""
import concurrent.futures
import glob
import os
import random
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import types
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [os.path.dirname(HERE), HERE]
import build_module as build  # noqa: E402
import edition as ed  # noqa: E402
import test_edition as made_up  # noqa: E402

HEADER = os.path.join(ed.ROOT, "work", "port", "recompiled", "ppu_recomp.h")
SYSTEMS = ("windows", "linux")
MAP_MAIN_MEMORY = 0xA114EC67                                         # cellGcmMapMainMemory: the first thing a program without it would lack


def imports_in_another_order(data, without=()):
    """The same program as another linker run would leave it: in the list of every library each function has another place, and every jump reads the
    new one. without: IDs that are not in the list any more (another one stands there)."""
    p, d, moved = ed.Program(bytes(data)), bytearray(data), {}

    def put(va, w):
        struct.pack_into(">I", d, next(off + va - lo for lo, hi, off in p.load if lo <= va < hi), w)

    head = next(off for t, _, off, *_ in p.heads if t == 0x60000002)
    at, end = struct.unpack_from(">II", p.d, head + 24)
    while at < end:
        h = p.bytes(at, 44)
        (n,), (names, places) = struct.unpack_from(">H", h, 6), struct.unpack_from(">II", h, 20)
        ids, holds = ([p.u32(a + 4 * i) for i in range(n)] for a in (names, places))
        for i in range(n):
            k = (i + 1) % n
            put(names + 4 * k, ids[i] ^ (ids[i] in without))
            put(places + 4 * k, holds[i])
            moved[places + 4 * i] = places + 4 * k
        at += h[0] or 44
    for a in p.jumps:
        high, low = p.u32(a + 4), p.u32(a + 8)
        to = moved[((high & 0xFFFF) << 16) + ((low & 0xFFFF ^ 0x8000) - 0x8000)]
        put(a + 4, high & ~0xFFFF | (to + 0x8000) >> 16)
        put(a + 8, low & ~0xFFFF | to & 0xFFFF)
    return d


def made_much_later(data, seed):
    """Functions at other places, one in twenty another one than before, the ones that the port needs among them"""
    chance = random.Random(seed)

    def order(n):
        away = {i for i in range(1, n) if chance.random() < 0.01}
        rest = [i for i in range(n) if i not in away]
        for i in sorted(away):
            rest.insert(chance.randrange(1, len(rest)), i)
        return rest

    m = made_up.Moved(data, order, lambda x: [x[0], *chance.sample(x[1:], len(x) - 1)])
    d = bytearray(m.d)
    for s, n, _, refs in m.functions:
        taken = {k for k, _ in refs}
        free = [k for k in range(n) if k not in taken and m.p.u32(s + 4 * k) >> 26 in (14, 32, 36)]
        if free and s not in m.p.jumps and chance.random() < 0.05:
            at = m.to(s + 4 * chance.choice(free)) - m.p.load[0][0] + m.p.load[0][2]
            struct.pack_into(">I", d, at, struct.unpack_from(">I", d, at)[0] ^ 4)
    return d


def functions_of(p):
    """what a translation has a function for: every one there is, and every place that something branches to"""
    words = struct.unpack(">%dI" % ((p.code_end - p.lo) // 4), p.bytes(p.lo, p.code_end - p.lo))
    to = {ed._target(w, p.lo + 4 * i) for i, w in enumerate(words) if w >> 26 in (16, 18)}
    return {x[0] for x in p.functions()} | {a for a in to if p.lo <= a < p.code_end}


def begin_of_header():
    with open(HEADER, encoding="utf-8") as f:
        text = f.read()
    return text[:re.search(r"^void func_", text, re.M).start()]


def compile_natives(e, folder, functions):
    """tools/edition.py's sources for this program (e: its Edition), and every file of natives/ through the compiler: what it said against them.
    functions: the addresses that its translation has a function for"""
    src, port = os.path.join(folder, "src"), os.path.join(folder, "port")
    e.mirror(src)
    os.makedirs(os.path.join(port, "recompiled"), exist_ok=True)
    header = begin_of_header() + "".join("void func_%08X(ppu_context* ctx);\n" % a for a in sorted(functions))
    with open(os.path.join(port, "recompiled", "ppu_recomp.h"), "w", encoding="utf-8") as f:
        f.write(header)
    shutil.copy(os.path.join(os.path.dirname(os.path.dirname(HEADER)), "native_images.h"), port)      # (which SPU programs a build has: written by rebuild.py)
    wrong = ["the translation has no function for %08X" % a for a in sorted(e.untranslated(header))]
    engine = os.path.join(src, "engine")
    a = types.SimpleNamespace(msvc_env=False, no_direct=False, pgo="", kit="test", static=[], xdata=None, heat_header="", verbose=False)
    jobs = []
    cc = build.find_llvm("windows" if os.name == "nt" else "linux", None)[0]
    for system in SYSTEMS:
        windows = system == "windows"
        if not windows and os.name == "nt":                                    # (no Linux headers here)
            continue
        a.lift_opt = "/arch:AVX2;/GS-" if windows else "-march=x86-64-v3"
        a.spu_arch = ("/arch:AVX2" if windows else "-march=x86-64-v3") + ";-DSPU_LS_FASTPATH=1;-DSPU_FLOAT_RZ_ONLY=1"
        for group, where, kind in (("pc", "main", "*.cpp"), ("spu", "spu", "*.c")):
            flags = build.win_flags(group, port, engine, a) if windows else build.linux_flags(group, port, engine, a)
            flags = [f for f in flags if f != "-MD"] + (["/clang:-fsyntax-only"] if windows else ["-fsyntax-only"])
            for f in sorted(glob.glob(os.path.join(src, "natives", where, kind))):
                jobs.append([cc] + (["--driver-mode=cl", "/c"] if windows and "clang-cl" not in os.path.basename(cc) else []) + flags + [f])
    if len(jobs) < 30:
        wrong.append("only %d files to compile" % len(jobs))

    def one(cmd):
        r = subprocess.run(cmd, capture_output=True, text=True, errors="replace", cwd=src)
        return "%s\n%s" % (os.path.basename(cmd[-1]), r.stdout + r.stderr) if r.returncode else ""
    with concurrent.futures.ThreadPoolExecutor(max(2, (os.cpu_count() or 4) // 3)) as ex:
        wrong += [x for x in ex.map(one, jobs) if x]
    # nothing that still runs may reach a function that is not there: its stand-in stops the game
    text = {f: re.sub(r"ppu_hook_set\(0xFF[0-9A-F]{6}, \w+\)", "0", ed.read(src, f))                  # (a hook that is off)
            for f in ed.source_files(src) if f.startswith("natives/main/") and ed.has_addresses(f)}
    gone = frozenset("func_%08X" % (ed.NOWHERE | a) for a in e.lost_calls)
    reach = ed.uses_of(set(), text, gone) if gone else (set(), set())
    if reach is None or reach[0] or any(x[1] < ed.NOWHERE for x in reach[1]):
        wrong.append("something that runs calls a function that is not there: %s" % (reach,))
    return wrong


@unittest.skipUnless(os.path.isfile(made_up.ELF) and os.path.isfile(HEADER), "the game's program or its translation is not here")
class Compiles(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(made_up.ELF, "rb") as f:
            cls.data = f.read()

    def setUp(self):
        self.d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.d, True)

    def sources(self, data, absent=()):
        """compile_natives() for this program. Returns the Edition."""
        elf = os.path.join(self.d, "EBOOT.elf")
        with open(elf, "wb") as f:
            f.write(data)
        e = ed.Edition(elf, "BCUS98119", absent=absent)
        wrong = compile_natives(e, self.d, functions_of(ed.Program(bytes(data))) - set(map(e.m.called, absent)))
        self.assertEqual(wrong, [], "\n".join(wrong)[:4000])
        return e

    def test_imports_in_another_order(self):
        e = self.sources(imports_in_another_order(self.data))
        self.assertEqual((e.lost, e.lost_calls, e.off, e.natives_off, e.spu_off), (set(), set(), [], {}, []))
        for a in ed.shape().jumps & e.calls:                                   # each call still reaches the same function of the library
            self.assertEqual(e.p.jumps[e.m.called(a)], ed.Program(self.data).jumps[a])

    def test_a_library_function_that_this_program_does_not_have(self):
        e = self.sources(imports_in_another_order(self.data, {MAP_MAIN_MEMORY}))
        self.assertIn("particles_make", [n for n, _ in e.natives_off.values()])
        self.assertLess(len(e.natives_off), 5)
        self.assertRegex(e.report(), r"(?m)^not found: the function [0-9A-F]{8}, which is only called \(of the PS3's libraries\)$")

    def test_one_that_moved(self):
        self.sources(made_up.Moved(self.data).d)

    def test_made_much_later(self):
        for seed in map(int, os.environ.get("EDITION_SEEDS", "1").split(",")):
            with self.subTest(seed=seed):
                try:
                    e = self.sources(made_much_later(self.data, seed))
                except ed.Unusable as x:                                       # refused with the reason, before anything is built
                    self.assertRegex(x.report, "(?m)^not found, and the port cannot do without: ")
                    continue
                self.assertGreater(len(e.natives_off), 0)

    def test_a_translation_without_the_functions_that_only_the_port_calls(self):
        """the net below all of it: every function that our own code calls is missing, and it is still a game that builds and starts"""
        elf = os.path.join(self.d, "x.elf")
        data = bytes(made_up.Moved(self.data).d)
        with open(elf, "wb") as f:
            f.write(data)
        calls = ed.Edition(elf, "BCUS98119").calls
        self.assertGreater(len(calls), 100)
        e = self.sources(data, calls)
        self.assertEqual(e.lost_calls & e.calls, calls)


if __name__ == "__main__":
    unittest.main()
