"""Build and run a host test that is one C or C++ file, on Windows, with the port's own compiler (no game, no GPU, seconds).

    python -I one_file_win.py <test.c> [--out <dir>] [-D <name>]... [-I <dir>]...

-I: further headers, only read (Vulkan-Headers/include: PS3RECOMP_VULKAN_INCLUDE_DIR in the build's CMakeCache.txt).
"""
import argparse, os, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import test_rsx_draw_delta_win as dw  # noqa: E402  (its environment and compiler)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("source")
    ap.add_argument("--out", default=os.path.join(HERE, "..", "..", "..", "..", "work", "tmp", "one_file"))
    ap.add_argument("-D", action="append", default=[], dest="defs")
    ap.add_argument("-I", action="append", default=[], dest="incs")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    src = os.path.abspath(a.source)
    base = os.path.join(a.out, os.path.splitext(os.path.basename(src))[0])
    flags = ["/nologo"] + ["-I" + os.path.join(dw.TK, i) for i in dw.INC] + ["-imsvc" + d for d in a.incs] + ["/D" + d for d in a.defs] + [
        "/DWIN32", "/D_WINDOWS", "/O2"] + (["/std:c++17", "/EHsc"] if src.endswith(".cpp") else ["/std:c17"]) + [ "-MD", "/Z7", "/W3", "-msse4.1", "-Wno-deprecated-declarations", "-Wno-comment"]
    for step in ([dw.CLANG] + flags + ["/Fo" + base + ".obj", "-c", "--", src], [dw.LLD, "/nologo", "/DEBUG", "/OUT:" + base + ".exe", base + ".obj"]):
        p = subprocess.run(step, env=dw.ENV, capture_output=True, text=True)
        if p.returncode:
            sys.exit("build failed:\n" + (p.stdout + p.stderr)[-3000:])
    p = subprocess.run([base + ".exe"], capture_output=True, text=True, timeout=90)
    print((p.stdout + p.stderr)[-8000:].rstrip())
    if p.returncode not in (0, 1): print("exit 0x%X" % (p.returncode & 0xFFFFFFFF))
    sys.exit(1 if p.returncode else 0)


if __name__ == "__main__":
    main()
