"""What goes out with the port of a training run's counts (tools/counts.py), and how the build uses it (build_module.py, rebuild.py).
Made-up functions and a made-up compiler; nothing is compiled.
    python -I tools/tests/test_counts.py
"""
import argparse
import io
import os
import re
import shutil
import sys
import tempfile
import unittest
from contextlib import redirect_stdout

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import build_module as bm  # noqa: E402
import counts  # noqa: E402
import rebuild  # noqa: E402

GAME = "?func_%s@@YAXPEAUppu_context@@@Z"
TEXT = """:ir
job.c;step
# Func Hash:
11
# Num Counters:
5
# Counter Values:
900
0
0
0
7
# Num Value Kinds:
1
# ValueKind = IPVK_IndirectCallTarget:
0
# NumValueSites:
1
1
?func_00012340@@YAXPEAUppu_context@@@Z:55

?func_00012340@@YAXPEAUppu_context@@@Z
# Func Hash:
22
# Num Counters:
1
# Counter Values:
800

"""


def read(path):
    with open(path, encoding="ascii") as f:
        return f.read()


class Case(unittest.TestCase):
    def setUp(self):
        self.d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.d, True)
        self.env = dict(os.environ)
        self.addCleanup(lambda: (os.environ.clear(), os.environ.update(self.env)))
        for k in ("PORT_COUNTS", "PORT_HEAT", "PORT_ENGINE_PGO", "PORT_ENGINE_LTO", "PORT_PGO", "PORT_TITLE", "PORT_ENGINE_COUNTS"):
            os.environ.pop(k, None)

    def p(self, *n):
        return os.path.join(self.d, *n)

    def put(self, name, text):
        f = self.p(*name.split("/"))
        os.makedirs(os.path.dirname(f), exist_ok=True)
        with open(f, "w", encoding="utf-8", newline="\n") as h:
            h.write(text)
        return f

    def swap(self, m, n, v):
        self.addCleanup(setattr, m, n, getattr(m, n))
        setattr(m, n, v)

    def quiet(self, fn, *a, **k):
        o = io.StringIO()
        with redirect_stdout(o):
            r = fn(*a, **k)
        return r, o.getvalue()


class GoesOut(Case):
    WORDS = ({"job.c", "main.cpp"}, {"step", "draw", "func_00012340", "g_table", "helper"})

    def test_text_form(self):
        self.assertEqual(counts.parse(TEXT.split("\n")), [("job.c;step", 11, [900, 0, 0, 0, 7]), (GAME % "00012340", 22, [800])])

    def test_only_ours(self):
        own = lambda n: counts.is_own(n, *self.WORDS)
        for n in ("job.c;step", "?draw@game@@YA_NPEAUppu_context@@@Z", "step", "main.cpp;?helper@?A0x12AB@@YAHH@Z"):
            self.assertTrue(own(n), n)
        # whatever a translator made, even when our sources name it (a hook does), and what no source of ours holds
        for n in ("main.cpp;??$draw@$02@?A0x12AB@game@@YAXPEAUppu_context@@@Z", "main.cpp;??R<lambda_1>@?0??step@game@@YA_NH@Z@QEBA?A?<auto>@@I@Z"):
            self.assertTrue(own(n), n)
        for n in (GAME % "00012340", "func_00012340", "main.cpp;??R<lambda_1>@?0??unknown@game@@YA_NH@Z@QEBA?A?<auto>@@I@Z", "job.c;func_00012340", "jobmod_4437_e80_spu_func_00000100", "spu_1_spu_recomp_register",
                  "ppu_recomp_003.cpp;helper", "other.c;step", "?unknown@@YAXXZ"):
            self.assertFalse(own(n), n)

    def test_file(self):
        out = self.p("library.txt")
        recs = counts.parse(TEXT.split("\n")) + [("job.c;draw", 3, [0, 0]), ("main.cpp;?helper@?A0x12AB@@YAHH@Z", 4, [5])]
        self.quiet(counts.export, recs, out, "x", words=self.WORDS)
        rest = (counts.REST, 0, [768])                      # (800, in steps of an eighth) the game's own: how often, not what
        self.assertEqual(counts.read(out), [rest, ("job.c;step", 11, [900, 0, 0, 0, 7]), ("main.cpp;?helper@?A0x12AB@@YAHH@Z", 4, [5])])
        text = read(out)
        self.assertIn("job.c;step 11 900 0*3 7\n", text)
        self.assertNotIn("func_", text)
        self.quiet(counts.export, recs, out, "x", anywhere=False, words=self.WORDS)      # the engine: that name fits only this folder
        self.assertEqual([r[0] for r in counts.read(out)], [counts.REST, "job.c;step"])

    def test_the_lines_for_hot_and_cold_stay(self):
        recs = [("job.c;step", 1, [1000000] * 9 + [70])] + [(GAME % ("%08X" % i), 2, [30000 + 7 * i, 3]) for i in range(1, 900)]
        self.quiet(counts.export, recs, self.p("library.txt"), "x", words=self.WORDS)
        for share in (0.5, 0.9, 0.99, 0.999999):
            was, now = counts.hot_line(recs, share), counts.hot_line(counts.read(self.p("library.txt")), share)
            self.assertTrue(was * 7 / 8 <= now <= was * 8 / 7, (share, was, now))
        self.assertLess(len(read(self.p("library.txt"))), 1000)

    def test_calls_through_pointers_and_copies(self):
        words, st = self.WORDS, "main.cpp;?helper@?A0x12AB@@YAHH@Z"
        kinds = {0: [[], [(st, 95), (GAME % "00012340", 5)], [(st, 5), ("** External Symbol **", 95)]], 1: [[("16", 7), ("513", 1)]]}
        line = counts.own_values(kinds, words)
        self.assertEqual(line, f" +0/3;1={st}:95 +1/1;0=16:7,513:1")      # the last call mostly goes elsewhere: its site stays, empty
        text = counts.values_text(line)
        values = {}
        counts.parse(["f", "# Func Hash:", "1", "# Num Counters:", "1", "# Counter Values:", "9"] + text.split("\n"), values)
        self.assertEqual(values, {("f", 1): {0: [[], [(st, 95)], []], 1: [[("16", 7), ("513", 1)]]}})
        self.assertEqual(counts.own_values({0: [[(GAME % "00012340", 55)]]}, words), "")
        self.assertEqual(counts.values_text(""), "")

    def test_wrong_lines(self):
        for bad in (GAME % "00012340" + " 1 2", "job.c;step 1", "job.c;step x 2", "job.c;step 1 2 three", "x" * 4001 + " 1 2",
                    "job.c;step 1 2 +0/1;0=" + GAME % "00012340" + ":5"):
            with self.assertRaises(ValueError):
                counts.read(self.put("bad.txt", bad + "\n"))

    def test_what_is_in_the_repository(self):
        for f in (counts.LIBRARY, counts.ENGINE):
            if os.path.isfile(f):
                self.assertTrue(counts.read(f))
        for n in os.listdir(os.path.join(counts.ROOT, "titles")):
            if n.endswith(".heat.txt"):
                h = counts.read_heat(os.path.join(counts.ROOT, "titles", n))
                self.assertEqual(len(set(h["hot"]) | set(h["ran"])), len(h["hot"]) + len(h["ran"]))

    def test_heat(self):
        recs = [(GAME % "00000010", 1, [10**6]), (GAME % "00000020", 1, [2 * 10**6, 5]), (GAME % "00000020", 2, [1]), (GAME % "00000030", 1, [3]),
                (GAME % "00000040_lifted", 1, [0]), ("job.c;step", 1, [10**12])]
        out = self.p("t.heat.txt")
        self.quiet(counts.heat, recs, out, "T")
        self.assertEqual(counts.read_heat(out), {"hot": ["00000020", "00000010"], "ran": ["00000030"]})
        m = self.put("t.map", " 0001:00000500       " + GAME % "00000010" + "  0000000180001500     x.obj\n"
                              " 0001:00000900       " + GAME % "00000020" + "  0000000180001900     x.obj\n")
        self.quiet(counts.heat, recs, out, "T", m)
        self.assertEqual(counts.read_heat(out)["hot"], ["00000010", "00000020"])
        with self.assertRaises(ValueError):
            counts.read_heat(self.put("bad.txt", "hot\n00000010 lwz\n"))


class IsUsed(Case):
    def ready(self, text="job.c;step 11 900 0*3 7\n", tool="tool"):
        self.made = []

        def run(cmd, **k):
            self.made.append(read(cmd[-1]))
            open(cmd[cmd.index("-o") + 1], "w").close()
        self.swap(counts.subprocess, "run", run)
        return self.quiet(counts.ready, self.put("library.txt", text), self.p("out"), tool)

    def test_ready(self):
        a, _ = self.ready()
        self.assertTrue(os.path.isfile(a))
        self.assertEqual(counts.parse(self.made[0].split("\n")), [("job.c;step", 11, [900, 0, 0, 0, 7])])
        self.assertEqual((self.ready()[0], self.made), (a, []))          # the same counts: the same file, nothing to do
        b, _ = self.ready("job.c;step 11 901 0*3 7\n")
        self.assertNotEqual(a, b)
        self.assertEqual(os.listdir(self.p("out")), [os.path.basename(b)])

    def test_never_stops_a_build(self):
        self.assertEqual(counts.ready(self.p("none.txt"), self.d, "tool"), "")
        f, said = self.ready(tool=None)
        self.assertEqual(f, "")
        self.assertIn("without the counts", said)
        f, said = self.ready("something else\n")
        self.assertEqual(f, "")
        self.assertIn("cannot be used", said)

    def test_lost(self):
        said = ("a.c: warning: job.c: function control flow change detected (hash mismatch) step Hash = 12 up to 900 count discarded [-Wbackend-plugin]\n"
                "b.c: warning: job.c: function control flow change detected (hash mismatch) step Hash = 12 up to 950 count discarded [-Wbackend-plugin]\n")
        self.assertEqual(counts.lost(said), {"step": 950})

    def test_ours_or_translated(self):
        self.assertTrue(bm.is_ours(os.path.join(bm.ROOT, "natives", "main", "x.cpp"), self.p("port")))
        self.assertFalse(bm.is_ours(self.p("port", "recompiled", "ppu_recomp_000.cpp"), self.p("port")))
        self.assertTrue(bm.is_ours(self.p("port2", "x.cpp"), self.p("port")))

    def heat(self, level=None, pgo="", text="hot\n00000020 00000099\nran\n00000010\n"):
        if level is not None:
            os.environ["PORT_HEAT"] = level
        self.put("port/recompiled/ppu_recomp.h", "".join(f"void func_{n}(ppu_context* ctx);\n" for n in ("00000010", "00000020", "00000030")))
        f = self.put("t.heat.txt", text)
        self.swap(counts, "heat_file", lambda t: f)
        (h, o), said = self.quiet(bm.heat_files, argparse.Namespace(port=self.p("port"), pgo=pgo), self.p("obj"))
        return (read(h) if h else "", read(o) if o else "", said)

    def test_list_for_the_compiler_and_the_linker(self):
        marks = lambda t: re.findall(r"\(\((\w+)\)\) void func_(\w+)\(", t)
        h, o, _ = self.heat()
        self.assertEqual(marks(h), [("hot", "00000020")])                 # 00000099 is not in this translation
        self.assertEqual(o.split(), [GAME % "00000020", GAME % "00000099", GAME % "00000010"])
        self.assertEqual(marks(self.heat("2")[0]), [("hot", "00000020"), ("cold", "00000030")])
        for off in ({"level": "0"}, {"level": "1", "pgo": "gen"}, {"level": "1", "text": "hot\nadd r3\n"}):
            self.assertEqual(self.heat(**off)[:2], ("", ""))

    def test_the_same_list_compiles_nothing_again(self):
        self.heat()
        t = os.stat(self.p("obj", "heat.h")).st_mtime_ns
        self.heat()
        self.assertEqual(os.stat(self.p("obj", "heat.h")).st_mtime_ns, t)


class Engine(Case):
    def setUp(self):
        super().setUp()
        import port_paths
        self.swap(port_paths, "get", lambda k, required=True: self.p("llvm"))
        self.swap(rebuild, "PORT", self.p("a port"))
        self.swap(counts, "ENGINE", self.p("engine.txt"))
        self.swap(counts, "ready", lambda f, d, t: os.path.join(d, "engine-1.profdata") if os.path.isfile(f) else "")

    def test_default(self):
        self.assertEqual(rebuild.engine_counts(), ("", "", ""))           # no file: the same build as ever
        self.put("engine.txt", "x")
        cc, link, used = rebuild.engine_counts()
        self.assertIn('"/clang:-fprofile-use=' + self.p("a port", "counts", "engine-1.profdata").replace("\\", "/") + '"', cc)
        self.assertEqual(link, "")
        os.environ["PORT_ENGINE_COUNTS"] = self.p("not there.txt")
        self.assertEqual(rebuild.engine_counts(), ("", "", ""))
        os.environ["PORT_ENGINE_COUNTS"] = self.put("other.txt", "x")
        self.assertTrue(rebuild.engine_counts()[2])
        os.environ["PORT_COUNTS"] = "0"
        self.assertEqual(rebuild.engine_counts(), ("", "", ""))

    def test_counting(self):
        os.environ["PORT_ENGINE_PGO"] = "gen"
        with self.assertRaises(rebuild.StepError):
            rebuild.engine_counts()
        self.put("llvm/lib/clang/22/lib/windows/clang_rt.profile-x86_64.lib", "")
        cc, link, used = rebuild.engine_counts()
        self.assertIn("-DPORT_PGO_GEN", cc)
        self.assertIn("clang_rt.profile", link)

    def test_own_and_wrong(self):
        os.environ["PORT_ENGINE_PGO"] = "use:" + self.put("e.profdata", "x")
        self.assertEqual(rebuild.engine_counts()[2], self.p("e.profdata"))
        for bad in ("use:" + self.p("none"), "yes"):
            os.environ["PORT_ENGINE_PGO"] = bad
            with self.assertRaises(rebuild.StepError):
                rebuild.engine_counts()

    def test_across_files(self):
        os.environ["PORT_ENGINE_LTO"] = "1"
        cc, link, _ = rebuild.engine_counts()
        self.assertIn("-flto=thin", cc)
        self.assertIn("lldltojobs", link)


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])
