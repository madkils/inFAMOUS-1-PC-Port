"""Finding the port's addresses in another edition's program (tools/edition.py), with programs made here out of the American one: functions
that grow, change places or change what they do, constants and variables that move. Needs that program (eboot/EBOOT.elf, or its path in
EDITION_ELF); without it only the sources are looked at. EDITION_OTHER=<file>: the program of a real other edition, everything has to be
found in it. Nothing is compiled, and nothing of a program is written into the repository.
    python -I tools/tests/test_edition.py
"""
import bisect
import contextlib
import io
import json
import os
import random
import re
import shutil
import struct
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import edition as ed  # noqa: E402
import extract_spu_images  # noqa: E402
import rebuild  # noqa: E402

ELF = os.environ.get("EDITION_ELF") or os.path.join(ed.ROOT, "eboot", "EBOOT.elf")
RODATA = 0x100                                                      # how far the constants move, and the SPU programs with them
VARIABLES, BY = 0x00906230, 0x80                                    # the variables from here on move, too
GROW = {0x0002F998: 2, 0x000F1F08: 4, 0x002CBE70: 6, 0x004A8828: 10, 0x004E3148: 8}      # functions the port does not touch: words that are added
TURN = (0x0007BE38, 0x0007D840)                                     # this one goes in front of the ones between


class Moved:
    """The American program linked again with those changes. to(address) = where it is now, by the way it was made, not by looking for it"""

    def __init__(self, data, order=None, tables=None):
        self.p = p = ed.Program(data)
        self.tables, self.aims = {}, set()
        self.functions = f = p.functions()
        starts = [x[0] for x in f]
        a, b = (starts.index(x) for x in TURN)
        order = order(len(f)) if order else [*range(a), b, *range(a, b), *range(b + 1, len(f))]
        self.starts, self.new, at = starts, {}, p.lo
        for i in order:
            self.new[i] = at
            at += 4 * (f[i][1] + GROW.get(starts[i], 0))
        self.code_end = at
        d = bytearray(data)
        self.d, off = d, lambda va: next(o + va - lo for lo, hi, o in p.load if lo <= va < hi)
        if tables:                                                  # the source files' own tables in another order
            self.move_tables(tables)
        # the constants, and what they and the variables point to. Letters of 16 bits look like addresses: only what something begins at
        begins = {*starts, *(a for x in f for _, a in x[3]), *(p.u32(a) or 0 for x in f for _, a in x[3] if p.in_table(a))}
        for lo, hi in ((p.code_end, p.first_end), p.load[1][:2]):
            for va in range(lo, hi - 3, 4):
                w = p.u32(va)
                if va in self.aims:                                 # to the middle of a file's table: goes where that table goes
                    d[off(va):off(va) + 4] = struct.pack(">I", self.to(w - 0x8000) + 0x8000)
                elif p.lo <= w < p.end and (w in begins if lo == p.code_end else True):
                    d[off(va):off(va) + 4] = struct.pack(">I", self.to(w))
        for x in f:                                                 # jump tables: the entries count from the table
            for _, a in x[3]:
                a = p.u32(a) if p.in_table(a) else a
                while a and p.code_end <= a < p.first_end - 3 and x[0] <= a + p.u32(a) - (1 << 32) < x[0] + 4 * x[1]:
                    to = a + p.u32(a) - (1 << 32)
                    d[off(a):off(a) + 4] = struct.pack(">I", self.to(to) - self.to(a) + (1 << 32))
                    a += 4
        if self.tables:
            old = bytes(d[off(p.own[0]):off(p.own[0]) + p.own[1] - p.own[0]])
            for a, b, to in self.tables.values():
                d[off(to):off(to) + b - a] = old[a - p.own[0]:b - p.own[0]]
        for at, size in extract_spu_images.find_spu_images(data):  # (no addresses in there)
            d[at:at + size] = data[at:at + size]
        head = next(h for h in p.heads if h[0] == 0x60000002)       # the libraries' lists: the places they name lie among the constants, too
        at, end = struct.unpack_from(">II", data, head[2] + 24)
        lists = [head[3] + k for k in (16, 20, 24, 28)]
        while at < end:
            lists += [at + k for k in (16, 20, 24)]                 # a library's name, its functions' IDs, their places
            at += p.bytes(at, 1)[0] or 44
        for va in lists:
            d[off(va):off(va) + 4] = struct.pack(">I", self.to(p.u32(va)))
        consts = bytes(d[off(p.code_end):off(p.first_end - 1) + 1])
        code = {}
        for i, (s, n, _, refs) in enumerate(f):
            words = list(struct.unpack(">%dI" % n, p.bytes(s, 4 * n)))
            for k, a in refs:
                if words[k] >> 26 in (16, 18):
                    mask = 0x3FFFFFC if words[k] >> 26 == 18 else 0xFFFC
                    words[k] = words[k] & ~mask | (self.to(a) - self.new[i] - 4 * k) & mask
            code[self.new[i]] = struct.pack(">%dI" % n, *words) + b"\x60\0\0\0" * GROW.get(s, 0)
        first = off(p.lo)
        text = b"".join(code[a] for a in sorted(code))
        d[first:first + len(text)] = text
        gap = p.code_end + RODATA - self.code_end
        d[first + len(text):first + len(text) + gap + len(consts)] = bytes(gap) + consts
        phoff, shoff = struct.unpack_from(">QQ", d, 32)
        phnum, _, shnum = struct.unpack_from(">HHH", d, 56)
        for i in range(phnum):
            h = phoff + 56 * i
            if struct.unpack_from(">I", d, h)[0] == 1 and p.load[0][0] == struct.unpack_from(">Q", d, h + 16)[0]:
                for at in (32, 40):
                    struct.pack_into(">Q", d, h + at, struct.unpack_from(">Q", d, h + at)[0] + RODATA)
            if struct.unpack_from(">I", d, h)[0] == 0x60000002:
                for at in (8, 16, 24):
                    struct.pack_into(">Q", d, h + at, struct.unpack_from(">Q", d, h + at)[0] + RODATA)
        for i in range(shnum):
            h = shoff + 64 * i
            va, _, size = struct.unpack_from(">QQQ", d, h + 16)
            if p.lo <= va < p.first_end and size:
                end = self.code_end if va + size == p.code_end else self.to(va + size) if va + size < p.first_end else p.first_end + RODATA
                struct.pack_into(">QQQ", d, h + 16, self.to(va), off(p.lo) + self.to(va) - p.lo, end - self.to(va))

    def move_tables(self, shuffle):
        """Every source file's table begins 32 KB before where its entry in the program's own table points to."""
        p = self.p
        self.aims = {a for a in range(p.contents[0], p.contents[1], 4) if p.own[0] <= (p.u32(a) or 0) - 0x8000 < p.own[1]}
        begins = sorted({p.own[0], *(p.u32(a) - 0x8000 for a in self.aims)})
        pieces = list(zip(begins, begins[1:] + [p.own[1]]))
        order, at = shuffle(pieces), p.own[0]
        for a, b in order:
            self.tables[a] = (a, b, at)
            at += b - a
        self.begins = begins

    def to(self, a):
        p = self.p
        if self.tables and p.own[0] <= a < p.own[1]:
            first, _, at = self.tables[self.begins[bisect.bisect_right(self.begins, a) - 1]]
            return at + a - first
        if p.lo <= a < p.code_end:
            i = bisect.bisect_right(self.starts, a) - 1
            return self.new[i] + a - self.starts[i]
        return a + RODATA if p.code_end <= a <= p.first_end else a + BY if VARIABLES <= a < p.end else a

    def word(self, a, change):
        """the program with one instruction changed: change(it) at the American address a"""
        d, at = bytearray(self.d), self.to(a) - self.p.load[0][0] + self.p.load[0][2]
        struct.pack_into(">I", d, at, change(struct.unpack_from(">I", d, at)[0]))
        return d

    def place_in(self, function):
        """the first instruction of a function that reads a place in a structure: lwz with a register that is no table's"""
        s, n, _, refs = next(x for x in self.functions if x[0] == function)
        taken = {k for k, _ in refs}
        return next(s + 4 * k for k in range(n) if k not in taken and self.p.u32(s + 4 * k) >> 26 == 32 and self.p.u32(s + 4 * k) >> 16 & 31 not in (0, 1, 2))


class Sources(unittest.TestCase):
    def test_addresses_are_written_as_they_should_be(self):
        self.assertEqual(ed.check(), [])


@unittest.skipUnless(os.path.isfile(ELF), "the game's program is not here")
class Editions(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(ELF, "rb") as f:
            cls.data = f.read()
        cls.made = Moved(cls.data)
        with open(os.path.join(ed.TITLES, ed.US + ".json"), encoding="utf-8") as f:
            cls.title = json.load(f)

    def setUp(self):
        self.d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.d, True)

    def file(self, data):
        p = os.path.join(self.d, "EBOOT.elf")
        with open(p, "wb") as f:
            f.write(data)
        return p

    def of(self, data, title_id="BCES00220"):
        return ed.Edition(self.file(data), title_id)

    def run_main(self, data, title_id="BCES00220"):
        said, argv = io.StringIO(), sys.argv
        sys.argv = ["edition.py", "--elf", self.file(data), "--title-id", title_id, "--out", os.path.join(self.d, "out")]
        try:
            with contextlib.redirect_stdout(said):
                return ed.main(), said.getvalue().strip().split("\n")[-1]
        finally:
            sys.argv = argv

    # ---- the American program
    def test_the_american_program(self):
        code, _ = self.run_main(self.data, ed.US)
        self.assertEqual(code, 0)
        with open(os.path.join(self.d, "out", "title.json"), encoding="utf-8") as f:
            self.assertEqual(json.load(f), self.title)
        self.assertEqual(sorted(os.listdir(os.path.join(self.d, "out"))), ["edition.txt", "report.txt", "title.json"])      # nothing else: titles/ and the sources as they are
        with open(os.path.join(self.d, "out", "edition.txt"), encoding="utf-8") as f:
            self.assertEqual(f.read(), "title BCUS98119\nedition %s\n" % self.title["edition"])         # no address: the engine has them

    def test_another_program_under_the_american_id(self):
        """The real American disc: the ID of the port's own copy, but not its program"""
        code, said = self.run_main(self.made.d, ed.US)
        self.assertEqual((code, said), (0, "This edition can be used: every address the port needs is there."))
        out = os.path.join(self.d, "out")
        with open(os.path.join(out, "title.json"), encoding="utf-8") as f:
            t = json.load(f)
        self.assertEqual((t["title_id"], t["edition"], t["saves"]["prefix"]), (ed.US, "US disc", "BCUS98119_INFAMOUS_"))
        self.assertNotEqual(t["eboot_elf_sha256"], self.title["eboot_elf_sha256"])
        with open(os.path.join(out, "edition.txt"), encoding="utf-8") as f:
            self.assertEqual(f.read().split("\n")[1], "edition US disc")

    def test_what_a_report_brings_along(self):
        """program.shape: enough to fit the port to a program that only its player has, and nothing of the program itself"""
        with open(os.path.join(ed.TITLES, ed.US + ".shape"), "rb") as f:
            mine = f.read()
        path = os.path.join(self.d, "x.shape")
        ed.for_report(self.file(self.data), path)
        with open(path, "rb") as f:
            self.assertEqual(json.loads(ed.zlib.decompress(f.read())), json.loads(ed.zlib.decompress(mine)))
        os.remove(path)
        with contextlib.redirect_stdout(io.StringIO()):
            ed.for_report(self.file(b"no program"), path)
        self.assertFalse(os.path.exists(path))

    def test_the_same_program_under_another_id(self):
        e = self.of(self.data, "BCAS20074")
        t = e.write(os.path.join(self.d, "out"))
        self.assertTrue(e.plain)
        self.assertEqual({k for k in t if t[k] != self.title.get(k)}, {"title_id", "edition", "saves", "heat"})
        self.assertEqual(t["saves"]["prefix"], "BCAS20074_INFAMOUS_")
        self.assertEqual(e.engine_file().split("\n")[0], "title BCAS20074")
        self.assertNotIn("\nat ", e.engine_file())

    def test_against_itself(self):
        p, us = ed.Program(self.data), ed.shape()
        m = ed.Match(us, p)
        self.assertEqual((len(m.same), len(m.like), len(m.changed), len(m.other)), (len(us.starts), 0, 0, 0))
        self.assertEqual([a for a in {*us.starts, *us.constants, *us.tables} if m.address(a) != a], [])
        with open(ed.SHAPE, "rb") as f:                                        # what is in titles/ was made from this program by this code
            self.assertEqual(json.loads(ed.zlib.decompress(f.read())), json.loads(json.dumps(ed.learn(p))))

    # ---- one that moved
    def test_moved(self):
        e, to = self.of(self.made.d), self.made.to
        self.assertEqual((e.lost, e.off, e.natives_off, e.spu_off), (set(), [], {}, []))
        self.assertEqual({e.us.starts[i] for i in e.m.changed}, set(GROW))
        self.assertEqual([hex(a) for a in e.used if e.where(a) != to(a) and a < e.us.end and not e.us.first_end <= a < e.us.data], [])
        wrong = 0
        for path in ed.source_files(ed.ROOT):                                  # every address in every source file, and nothing else in it
            if ed.has_addresses(path):
                old = ed.read(ed.ROOT, path)
                new = e.rewritten(path, old)
                for x, y in zip(ed.TOKEN.finditer(old), ed.TOKEN.finditer(new)):
                    if x.lastgroup:
                        a, b = int(x[x.lastgroup], 16), int(y[y.lastgroup], 16)
                        wrong += b != (to(a) if x.lastgroup == "f" or e.address_in(path, a) else a) and a < e.us.end
                self.assertEqual(ed.TOKEN.sub(lambda x: "?" if x.lastgroup else x[0], old), ed.TOKEN.sub(lambda x: "?" if x.lastgroup else x[0], new))
        self.assertEqual(wrong, 0)
        lines = [x.split() for x in e.engine_file().split("\n")]                # what the engine reads: every address it asks for, once, in order
        at = [(int(x[1], 16), int(x[2], 16)) for x in lines if x and x[0] == "at"]
        self.assertEqual([a for a, _ in at], ed.engine_addresses(ed.ROOT))
        self.assertGreater(len(at), 200)
        self.assertEqual([hex(a) for a, b in at if b != to(a) and a < e.us.end and not e.us.first_end <= a < e.us.data], [])
        self.assertEqual([x[1] for x in lines if x and x[0] == "language"], [n[0] for n in e.languages])
        self.assertEqual([x for x in lines if x and x[0] == "off"], [])
        self.assertEqual([n[0] for n in e.languages], ["french", "italian", "german", "spanish", "dutch"])      # the list the program has for this ID
        out = os.path.join(self.d, "out")
        t = e.write(out)
        self.assertEqual((int(t["code_end"], 0), int(t["policy_module"]["va"], 0)), (self.made.code_end, int(self.title["policy_module"]["va"], 0) + RODATA))
        with open(os.path.join(out, "hooks.txt"), encoding="utf-8") as f:
            here = {int(x, 16) for x in re.findall(r"^[0-9A-F]{8}", f.read(), re.M)}
        with open(os.path.join(ed.TITLES, self.title["hooks"]), encoding="utf-8") as f:
            self.assertEqual(here, {to(int(x, 16)) for x in re.findall(r"^[0-9A-F]{8}", f.read(), re.M)})

    @unittest.skipUnless(os.environ.get("EDITION_OTHER"), "EDITION_OTHER: no program of another edition")
    def test_a_real_one(self):
        with open(os.environ["EDITION_OTHER"], "rb") as f:
            e = self.of(f.read())
        self.assertEqual((e.lost, e.off, e.natives_off, e.spu_off), (set(), [], {}, []))

    def test_the_copy_of_the_sources(self):
        e, to = self.of(self.made.d), os.path.join(self.d, "src")
        first = e.mirror(to)
        self.assertGreater(first, 1000)
        self.assertEqual(e.mirror(to), 0)                                      # nothing new: no file is written, so nothing compiles again
        stray = os.path.join(to, "port", "gone.cpp")
        with open(stray, "w") as f:
            f.write("x")
        os.remove(os.path.join(to, "port", "main.cpp"))
        self.assertEqual((e.mirror(to), os.path.exists(stray)), (1, False))

    # ---- one that is different
    def test_a_changed_function_turns_its_pc_functions_off(self):
        made, calls = self.made, {x[0]: {a for _, a in x[3]} for x in self.made.functions}
        with open(os.path.join(ed.ROOT, *ed.MAIN_THREAD.split("/")), encoding="utf-8") as f:
            rows = {int(x[1], 16) for x in ed.ROW.finditer(f.read())}
        name = 0x0012F2D8 if 0x0012F2D8 in rows else sorted(rows)[len(rows) // 2]
        e = self.of(made.word(made.place_in(name), lambda w: w ^ 4))           # four bytes further on in the structure
        self.assertIn(name, e.natives_off)
        reach, more = {name}, True
        while more:
            more = {f for f, to in calls.items() if to & reach} - reach
            reach |= more
        self.assertLessEqual(set(e.natives_off), reach)                        # and only what comes by there
        text = e.rewritten(ed.MAIN_THREAD, ed.read(ed.ROOT, ed.MAIN_THREAD))
        self.assertEqual(len(ed.ROW.findall(text)), len(rows) - len(e.natives_off))
        self.assertEqual(self.run_main(made.word(made.place_in(name), lambda w: w ^ 4))[0], 0)

    def test_a_part_is_left_out(self):
        e = self.of(self.made.word(self.made.place_in(0x0006D8E8), lambda w: w ^ 4))
        self.assertIn("mouse", [x[0] for x in e.off])
        self.assertIn("the mouse turns the camera itself", e.report())
        said = e.engine_file().split("\n")
        self.assertIn("off mouse", said)                                       # port/title_hooks.cpp asks before it starts one
        self.assertIn("at 0006D8E8 FF06D8E8", said)                            # and nobody ever comes by there

    def other_variable(self, variable, by=4):
        """Half of the functions that use a variable take another one: which it is, is not certain any more"""
        m = self.made
        users = [x for x in m.functions if any(a == variable for _, a in x[3])]
        self.assertGreater(len(users), 1)
        d = bytearray(m.d)
        for s, _, _, refs in users[::2]:
            at = m.to(s + 4 * next(k for k, a in refs if a == variable)) - m.p.load[0][0] + m.p.load[0][2]
            w = struct.unpack_from(">I", d, at)[0]
            struct.pack_into(">I", d, at, w & 0xFFFF0000 | (w + by) & 0xFFFF)
        return d

    def test_a_variable_that_only_pc_functions_use(self):
        """Not found: its PC functions are off, the game's own run, and everything else stays."""
        variable = 0x00766EF0                                                  # natives/main/path_search.cpp
        e = self.of(self.other_variable(variable))
        self.assertIn(variable, e.lost)
        self.assertEqual(e.missing, [])
        self.assertIn(("path_search", None), e.natives_off.values())
        self.assertLess(len(e.natives_off), 20)
        rows = lambda text: {x[2] for x in ed.ROW.finditer(text)}
        old = ed.read(ed.ROOT, ed.MAIN_THREAD)
        self.assertEqual(rows(old) - rows(e.rewritten(ed.MAIN_THREAD, old)), {n for n, _ in e.natives_off.values()})
        self.assertRegex(e.report(), r"(?m)^off: the PC function path_search \(.*because a variable or a function of it was not found$")
        self.assertEqual(self.run_main(self.other_variable(variable))[0], 0)

    def test_the_main_loop_may_be_another(self):
        """It is a big function that every edition may change: the one place in it that the port needs is found by what it calls."""
        i = ed.bisect.bisect_right(self.made.starts, 0x00192E30) - 1
        s, n, _, refs = self.made.functions[i]                                 # (the first value it loads as a number: another one)
        taken = {k for k, _ in refs}
        at = next(s + 4 * k for k in range(n) if k not in taken and self.made.p.u32(s + 4 * k) >> 16 & 0xFC1F == 0x3800)
        e = self.of(self.made.word(at, lambda w: w ^ 4))
        self.assertIn(i, e.m.changed)
        self.assertEqual((e.where(0x00192E30), e.off), (self.made.to(0x00192E30), []))

    def test_without_something_needed_it_is_refused(self):
        code, said = self.run_main(self.made.word(self.made.place_in(0x003AA840), lambda w: w ^ 4))
        self.assertEqual(code, 3)
        with open(os.path.join(self.d, "out", "report.txt"), encoding="utf-8") as f:
            self.assertRegex(f.read(), r"(?m)^not found, and the port cannot do without: 003AA840, for port/title_hooks\.cpp")
        self.assertRegex(said, r"^The port cannot use this edition of inFAMOUS yet \(BCES00220\): .*\.$")
        self.assertFalse(os.path.exists(os.path.join(self.d, "out", "title.json")))

    def test_a_program_that_was_made_much_later(self):
        """The files' tables in another order, one function in a hundred at another place, one in twenty another one: some that look alike are taken
        for others. That must neither lead to a wrong address nor cost the port the addresses that many functions read."""
        chance = random.Random(1)

        def order(n):
            away = {i for i in range(1, n) if chance.random() < 0.01}
            order = [i for i in range(n) if i not in away]
            for i in sorted(away):
                order.insert(chance.randrange(1, len(order)), i)
            return order

        made = Moved(self.data, order, lambda x: [x[0], *chance.sample(x[1:], len(x) - 1)])
        needed = {made.starts[bisect.bisect_right(made.starts, a) - 1] for a in self.of(self.made.d).used if made.p.lo <= a < made.p.code_end}
        d, changed = bytearray(made.d), set()
        for s, n, _, refs in made.functions:
            taken = {k for k, _ in refs}
            free = [k for k in range(n) if k not in taken and made.p.u32(s + 4 * k) >> 26 in (14, 32, 36)]     # addi, lwz, stw
            if s not in needed and free and chance.random() < 0.05:
                at = made.to(s + 4 * chance.choice(free)) - made.p.load[0][0] + made.p.load[0][2]
                struct.pack_into(">I", d, at, struct.unpack_from(">I", d, at)[0] ^ 4)
                changed.add(s)
        self.assertGreater(len(changed), 500)
        e = self.of(d)
        found = {a: e.where(a) for a in e.used if a not in e.lost}
        self.assertEqual({a: x for a, x in found.items() if x != made.to(a)}, {})
        self.assertEqual({i: j for i, j in e.m.same.items() if i not in e.m.strays and i in e.m.alone and e.m.new[j][0] != made.new[i]}, {})
        self.assertLess(len(e.lost), len(e.used) // 50)
        # (these name functions that others look like and that nobody calls by name: where such a one has changed its place, nothing tells them apart)
        self.assertEqual(({part[0] for part in e.off} - {"test-play", "city"}, e.missing), (set(), []), [(hex(a), e.about(a)) for a in sorted(e.lost)])

    def test_a_wrong_twin_does_not_outvote_the_others(self):
        """One of many functions reads another variable than the others: the variable stays, and that function is not trusted any more."""
        m, variable = self.made, 0x00760C04
        users = [x for x in m.functions if any(a == variable for _, a in x[3])]
        self.assertGreater(len(users), 10)
        s, _, _, refs = one = next(x for x in users if len({a for _, a in x[3] if a >= m.p.code_end}) == 2)      # (it reads nothing else in there)
        e = self.of(m.word(s + 4 * next(k for k, a in refs if a == variable), lambda w: w & 0xFFFF0000 | (w + 4) & 0xFFFF))
        self.assertEqual(e.where(variable), m.to(variable))
        self.assertFalse(e.fits(s))
        self.assertEqual([hex(x[0]) for x in users if x is not one and not e.fits(x[0])], [])

    def test_the_port_wraps_a_function_that_reads_another_number(self):
        """The clock, the loader: the game's own code runs inside the port's, so its numbers may be others. A PC function in its place may not."""
        m, us = self.made, ed.shape()
        number = next(a for _, a in us.functions[us.around(0x00078AA0)][3] if us.tables.get(a, 0) >> 32)
        d, (lo, _, at) = bytearray(m.d), m.p.load[1]
        d[at + number - lo + 3] ^= 1
        e = self.of(d)
        self.assertFalse(e.fits(0x00078AA0))
        self.assertEqual((e.missing, e.where(0x00078AA0)), ([], m.to(0x00078AA0)))
        self.assertIn("\n%08X\n" % m.to(0x00078AA0), e.lines(".hooks.txt"))

    def test_two_answers_are_none(self):
        """One function that takes another variable: the variable the port needs is not certain any more."""
        clock, m = 0x00761F20, self.made
        s, _, _, refs = next(x for x in m.functions if any(a == clock for _, a in x[3]))
        at = s + 4 * next(k for k, a in refs if a == clock)
        with self.assertRaises(ed.Unusable):
            self.of(m.word(at, lambda w: w & 0xFFFF0000 | (w + 4) & 0xFFFF))

    def test_other_programs(self):
        for data in (b"MZ" + bytes(200), self.data[:4096], b"\x7fELF\x02\x02" + bytes(4096)):
            self.assertEqual(self.run_main(data)[0], 3)

    # ---- the build
    def test_rebuild_takes_the_copy(self):
        e = self.of(self.made.d)
        e.write(os.path.join(self.d, "edition"))
        ran = []
        for n, v in (("ELF", os.path.join(self.d, "EBOOT.elf")), ("SOURCES", ed.ROOT), ("run", lambda step, cmd, *_: ran.append(cmd) or ""),
                     ("write_native_images", lambda: None)):
            self.addCleanup(setattr, rebuild, n, getattr(rebuild, n))
            setattr(rebuild, n, v)
        t = rebuild.edition(os.path.join(self.d, "edition", "title.json"))
        self.assertEqual(rebuild.SOURCES, os.path.join(self.d, "edition", "src"))
        self.assertTrue(os.path.isfile(os.path.join(rebuild.SOURCES, "natives", "main", "main_thread.cpp")))
        for name in (t["hooks"], t["heat"]):
            self.assertEqual(rebuild.beside(t, name), os.path.join(self.d, "edition", name))
        self.assertEqual(rebuild.beside(t, t["spu_branches"]), os.path.join(ed.ROOT, "titles", t["spu_branches"]))
        self.assertIn("wwsjob_pm_at_0069CD80", t["spu_names"].values())        # and the SPU programs keep the names natives/spu knows
        rebuild.step_module(t)
        cmd = ran[-1]
        self.assertEqual((cmd[cmd.index("--sources") + 1], cmd[cmd.index("--heat") + 1]), (rebuild.SOURCES, os.path.join(self.d, "edition", "heat.txt")))


if __name__ == "__main__":
    unittest.main()
