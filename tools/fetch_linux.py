"""Download what building the port on Linux needs into the port's own folder: no packages of the system, no administrator. The same on every
distribution, so it is built the same way everywhere, and what it builds runs with every C library from 2.35 on (2022).

  tools-cache/cmake     CMake 3.31.3                        github.com/Kitware/CMake           52 MB
  tools-cache/ninja     Ninja 1.11.1                        github.com/ninja-build/ninja      0.1 MB
  tools-cache/llvm      LLVM 22.1.8 (clang, lld)            github.com/llvm/llvm-project       1.8 GB, what is kept of it 1 GB
  tools-cache/sysroot   the headers and start files of glibc 2.35, Linux 5.15 and GCC 12: Ubuntu 22.04's packages, 12 MB
  deps/                 SDL3 3.4.22 (built here from its source), the Vulkan headers 1.3.296, the source of glslang 15.1.0 (tools/build_deps.py)
  (tools-cache/python comes first: tools/setup.sh gets it, then runs this.)

Everything has its SHA-256 below or in tools/fetch_tools.py, whose rules count here too: nothing is unpacked, compiled or started before its
check, a download that was cut off goes on where it stopped, and a tool set on purpose for this PC (tools/port_paths.py) is not downloaded.
Packages come from Ubuntu's archive, else from Launchpad, which keeps every package there ever was. An archive that lies in
tools-cache/downloads already is used when its hash is right.

    python -I tools/fetch_linux.py [--list]
"""
import argparse
import os
import shlex
import shutil
import subprocess
import sys
import sysconfig
import tarfile
import time
import urllib.parse
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import fetch_tools as ft   # noqa: E402
import linux_packages   # noqa: E402
import port_paths   # noqa: E402
from fetch_tools import CACHE, DEPS, DL, GH, Stop, say   # noqa: E402

LLVM_KEEP = ["bin/" + n for n in ("clang", "clang++", "clang-22", "lld", "ld.lld", "llvm-ar", "llvm-ranlib", "llvm-profdata", "llvm-symbolizer",
                                  "clang-scan-deps")] + ["lib/clang"]
PARTS = {
    "cmake": dict(label="CMake 3.31.3", size=54998085, to=os.path.join(CACHE, "cmake"), top="cmake-3.31.3-linux-x86_64",
                  url=GH + "Kitware/CMake/releases/download/v3.31.3/cmake-3.31.3-linux-x86_64.tar.gz",
                  sha256="442b93b3db0f6c6501a74add587acca5ea6b8c1526ccca7bc8d89fc592036971"),
    "ninja": dict(label="Ninja 1.11.1", size=119463, to=os.path.join(CACHE, "ninja"), top="", programs=["ninja"],
                  url=GH + "ninja-build/ninja/releases/download/v1.11.1/ninja-linux.zip",
                  sha256="b901ba96e486dce377f9a070ed4ef3f79deb45f4ffe2938f8e7ddc69cfb3df77"),
    "llvm": dict(label="LLVM 22.1.8", size=1938859476, to=os.path.join(CACHE, "llvm"), top="LLVM-22.1.8-Linux-X64", keep=LLVM_KEEP,
                 url=GH + "llvm/llvm-project/releases/download/llvmorg-22.1.8/LLVM-22.1.8-Linux-X64.tar.xz",
                 sha256="df0e1ecf16caf3489a272a5eea4eec9b0d82878f6477fa309504f918a0006384"),
    "sdl3-src": dict(label="SDL3 3.4.22 (source)", size=15668511, to=os.path.join(DEPS, "SDL3-src"), top="SDL3-3.4.22",
                     url=GH + "libsdl-org/SDL/releases/download/release-3.4.22/SDL3-3.4.22.tar.gz",
                     sha256="60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427"),
    "vulkan": ft.PARTS["vulkan"], "glslang": ft.PARTS["glslang"],
}
HOLDS = {"sdl3-src": ("CMakeLists.txt",), "vulkan": ("include/vulkan/vulkan.h",), "glslang": ("CMakeLists.txt",)}

# Packages of Ubuntu 22.04: name, version, SHA-256 (as in the archive's own index), folder in the archive, architecture when it is not amd64
SYSROOT = """
libc6 2.35-0ubuntu3 ea9a27e0ebdd0cfc9c750d94f8074f3a35d1f97dcc77ae04c370fb498a6b6db2 main/g/glibc
libc6-dev 2.35-0ubuntu3 cc37cab5c60bcfe4bbf289a8002f369949a41ed46e8b51a0503a001099370c56 main/g/glibc
linux-libc-dev 5.15.0-25.25 1b2a93020593c9e94a25f750ce442da5a6e8ff48a20f52cec92dfc3fa35336d8 main/l/linux
libgcc-12-dev 12.3.0-1ubuntu1~22.04.3 a9933d9949219f3a0598bf48390091f45c03c036fe736de38f33b7c60eddca0e main/g/gcc-12
libstdc++-12-dev 12.3.0-1ubuntu1~22.04.3 250f538cb3a5dfbbb767e16cb3d840a2b113de1582bec155ea97600740a6ed1e universe/g/gcc-12
libgcc-s1 12.3.0-1ubuntu1~22.04.3 d383e642d83263147f7b4b69fb92cf1036e5246c6be3accf10b77f986684589a main/g/gcc-12
"""
SYSROOT_HOLDS = ("usr/include/features.h", "usr/include/linux/limits.h", "usr/include/c++/12/vector", "usr/lib/gcc/x86_64-linux-gnu/12/crtbeginS.o",
                 "usr/lib/gcc/x86_64-linux-gnu/12/libstdc++.a", "usr/lib/x86_64-linux-gnu/Scrt1.o", "usr/lib/x86_64-linux-gnu/libc_nonshared.a",
                 "lib/x86_64-linux-gnu/libc.so.6")
# What SDL3's parts for sound, windows and controllers are compiled from. Only headers: SDL loads the system's own libraries when it runs.
# From here and not from the system, because SteamOS has none, and a newer distribution's do not go with the C library above
SDL_DEV = """
libpulse-dev 1:15.99.1+dfsg1-1ubuntu1 768af0abf0b65cb79b6663898a5b9a590b00959376d180737ab0371af0954cda main/p/pulseaudio
libasound2-dev 1.2.6.1-1ubuntu1 c302d0f11457c4b95943b029520505613079ca6c34e2ae18ba1b4b53bf0de7df main/a/alsa-lib
libpipewire-0.3-dev 0.3.48-1ubuntu1 8f9595329971029484bb27ec4cd8c18f18b02facaa9d2211edd51a7024f4ec3b main/p/pipewire
libspa-0.2-dev 0.3.48-1ubuntu1 2f1bf81e91709ced5be704ff30e249b9871456a685ac415f15ea426b48f4dc2b main/p/pipewire
libudev-dev 249.11-0ubuntu3 1423f4c78806cab848c7dfc6cafbdb86f25c82ea8c66e08b69129544ca1a891d main/s/systemd
libdbus-1-dev 1.12.20-2ubuntu4 af7f5da3f63ff0126244015c6d8fcbdd345a55896d4d3168cea5413c8f6ab6f8 main/d/dbus
libx11-dev 2:1.7.5-1 4b06bfd5ad9409ade5dd873ddd732d1c1f90aa1581e545c432a60303b08e980e main/libx/libx11
x11proto-dev 2021.5-1 7cb2471a23ea50e197cec019d0596840b6ddd714e8deb75e427472e820e83548 main/x/xorgproto all
libxext-dev 2:1.3.4-1build1 3ecc871072ee30cdf166409b8e264c631b917f93bc340d54c0a47dec9cca2147 main/libx/libxext
libxrender-dev 1:0.9.10-1build4 aee8c60c7f381ec72ae559f43bc21533b7402fc28bbab3270a1c2583da5ef333 main/libx/libxrender
libxfixes-dev 1:6.0.0-1 2504131bb60678e238dc6dc9af244793263ee245d420b0e43e8f0243b26de024 main/libx/libxfixes
libxi-dev 2:1.8-1build1 0de737897ef7238346e7d6bcd40286c1f414b455f74470e8da4bf95dd8c8553d main/libx/libxi
libxcursor-dev 1:1.2.0-2build4 7f45bdccf60c15056a08aaac5ce46a88f415ccb20a1b78d933fbc7138463a4a9 main/libx/libxcursor
libxrandr-dev 2:1.5.2-1build1 c1a8e74cb5eac5c6d641fc3d366316143834a6bfdc486268546b0dc7faa17822 main/libx/libxrandr
libxss-dev 1:1.2.3-1build2 272d5c1d600630b4f047e9b6981fbd5b8dceb267deb007e442ca5e9f961d6c0c main/libx/libxss
libxtst-dev 2:1.2.3-1build4 4408b4d99d4afd6dfbdf26d2201c3a0ffaaa50bcc28a3d521b48d7102aa635a3 main/libx/libxtst
libxcb1-dev 1.14-3ubuntu3 ca0c2bb04bd1e21a9087f03b28ff9f3aa8f77eb7294dc5be867bc9336c8bc9cc main/libx/libxcb
libwayland-dev 1.20.0-1 43bd3587601d8ab0cd05325905244d847394246d8446fce6dc15c1b45c3ae3b8 main/w/wayland
libwayland-bin 1.20.0-1 247f2e05f272fe39c3142bef178ebc3020acfeb629f3aedb7cd58704d4e734f3 main/w/wayland
libxkbcommon-dev 1.4.0-1 91e5558fabc92f671146e5022256dd4334e095c910589d579c5cd33fe61a42ac main/libx/libxkbcommon
libegl-dev 1.4.0-1 2a1f5391086b08e84eafdc60243e49795e6182c3fe170b28c8abc4cd7026a2b1 main/libg/libglvnd
libgl-dev 1.4.0-1 6cda0891ca38204ab3a9a2a9279ecb99989ab100d6e48101306efce28f0759a2 main/libg/libglvnd
libdecor-0-dev 0.1.0-3build1 cb343b184e06f54e2fee380a54efc801b38f95866c2b30395505ffe951083755 main/libd/libdecor-0
"""
UBUNTU, LAUNCHPAD = "https://archive.ubuntu.com/ubuntu/pool/", "https://launchpad.net/ubuntu/+archive/primary/+files/"
CFG = "--sysroot=<CFGDIR>/../../sysroot\n-static-libgcc\n"      # (CFGDIR: the port's folder can be moved, and have any name)

PYCRYPTO = dict(label="pycryptodome 4.3.0", name="pycryptodome-4.3.0-cp39-abi3-manylinux2014_x86_64.manylinux_2_17_x86_64.whl", size=2996511,
                sha256="96bf142ef25544a221a2b4a8f5d449cb07c1736be71b4ea057749318a2cd402c",
                url="https://files.pythonhosted.org/packages/af/1b/b0f5f020bd43351932df9d16857330d3304715c4b1f7f783dc6e58cb7919/")


def ready(folder, label, holds=()):
    return ft.is_ready(dict(to=folder, label=label), holds)


def mark(folder, label):
    with open(os.path.join(folder, ".ready"), "w") as f:       # last: a folder without it is made again
        f.write(label + "\n")


def untar(path, to, keep, label):
    """All of an archive, or only the members in keep and what is below them. Links and paths that lead outside are refused."""
    last = 0.0
    with open(path, "rb") as raw, tarfile.open(fileobj=raw, mode="r|*") as t:
        for m in t:
            if not keep or any(m.name == k or m.name.startswith(k + "/") for k in keep):
                t.extract(m, to, filter="data")
            if time.time() - last >= 2:
                last = time.time()
                say(f"progress: unpacking {label}: {100 * raw.tell() // os.path.getsize(path)}%")


def get_part(p):
    if p.get("content"):                                       # a source archive in a .zip, the same as on Windows
        return ft.get_part(p)
    arc = os.path.join(DL, urllib.parse.unquote(p["url"].rsplit("/", 1)[1]))
    ft.download(p["url"], arc, p["label"], p["sha256"], size=p["size"])
    say(f"unpacking {p['label']}")
    tmp, keep = p["to"] + ".unpack", [p["top"] + "/" + k for k in p.get("keep", ())]
    ft.fresh(tmp)
    if arc.endswith(".zip"):
        ft.unzip(arc, tmp)
    else:
        untar(arc, tmp, keep, p["label"])
    gone = [k for k in keep if not os.path.exists(os.path.join(tmp, k))]
    if gone:
        raise Stop(f"unpacking {p['label']} failed: {', '.join(gone)} did not come out")
    for n in p.get("programs", ()):                            # (Python's zip leaves the right to run a file out)
        os.chmod(os.path.join(tmp, p["top"], n), 0o755)
    ft.remove_tree(p["to"])
    os.replace(os.path.join(tmp, p["top"]) if p["top"] else tmp, p["to"])
    ft.remove_tree(tmp)
    mark(p["to"], p["label"])
    os.remove(arc)


def packages(table, what):
    """Every package of a table in tools-cache/downloads -> their paths"""
    out, rows = [], [r.split() for r in table.split("\n") if r]
    for n, (name, version, sha, pool, *arch) in enumerate(rows, 1):
        f = f"{name}_{version.split(':')[-1]}_{arch[0] if arch else 'amd64'}.deb"
        path, asked = os.path.join(DL, f), urllib.parse.quote(f, safe="~")
        for i, url in enumerate((UBUNTU + pool + "/" + asked, LAUNCHPAD + asked)):
            try:
                ft.download(url, path, f"{what} ({n} of {len(rows)})", sha, tries=3)
                break
            except Stop:
                if i:
                    raise
        out.append(path)
    return out


def table_label(name, *tables):
    return f"{name} {zlib.crc32(''.join(tables).encode()):08x}"


SYSROOT_LABEL = table_label("glibc 2.35, GCC 12", SYSROOT)


def get_sysroot():
    to = os.path.join(CACHE, "sysroot")
    tmp = to + ".unpack"
    debs = packages(SYSROOT, "C and C++ headers")
    ft.fresh(tmp)
    for d in debs:
        linux_packages.unpack_deb(tmp, d)
    gone = [n for n in SYSROOT_HOLDS if not os.path.exists(os.path.join(tmp, n))]
    if gone:
        raise Stop(f"unpacking the C and C++ headers failed: {', '.join(gone)} did not come out")
    ft.remove_tree(to)
    os.replace(tmp, to)
    mark(to, SYSROOT_LABEL)
    for d in debs:
        os.remove(d)


def write_cfg(llvm):
    """clang reads the file with its own name first: it looks into tools-cache/sysroot for everything, and libstdc++ goes into the program"""
    for name, text in (("clang.cfg", CFG), ("clang++.cfg", CFG + "-static-libstdc++\n")):
        with open(os.path.join(llvm, "bin", name), "w", newline="\n") as f:
            f.write(text)


# ---------------------------------------------------------------- SDL3

SDL_TO = os.path.join(DEPS, "SDL3-linux")
SDL_NAMES = {"libX11.so.6": "X11", "libwayland-client.so.0": "Wayland", "libpipewire-0.3.so.0": "PipeWire", "libpulse.so.0": "PulseAudio",
             "libasound.so.2": "ALSA", "libudev.so.1": "udev"}


def sdl_label():
    """Another one when this PC got or lost a library that SDL3 can use: it is built again then"""
    have = [n for n in sorted(SDL_NAMES) if any(os.path.exists(os.path.join(d, n)) for d in linux_packages.LIBDIRS)]
    return table_label("SDL3 3.4.22", SYSROOT, SDL_DEV, " ".join(have))


def sdl_has(library):
    """What the finished library can load: it keeps the names in it"""
    with open(library, "rb") as f:
        b = f.read()
    return [w for n, w in SDL_NAMES.items() if n.encode() in b]


def plain_link(folder):
    """The folder itself or, when its name has something in it that a shell reads, such as "(1)", a link to it with a plain name:
    SDL3's rules for Wayland go through a shell without quotes. -> (folder to use, link to take away again or None)"""
    if all(c.isascii() and (c.isalnum() or c in "/._+-") for c in folder):
        return folder, None
    for base in (os.path.join(os.environ.get("XDG_CACHE_HOME") or os.path.join(os.path.expanduser("~"), ".cache"), "infamous-port"), "/tmp"):
        link = os.path.join(base, f"port-build-{os.getuid()}-{zlib.crc32(folder.encode()):08x}")
        if all(c.isascii() and (c.isalnum() or c in "/._+-") for c in link):
            os.makedirs(base, exist_ok=True)
            if os.path.islink(link):
                os.remove(link)
            os.symlink(folder, link)
            return link, link
    return folder, None


def build_sdl3(cmake, ninja, llvm):
    """Built here from its source, with every way to a window, to sound and to controllers that this PC has a library for"""
    debs = packages(SDL_DEV, "headers for SDL3")
    root = port_paths.ROOT
    at, link = plain_link(root)
    try:
        def here(p):
            p = os.path.abspath(p)
            return at + p[len(root):] if p.startswith(root + os.sep) else p
        dev, build, inst = here(os.path.join(CACHE, "sdl3-dev")), here(os.path.join(CACHE, "sdl3-build")), here(SDL_TO + ".new")
        for d in (dev, build, inst):
            ft.fresh(d)
        linux_packages.devroot(dev, debs)
        pkg = os.path.join(dev, "pkg-config")
        with open(pkg, "w", newline="\n") as f:
            f.write("#!/bin/sh\nPORT_PKG_ROOT=%s exec %s -I %s pkgconfig \"$@\"\n" % tuple(map(shlex.quote, (dev, sys.executable, os.path.join(HERE, "linux_packages.py")))))
        os.chmod(pkg, 0o755)
        scan, env = os.path.join(dev, "usr/bin/wayland-scanner"), dict(os.environ)
        try:
            ok = subprocess.run([scan, "--version"], capture_output=True).returncode == 0
        except OSError:
            ok = False
        scan = scan if ok else shutil.which("wayland-scanner")
        say("building SDL3 (window, sound, controllers)")
        cmd = [cmake, "-S", here(PARTS["sdl3-src"]["to"]), "-B", build, "-G", "Ninja", "-DCMAKE_MAKE_PROGRAM=" + ninja, "-DCMAKE_C_COMPILER=" + os.path.join(llvm, "bin", "clang"),
               f'-DCMAKE_C_FLAGS=-idirafter "{dev}/usr/include"', "-DCMAKE_SHARED_LINKER_FLAGS=-fuse-ld=lld", "-DCMAKE_BUILD_TYPE=Release",
               "-DCMAKE_INSTALL_PREFIX=" + inst, "-DCMAKE_INSTALL_LIBDIR=lib", "-DSDL_SHARED=ON", "-DSDL_STATIC=OFF", "-DSDL_TEST_LIBRARY=OFF",
               "-DSDL_TESTS=OFF", "-DSDL_EXAMPLES=OFF", "-DSDL_DEPS_SHARED=ON", "-DSDL_RPATH=OFF", "-DPKG_CONFIG_EXECUTABLE=" + pkg,
               "-DCMAKE_INCLUDE_PATH=" + dev + "/usr/include", "-DCMAKE_LIBRARY_PATH=" + dev + "/usr/lib/x86_64-linux-gnu"]
        cmd += ["-DWAYLAND_SCANNER=" + scan] if scan else []
        # SDL3 stops at a part of X11 that this PC has no library for and names the switch that leaves it out
        off = []
        while True:
            r = subprocess.run(cmd + off, env=env, capture_output=True, text=True, errors="replace")
            if not r.returncode:
                break
            said = (r.stdout + r.stderr)
            words = said[said.find("CMake Error"):].replace("\n", " ").split()
            more = next((w.strip("'\".,()") for w in words if w.lstrip("'\"(").startswith("-DSDL_") and "=OFF" in w), "")
            if not more or more in off or len(off) > 20:
                raise Stop("SDL3 could not be set up: " + " ".join(said.strip().split("\n")[-6:]))
            off.append(more)
            ft.fresh(build)
        for c in ([cmake, "--build", build, "-j", os.environ.get("PORT_JOBS") or str(os.cpu_count() or 4)], [cmake, "--install", build]):
            r = subprocess.run(c, env=env, capture_output=True, text=True, errors="replace")
            if r.returncode:
                raise Stop("SDL3 could not be built: " + " ".join((r.stdout + r.stderr).strip().split("\n")[-6:]))
        has = sdl_has(os.path.join(inst, "lib", "libSDL3.so.0"))
        if not {"X11", "Wayland"} & set(has):
            raise Stop("SDL3 was built without a way to a window: this PC has neither X11's nor Wayland's library")
        ft.remove_tree(SDL_TO)
        os.replace(os.path.join(root, os.path.relpath(inst, at)) if link else inst, SDL_TO)
        mark(SDL_TO, sdl_label())
        say("SDL3: ready, with " + ", ".join(has))
        if not {"PipeWire", "PulseAudio", "ALSA"} & set(has):
            say("NO SOUND: this PC has no library of PipeWire, PulseAudio or ALSA. Install one, then start Setup again")
        for d in (dev, build):
            ft.remove_tree(d)
        for d in debs:
            os.remove(d)
    finally:
        if link:
            os.remove(link)


# ---------------------------------------------------------------- pycryptodome

def pycrypto():
    """Makes the decrypting fast (tools/sony_files.py). Only for the Python in tools-cache, and never a reason to stop."""
    import importlib.util
    if importlib.util.find_spec("Crypto") or not os.path.realpath(sys.executable).startswith(os.path.join(CACHE, "python") + os.sep):
        return
    whl, site, tmp = os.path.join(DL, PYCRYPTO["name"]), sysconfig.get_path("purelib"), os.path.join(CACHE, "pycryptodome.unpack")
    try:
        ft.download(PYCRYPTO["url"] + PYCRYPTO["name"], whl, PYCRYPTO["label"], PYCRYPTO["sha256"], size=PYCRYPTO["size"], tries=2)
        ft.fresh(tmp)
        ft.unzip(whl, tmp)
        for n in sorted(os.listdir(tmp), key=lambda n: n == "Crypto"):      # (last: with it, all of it is there)
            ft.remove_tree(os.path.join(site, n))
            os.replace(os.path.join(tmp, n), os.path.join(site, n))
        ft.remove_tree(tmp)
        os.remove(whl)
    except (Stop, OSError) as e:
        say(f"(without pycryptodome, decrypting takes some minutes longer: {e})")


# ---------------------------------------------------------------- all of it

def missing():
    need = []
    for k, p in PARTS.items():
        if k in port_paths.ENV and port_paths.configured(k):
            continue
        if not ft.is_ready(p, HOLDS.get(k) or port_paths.HOLDS[k]):
            need.append(k)
    own = not port_paths.configured("llvm")                    # (an LLVM of this PC uses this PC's headers)
    if own and not ready(os.path.join(CACHE, "sysroot"), SYSROOT_LABEL, SYSROOT_HOLDS):
        need.append("sysroot")
    if ready(SDL_TO, sdl_label(), ("lib/libSDL3.so.0", "lib/cmake/SDL3")):
        need = [k for k in need if k != "sdl3-src"]
    else:
        need.append("sdl3")
    return need


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--list", action="store_true", help="only say what is missing")
    ap.add_argument("--pycrypto", action="store_true", help="only what makes the decrypting fast")
    a = ap.parse_args()
    if a.pycrypto:
        os.makedirs(DL, exist_ok=True)
        return pycrypto()
    need = missing()
    if a.list:
        print("missing: " + " ".join(need))
        return
    os.makedirs(DL, exist_ok=True)
    for k in need:
        if k in PARTS:
            get_part(PARTS[k])
            say(f"{PARTS[k]['label']}: ready")
    if "sysroot" in need:
        get_sysroot()
        say("C and C++ headers: ready")
    llvm = port_paths.get("llvm")
    if not port_paths.configured("llvm"):
        write_cfg(llvm)
    if "sdl3" in need:
        build_sdl3(port_paths.get("cmake"), port_paths.get("ninja"), llvm)
    pycrypto()
    ft.remove_tree(DL)
    say("everything the build needs is there")


if __name__ == "__main__":
    try:
        main()
    except OSError as e:
        raise Stop(ft.in_words(e))
