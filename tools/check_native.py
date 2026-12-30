"""Does this one file compile? The game module's own compiler flags, no output, a second or two.

    python -P tools/check_native.py natives/spu/<file>.c [--port <work/port of a finished build>] [--isa v2]

A C++ file is also looked through for locals that are set up on first use (static const bool on = asked("x");): they need the C++
library's locks, and the module is linked without that library. Put them outside the function: they are set when the module starts.

--isa v2 = the build for processors without AVX2 / FMA (SSE4.2), e.g. an i7-3770. Check both.
"""
import argparse
import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import build_module as bm

ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
ap.add_argument("file")
ap.add_argument("--port", default=os.path.join(ROOT, "work", "port"))
ap.add_argument("--isa", default="v3", choices=("v3", "v2"))
a = ap.parse_args()
a.pgo, a.data_import, a.xdata, a.msvc_env, a.no_direct, a.kit = "", False, "", False, False, ""
a.lift_opt, a.spu_arch = "/arch:AVX2;/GS-", "/arch:AVX2;-DSPU_LS_FASTPATH=1;-DSPU_FLOAT_RZ_ONLY=1"   # build_module.py's
if a.isa == "v2":
    a.lift_opt, a.spu_arch = (v.replace("/arch:AVX2", "/clang:-march=x86-64-v2") for v in (a.lift_opt, a.spu_arch))
cc, _, _ = bm.find_llvm("windows", "")
flags = bm.win_flags("pc" if a.file.endswith(".cpp") else "spu", a.port, os.path.join(ROOT, "engine"), a)
flags = [f for f in flags if f not in ("-MD", "-Wall", "-Wextra")]   # errors only
if not a.file.endswith(".cpp"):
    sys.exit(subprocess.run([cc] + flags + ["/Zs", a.file]).returncode)
with tempfile.TemporaryDirectory() as tmp:
    out = os.path.join(tmp, "check.obj")
    code = subprocess.run([cc] + flags + ["/c", "/Fo" + out, a.file]).returncode
    if not code and b"_Init_thread_header" in open(out, "rb").read():
        print(a.file + ": error: a local that is set up on first use; the module has no _Init_thread_header (see --help)")
        code = 1
sys.exit(code)
