"""Build and run test_rsx_tex_ahead on Windows (no game run, no GPU): the draw engine with PS3_TEX_AHEAD off and on must draw the same
pixels; on, a texture handed over before is not made at a draw.

    python -B -I test_rsx_tex_ahead_win.py [--out <dir>]
"""
import argparse, os, re, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import test_rsx_draw_delta_win as dw  # noqa: E402

# made at the draws of each part: load, play, reuse, moved, old place
WANT = {"0": (32, 48, 8, 32, 32), "1": (0, 0, 0, 0, 32)}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=os.path.join(HERE, *[".."] * 4, "work", "tmp", "rsx_tex_ahead"))
    out = os.path.abspath(ap.parse_args().out)
    os.makedirs(out, exist_ok=True)
    base = ["/nologo", "-DPS3RECOMP_RSX_VULKAN", "/DWIN32", "/D_WINDOWS", "/O2", "/DNDEBUG", "-MD", "/Z7", "-w", "-fno-strict-aliasing",
            "/clang:-ffp-contract=off", "-msse4.1", "/FI" + os.path.join(dw.TK, r"runtime\platform\win32_posix_min.h")]
    srcs = [os.path.join(HERE, "test_rsx_tex_ahead.c"), os.path.join(HERE, "delta_test_stubs.c")] + [os.path.join(dw.TK, s) for s in dw.ENGINE]
    objs = dw.compile_all([(s, ["-std:c++20", "/EHsc"] if s.endswith(".cpp") else ["/std:c17"]) for s in srcs], base,
                          ["-I" + os.path.join(dw.TK, i) for i in dw.INC], out)
    exe = dw.link(os.path.join(out, "test_rsx_tex_ahead.exe"), objs, ["kernel32.lib", "user32.lib", "synchronization.lib", "advapi32.lib"])
    logs, bad = [], 0
    for on in ("0", "1"):
        env = {k: v for k, v in os.environ.items() if not k.startswith(("PS3RECOMP_", "PS3_"))}
        env["PS3_TEX_AHEAD"] = on
        log = os.path.join(out, "pixels%s.txt" % on)
        r = subprocess.run([exe, log], env=env, capture_output=True, text=True, timeout=300)
        said = re.search(r"on (\d) .*load (\d+) play (\d+) reuse (\d+) moved (\d+) old (\d+)", r.stdout)
        if r.returncode or not said:
            sys.exit("exit 0x%X\n%s" % (r.returncode & 0xFFFFFFFF, (r.stdout + r.stderr)[-2500:]))
        print("PS3_TEX_AHEAD=%s: %s" % (on, said.group(0)))
        made = tuple(int(x) for x in said.groups()[1:])
        if said.group(1) != on or made != WANT[on]:
            print("  expected %s" % (WANT[on],))
            bad = 1
        logs.append(open(log).read().splitlines())
    a, b = logs
    diff = sum(x != y for x, y in zip(a, b)) + abs(len(a) - len(b))
    print("%d draws compared, %d differ" % (len(a), diff))
    print("FAILED" if bad or diff or not a else "ok")
    sys.exit(1 if bad or diff or not a else 0)


if __name__ == "__main__":
    main()
