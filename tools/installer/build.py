"""Builds inFAMOUS.exe, the port's installer and launcher window for Windows, with SDL3.dll and its license beside it.

    python -I tools/installer/build.py [--test] [--out <folder>]

It goes to work/installer; tools/make_release_zip.py takes it from there into the Windows zip, when built-from.txt fits the files that go out. --test makes the test build in
work/installer-test: tools/tests/test_window.ps1 drives it, and it can save pictures of its pages (main.cpp, "for tests").
It needs what the port's own build needs: the compiler (tools/vsenv.py) and SDL3 in deps/ or in config.local.json's "deps".
The version is the one in port/CMakeLists.txt. The same source and compiler give the same file, byte for byte (/Brepro). No packing:
the program is what the compiler and the linker write.
"""
import argparse
import hashlib
import math
import os
import re
import shutil
import struct
import subprocess
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import port_paths
import vsenv

SDL3 = "SDL3-3.4.22"                    # as in tools/rebuild.py
SOURCES = ("main.cpp", "lang.cpp", "script.cpp", "settings.cpp", "comic.cpp", "picture.cpp", "fonts.cpp", "render_sdl.cpp")
IMGUI = ("imgui.cpp", "imgui_draw.cpp", "imgui_tables.cpp", "imgui_widgets.cpp")
# (the parts of ImGui that this window has no use for stay out: its demo, debug tools, files, shell, clipboard)
DEFINES = ("NDEBUG", "UNICODE", "_UNICODE", "_CRT_SECURE_NO_WARNINGS", "IMGUI_DISABLE_DEMO_WINDOWS", "IMGUI_DISABLE_DEBUG_TOOLS",
           "IMGUI_DISABLE_FILE_FUNCTIONS", "IMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS", "IMGUI_DISABLE_WIN32_FUNCTIONS")

# the icon: the window's red burst, and lightning in it (both 0 to 100)
BURST = ((50, 0), (61, 22), (85, 8), (78, 33), (100, 40), (80, 55), (95, 78), (68, 72), (62, 100), (48, 78), (30, 96), (30, 72), (4, 82), (18, 58), (0, 42), (22, 34), (12, 10), (38, 22))
BOLT = ((58, 14), (30, 54), (46, 54), (38, 86), (70, 43), (53, 43))


def version_in(root):
    with open(os.path.join(root, "port", "CMakeLists.txt"), encoding="utf-8") as f:
        return re.search(r"^project\(\w+ VERSION (\d+)\.(\d+)\.(\d+)\b", f.read(), re.M).groups()


def digest(root):
    """of all that the program is made from in this folder of the port (with either kind of line ends)"""
    h = hashlib.sha256(".".join(version_in(root)).encode())
    for d in ("tools/installer", "engine/third_party/imgui", "assets/fonts/Anton", "assets/fonts/ComicNeue"):
        top = os.path.join(root, *d.split("/"))
        for n in sorted(os.listdir(top)):
            if os.path.isfile(os.path.join(top, n)) and not n.endswith((".md", ".txt")):
                with open(os.path.join(top, n), "rb") as f:
                    h.update(f"{d}/{n}\n".encode() + hashlib.sha256(f.read().replace(b"\r\n", b"\n")).digest())
    return h.hexdigest()


def grown(points, by):
    """The shape with an edge of `by` around it, for its black line."""
    out = []
    n = len(points)
    turn = sum(points[i][0] * points[(i + 1) % n][1] - points[(i + 1) % n][0] * points[i][1] for i in range(n))
    for i in range(n):
        (ax, ay), (bx, by_), (cx, cy) = points[i - 1], points[i], points[(i + 1) % n]
        normals = []
        for x0, y0, x1, y1 in ((ax, ay, bx, by_), (bx, by_, cx, cy)):
            far = math.hypot(x1 - x0, y1 - y0) * (1 if turn > 0 else -1)
            normals.append(((y1 - y0) / far, -(x1 - x0) / far))
        mx, my = normals[0][0] + normals[1][0], normals[0][1] + normals[1][1]
        k = min(2.2, 2 / max(0.01, mx * mx + my * my))             # (a sharp corner's line does not run away)
        out.append((bx + mx * k * by, by_ + my * k * by))
    return out


def cover(points, size, fine=8):
    """How much of each pixel the shape covers: `fine` lines in every pixel, exact along each."""
    a = [[0.0] * size for _ in range(size)]
    p = [(x * size / 100, y * size / 100) for x, y in points]
    for line in range(size * fine):
        y = (line + 0.5) / fine
        cuts = sorted(x0 + (y - y0) * (x1 - x0) / (y1 - y0) for (x0, y0), (x1, y1) in zip(p, p[1:] + p[:1]) if (y0 > y) != (y1 > y))
        for left, right in zip(cuts[::2], cuts[1::2]):
            for x in range(max(0, int(left)), min(size, int(right) + 1)):
                a[line // fine][x] += max(0.0, min(right, x + 1) - max(left, x)) / fine
    return a


def icon():
    small = [(50 + (x - 50) * 0.94, 50 + (y - 50) * 0.94) for x, y in BURST]      # (room for the line)
    images = []
    for size in (16, 24, 32, 48, 64, 256):
        line = max(3.0, 100 / size)
        layers = ((grown(small, line * 0.9), (17, 17, 17)), (small, (217, 38, 28)), (grown(BOLT, line), (17, 17, 17)), (BOLT, (255, 255, 255)))
        px = [[(0.0, 0.0, 0.0, 0.0)] * size for _ in range(size)]                 # red, green, blue, each times alpha, and alpha
        for points, color in layers:
            a = cover(points, size)
            for y in range(size):
                for x in range(size):
                    c = min(1.0, a[y][x])
                    if c:
                        o = px[y][x]
                        px[y][x] = tuple(o[i] * (1 - c) + color[i] * c for i in range(3)) + (o[3] * (1 - c) + c,)
        rows = [[tuple(int(c / p[3] + 0.5) for c in p[:3]) + (int(p[3] * 255 + 0.5),) if p[3] else (0, 0, 0, 0) for p in r] for r in px]
        if size == 256:
            chunk = lambda kind, b: struct.pack(">I", len(b)) + kind + b + struct.pack(">I", zlib.crc32(kind + b))
            raw = b"".join(b"\0" + bytes(v for p in r for v in p) for r in rows)
            data = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")
        else:
            data = struct.pack("<IiiHHIIiiII", 40, size, size * 2, 1, 32, 0, 0, 0, 0, 0, 0)
            data += b"".join(bytes((p[2], p[1], p[0], p[3])) for r in reversed(rows) for p in r) + bytes((size + 31) // 32 * 4 * size)
        images.append((size, data))
    head, at = struct.pack("<HHH", 0, 1, len(images)), 6 + 16 * len(images)
    for size, data in images:
        head += struct.pack("<BBBBHHII", size % 256, size % 256, 0, 0, 1, 32, len(data), at)
        at += len(data)
    return head + b"".join(d for _, d in images)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--test", action="store_true")
    ap.add_argument("--out", default="")
    a = ap.parse_args()
    out = os.path.abspath(a.out or os.path.join(ROOT, "work", "installer-test" if a.test else "installer"))
    obj = os.path.join(out, "obj")
    os.makedirs(obj, exist_ok=True)
    sdl = os.path.join(port_paths._config().get("deps") or os.path.join(ROOT, "deps"), SDL3)
    if not os.path.isfile(os.path.join(sdl, "include", "SDL3", "SDL.h")):
        sys.exit(f"SDL3's development files are not in {sdl} (tools/fetch_tools.py gets them)")
    version, made_from = version_in(ROOT), os.path.join(out, "built-from.txt")
    if os.path.exists(made_from):
        os.remove(made_from)
    with open(os.path.join(obj, "version.h"), "w", encoding="utf-8") as f:
        f.write(f'#define PORT_VERSION_NUMBERS {",".join(version)},0\n#define PORT_VERSION_TEXT "{".".join(version)}"\n')
    with open(os.path.join(obj, "program.ico"), "wb") as f:
        f.write(open(os.path.join(HERE, "logo.ico"), "rb").read())      # (the inFAMOUS PC port's own; the drawn one: icon())

    env = vsenv.vs_env()
    path = next(v for k, v in env.items() if k.upper() == "PATH")
    imgui = os.path.join(ROOT, "engine", "third_party", "imgui")

    def run(program, *args):
        # at low priority: whoever builds this may be at something else
        if subprocess.run([shutil.which(program, path=path) or program, "/nologo", *args], cwd=HERE, env=env, creationflags=subprocess.BELOW_NORMAL_PRIORITY_CLASS).returncode:
            sys.exit(f"{os.path.basename(program)} failed")
    run(vsenv.rc_compiler() or "rc", "/i", obj, "/fo", os.path.join(obj, "installer.res"), "installer.rc")
    exe = os.path.join(out, "inFAMOUS.exe")
    run("cl", "/std:c++17", "/O2", "/MT", "/EHsc", "/GS", "/guard:cf", "/W4", "/wd4127", "/utf-8", "/Brepro", *("/D" + d for d in DEFINES + (("PORT_WINDOW_TEST",) if a.test else ())),
        "/external:W0", "/external:I", imgui, "/external:I", os.path.join(sdl, "include"), "/Fo" + obj + "\\", "/Fe" + exe, *SOURCES, *(os.path.join(imgui, f) for f in IMGUI),
        os.path.join(obj, "installer.res"), "/link", "/Brepro", "/SUBSYSTEM:WINDOWS", "/MANIFEST:NO", "/OPT:REF", "/OPT:ICF", "/DYNAMICBASE", "/HIGHENTROPYVA", "/NXCOMPAT", "/guard:cf",
        "/DELAYLOAD:SDL3.dll", os.path.join(sdl, "lib", "x64", "SDL3.lib"), "user32.lib", "delayimp.lib")        # (/DELAYLOAD: it can say in plain words that SDL3.dll is missing)
    shutil.copy2(os.path.join(sdl, "lib", "x64", "SDL3.dll"), out)
    shutil.copy2(os.path.join(sdl, "LICENSE.txt"), os.path.join(out, "SDL3-LICENSE.txt"))
    with open(made_from, "w", encoding="utf-8") as f:
        f.write("a test build" if a.test else digest(ROOT))
    print(f"Built {exe} ({os.path.getsize(exe)} bytes), version {'.'.join(version)}")


if __name__ == "__main__":
    main()
