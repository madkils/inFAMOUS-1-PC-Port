"""What does the port find in the programs that players reported (REPORT A PROBLEM: edition.shape in the zip)? A report holds hashes and addresses, so the
finder can work with a program that is not here: everything but the bytes themselves, so a function that only does the same in another order counts as
changed, and the program for the SPUs' work is taken for the known one. The reports are nobody else's business: they stay out of the repository.
    EDITION_REPORTS=<folder with the zips> python -P tools/tests/test_edition_reports.py
"""
import glob
import json
import os
import shutil
import sys
import tempfile
import unittest
import zipfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [os.path.dirname(HERE), HERE]
import edition as ed  # noqa: E402
import test_edition_compiles as compiles  # noqa: E402

FOLDER = os.environ.get("EDITION_REPORTS") or os.path.join(ed.ROOT, "work", "debug-reports")
BIG = 32 << 20                                                       # what a report's list unpacks to at most


class Unknown:
    """Something the report does not say: it counts as the same. (What the player's own Setup found stands in edition.txt.)"""

    def __eq__(self, other):
        return True

    def __ne__(self, other):
        return False

    __hash__ = None


class Reported(ed.Shape):
    """A program, as far as a report knows it, with the parts of ed.Program that ed.Match asks for"""

    def __init__(self, s, us):
        super().__init__(s)
        self.load = [(0x10000, self.first_end, 0), (self.data, max([self.data, *self.constants]) + 1, 0)]
        self.known_functions = self.functions
        if not self.jumps:                                           # 0.1.2 did not say which are the jumps into the PS3's libraries: they lie
            mine = sorted(us.jumps)                                  # behind everything else, in one row, and as many as here is all that can be asked
            by = self.code_end - us.code_end
            row = [a + by for a in mine]
            inside = [f for f in self.known_functions if row[0] <= f[0] <= row[-1]]
            if {f[0] for f in inside} - set(row):
                raise ValueError("the jumps to the libraries lie in another way")
            hashes = [us.functions[us.index[a]] for a in mine]
            self.known_functions = sorted([f for f in self.known_functions if not row[0] <= f[0] <= row[-1]] + [(a, h[1], h[2], []) for a, h in zip(row, hashes)])
            self.jumps = set(row)
            self.starts = [f[0] for f in self.known_functions]
        self.said = {a: w for a, w in self.tables.items()}

    def functions_(self):
        return self.known_functions

    def u32(self, a):
        return self.said.get(a, 0)

    def bytes(self, a, n):
        return b""


def fit(shape_bytes, title_id):
    """The Edition of a reported program"""
    us, unpack = ed.shape(), zlib.decompressobj()
    s = json.loads(unpack.decompress(shape_bytes, BIG))
    p = Reported(s, us)
    p.functions = p.functions_

    class Fitted(ed.Edition):
        def _only_calls(self):                                       # (which of the places is a call: the report does not say. One is enough to know)
            for back, callee in ed.ONLY_CALLS.items():
                to = self.m.called(callee)
                here = [f + 4 * i for f, _, _, refs in self.m.new for i, a in refs if a == to]
                if to and len(here) == 1:
                    self.sites[back] = here[0] + 4

        def _spu(self):
            new = {h: at for _, at, h in p.spu}
            self.blobs = {at: new[h] for _, at, h in self.us.spu if h in new}
            self.spu_off = [n for n, _, h in self.us.spu if h not in new]
            self.pm = self.m.address(int(self.title["policy_module"]["va"], 0))

        def _languages(self):
            return []

    e = Fitted.__new__(Fitted)
    e.title_id, e.root, e.absent, e.calls, e.sha = title_id, ed.ROOT, frozenset(), {}, s["program"]
    with open(os.path.join(ed.TITLES, ed.US + ".json"), encoding="utf-8") as f:
        e.title = json.load(f)
    e.off, e.natives_off, e.spu, e.spu_off, e.lost, e.lost_calls = [], {}, {}, [], set(), set()
    e.used, e.sites, e.nothing, e.hooks_off, e.missing, e.languages = ed.collections.defaultdict(set), {}, {}, set(), [], []
    e.plain = e.known = False
    e.us, e.p = us, p
    # what is a hash already stays one; a constant can be compared where it was taken with the same length: from there to the next thing that is known
    keep = ed.number_hash, ed.constant, ed.meaning
    ed.number_hash = lambda w: w if w >> 32 else keep[0](w)
    ed.constant = lambda q, starts, a, n: (q.constants[a][1] if q.constants.get(a, (0,))[0] == n else Unknown()) if q is p else keep[1](q, starts, a, n)
    ed.meaning = lambda q, f, back: "?" * 8 if q is p else keep[2](q, f, back)
    try:
        e.m = ed.Match(us, p)
        e._fit()
    finally:
        ed.number_hash, ed.constant, ed.meaning = keep
    return e


def reports():
    for path in sorted(glob.glob(os.path.join(FOLDER, "**", "*.zip"), recursive=True)):
        try:
            with zipfile.ZipFile(path) as z:
                names = {i.filename: i.file_size for i in z.infolist()}
                if 0 < names.get("edition.shape", 0) < BIG and names.get("edition.txt", 0) < BIG:
                    yield path, z.read("edition.shape"), z.read("edition.txt").decode("utf-8", "replace")
        except (OSError, zipfile.BadZipFile):
            continue


class Reports(unittest.TestCase):
    def test_every_program_that_was_reported(self):
        seen = 0
        for path, shape, text in reports():
            with self.subTest(report=os.path.relpath(path, FOLDER)):
                e = fit(shape, text[:9] if text[:4].isalpha() else ed.US)
                seen += 1
                m = e.m
                print("\n%s, %s: %d functions, the same %d, changed %d; off: %s; PC functions off: %s; not found: %s; calls not found: %s"
                      % (os.path.relpath(path, FOLDER), e.title_id, len(m.new), len(m.same), len(m.changed), [x[0] for x in e.off] or "none",
                         ", ".join("%s (%s)" % (n, "%08X" % why if why else "a variable") for n, why in e.natives_off.values()) or "none",
                         ", ".join("%08X%s" % (a, e.about(a)) for a in sorted(e.lost)) or "none", ", ".join("%08X" % a for a in sorted(e.lost_calls & e.calls)) or "none"))
                self.assertEqual((e.missing, e.lost_calls & e.calls), ([], set()))
                if os.path.isfile(compiles.HEADER):                            # and the port's own code compiles for it
                    d = tempfile.mkdtemp()
                    self.addCleanup(shutil.rmtree, d, True)
                    wrong = compiles.compile_natives(e, d, {f[0] for f in m.new} | {a for f in m.new for _, a in f[3] if e.p.lo <= a < e.p.code_end})
                    self.assertEqual(wrong, [], "\n".join(wrong)[:4000])
        if not seen:
            self.skipTest("no reports in " + FOLDER)


if __name__ == "__main__":
    unittest.main()
