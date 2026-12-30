"""Do these engine or port files compile? The flags of the last finished build, no output, about a second a file.

    python -P tools/check_engine.py [<file> ...] [--build <work/port/build of a finished build>]

No file given: every .c / .cpp of engine/ and port/ that differs from the branch main. Works from a second checkout, too: give
it the first one's build folder, the paths in the flags are turned to this checkout's.
"""
import argparse
import concurrent.futures
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
from vsenv import vs_env

ENV = vs_env()
ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
ap.add_argument("files", nargs="*")
ap.add_argument("--build", default=os.path.join(ROOT, "work", "port", "build"))
a = ap.parse_args()
a.build = os.path.abspath(a.build)
FIRST = os.path.dirname(os.path.dirname(os.path.dirname(a.build)))      # the checkout the build belongs to
if not a.files:
    out = subprocess.run(["git", "diff", "--name-only", "--diff-filter=d", "main", "--", "engine", "port"], cwd=ROOT, capture_output=True, text=True, check=True).stdout
    a.files = [f for f in out.split() if f.endswith((".c", ".cpp")) and "/tests/" not in f]


def here(text):
    """The first checkout's source folders are this one's; what the build made (work/) stays there."""
    first = r"[\\/]".join(re.escape(x) for x in re.split(r"[\\/]", FIRST))
    return re.sub(first + r"([\\/](?:engine|port|natives)[\\/])", lambda m: ROOT + m[1], text, flags=re.I)


rules = {}
with open(os.path.join(a.build, "build.ninja"), encoding="utf-8", errors="replace") as h:
    for block in re.split(r"\n(?=build )", h.read()):
        m = re.match(r"build \S+\.obj: (C|CXX)_COMPILER__\S+ (\S+\.(?:c|cpp)) ", block)
        if m:
            v = dict(re.findall(r"^  (DEFINES|FLAGS|INCLUDES) = (.*)$", block, re.M))
            src = os.path.normcase(os.path.normpath(m[2].replace("$:", ":").replace("$ ", " ")))
            rules[src] = " ".join(v.get(k, "") for k in ("DEFINES", "INCLUDES", "FLAGS")).replace("$:", ":").replace("-Wall -Wextra", "")   # (/Wall is every warning there is)


def check(f):
    full = os.path.abspath(f)
    old = os.path.normcase(os.path.normpath(os.path.join(FIRST, os.path.relpath(full, ROOT))))
    flags = rules.get(old)
    if not flags:       # a new file: the flags of a neighbour
        near = [k for k in rules if os.path.dirname(k) == os.path.dirname(old) and os.path.splitext(k)[1] == os.path.splitext(old)[1]]
        flags = rules[near[0]] if near else None
    if not flags:
        return f, 1, "no file of its folder is in the build"
    r = subprocess.run('clang-cl.exe /nologo ' + here(flags) + ' /Zs -- "' + full + '"', capture_output=True, text=True, errors="replace", cwd=a.build,
                       env=ENV)
    return f, r.returncode, r.stdout + r.stderr


bad = 0
with concurrent.futures.ThreadPoolExecutor(4) as pool:
    for f, code, text in pool.map(check, a.files):
        lines = sorted((l for l in text.splitlines() if re.search(r"error|warning", l)), key=lambda l: "error:" not in l)      # (the errors first)
        print("%-48s %s" % (f, "FAILS" if code else "%d warning(s)" % len(lines) if lines else "ok"))
        for l in (lines if code else lines[:4])[:20]:
            print("    " + l[:230])
        bad += code != 0
sys.exit(1 if bad else 0)
