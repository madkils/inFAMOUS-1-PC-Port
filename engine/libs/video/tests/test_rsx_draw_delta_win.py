"""(rnd1) Build and run test_rsx_draw_delta on Windows (no game, no GPU).

    python -I test_rsx_draw_delta_win.py [--seeds 1,2,3] [--base <toolkit dir>] [--out <dir>]

Builds the test with clang-cl against this toolkit's draw engine, runs every
seed three times -- PS3RECOMP_ENG_DELTA=0, =1, and =1 with
PS3RECOMP_ENG_DELTA_VERIFY=1 -- and checks that the three backend logs are
byte-identical and that verify mode reported no difference. (fastdraw) Three
more: =1 with PS3RECOMP_ENG_FASTDRAW=0 (the whole tail), with
PS3RECOMP_FASTDRAW2=0 (one pair-memo way) and with
PS3RECOMP_ENG_FASTDRAW_VERIFY=2 (no [fastdraw-verify] line allowed). --base also builds
the test against another toolkit tree (e.g. the commit before the delta
engine) and checks that its log equals the delta engine's. Needs the port's
tools/vsenv.py (found by walking up from this file, or PORT_ROOT).
Exit 0 = every check passed.
"""
import argparse, os, re, subprocess, sys, zlib
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
TK = os.path.normpath(os.path.join(HERE, "..", "..", ".."))


def find_root():
    r = os.environ.get("PORT_ROOT")
    if r: return r
    d = TK
    for _ in range(6):
        d = os.path.dirname(d)
        if os.path.exists(os.path.join(d, "tools", "vsenv.py")): return d
    sys.exit("tools/vsenv.py not found: set PORT_ROOT to the port project folder")


ROOT = find_root()
sys.path.insert(0, os.path.join(ROOT, "tools"))
from vsenv import vs_env  # noqa: E402
ENV = vs_env()
CLANG = r"C:\Program Files\LLVM\bin\clang-cl.exe"
LLD = r"C:\Program Files\LLVM\bin\lld-link.exe"
INC = ["include", r"libs\system", r"libs\filesystem", r"libs\input", r"libs\audio", r"libs\video", r"libs\network",
       r"libs\spurs", r"libs\sync", r"libs\codec", r"libs\font", r"libs\misc", r"runtime\spu", r"runtime\platform\win32_include"]
ENGINE = [r"libs\video\rsx_draw_engine.c", r"libs\video\rsx_dispatch.c", r"libs\video\rsx_vertex_compact.c",
          r"libs\video\rsx_vertex_fetch.c", r"libs\video\rsx_texture_layout.c", r"libs\video\rsx_fp_decompiler.c",
          r"libs\video\rsx_vp_decompiler.c", r"libs\video\rsx_button_icons.c", r"libs\video\rsx_wtrack.c", r"libs\video\rsx_georeg.c",
          r"libs\video\rsx_split.c", r"libs\video\rsx_pcr_lists.c", r"libs\video\pc_draws.c", r"libs\video\rsx_tc.c", r"libs\video\rsx_tp_sync.c",
          r"libs\video\rsx_hdtex.c", r"libs\video\rsx_image_io.c", r"runtime\platform\win32_posix_min.c", r"runtime\platform\win32_compat.c",
          r"libs\video\pc_arcs.cpp", r"libs\video\pc_fx.c", r"libs\video\pc_stats.c", r"libs\video\pc_city.c", r"libs\spurs\native_jobs\job201_fx.c"]
ENGINE = [s for s in ENGINE if os.path.exists(os.path.join(TK, s))]   # pc_draws.c: a tree without pc/draws has none


def lang(flags, src):
    """the flags for a C++ source (pc_arcs.cpp among the engine's C files)"""
    return [f for f in flags if f != "/std:c17"] + ["-std:c++20", "/EHsc"] if src.endswith(".cpp") else flags


# a test of shader texts only: the engine names the guest's memory, nothing asks for it (if something does, it says so)
NO_GUEST = """#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
uint8_t* vm_base; uint32_t ppu_vm_size;
static uint32_t no_guest(const char* f) { fprintf(stderr, "%s: this test has no guest memory\\n", f); fflush(stderr); _exit(3); return 0; }
uint32_t cellGcmResolveIO(uint32_t o) { (void)o; return no_guest("cellGcmResolveIO"); }
uint32_t cellGcmResolveLocated(int l, uint32_t o) { (void)l; (void)o; return no_guest("cellGcmResolveLocated"); }
"""


def compile_all(jobs, base, inc, obj, at_once=4):
    """jobs: (source, extra flags); at most `at_once` compilers at a time. Returns the objects; ends the test when one fails."""
    def cc(j):
        o = os.path.join(obj, os.path.basename(j[0]) + ".obj")
        p = subprocess.run([CLANG] + base + j[1] + inc + ["/Fo" + o, "-c", "--", j[0]], env=ENV, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        return o, p.returncode and "compile failed: %s\n%s" % (j[0], p.stdout[-4000:])
    with ThreadPoolExecutor(at_once) as ex:
        r = list(ex.map(cc, jobs))
    for _, e in r:
        if e: sys.exit(e)
    return [o for o, _ in r]


def link(exe, objs, libs):
    """A name left open ends the test here, by its name: a program made with /FORCE dies without a word at the first call of one."""
    if os.path.exists(exe): os.remove(exe)
    p = subprocess.run([LLD, "/nologo", "/DEBUG", "/errorlimit:0", "/OUT:" + exe] + objs + libs, env=ENV, capture_output=True, text=True)
    t = p.stdout + p.stderr
    miss = sorted(set(re.findall(r"undefined symbol: (.+)", t)))
    if miss: sys.exit("link failed: %d names are open (delta_test_stubs.c or the test's own stubs need them): %s" % (len(miss), " ".join(miss)))
    if p.returncode or not os.path.exists(exe): sys.exit("link failed:\n" + t[-4000:])
    return exe


def build(tk, out_dir, name):
    obj = os.path.join(out_dir, name + "_obj")
    os.makedirs(obj, exist_ok=True)
    flags = ["/nologo", "-DPS3RECOMP_RSX_VULKAN"] + ["-I" + os.path.join(tk, i) for i in INC] + [
        "/DWIN32", "/D_WINDOWS", "/O2", "/DNDEBUG", "/std:c17", "-MD", "/Z7", "-w", "-fno-strict-aliasing",
        "/clang:-ffp-contract=off", "-msse4.1", "/FI" + os.path.join(tk, r"runtime\platform\win32_posix_min.h")]
    srcs = [os.path.join(HERE, "test_rsx_draw_delta.c"), os.path.join(HERE, "delta_test_stubs.c")] + \
           [os.path.join(tk, s) for s in ENGINE]
    objs = []
    for s in srcs:
        o = os.path.join(obj, os.path.basename(s) + ".obj")
        p = subprocess.run([CLANG] + lang(flags, s) + ["/Fo" + o, "-c", "--", s], env=ENV, capture_output=True, text=True)
        if p.returncode:
            sys.exit("compile failed: %s\n%s" % (s, (p.stdout + p.stderr)[-3000:]))
        objs.append(o)
    exe = os.path.join(out_dir, name + ".exe")
    p = subprocess.run([LLD, "/nologo", "/DEBUG", "/OUT:" + exe] + objs + ["kernel32.lib", "user32.lib", "synchronization.lib", "advapi32.lib"],
                       env=ENV, capture_output=True, text=True)
    if p.returncode:
        sys.exit("link failed:\n" + (p.stdout + p.stderr)[-3000:])
    return exe


def run(exe, log, seed, extra):
    env = dict(os.environ)
    for k in ("PS3RECOMP_ENG_DELTA", "PS3RECOMP_ENG_DELTA_VERIFY", "PS3RECOMP_ENG_FASTDRAW", "PS3RECOMP_FASTDRAW2",
              "PS3RECOMP_ENG_FASTDRAW_VERIFY"): env.pop(k, None)
    env.update(extra)
    env["PS3RECOMP_ENG_DELTA_STATS"] = "1"
    p = subprocess.run([exe, log, str(seed)], env=env, capture_output=True, text=True, timeout=900)
    if p.returncode:
        sys.exit("%s seed %s exited %d:\n%s" % (exe, seed, p.returncode, (p.stdout + p.stderr)[-2000:]))
    with open(log, "rb") as f:
        return f.read(), p.stdout + p.stderr


def film_marks(plain, marked):
    """PS3_PC_FILM_MASK: the same draws but for the bit 0x40 in the stencil value of those with a film's texture; -> what is wrong, how many"""
    a, b = plain.decode().splitlines(), marked.decode().splitlines()
    if len(a) != len(b): return "%d lines, not %d" % (len(b), len(a)), 0
    of = lambda l: int(re.search(r" stencil (\d+)", l).group(1))
    n, by_film, by_others = 0, [], set()
    first = next((i for i, l in enumerate(a) if l.startswith("present")), 0)       # the draws are watched from the first present on
    if a[:first] != b[:first]: return "marks before the first present", 0
    for x, y in zip(a[first:], b[first:]):
        tex = set(re.findall(r"=(h\d+)/", y))
        if x == y:
            if " stencil " in y: by_others |= tex
            continue
        if re.sub(r" stencil \d+", "", x) != re.sub(r" stencil \d+", "", y) or of(y) != of(x) | 0x40: return "another draw: %s" % y[:300], n
        n += 1; by_film.append(tex)
    odd = sum(not (t - by_others) for t in by_film)
    return ("%d marked draws have only textures that others have without the mark" % odd if odd else "" if n else "nothing was marked"), n


def pieces(old, new):
    """PS3_PC_DRAWS_OUTSIDE: the log of 0 against another's, piece by piece -> what is wrong, pieces outside, left out"""
    def cut(t):                                 # objects by what they were made of: a draw left out may leave a pipeline to a later one
        r, what = [[]], {}
        for l in t.decode().splitlines():
            made = re.match(r"(\w+_create|\w+_snapshot|depth_rgba8) (h\d+)(.*)", l)
            l = re.sub(r"\bh\d+\b", lambda k: what.get(k.group(), k.group()), made.group(3) if made else l)
            if made: what[made.group(2)] = "%s-%08x" % (made.group(1), zlib.crc32(l.encode()))
            elif l.startswith("piece"): r.append([l])
            else: r[-1].append(l)
        return r
    a, b = cut(old), cut(new)
    if len(a) != len(b): return "%d pieces, not %d" % (len(b), len(a)), 0, 0
    out = left = 0
    for x, y in zip(a, b):
        out += x[0].endswith(": outside")
        if x == y: continue
        if not x[0].endswith(": outside") or y != [l for l in x if not l.startswith(("draw", "  with"))]:      # (a clear before the next piece stays)
            return "%s: %s / %s" % (x[0], x[1:3], y[1:3]), out, left
        left += 1
    return "", out, left


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--seeds", default="1,2,3,4,5,6")
    ap.add_argument("--base", default="")
    ap.add_argument("--out", default=os.path.join(HERE, "..", "..", "..", "..", "work", "tmp", "rsx_delta_test"))
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    exe = build(TK, a.out, "test_rsx_draw_delta")
    base = build(a.base, a.out, "test_rsx_draw_delta_base") if a.base else None
    bad = 0
    for seed in [s for s in a.seeds.split(",") if s]:
        off, _ = run(exe, os.path.join(a.out, "off_%s.log" % seed), seed, {"PS3RECOMP_ENG_DELTA": "0"})
        on, err_on = run(exe, os.path.join(a.out, "on_%s.log" % seed), seed, {"PS3RECOMP_ENG_DELTA": "1"})
        ver, err_v = run(exe, os.path.join(a.out, "verify_%s.log" % seed), seed,
                         {"PS3RECOMP_ENG_DELTA": "1", "PS3RECOMP_ENG_DELTA_VERIFY": "1"})
        diffs = [l for l in err_v.splitlines() if l.startswith("[delta-verify]")]
        stats = [l for l in err_on.splitlines() if l.startswith("[delta]")]
        # (fastdraw) the short tail off, round 2 off, the fast path verified
        f0, _ = run(exe, os.path.join(a.out, "fast0_%s.log" % seed), seed, {"PS3RECOMP_ENG_DELTA": "1", "PS3RECOMP_ENG_FASTDRAW": "0"})
        f2, _ = run(exe, os.path.join(a.out, "fast2off_%s.log" % seed), seed, {"PS3RECOMP_ENG_DELTA": "1", "PS3RECOMP_FASTDRAW2": "0"})
        fv, err_fv = run(exe, os.path.join(a.out, "fastverify_%s.log" % seed), seed,
                         {"PS3RECOMP_ENG_DELTA": "1", "PS3RECOMP_ENG_FASTDRAW_VERIFY": "2"})
        fdiffs = [l for l in err_fv.splitlines() if l.startswith("[fastdraw-verify]")]
        fstats = [l for l in err_on.splitlines() if l.startswith("[fastdraw]")]
        diffs += fdiffs
        ok = on == off and ver == off and f0 == off and f2 == off and fv == off and not diffs
        if base:
            b, _ = run(base, os.path.join(a.out, "base_%s.log" % seed), seed, {})
            ok = ok and b == on
        print("seed %s: %s (%d backend calls)%s" % (seed, "PASS" if ok else "FAIL", off.count(b"\n"),
                                                     ("\n  " + stats[-1]) if stats else ""))
        for l in diffs[:8]: print("  " + l)
        if fstats: print("  " + fstats[-1][:300])
        if on != off: print("  delta on differs from off")
        if ver != off: print("  verify differs from off")
        if f0 != off: print("  PS3RECOMP_ENG_FASTDRAW=0 differs from off")
        if f2 != off: print("  PS3RECOMP_FASTDRAW2=0 differs from off")
        if fv != off: print("  PS3RECOMP_ENG_FASTDRAW_VERIFY=2 differs from off")
        if base and b != on: print("  the base toolkit's log differs from the delta engine's")
        # (PS3_PC_PROGRAM_PLACES) the stream of programs: compared at every draw, watched, watched and checked, and with the delta's own check
        P = {"DELTA_PROGRAMS": "1", "PS3RECOMP_ENG_DELTA": "1"}
        w0, e0 = run(exe, os.path.join(a.out, "places0_%s.log" % seed), seed, dict(P, PS3_PC_PROGRAM_PLACES="0"))
        w1, e1 = run(exe, os.path.join(a.out, "places1_%s.log" % seed), seed, dict(P, PS3_PC_PROGRAM_PLACES="1"))
        w2, e2 = run(exe, os.path.join(a.out, "places2_%s.log" % seed), seed, dict(P, PS3_PC_PROGRAM_PLACES="2"))
        w3, e3 = run(exe, os.path.join(a.out, "places3_%s.log" % seed), seed, dict(P, PS3_PC_PROGRAM_PLACES="1", PS3RECOMP_ENG_DELTA_VERIFY="1"))
        w4, _ = run(exe, os.path.join(a.out, "places4_%s.log" % seed), seed, dict(P, PS3_PC_PROGRAM_PLACES="1", PS3RECOMP_ENG_DELTA="0"))
        said = [l for l in (e1 + e2 + e3).splitlines() if "MISSED WRITE" in l or l.startswith("[delta-verify]")]
        same = w0 == w1 == w2 == w3 == w4 and not said and "are watched" in e1
        print("  programs that stay: %s (%d backend calls)%s" % ("PASS" if same else "FAIL", w0.count(b"\n"),
              "" if same else " " + " ".join(str(w == w0) for w in (w1, w2, w3, w4))))
        for l in said[:8]: print("  " + l)
        for t in (e0, e1): print("".join("    " + l[9:] + "\n" for l in t.splitlines() if l.startswith("[places]")), end="")
        # (PS3_PC_DRAWS_OUTSIDE) a small map: only pieces that this test finds outside itself are missing, and every way to a draw agrees
        Q = {"DELTA_PIECES": "1", "PS3RECOMP_ENG_DELTA": "1"}
        o = [run(exe, os.path.join(a.out, "pieces%d_%s.log" % (i, seed)), seed, dict(Q, **e)) for i, e in enumerate((
             {"PS3_PC_DRAWS_OUTSIDE": "0"}, {"PS3_PC_DRAWS_OUTSIDE": "1"}, {"PS3_PC_DRAWS_OUTSIDE": "2"}, {"PS3_PC_DRAWS_OUTSIDE": "1", "PS3RECOMP_ENG_FASTDRAW": "0"},
             {"PS3_PC_DRAWS_OUTSIDE": "1", "PS3RECOMP_ENG_DELTA_VERIFY": "1"}, {"PS3_PC_DRAWS_OUTSIDE": "1", "PS3RECOMP_ENG_DELTA": "0"}))]
        wrong, n_out, n_left = pieces(o[0][0], o[1][0])
        agree = [o[2][0] == o[0][0], o[3][0] == o[1][0], o[4][0] == o[1][0], o[5][0] == o[0][0]]
        said = [l for _, e in o for l in e.splitlines() if "[outside] CHECK" in l or l.startswith("[delta-verify]")]
        few = n_left * 8 < n_out          # (a page that was written rests for a while: its meshes are drawn)
        small = not wrong and all(agree) and not said and not few
        print("  pieces of a small map: %s (%d outside, %d of them left out)%s" % ("PASS" if small else "FAIL", n_out, n_left, "" if small else " %s; the ways agree: %s" % (wrong, agree)))
        for l in said[:8]: print("  " + l)
        # (PS3_PC_FILM_MASK) every way to a draw gives a film's the same mark
        F = {"PS3_PC_FILM_MASK": "0.6", "PC_TEST_FILMS": "1"}
        m = [run(exe, os.path.join(a.out, "films%d_%s.log" % (i, seed)), seed, dict(F, **e))[0] for i, e in enumerate((
             {"PS3RECOMP_ENG_DELTA": "0"}, {"PS3RECOMP_ENG_DELTA": "1"}, {"PS3RECOMP_ENG_DELTA": "1", "PS3RECOMP_ENG_FASTDRAW": "0"}, {"PS3RECOMP_ENG_DELTA": "1", "PS3RECOMP_FASTDRAW2": "0"}))]
        wrong, n = film_marks(off, m[0])
        films = not wrong and all(x == m[0] for x in m)
        print("  films in the mask: %s (%d draws marked)%s" % ("PASS" if films else "FAIL", n, "" if films else " %s; the ways agree: %s" % (wrong, [x == m[0] for x in m])))
        bad += not (ok and same and films and small)
    print("all seeds passed" if not bad else "%d seed(s) FAILED" % bad)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
